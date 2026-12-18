# FA401 触控板开发工程

本目录是 FA401WV 派生项目的固件、Windows 工具和测试。固件运行在连接华硕 FA401WV 面板的 ESP32-S3 SuperMini 上，向 Windows 提供原生精密触摸板（PTP）：默认构建通过蓝牙 BLE HOGP 提供 PTP；加 `-UsbPtp` 时同时提供原生 USB PTP。桌面工作台用于观察、录制和回放触点，只在调试时打开。

项目整体说明与硬件基线见仓库根 [README.md](../README.md)，帧格式与协议见 [docs/fa401/PROTOCOL.md](../docs/fa401/PROTOCOL.md)。

## 快速上手

1. 在 PowerShell 7 中构建（输出在 `build/`）：
   - `./build.ps1 -Target Desktop`：Windows 调试工作台 `FA401-Workbench.exe`
   - `./build.ps1 -Target Firmware`：蓝牙原生 PTP 固件
   - `./build.ps1 -Target Firmware -UsbPtp`：USB + 蓝牙双模原生 PTP 固件
   - `./build.ps1 -Target Capture`：`ptp-capture.exe`、`ptp-mode.exe` 采样工具
   - `./build.ps1 -Target Test`：宿主回归测试
2. 双击 `build/FA401-Workbench.exe`。未连接板子时点 **打开回放**，选择 `tests/sample-trace.txt`（两段实机记录，共 23 帧）。
3. 实时调试：用 USB 线接 SuperMini 原装 Type-C，选择对应 COM 口，点 **连接 → 显示实时触点**；**录制** 保存原始报告。停止实时触点或正常断开后，固件恢复由主机选择模式。
4. 日常使用只需在 Windows 蓝牙设置中配对 **FA401 Touchpad**，不用打开工作台。
5. 仅连接蓝牙时，在窗口确认目标蓝牙地址，点 **录制蓝牙 30 秒** 并选择新 CSV 文件，操作后自动回放 Windows 收到的报告。`ptp-capture.exe` 需与工作台同目录。

## 调整光标灵敏度

蓝牙连好后打开开发工具。**单指灵敏度**滑条范围为 **25%–250%**，每格 5%，初始值 100%。选择数值并点 **应用到触控板**，程序会从设备读回确认；点 **恢复 100%** 可恢复默认。设置保存在 SuperMini 的 NVS（命名空间 `fa401-input`，键 `gain`）。

使用 USB 时，在工具里选 SuperMini 对应串口，点 **连接** 再用同一滑条；已连接串口时优先走 USB。串口命令为 `~` 查询或 `~150` 写入 150%，均以换行结束。

该设置影响固件内置的鼠标兼容模式；启用原生 PTP 后，指针速度与手势由 Windows 触摸板设置控制。独立命令行也能读写，例如 `build/ptp-mode.exe <device-mac> gain` 和 `build/ptp-mode.exe <device-mac> gain 150`（旧版本放在 `bin/`）。

## 手势分工

| 操作 | 由谁处理 |
| --- | --- |
| 单指移动、轻点、双指滚动、双指轻点右键、三/四指系统手势 | Windows 原生 PTP 栈（蓝牙 HOGP 与 USB 均会自动写入 Input Mode 3） |
| 按住一指 + 另一指轻点右键 | 主机侧 `tools/fa401-gesture.cs` 读取报告 ID 5 后注入右键，桌面和任务栏可用 |
| 历史鼠标/键盘固件（`s3/diagnostics/`） | 固件内置手势：移动、轻点、滚动、缩放、三/四指快捷键与锚指右击 |

`fa401-gesture.cs` 的构建与运行：

```powershell
csc /nologo /target:winexe /out:build\fa401-gesture.exe tools\fa401-gesture.cs /r:System.Windows.Forms.dll /r:System.Drawing.dll
build\fa401-gesture.exe build\fa401-gesture.log
```

## 固件变体与协议

面板 I²C 原始帧、PTP HID 报告与串口/录制格式的完整定义见 [docs/fa401/PROTOCOL.md](../docs/fa401/PROTOCOL.md)。


- 当前报告映射为原生 PTP：输入报告 ID 5，49 字节单包 5 触点（flags、32 位 Contact ID、X、Y u16），另含扫描时间（100 µs 单位）、触点计数与按键位。蓝牙与 USB 的输入布局逐字节一致，蓝牙描述符见 `firmware/fa401_touchpad/fa401_report_map.h`，USB 描述符见 `fa401_usb_ptp.h`。
- 功能报告：ID 4 为 Input Mode，6 为 Function Switch，7 为 Device Caps（Contact Count Maximum = 5），8 为 256 字节 PTPHQA 认证块。Windows 会主动把 Input Mode 设为 3。
- 蓝牙名称为 **FA401 Touchpad**（PNP PID `0x0104`），按面板速率推送（实机约 241.8 Hz，独立交付批次约 140.6 Hz）；连接间隔为 7.5 ms 时每个窗口稳定携带 1–2 包。
- `-UsbPtp` 构建使用 `USBMode=default`，同时保留 `CDCOnBoot=cdc` 以便使用串口和 OTA；拔掉 USB 线后自动回退到蓝牙 PTP。
- 旧版鼠标/键盘报告映射与测试回归保留在 `s3/diagnostics/` 和 `s3/test/host/`，用于追溯早期 125 Hz 鼠标基线。

## 从源码构建

在本目录打开 PowerShell 7。桌面工具使用 Windows 自带的 .NET Framework 4.x C# 编译器和 WinForms；固件使用 Arduino CLI、Arduino-ESP32 **3.3.12** 和核心自带的 BLE 库；测试另需 PATH 中的 `g++`。

```powershell
./build.ps1 -Target Desktop
./build.ps1 -Target Capture
./build.ps1 -Target Firmware          # 蓝牙原生 PTP
./build.ps1 -Target Firmware -UsbPtp  # USB + 蓝牙双模原生 PTP
./build.ps1 -Target Test
```

自定义工具链时传 `-ArduinoCli <exe>`、`-ArduinoConfig <yaml>`，输出位置用 `-OutDir`。源码入口为 `firmware/fa401_touchpad/fa401_touchpad.ino`。请用构建脚本生成固件：它会从安装的 3.3.12 核心复制 BLE 库到构建目录，修正同一 HID 服务中多条 `0x2A4D` 报告的注册，并通过编译标记校验实际选用的库。板型为 ESP32S3 Dev Module，4 MB、DIO、默认双 OTA 分区、Hardware CDC and JTAG、USB CDC On Boot 启用。SCL、SDA、INT 分别为 GPIO4、5、13，触控板由 3.3 V 供电。

## 蓝牙升级已配对的 SuperMini

OTA 客户端在 `tools/fa401_ota.py`，需要 Python 3.11+。建议在干净的虚拟环境中先安装 `tools/requirements-windows.txt`。设备所有者凭据默认保存在本机 `fa401/.credentials/fa401-ota.json`，该目录由 `.gitignore` 排除，不纳入版本库；也可用 `--key-file` 指向其他文件。新设备或凭据缺失时，通过原装 Type-C 用 `key <串口号>` 读取并写入。

```powershell
$python = 'python'
& $python -m pip install -r tools/requirements-windows.txt
& $python tools/fa401_ota.py key <串口号>      # 仅在凭据缺失时执行
& $python tools/fa401_ota.py status
& $python tools/fa401_ota.py upload build/fa401_touchpad.ino.bin
```

E 版由 ESP32 自行管理 OTA 的蓝牙断开与恢复。升级提交后由旧镜像处理断开，E 版作为新镜像时，在试运行启动后等待 10 秒再初始化 BLE。此间设备暂时不可见，请保持供电。首次从 C 升至 E 时，只有重启后的延迟生效。普通冷启动与日常唤醒不增加等待。电脑端无需切换蓝牙。

仅应用镜像 `.ino.bin` 用于 OTA。客户端校验镜像、写备用槽、核对运行摘要，并在 90 秒试运行窗口内确认；若新程序没有收到有效确认，原有回退机制会恢复上一槽。首次更换 HID 描述符后，若 Windows 仍只显示旧的蓝牙设备，可在蓝牙设置中移除 FA401 Touchpad 再重新配对。

## 下一位开发者从哪里改

| 文件 | 职责 |
| --- | --- |
| [fa401_touchpad.ino](firmware/fa401_touchpad/fa401_touchpad.ino) | 面板初始化、GPIO13 中断、读取 0x15、USB/蓝牙 PTP 与兼容路径切换、串口命令 |
| [fa401_usb_ptp.h](firmware/fa401_touchpad/fa401_usb_ptp.h) | 原生 USB PTP 描述符、功能报告、Input Mode 与 HID 注册 |
| [fa401_report_map.h](firmware/fa401_touchpad/fa401_report_map.h) · [Fa401BleMouse.h](firmware/fa401_touchpad/Fa401BleMouse.h) | 蓝牙 PTP 报告映射、GATT 输入/功能报告、BLE 发送与拥塞处理 |
| [fa401_precision.h](firmware/fa401_touchpad/fa401_precision.h) | 解包面板、触点有效性、锚指右击识别与旧版报告打包 |
| [fa401_gestures.h](firmware/fa401_touchpad/fa401_gestures.h) · [fa401_swipe.h](firmware/fa401_touchpad/fa401_swipe.h) | 旧版鼠标模式的移动、轻点、滚动、缩放与多指快捷键 |
| [桌面界面](desktop/Program.cs) · [帧格式与解码](desktop/TouchTrace.cs) | 串口采集、录制、回放与触点绘制 |
| [fa401-gesture.cs](tools/fa401-gesture.cs) | 主机侧"按住 + 轻点"右键：Raw Input 解析、手势判定、SendInput 注入 |
| [固件回归](tests/precision.cpp) · [电脑端回归](tests/TraceTest.cs) | 报告长度、触点解码、右击触发与排除条件、实机记录格式往返 |

## 调试与采集

串口为 115200。当前 PTP 固件向 Windows 提供原生触摸板；历史多点固件的串口命令 `?` 读状态，`[` 开启多点采集，`]` 关闭并恢复自动模式。正常采集每行是 `frame <设备毫秒数> <104个十六进制字符>`；52 字节 I²C 帧中第 3–27 字节是五组触点，第 28–29 字节为扫描时刻，第 30 字节是含抬起记录的触点记录数，第 31 字节是机械按键，索引从 0 起。

Windows 上可按蓝牙地址检查 HID 集合和输入（地址替换为你的设备）：

```powershell
./tools/inspect-device.ps1 -Address '<device-mac>'
./build/ptp-mode.exe <device-mac>
./build/ptp-capture.exe <device-mac> 30 ./capture-01.csv
& python tools/analyze_capture.py ./capture-01.csv
```

在桌面工具中点 **打开回放** 并选择 CSV。CSV 保留主机到达时间、面板扫描时间、触点计数、按钮和完整 HID 报告；安装开发包时工具位于 `bin/`。

当前开发版 OTA 服务 UUID 以 `3fac2001` 开头，排在 HID 服务之前；客户端也支持原鼠标固件 `3fac0001` 和中间调试版 `3fac1001`。执行 `status` 可读到模式、触点订阅、已解码扫描数、发包数和右击次数；`fingers_mask` 的第 n 位表示曾观察到 n 指同时接触，计数从本次开机起累积。

## 验收记录

历史鼠标基线：Windows 独立计数器捕获 914 条位移，触点工具记录 1739 包、最多 3 指、4 次完整右键按下及释放；灵敏度设置与 NVS 读写经蓝牙和 USB 串口交叉验证。

原生 PTP 基线：2026-12-12 实机确认蓝牙 BLE HOGP 与原生 USB PTP 均被 Windows 识别为精密触摸板（Input Mode = 3）；蓝牙 241.8 Hz，桌面与任务栏的"按住 + 轻点"右键均可用。
