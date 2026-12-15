# FA401WV 触控板（ESP32-S3 蓝牙 / USB 精密触摸板）

[English summary](#english-summary)

把华硕 FA401WV 的 127 × 78 mm 玻璃触控板通过 NoLogo ESP32-S3 SuperMini 接到 Windows，作为系统原生的精密触摸板（Windows Precision Touchpad，PTP）使用，无需内核驱动、无需关闭 Secure Boot。项目派生自 [gaowanliang/ESP32-BLE-Touchpad](https://github.com/gaowanliang/ESP32-BLE-Touchpad)，上游的 TM2334 固件、外壳和说明保留在仓库中（见 [README.upstream.md](README.upstream.md)）。

> **⚠ 警告：本项目的 PCB 不建议使用。** 实板测试发现电源/充电回路与天线等设计存在缺陷，硬件资料仅供存档、复核与参考，详见 [FA401-C-2L 实板问题与设计缺陷记录](hardware/current/carrier/2-layer/FA401-C-2L/README.md)。

## 功能状态

- **蓝牙 BLE HOGP 原生 PTP**：Windows 主动写入 Input Mode 3，系统接管单指移动、轻点、双指滚动、双指轻点右键，以及三/四指系统手势。实机连续滑动约 241.8 Hz，独立交付批次约 140.6 Hz。
- **USB 原生 PTP**：通过 `-UsbPtp` 构建，作为有线精密触摸板使用（Input Mode 3，约 242 Hz）。
- **按住一指 + 另一指轻点右键**：Windows 没有这个原生手势，由 Windows 辅助程序 [`fa401/tools/fa401-gesture.cs`](fa401/tools/fa401-gesture.cs) 读取原始报告后注入右键；桌面和任务栏均可用，不移动指针。
- **硬件基线**：FA401-C-2L 双层基础载板（仅供参考，**不建议制板使用**，见上方警告与实板问题记录）。
- **说明**：这是台架/DIY 项目；硬件资料存在已记录的设计缺陷，装壳后的射频稳定性、续航与部分首件检查仍未完成验证。

## 仓库结构

| 路径 | 内容 |
| --- | --- |
| `fa401/` | FA401 固件、Windows 工具（调试工作台、OTA、按键辅助）、测试与构建脚本 |
| `docs/fa401/PROTOCOL.md` | 帧格式与协议：面板 I²C 帧、PTP HID 报告、串口与录制格式 |
| `hardware/current/` | 当前硬件基线：FA401-C-2L 双层基础载板工程源文件、装配资料、BOM 与电源文档（仅供参考，不建议使用）；最新外壳 R3 的可编辑源码与四件 STL |
| `hardware/enclosure/`、`hardware/wiring/` | 上游 TM2334 外壳与 S3 接线资料 |
| `s3/`、`src/`、`lib/` 等 | 上游 PlatformIO 工程与历史诊断固件 |
| `README.upstream.md`、`README.upstream.zh-CN.md` | 上游原始说明（中文） |

Gerber、固件 `.bin`、开发工具包、其他打包交付物与图片不提交到 git，随 Releases 发布或按文档从源码生成；最新外壳 R3 的可编辑源码与四件 STL 已包含在仓库中。

## 快速开始

固件与 Windows 工具的完整说明见 [`fa401/README.md`](fa401/README.md)。固件使用 Arduino CLI 和 Arduino-ESP32 3.3.12 构建：

```powershell
cd fa401
./build.ps1 -Target Firmware          # 蓝牙 BLE 原生 PTP（默认）
./build.ps1 -Target Firmware -UsbPtp  # USB 原生 PTP + 蓝牙双模
./build.ps1 -Target Desktop           # Windows 调试工作台
```

硬件装焊请先阅读 [FA401-C-2L 载板说明与实板问题记录](hardware/current/carrier/2-layer/FA401-C-2L/README.md) 与 [制板与安装说明](hardware/current/carrier/2-layer/制板与安装说明.txt)；**注意：本项目的 PCB 存在已记录的设计缺陷，不建议制板使用**。

## 文档

- [帧格式与协议（PROTOCOL）](docs/fa401/PROTOCOL.md)：面板 I²C 帧、PTP HID 报告、串口/录制格式
- [FA401 开发工程说明](fa401/README.md)
- [硬件总览](hardware/README.zh-CN.md)
- [FA401-C-2L 载板说明与实板问题记录](hardware/current/carrier/2-layer/FA401-C-2L/README.md)
- [FA401-C-2L 外壳 R3（可编辑源码与 STL）](hardware/current/carrier/2-layer/FA401-C-2L-OEM-SLA-r3/README.md)
- [制板与安装说明](hardware/current/carrier/2-layer/制板与安装说明.txt)
- [充电与 USB 取电](hardware/current/carrier/Charging.zh-CN.md)
- [上游原始说明（中文）](README.upstream.zh-CN.md)

## 许可与致谢

派生自 [gaowanliang/ESP32-BLE-Touchpad](https://github.com/gaowanliang/ESP32-BLE-Touchpad)，沿用上游的 MIT 许可和相关署名；详见 [LICENSE](LICENSE)、[fa401/LICENSE](fa401/LICENSE)、[hardware/LICENSE](hardware/LICENSE) 与 [NOTICE.md](NOTICE.md)。

## English summary

This is a fork of [gaowanliang/ESP32-BLE-Touchpad](https://github.com/gaowanliang/ESP32-BLE-Touchpad) that adapts the ASUS FA401WV 127 × 78 mm glass touchpad (Synaptics-compatible panel over I²C) to an ESP32-S3 SuperMini. It exposes a native Windows Precision Touchpad over both Bluetooth HOGP and USB (no kernel driver, Secure Boot stays on), provides a small Windows helper for the "hold one finger, tap another" right-click, and includes the FA401-C-2L two-layer base carrier design sources plus the latest R3 printable enclosure (editable parametric sources and four STLs) for reference. **Warning: the PCB design is not recommended for use** due to recorded hardware design defects; see the [FA401-C-2L defect record](hardware/current/carrier/2-layer/FA401-C-2L/README.md) (Chinese). See [fa401/README.md](fa401/README.md) and [docs/fa401/PROTOCOL.md](docs/fa401/PROTOCOL.md) (Chinese) for build instructions and frame/protocol definitions.
