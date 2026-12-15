"""FA401-C BQ24074 power path. Layout units are mm, top view, Y down.

TI SLUS810N, Fig. 7-2 / Tables 7-1 and 7-2. RGT0016C land pattern
TI drawing 4222419/E: 0.5 pitch, 2.80 between opposite row centres.
The caller connects USB_EN1/EN2 to IO7/8, PACK_TS to the pack NTC and
SYS_4V4 to the module 5V pin. Leave the module's BAT terminals isolated.
"""


def populate(add, passive):
    u = add("U5", "BQ24074RGTR", 36.0, 23.0, (-1.5, -1.5, 1.5, 1.5))
    # Pin 1 at top left, numbering counterclockwise on the component side.
    nets = ("PACK_TS", "VBAT_SW", "VBAT_SW", "GND",
            "USB_EN2", "USB_EN1", "", "GND",
            "", "SYS_4V4", "SYS_4V4", "CHG_ILIM",
            "VUSB_PROT", "CHG_TMR", "", "CHG_ISET")
    for index, net in enumerate(nets):
        side, offset = divmod(index, 4)
        along = -.75 + .5 * offset
        x, y, width, height = ((-1.4, along, .60, .24),
                               (along, 1.4, .24, .60),
                               (1.4, -along, .60, .24),
                               (-along, -1.4, .24, .60))[side]
        u.pad(index + 1, x, y, width, height, net)
    u.pad(17, 0, 0, 1.68, 1.68, "GND")

    # 890 A*ohm / 8.87 kohm = 100.34 mA typical. TI allows up to 8.9 kohm.
    passive("R15", "8.87k 0.1%", 34.7, 20.2, "CHG_ISET", "GND", True)
    # Valid even if EN2=1/EN1=0 is selected: ~205 mA typical adapter mode.
    passive("R16", "7.50k 1%", 39.4, 22.05, "CHG_ILIM", "GND", True)
    # 68.1k -> nominal 54.5-minute precharge, 9.08-hour fast-charge timer.
    passive("R17", "68.1k 1%", 36.6, 20.0, "CHG_TMR", "GND", True)
    passive("R18", "47k 1%", 34.4, 26.0, "USB_EN2", "GND", True)
    passive("R19", "47k 1%", 36.2, 26.0, "USB_EN1", "GND", True)

    # U5.13, U5.2/3 and U5.10/11 each need a local ceramic bypass.
    passive("C8", "4.7u 10V X7R", 38.6, 20.0, "VUSB_PROT", "GND", False, "0805")
    passive("C9", "22u 10V X7R", 32.5, 22.5, "VBAT_SW", "GND", True, "0805")
    passive("C10", "22u 10V X7R", 39.3, 25.1, "SYS_4V4", "GND", False, "0805")
