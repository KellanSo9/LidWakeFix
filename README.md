# LidWakeFix

Standalone macOS IOKit kernel extension (`local.kellan.LidWakeFix`) that fixes **subsequent lid-close sleep failures after ACPI S3 resume** on Hackintosh laptops whose EC firmware stops emitting `_Q80` (`Notify(LID0, 0x80)`) after the first S3 wake (e.g., **RedmiBook Pro 15S 2021 AMD Ryzen**).

## 问题背景 / Problem

在部分开启 ACPI S3 深度睡眠的黑苹果笔记本（如 RedmiBook Pro 15S AMD）上：
1. 开机后**第一次合盖**可以正常触发 EC `_Q80` → `Notify(LID0, 0x80)` → 进入 S3 `Clamshell Sleep` 并开盖唤醒；
2. 首次 S3 唤醒之后，硬件霍尔传感器与 `LID0._LID()` 返回值依然完全正确（合盖变 `0`、开盖变 `1`），其他 EC 事件（亮度键 `_Q15`/`_Q16`、插拔电源 `_QA1`）也正常，但 **EC 固件不再向系统上报 `_Q80` 通知**，导致第二次及后续合盖不会进入睡眠。

## 修复原理 / How It Works

- **纯 IOKit 独立驱动**：零 Lilu 依赖、零内核硬编码偏移，直接基于 macOS 标准 `IOACPIPlatformDevice` 与 `IOPMrootDomain` API。
- **睡眠自动暂停**：接入系统电源树（`getPMRootDomain()->joinPMtree(this)`），进入睡眠时自动取消定时器，唤醒 2.5 秒后恢复。
- **低开销状态同步**：仅在系统唤醒态每 `1000 ms` 轮询一次 `LID0->evaluateInteger("_LID")`，并与 `IOPMrootDomain` 的 `AppleClamshellState` 比对；若 EC 正常工作（两者一致），驱动保持完全静默、零干预。
- **原生合盖链路**：当检测到硬件 `_LID()` 与系统 `AppleClamshellState` 不一致（即 EC 漏发 `_Q80`）时，同步向 `LID0` 发送原生 `kIOACPIMessageDeviceNotification (0x80)`，完全走 macOS 原生 `AppleACPILid` 流程（完美兼容外接显示器合盖模式、锁屏与唤醒防误触冷却期）。

## 安装与配置 / Installation (OpenCore)

1. 从 [Releases](https://github.com/KellanSo9/LidWakeFix/releases) 下载 `LidWakeFix.kext`（或自行编译），放入 `EFI/OC/Kexts/LidWakeFix.kext`。
2. 在 `EFI/OC/config.plist` 的 `Kernel -> Add` 中添加：

```xml
<dict>
    <key>Arch</key>
    <string>x86_64</string>
    <key>BundlePath</key>
    <string>LidWakeFix.kext</string>
    <key>Comment</key>
    <string>V1.0.0 | LidWakeFix.kext (Fix post-S3 lid close sleep)</string>
    <key>Enabled</key>
    <true/>
    <key>ExecutablePath</key>
    <string>Contents/MacOS/LidWakeFix</string>
    <key>MaxKernel</key>
    <string></string>
    <key>MinKernel</key>
    <string></string>
    <key>PlistPath</key>
    <string>Contents/Info.plist</string>
</dict>
```

## 启动参数 / Boot Arguments

- `-lidfixoff`：紧急禁用 `LidWakeFix.kext`（无需修改 `config.plist`）。

## 从源码编译 / Building from Source

需要 Xcode Command Line Tools 以及 [acidanthera/MacKernelSDK](https://github.com/acidanthera/MacKernelSDK)：

```bash
git clone https://github.com/acidanthera/MacKernelSDK.git
MACKERNELSDK=./MacKernelSDK ./build.sh
```

编译产物位于 `build/LidWakeFix.kext`。

## 实测环境 / Tested On

- **Machine**: RedmiBook Pro 15S 2021 (AMD Ryzen 7 5800H)
- **macOS**: macOS 15.7.7 Sequoia (Build `24G701s`, `x86_64`)
- **Verified**: 连续 3 次合盖 S3 睡眠/唤醒均正常触发原生 `Clamshell Sleep`，`WakeTime ~0.46–1.06s`，零内核异常或日志刷屏。

## License

MIT
