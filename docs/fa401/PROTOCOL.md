# FA401WV 帧格式与协议

本文档汇总面板 I²C 原始帧、Windows HID 输入/功能报告和串口/录制格式，供底层开发或替换主机端实现时参考。实现位置：面板解码见 `fa401/firmware/fa401_touchpad/fa401_precision.h`，HID 描述符见 `fa401/firmware/fa401_touchpad/fa401_report_map.h`（蓝牙）与 `fa401_usb_ptp.h`（USB），桌面解析见 `fa401/desktop/TouchTrace.cs`。

## 1. 面板 I²C 原始帧

FA401WV 面板挂在 I²C（7 位地址 `0x15`），ESP32-S3 使用 SCL = GPIO4、SDA = GPIO5，INT = GPIO13（低有效）。每次中断读取 **52 字节**，布局如下（多字节均为小端）：

| 偏移 | 长度 | 含义 |
| --- | --- | --- |
| 0–1 | 2 | 帧长度，固定 `52`（`34 00`） |
| 2 | 1 | 报告类型，固定 `0x04` |
| 3–27 | 25 | 5 个触点槽位 × 5 字节，见下表 |
| 28–29 | 2 | 面板扫描时间（u16，面板自身计时单位） |
| 30 | 1 | 本帧包含的触点记录数 `0..5` |
| 31 | 1 | 机械按键：bit0 = 1 表示按下 |
| 32–51 | 20 | 保留/填充，均为 0 |

**单个触点（5 字节）**：

| 偏移 | 长度 | 含义 |
| --- | --- | --- |
| 0 | 1 | `bits[1:0]`：bit0 = Confidence（有效接触），bit1 = Tip Switch（手指接触中）；`bits[7:4]` = 面板 Contact ID（`0..4`，同一帧内不重复）；其余位为 0 |
| 1–2 | 2 | X 坐标 u16 LE，范围 `0..4010` |
| 3–4 | 2 | Y 坐标 u16 LE，范围 `0..2443` |

- 坐标单位约 33 µm（X 方向 4010 单位对应约 13.38 cm；Y 方向 2443 单位对应约 8.14 cm）。
- 抬起判据：`Tip Switch == 0`（`flags & 0x02 == 0`）。记录器在抬指帧会保留该触点槽位一次，便于主机看到 Tip 从 1 变 0；主机解析时以第 30 字节的触点记录数为准。
- 示例（`fa401/tests/sample-trace.txt` 首帧）：

```text
34 00 04 03 AF 04 69 01 ... (20 字节填充) ... 28 00 01 00 ...
```

即长度 52、类型 4、触点 0：flags `0x03`（Confidence + Tip，ID 0），X = `0x04AF` = 1199，Y = `0x0169` = 361，扫描时间 `0x0028`，触点记录数 1，按键 0。

## 2. Windows 精密触摸板（PTP）HID 报告

蓝牙 BLE HOGP 与原生 USB 使用同一套 PTP 语义（输入报告 ID 5 的 49 字节布局逐字段一致）。

### 2.1 输入报告（Report ID = 5，载荷 49 字节）

| 偏移（载荷） | 长度 | 含义 |
| --- | --- | --- |
| 0–44 | 45 | 5 个触点 × 9 字节，见下表 |
| 45–46 | 2 | Scan Time（u16 LE，单位 100 µs） |
| 47 | 1 | Contact Count（`0..5`） |
| 48 | 1 | 按键位：bit0 = Button 1（机械按压），bit1 = Button 2，bit2 = Button 3；其余位填充 |

**单个触点（9 字节）**：

| 偏移 | 长度 | 含义 |
| --- | --- | --- |
| 0 | 1 | bit0 = Confidence，bit1 = Tip Switch，其余位填充为 0 |
| 1–4 | 4 | Contact ID（u32 LE）= 面板 Contact ID + 1（保证非 0 且同帧唯一；描述符逻辑上限 `0x7FFFFFFF`） |
| 5–6 | 2 | X（u16 LE，`0..4010`） |
| 7–8 | 2 | Y（u16 LE，`0..2443`） |

- 蓝牙发送时按面板原始速率（实机约 241.8 Hz）推送 49 字节单包，MTU 247 时无需拆包；USB 侧独立交付约 242 Hz。
- 主机侧辅助程序读取 Raw Input 时，报告首字节为 Report ID `0x05`，因此上述偏移整体 +1（触点计数在原始报告偏移 48，首个触点 X 在偏移 5–6）。

### 2.2 功能报告（Feature）

| Report ID | 长度 | 含义 | 默认/当前值 |
| --- | --- | --- | --- |
| 4 | 1 | Input Mode（`0x52`） | Windows 激活 PTP 后写为 3；0 = 未激活 |
| 6 | 1 | Function Switch（`0x57`/`0x58`） | `0x03` |
| 7 | 2 | Device Caps：{Contact Count Maximum, Pad Type}（`0x55`/`0x59`） | `{5, 0}` |
| 8 | 256 | PTPHQA 认证块（Usage Page `0xFF00`，Usage `0xC5`） | Microsoft 公开样例块，前 8 字节 `FC 28 FE 84 40 CB 9A 87` |

- 输入描述符中的 Contact Count Maximum 为 5（设备能力报告 2 字节），按键块声明 Button 1/2/3 三位 + 5 位填充；只声明 1、2 时 Windows 不会进入 Input Mode 3。
- 蓝牙 PnP：VID `0xFFFF`，PID `0x0104`，名称 `FA401 Touchpad`；HOGP 的每个 Report 特征按 Report ID 分别注册，报告映射长度 ≤ 512 字节（GATT 属性上限）。
- 历史鼠标/键盘报告映射（报告 ID 1 鼠标、4 多点、6 键盘等）仅存在于 `s3/diagnostics/` 的旧版固件中，不再作为当前固件协议。

## 3. 串口与录制格式

串口固定 115200 8N1。历史多点固件与当前固件共享的串口命令：`?` 读状态、`[` 开启原始帧采集、`]` 关闭并恢复自动模式。

- 实时串口采集行：`frame <设备毫秒数> <104 个大写十六进制字符>`（52 字节原始帧）。
- 工作台录制/回放文件（如 `fa401/tests/sample-trace.txt`）：`<ISO-8601 时间戳> frame: <52 字节空格分隔十六进制>`。
- 工作台与 `s3/test/host/fa401_gesture_tests.cpp` 都按上述 52 字节布局解析；`ptp-capture.exe` 另可保存 Windows 实际收到的 HID 报告 CSV（主机到达时间、面板扫描时间、触点计数、按钮与完整 HID 报告十六进制）。
