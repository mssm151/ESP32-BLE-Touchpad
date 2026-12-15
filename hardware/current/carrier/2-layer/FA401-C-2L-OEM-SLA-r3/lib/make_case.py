"""FA401-C flush case: Z=0 on the exposed glass, rear +Y, desk +Z."""

from dataclasses import dataclass
from math import asin, cos, degrees, hypot, radians, sin
from pathlib import Path

import trimesh
import rear_panel as rear
from manifold3d import CrossSection, Error, Manifold

from electronics import (
    CELL_X, SLOPE, REAR_HEIGHT, PARTS, CARRIER_FACE, CARRIER_BACK, SOLDER_MAX, SOLDER_GAP,
    add_electronics, battery_harness, bottom_z, electronics_keepouts, enclos_xy,
)


ROOT = Path(__file__).resolve().parent
HALF_W, HALF_D = 69.0, 45.0
PIVOT_Y, PIVOT_Z = 33.0, 4.75
SPRING_X, SPRING_Y = 60.0, -23.0
STOP_X, STOP_Y = 37.0, -33.2
FLOOR = 1.8
SPRING_UPPER = 4.45
SPRING_LOWER = 7.80
PAD_D = 0.28  # Retaining rim below the unloaded pad surface
EPS = 0.04
SPINE_Y, SPINE_Z = -21.0, 3.66
CELL_Y = 11.5
PANEL_W, PANEL_D = 127.0, 78.0
GLASS_FLOAT = 0.45   # +/-0.30 axle endplay and +/-0.15 bonding registration
EDGE_GAP = .75
APERTURE_W, APERTURE_D = PANEL_W + 2*EDGE_GAP, PANEL_D + 2*EDGE_GAP
REST_Z = 2.50        # Mating face of the two internal upper travel stops
CAP = REAR_HEIGHT + 1.0
CELL_UNDERLAY = 0.30   # Installed thickness of insulating battery adhesive.


@dataclass(frozen=True)
class Fit:
    stack: float = 1.0  # User's face-to-flat-PCB measurement, excludes components
    pad_t: float = 0.635  # 3M 5925F double-sided acrylic foam, excluding liners
    s1_x: float = -2.0
    s1_y: float = -33.2
    s1_height: float = 0.75  # Trial projection from flat PCB to free dome nose
    travel: float = 0.65  # Vertical travel at the dome centre
    compression: float = 0.22  # Trial compression at the mechanical stops


def box(x0, y0, z0, x1, y1, z1):
    return Manifold.cube((x1 - x0, y1 - y0, z1 - z0)).translate((x0, y0, z0))


def pin(x, y, z0, z1, d, top=None):
    return Manifold.cylinder(z1 - z0, d / 2, (d if top is None else top) / 2, 48).translate(
        (x, y, z0)
    )


def rr(x0, y0, x1, y1, z0, z1, r=1):
    section = CrossSection.square((x1 - x0 - 2 * r, y1 - y0 - 2 * r), center=True)
    return (
        section.offset(r, circular_segments=48)
        .extrude(z1 - z0)
        .translate(((x0 + x1) / 2, (y0 + y1) / 2, z0))
    )


def axle(x0, x1, d):
    return (
        Manifold.cylinder(x1 - x0, d / 2, d / 2, 64)
        .rotate((0, 90, 0))
        .translate((x0, PIVOT_Y, PIVOT_Z))
    )


def stiffener(x0, x1, d):
    return (
        Manifold.cylinder(x1 - x0, d / 2, d / 2, 64)
        .rotate((0, 90, 0))
        .translate((x0, SPINE_Y, SPINE_Z))
    )


def below_plane(solid, inset=0):
    # Keep Z <= bottom_z(Y)-inset. Manifold's plane offset is a unit-normal distance.
    return solid.trim_by_plane((0, SLOPE, -1), -(bottom_z(0) - inset) / hypot(1, SLOPE))


def pose(solid, angle):
    return (
        solid.translate((0, -PIVOT_Y, -PIVOT_Z))
        .rotate((-angle, 0, 0))
        .translate((0, PIVOT_Y, PIVOT_Z))
    )


def displaced(y, z, angle):
    a = radians(angle)
    return (
        PIVOT_Y + (y - PIVOT_Y) * cos(a) + (z - PIVOT_Z) * sin(a),
        PIVOT_Z - (y - PIVOT_Y) * sin(a) + (z - PIVOT_Z) * cos(a),
    )


def angle_at(fit):
    lo, hi = 0.0, degrees(asin(2 * fit.travel / (PIVOT_Y - fit.s1_y)))
    rest = fit.stack + fit.s1_height
    for _ in range(34):
        mid = (lo + hi) / 2
        if displaced(fit.s1_y, rest, mid)[1] - rest < fit.travel:
            lo = mid
        else:
            hi = mid
    return (lo + hi) / 2


def pad_lands():
    """Adhesive rectangles, on flat insulated areas of the panel underside."""
    return [
        (-55.5, -1.5, 10, 56),
        (55.5, -1.5, 10, 56),
        (-25.5, -32, 32, 9),
        (25.5, -32, 32, 9),
        (-27, -17.15, 24, 8),
        (27, -17.15, 24, 8),
        (-12, -7, 5, 6),
        (12, -7, 5, 6),
        (-27, 33, 42, 8),
        (27, 33, 42, 8),
    ]


# XY envelope of the donor board's hand-solder points, including ESD_GND,
# RST and LID_CLOSE, and the adjacent path for the leads towards the carrier.
# Z is measured from the flat sensor PCB. Check these gauges after soldering.
SOLDER_WINDOW = (-18.25, -1.85, -7.25, 11.95)
LEAD_EXIT = (-10.0, 4.0, 8.0, 11.0)
SOLDER_HEIGHT = 2.50
FRONT_TONGUE_T = 1.50
FRONT_ROOT_X = 32.65


def solder_space(fit):
    margin = .15  # Tape registration relative to the rocker, each axis.
    space = Manifold()
    for x0, y0, x1, y1 in (SOLDER_WINDOW, LEAD_EXIT):
        space += box(x0-margin, y0-margin, fit.stack,
                     x1+margin, y1+margin, fit.stack+SOLDER_HEIGHT)
    return space


def free_front_tongues(rocker, fit):
    """Open three sides of each front adhesive seat; keep an outboard root."""
    seat = fit.stack + fit.pad_t
    for cx, cy, width, depth in pad_lands()[2:4]:
        sign = -1 if cx < 0 else 1
        xmin, xmax = sorted((sign*7.40, sign*FRONT_ROOT_X))
        relief = rr(xmin, -38.2, xmax, -25.3, seat-1, 7, 1.4)
        outline = rr(cx-width/2-.65, cy-depth/2-.65, cx+width/2+.65,
                     cy+depth/2+.65, seat-1, 6, .55)
        tongue = outline.trim_by_plane((0, 0, -1), -(seat+FRONT_TONGUE_T))
        # Gradually thicken the final four millimetres before the intact rail.
        ends = []
        for x, bottom in ((FRONT_ROOT_X-4, seat+FRONT_TONGUE_T), (FRONT_ROOT_X, 4.55)):
            a, b = sorted((sign*(x-.02), sign*(x+.02)))
            ends.append(box(a, cy-depth/2-.65, seat-1, b, cy+depth/2+.65, bottom))
        tongue += Manifold.batch_hull(ends) ^ outline
        rocker -= relief - tongue
    return rocker


def rocker_apron(fit):
    # The inner half takes the adhesive rails; the outer half passes below the
    # opening in the top cover and catches dust as the glass moves.
    lip = rr(-65.3,-40.95,65.3,41.1,2.65,4.25,1.0)
    lip -= rr(-57,-35.7,57,30.65,2.5,4.45,2.0)
    lip -= box(fit.s1_x-5.9,fit.s1_y-4.65,2.4,fit.s1_x+5.9,-30,4.5)
    for s in (-1, 1):
        x = s * 50
        lip -= box(x-3.2, 40.00, 2.4, x+3.2, 42, 4.5)
        lip -= box(x-3.2,-43,2.4,x+3.2,-40.0,4.5)
        lo,hi = sorted((s*63.45,s*68))
        lip -= box(lo,-3.1,2.4,hi,3.1,4.5)
        lip -= box(lo,29.0,2.4,hi,37.1,4.5)
        # Roof above the through-bore: leave a side entrance for the steel rod
        # while closing the dust path vertically over its two ends.
        lo,hi = sorted((s*61.5,s*65.3))
        lip += rr(lo,SPINE_Y-1.75,hi,SPINE_Y+1.75,1.43,3.4,.45)
    return lip


def dust_returns():
    # Only the mid screws and fixed pivot journals interrupt the outer edge.
    # These four short tabs extend beneath the moving reliefs at those points.
    tabs = Manifold()
    for s in (-1,1):
        lo,hi = sorted((s*62.15,s*68.3))
        for y0,y1,z in ((-4.25,4.25,6.70),(27.9,38.4,7.65)):
            tabs += rr(lo,y0,hi,y1,z,CAP,.6)
    return below_plane(tabs,.7)


def moving_cradle(fit):
    seat = fit.stack + fit.pad_t
    rail_z = seat + 0.15
    rocker = rr(-63.25, -39.75, 63.25, -36.6, rail_z, 4.55, 0.85)
    rocker += rr(-12.0, -41.85, 12.0, -37.25, rail_z, 4.55, 0.70)
    rocker -= box(fit.s1_x - 5.9, -38.75, rail_z - 0.1, fit.s1_x + 5.9, -27, 4.7)
    for side in (-1, 1):
        x = side * 60
        rocker += rr(x - 3.25, -39.0, x + 3.25, 35.3, rail_z, 4.48, 1)
        a,b = sorted((side * 62.2, side * 66.45))
        rocker += rr(a, -31.2, b, -24.2, REST_Z, 4.45, .65)
        # Two split rear hinge knuckles ride the common steel rod. The rod's
        # outer ends sit in the fixed split journal formed by the two shells.
        a, b = sorted((side * 57.4, side * 64.1))
        rocker += axle(a, b, 4.7)
        rocker -= axle(a - 0.1, b + 0.1, 2.34)
        a, b = sorted((side * 7.8, side * 61.4))
        rocker += rr(a, -37.45, b, -30.65, rail_z, 4.55, 0.9)
        rocker += pin(side * STOP_X, STOP_Y, rail_z, 4.62, 7.4)
        rocker += pin(x, SPRING_Y, rail_z, SPRING_UPPER, 6.10)
        rocker -= pin(x, SPRING_Y, SPRING_UPPER, 4.58, 5.30)
        rocker += pin(x, SPRING_Y, SPRING_UPPER - 0.10, SPRING_UPPER + 0.7, 1.45)
    # Moving transverse ribs shorten the glass span and leave the connector,
    # controller and front dome free. The lower one passes above the battery.
    rocker += rr(-62.7, 25.4, 62.7, 29.6, rail_z, 3.58, 0.8)
    rocker += rr(-62.7, SPINE_Y - 3.2, 62.7, SPINE_Y + 3.2, rail_z, 3.75, 0.95)
    rocker += stiffener(-63.25, 63.25, 4.05)
    # Short fingers carry the unsupported centre back to the steel-reinforced
    # rib. They leave the left-hand battery and the upper connector unobstructed.
    for x in (-12.0, 12.0):
        rocker += rr(x - 3.6, SPINE_Y - 1.2, x + 3.6, -3.5, rail_z, 4.30, 1.0)
    rocker += rocker_apron(fit)
    for x, y, w, d in pad_lands():
        rocker += rr(
            x - w / 2 - 0.65,
            y - d / 2 - 0.65,
            x + w / 2 + 0.65,
            y + d / 2 + 0.65,
            seat - PAD_D,
            max(seat + 0.35, 3.55),
            0.55,
        )
        rocker -= rr(
            x - w / 2 - 0.15,
            y - d / 2 - 0.15,
            x + w / 2 + 0.15,
            y + d / 2 + 0.15,
            seat - PAD_D - 0.10,
            seat,
            0.25,
        )
    # Re-cut bearing bores through any incidental rail/boss overlap.
    return free_front_tongues(rocker, fit) - axle(-64.25, 64.25, 2.34) - stiffener(-66, 66, 2.26)


def shells(fit, angle, *, cradle_adjuster=True, cradle_stops=True, wing_center=None):
    outer = rr(-69, -45, 69, 45, .50, PIVOT_Z, 7.5)
    bevel = Manifold.batch_hull(
        [
            rr(-68.5, -44.5, 68.5, 44.5, 0, .02, 7.0),
            rr(-69, -45, 69, 45, .50, .52, 7.5),
        ]
    )
    frame = outer + bevel
    frame -= rr(-67.1, -43.1, 67.1, 43.1, 1.20, PIVOT_Z + 0.1, 5.6)
    # A square cornered glass envelope remains valid with this small relief radius.
    frame -= rr(-APERTURE_W/2, -APERTURE_D/2, APERTURE_W/2, APERTURE_D/2, -.2, PIVOT_Z + .1, .22)
    base = below_plane(rr(-69, -45, 69, 45, PIVOT_Z, CAP, 7.5))
    inner = below_plane(rr(-67.1, -43.1, 67.1, 43.1, PIVOT_Z - 0.1, CAP, 5.6), FLOOR)
    base -= inner
    base += dust_returns()
    for side in (-1, 1):
        a, b = sorted((side*64.35, side*68.1))
        frame += rr(a,-31.8,b,-23.6,.90,REST_Z,.60)
        a, b = sorted((side * 64.40, side * 68.1))
        frame += box(a, PIVOT_Y - 3.4, 0.85, b, PIVOT_Y + 3.4, PIVOT_Z)
        base += below_plane(box(a, PIVOT_Y - 3.4, PIVOT_Z, b, PIVOT_Y + 3.4, CAP), 0.65)
        a, b = sorted((side * 63.9, side * 66.75))
        frame -= axle(a, b, 2.34)
        base -= axle(a, b, 2.34)
    # Six recessed 90-degree flat heads. Front M2x8, mid M2x12, rear M2x18.
    for x, y in [(s * x, y) for x, y in [(50, -42.5), (66.5, 0), (50, 42.5)] for s in (-1, 1)]:
        top = bottom_z(y) - 0.48
        frame += pin(x, y, 0.72, PIVOT_Z, 4.60)
        frame -= pin(x, y, 0.25, PIVOT_Z + 0.1, 1.65)
        base += below_plane(pin(x, y, PIVOT_Z, CAP, 4.95), 0.65)
        base -= pin(x, y, PIVOT_Z - 0.1, CAP, 2.30)
        base -= pin(x, y, top - 1.03, top + 0.04, 2.30, 4.44)
        base -= pin(x, y, top, CAP, 4.42)
    frame, base = add_electronics(frame, base, bottom_z, wing_center=wing_center)
    # Radiused end fences leave room for wrapper/insulation and a free central
    # lead exit. Leave clearance between the pouch and the fences.
    for y in (CELL_Y-27.65, CELL_Y+27.65):
        for x in (CELL_X - 11.0, CELL_X + 11.0):
            tab = rr(x - 2.8, y - 0.82, x + 2.8, y + 0.82, bottom_z(y) - FLOOR - 1.55, CAP, 0.74)
            base += below_plane(tab, 0.65)
    for x in (CELL_X - 18.82, CELL_X + 18.82):
        for y in (CELL_Y-22.0, CELL_Y+21.70):
            tab = rr(x - 0.70, y - 2.4, x + 0.70, y + 2.4, bottom_z(y) - FLOOR - 1.55, CAP, 0.64)
            base += below_plane(tab, 0.65)
    # Insulated pair turns along the rear floor, through this fixed guide, then
    # reaches the carrier J2 solder pads. Thread before termination.
    guide = below_plane(rr(-27, 40.25, -23.5, 43.35, 13.05, CAP, 0.45), 0.65)
    guide -= box(-27.1, 40.84, 13.98, -23.4, 43.04, 16.15)
    base += guide
    # The stop faces match the cradle's tilted plane at the end of the stroke.
    if cradle_stops:
        above_stop = pose(box(-85, -60, -8, 85, 55, 4.62), angle)
        for side in (-1, 1):
            x = side * STOP_X
            base += below_plane(pin(x, STOP_Y, 3.9, CAP, 7.4), 0.65) - above_stop
            x = side * SPRING_X
            base += below_plane(pin(x, SPRING_Y, SPRING_LOWER, CAP, 6.3), 0.65)
            base -= pin(x, SPRING_Y, SPRING_LOWER - 0.8, SPRING_LOWER, 4.45)
            base += pin(x, SPRING_Y, SPRING_LOWER - 0.74, SPRING_LOWER + 0.12, 1.45)
    # The head faces the panel. A plain nylon hex head supplies a wide, smooth
    # contact plane even with the glass shifted within the enlarged pocket.
    if cradle_adjuster:
        base += below_plane(pin(fit.s1_x, fit.s1_y, 4.80, CAP, 6.3), 0.65)
        base -= pin(fit.s1_x, fit.s1_y, 4.6, CAP, 2.5)
    # Trim the three carrier-screw bosses coplanar with the sloped desk face.
    return frame, below_plane(base)


def clear(a, b, name):
    volume = (a ^ b).volume()
    if volume > 1e-5:
        raise ValueError(f"Interference {name}: {volume:.6f} mm^3 at {(a^b).bounding_box()}")


def check_dust_path(fit, angle, base, rocker):
    # Bound the whole edge seam, including square corners, by subtracting a
    # glass core common to all permitted registrations and click positions.
    core_w = PANEL_W - 2*(GLASS_FLOAT+.10)
    core_d = PANEL_D - 2*(GLASS_FLOAT+.10)
    core = CrossSection.square((core_w,core_d), center=True)
    seam = CrossSection.square((APERTURE_W,APERTURE_D),center=True) - core
    fixed = (base ^ dust_returns()).project()
    moving = rocker ^ rocker_apron(fit)
    # Erode shadows by 0.11: nearest axial and angular samples account for
    # <=0.05 + 76*radians(angle)/32, leaving >0.03 mm additional reserve.
    if .05 + 76*radians(angle)/32 > .08:
        raise ValueError("Refine dust-lip movement sampling for this stroke")
    fixed = fixed.offset(-.11)
    remaining = seam - fixed
    for i in range(17):
        shadow = pose(moving,angle*i/16).project().offset(-.11)
        for j in range(-3,4):
            if (remaining-shadow.translate((j*.10,0))).area() > .00001:
                raise ValueError("Open vertical path from edge seam past dust ledges")
    # The rear return, the change of height at the sides and the real rocker
    # are checked separately from static ray coverage.
    plinth = base ^ dust_returns()
    nearest = min(plinth.min_gap(
        pose(rocker.translate((j*.10,0,0)),angle*i/16),8)
        for j in range(-3,4) for i in range(17))
    bound = nearest - .05 - 76*radians(angle)/32
    print(f"Dust ledges: entire conservative seam covered in 119 poses; "
          f"rocker / fixed plinth sampled gap {nearest:.3f}, continuous lower bound {bound:.3f} mm")
    if bound < .45:
        raise ValueError("Insufficient plinth / rocker clearance")


def floor_block(w, l, t, y, below):
    """Oriented like the external desk face, including the cell's floor liner."""
    return (
        Manifold.cube((w, l, t), center=True)
        .rotate((degrees(asin(SLOPE / hypot(1, SLOPE))), 0, 0))
        .translate((CELL_X, y, bottom_z(y) - FLOOR - (below + t / 2) * hypot(1, SLOPE)))
    )


def battery():
    return floor_block(34, 50, 4.2, CELL_Y, CELL_UNDERLAY)


def installed_cell(w, l, t):
    return floor_block(w, l, t, CELL_Y, CELL_UNDERLAY)


def switch_envelope(fit, height):
    """Illustrative compressible 6.2 mm dome with a 1.6 mm central button."""
    x, y, z = fit.s1_x, fit.s1_y, fit.stack
    return (
        pin(x, y, z, z + height * 0.33, 6.2, 5.55)
        + pin(x, y, z + height * 0.33, z + height * 0.80, 5.55, 2.7)
        + pin(x, y, z + height * 0.80, z + height, 2.7, 1.6)
    )


def battery_leads():
    return battery_harness()


def case(fit):
    if not (
        0.75 <= fit.stack <= 1.75 and 0.40 <= fit.pad_t <= 0.80 and 0.2 <= fit.s1_height <= 1.6
    ):
        raise ValueError("Measure the bare stack, pad thickness and dome projection")
    if not (0.25 <= fit.travel <= 0.90 and 0 < fit.compression < min(fit.travel, fit.s1_height)):
        raise ValueError("Measure dome compression and available front travel")
    angle = angle_at(fit)
    rocker = moving_cradle(fit)
    frame, base = shells(fit, angle)
    check_dust_path(fit, angle, base, rocker)
    protected = installed_cell(35, 52, 4.6)
    # The Y movement lies along the slope; convert horizontal ±0.60 mm
    # to equivalent distance along the battery face before growing its box.
    shifted_pack = installed_cell(36.2, 52 + 1.2 * hypot(1, SLOPE), 4.6)
    nominal = installed_cell(34, 50, 4.2)
    electronics = electronics_keepouts()
    fixed = {
        "frame": frame,
        "base": base,
        "axle": axle(-66.5, 66.5, 2.0),
        "cell": protected,
        "battery leads": battery_leads(),
        **electronics,
    }
    for name, part in fixed.items():
        if name not in ("frame", "base"):
            clear(part, frame, name + " / frame")
            clear(part, base, name + " / base")
    clear(base, frame, "shell seam")
    # Install the cap first from the inside. Lower the populated carrier
    # forward of the rear wall, then slide into place along the cable axis.
    # This keeps the USB and switch cutouts wholly inside the one-piece base.
    slide = rear.slider()
    for xoff in (-1.,0.,1.):
        cap = rear.slider(xoff)
        cap_in = cap.minkowski_sum(rear.block(-.0005,-5,-.0005,.0005,0,.0005))
        clear(cap_in,base,"cap insertion / rear wall")
    run_y=rear.CARRIER_INSERT
    slide_y=rear.block(-.0005,-run_y,-.0001,.0005,0,0)
    drop_z=rear.block(-.0005,-.0005,-11,.0005,.0005,0)
    board_parts={name:electronics[name] for name in ("FA401 carrier","SuperMini PCB and components",
                "GCT USB4105","carrier switch and swept lever","top-side chips",
                "underside solder fillets")}
    for name,solid in board_parts.items():
        drop=solid.translate((0,-run_y,0)).minkowski_sum(drop_z)
        horizontal=solid.minkowski_sum(slide_y)
        clear(drop,base,"lower PCB forward of ports / "+name)
        clear(horizontal,base,"slide PCB into rear ports / "+name)
    for x,y,length in [(side*x,y,l) for x,y,l in ((50,-42.5,8),(66.5,0,12),(50,42.5,18)) for side in (-1,1)]:
        screw_top=bottom_z(y)-.48
        tip=screw_top-length
        if tip < .55 or PIVOT_Z-tip<2.0:
            raise ValueError("Check upper frame thread engagement and blind bottom")
        shank=pin(x,y,tip,screw_top-1.0,2.0)
        clear(shank,electronics["FA401 carrier"].minkowski_sum(slide_y),"case screws / carrier insertion")
    usb = electronics["internal USB leads"]
    for name in ("FA401 carrier","SuperMini PCB and components","top-side chips",
                 "carrier switch and swept lever","carrier M2 screws and nuts","GCT USB4105"):
        clear(usb,electronics[name],"USB flying leads / "+name)
    clear(usb.translate((0,-run_y,0)).minkowski_sum(drop_z),base,"USB leads / carrier drop")
    clear(usb.minkowski_sum(slide_y),base,"USB leads / carrier slide")
    # Assert that the print includes a continuous band around the throat.
    # Clearance checks alone would also pass if the port were cut too large.
    start, end = rear.LIP_Y+.01, rear.REAR_Y-rear.LEAD_IN-.02
    w,h,r = rear.PORT_WIDTH,rear.PORT_HEIGHT,rear.PORT_RADIUS
    land = rear.rounded(rear.USB_X,rear.USB_Z,w+1.6,h+1.6,r+.8,start,end)
    land -= rear.rounded(rear.USB_X,rear.USB_Z,w+.04,h+.04,r+.02,start-.01,end+.01)
    if (land-base).volume() > .001:
        raise ValueError("The printed USB aperture has an interrupted edge")
    for dx in (-.20, 0., .20):
        for dz in (-.20, 0., .20):
            for dy in (-.12,.12):
                for name in ("GCT USB4105","USB-C plug approach"):
                    clear(electronics[name].translate((dx,dy,dz)),base,name+" / integral USB lip")
    slide_x=rear.block(-2.24,-.0005,-.0005,.24,.0005,.0005)
    slider_sweep=slide.minkowski_sum(slide_x)
    clear(slider_sweep,base,"cap full stroke / rear wall")
    clear(slider_sweep,frame,"cap full stroke / upper frame")
    clear(slider_sweep,electronics["FA401 carrier"],"skirt / carrier edge")
    stop_travel=rear.STOP_FACE_Y-rear.SW_Y
    for xoff in (-1.,0.,1.):
        cap=rear.slider(xoff)
        shell=rear.block(14.7,38.45,CARRIER_FACE-4.7,23.30,rear.SW_Y,CARRIER_FACE)
        entry=(shell+rear.lever(xoff)).minkowski_sum(slide_y)
        clear(entry,cap,"cut actuator entry / drive pocket")
        if (cap.translate((0,.35,0)) ^ base).volume()<.01:
            raise ValueError("No outward slider retention")
        if (cap.translate((0,-stop_travel-.01,0)) ^ shell).volume()<.01:
            raise ValueError("No inward cap stop")
        clear(cap.translate((0,-stop_travel,0)),shell+rear.lever(xoff),"press centred cap to its seat")
    cap_skin=rear.REAR_Y+rear.CAP_PROJECTION-rear.GROOVE_DEPTH-rear.DRIVE_END_Y
    if cap_skin < .8-1e-6:
        raise ValueError("Centred thumb groove leaves less than 0.80 mm over the drive socket")
    print(f"Centred thumb groove: {cap_skin:.3f} mm above blind socket; "
          f"{rear.DRIVE_END_Y-rear.SW_END-stop_travel:.3f} mm lever tip gap at stop")
    fixed["slider"]=slider_sweep
    for name, keepout in electronics.items():
        clear(fixed["cell"], keepout, "423450 / " + name)
        clear(fixed["battery leads"], keepout, "battery wires / " + name)
        clear(fixed["axle"],keepout, "rear axle / " + name)
    axis_gap = fixed["axle"].min_gap(electronics["SuperMini PCB and components"], 5.)
    tail_gap = base.min_gap(electronics["underside solder fillets"], 2.)
    lowest_floor = min(
        bottom_z(enclos_xy(p.x, p.y)[1] - rear.CARRIER_INSERT - max(p.w, p.h)/2 - SOLDER_GAP - .0005)
        for part in PARTS.values() for p in part.pads if p.drill
    )
    well_wall = (lowest_floor - CARRIER_BACK - SOLDER_MAX - SOLDER_GAP - .0005) / hypot(1, SLOPE)
    if axis_gap < 1.5 or tail_gap < .30 or well_wall < 1.2:
        raise ValueError("Insufficient main-board / shaft, solder-tail or floor clearance")
    print(f"PCB axis gap {axis_gap:.3f}; solder-tail clearance {tail_gap:.3f}; floor below wells >= {well_wall:.3f} mm")
    for name, solid in [
        ("frame", frame),
        ("base", base),
        ("axle", fixed["axle"]),
        *electronics.items(),
    ]:
        clear(shifted_pack, solid, "pack at ±0.60 mm / " + name)
    panel = box(-PANEL_W/2, -PANEL_D/2, 0, PANEL_W/2, PANEL_D/2, fit.stack)
    angular_drift = (PANEL_D/2+PIVOT_Y+GLASS_FLOAT)*(1-cos(radians(angle))) + PIVOT_Z*sin(radians(angle))
    edge_clearance = EDGE_GAP - GLASS_FLOAT - angular_drift
    print(f"Flush aperture {APERTURE_W:g} x {APERTURE_D:g}, edge clearance >= {edge_clearance:.3f} mm including assembly offset and tilt")
    if edge_clearance < .20:
        raise ValueError("Insufficient glass edge clearance")
    for dx in (-.30, 0, .30):
        shifted = rocker.translate((dx,0,0))
        # No overhang on glass. Housing tabs retain the bonded rocker on inversion.
        for side in (-1,1):
            a,b=sorted((side*64.35, side*67.0))
            local=box(a,-32,.5,b,-23,3)
            if (pose(shifted,-.12) ^ frame ^ local).volume() < .7:
                raise ValueError("Internal stop fails to catch moving ear")
        # Face-down assembly: lower bonded unit and axle into the split frame from inside.
        # At full axial play the knuckle touches the end stop. Keep this
        # vertical sweep's numerical XY thickness below the volume tolerance.
        swept = shifted.minkowski_sum(box(-1e-7,-1e-7,0,1e-7,1e-7,6))
        clear(swept,frame,"rocker lowered into face-down frame")
    for dx in (-GLASS_FLOAT,GLASS_FLOAT):
        for dy in (-GLASS_FLOAT,GLASS_FLOAT):
            clear(panel.translate((dx,dy,0)).minkowski_sum(box(-.00001,-.00001,0,.00001,.00001,6)),frame,"glass through inner opening")
    # Each complete tape rectangle must meet one flat pocket floor and have
    # 0.8 mm of continuous backing across that rectangle.
    seat = fit.stack + fit.pad_t
    bonded_area = 0.0
    for x,y,w,d in pad_lands():
        if abs(x)+w/2+.30+GLASS_FLOAT>PANEL_W/2 or abs(y)+d/2+GLASS_FLOAT>PANEL_D/2:
            raise ValueError("Pad land crosses the corrected glass boundary")
        patch = box(x-w/2,y-d/2,seat,x+w/2,y+d/2,seat+.80)
        if (patch-rocker).volume() > .00001:
            raise ValueError(f"Incomplete adhesive backing at {x}, {y}")
        tape = box(x-w/2,y-d/2,fit.stack,x+w/2,y+d/2,seat)
        clear(tape,rocker,"adhesive tape in its pocket")
        bonded_area += w*d
    print(f"Supported adhesive footprint: {bonded_area:.1f} mm^2 in {len(pad_lands())} full rectangles")
    for side in (-1, 1):
        x0, x1 = sorted((side*9.6, side*26.5))
        underside = seat + FRONT_TONGUE_T
        space = box(x0, -35.6, underside, x1, -28.4, underside+.50)
        clear(space, rocker, "front flexure tip travel / rocker")
        for fraction in (0, .5, 1):
            for dx in (-.30, .30):
                swept_space = pose(space.translate((dx, 0, 0)), angle*fraction)
                for name, solid in fixed.items():
                    clear(swept_space, solid, "front flexure free space / "+name)
    # The connector includes flex/INT wire emergence. These are clearance
    # envelopes, not an assertion about actual component heights.
    components = box(-18, 10, fit.stack, -6, 19, fit.stack + 2.65) + box(
        14, 3, fit.stack, 27, 14, fit.stack + 1.80
    )
    joints = solder_space(fit)
    joint_gap = rocker.min_gap(joints, 5.0)
    if joint_gap < .8:
        raise ValueError(f"Hand-solder joints or wire exit too close to rocker: {joint_gap:.3f} mm")
    print(f"Panel solder and lead envelope {SOLDER_HEIGHT:.2f} mm high: rocker clearance {joint_gap:.3f} mm")
    clear(rocker, panel, "cradle / panel")
    clear(rocker, components, "cradle / components")
    wire = stiffener(-63.0, 63.0, 2.0)
    clear(rocker, wire, "steel spine / cradle bore")
    free_tip = fit.stack + fit.s1_height
    strike_z = free_tip + fit.travel - fit.compression
    # ISO-style M3 plain nylon hex head faces S1. A circumscribed cylinder
    # covers any hex orientation and the full head during interference checks.
    head_h = 2.0
    head_gauge = pin(fit.s1_x,fit.s1_y,strike_z,strike_z+head_h,6.36)
    reaction = head_gauge + pin(fit.s1_x,fit.s1_y,strike_z+head_h-.02,strike_z+head_h+5,2.35)
    clear(reaction, base, "nylon screw core / tapped base")
    # A conservative, nearly 10 mm square footprint around the tape and dome.
    switch_film = box(
        fit.s1_x - 4.8, fit.s1_y - 4.8, fit.stack, fit.s1_x + 4.8, fit.s1_y + 4.8, fit.stack + 0.28
    )
    clear(rocker, switch_film, "rocker / S1 mounting film")
    fixed["nylon adjuster"] = reaction
    nearest = {}
    for fraction in (0, 0.25, 0.5, 0.75, 1):
        turn = angle * fraction
        nose_y, nose_z = displaced(fit.s1_y, free_tip, turn)
        compression = max(0.0, nose_z - strike_z)
        shape = switch_envelope(fit, fit.s1_height - compression / cos(radians(turn)))
        dome = pose(shape, turn)
        if compression:
            # At contact the tiny inclined end face conforms to the fixed flat.
            dome = dome.trim_by_plane((0, 0, -1), -strike_z)
        clear(dome, reaction, "nylon contact envelope at " + str(fraction))
        clear(pose(switch_envelope(fit, fit.s1_height), turn), base, "free-dome metal / base")
        clear(rocker, shape, "steel dome / rocker")
        # The panel harness starts in this exit volume. All other fixed parts,
        # including the carrier solder tails, must clear the moving joints.
        for dx in (-.30, .30):
            moving_joints = pose(joints.translate((dx, 0, 0)), turn)
            for name, solid in fixed.items():
                if name != "panel flying leads":
                    clear(moving_joints, solid, "touchpad welds / " + name)
        # The 4.4 mm circular flat is inscribed inside the hex face.
        # The recess is slightly deeper at the front to clear the rocking glass.
        if hypot(GLASS_FLOAT, GLASS_FLOAT + .08 + abs(nose_y-fit.s1_y)) + .10 + .80 > 2.20:
            raise ValueError("S1 target falls outside the adjuster's flat surface")
        # Profile the perimeter of the actual dome envelope rather than clipping
        # interference away. The 1.6 mm nose and a 0.1 mm surrounding blend
        # define the central contact region on this trial dome profile.
        for dx in (-GLASS_FLOAT,0.,GLASS_FLOAT):
            for dy in (-GLASS_FLOAT,0.,GLASS_FLOAT):
                _, shifted_z = displaced(fit.s1_y+dy, free_tip, turn)
                local_h = fit.s1_height-max(0.,shifted_z-strike_z)/cos(radians(turn))
                dome_periphery = switch_envelope(fit,local_h) - pin(
                    fit.s1_x,fit.s1_y,fit.stack-.05,fit.stack+2.,1.8)
                shifted_panel = pose(panel.translate((dx,dy,0)),turn)
                clear(shifted_panel,frame,"glass at XY assembly extremes / frame")
                clear(shifted_panel,base,"glass at XY assembly extremes / base")
                for name,moving in (("glass",panel),("dome perimeter",dome_periphery),
                                    ("dome film",switch_film),("rocker",rocker)):
                    # Rocker axial float is smaller than the glass movement.
                    ox,oy = (max(-.30,min(.30,dx)),0) if name=="rocker" else (dx,dy)
                    clear(pose(moving.translate((ox,oy,0)),turn),head_gauge,"hex head / "+name)
        for name, moving in [
            ("rocker", rocker),
            ("panel", panel),
            ("parts", components),
            ("film", switch_film),
            ("spine", wire),
        ]:
            piece = pose(moving, angle * fraction)
            for fixed_name, solid in fixed.items():
                clear(piece, solid, f"{name} / {fixed_name} at {fraction}")
        # 0.30 mm axial endplay each way. Test the cradle against stationary
        # housing and hardware at both extremes, including full spring travel.
        for dx in (-0.30, 0, 0.30):
            sample = pose(rocker.translate((dx, 0, 0)), angle * fraction)
            for name, solid in fixed.items():
                clear(sample, solid, f"axial float / {name}")
            for cell_name, cell in [
                ("423450", nominal),
                ("protected", protected),
                ("protected ±0.6 placement", shifted_pack),
            ]:
                for name, item in [
                    ("cradle", sample),
                    ("PCB", pose(panel, angle * fraction)),
                    ("steel spine", pose(wire.translate((dx, 0, 0)), angle * fraction)),
                ]:
                    key = cell_name, name
                    gap = cell.min_gap(item, 12.0)
                    nearest[key] = min(nearest.get(key, 12.0), gap)
    if (pose(rocker, angle * 1.16) ^ base).volume() < 0.01:
        raise ValueError("Front stops failed to intercept excessive travel")
    if strike_z + head_h + 5 > bottom_z(fit.s1_y) - 0.25 or strike_z + head_h > 4.55:
        raise ValueError("Choose a different insulating screw length or change its support height")
    rest_gap = SPRING_LOWER - SPRING_UPPER
    full_gap = SPRING_LOWER - displaced(SPRING_Y, SPRING_UPPER, angle)[1]
    print(
        f"Pivot {angle:.3f} deg; S1 free gap {strike_z-free_tip:.2f} / compression {fit.compression:.2f} mm"
    )
    print(
        f"M3x5 smooth nylon hex: head Z {strike_z:.3f}, shank end recessed {bottom_z(fit.s1_y)-strike_z-head_h-5:.3f} mm"
    )
    print(
        f"Spring seats {rest_gap:.3f} -> {full_gap:.3f} mm; rocker volume {rocker.volume():.0f} mm^3"
    )
    for key, gap in nearest.items():
        print(f"{key[0]} to {key[1]}: {gap:.3f} mm minimum of sampled poses")
        if gap < 1.0:
            raise ValueError("Insufficient moving clearance for " + str(key))
    # The largest unsampled axial offset is 0.05 mm and the angular offset
    # is half a sixteenth of the stroke. 76 mm bounds the rocker radius.
    dense_gap=min(shifted_pack.min_gap(pose(rocker.translate((n*.10,0,0)),angle*i/16),12.0)
                  for n in range(-3,4) for i in range(17))
    bound=dense_gap-.05-76*radians(angle)/32
    print(f"Protected pack / cradle sampled {dense_gap:.3f}, continuous lower bound {bound:.3f} mm")
    if bound < 2.0:
        raise ValueError("Increase the cell / moving cradle clearance")
    return {"Top-frame": frame, "Base": base, "Rocker": rocker,
            "Switch-slider": slide}


def export(parts):
    for name, solid in parts.items():
        if solid.status() != Error.NoError or len(solid.decompose()) != 1:
            raise ValueError(f"{name} must be one connected solid")
        raw = solid.to_mesh()
        surface = trimesh.Trimesh(raw.vert_properties[:, :3], raw.tri_verts, process=True)
        if not surface.is_watertight or not surface.is_volume:
            raise ValueError(f"Invalid STL {name}")
        surface.export(ROOT / f"{name}.stl")
        print(f"{name}: {surface.extents.round(2)} mm")


if __name__ == "__main__":
    export(case(Fit()))
