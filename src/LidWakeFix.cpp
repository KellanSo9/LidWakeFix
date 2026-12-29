//
//  LidWakeFix.cpp
//  Polls ACPI LID0._LID() while awake and injects native
//  kIOACPIMessageDeviceNotification (0x80) to AppleACPILid whenever
//  the EC suppresses _Q80 after S3 resume (e.g., RedmiBook Pro 15S).
//

#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOCommandGate.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <IOKit/acpi/IOACPIPlatformDevice.h>
#include <pexpert/pexpert.h>

static constexpr uint32_t kPollIntervalMs   = 1000;
static constexpr uint32_t kWakeDelayMs      = 2500;
static constexpr uint32_t kLidNotifyValue   = 0x80;

static IOPMPowerState kPowerStates[2] = {
    { 1, 0,            0,            0,            0, 0, 0, 0, 0, 0, 0, 0 },
    { 1, kIOPMPowerOn, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0 }
};

class LidWakeFix : public IOService {
    OSDeclareDefaultStructors(LidWakeFix)

private:
    IOWorkLoop *workLoop {nullptr};
    IOCommandGate *commandGate {nullptr};
    IOTimerEventSource *pollTimer {nullptr};
    IONotifier *matchNotifier {nullptr};
    IOACPIPlatformDevice *lidDevice {nullptr};

    bool sleeping {false};
    int lastInjectedLid {-1};   // -1 = none, 0 = closed, 1 = open
    int lastSeenLid {-1};

    static bool onDeviceMatched(void *target, void *refCon,
                                IOService *newService, IONotifier *notifier);
    static void onPollTimer(OSObject *owner, IOTimerEventSource *sender);
    static IOReturn setSleepingGated(OSObject *owner, void *arg0, void *arg1,
                                     void *arg2, void *arg3);
    static IOReturn attachLidGated(OSObject *owner, void *arg0, void *arg1,
                                   void *arg2, void *arg3);

    void pollLidState();

public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;
    IOReturn setPowerState(unsigned long powerStateOrdinal,
                           IOService *whatDevice) override;
};

OSDefineMetaClassAndStructors(LidWakeFix, IOService)

bool LidWakeFix::start(IOService *provider) {
    int disabled = 0;
    if (PE_parse_boot_argn("-lidfixoff", &disabled, sizeof(disabled))) {
        IOLog("LidWakeFix: disabled via -lidfixoff\n");
        return false;
    }

    if (!IOService::start(provider)) {
        return false;
    }

    workLoop = IOWorkLoop::workLoop();
    if (!workLoop) {
        return false;
    }

    commandGate = IOCommandGate::commandGate(this);
    if (!commandGate || workLoop->addEventSource(commandGate) != kIOReturnSuccess) {
        return false;
    }

    pollTimer = IOTimerEventSource::timerEventSource(this, &LidWakeFix::onPollTimer);
    if (!pollTimer || workLoop->addEventSource(pollTimer) != kIOReturnSuccess) {
        return false;
    }

    PMinit();
    if (IOPMrootDomain *pmRoot = getPMRootDomain()) {
        pmRoot->joinPMtree(this);
        registerPowerDriver(this, kPowerStates, 2);
    }

    OSDictionary *matching = serviceMatching("IOACPIPlatformDevice");
    if (matching) {
        matchNotifier = addMatchingNotification(
            gIOMatchedNotification, matching,
            &LidWakeFix::onDeviceMatched, this, nullptr, 0);
        matching->release();
    }

    setProperty("LidWakeFixVersion", "1.0.0");
    registerService();
    IOLog("LidWakeFix: started (poll=%ums)\n", kPollIntervalMs);
    return true;
}

void LidWakeFix::stop(IOService *provider) {
    if (matchNotifier) {
        matchNotifier->remove();
        matchNotifier = nullptr;
    }

    if (commandGate) {
        int sleepFlag = 1;
        commandGate->runAction(&LidWakeFix::setSleepingGated, &sleepFlag);
    }

    PMstop();

    if (workLoop) {
        if (pollTimer) {
            workLoop->removeEventSource(pollTimer);
        }
        if (commandGate) {
            workLoop->removeEventSource(commandGate);
        }
    }

    OSSafeReleaseNULL(lidDevice);
    OSSafeReleaseNULL(pollTimer);
    OSSafeReleaseNULL(commandGate);
    OSSafeReleaseNULL(workLoop);

    IOService::stop(provider);
}

void LidWakeFix::free() {
    OSSafeReleaseNULL(lidDevice);
    OSSafeReleaseNULL(pollTimer);
    OSSafeReleaseNULL(commandGate);
    OSSafeReleaseNULL(workLoop);
    IOService::free();
}

bool LidWakeFix::onDeviceMatched(void *target, void *refCon,
                                 IOService *newService, IONotifier *notifier) {
    auto *self = static_cast<LidWakeFix *>(target);
    auto *acpiDev = OSDynamicCast(IOACPIPlatformDevice, newService);
    if (!self || !acpiDev) {
        return true;
    }

    if (acpiDev->validateObject("_LID") == kIOReturnSuccess) {
        if (self->commandGate) {
            self->commandGate->runAction(&LidWakeFix::attachLidGated, acpiDev);
        }
    }
    return true;
}

IOReturn LidWakeFix::attachLidGated(OSObject *owner, void *arg0, void *, void *, void *) {
    auto *self = static_cast<LidWakeFix *>(owner);
    auto *acpiDev = static_cast<IOACPIPlatformDevice *>(arg0);
    if (!self || !acpiDev || self->lidDevice) {
        return kIOReturnSuccess;
    }

    acpiDev->retain();
    self->lidDevice = acpiDev;
    IOLog("LidWakeFix: attached to ACPI lid device '%s'\n", acpiDev->getName());

    if (!self->sleeping && self->pollTimer) {
        self->pollTimer->setTimeoutMS(kWakeDelayMs);
    }
    return kIOReturnSuccess;
}

IOReturn LidWakeFix::setPowerState(unsigned long powerStateOrdinal, IOService *whatDevice) {
    if (commandGate) {
        int sleepFlag = (powerStateOrdinal == 0) ? 1 : 0;
        commandGate->runAction(&LidWakeFix::setSleepingGated, &sleepFlag);
    }
    return kIOPMAckImplied;
}

IOReturn LidWakeFix::setSleepingGated(OSObject *owner, void *arg0, void *, void *, void *) {
    auto *self = static_cast<LidWakeFix *>(owner);
    int sleepFlag = *static_cast<int *>(arg0);
    if (!self) {
        return kIOReturnSuccess;
    }

    if (sleepFlag) {
        self->sleeping = true;
        if (self->pollTimer) {
            self->pollTimer->cancelTimeout();
        }
    } else {
        self->sleeping = false;
        self->lastInjectedLid = -1;
        self->lastSeenLid = -1;
        if (self->lidDevice && self->pollTimer) {
            self->pollTimer->setTimeoutMS(kWakeDelayMs);
        }
    }
    return kIOReturnSuccess;
}

void LidWakeFix::onPollTimer(OSObject *owner, IOTimerEventSource *sender) {
    auto *self = static_cast<LidWakeFix *>(owner);
    if (!self || self->sleeping || !self->lidDevice) {
        return;
    }

    self->pollLidState();

    if (!self->sleeping && sender) {
        sender->setTimeoutMS(kPollIntervalMs);
    }
}

void LidWakeFix::pollLidState() {
    UInt32 lidOpen = 1;
    if (lidDevice->evaluateInteger("_LID", &lidOpen) != kIOReturnSuccess) {
        return;
    }

    int hwLid = (lidOpen != 0) ? 1 : 0;  // 1 = open, 0 = closed
    bool hwClosed = (hwLid == 0);

    // Check IOPMrootDomain's current AppleClamshellState
    IOPMrootDomain *pmRoot = getPMRootDomain();
    if (!pmRoot) {
        return;
    }

    OSObject *prop = pmRoot->copyProperty("AppleClamshellState");
    OSBoolean *clamshellBool = OSDynamicCast(OSBoolean, prop);
    bool havePmState = (clamshellBool != nullptr);
    bool pmClosed = havePmState ? clamshellBool->isTrue() : false;
    OSSafeReleaseNULL(prop);

    if (!havePmState) {
        lastSeenLid = hwLid;
        return;
    }

    if (hwClosed == pmClosed) {
        // OS and hardware agree; clear any injection latch for this state.
        lastSeenLid = hwLid;
        lastInjectedLid = -1;
        return;
    }

    // Mismatch between hardware _LID() and macOS AppleClamshellState!
    // Require seeing the mismatched state at least once (or immediately on
    // a fresh transition) and avoid spamming if we already injected for hwLid.
    if (lastInjectedLid != hwLid) {
        lastInjectedLid = hwLid;
        lastSeenLid = hwLid;
        UInt32 notifyVal = kLidNotifyValue;
        IOLog("LidWakeFix: syncing missed lid event (_LID=%d, pmClosed=%d) -> Notify(0x80)\n",
              hwLid, pmClosed ? 1 : 0);
        lidDevice->messageClients(kIOACPIMessageDeviceNotification,
                                  &notifyVal, sizeof(notifyVal));
    }
}
