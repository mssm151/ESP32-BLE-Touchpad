# FA401WV 触控板（ESP32-S3 蓝牙 / USB 原生高精度触摸板）

[English summary](#english-summary)

基于 **NoLogo ESP32-S3 SuperMini** 和 **华硕 FA401WV（127 × 78 mm）玻璃触控板** 打造的无线 / 有线双模 Windows 原生精密触摸板（Windows Precision Touchpad，PTP）。**无需内核驱动、无需关闭 Secure Boot**，蓝牙与 USB 均由 Windows 系统原生接管全套多指手势；外壳 R3 支持 3D 打印。

本项目派生自 [gaowanliang/ESP32-BLE-Touchpad](https://github.com/gaowanliang/ESP32-BLE-Touchpad)（上游基于 Synaptics TM2334 PS/2 触控板，原说明保留在 [README.upstream.zh-CN.md](README.upstream.zh-CN.md) 与 [README.upstream.md](README.upstream.md)）。本分支针对 **FA401WV HID over I²C 玻璃面板** 重写了通信、原生 BLE/USB PTP 描述符、外壳 R3 及配套工具。

> **⚠ 警告：仓库中归档的 `FA401-C-2L` 载板 PCB 不建议直接制板使用。** 实板测试发现其电源/充电回路与天线等设计存在缺陷，硬件工程文件仅供存档、复核与参考；若自行复刻，建议直接参考下方**飞线/接线表**和**实板必看改造**，详情见 [FA401-C-2L 实板问题与设计缺陷记录](hardware/current/carrier/2-layer/FA401-C-2L/README.md)。

## 功能清单

- [x] **纯蓝牙 BLE HOGP 原生精密触摸板**：Windows 10/11 主动读取能力与 PTPHQA 认证块并写入 `Input Mode = 3`，系统原生处理单指移动/轻点、双指平滑滚动、双指轻点右键、捏合缩放及三/四指系统手势。实测连续滑动报告率 **241.8 Hz**，独立交付批次 **140.6 Hz**，批次间隔 P95 **8.0 ms**（连接间隔 7.5 ms）。
- [x] **原生 USB 精密触摸板与自动切换**：使用 `-UsbPtp` 构建双模固件，有线实测 **~242 Hz**（`Input Mode = 3`）；插电脑 USB 枚举成功后自动走 USB，拔线挂起或插纯充电头后自动切回蓝牙 PTP。
- [x] **按住一指 + 另一指轻点右键**：蓝牙与 USB 共用完全一致的 49 字节 5 指输入报告（Report ID 5），由 Windows 辅助程序 [`fa401/tools/fa401-gesture.cs`](fa401/tools/fa401-gesture.cs) 读取原始报告并注入右键，桌面与任务栏均可用且不移动指针。
- [x] **电池电量上报与蓝牙 OTA**：GPIO1 经分压采样并做 3:1 指数平滑滤波（实板校准 `1027‰`，4.20 V = 100%），插线充电实时更新；支持通过 BLE 双分区安全 OTA 升级（90 秒试运行自动回退保护）。
- [x] **3D 打印外壳 R3**：保留华硕原装钢背板与机械微动，提供参数化源码与四件水密 STL。

## 认识 FA401WV 触控板与接线

### 面板规格

- **来源型号**：华硕 **TUF Gaming A14 (2024) / FA401WV** 拆机玻璃触控板总成（**127 × 78 mm**，配件料号常见 `04060-03090200`，保留原装钢背板与底部中央机械微动 `S1`）。
- **主控与接口**：FocalTech `FMC6772XXX`（`2024/1/17 Ver.3.0`，芯片字样 `FT3438HRQ4802JN03`，原机 ACPI `ASUF1208`），**3.3 V HID over I²C**，7 位地址 **`0x15`**（VID/PID `2808:0218`），原始扫描约 **240 Hz**，52 字节 5 指多点报告（逻辑坐标 X: `0–4010`、Y: `0–2443`）。与上游 TM2334 的 PS/2 接口完全不同。

<p align="center">
  <a href="assets/fa401/fa401-pinout-back.webp"><img src="assets/fa401/fa401-pinout-back.webp" alt="FA401WV 背面 PCB 与丝印全貌" width="520"></a>
</p>

<p align="center"><em>FA401WV 背面 PCB 全貌（丝印 FocalTech FMC6772XXX Ver.3.0 与底部机械微动 S1）。</em></p>

<p align="center">
  <a href="assets/fa401/fa401-pinout-zoom.webp"><img src="assets/fa401/fa401-pinout-zoom.webp" alt="FA401WV 背面测试焊盘丝印特写：INT、GND、SDA、VDD、SCL、ESD_GND、RST、LID_CLOSE" width="520"></a>
</p>

<p align="center"><em>背面测试焊盘丝印特写，直接按丝印飞线焊接到圆形测试焊盘即可。</em></p>

### ESP32-S3 SuperMini 接线表

**FA401WV 接线以背面丝印测试焊盘为准**（见上方特写图）；ESP32 侧 I²C 采用开漏软件驱动并**关闭内部上拉**。

| 信号 | 触控板背面测试焊盘 | ESP32-S3 SuperMini 引脚 | 说明 |
| --- | --- | --- | --- |
| `VDD` | **`VDD`** | **`3V3`** | 需稳定 3.3 V；低于 ~3.1 V 会导致触控不灵敏 |
| `GND` | **`GND`** | **`GND`** | 全板工作地共地 |
| `SCL` | **`SCL`** | **`GPIO4`** | I²C 时钟，开漏，关闭内部上拉 |
| `SDA` | **`SDA`** | **`GPIO5`** | I²C 数据，开漏，关闭内部上拉 |
| `INT`（低有效） | **`INT`** | **`GPIO13`** | 低电平触发读取 52 字节帧 |
| `ESD_GND` / `RST` / `LID_CLOSE` | 对应丝印焊盘 | 悬空 | `ESD_GND` 视屏蔽地通断按需处理；`RST`、`LID_CLOSE` 不接 |
| 电池电量采样 | 开关后电池正极 `VBAT_SW` | **`GPIO1`** | 经 **220 kΩ（上）/ 100 kΩ（下）** 分压中点接入，并 **100 nF** 电容到 GND |
| 外部 USB 检测（可选） | `USB_OK` 比较器输出 | **`GPIO6`** | 高电平表示外部 USB 供电；仅直连 SuperMini 原口时可留空 |

> 面板详细通信时序、I²C 寄存器与 52 字节帧结构见 [docs/fa401/PROTOCOL.md](docs/fa401/PROTOCOL.md) 与 [s3/diagnostics/fa401_probe/README.md](s3/diagnostics/fa401_probe/README.md)。

### 实板必看的两处硬件改造（避坑指南）

1. **解决 SuperMini 电池放电 0.8 V 压降（关键）**
   - NoLogo ESP32-S3 SuperMini 内部用于电池供电隔离的 `PD1` 是小信号肖特基 **`BAT54WS`**（额定仅 200 mA）。在蓝牙 + 触控板 80–120 mA 持续负载下，实测其压降高达 **0.8 V**（电池 4.0 V 时模块 `5V` 仅剩 3.2 V，`3V3` 跌至 ~3.0 V，导致触控明显不灵敏）。
   - **改法**：在开关后的电池正极 **`B+`（阳极，无色带）** 与模块 **`5V` 引脚（阴极，有色带）** 之间，同向并联（或直接替换 `PD1` 为）一颗 **1 A 低压降肖特基二极管**（如 **`PMEG2010EA`** / `B5817WS` / `SS14`）。实测电池 4.0 V 时模块 `5V` 从 3.2 V 抬升至 **3.7 V**，`ME6211C33` 稳压恢复 3.30 V；插 USB 充电时二极管反向截止，充电仍正常走 TP4054。**切勿用导线直接短接，否则插 USB 时 5 V 会直灌锂电池。**
2. **外接 2.4 GHz 天线避免钢背板屏蔽**
   - 合壳后华硕原装钢背板和电池正好盖在 SuperMini 红色陶瓷天线上方，会导致蓝牙信号显著衰减。
   - **改法**：拆掉模块板载红色陶瓷天线，焊上一块 **8 dBi、14 × 48 mm 双频段（2.4 G / 5 G）PCB 天线**（同轴芯线接 RF 馈电端、屏蔽网就近接地，裸露分叉 ≤3 mm），做好绝缘后贴在远离钢背板和电池的树脂外壳内壁。无源天线不增加芯片发射功耗，默认发射功率即可稳定使用。

### 物料清单（BOM）

| 数量 | 部件 | 选型与装配要点 |
| ---: | --- | --- |
| 1 | 主控板 | **NoLogo ESP32-S3 SuperMini（FH4R2，4 MB Flash）**，带 USB-C 与 TP4054 单节充电电路，不焊排针 |
| 1 | 触控板 | **华硕 FA401WV（TUF A14 2024）127 × 78 mm 玻璃触控板总成**，保留原装钢背板与机械微动 |
| 1 | 锂电池 | 单节 4.2 V 满充、带保护板的软包锂电池 |
| 1 | 电源开关 | 拨动开关（控制电池通断；开关 ON 才可电池供电与充电） |
| 1 | 低压降肖特基二极管 | **PMEG2010EA**（SOD-323，或 `B5817WS` / `SS14`），并联在 `B+ → 5V` 消除 `BAT54WS` 压降 |
| 1 | 外接 2.4 GHz 天线 | **8 dBi、14 × 48 mm 双频段 PCB 天线**（配同轴馈线，贴装于外壳非金属内壁） |
| 各 1 | 220 kΩ、100 kΩ 电阻 + 100 nF 电容 | 电池电量分压滤波（`GPIO1`），按 0.1% 或 1% 精度选型 |
| 1 套 | 3D 打印外壳 R3 | 上框、支撑环、59 mm 底壳、开关滑帽共四件（见 [外壳 R3 目录](hardware/current/carrier/2-layer/FA401-C-2L-OEM-SLA-r3/README.md)） |
| 6 + 6 | 合壳紧固件 | **6 颗 M2 方形螺母**（`4.0 × 4.0 mm`，厚 1.2 或 1.6 mm）+ **M2 × 12 / 16 / 22 mm 沉头螺丝各 2 颗** |

## 编译、烧录与使用

完整开发说明见 [`fa401/README.md`](fa401/README.md)。固件使用 Arduino CLI 和 Arduino-ESP32 **3.3.12**，在 PowerShell 7 中构建：

```powershell
cd fa401
./build.ps1 -Target Firmware          # 蓝牙 BLE 原生 PTP
./build.ps1 -Target Firmware -UsbPtp  # USB + 蓝牙双模原生 PTP（推荐）
./build.ps1 -Target Desktop           # Windows 调试工作台
./build.ps1 -Target Test              # 宿主回归测试
```

- **配对使用**：烧录后在 Windows 蓝牙设置中配对 **FA401 Touchpad** 即可作为原生高精度触控板使用，无需安装任何驱动。
- **蓝牙 OTA 升级**：后续更新可通过 [`fa401/tools/fa401_ota.py`](fa401/tools/fa401_ota.py) 直接无线刷写备用槽并自动校验回退：

```powershell
python tools/fa401_ota.py status
python tools/fa401_ota.py upload build/fa401_touchpad.ino.bin
```

- **按住一指 + 另一指轻点右键（主机辅助）**：

```powershell
csc /nologo /target:winexe /out:build\fa401-gesture.exe tools\fa401-gesture.cs /r:System.Windows.Forms.dll /r:System.Drawing.dll
build\fa401-gesture.exe build\fa401-gesture.log
```

## 外壳 R3 打印与装配

最新一版外壳（**R3**）的可编辑参数化源码和四件水密 STL 位于 [`hardware/current/carrier/2-layer/FA401-C-2L-OEM-SLA-r3/`](hardware/current/carrier/2-layer/FA401-C-2L-OEM-SLA-r3/README.md)：

- **四件 STL**：`Top-frame.stl`（上框，玻璃开口 `126.50 × 77.90 mm` R0.80，内置 6 处 M2 方螺母座）、`OEM-support-ring.stl`（支撑环，S1 台阶 Z=2.25 mm、弹片支撑面 Z=3.75 mm）、`OEM-Base-59mm.stl`（底壳）、`Switch-slider.stl`（开关滑帽）。
- **重新生成与干涉校验**：在 R3 目录运行 `python -B build.py`（依赖 `numpy`、`trimesh`、`manifold3d`、`shapely`、`scipy`），自动输出 STL 并执行 276 项装配干涉检查。

## 仓库结构

| 路径 | 内容 |
| --- | --- |
| `fa401/` | FA401 固件、Windows 工具（调试工作台、BLE OTA、右键辅助）、测试与构建脚本 |
| `docs/fa401/PROTOCOL.md` | 帧格式与协议：面板 I²C 帧、PTP HID 报告、串口与录制格式 |
| `hardware/current/carrier/2-layer/FA401-C-2L/` | FA401-C-2L 双层基础载板工程与实板缺陷记录（仅供参考，不建议制板） |
| `hardware/current/carrier/2-layer/FA401-C-2L-OEM-SLA-r3/` | 最新外壳 R3 可编辑参数化源码与四件 STL |
| `hardware/enclosure/`、`hardware/wiring/` | 上游 TM2334 外壳与 S3 接线资料 |
| `s3/`、`src/`、`lib/` | 上游 PlatformIO 工程与历史诊断固件（含 `s3/diagnostics/fa401_probe` 接线与逆向记录） |
| `README.upstream.md`、`README.upstream.zh-CN.md` | 上游原始说明（中/英文） |

Gerber、固件 `.bin`、开发工具包与大体积图片不提交到 Git，随 Releases 发布或按文档从源码生成。

## 许可与致谢

派生自 [gaowanliang/ESP32-BLE-Touchpad](https://github.com/gaowanliang/ESP32-BLE-Touchpad)，沿用上游的 MIT 许可和相关署名；详见 [LICENSE](LICENSE)、[fa401/LICENSE](fa401/LICENSE)、[hardware/LICENSE](hardware/LICENSE) 与 [NOTICE.md](NOTICE.md)。

## English summary

This repository adapts an **ASUS FA401WV (TUF Gaming A14, 127 × 78 mm)** glass touchpad (FocalTech HID over I²C, 7-bit address `0x15`, silkscreened backside test pads: `VDD`→3.3 V, `GND`→GND, `SCL`→GPIO4, `SDA`→GPIO5, `INT`→GPIO13) to a **NoLogo ESP32-S3 SuperMini**. It exposes a **native Windows Precision Touchpad** over both **Bluetooth LE (HOGP, ~241.8 Hz)** and **USB (~242 Hz)** with automatic USB/BLE fallback—no kernel driver required and Secure Boot stays enabled. A small Windows helper (`fa401/tools/fa401-gesture.cs`) adds "hold one finger, tap another" right-click for both BLE and USB. Hardware notes include bypassing the SuperMini's high-drop `BAT54WS` diode (`PD1`) with a 1 A low-Vf Schottky (`PMEG2010EA`) and using an external 2.4 GHz PCB antenna to clear the steel backing plate. **Warning: the archived `FA401-C-2L` PCB is not recommended for fabrication** due to recorded hardware defects (see [FA401-C-2L defect record](hardware/current/carrier/2-layer/FA401-C-2L/README.md)); the latest parametric R3 enclosure sources and four STLs are included under `hardware/current/carrier/2-layer/FA401-C-2L-OEM-SLA-r3/`.
