"""Flush fit prototype for a complete FA401 glass/steel assembly. Millimetres, desk = +Z."""
from dataclasses import dataclass, replace
from itertools import product
from pathlib import Path
import sys
from zipfile import ZipFile, ZIP_DEFLATED

import numpy as np
import trimesh
from manifold3d import CrossSection, Manifold

ROOT = Path(__file__).resolve().parent
import make_case as c
import electronics as e
import rear_panel

rr, box, pin, clear = c.rr, c.box, c.pin, c.clear
LIFT = 5.75
SEAM = c.PIVOT_Z + LIFT
RING_TOP, RING_BACK = 8.20, 9.80  # Seating faces in the existing printed housing.
ROOT_DEPTHS = (3.60, 3.70)  # Glass face to raised steel land, measured on the donor.
GLASS_W, GLASS_D = 127.0, 78.0
RIM_LAND, RELIEF_Z, EDGE_RELIEF = .25, 1.20, .50
RIM_CORNER = 1.50  # Hand-fit stock. The actual donor corner radius is unmeasured.
OUTER_WASHER, OEM_SCREW = .50, 3.50
POST_BORE, ROOT_ENTRY = 6.0, 6.3
POST_DIAMETER, POST_OFFSET = 4.0, .55  # Trial barrel OD and independent X/Y offset.
REAR_LAND_WIDTH, REAR_END_MARGIN = 8.40, 5.20
CASE_MOUNTS = [(s*x,y) for x,y in ((50,-42.5),(66.5,0),(50,42.5)) for s in (-1,1)]
SEAT_LOCATIONS = list(product((-1,1),(-24,24)))
RING_PLAY = .10
SIDE_RAIL_IN, SIDE_RAIL_OUT, SIDE_RAIL_END = 61.20, 65.95, 36.50
WAIST_IN, WAIST_FACE = 60.45, 7.40
EAR_PRELOAD = .05  # Trial elastic deflection at each upper lip, from its free ear position.
# Centre fitted to the inner S1 rim in the rectified donor
# photo (see draw_contact.py). Positive Z goes from the glass toward the desk.
CONTACT_X, CONTACT_Y = -.40, -34.05
PANEL_BACK_Z = c.Fit().stack  # Measured glass face to the green PCB back.
PLATFORM_Z = PANEL_BACK_Z + c.Fit().s1_height  # Free S1 crown; 0.75 mm projection is a trial value.
PLATFORM_W = 98.
PLATFORM_WEB_Z = 4.00  # Outboard of the front cutout, clear the stationary steel field.
STRIP_FRONT_Y = -33.04  # Front edge of the fold at S1 in the rectified donor photo.
LEAF_X = (-42.,42.)  # Trial pads in the projected areas of the original steel tongues.
LEAF_Y = -37.95


@dataclass(frozen=True)
class Fit:
    post_centres: tuple = (-56.5, .2, 57.3)
    rear_inset: float = 4.1
    post_height: float = 3.50  # Steel root face to tip, measured on the donor.
    root_z: float = sum(ROOT_DEPTHS)/2
    field_z: float = 3.00  # Glass face to steel back away from the raised land.
    ear_z: float = 2.35  # Independent trial datum for the two front tabs.

    @property
    def beam_y(self):
        return 39-self.rear_inset

    @property
    def post_tip(self):
        return self.root_z+self.post_height

    @property
    def washer_seat(self):
        return self.root_z+5.00  # Depth of the actual bearing faces from one another.


def glass_aperture():
    cross = CrossSection.square((GLASS_W-2*RIM_CORNER,GLASS_D-2*RIM_CORNER),
                                center=True).offset(RIM_CORNER,circular_segments=48)
    land = cross.extrude(RIM_LAND+.20).translate((0,0,-.20))
    # Carry the same taper a little beyond the start of the frame cavity,
    # so there is no coincident cap at the transition.
    rise = RELIEF_Z + .10 - RIM_LAND
    growth = 2*EDGE_RELIEF*rise/(RELIEF_Z-RIM_LAND)
    taper = cross.extrude(rise,scale_top=(1+growth/GLASS_W,1+growth/GLASS_D))
    return land + taper.translate((0,0,RIM_LAND))


def platform_outline():
    # A continuous flat ledge. Keep the load face away from the upright fold
    # while reaching beyond the dome centre. Outboard ears are left free.
    x=PLATFORM_W/2
    return CrossSection([[(-x,-38.95),(x,-38.95),(x,-34.5),(10,-34.5),
                          (6,-33.54),(-6,-33.54),(-10,-34.5),(-x,-34.5)]])


def rear_land(f):
    left, right = min(f.post_centres)-REAR_END_MARGIN, max(f.post_centres)+REAR_END_MARGIN
    return rr(left, f.beam_y-REAR_LAND_WIDTH/2, right, f.beam_y+REAR_LAND_WIDTH/2,
              f.root_z, RING_BACK, .65)


def cabinets(f):
    frame = rr(-69,-45,69,45,.5,SEAM,7.5)
    frame += Manifold.batch_hull([rr(-68.5,-44.5,68.5,44.5,0,.02,7),
                                  rr(-69,-45,69,45,.50,.52,7.5)])
    frame -= rr(-67.1,-43.1,67.1,43.1,1.20,SEAM+.1,5.6)
    frame -= glass_aperture()
    ring = rr(-66.8,-42.8,66.8,42.8,RING_TOP,RING_BACK,5.3)
    ring -= rr(-62.35,-37.6,62.35,37.6,RING_TOP-.1,RING_BACK+.1,1.6)
    ring += platform_outline().extrude(RING_BACK-PLATFORM_Z).translate((0,0,PLATFORM_Z))
    ring += rr(-56,-39.65,56,-34.55,PLATFORM_WEB_Z,RING_BACK,.45)
    for s in (-1,1):
        x=s*60.7
        # Light contact already at rest. Pressing the front moves the ears
        # away from the upper lips, leaving the downward click stroke free.
        frame += rr(x-3.70,-42.75,x+3.70,-39.65,1.06,f.ear_z+EAR_PRELOAD,.55)
    ring += rr(-64.4,f.beam_y-6.45,64.4,f.beam_y+6.45,f.post_tip+.50,RING_BACK,1.5)
    ring += rear_land(f)
    # Widen the waist inward around each middle case pillar. Round off the
    # transition into the side band and keep its lower seating plane intact.
    for side in (-1,1):
        x0,x1=sorted((side*WAIST_IN,side*66.80))
        ring+=rr(x0,-9.5,x1,9.5,WAIST_FACE,RING_BACK,3.10)
    for x in f.post_centres:
        y=f.beam_y
        ring -= pin(x,y,f.root_z-.1,RING_BACK+.1,POST_BORE)
        relief=Manifold.cylinder(.17,ROOT_ENTRY/2+.01,POST_BORE/2-.01,64)
        ring -= relief.translate((x,y,f.root_z-.01))
        ring -= rr(x-7.25,f.beam_y-7.25,x+7.25,f.beam_y+7.25,
                   f.washer_seat,RING_BACK+.15,5.25)
    for x,y in CASE_MOUNTS:
        # The middle posts run beside the glass edge. Retain 1.075 mm around
        # the pilot and let the shelf pass on the inboard side of each post.
        frame += pin(x,y,.72,SEAM,3.80 if y==0 else 4.60)
        frame -= pin(x,y,SEAM-4.50,SEAM+.1,1.65)
        ring -= pin(x,y,3,SEAM+.1,4.18 if y==0 else 5.25)
    for side,y in SEAT_LOCATIONS:
        x0,x1 = sorted((side*63.86,side*68.22))
        frame += rr(x0,y-3.4,x1,y+3.4,1.13,RING_TOP,.65)
    # At full slot offset the large OEM washers approach the two rear case
    # pillars. Relieve just their outer flanks, leaving the screw bore intact.
    for x in f.post_centres:
        washer_sweep = rr(x-7.15,f.beam_y-7.15,x+7.15,f.beam_y+7.15,
                          6.88,RING_BACK+.65,5.15)  # Existing top-frame clearance.
        frame -= washer_sweep
        for bx in (-50,50):
            clear(washer_sweep, pin(bx,42.5, .7,SEAM,3.6), "rear case screw wall")
    return frame, ring


def lower_bearings():
    # The side rails run into the sloping floor. Material is omitted around
    # the middle fastener all the way down, including its countersunk head.
    seats=Manifold()
    top=RING_BACK+RING_PLAY
    for side in (-1,1):
        x0,x1=sorted((side*SIDE_RAIL_IN,side*SIDE_RAIL_OUT))
        rail=rr(x0,-SIDE_RAIL_END,x1,SIDE_RAIL_END,top-LIFT,c.CAP,.85)
        rail-=pin(side*66.5,0,top-LIFT-.01,c.CAP+.01,5.60)
        seats+=c.below_plane(rail,.55).translate((0,0,LIFT))
    # Two broad rear shoulders leave a full insertion corridor for the slider,
    # carrier and USB socket. Each ledge overlaps the integral rear wall.
    for x0,x1 in ((-45,-10.5),(31,45)):
        seats+=rr(x0,38.80,x1,42.30,top,12.85,.45)
        seats+=rr(x0,39.80,x1,44.55,SEAM+.01,13.80,.50)
    return seats


def bottom_shell(*, wing_center=None):
    base=c.shells(c.Fit(),c.angle_at(c.Fit()),cradle_adjuster=False,cradle_stops=False,wing_center=wing_center)[1]
    # This unperforated rib backs the removable ring from below over its span.
    # The case screws stay outboard of the footprint and retain their bores.
    backing=rr(-55,-39.5,55,-35,RING_BACK-LIFT,c.CAP,.6)
    base+=c.below_plane(backing,.55)
    base=base.translate((0,0,LIFT))
    for side,y in SEAT_LOCATIONS:
        inside, outer = sorted((side*63.95,side*68.3))
        base += rr(inside,y-3.4,outer,y+3.4,SEAM,SEAM+3.2,.60)
        inside, outer = sorted((side*63.95,side*66.75))
        base += rr(inside,y-3.1,outer,y+3.1,RING_BACK+RING_PLAY,SEAM+.6,.50)
    return base+lower_bearings()


def donor_envelopes(f):
    # Conservative ranges for the trial steel and front travel. Exclude
    # projecting ears and threaded bosses from the field and check separately.
    # The photo shows exposed PCB in the front slot between the folded edge
    # and the two forward spring tongues. The field envelope covers stationary
    # metal outside it; the tongues' contact locations are checked separately.
    front_cutout=box(-50.2,-39.1,0,50.2,STRIP_FRONT_Y,9)
    panel=rr(-GLASS_W/2,-GLASS_D/2,GLASS_W/2,GLASS_D/2,0,PANEL_BACK_Z,RIM_CORNER)
    adhesive=rr(-GLASS_W/2,-GLASS_D/2,GLASS_W/2,GLASS_D/2,PANEL_BACK_Z,f.ear_z,RIM_CORNER)
    return {
        "glass and adhesive":panel+(adhesive-front_cutout),
        # Behind y=27 the raised rail below already bounds the entire donor.
        "steel field allowance":box(-63.75,-39.25,f.ear_z,63.75,27,f.field_z+.85)-front_cutout,
        # Oversize, uninterrupted envelope includes the end and middle stud pads;
        # the donor actually has relief slots between the stamped sections.
        "raised rear rail":box(-63.75,27,f.field_z,63.75,39.25,f.root_z),
        # The upright fold must move freely; the forward-projecting leaf ends
        # and central round button intentionally meet the platform. Their real
        # Z positions are unknown, so test their projections separately below.
        "upright front fold with motion allowance":box(-54.5,STRIP_FRONT_Y,f.ear_z-.05,54.5,-27,8.0),
        "left ear":box(-63.75,-41.4,f.ear_z,-57.2,-38.9,f.root_z+.40).translate((0,0,EAR_PRELOAD)),
        "right ear":box(57.2,-41.4,f.ear_z,63.75,-38.9,f.root_z+.40).translate((0,0,EAR_PRELOAD)),
        "wire exit from donor":box(-18.5,-2,1.0,8,16.5,f.root_z+2.2),
    }


def check_platform(ring,base):
    outline=platform_outline()
    # Check a solid continuous web right through the printed front beam.
    for depth in (PLATFORM_Z+.02,(PLATFORM_Z+RING_BACK)/2,RING_BACK-.02):
        if (outline-ring.slice(depth)).area()>1e-4:
            raise ValueError("Gap in the front platform")
    face=ring.slice(PLATFORM_Z+.02)
    checks=[CrossSection.square((10,1),center=True).translate((x,LEAF_Y)) for x in LEAF_X]
    checks.append(CrossSection.circle(.04).translate((CONTACT_X,CONTACT_Y)))
    fold=box(-54.5,STRIP_FRONT_Y,1,54.5,-27,8.)
    clear(ring,box(-49,-38.95,PANEL_BACK_Z,49,-33.54,PANEL_BACK_Z+.50),
          "bare PCB surface at trial 0.50 mm downward travel")
    # Dome apex meets the shared face at its independently defined free depth.
    # Keep the rigid PCB and the surrounding crown clear in this trial geometry.
    panel_fit=c.Fit(s1_x=CONTACT_X,s1_y=CONTACT_Y,s1_height=PLATFORM_Z-PANEL_BACK_Z)
    dome=c.switch_envelope(panel_fit,panel_fit.s1_height)
    clear(dome,ring,"trial free S1 dome, apex tangent to front platform")
    for dx,dy in product((-.40,.40),(-.45,.45)):
        for contact in checks:
            if (contact.translate((dx,dy))-face).area()>1e-5:
                raise ValueError("Button centre or original leaf misses the common bearing face")
        clear(ring,fold.translate((dx,dy,0)),"upright fold at trial displacement")
    backing=CrossSection.square((108,4),center=True).translate((0,-37.25))
    for section in (ring.slice(RING_BACK-.002),base.slice(RING_BACK+.002)):
        if (backing-section).area()>1e-4:
            raise ValueError("Interrupted bearing surface under the platform")
    floor=e.bottom_z(CONTACT_Y)+LIFT
    witness=CrossSection.circle(1.30).translate((CONTACT_X,CONTACT_Y))
    if (witness-base.slice(floor-.40)).area()>1e-5:
        raise ValueError("Unexpected hole below S1")
    print(f"Continuous front face {PLATFORM_W:g} mm on 112 mm web, face {outline.area():.1f} mm², "
          f"solid depth {RING_BACK-PLATFORM_Z:.2f} mm; backing witness {backing.area():.0f} mm²; "
          f"trial face {PLATFORM_Z:.2f} below glass. Check real donor contact heights.")


def check_lower_bearings(frame,ring,base,package):
    seats=lower_bearings()
    bearing=seats.slice(RING_BACK+RING_PLAY+.002) ^ ring.slice(RING_BACK-.002)
    seam=frame.slice(SEAM-.002) ^ base.slice(SEAM+.002)
    if len(seam.decompose())!=1 or seam.area()<850:
        raise ValueError("Interrupted housing rim")
    middle=ring.rotate((-90,0,0)).slice(0)
    for side in (-1,1):
        # The common contact must extend past the screw on a single rail.
        region=bearing ^ CrossSection.square((12,74),center=True).translate((side*63,0))
        waist=region ^ CrossSection.square((12,.02),center=True).translate((side*63,0))
        if len(region.decompose())!=1 or region.area()<250 or waist.area()/.02<2.49:
            raise ValueError("Broken side bearing or insufficient waist backing")
        section=middle ^ CrossSection.square((12,8),center=True).translate((63*side,8.5))
        if section.area()<9.49:
            raise ValueError("Narrowed side waist at the screw")
        # Probe a column at the waist and towards each end, including where
        # the added plastic merges with the sloped exterior floor.
        for y in (-34.,-12.,0.,12.,34.):
            land=pin(63.3*side,y,RING_BACK+RING_PLAY+.01,e.bottom_z(y)+LIFT-.65,.4)
            if (land-base).volume()>.001:
                raise ValueError("Side ledge is not solid through to the floor")
    if len(bearing.decompose())!=4:
        raise ValueError("Lost a rear bearing or joined the port corridor")
    for name,part in package.items():
        if seats.min_gap(part,5)<.50:
            raise ValueError("New supports encroach on "+name)
    # Check service travel as well as the final position. The cap travels in X as well as entering from inside.
    for part in (e.board_body(),e.solder_tails(),
                 e.module_body(),e.switch_body(),rear_panel.shell_gauge(e.MOUTH_Y-7.35,e.MOUTH_Y),
                 Manifold.batch_hull([rear_panel.slider(-1.24),rear_panel.slider(1.24)])):
        insertion=Manifold.batch_hull([part,part.translate((0,-rear_panel.CARRIER_INSERT,0))])
        if seats.min_gap(insertion.translate((0,0,LIFT)),3)<.50:
            raise ValueError("Support obstructs controls or insertion")
    # Inspect the finished shell cutouts independently of PCB part origins.
    wall=base.rotate((-90,0,0)).slice(-44.995).to_polygons()
    openings=sorted((loop[:,0].min()+loop[:,0].max())/2 for loop in wall if np.ptp(loop[:,0])<20)
    centres=[e.enclos_xy(e.PARTS[k].x,e.PARTS[k].y)[0] for k in ("J3","SW1")]
    if len(openings)!=2 or not np.allclose(openings,centres) or not np.allclose(centres,[0,19]):
        raise ValueError("Rear apertures do not match the connector and switch positions")
    print(f"Joined housing rim {seam.area():.1f} mm²; side and rear stop areas "
          f"{[round(s.area(),1) for s in bearing.decompose()]} mm²; J3 / SW1 X {centres}")


def make(f):
    if not (0 < f.root_z < f.post_tip < f.washer_seat < RING_BACK
            and f.post_tip+.5 < f.washer_seat
            and 0 < f.post_tip-(f.washer_seat+OUTER_WASHER-OEM_SCREW) < f.post_height):
        raise ValueError("Measure the three post ends before selecting this stack.")
    frame, ring = cabinets(f)
    base = bottom_shell()
    slider = rear_panel.slider().translate((0,0,LIFT))
    parts = {"Top-frame":frame, "OEM-support-ring":ring, "Base":base, "Switch-slider":slider}
    package = {name:part.translate((0,0,LIFT)) for name,part in e.electronics_keepouts().items()}
    package["bonded protected cell"] = c.installed_cell(36.2,53.21,4.6).translate((0,0,LIFT))
    package["battery leads"] = e.battery_harness().translate((0,0,LIFT))
    objects = {**parts, **package}
    clear(frame,ring,"ring seats")
    clear(frame,base,"case seam")
    clear(ring,base,"ring / base")
    # The whole inner ring lifts off from the underside, before the complete
    # donor drops glass-first into the frame. The carrier remains in the base.
    ring_sweep = ring.minkowski_sum(box(-1e-7,-1e-7,0,1e-7,1e-7,11))
    clear(ring_sweep,frame,"ring installation")
    def entry(solid):
        return Manifold.batch_hull([solid,solid.translate((0,0,11))])
    donor = donor_envelopes(f)
    check_platform(ring,base)
    check_lower_bearings(frame,ring,base,package)
    for depth in ROOT_DEPTHS:
        trial=replace(f,root_z=depth)
        rail=donor_envelopes(trial)["raised rear rail"]
        for name,part in objects.items():
            # A high spot can touch the nominal flat by 0.05 mm. The whole
            # remaining structure must clear even the tallest measured rail.
            obstacle=part-rear_land(f) if name=="OEM-support-ring" else part
            clear(rail,obstacle,f"rear rail at {depth:.2f} mm / "+name)
        clear(entry(rail),frame,"rear step insertion")
    for name,shape in donor.items():
        for target,part in objects.items():
            clear(shape,part,name+" / "+target)
        clear(entry(shape),frame,name+" drops in from underside")
    # Dry fit face-down, ring removed. Introduce the front edge at a slight
    # angle, level the rear, then seat the face parallel through the short land.
    pivot_y = -GLASS_D/2
    for degrees in np.linspace(0, 4, 17):
        for name, shape in donor.items():
            tilted = shape.translate((0,-pivot_y,0)).rotate((degrees,0,0)).translate((0,pivot_y,.65))
            clear(entry(tilted), frame, "front-first installation / "+name)
    for z, growth in ((.12, 0.),(1.19, EDGE_RELIEF*(1.19-RIM_LAND)/(RELIEF_Z-RIM_LAND))):
        local = CrossSection.square((132,83), center=True)
        opening = local-frame.slice(z)
        bounds = np.array(opening.bounds())
        if not np.allclose(bounds, [-GLASS_W/2-growth,-GLASS_D/2-growth,
                                     GLASS_W/2+growth,GLASS_D/2+growth],atol=.012):
            raise ValueError("Incorrect opening at glass face or bevel")
    for name,part in package.items():
        clear(ring,part,"ring / "+name)
        clear(frame,part,"frame / "+name)
    # Probe both ends of the clamp: a metal island at the post root, and
    # a washer spanning the through-hole on the outer face.
    gap=30
    min_bearing=100
    min_root=100
    foot_face=ring.slice(f.root_z+.001)
    land_outline=rear_land(f).project()
    rear_face=foot_face ^ land_outline
    if len(rear_face.decompose())!=1 or len(rear_face.to_polygons())!=4:
        raise ValueError("Rear bearing face must be one region with three post openings")
    # Gauge the full contact plane, including both long edges past every bore.
    expected=land_outline
    for x in f.post_centres:
        expected-=CrossSection.circle(ROOT_ENTRY/2+.02,64).translate((x,f.beam_y))
    if (expected-rear_face).area()>.001:
        raise ValueError("Recess or gap on the rear bearing face between post roots")
    print(f"Continuous rear face: {rear_face.bounds()}, {rear_face.area():.2f} mm², three openings")
    washer_face=ring.slice(f.washer_seat-.001)
    for x in f.post_centres:
        for dx,dy in product((-POST_OFFSET,0.,POST_OFFSET),repeat=2):
            xx,yy=x+dx,f.beam_y+dy
            stud=pin(xx,yy,f.root_z,f.post_tip,POST_DIAMETER)
            # Conservative local bearing window assumed on each stamped island.
            island=CrossSection.square((6.5,6.2),center=True).translate((xx,yy))
            for direction in (-1,1):
                # Require actual bearing on both sides of the post axis.
                half=CrossSection.square((3.25,6.2),center=True).translate((xx+direction*1.625,yy))
                if (half ^ foot_face).area()<1.5:
                    raise ValueError("Post root lacks bearing on one side of its axis")
            min_root=min(min_root,(island ^ foot_face).area())
            footprint = (CrossSection.circle(5,96)-CrossSection.circle(1.1,48)).translate((xx,yy))
            min_bearing=min(min_bearing,(washer_face ^ footprint).area())
            washers=pin(xx,yy,f.washer_seat,f.washer_seat+OUTER_WASHER,10)
            head_z=f.washer_seat+OUTER_WASHER
            screw=pin(xx,yy,head_z-OEM_SCREW,head_z,2)+pin(xx,yy,head_z,head_z+1.5,4.5)
            assembly = stud+washers+screw
            clear(stud,ring_sweep,"boss enters clamp from the open rear")
            clear(pin(xx,yy,f.root_z-.01,f.post_tip+.15,POST_DIAMETER+.30),ring,
                  "post radial clearance including 0.15 mm gauge")
            for name,part in objects.items():
                clear(assembly, part, "post / "+name)
            for item in package.values():
                gap=min(gap,item.min_gap(assembly,30))
            tool=pin(xx,yy,head_z+1.5,SEAM+9,4.5)
            for housing in (ring,frame):
                clear(tool,housing,"driver access from open back")
            clear(entry(stud),frame,"rear post insertion")
    # Glass to frame tolerance at square corners, and vertical dust shadow.
    broad = CrossSection.square((128.5,79.5),center=True)
    core = CrossSection.square((126.5,77.5),center=True)
    uncovered = (broad-core) - ring.project().offset(-.12)
    if uncovered.area() > 1e-5:
        raise ValueError(f"Opening through dust shelf: {uncovered.area():.3f} mm²")
    if min_bearing < 15:
        raise ValueError("Insufficient washer bearing area at a post slot")
    min_overlap=100
    for name in ("left ear","right ear"):
        ear=donor[name]
        for dx,dy in product((-.25,.25),repeat=2):
            shifted=ear.translate((dx,dy,0))
            area=(frame.slice(f.ear_z+EAR_PRELOAD-.01) ^ shifted.project()).area()
            min_overlap=min(area,min_overlap)
            free_ear=shifted.translate((0,0,-EAR_PRELOAD))
            if area<8 or abs((frame ^ free_ear).volume()-area*EAR_PRELOAD)>.006:
                raise ValueError("Nominal free ear preload is missing")
            if (frame ^ shifted.translate((0,0,-.005))).volume()<.035:
                raise ValueError("Front ear fails to catch the upper frame when lifted")
            clear(frame,shifted,name+" assembled ear is tangent to its upper lip")
            clear(frame,shifted.translate((0,0,.05)),name+" starts moving down freely")
            clear(ring,shifted.translate((0,0,.7)),name+" extra downward travel")
            def pivot(degrees):
                return shifted.translate((0,-f.beam_y,-f.root_z)).rotate((degrees,0,0)).translate((0,f.beam_y,f.root_z))
            if (frame ^ pivot(.28)).volume()<.4:
                raise ValueError("Front ear missed its lip when rotating about the rear posts")
            clear(frame,pivot(-.52),name+" downward movement at the upper frame")
            clear(ring,pivot(-.52),name+" downward movement at the ring")
    # Probe the four real faces on both sides of the solid ring, including a
    # small lateral registration error. Closing the housing traps the ring.
    for side,y in SEAT_LOCATIONS:
        probe=CrossSection.square((3.5,6.6),center=True).translate((65.25*side,y))
        for dx,dy in product((-.10,.10),repeat=2):
            ring_side=ring.slice((RING_TOP+RING_BACK)/2).translate((dx,dy))
            common=(probe ^ ring_side ^ frame.slice(RING_TOP-.01) ^ base.slice(RING_BACK+RING_PLAY+.01))
            if common.area()<13:
                raise ValueError("Insufficient support-ring capture at a housing seat")
    if (base ^ ring.translate((0,0,.01))).volume()<4.3 or (frame ^ ring.translate((0,0,-.05))).volume()<2:
        raise ValueError("Ring could escape from between the two housing halves")
    for x,y in CASE_MOUNTS:
        length = 8 if y<0 else (12 if y==0 else 18)
        head_z = e.bottom_z(y)+LIFT-.48
        tip_z = head_z-length
        engagement = SEAM-tip_z
        if not 2.0<=engagement<=4.20:
            raise ValueError("Case screw engagement or clearance to blind hole floor")
        through=pin(x,y,SEAM,head_z-1.03,2.0)
        clear(through,base,"case screw passes through base")
        clear(through,ring,"case screw bypasses the support ring")
        for label,part in package.items():
            clear(pin(x,y,tip_z,head_z,2.0),part,"case screw / "+label)
    print(f"Post / electronics >= {gap:.2f} mm; ear trial preload {EAR_PRELOAD:.2f} mm, minimum lip overlap {min_overlap:.2f} mm²; front backing flush, side capture allowance {RING_PLAY:.2f} mm")
    print(f"Glass rim {GLASS_W:.2f} x {GLASS_D:.2f} mm; post height {f.post_height:.2f}, tip {f.post_tip:.2f} mm; screw projection {OEM_SCREW+f.post_tip-f.washer_seat-OUTER_WASHER:.2f} mm")
    print(f"Minimum modelled bearing: washer {min_bearing:.2f} mm², root {min_root:.2f} mm² in the trial 6.5 x 6.2 mm island; post tip / washer {f.washer_seat-f.post_tip:.2f} mm")
    print(f"Steel field datum {f.field_z:.3f}, raised rail {f.root_z:.2f}, post tip {f.post_tip:.2f} mm; dust shadow verified")
    return parts


def export(parts):
    rotations = {"Top-frame":0, "OEM-support-ring":np.pi, "Base":np.pi-np.arctan(c.SLOPE),
                 "Switch-slider":-np.pi/2}
    for name, solid in parts.items():
        if len(solid.decompose())!=1: raise ValueError(name+" has detached material")
        raw=solid.to_mesh()
        mesh=trimesh.Trimesh(raw.vert_properties[:,:3],raw.tri_verts,process=True)
        mesh.apply_transform(trimesh.transformations.rotation_matrix(rotations[name],(1,0,0)))
        mesh.apply_translation((0,0,-mesh.bounds[0,2]))
        if not mesh.is_volume or mesh.body_count!=1: raise ValueError(name+" invalid mesh")
        mesh.export(ROOT/(name+".stl"))
        print(name,mesh.extents.round(3))


def print_pack():
    files = ("Top-frame.stl", "OEM-support-ring.stl", "Base.stl", "Switch-slider.stl",
             "README.zh-CN.md", "Assembly.png", "Installation.png", "Ring-installation.png",
             "Assembly-three-views.pdf", "Assembly-three-views.png", "Assembly-three-views-exterior.png",
             "Shell-support.png", "USB-C-wall.png",
             "Base-interior.png", "Housing-PCB.png", "Fit-guide.svg", "Rear-post.svg", "Rear-post.png",
             "Printed-parts.png", "Switch-slider-detail.png", "S1-and-rear-rail.png", "Front-platform-CAD.png", "FA401-OEM-BOM.xlsx")
    sources = {name:ROOT/name for name in files}
    for image in ("PCB-sides.png", "Placement.png", "Switch-detail.png"):
        sources[image] = ROOT.parent/"carrier"/image
    path = ROOT/"FA401-OEM-FDM.zip"
    tmp = path.with_suffix(".packing")
    with ZipFile(tmp, "w", compression=ZIP_DEFLATED, compresslevel=9) as archive:
        for name,source in sources.items():
            archive.write(source, name)
    with ZipFile(tmp) as archive:
        if archive.testzip() or any(archive.read(name)!=source.read_bytes() for name,source in sources.items()):
            raise ValueError("Print kit verification failed")
    tmp.replace(path)


if __name__=="__main__":
    if sys.argv[1:]==["--pack"]:
        print_pack()
    else:
        export(make(Fit()))
