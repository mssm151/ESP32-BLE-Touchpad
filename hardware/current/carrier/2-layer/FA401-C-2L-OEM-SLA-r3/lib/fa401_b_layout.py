"""FA401-B carrier. Component-side millimetres, rear USB up, +v towards the front."""
from dataclasses import dataclass, field

WIDTH, DEPTH, THICKNESS = 45, 26, 1.0
OUTLINE = [(0, 0), (45, 0), (45, 26), (22.7, 26), (22.7, 19),
           (7.3, 19), (7.3, 26), (0, 26)]
ANTENNA = (7.3, 19, 22.7, 26)
MOUNTS = [(2.20, 18.0), (42.2, 3.2), (42.2, 21.8)]
MOUNT_DRILL = 2.30


@dataclass
class Pad:
    number: str
    x: float
    y: float
    w: float
    h: float
    net: str = ""
    drill: float = 0
    label: str = ""


@dataclass
class Part:
    ref: str
    value: str
    x: float
    y: float
    body: tuple
    pads: list = field(default_factory=list)

    def pad(self, number, dx, dy, w, h, net="", drill=0, label=""):
        self.pads.append(Pad(str(number), round(self.x + dx, 4), round(self.y + dy, 4),
                             w, h, net, drill, label))


parts = []


def part(ref, value, x, y, body):
    element = Part(ref, value, x, y, body)
    parts.append(element)
    return element


# Reference land pattern from the project's FH4R2 carrier, rotated USB-up.
# Confirm the variant, castellations and underside BAT pads on the actual module.
u = part("U1", "ESP32-S3 SuperMini FH4R2", 15, 11.75, (-9, -11.75, 9, 11.75))
left = ["TX", "RX", "IO1", "IO2", "IO3", "IO4", "IO5", "IO6", "IO7"]
right = ["5V", "GND", "3V3", "IO13", "IO12", "IO11", "IO10", "IO9", "IO8"]
signals = {"GND": "GND", "3V3": "3V3", "IO4": "SCL", "IO5": "SDA", "IO13": "INT"}
for dx, pins in ((-9, left), (9, right)):
    for row, name in enumerate(pins):
        # Trim the inner toe at the two antenna-end positions so the routed
        # notch leaves at least 0.50 mm to each of these unused lands.
        end_pad = row >= 7
        center = dx + ((.20 if dx > 0 else -.20) if end_pad else 0)
        u.pad(name, center, (row - 4) * 2.54, 1.95 if end_pad else 2.35, 1.55,
              signals.get(name, ""))
u.pad("BAT+", 1.85, -10.05, 2.15, 2.15, "VBAT_SW", 1.10)
u.pad("BAT-", -1.85, -10.05, 2.15, 2.15, "GND", 1.10)

# Harness pin numbers below are LOCAL to J1. They do not label the ASUS FFC.
j1 = part("J1", "FA401 flying leads", 32.7, 23, (-7.5, -1.2, 7.5, 1.2))
for i, net in enumerate(("3V3", "GND", "SCL", "SDA", "INT")):
    j1.pad(i + 1, (i - 2) * 3.1, 0, 1.9, 1.9, net, .95, net)
battery = part("J2", "Protected 1S battery leads", 2.1, 5.8, (-1.1, -2.8, 1.1, 2.8))
battery.pad(1, 0, -1.6, 2.0, 2.0, "CELL+", 1.0, "PLUS")
battery.pad(2, 0, 1.6, 2.0, 2.0, "GND", 1.0, "MINUS")

# SPDT only switches the MOSFET gate. Q1/Q2 share sources; their opposed
# body diodes block battery discharge and USB charging while the switch is off.
sw = part("SW1", "OS102011MA1QN1", 34, 2.65, (-4.30, -2.2, 4.30, 2.2))
for i, net in enumerate(("GND", "GATE", "")):
    sw.pad(i+1, (1-i)*2, 0, 1.6, 1.6, net, .85)
for i, dx in enumerate((-4.1, 4.1)):
    sw.pad("MP"+str(i+1), dx, 0, 2.15, 2.15, "", 1.50)
for ref, x, drain in (("Q1", 29.2, "CELL+"), ("Q2", 36.4, "VBAT_SW")):
    q = part(ref, "AO3401A", x, 8.5, (-.85, -1.5, .85, 1.5))
    for n, dx, dy, net, role in ((1, -1, -.95, "GATE", "G"), (2, -1, .95, "SOURCE", "S"),
                                  (3, 1, 0, drain, "D")):
        q.pad(n, dx, dy, 1.0, .95, net, label=role)


def chip(ref, value, x, y, a, b):
    element = part(ref, value, x, y, (-1, -.65, 1, .65))
    element.pad(1, -.95, 0, 1, 1.4, a)
    element.pad(2,  .95, 0, 1, 1.4, b)


chip("R1", "100k 0805", 32.7, 12.5, "GATE", "SOURCE")
chip("C1", "100n X7R 0805", 27.7, 16.75, "3V3", "GND")
chip("C2", "1u X7R 0805", 27.7, 19.25, "3V3", "GND")

# Text starts at x, with its baseline at y; all manufactured labels are
# outside the SuperMini body, component lands, nut circles and moving switch.
SILK = [
    ("+", 3.5, 4.7, 1.0), ("-", 3.5, 7.9, 1.0),
    ("J2", .75, 11.0, .85), ("BAT", .55, 12.7, .8),
    ("SW1", 31.7, 5.95, .8), ("Q1", 28.4, 11.15, .8),
    ("Q2", 35.7, 11.15, .8), ("R1", 32.1, 14.55, .8),
    ("C1", 30.0, 17.15, .8), ("C2", 30.0, 19.65, .8),
    ("FA401-B", 36.4, 15.5, .9),
    ("3V3", 25.25, 25.45, .80), ("GND", 28.3, 25.45, .80),
    ("SCL", 31.4, 25.45, .80), ("SDA", 34.5, 25.45, .80),
    ("INT", 37.65, 25.45, .80),
]
