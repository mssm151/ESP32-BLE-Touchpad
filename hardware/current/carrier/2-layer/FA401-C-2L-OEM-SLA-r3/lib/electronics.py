"""FA401 battery carrier installation, in millimetres, glass face at Z=0.

Backside view, +Y towards the USB socket, +Z towards the desk. The bare S3
module is soldered to the component side of the carrier without pin headers.
"""

from itertools import pairwise
from pathlib import Path
from runpy import run_path

from manifold3d import CrossSection, Manifold, OpType

import rear_panel as rear


PCB_W, PCB_L, PCB_T = 23.5, 18.0, 1.2
PCB_FRONT, PCB_REAR = 14.3, 32.3
MODULE_X, MODULE_Y, OLD_PORT_Z = 5.,23.3,9.20
OLD_MOUTH_X = 17.90
BOARD_SHIFT = 1.25
PCB_FACE = 9.55 + BOARD_SHIFT
PCB_BACK = PCB_FACE + PCB_T
MOUTH_Y, PORT_Z = rear.MOUTH_Y, rear.USB_Z
FRONT_HEIGHT, REAR_HEIGHT = 10.0, 19.6
SLOPE = (REAR_HEIGHT - FRONT_HEIGHT) / 90.0
SOLDER_MAX, SOLDER_GAP = 0.80, 0.38
CELL_X = -36.15
BOSS_LENGTHS = (7.0, 8.0, 6.0)


def bottom_z(y):
    return FRONT_HEIGHT + SLOPE * (y + 45.0)


_layout = run_path(
    str(Path(__file__).with_name("layout.py"))
)
PARTS = {part.ref: part for part in _layout["parts"]}


def enclos_xy(u, v):
    return u - 15.0, 43.3 - v


CARRIER_FACE = PCB_BACK + 0.10
CARRIER_BACK = CARRIER_FACE + _layout["THICKNESS"]
HOLES = [enclos_xy(u, v) for u, v in _layout["MOUNTS"]]
OUTLINE = [enclos_xy(u, v) for u, v in reversed(_layout["OUTLINE"])]


def box(x0, y0, z0, x1, y1, z1):
    return Manifold.cube((x1 - x0, y1 - y0, z1 - z0)).translate((x0, y0, z0))


def post(x, y, z0, z1, d, top=None, sides=48):
    return Manifold.cylinder(
        z1 - z0, d / 2, (d if top is None else top) / 2, sides
    ).translate((x, y, z0))


def route(points, radius):
    ends = [Manifold.sphere(radius, 24).translate(p) for p in points]
    return Manifold.batch_boolean(
        [Manifold.batch_hull([a, b]) for a, b in pairwise(ends)], OpType.Add
    )


def board_section():
    return CrossSection([OUTLINE])


def board_body():
    board = (
        board_section()
        .extrude(CARRIER_BACK - CARRIER_FACE)
        .translate((0, 0, CARRIER_FACE))
    )
    for x, y in HOLES:
        board -= post(
            x, y, CARRIER_FACE - 0.1, CARRIER_BACK + 0.1, _layout["MOUNT_DRILL"]
        )
    for u,v,w,h in _layout["STRAP_SLOTS"]:
        x,y=enclos_xy(u,v)
        slot=Manifold.batch_hull([post(x+end*(w-h)/2,y,CARRIER_FACE-.1,CARRIER_BACK+.1,h)
                                  for end in (-1,1)])
        board-=slot
    ax,ay,bx,by=_layout["ANTENNA"]
    left,back=enclos_xy(ax,ay);right,front=enclos_xy(bx,by)
    board-=box(left,front,CARRIER_FACE-.1,right,back,CARRIER_BACK+.1)
    return board


def module_body():
    board = box(-6.75, PCB_FRONT, PCB_FACE, 16.75, PCB_REAR, PCB_BACK)
    # Keep a conservative full-height envelope on the module, with a cutaway
    # only along the receptacle's own footprint. The slot is modelled hollow
    # for the factory USB plug, without removing or cutting the module.
    parts = box(-6.25, PCB_FRONT+.5, PCB_FACE-3.4, 16.45, PCB_REAR-.5, PCB_FACE)
    parts -= box(10.0,18.4,6.8,17,28.2,PCB_FACE+.01)
    metal = box(10.,18.65,7.60,18.85,27.95,10.80)
    metal -= box(10.70,19.02,7.92,19.0,27.58,10.48)
    return board + parts + metal


def usb_wire_paths():
    # The first segment is the wire envelope over the insulated module face.
    # Solder pickup on the particular SuperMini is verified separately.
    for i, pad in enumerate(PARTS["J4"].pads[:2]):
        x, y = enclos_xy(pad.x, pad.y)
        delta = (i-1)*.68
        yield ((3.,26.0+delta,6.80),(13.,28.2+delta,6.85),
               (19.5,28.5+delta,6.8),(x,32.70+delta,10.9),(x,y,CARRIER_FACE-.31))


def usb_harness():
    return Manifold.batch_boolean([route(points,.30) for points in usb_wire_paths()],OpType.Add)


def fasteners(bottom_z):
    assembly = Manifold()
    for (x, y), length in zip(HOLES, BOSS_LENGTHS):
        # Head is normal to PCB; recess it below the most inward edge of
        # the sloping desk face, so neither printing nor screw tolerances
        # introduce a rocking point under this corner of the case.
        start = bottom_z(y - 2.25) - 0.20
        assembly += post(x, y, start - 1.05, start, 2.0, 4.1)
        assembly += post(x, y, start - length, start - 1.05, 2.0)
        nut = post(x, y, CARRIER_FACE - 1.6, CARRIER_FACE, 4.62, sides=6)
        assembly += nut - post(x, y, CARRIER_FACE - 1.7, CARRIER_FACE + 0.1, 2.0)
    return assembly


PANEL_PADS = [enclos_xy(p.x, p.y) for p in PARTS["J1"].pads]
BATTERY_PADS = [enclos_xy(p.x, p.y) for p in PARTS["J2"].pads]
PANEL_TRUNK = (
    (-4.6, 12.5, 3.55),
    (-3.1, 8.2, 5.0),
    (2.1, 3.75, 6.75),
    (13.8, 0.5, 8.4),
    (16.2, 5.65, 8.45),
    (17.4, 7.65, 8.55),
)
BATTERY_TRUNK = (
    (CELL_X, 37.8, 13.95),
    (CELL_X, 39.65, 14.33),
    (-33.6, 41.94, 15.05),
    (-22.2, 41.94, 15.05),
    (-19.3, 41.45, 12.65),
    (-16.6, 39.05, 11.01),
)


def battery_harness():
    # Insulated leads terminate flat on the component-side battery lands.
    wires = route(BATTERY_TRUNK, 0.85)  # Three insulated leads: cell+, ground and NTC
    for x, y in BATTERY_PADS:
        wires += route((BATTERY_TRUNK[-1], (-15.2, y, 9.82 + BOARD_SHIFT), (x, y, CARRIER_FACE - .51)), 0.34)
    return wires


def panel_harness():
    wires = route(PANEL_TRUNK, 1.05)
    for i, (x, y) in enumerate(PANEL_PADS):
        s = (17.4 + (i - 2) * 0.32, 7.65, 8.55)
        wires += route(
            (s, ((x + 17.4) / 2, 8.9, 8.8 + BOARD_SHIFT), (x, y - 1.05, 9.65 + BOARD_SHIFT), (x, y, CARRIER_FACE - .54)), 0.33
        )
    shield_pad = PARTS["J5"].pads[0]
    x, y = enclos_xy(shield_pad.x, shield_pad.y)
    wires += route((PANEL_TRUNK[-1], (15.5,8.55,9.00), (x+.85,y-1.,10.75),
                    (x,y,CARRIER_FACE-.34)), .33)
    return wires


def switch_body():
    shell = box(14.65, 38.40, CARRIER_FACE - 4.70, 23.35, 42.90, CARRIER_FACE)
    swept = Manifold.batch_hull([rear.lever(-1), rear.lever(1)])
    return shell + swept


def chip_body(part):
    # Top-side envelope includes placement variation and soldered standoff.
    x, y = enclos_xy(part.x, part.y)
    x0, y0, x1, y1 = part.body
    height = 1.35 if part.ref.startswith("Q") else 1.15
    if part.ref.startswith("C") and ("0805" in part.value or part.ref in ("C1","C2")):
        height=1.50
    return box(
        x + x0 - 0.15,
        y - y1 - 0.15,
        CARRIER_FACE - height,
        x + x1 + 0.15,
        y - y0 + 0.15,
        CARRIER_FACE,
    )


def solder_tails(clearance=0.0, slide=0.0):
    tails = Manifold()
    # The tail includes clipped pins and solder proud of the rear copper.
    for part in PARTS.values():
        for pad in part.pads:
            if pad.drill:
                x, y = enclos_xy(pad.x, pad.y)
                tail = post(
                    x,
                    y,
                    CARRIER_BACK - clearance,
                    CARRIER_BACK + SOLDER_MAX + clearance,
                    max(pad.w, pad.h) + 2 * clearance,
                )
                if slide:
                    tail = Manifold.batch_hull([tail, tail.translate((0,-slide,0))])
                tails += tail
    return tails


def electronics_keepouts():
    return {
        "SuperMini PCB and components": module_body(),
        "internal USB leads": usb_harness(),
        "FA401 carrier": board_body(),
        "underside solder fillets": solder_tails(),
        "carrier switch and swept lever": switch_body(),
        "top-side chips": Manifold.batch_boolean(
            [chip_body(p) for k,p in PARTS.items() if k.startswith(("Q","R","C","U","D"))
             and k!="U1"], OpType.Add
        ),
        "panel flying leads": panel_harness(),
        "carrier M2 screws and nuts": fasteners(bottom_z),
        "GCT USB4105": rear.shell_gauge(MOUTH_Y-7.35, MOUTH_Y),
        "USB-C plug approach": rear.plug_gauge(),
    }


def add_electronics(frame, base, bottom_z, *, wing_center=None):
    # Insertion clearance and shallow relief underneath FR-4. The module
    # ends at the back wall, so the peripheral clearance extends to the seam.
    path=CrossSection.hull_points(OUTLINE+[(x,y-rear.CARRIER_INSERT) for x,y in OUTLINE])
    pocket=path.offset(.28,circular_segments=32).extrude(CARRIER_BACK+.12-4.78).translate((0,0,4.78))
    base -= pocket
    frame, base = rear.prepare_shells(frame, base)
    # Fixed bridge for five loose wires. Leave a service loop between this
    # point and the test pads on the rocking panel.
    base += box(11.2, 2.45, 6.80, 12.7, 4.75, bottom_z(4.75) - 0.65)
    base += box(20.4, 2.45, 6.80, 21.9, 4.75, bottom_z(4.75) - 0.65)
    base += box(11.2, 2.45, 6.18, 21.9, 4.75, 7.05)
    # Support the wing from the back of the FR-4. SMD components are on its
    # opposite face. The USB wire tie runs through the carrier.
    x,y=wing_center if wing_center is not None else (46.3,23.3)
    base+=post(x,y,CARRIER_BACK+.08,bottom_z(y)-.50,5.)
    for x, y in HOLES:
        floor_end = bottom_z(y + 2.65) - 0.50
        seat = post(x, y, CARRIER_BACK, floor_end, 5.2)
        base += seat
        head_z = bottom_z(y - 2.25) - 0.20
        base -= post(x, y, 4.6, REAR_HEIGHT + 1, 2.30)
        base -= post(x, y, head_z - 1.03, head_z + 0.02, 2.30, 4.40)
        base -= post(x, y, head_z, REAR_HEIGHT + 1, 4.4)
    # Relieve both the floor and the last boss below the INT terminal.
    base -= solder_tails(SOLDER_GAP, rear.CARRIER_INSERT)
    return frame, base

