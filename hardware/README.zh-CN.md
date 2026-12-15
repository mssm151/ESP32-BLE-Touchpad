# 接线与物料

> **⚠ 警告：本项目的 PCB 不建议使用。** 实板测试发现电源/充电回路与天线等设计存在缺陷，硬件资料仅供存档、复核与参考，详见 [FA401-C-2L 实板问题与设计缺陷记录](current/carrier/2-layer/FA401-C-2L/README.md)。

[查看指南](../README.upstream.zh-CN.md#接线与物料) · [English](../README.upstream.md)

### 目录分层

```text
hardware/
├── current/                           # 当前硬件基线（仅供参考，不建议制板）
│   └── carrier/                       # FA401-C 系列载板与共用文档
│       ├── 2-layer/FA401-C-2L/        # FA401-C-2L 双层基础载板工程与问题记录
│       ├── 2-layer/FA401-C-2L-OEM-SLA-r3/  # 最新外壳 R3 可编辑源码与 STL
│       ├── 2-layer/制板与安装说明.txt
│       └── …                          # 接线、充电与采购 BOM
├── enclosure/                         # 上游 TM2334 外壳（非 FA401）
└── wiring/                            # 上游 S3 接线图
```

### 当前基线

- [FA401-C-2L 双层基础载板工程与实板问题记录](current/carrier/2-layer/FA401-C-2L/README.md)
- [FA401-C-2L 外壳 R3（可编辑源码与四件 STL）](current/carrier/2-layer/FA401-C-2L-OEM-SLA-r3/README.md)
- [制板与安装说明](current/carrier/2-layer/制板与安装说明.txt)
- [充电与 USB 取电](current/carrier/Charging.zh-CN.md)
- [单口供电与 USB 首件验证](current/carrier/Port-bringup.zh-CN.md)
- [FA401 开发工程说明](../fa401/README.md)

本仓库只提交 2 层基础板与最新的外壳 R3；早期硬件改版、图片、Gerber 与打包交付物不提交到 git。载板设计资料仅供存档参考，**不建议按此制板使用**。
