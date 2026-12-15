"""9600 SLA upper frame and thumb slider. Native OEM coordinates, mm; +Z toward desk."""
from itertools import product
from pathlib import Path
import io
import sys

import numpy as np
from manifold3d import CrossSection, Manifold
import trimesh

import face_up_case as face

o, rear = face.o, face.rear
FIT = o.Fit()
GLASS_CLEAR = 0.55
SEAT_FACE = 7.80
PILLAR_D = 5.00
PILOT_D = 1.65
CASE_MOUNTS = [(sign*x, y) for x, y in ((50, -42.5), (67.05, 0), (50, 42.70)) for sign in (-1, 1)]
SKIRT_FRONT, SKIRT_REAR = 43.82, 45.37
SKIRT_TOP = 18.35  # Assembled Z; the H2 screw seat starts at 18.85.
BODY_FACE = 48.45
LEVER_PLAY = 0.50


def top_frame():
    # The two measured outlines can have different corner radii. Offsetting the
    # entire enclosing rectangle preserves the clearance even at a square corner.
    aperture = CrossSection.square((128, 78), center=True).offset(GLASS_CLEAR, circular_segments=64)
    frame = o.rr(-69, -45, 69, 45, .50, o.SEAM, 7.50)
    frame += Manifold.batch_hull([o.rr(-68.5, -44.5, 68.5, 44.5, 0, .02, 7),
                                 o.rr(-69, -45, 69, 45, .50, .52, 7.5)])
    frame -= o.rr(-67, -43, 67, 43, 2.0, o.SEAM+.1, 5.50)
    frame -= aperture.extrude(2.30).translate((0, 0, -.10))
    for sign in (-1, 1):
        x = sign*60.7
        frame += o.rr(x-3.70, -42.75, x+3.70, -39.65, .6, FIT.ear_z+o.EAR_PRELOAD, .55)
    for x, y in CASE_MOUNTS:
        frame += o.pin(x, y, 2.00, o.SEAM, PILLAR_D)
        frame -= o.pin(x, y, o.SEAM-4.50, o.SEAM+.10, PILOT_D)
    for sign, y in o.SEAT_LOCATIONS:
        x0, x1 = sorted((sign*64.55, sign*68.22))
        frame += o.rr(x0, y-3.4, x1, y+3.4, 2.00, SEAT_FACE, .65)
    # The revised base carries the whole 2 mm roof over its switch cavity.
    frame -= o.rr(-31.90, 42.70, -6.10, 48.15, 8.75, o.SEAM+.1, 1.05)
    return frame


def slider_at(detent):
    """Unmirrored cap in assembled coordinates, with the OEM frame's +Z lift included."""
    x, z = rear.SW_X+detent, rear.SW_Z
    # Preserve the rounded corners, lowering only the PCB-side edge so it
    # can pass H2 during the complete horizontal insertion stroke.
    lower = z-3.65
    upper = SKIRT_TOP-o.LIFT
    skirt = rear.rounded(x, (lower+upper)/2, 16.1, upper-lower, 1.1, SKIRT_FRONT, SKIRT_REAR)
    thumb = rear.rounded(x, z, 7.8, 4.50, 1.65, SKIRT_REAR-.12, BODY_FACE)
    # Two stiff, open-ended drive cheeks reach the stock trimmed lever in front
    # of the PCB. The broad skirt clears the board along its entire upper edge.
    cheeks = Manifold()
    for sign in (-1, 1):
        left, right = sorted((x+sign*1.50, x+sign*3.25))
        cheeks += rear.block(left, rear.STOP_FACE_Y, z-1.85, right, SKIRT_FRONT+.16, z+1.85)
    cap = skirt + cheeks + thumb
    drive = rear.block(x-1.50, rear.STOP_FACE_Y-.1, z-1.50, x+1.50, 44.85, z+1.50)
    # A shallow centred finger groove. Its bottom still has more than 3 mm of
    # material to the blind end of the lever pocket.
    groove = rear.rounded(x, z, 1.50, 1.40, .55, BODY_FACE-.30, BODY_FACE+.1)
    return (cap - drive - groove).translate((0, 0, o.LIFT))


def build():
    return top_frame(), slider_at(1.0)


def validate(frame, slider):
    f = FIT
    for label, solid in (("frame", frame), ("slider", slider)):
        assert len(solid.decompose()) == 1 and solid.volume() > 0, label
    # Two 2 mm body sections and the entire well, including square glass corners.
    for w, d in ((128, 77), (127, 78)):
        check = CrossSection.square((w, d), center=True).offset(.549, circular_segments=64)
        o.clear(frame, check.extrude(o.SEAM+2).translate((0,0,-.01)), "glass insertion")
    assert (PILLAR_D-PILOT_D)/2 > 1.5
    assert abs(69-67-2.0) < 1e-8
    for x, y in CASE_MOUNTS:
        gauge = CrossSection.circle(PILLAR_D/2-.012, 96).translate((x,y))
        gauge -= CrossSection.circle(PILOT_D/2+.012, 96).translate((x,y))
        assert (gauge-frame.slice(o.SEAM-.01)).area() < 1e-4, "screw wall"
    donor = o.donor_envelopes(f)
    for name, model in donor.items():
        o.clear(frame, model, name)
        for angle in np.linspace(0, 4, 17):
            tilted = model.translate((0, o.GLASS_D/2, 0)).rotate((angle, 0, 0))
            tilted = tilted.translate((0, -o.GLASS_D/2, .65))
            o.clear(frame, Manifold.batch_hull([tilted, tilted.translate((0,0,11))]), "donor insertion")
    for name in ("left ear", "right ear"):
        for dx, dy in product((-.25, .25), repeat=2):
            ear = donor[name].translate((dx, dy, 0))
            overlap = frame.slice(f.ear_z+o.EAR_PRELOAD-.01) ^ ear.project()
            assert overlap.area() > 8.0
            o.clear(frame, ear.translate((0,0,.05)), "downward ear clearance")
    # Check the whole worn-in backlash envelope, with the switch's lever at
    # either end of its nominal stroke. Physical end-stop contact transfers force.
    for detent, backlash in product((-1.0, 1.0), (-LEVER_PLAY, 0, LEVER_PLAY)):
        cap = slider_at(detent+backlash)
        lever = rear.lever(detent).translate((0,0,o.LIFT))
        o.clear(cap, lever, "switch engagement")
        o.clear(frame, cap, "switch to upper frame")
    assert 1.54 < SKIRT_REAR-SKIRT_FRONT < 1.56
    assert SKIRT_FRONT-rear.PCB_EDGE > .50
    assert abs(slider.bounding_box()[5]-SKIRT_TOP) < 1e-6
    assert face.B-SKIRT_TOP > .49999
    assert BODY_FACE-.30-44.85 > 3.0
    assert (4.50-1.40)/2 > 1.5  # Pad edge around the thumb recess.
    slot = rear.rounded(rear.SW_X, rear.SW_Z+o.LIFT, 12.0, 5.6, 2.10, 0, 1)
    opening = slot.rotate((-90,0,0)).slice(-.5)
    # The solid skirt at Y=45 has a convex outline. Covering the opening at
    # both endpoints also covers it at all intermediate slider positions.
    for extreme in (-(1+LEVER_PLAY), 1+LEVER_PLAY):
        skirt = slider_at(extreme).rotate((-90,0,0)).slice(-45)
        assert (opening-skirt).area() < 1e-6, "uncovered switch opening"
    # With 3.0 mm free width, the 2 mm shaft comes into contact on both drive
    # cheeks after 0.50 mm. Both end stops retain more than 2.7 mm² contact.
    for ds in (-1, 1):
        cap = slider_at(1.0+ds*(LEVER_PLAY+.01))
        engagement = (cap ^ rear.lever(1).translate((0,0,o.LIFT))).volume()/.01
        assert engagement > 2.7, engagement


def print_stl(name, model, angle):
    raw = model.to_mesh()
    mesh = trimesh.Trimesh(raw.vert_properties[:, :3], raw.tri_verts, process=True)
    mesh.apply_transform(trimesh.transformations.rotation_matrix(angle, (1,0,0)))
    mesh.apply_translation((0, 0, -mesh.bounds[0, 2]))
    data = mesh.export(file_type="stl")
    check = trimesh.load_mesh(io.BytesIO(data), file_type="stl")
    assert check.is_volume and check.is_watertight and check.body_count == 1
    assert abs(check.volume-model.volume()) < .05
    (HERE/name).write_bytes(data)


if __name__ == "__main__":
    top, cap = build()
    validate(top, cap)
    print_stl("Top-frame.stl", top, 0)
    print_stl("Switch-slider.stl", cap, -np.pi/2)
    print("Top rim and side walls 2.00 mm; screw bore walls 1.675 mm; glass side allowance >=0.55 mm.")
    print("Slider skirt 1.55 mm, drive cheek 1.75 mm, blind drive wall 3.30 mm.")
