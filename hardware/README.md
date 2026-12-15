# Wiring, parts and power

> **Warning: the PCB design in this repository is not recommended for use.** Real-board testing found design defects in the power/charging path and the antenna arrangement. Hardware files are kept for reference only; see the [FA401-C-2L real-board defect record](current/carrier/2-layer/FA401-C-2L/README.md).

[Read the guide](../README.upstream.md#wiring-and-parts) · [简体中文](../README.upstream.zh-CN.md#接线与物料)

## Layout

- `current/` — FA401 hardware baseline (archive/reference only, not recommended for fabrication).
  - `carrier/2-layer/FA401-C-2L/` — FA401-C-2L two-layer base carrier: EasyEDA project sources and the real-board defect record.
  - `carrier/2-layer/FA401-C-2L-OEM-SLA-r3/` — latest editable parametric enclosure source and four STLs.
  - `carrier/2-layer/制板与安装说明.txt` — dimensions, fabrication process and assembly order.
  - `carrier/` — shared bring-up, charging and BOM documents.
- `enclosure/`, `wiring/` — upstream TM2334 housing and S3 wiring assets (not FA401).

See [FA401-C-2L carrier and defect record](current/carrier/2-layer/FA401-C-2L/README.md), [FA401-C-2L enclosure R3](current/carrier/2-layer/FA401-C-2L-OEM-SLA-r3/README.md) and [FA401 firmware and tools](../fa401/README.md).

Gerber archives, firmware binaries, images and other packaged deliverables are not committed to git. The latest enclosure revision (R3) is kept as editable Python sources plus its four STLs.

