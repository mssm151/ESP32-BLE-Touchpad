"""Verify the four released STL meshes against their CAD and the assembled EDGE hardware."""
import csv
import hashlib
import json
import sys
from itertools import product
from math import atan, cos, pi, radians, sin
from pathlib import Path

import numpy as np
import trimesh
from manifold3d import CrossSection, Manifold, OpType, triangulate
from scipy.spatial import cKDTree

import base
import ring
import top_slider

m = base.m
o, e = m.o, m.e
HERE = Path(__file__).resolve().parent
EPS = 1e-5  # mm³ for volume intersections, including nominal contact.


def verify_mesh(name, solid, angle):
    path = HERE / (name + ".stl")
    mesh = trimesh.load_mesh(path)
    assert mesh.is_volume and mesh.is_watertight and mesh.body_count == 1, name
    rotation = trimesh.transformations.rotation_matrix(angle, (1, 0, 0))
    native = trimesh.transform_points(solid.to_mesh().vert_properties[:, :3], rotation)
    native[:, 2] -= native[:, 2].min()
    error = max(cKDTree(native).query(mesh.vertices)[0].max(),
                cKDTree(mesh.vertices).query(native)[0].max())
    assert error < .0002 and abs(mesh.volume-solid.volume()) < .10, (name, error)
    return dict(sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                maxVertexErrorMm=round(float(error), 7), sizeMm=mesh.extents.round(4).tolist())


def axis_body(u, v, h, diameter, length):
    # EDGE C12 along +U, opposite assembly X. Circumscribed cylinder includes the true wall.
    radius = diameter/(2*cos(pi/64))
    return (Manifold.cylinder(length, radius, circular_segments=64).rotate((0, -90, 0))
            .translate((*m.pos(u, v), m.F-h)))


def capacitor_max():
    # Ø9 x 13, +2 vent. Independent shifts ±0.2 in-plane and ±0.15 in height, 1° tilt.
    angle = radians(1)
    length, radius = 15., 4.5
    du = .20 + radius*sin(angle) + length*(1-cos(angle))
    faces = []
    for u, dr in ((-du, 0), (length+du, length*sin(angle))):
        for dv, dh in product((-.20, .20), (-.15, .15)):
            faces.append(axis_body(60.20+u-.001, 8.45+dv, 1.65+dh, 2*(radius+dr+.003), .002))
    return Manifold.batch_hull(faces)


def capacitor_leads(pitch):
    leads = []
    for side in (-1, 1):
        land_v = 9.35+side*3.5/2
        can_v = 8.45+side*pitch/2
        points = ((55.85, land_v, .30), (56.95, land_v, .30),
                  (58.05, can_v, 1.65), (60.25, can_v, 1.65))
        ends = [Manifold.sphere(.30, circular_segments=24).translate((*m.pos(u,v), m.F-h))
                for u,v,h in points]
        leads.append(sum((Manifold.batch_hull([a,b]) for a,b in zip(ends,ends[1:])),Manifold()))
    return leads


def edge_bodies():
    # Apply the component origins from the actual production assembly list to the basic footprints.
    path = HERE.parent.parent / "FA401-C-2L-assembly.csv"
    with path.open(encoding="utf-8-sig", newline="") as src:
        positions = {r["Reference"]: (float(r["Origin U (mm)"]), float(r["Origin V (mm)"]))
                     for r in csv.DictReader(src)}
    # EDGE-only passives used by the enclosure fit envelope; not present on the base board.
    positions.setdefault("R23", (55.50, 27.65))
    positions.setdefault("D1", (55.00, 29.53))
    packages = {}
    for p in m.pcb.parts:
        if p.ref[0] not in "QRCUD" or p.ref in ("U1", "C12", "R23", "D1"):
            continue
        u, v = positions[p.ref]
        packages[p.ref] = m.installed(e.chip_body(p)).translate((p.x-u, p.y-v, 0))
    for ref, w, d, h in (("R23", 3.3, 1.7, .85), ("D1", 2.7, 1.35, 1.2)):
        x, y = m.pos(*positions[ref])
        packages[ref] = e.box(x-w/2, y-d/2, m.F-h, x+w/2, y+d/2, m.F)
    return packages


def circuit_board_slide():
    outline = CrossSection([[m.pos(*p) for p in m.pcb.OUTLINE]])
    swept = CrossSection.batch_hull([outline, outline.translate((0, -m.INSERT))])
    return (swept.extrude(m.B-m.F).translate((0, 0, m.F)),
            outline.extrude(m.B-m.F+17).translate((0, -m.INSERT, m.F-17)))


def slider_path(cap, dx=0., dy=0., dz=0.):
    """Exact straight sweep of the cap, which is a set of extruded XZ sections."""
    flat = cap.rotate((90, 0, 0))
    raw = flat.to_mesh()
    xyz = raw.vert_properties[:, :3].astype(float)
    triangles = xyz[raw.tri_verts]
    normal = np.cross(triangles[:, 1]-triangles[:, 0], triangles[:, 2]-triangles[:, 0])
    # A sloped design would require another sweep algorithm.
    assert np.all((abs(normal[:, 2]) < .0001) | (np.linalg.norm(normal[:, :2], axis=1) < .0001))
    levels = np.unique(xyz[:, 2].round(5))
    layers = []
    for lo, hi in zip(levels, levels[1:]):
        section = flat.slice((lo+hi)/2)
        if dx or dz:
            contours = section.to_polygons()
            pts = np.concatenate(contours)
            projections = [CrossSection.hull_points(np.vstack((pts[tri], pts[tri]+[dx, -dz])))
                           for tri in triangulate(contours)]
            section = CrossSection.batch_boolean(projections, OpType.Add)
        layers.append(section.extrude(hi-lo+abs(dy)).translate((0, 0, lo+min(0, dy))))
    return Manifold.batch_boolean(layers, OpType.Add).rotate((-90, 0, 0))


def verify():
    frame, cap = top_slider.build()
    support, lower = ring.build_ring(), base.build_base()
    meshes = {}
    for n, s, a in (("Top-frame", frame, 0), ("OEM-support-ring", support, pi),
                    ("Switch-slider", cap, -pi/2), ("OEM-Base-59mm", lower, pi-atan(o.c.SLOPE))):
        meshes[n] = verify_mesh(n, s, a)
    report = {"meshes": meshes, "method": "CAD interference in mm³; mesh coordinates in mm",
              "assumptions": {"boardSlideMm": m.INSERT, "boardDropMm": 17,
                              "423450ProtectedEnvelopeMm": [36.2, 53.21, 4.6],
                              "S1FreeProjectionTrialMm": o.PLATFORM_Z-o.PANEL_BACK_Z}}
    thickness, pairs = ring.vertical_wall_audit(trimesh.load_mesh(HERE/"OEM-support-ring.stl"))
    report["ringVerticalWallMm"] = {"minimum": round(thickness, 4), "projectedFacePairs": pairs}
    checks = 0
    failures = []

    def clear(a, b, label):
        nonlocal checks
        checks += 1
        v = (a ^ b).volume()
        if v > EPS:
            failures.append((label, round(v, 6), np.round((a ^ b).bounding_box(), 3).tolist()))

    caps = {d: m.mirror(top_slider.slider_at(d)) for d in (-1, 1)}
    shell = {"base": lower, "frame": frame, "ring": support}
    ring_entry = support.minkowski_sum(e.box(-1e-7,-1e-7,0,1e-7,1e-7,11))
    for name, a, b in (("joint", lower, frame), ("ring/base", lower, support),
                       ("ring/frame", frame, support),
                       ("ring insertion", ring_entry, frame)):
        clear(a, b, name)
    fit = o.Fit()
    donors = o.donor_envelopes(fit)
    for name, gauge in donors.items():
        for side, solid in shell.items():
            clear(gauge, solid, f"{name}/{side}")
    # Verify the fitted glass, ear motion and front-first insertion in the revised frame.
    top_slider.validate(frame, cap)
    ring.verify(support, fit)
    o.check_platform(support, lower)
    for dx, dy in product((-.25, .25), repeat=2):
        for n in ("left ear", "right ear"):
            ear = donors[n].translate((dx, dy, 0))
            lowered = (ear.translate((0, -fit.beam_y, -fit.root_z)).rotate((-.52, 0, 0))
                       .translate((0, fit.beam_y, fit.root_z)))
            clear(lowered, support, "deflected front ear/ring")
            clear(lowered, frame, "deflected front ear/frame")
    for x in fit.post_centres:
        for dx, dy in product((-o.POST_OFFSET, 0, o.POST_OFFSET), repeat=2):
            xx, yy = x+dx, fit.beam_y+dy
            z = fit.washer_seat+o.OUTER_WASHER
            fix = (o.pin(xx, yy, fit.root_z, fit.post_tip, o.POST_DIAMETER)
                   + o.pin(xx, yy, fit.washer_seat, z, 10)
                   + o.pin(xx, yy, z-o.OEM_SCREW, z, 2)
                   + o.pin(xx, yy, z, z+1.5, 4.5))
            for n, part in shell.items():
                clear(fix, part, f"donor hardware/{n}")
    closure_area = (frame.slice(o.SEAM-.002) ^ lower.slice(o.SEAM+.002)).area()
    assert closure_area > 800, closure_area
    report["seamContactAreaMm2"] = round(closure_area, 2)
    backing = support.slice(o.RING_BACK-.01) ^ lower.slice(o.RING_BACK+base.RING_CAPTURE_GAP+.01)
    seats = []
    for side, y in o.SEAT_LOCATIONS:
        patch = CrossSection.square((3.75,6.6), center=True).translate((65.5*side,y))
        region = patch ^ backing ^ frame.slice(top_slider.SEAT_FACE-.01)
        area = region.area()
        assert area > 13
        feeler = region.extrude(base.RING_CAPTURE_GAP-.002).translate((0,0,o.RING_BACK+.001))
        clear(feeler, lower, "side locating gap/base")
        clear(feeler, support, "side locating gap/ring")
        seats.append(round(area,3))
    report["fourRingSeatingAreasMm2"] = seats
    capture = []
    for x,y in [(s*65.1,t) for s,t in o.SEAT_LOCATIONS]+[(-38.,40.5),(38.,40.5)]:
        a,b = (x,y,o.RING_BACK-.1), (x,y,o.RING_BACK+1.0)
        ring_hit, base_hit = support.ray_cast(a,b), lower.ray_cast(a,b)
        gap = base_hit[0].position[2]-ring_hit[0].position[2]
        assert abs(gap-base.RING_CAPTURE_GAP) < .001
        capture.append([x,y,round(gap,4)])
    report["ringCaptureVerticalGapAtXYMm"] = capture
    # With the guard outline recessed by 0.12 mm, every glass-edge ray must still
    # encounter a part; the six screw-axis cutouts open onto solid housing below.
    edge = CrossSection.square((128.5, 79.5), center=True)-CrossSection.square((126.5, 77.5), center=True)
    uncovered = edge-support.project().offset(-.12)-frame.project()-lower.project()
    assert uncovered.area() < 1e-5, uncovered.area()
    report["uncoveredVerticalEdgeMm2"] = round(uncovered.area(), 5)
    print("Checking carrier, donor, optional C12 and insertion path", flush=True)
    assert set(base.case_mounts()) == set(ring.CASE_MOUNTS) == set(top_slider.CASE_MOUNTS)
    report["enclosureFastenerCentresMm"] = base.case_mounts()
    # Confirm that both ends of a deep case bore can drain to the open inside
    # via its side window. The width at each closed segment is Ø2.45.
    closed_lengths = []
    for x,y in base.case_mounts():
        length = e.bottom_z(y)+m.L-.48-1.03-o.SEAM
        if length <= 3*2.45:
            closed_lengths.append(round(length,3))
            continue
        mid = o.SEAM + length/2 + (.85 if y == 0 else 0)
        end = (x-np.sign(x)*8,y,mid) if y == 0 else (x,y-6,mid)
        assert not lower.ray_cast((x,y,mid),end), "case bore rinse path"
        segments = (mid-1.35-o.SEAM, o.SEAM+length-(mid+1.35))
        assert max(segments) <= 3*2.45
        closed_lengths.append(round(max(segments),3))
    report["longestClosedCaseBoreSegmentsMm"] = closed_lengths
    ring_pillar_gaps = []
    for x, y in base.case_mounts():
        pillar = o.pin(x,y,2.,o.SEAM,top_slider.PILLAR_D)
        gap = ring_entry.min_gap(pillar,3)
        assert gap >= .20
        ring_pillar_gaps.append(round(gap,4))
        clear(o.pin(x, y, o.SEAM+.002, 32, 2.40), lower, "case M2 clearance bore")
        # Shaft in the printed pilot intentionally forms the thread. Check the
        # pilot axis using a 1.60 mm gauge, and retain clearance past the tip.
        head = e.bottom_z(y)+m.L-.48
        length = 12 if y == 0 else (8 if y < 0 else 18)
        assert 2.0 < o.SEAM-(head-length) < 4.2
        clear(o.pin(x,y,head-length-.10,o.SEAM+.10,1.60), frame, "case pilot alignment")
    report["ringToPillarsDuringInsertionMm"] = ring_pillar_gaps
    cell = m.installed(o.c.installed_cell(36.2, 53.21, 4.6))
    fasteners = m.installed(e.fasteners(e.bottom_z))
    board = m.board_body()
    packages = edge_bodies()
    can = capacitor_max()
    components = {"board": board, "SuperMini": m.installed(e.module_body()),
                  "J3 socket": m.installed(m.rear.shell_gauge(m.rear.MOUTH_Y-7.35, m.rear.MOUTH_Y)),
                  "switch housing": m.installed(e.box(14.65, 38.40, e.CARRIER_FACE-4.70,
                                                      23.35, 42.90, e.CARRIER_FACE)),
                  "all SMD": sum(packages.values(), Manifold()),
                  "C12 maximum with vent and tolerance": can,
                  "solder": m.installed(e.solder_tails())+m.switch_tails()}
    for n, part in {**components, "cell": cell, "carrier M2 hardware": fasteners,
                    "protected battery leads": m.installed(e.battery_harness()),
                    "panel leads": m.installed(e.panel_harness()),
                    "internal USB leads": m.installed(e.usb_harness()),
                    "USB plug": m.installed(m.rear.plug_gauge())}.items():
        for side, wall in shell.items():
            clear(part, wall, f"{n}/{side}")
    for n, part in components.items():
        print("  checking", n, flush=True)
        clear(part, cell, n+"/cell")
        clear(part, fasteners, n+"/mount screws")
        for label, d in donors.items():
            clear(part, d, f"{n}/{label}")
        if n == "board":
            slide, drop = circuit_board_slide()
        else:
            slide = m.sweep(part, (0, -m.INSERT, 0))
            drop = m.sweep(part.translate((0, -m.INSERT, 0)), (0, 0, -17))
        for label, fixture in {"base": lower, **{f"slider {d}": c for d, c in caps.items()}}.items():
            clear(slide, fixture, f"PCB slide: {n}/{label}")
            clear(drop, fixture, f"PCB drop: {n}/{label}")
    travel = 1+top_slider.LEVER_PLAY
    cap_limit = m.mirror(top_slider.slider_at(-travel))
    cap_sweep = slider_path(cap_limit, dx=-2*travel)
    for side, wall in shell.items():
        clear(cap_sweep, wall, "full switch stroke/"+side)
    # Keep the metal nose on the connector axis. Only the overmold can be
    # eccentric relative to it. The symmetric envelope covers both plug flips.
    shoulder = m.rear.MOUTH_Y+m.rear.MATED_SHOULDER
    center_z = m.rear.USB_Z+m.L
    nose = m.installed(m.rear.rounded(0, m.rear.USB_Z, 8.30, 2.46, 1.10,
                                      m.rear.MOUTH_Y, shoulder+.01))
    report["USB"] = {"shoulderY": shoulder, "approachMm": 25,
                     "plugFlips": "0 and 180 degrees use the identical symmetric gauge on axis"}
    usb_fixtures = {**shell, "sliderAtAllPositions": cap_sweep,
                    **{f"sliderDetent{d:+}": obj for d,obj in caps.items()}}
    for body_name,w,h,tol in (("measured13x7",13.,7.,0.), ("oversize18x9",18.,9.,.5),
                               ("centeredMetalNose",8.30,2.46,0.)):
        obj = nose if body_name=="centeredMetalNose" else e.box(
            -w/2-tol, shoulder, center_z-h/2-tol, w/2+tol, shoulder+20., center_z+h/2+tol)
        extended = m.sweep(obj,(0,25,0))
        for side, obstacle in usb_fixtures.items():
            clear(extended,obstacle,"USB in/out: "+body_name+"/"+side)
        gaps = {side: round(extended.min_gap(obstacle, 15),4) for side,obstacle in usb_fixtures.items()}
        report["USB"][body_name] = {"nominalMm":[w,h], "perAxisBodyEccentricityMm":tol,
                                    "sweptClearanceMm":gaps}
        if body_name!="centeredMetalNose" and min(gaps.values()) < .4999:
            failures.append(("USB overmold running clearance below 0.50 mm: "+body_name,gaps))
    for d, local_cap in caps.items():
        clear(slider_path(local_cap, dy=-m.INSERT), lower, f"slider insertion at {d}")
        clear(slider_path(local_cap.translate((0, -m.INSERT, 0)), dz=-19), lower, f"slider drop at {d}")
        lever = m.installed(m.rear.lever(d))
        clear(m.sweep(lever, (0, -m.INSERT, 0)), local_cap, "lever enters slider")
        clear(m.sweep(lever.translate((0, -m.INSERT, 0)), (0, 0, -17)), local_cap, "lever drop")
    seams = {}
    for i, (u, v) in enumerate(m.MOUNTS, 1):
        x, y = m.pos(u, v)
        clear(o.pin(x,y,m.B+.002,32,2.40), lower, f"printed H{i} M2 clearance bore")
        seat = lower.slice(m.B+.015) ^ CrossSection.circle(2.55, 128).translate((x, y))
        actual = (seat ^ board.slice(m.B-.015)).area()
        if seat.area() < 12 or actual < 11:
            failures.append((f"H{i} supporting annulus too small (area/actual mm²)",
                             round(seat.area(), 4), round(actual, 4)))
        seams[f"H{i}"] = round(actual, 3)
    report["carrierSeatOnBoardMm2"] = seams
    x, y = m.pos(*m.MOUNTS[0])
    nut = e.post(x, y, m.F-1.6, m.F, 4.62/cos(pi/128), sides=128)-e.post(x, y, m.F-2, m.F+1, 2.)
    for n, solid in {**shell, **packages, "battery": cell}.items():
        clear(nut, solid, "H1 rotation envelope/"+n)
    report["H1NutToQ3BodyMm"] = round(nut.min_gap(packages["Q3"], 8), 3)
    obligations = {**shell, "battery": cell, "PCB": board, "mount hardware": fasteners,
                   "SuperMini": components["SuperMini"], "battery leads": m.installed(e.battery_harness()),
                   "edge SMD": components["all SMD"], "panel leads": m.installed(e.panel_harness()),
                   "USB leads": m.installed(e.usb_harness()),
                   "module USB plug reserve": e.box(*m.pos(80,26.5),m.F-8.,*m.pos(32,13.5),m.F+1.)}
    # Include every allowed independently displaced rear fastener at either measured
    # root depth. A square envelope conservatively contains all intermediate XY positions.
    for j, x in enumerate(fit.post_centres):
        for label, radius, z0, z1 in (("stud",o.POST_DIAMETER/2,0,fit.post_height),
                                      ("washer",5.,5.,5.+o.OUTER_WASHER),
                                      ("head",2.25,5.+o.OUTER_WASHER,6.5+o.OUTER_WASHER)):
            radius += o.POST_OFFSET
            obligations[f"donor {j+1} {label}"] = e.box(
                x-radius, fit.beam_y-radius, min(o.ROOT_DEPTHS)+z0,
                x+radius, fit.beam_y+radius, max(o.ROOT_DEPTHS)+z1)
    report["C12GapMm"] = {}
    for n, can_gauge in (("nominal8x12", axis_body(60.2, 8.45, 1.65, 8, 12)),
                         ("maxWithVentPlacement", can)):
        report["C12GapMm"][n] = {k: round(can_gauge.min_gap(v, 20), 4) for k, v in obligations.items()}
        for label, obj in obligations.items():
            clear(can_gauge, obj, f"C12 {n}/{label}")
    report["C12LeadSeparationMm"] = {}
    for pitch in (3.,3.5,4.):
        first, second = capacitor_leads(pitch)
        gap = first.min_gap(second, 6)
        assert gap > .25
        report["C12LeadSeparationMm"][str(pitch)] = round(gap, 3)
        leads = first+second
        for label, obj in obligations.items():
            clear(leads, obj, f"C12 leads {pitch}/{label}")
        for motion in (m.sweep(leads, (0,-m.INSERT,0)),
                       m.sweep(leads.translate((0,-m.INSERT,0)), (0,0,-17))):
            for fixture in (lower, *caps.values()):
                clear(motion, fixture, "C12 lead insertion")
    report["interferenceChecks"] = checks
    report["failures"] = failures
    if failures:
        raise ValueError(json.dumps(failures, ensure_ascii=False, indent=2))
    return report


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    result = verify()
    (HERE/"assembly-check.json").write_text(json.dumps(result, indent=2, ensure_ascii=False)+"\n",
                                           encoding="utf-8")
    print("Pass:", result["interferenceChecks"], "interference checks and all mesh/fit assertions")
