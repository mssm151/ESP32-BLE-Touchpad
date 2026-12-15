# FA401WV 蓝牙触控板原型

ESP32-S3 读取 FA401WV 的触点坐标，在板上识别手势，向电脑发送标准蓝牙 HID 鼠标报告。沿用[已验证的接线与供电](../fa401_probe/README.md)。这个版本共用诊断固件的 I²C 通信代码。

| 触控板操作 | 电脑收到的输入 | 验证情况 |
| --- | --- | --- |
| 单指滑动 | 相对鼠标移动 | 回放 23 帧真实采样，产生 15 次指针移动 |
| 单指轻点、双指轻点 | 左键单击、右键单击 | 合成报告测试通过，含双指先后抬起 |
| 双指上下、左右滑动 | 纵向、横向滚轮 | 合成位移测试通过；现有双指实测样本的位移较小 |
| 按住面板物理按钮并单指滑动 | 按住左键拖动，松开时释放 | 按钮按下、移动和释放的合成序列通过，待实按确认 |

### 构建和使用

#### FA401-C 蓝牙升级（4 MB SuperMini，Windows）

首次经模块原装 Type-C 安装下方 **4 MB** 载板构建，使用 `USBMode=hwcdc,CDCOnBoot=cdc`。若模块的 5V 半孔接到载板 SYS，使用原装口时断开电池供电与载板 J3 的外部电源。以后只要触控板有稳定供电，就能用蓝牙更新应用。鼠标维持原生模式及 7.5 ms 发送周期。升级写 Flash 期间会影响实时输入，提交成功后会重启一次。

在仓库根目录用 PowerShell 7 执行。把 COM16 换成 Windows 显示的模块原装口。首次从该口读取本机的升级凭据后妥善保存，另一台电脑可通过安全方式复制该文件。先在 Windows 蓝牙设置中配对 **FA401 Touchpad**。

```powershell
$py = 'python'
$tool = 's3/diagnostics/fa401_mouse/tools/fa401_ota.py'
$cred = Join-Path $env:LOCALAPPDATA 'fa401-ota-owner.json'
& $py -m pip install pyserial 'bleak==2.1.1'
& $py $tool --key-file $cred key COM16
& $py $tool --key-file $cred status
& $py $tool --key-file $cred upload build/fa401-c/fa401_probe.ino.bin
```

上传文件选 **fa401_probe.ino.bin**。上传工具检查带试运行保护的 S3 应用，并分块写入备用槽。收到设备校验的 SHA-256 后才切换启动槽。新固件首次启动时给电脑 90 秒，电脑经蓝牙核对实际启动槽和运行镜像摘要，再用本机密钥确认。看到 `trial confirmed` 即成功，可关闭上传工具。

| 发生的情况 | 设备行为 |
| --- | --- |
| 传输中断、镜像校验失败 | 原槽继续提供鼠标和 OTA 服务。重新运行上传命令会覆盖备用槽中的未完成镜像。 |
| 已切换，新固件在确认前复位 | 支持回退的 bootloader 在下次启动时选择上一次有效槽。 |
| 电脑掉线、新固件的 OTA 服务起不来，或未收到有效确认 | 试运行超时后设备重启，回到上一次有效槽。等待它重新出现，再查 `status`。 |
| 确认成功 | 新槽成为正常运行槽，旧槽自动供下次升级擦写。两个应用槽轮换使用。 |

首次使用需搭配启用回退的 bootloader（本机沿用已实测的 4 MB 分区与 bootloader）。上述保护取决于至少一个有效固件槽和正常的 Flash、供电。原装 Type-C 可用于整板恢复，升级密钥与配对信息保存在 NVS。

#### 早期 16 MB 台架

以下构建用于早期 16 MB 台架。4 MB SuperMini 使用下方「FA401-C 载板电量」中的构建命令。两者共用 Arduino-ESP32 3.3.12 与诊断固件入口。

```powershell
arduino-cli compile --fqbn 'esp32:esp32:esp32s3:FlashSize=16M,FlashMode=dio,CDCOnBoot=default' --library s3/diagnostics/fa401_mouse --build-property 'compiler.cpp.extra_flags=-DFA401_BLE_MOUSE' s3/diagnostics/fa401_probe
```

省略 `--library` 和 `--build-property` 可构建原串口诊断模式。蓝牙版上电后自动广播 **FA401 Touchpad** 并初始化触控板，电脑可在“添加蓝牙设备”中选择这个名称。串口 115200 可查看 `watch ready` 或初始化失败原因。配对后宜先验证单指移动及双指滚动，再试轻点和物理按住拖动。

通过 ESP32-S3 原生 USB 口看蓝牙版日志时，把上面命令中的 `CDCOnBoot=default` 改为 `USBMode=hwcdc,CDCOnBoot=cdc`。打开该串口后发送 `?` 可读取 GPIO 电平、触控初始化状态、当前硬件 I²C 时钟和 BLE 连接间隔。发送大写 `T` 会重新初始化触控板，随后从 100 kHz 档开始校验读取时序。

### 复核和后续开发

#### FA401-C 载板电量

带 R21、R22、C11 的载板用 `FA401_C_BATTERY` 构建。GPIO1 读 220 kΩ／100 kΩ 分压，取 12 次已校准 ADC 读数的平均值。每 30 秒按上游电压表线性插值，有效结果发生变化时通过 BLE Battery Level 上报。采样比例可用 `TOUCHPAD_BATTERY_CAL_PERCENT` 按实测电池电压校准。

| 电压（V） | 3.300 | 3.550 | 3.700 | 3.800 | 4.000 | 4.248 |
| --- | --- | --- | --- | --- | --- | --- |
| 显示（%） | 0 | 5 | 20 | 50 | 80 | 100 |

3.20 V 显示 0%，4.20 V 显示 96%。测值小于 2.850 V 或大于 4.350 V 时跳过上报。USB_OK 有效时冻结最后一次有效读数，从 USB 冷启动时等待电池读数。拔线、改由电池稳定供电 0.5 秒后重新采样。这样拔掉电池或把开关拨到 OFF 时，充电芯片的 BAT 检测脉冲不会成为新的电量。这张表仅用于显示。4.248 V 是上游的显示刻度，充电仍由载板的 4.2 V 充电芯片和电池包保护电路控制。[上游换算代码](https://github.com/gaowanliang/ESP32-BLE-Touchpad/blob/2e4f8619e50bf434289f2b85d9606f9432a8c534/s3/src/device.cpp#L471-L493)

带 4 MB Flash 的 SuperMini 在仓库根目录使用以下构建参数。

```powershell
arduino-cli compile --fqbn 'esp32:esp32:esp32s3:FlashSize=4M,PartitionScheme=default,FlashMode=dio,USBMode=hwcdc,CDCOnBoot=cdc' --library s3/diagnostics/fa401_mouse --build-property 'compiler.cpp.extra_flags=-DFA401_BLE_MOUSE -DFA401_IRQ_BENCH -DFA401_FAST_NATIVE_DEFAULT -DFA401_C_BATTERY' --output-dir build/fa401-c s3/diagnostics/fa401_probe
```

2026-12-04 已分别编译串口诊断版和蓝牙鼠标版，并校验蓝牙应用镜像的 ESP32-S3 芯片标识、分区容量和内置 SHA-256。此阶段的手势测试在电脑端离线运行。

同日 19:08 已将蓝牙版写入 COM9 上的 ESP32-S3 v0.2，应用地址为 `0x10000`，写入校验通过。重启后串口依次出现 `BLE advertising: FA401 Touchpad`、`reset: irq=1 reply=00 00 OK` 和 `watch ready`。模式回读为零，固件按前述流程重新设置模式并等待读取触点。电脑端配对、指针、点击和滚动的体验待实际操作确认。

[手势处理](fa401_gestures.h)按 Contact ID 跟踪触点，换指和指头数量变化时重建位置基准。[蓝牙输出](Fa401BleMouse.h)把移动、滚轮及按键编码为 5 字节鼠标报告。[回归测试](../../test/host/fa401_gesture_tests.cpp)可在电脑上运行。以下命令从仓库根目录执行。

```powershell
g++ -std=c++11 -Wall -Wextra -Werror -pedantic s3/test/host/fa401_gesture_tests.cpp -o "$env:TEMP/fa401-gesture-tests.exe"
& "$env:TEMP/fa401-gesture-tests.exe" <串口采集文件>
```

首版在台架上相邻触摸帧间隔约 122 ms，实机使用时反馈指针卡顿、移动距离过短。19:13 更新的蓝牙版保留开漏输出和原有命令时序，缩短读取数据位的等待。启动时分两次读取已知的 52 字节描述符前缀，逐字节验证后选取时序。实测最快档两次均匹配，平均读取耗时 18.22 ms。电脑自动重连，串口报告蓝牙连接间隔 15 ms、从机延迟 0。读取耗时与连接间隔分别测量，均不代表手指到屏幕的总延迟。

19:13 版的单指位移从每 3 个触控板单位输出 1 个鼠标计数，改为 1:1。相同的 23 帧回放中，X/Y 两轴累计绝对移动由 34/42 增至 104/134 个计数。

### 125 Hz 目标与 Windows 端测量

华硕给 TUF Gaming A14 (2024) 玻璃触控板标注的原机报告率为 **240 Hz**（约 4.17 ms）。ESP32 方案另外经过外接 I²C 总线、BLE 连接和主机 HID 分发，每一级都影响可见的光标更新。[华硕产品页的 Control 规格](https://www.asus.com/us/laptops/for-gaming/tuf-gaming/asus-tuf-gaming-a14-2024/)

19:22 版把单指增益设为 2.5 倍，每轴保留 1 单位的抗抖范围。相同实测帧的 X/Y 累计绝对移动达 248/322。大位移按比例拆为标准鼠标报告，发送队列繁忙时返回采集触点。重连后可请求 7.5 ms 间隔，对链路事务碰撞最多重试一次。

该版启动时先对照已知的 52 字节序列校验硬件 I²C。原飞线下 19:22 这次实测，100 kHz 和 50 kHz 均未连续三次读对，固件选用软件 I²C，三次读对的平均时间为 **23.94 ms**。同次蓝牙连接为 **7.5 ms**、从机延迟 0。19:18 试验版启动时出现过一次 Core 0 异常，并出现过降档，未获得足以定位异常的回溯。当前版将 HID 模式初始化留在已验证的保守时序内。

19:23 单指连续画圈时，ESP32 的 256 个有效帧间隔合计 7.381 s，平均 **34.7 帧/s**，其中每次读取 52 字节平均耗时 **25.07 ms**，出现两次 STOP 异常。Windows 最长连续段在 7.264 s 内收到了 250 批移动，平均 **34.3 Hz**，相邻批次间隔中位数 **29.98 ms**，最长 **82.86 ms**。当前瓶颈在面板到 ESP32 的总线。要达到 125 Hz，每 8 ms 需有一份新坐标，下一步应测量触控板 I/O 电压和 SCL/SDA 波形，对应调整外部上拉和飞线，再重复同一测试。串口与 Windows 对照实测记录随项目归档

连续输入时，串口的 `input: intervals=32` 列出 32 个帧间隔的总时长、最长间隔、平均读帧时间及 BLE 栈接受的通知数。Windows 端可用[鼠标事件测量工具](tools/windows_input_rate.cpp)对同一段连续滑动独立计时。它只统计 FA401，将 2 ms 内接连到达的移动归为同一批，同时报告最长连续滑动段的间隔分布。

**两种 125 Hz 路径的时钟预算**按一个地址字节、每个字节 9 个时钟计算。理想读时未计入 START/STOP、等待和软件开销。

| 面板输入模式 | I²C 完整报告 | 每帧时钟 | 100 kHz 理想读时 | 取舍 |
| --- | --- | --- | --- | --- |
| 模式 0，原生鼠标，ID `01` | 7 字节 | 72 | 0.72 ms | 描述符定义左右键、相对 X/Y 和纵向滚轮。需验证实板能否每 8 ms 给出新报告，以及轻点、双指滚动是否由面板生成 |
| 模式 3，多点，ID `04` | 52 字节 | 477 | 4.77 ms | 保留 ESP32 手势识别。原机 ACPI 的 TPD0 I²C 资源标为 400 kHz。外接板只要稳定跑到 100 kHz，传输预算就足以争取 125 Hz |

### 12 月 4 日晚的 INT 与蓝牙对照

修复飞线后，100 kHz 硬件 I²C 可以在 INT 拉低后读到以 `34 00 04` 开头的真实多点报告，成功的读取约 17.2 ms。有些读操作等到 90 ms 仍失败，这些失败中有一次控制器采样到的 RX FIFO 峰值为零。软件采样有微秒级盲区，不能从不完整波形给失败指定唯一的字节编号。

本次接线未加外部上拉。释放 SCL 后，ESP32 在地址的九个时钟上分别等了 23–29 µs 才读到高电平。100 kHz 描述符对照里，457 个完整且采样间隙足够小的位周期平均低约 30.66 µs、高约 2.69 µs。设置的时钟频率与板端实际看到的时钟周期有明显差距。

模式 0 实板会发送 7 字节的鼠标报告。GPIO 中断唤醒配合按报告长度读取，将连续移动时的平均读时从约 6.13 ms 缩短至 3.26 ms。快速模式下，连续多组 64 份报告都有 64 次新中断和非零位移，约 201 份/秒。22:46:05 起的同一 10 秒，逐帧直接通知时 Windows 记录了 972 条 XY 和 887 个交付批次。蓝牙已实际协商双向 2M、7.5 ms 间隔。上述速率分属触控板输入和 Windows 交付两段。

**125 Hz 实测通过。** 23:06 的实机连续滑动中，原生报告以双向 1M PHY、7.5 ms 连接间隔发送。固件在每个发送时隙合并真实位移，有多份可用时最多保留最近一份，用于下一时隙。Windows 在固定 10 秒内收到 1307 条移动，分布在 1307 个独立交付批次，间隔中位数 7.51 ms、P95 为 7.67 ms，最慢的一秒有 125 批。这段采样关闭了回放。现场验收记录随项目归档。

构建这套上电默认配置时，沿用上面的 Arduino-ESP32 3.3.12 和 `fa401_mouse` 库，在编译参数中同时定义 `FA401_BLE_MOUSE`、`FA401_IRQ_BENCH` 与 `FA401_FAST_NATIVE_DEFAULT`。串口命令 `T` 可切回 52 字节多点测试。限时校准回放另受 `FA401_ALLOW_MOTION_REPLAY` 编译开关控制。

**240 Hz 蓝牙对照。** ESP32 以 240 份/秒回放实测位移，每轮 10 秒。三轮双向 2M 和一轮双向 1M 的中间 9 秒内，Windows 每秒记录约 192–194 条 XY 移动，分成约 116–119 批，交付间隔中位数约 7.54 ms。控制器每轮完成 2400 个 ACL 包。这组数据表明当前链路可以成批传送移动，但这台电脑上没有得到每 4.17 ms 一次的持续交付。发布固件关闭回放，重连后检查实际 PHY，必要时重新请求 1M。控制器与 Windows 分项记录随项目归档

刷入发布固件后再用单指连续滑动，Windows 在 20 秒内收到了 2571 批移动，平均 128.55 批/秒。其中完整 10 秒内收到 1312 批，最慢的一秒 127 批，间隔中位数 7.51 ms。该次面板端连续有效移动报告约 200 份/秒。日用档使用模式 0 的 7 字节输入，按下、轻点和双指滚动需另做手势验收。

原生鼠标实验在一次 READ 内读取两字节小端长度，读完整份报告后才发 NACK 和 STOP。实板移动报告已验证；面板在该模式下生成轻点和双指滚动的行为仍需分别实测。[微软输入模式定义](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-configuration-collection) · [Linux Intel THC 输入读取流程](https://docs.kernel.org/hid/intel-thc-hid.html#input-report-data-flow)

19:46–19:51 复测多点路径时，使用者说明触控板 VDD 接 ESP32 的 3V3。本轮 BLE 间隔仍为 7.5 ms，面板初始化在发送 SET_POWER 时失败。隔离测试中，释放 GPIO 后曾采到 SCL/SDA 均高，但随后在事务前采到 SDA 低，全硬件 100 kHz 在写描述符指针时超时，尚未发起数据读取。此次没有读帧耗时或有效回报率；测试完成后已恢复原蓝牙应用并校验写入。复测记录随项目归档。

```powershell
g++ -std=c++17 -O2 -static s3/diagnostics/fa401_mouse/tools/windows_input_rate.cpp -o "$env:TEMP/fa401-input-rate.exe" -luser32
& "$env:TEMP/fa401-input-rate.exe" 20
```

若目标是让 Windows 在“触摸板”设置中识别它，并由系统处理捏合、三指和四指手势，需要在 ESP32 的 BLE 端实现 Precision Touchpad 和 Configuration 两个 HID 顶层集合及对应报告。这块面板的描述符和多点帧可以作为输入侧依据。[微软对 Precision Touchpad HID 集合的要求](https://learn.microsoft.com/en-us/windows-hardware/design/component-guidelines/touchpad-required-hid-top-level-collections)
