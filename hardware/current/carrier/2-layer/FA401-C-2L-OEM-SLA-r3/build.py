"""Build the latest FA401-C-2L-OEM-SLA-r3 enclosure from the parametric CAD sources.

This is the only enclosure revision kept in the repository; the R2/face-up references
below describe the historical baseline used for the R3 changes.

Changes relative to R2:
1. Top-frame:
   - Extend the two front ear-stop lips by +0.50 mm toward +Z
     (Z = 2.40 -> 2.90 mm; raised 0.50 mm in upside-down assembly orientation,
     lowered 0.50 mm relative to the outer shell in desk-down orientation).
   - Shrink top-frame glass aperture from 127.00 x 78.00 mm (R1.50) to 126.50 x 77.90 mm (R0.80)
     (left/right each inset 0.25 mm -> -0.50 mm width; front/rear each inset 0.05 mm -> -0.10 mm depth).
   - Replace direct plastic-tapping pilots with 6 reinforced side-entry M2 square nut bosses
     (4.0 x 4.0 mm square nut, 1.2 or 1.6 mm thick) and Ø2.30 mm clearance bores.
   - Thicken top-frame rear inner wall (|X| <= 44, Z = 1.00..10.50) inward to Y = +42.40 mm
     so it registers directly against the base rear shoulders (Y = +42.30, 0.10 mm gap).
   - Sync rear washer relief pockets to the updated rear post centers (-54.3, 0.2, +54.7 mm).
2. OEM-support-ring:
   - Step the front support platform down toward +Z:
     * Center S1 button support (|X| <= 10.0 mm): lowered 0.50 mm (Z = 1.75 -> 2.25 mm).
     * Left/right metal spring-leaf supports (|X| > 10.0 mm): lowered 2.00 mm (Z = 1.75 -> 3.75 mm).
   - Raise rear beam bearing land by 0.65 mm toward glass (root_z 3.65 -> 3.00 mm)
     while keeping outer washer_seat unchanged at 8.65 mm.
   - Trim ring rear outer edge ([-45,-28] and [12,45]) inward to Y = +42.25 mm to clear the thickened
     top-frame rear wall; keep ring underside completely flat at Z = 9.80 mm for easy printing.
   - Update rear three post openings:
     * Post centers: (-56.5, 0.2, 57.3) -> (-54.3, 0.2, 54.7) mm (middle unchanged; 54.5 mm pitch).
     * Bore diameter: 6.0 -> 5.0 mm (root lead-in 6.3 -> 5.3 mm) for 4.0 mm metal studs.
3. OEM-Base-59mm and Switch-slider: unchanged from the historical baseline.
"""
from dataclasses import replace
from hashlib import sha256
from io import BytesIO
from itertools import combinations, product
import json
from math import atan, pi
from pathlib import Path
import sys

import numpy as np
import shapely
import trimesh
from manifold3d import CrossSection, Manifold, Mesh

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "lib"))
import verify_assembly as qa

m, o, e = qa.m, qa.o, qa.e

EAR_LIP_DROP = 0.50          # +Z shift for top-frame front ear lips (2.40 -> 2.90 mm)
EAR_LIP_Z = o.Fit().ear_z + o.EAR_PRELOAD + EAR_LIP_DROP  # 2.90 mm
S1_DROP = 0.50               # +Z shift for center S1 button pad (1.75 -> 2.25 mm)
LEAF_DROP = 2.00             # +Z shift for left/right metal spring-leaf pads (1.75 -> 3.75 mm)
S1_PAD_Z = o.PLATFORM_Z + S1_DROP        # 2.25 mm
LEAF_PAD_Z = o.PLATFORM_Z + LEAF_DROP    # 3.75 mm
S1_PAD_HALF_W = 10.0         # Matches platform_outline() central trapezoidal transition

GLASS_W_R3 = 126.50          # -0.50 mm total width (left/right each -0.25 mm)
GLASS_D_R3 = 77.90           # -0.10 mm total depth (front/rear each -0.05 mm)
RIM_CORNER_R3 = 0.80         # User-measured glass corner radius ~1.0 mm (slightly <1 mm); down from 1.50 mm

# Reinforced side-entry M2 square nut bosses (4.0 x 4.0 mm, fits both 1.2 mm DIN 562 and 1.6 mm standard)
NUT_W = 4.00
NUT_SLOT_W = 4.20            # +0.20 mm width clearance (flat-to-flat anti-rotation)
NUT_SLOT_BACK = 2.05         # Flat back wall at -2.05 mm from bore axis
NUT_SLOT_H = 1.80            # Fits both 1.2 mm and 1.6 mm thick M2 square nuts
CASE_BORE_CLEARANCE = 2.30   # Free-running M2 clearance hole (no plastic tapping)
TIP_RELIEF_Z = 1.80          # Screw tip pocket ceiling (leaves 1.80 mm solid top rim)

REAR_LIFT_R3 = 0.65          # Raise rear beam root_z toward -Z (3.65 -> 3.00 mm); washer_seat stays 8.65 mm
WASHER_SEAT_R3 = o.Fit().washer_seat  # Keep original 8.65 mm outer washer seat
POST_PITCH_R3 = 54.5         # Midpoint of user-measured 5.4-5.5 cm spacing
POST_CENTRES_R3 = (round(0.2 - POST_PITCH_R3, 2), 0.2, round(0.2 + POST_PITCH_R3, 2))  # (-54.3, 0.2, 54.7)
POST_BORE_R3 = 5.0           # User-requested 5.0 mm bore for 4.0 mm metal studs
ROOT_ENTRY_R3 = 5.3          # 0.15 mm radial lead-in chamfer at post root
POST_OFFSET_R3 = 0.35        # Diagonal offset <= 0.35*sqrt(2)=0.495 mm fits Ø4.0 stud in Ø5.0 bore


def solid_from(mesh):
    return Manifold(Mesh(mesh.vertices.astype("float32"), mesh.faces.astype("uint32")))


def read_mesh(data):
    mesh = trimesh.load_mesh(BytesIO(data), file_type="stl")
    assert mesh.is_volume and mesh.is_watertight and mesh.body_count == 1
    return mesh


def solid_to_stl(solid, angle):
    raw = solid.to_mesh()
    xyz = trimesh.transform_points(
        raw.vert_properties[:, :3],
        trimesh.transformations.rotation_matrix(angle, (1, 0, 0)),
    )
    xyz[:, 2] -= xyz[:, 2].min()
    return trimesh.Trimesh(xyz, raw.tri_verts, process=True).export(file_type="stl")


def add_square_nut_bosses(frame):
    """Add 6 wide reinforced bosses above the support ring with side-entry M2 square nut pockets."""
    # Square nut pocket 2D profile in local coordinates:
    #   +v points inward (toward case interior, entry mouth)
    #   -v points toward outer wall (flat back stop at v = -NUT_SLOT_BACK = -2.05 mm)
    #   u is along the wall (slot width = NUT_SLOT_W = 4.20 mm)
    half_w = NUT_SLOT_W / 2.0
    pocket_2d = CrossSection([[
        (-half_w, -NUT_SLOT_BACK),
        (half_w, -NUT_SLOT_BACK),
        (half_w, 5.5),
        (-half_w, 5.5),
    ]])

    for x, y in o.CASE_MOUNTS:
        if y < 0:
            # Front mounts (±50, -42.5): clear of front beam (Y=-39.65) and ring band (Z=7.80)
            boss = o.rr(x - 4.8, -44.95, x + 4.8, -39.85, 0.72, 7.50, 0.8)
            slot_z0 = 4.20
            rot_deg = 0.0       # +v -> +Y (inward)
        elif y > 0:
            # Rear mounts (±50, +42.5): stop above ring rear web (Z=6.65)
            boss = o.rr(x - 4.8, 39.85, x + 4.8, 44.95, 0.72, 6.45, 0.8)
            slot_z0 = 3.60
            rot_deg = 180.0     # +v -> -Y (inward)
        else:
            # Middle mounts (±66.5, 0): clear of steel edge (|X|=63.75) and ring waist (Z=7.40)
            x0, x1 = sorted((np.sign(x) * 64.00, np.sign(x) * 68.95))
            boss = o.rr(x0, -5.0, x1, 5.0, 0.72, 7.20, 0.8)
            slot_z0 = 4.20
            rot_deg = -90.0 if x < 0 else 90.0  # +v -> inward (±X)

        frame += boss
        slot = pocket_2d.rotate(rot_deg).extrude(NUT_SLOT_H).translate((x, y, slot_z0))
        frame -= slot
        # Replace Ø1.65 tapping pilot with Ø2.30 free-running clearance bore up to TIP_RELIEF_Z
        frame -= o.pin(x, y, TIP_RELIEF_Z, o.SEAM + 0.1, CASE_BORE_CLEARANCE)

    # Thicken rear inner wall over the two base rear-shoulder spans ([-44,-30] and [14,44],
    # clear of ±50 rear nut bosses and middle washer pocket) from Y=43.10 inward to Y=42.40
    # so the top frame registers directly against the base rear shoulders (Y=42.30, 0.10 mm gap).
    for x0, x1 in ((-44.0, -30.0), (14.0, 44.0)):
        frame += o.rr(x0, 42.40, x1, 44.95, 1.00, o.SEAM, 0.4)

    return frame


def build_r3_ring(fit):
    wall = qa.ring.WALL
    # Base ring perimeter + thickened 2.00 mm SLA band (Z = 7.80..9.80).
    top = o.RING_BACK - wall
    ring = qa.ring.outside(top, o.RING_BACK)
    ring -= o.rr(-62.35, -37.6, 62.35, 37.6, top - 0.1, o.RING_BACK + 0.1, 1.6)

    # Stepped front platform: S1 button pad at Z=2.25 (|X|<=10), metal leaf pads at Z=3.75.
    outline = o.platform_outline()
    s1_outline = outline ^ CrossSection.square((2 * S1_PAD_HALF_W, 20.0), center=True).translate((0, -36.0))
    ring += outline.extrude(o.RING_BACK - LEAF_PAD_Z).translate((0, 0, LEAF_PAD_Z))
    ring += s1_outline.extrude(o.RING_BACK - S1_PAD_Z).translate((0, 0, S1_PAD_Z))
    ring += o.rr(-56, -39.65, 56, -34.55, o.PLATFORM_WEB_Z, o.RING_BACK, 0.45)

    # Side waist reinforcements around middle case pillars.
    for side in (-1, 1):
        x0, x1 = sorted((side * o.WAIST_IN, side * 66.80))
        ring += o.rr(x0, -9.5, x1, 9.5, o.WAIST_FACE, o.RING_BACK, 3.10)

    # Rear beam web and continuous root bearing land (2.00 mm floor under unchanged 8.65 mm washer seats).
    web_top = WASHER_SEAT_R3 - wall
    web = o.rr(
        -qa.ring.WEB_HALF_SPAN,
        fit.beam_y - qa.ring.WEB_HALF_WIDTH,
        qa.ring.WEB_HALF_SPAN,
        fit.beam_y + qa.ring.WEB_HALF_WIDTH,
        web_top,
        o.RING_BACK,
        qa.ring.WEB_INSET_RADIUS,
    )
    root_half_width = ROOT_ENTRY_R3 / 2 + wall + 0.10
    land = o.rr(
        min(fit.post_centres) - o.REAR_END_MARGIN,
        fit.beam_y - root_half_width,
        max(fit.post_centres) + o.REAR_END_MARGIN,
        fit.beam_y + root_half_width,
        fit.root_z,
        o.RING_BACK,
        0.65,
    )
    ring += (web ^ qa.ring.outside(web_top, o.RING_BACK)) + land

    # Three 5.0 mm post bores with 5.3 mm root lead-in and rear washer pockets.
    for x in fit.post_centres:
        ring -= o.pin(x, fit.beam_y, fit.root_z - 0.1, o.RING_BACK + 0.1, POST_BORE_R3)
        lead_in = Manifold.cylinder(0.17, ROOT_ENTRY_R3 / 2 + 0.01, POST_BORE_R3 / 2 - 0.01, 64)
        ring -= lead_in.translate((x, fit.beam_y, fit.root_z - 0.01))
        ring -= qa.ring.rear_relief(x, fit).extrude(o.RING_BACK + 0.1 - WASHER_SEAT_R3).translate(
            (0, 0, WASHER_SEAT_R3)
        )

    # Trim ring rear outer edge over the two base rear-shoulder spans ([-45,-28] and [12,45])
    # to Y = +42.25 mm to clear the thickened top-frame rear wall (Y=42.40) while keeping full
    # 2.10 mm wall behind the center washer pocket (X=0.2) and a completely flat Z=9.80 underside.
    for x0, x1 in ((-45.0, -28.0), (12.0, 45.0)):
        ring -= e.box(x0, 42.25, 0.0, x1, 44.0, o.SEAM + 0.2)

    for x, y in qa.ring.CASE_MOUNTS:
        ring -= o.pin(x, y, fit.root_z - 0.1, o.SEAM + 0.1, qa.ring.CASE_CLEARANCE_D)
    return ring


def check_stepped_platform(ring, base):
    outline = o.platform_outline()
    s1_zone = outline ^ CrossSection.square((2 * S1_PAD_HALF_W, 20.0), center=True).translate((0, -36.0))
    leaf_zone = outline - CrossSection.square((2 * S1_PAD_HALF_W, 20.0), center=True).translate((0, -36.0))

    assert (outline ^ ring.slice(S1_PAD_Z - 0.02)).area() < 1e-5
    mid_s1 = ring.slice((S1_PAD_Z + LEAF_PAD_Z) / 2)
    assert (s1_zone - mid_s1).area() < 1e-4
    assert (leaf_zone ^ mid_s1).area() < 1e-5
    for depth in (LEAF_PAD_Z + 0.02, (LEAF_PAD_Z + o.RING_BACK) / 2, o.RING_BACK - 0.02):
        assert (outline - ring.slice(depth)).area() < 1e-4

    s1_face = ring.slice(S1_PAD_Z + 0.02)
    leaf_face = ring.slice(LEAF_PAD_Z + 0.02)
    s1_pt = CrossSection.circle(0.04).translate((o.CONTACT_X, o.CONTACT_Y))
    leaf_rects = [CrossSection.square((10.0, 1.0), center=True).translate((x, o.LEAF_Y)) for x in o.LEAF_X]
    fold = o.box(-54.5, o.STRIP_FRONT_Y, 1.0, 54.5, -27.0, 8.0)
    for dx, dy in product((-0.40, 0.40), (-0.45, 0.45)):
        assert (s1_pt.translate((dx, dy)) - s1_face).area() < 1e-5
        for rect in leaf_rects:
            assert (rect.translate((dx, dy)) - leaf_face).area() < 1e-5
        o.clear(ring, fold.translate((dx, dy, 0)), "upright fold at trial displacement")

    backing = CrossSection.square((108.0, 4.0), center=True).translate((0, -37.25))
    for section in (ring.slice(o.RING_BACK - 0.002), base.slice(o.RING_BACK + 0.002)):
        assert (backing - section).area() < 1e-4


def check_rear_bores_and_ligaments(ring, fit):
    # Verify exact bore diameter (5.0 mm) and center coordinates at mid-height of the bore.
    z_mid = (fit.root_z + WASHER_SEAT_R3) / 2
    section = ring.slice(z_mid)
    probed = []
    for x in fit.post_centres:
        # Measure horizontal and vertical diameters via outward ray casts from bore center.
        x_pos = ring.ray_cast((x, fit.beam_y, z_mid), (x + 10, fit.beam_y, z_mid))[0].position[0]
        x_neg = ring.ray_cast((x, fit.beam_y, z_mid), (x - 10, fit.beam_y, z_mid))[0].position[0]
        y_pos = ring.ray_cast((x, fit.beam_y, z_mid), (x, fit.beam_y + 10, z_mid))[0].position[1]
        y_neg = ring.ray_cast((x, fit.beam_y, z_mid), (x, fit.beam_y - 10, z_mid))[0].position[1]
        dx = round(float(x_pos - x_neg), 4)
        dy = round(float(y_pos - y_neg), 4)
        cx = round(float((x_pos + x_neg) / 2), 4)
        cy = round(float((y_pos + y_neg) / 2), 4)
        assert abs(dx - POST_BORE_R3) < 0.01 and abs(dy - POST_BORE_R3) < 0.01, (dx, dy)
        assert abs(cx - x) < 0.005 and abs(cy - fit.beam_y) < 0.005, (cx, cy)
        probed.append({"centerXY": [cx, cy], "diameterXY": [dx, dy]})

    # Verify washer bearing area across all 9 offsets per post and XY ligament >= 2.00 mm.
    washer_face = ring.slice(WASHER_SEAT_R3 - 0.005)
    bearing_min = float("inf")
    offsets = list(product((-POST_OFFSET_R3, 0.0, POST_OFFSET_R3), repeat=2)) + [
        (-0.50, 0.0), (0.50, 0.0), (0.0, -0.50), (0.0, 0.50)
    ]
    for x in fit.post_centres:
        for dx, dy in offsets:
            xx, yy = x + dx, fit.beam_y + dy
            o.clear(o.pin(xx, yy, fit.root_z, fit.post_tip + 0.15, o.POST_DIAMETER), ring, "Ø4.0 stud in Ø5.0 bore")
            o.clear(o.pin(xx, yy, WASHER_SEAT_R3, WASHER_SEAT_R3 + o.OUTER_WASHER, 10.0), ring, "offset washer")
            o.clear(o.pin(xx, yy, WASHER_SEAT_R3 + o.OUTER_WASHER, o.SEAM + 9, 4.5), ring, "screw head and driver")
            footprint = (CrossSection.circle(qa.ring.WASHER_RADIUS, 96) - CrossSection.circle(1.1, 48)).translate((xx, yy))
            bearing_min = min(bearing_min, (washer_face ^ footprint).area())
    assert bearing_min >= 50.0, bearing_min

    levels = (
        fit.root_z + 0.0001,
        fit.root_z + 0.25,
        WASHER_SEAT_R3 - qa.ring.WALL + 0.001,
        o.WAIST_FACE + 0.001,
        o.RING_BACK - qa.ring.WALL + 0.001,
        WASHER_SEAT_R3 + 0.001,
        o.RING_BACK - 0.001,
    )
    min_ligament = float("inf")
    for z in levels:
        edges = [shapely.LinearRing(p) for p in ring.slice(z).to_polygons()]
        spacing = min(a.distance(b) for a, b in combinations(edges, 2))
        assert spacing >= qa.ring.WALL - 0.0001, f"XY ligament at Z={z:.4f}: {spacing:.4f} mm"
        min_ligament = min(min_ligament, spacing)

    return probed, round(float(bearing_min), 3), round(float(min_ligament), 4)


def build():
    names = ("Top-frame", "OEM-support-ring", "OEM-Base-59mm", "Switch-slider")
    files = {}

    fit_nom = o.Fit()
    fit_r3_frame = replace(fit_nom, ear_z=fit_nom.ear_z + EAR_LIP_DROP)
    fit_r3 = replace(
        fit_r3_frame,
        post_centres=POST_CENTRES_R3,
        root_z=round(fit_nom.root_z - REAR_LIFT_R3, 3),
    )

    # 1. Top-frame: native CAD with R3 aperture (126.50 x 77.90 mm), R3 ear_z (+0.50 mm),
    # and R2 four inner seats (-0.40 mm).
    # With 5.0 mm bores (<=0.50 mm radial play), Ø10 washers at (-54.3, 0.2, 54.7) clear the
    # intact Ø4.6 mm rear case pillars at (±50, 42.5) by >0.68 mm without needing extra cutouts.
    old_frame = o.cabinets(fit_nom)[0]
    seat_masks = Manifold()
    for side, y in o.SEAT_LOCATIONS:
        a, b = sorted((side * 63.70, side * 67.00))
        seat_masks += e.box(a, y - 3.50, 7.80, b, y + 3.50, 8.21)
    orig_gw, orig_gd, orig_rc = o.GLASS_W, o.GLASS_D, o.RIM_CORNER
    o.GLASS_W, o.GLASS_D, o.RIM_CORNER = GLASS_W_R3, GLASS_D_R3, RIM_CORNER_R3
    try:
        frame_cad = add_square_nut_bosses(o.cabinets(fit_r3_frame)[0] - seat_masks)
    finally:
        o.GLASS_W, o.GLASS_D, o.RIM_CORNER = orig_gw, orig_gd, orig_rc
    raw_frame = frame_cad.to_mesh()
    files["Top-frame"] = trimesh.Trimesh(raw_frame.vert_properties[:, :3], raw_frame.tri_verts, process=True).export(file_type="stl")

    # 2. OEM-support-ring: R1/R2 2.00 mm rear wall + R3 stepped front platform + R3 5.0 mm bores at (-54.3, 0.2, 54.7).
    ring = build_r3_ring(fit_r3)
    files["OEM-support-ring"] = qa.ring.print_mesh(ring).export(file_type="stl")

    lower = qa.base.base_before_sla()
    cap = m.rear.slider().translate((0, 0, m.L))
    files["OEM-Base-59mm"] = solid_to_stl(lower, pi - atan(o.c.SLOPE))
    files["Switch-slider"] = solid_to_stl(cap, -pi / 2)

    meshes = {n: read_mesh(blob) for n, blob in files.items()}
    frame = solid_from(meshes["Top-frame"])
    assert np.allclose(old_frame.bounding_box(), frame.bounding_box(), atol=1e-4)

    # Probe exact Z heights on finished solids via ray_cast.
    ear_lip_measured = []
    for s in (-1, 1):
        hit = frame.ray_cast((s * 60.7, -41.2, 2.0), (s * 60.7, -41.2, 5.0))[0].position[2]
        assert abs(hit - EAR_LIP_Z) < 1e-4, hit
        ear_lip_measured.append(round(float(hit), 4))

    s1_z_measured = float(ring.ray_cast((o.CONTACT_X, o.CONTACT_Y, 0.0), (o.CONTACT_X, o.CONTACT_Y, 10.0))[0].position[2])
    leaf_z_measured = [
        round(float(ring.ray_cast((x, o.LEAF_Y, 0.0), (x, o.LEAF_Y, 10.0))[0].position[2]), 4)
        for x in o.LEAF_X
    ]
    assert abs(s1_z_measured - S1_PAD_Z) < 1e-4, s1_z_measured
    assert all(abs(z - LEAF_PAD_Z) < 1e-4 for z in leaf_z_measured), leaf_z_measured

    # Probe exact glass aperture bounds at Z = 0.12 mm (vertical land).
    ap_bounds = np.array((CrossSection.square((132, 83), center=True) - frame.slice(0.12)).bounds())
    ap_w = round(float(ap_bounds[2] - ap_bounds[0]), 4)
    ap_d = round(float(ap_bounds[3] - ap_bounds[1]), 4)
    assert np.allclose(ap_bounds, [-GLASS_W_R3 / 2, -GLASS_D_R3 / 2, GLASS_W_R3 / 2, GLASS_D_R3 / 2], atol=0.012), ap_bounds

    rear_land_z_measured = round(
        float(ring.ray_cast((25.0, fit_r3.beam_y, 0.0), (25.0, fit_r3.beam_y, 10.0))[0].position[2]),
        4,
    )
    assert abs(rear_land_z_measured - fit_r3.root_z) < 1e-4, rear_land_z_measured

    probed_bores, min_washer_bearing, min_xy_ligament = check_rear_bores_and_ligaments(ring, fit_r3)

    report = {
        "baseline": "parametric CAD sources",
        "r3ChangesMm": {
            "topFrameAperture": {
                "from": [orig_gw, orig_gd],
                "to": [GLASS_W_R3, GLASS_D_R3],
                "delta": [round(GLASS_W_R3 - orig_gw, 3), round(GLASS_D_R3 - orig_gd, 3)],
                "cornerRadiusFrom": orig_rc,
                "cornerRadiusTo": RIM_CORNER_R3,
            },
            "topFrameSquareNutBosses": {
                "nutType": "M2 square nut (4.0 x 4.0 mm, fits 1.2 mm DIN 562 and 1.6 mm standard)",
                "slotWidthMm": NUT_SLOT_W,
                "slotHeightMm": NUT_SLOT_H,
                "clearanceBoreMm": CASE_BORE_CLEARANCE,
                "recommendedScrews": {"front": "M2x12", "middle": "M2x16", "rear": "M2x22"},
            },
            "topFrameEarLipZ": {"from": round(fit_nom.ear_z + o.EAR_PRELOAD, 3), "to": EAR_LIP_Z, "deltaZ": EAR_LIP_DROP},
            "ringS1PadZ": {"from": o.PLATFORM_Z, "to": S1_PAD_Z, "deltaZ": S1_DROP, "xRange": [-S1_PAD_HALF_W, S1_PAD_HALF_W]},
            "ringLeafPadZ": {"from": o.PLATFORM_Z, "to": LEAF_PAD_Z, "deltaZ": LEAF_DROP},
            "ringRearBeamLift": {
                "rootZFrom": round(fit_nom.root_z, 3),
                "rootZTo": fit_r3.root_z,
                "washerSeat": round(WASHER_SEAT_R3, 3),
                "deltaZ": -REAR_LIFT_R3,
            },
            "rearPostCentresX": {"from": list(fit_nom.post_centres), "to": list(POST_CENTRES_R3), "pitchMm": POST_PITCH_R3},
            "rearPostBoreDiameter": {"from": o.POST_BORE, "to": POST_BORE_R3, "rootEntryTo": ROOT_ENTRY_R3},
        },
        "probedGeometryMm": {
            "topFrameApertureAtZ012": [ap_w, ap_d],
            "topFrameEarLipsZ": ear_lip_measured,
            "ringS1CenterZ": round(s1_z_measured, 4),
            "ringLeavesZ": leaf_z_measured,
            "ringRearLandZ": rear_land_z_measured,
            "rearBores": probed_bores,
            "minWasherBearingMm2": min_washer_bearing,
            "minRingXyLigamentMm": min_xy_ligament,
        },
        "sha256": {n: sha256(v).hexdigest() for n, v in files.items()},
    }

    for name, solid, angle in (
        ("OEM-support-ring", ring, pi),
        ("OEM-Base-59mm", lower, pi - atan(o.c.SLOPE)),
        ("Switch-slider", cap, -pi / 2),
    ):
        xyz = trimesh.transform_points(
            solid.to_mesh().vert_properties[:, :3],
            trimesh.transformations.rotation_matrix(angle, (1, 0, 0)),
        )
        xyz[:, 2] -= xyz[:, 2].min()
        actual = meshes[name].vertices
        assert max(qa.cKDTree(xyz).query(actual)[0].max(), qa.cKDTree(actual).query(xyz)[0].max()) < 0.0002
        assert abs(meshes[name].volume - solid.volume()) < 0.10

    checks = []

    def clear(a, b, label):
        overlap = (a ^ b).volume()
        if overlap > 0.0001:
            raise ValueError(f"{label}: {overlap:.6f} mm3")
        checks.append(label)

    shell = {"frame": frame, "ring": ring, "base": lower}
    for (a, sa), (b, sb) in combinations(shell.items(), 2):
        clear(sa, sb, a + "/" + b)
    entry = ring.minkowski_sum(e.box(-1e-7, -1e-7, 0, 1e-7, 1e-7, 11))
    clear(entry, frame, "ring entry 11mm")
    for side, y in o.SEAT_LOCATIONS:
        x = side * 65.25
        top = frame.ray_cast((x, y, 7.0), (x, y, 10.0))[0].position[2]
        underside = ring.ray_cast((x, y, 7.0), (x, y, 10.0))[0].position[2]
        assert abs(top - 7.8) < 1e-5 and abs(top - underside) < 1e-5

    check_stepped_platform(ring, lower)

    # Check rear screws/washers/studs at updated post centers across diagonal and axial offsets.
    offsets = list(product((-POST_OFFSET_R3, 0.0, POST_OFFSET_R3), repeat=2)) + [
        (-0.50, 0.0), (0.50, 0.0), (0.0, -0.50), (0.0, 0.50)
    ]
    for x in fit_r3.post_centres:
        for dx, dy in offsets:
            xx, yy = x + dx, fit_r3.beam_y + dy
            z = WASHER_SEAT_R3 + o.OUTER_WASHER
            hardware = (
                o.pin(xx, yy, fit_r3.root_z, fit_r3.post_tip, o.POST_DIAMETER)
                + o.pin(xx, yy, WASHER_SEAT_R3, z, 10)
                + o.pin(xx, yy, z - o.OEM_SCREW, z, 2)
                + o.pin(xx, yy, z, z + 1.5, 4.5)
            )
            for n, p in shell.items():
                clear(hardware, p, "rear screw and washer/" + n)

    # Verify all 6 M2 square nuts (4.0 x 4.0 x 1.6 mm max) fit cleanly inside their pockets and M2 screws engage them.
    sq_nut_2d = CrossSection.square((NUT_W, NUT_W), center=True)
    for x, y in o.CASE_MOUNTS:
        slot_z0 = 3.60 if y > 0 else 4.20
        nut_solid = sq_nut_2d.extrude(1.60).translate((x, y, slot_z0 + 0.10))
        clear(nut_solid, frame, f"M2 square nut fit at ({x},{y})")
        clear(nut_solid, ring, f"M2 square nut / ring at ({x},{y})")
        length = 12 if y < 0 else (16 if y == 0 else 22)
        head_z = e.bottom_z(y) + m.L - 0.48
        tip_z = head_z - length
        assert TIP_RELIEF_Z + 0.15 < tip_z < slot_z0, f"Screw M2x{length} tip_z={tip_z:.2f} vs slot_z0={slot_z0}"
        clear(o.pin(x, y, tip_z, o.SEAM, 2.0), frame, f"M2x{length} screw clearance in frame at ({x},{y})")
        clear(o.pin(x, y, o.SEAM + 0.001, 32, 2.0), lower, "original case screw/base")
        clear(o.pin(x, y, 0.72, o.SEAM, 3.8 if y == 0 else 4.6), entry, "original case pillar/ring")

    o.GLASS_W, o.GLASS_D, o.RIM_CORNER = GLASS_W_R3, GLASS_D_R3, RIM_CORNER_R3
    try:
        donors = o.donor_envelopes(fit_r3)
    finally:
        o.GLASS_W, o.GLASS_D, o.RIM_CORNER = orig_gw, orig_gd, orig_rc
    for n, p in donors.items():
        for label, part in shell.items():
            clear(p, part, n + "/" + label)
        if n.endswith("ear"):
            moved = p.translate((0, -fit_r3.beam_y, -fit_r3.root_z)).rotate((-0.52, 0, 0)).translate((0, fit_r3.beam_y, fit_r3.root_z))
            clear(moved, ring, n + " click/ring")
            clear(moved, frame, n + " click/frame")

    cell = m.installed(o.c.installed_cell(36.2, 53.21, 4.6))
    can = qa.capacitor_max()
    parts = {
        "carrier": m.board_body(),
        "C12 tolerance and vent": can,
        "SuperMini": m.installed(e.module_body()),
        "EDGE components": sum(qa.edge_bodies().values(), Manifold()),
        "switch housing": m.installed(e.box(14.65, 38.4, e.CARRIER_FACE - 4.70, 23.35, 42.90, e.CARRIER_FACE)),
        "USB shell": m.installed(m.rear.shell_gauge(m.rear.MOUTH_Y - 7.35, m.rear.MOUTH_Y)),
        "solder": m.installed(e.solder_tails()) + m.switch_tails(),
    }
    caps = {str(d): m.installed(m.rear.slider(d)) for d in (-1, 1)}
    for label, p in {
        **parts,
        "battery": cell,
        "battery leads": m.installed(e.battery_harness()),
        "panel leads": m.installed(e.panel_harness()),
        "module leads": m.installed(e.usb_harness()),
        "board fasteners": m.installed(e.fasteners(e.bottom_z)),
    }.items():
        for n, s in shell.items():
            clear(p, s, label + "/" + n)
    for label, p in parts.items():
        clear(p, cell, label + "/battery")
        slide, drop = (
            qa.circuit_board_slide()
            if label == "carrier"
            else (m.sweep(p, (0, -m.INSERT, 0)), m.sweep(p.translate((0, -m.INSERT, 0)), (0, 0, -17)))
        )
        for n, s in {"base": lower, **caps}.items():
            clear(slide, s, label + " slide/" + n)
            clear(drop, s, label + " drop/" + n)

    sweep = qa.slider_path(m.installed(m.rear.slider(-1.24)), dx=-2.48)
    for n, s in shell.items():
        clear(sweep, s, "switch travel/" + n)
    for n, cap_obj in caps.items():
        clear(qa.slider_path(cap_obj, dy=-m.INSERT), lower, "cap insertion/" + n)
        clear(qa.slider_path(cap_obj.translate((0, -m.INSERT, 0)), dz=-19), lower, "cap drop/" + n)

    shoulder = m.rear.MOUTH_Y + m.rear.MATED_SHOULDER
    z = m.rear.USB_Z + m.L
    grip = e.box(-6.5, shoulder, z - 3.5, 6.5, shoulder + 20, z + 3.5)
    report["usb13x7Sweep25mm"] = {}
    for n, s in {**shell, "sliderFullTravel": sweep}.items():
        extended = m.sweep(grip, (0, 25, 0))
        clear(extended, s, "13x7 grip/" + n)
        clear(m.installed(m.rear.plug_gauge()), s, "plug nose/" + n)
        report["usb13x7Sweep25mm"][n] = round(extended.min_gap(s, 20), 4)

    thick, pairs = qa.ring.vertical_wall_audit(meshes["OEM-support-ring"])
    assert thick >= 1.9999, thick
    report.update(
        ringMinZMm=round(thick, 5),
        ringProjectionPairs=pairs,
        c12WorstToBaseMm=round(can.min_gap(lower, 5), 4),
        interferenceChecks=len(checks),
    )

    for n, data in files.items():
        (HERE / (n + ".stl")).write_bytes(data)
    (HERE / "check.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    build()
