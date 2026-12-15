"""Build the SLA support ring in the FACE-UP assembly frame (glass Z=0, rear +Y)."""
from itertools import combinations, product
from io import BytesIO
from pathlib import Path
import sys

import numpy as np
import shapely
import trimesh
from manifold3d import CrossSection, Manifold

import make_oem as o

WALL = 2.00
CASE_CLEARANCE_D = 5.50
REAR_CASE_Y = 42.70
CASE_MOUNTS = [(s*x, y) for x, y in ((50, -42.5), (67.05, 0), (50, REAR_CASE_Y)) for s in (-1, 1)]
WASHER_RADIUS = 5.00
WASHER_CLEARANCE = 0.25
WEB_HALF_WIDTH = 8.00
WEB_HALF_SPAN = 65.65
WEB_INSET_RADIUS = 4.00  # Round the rear web away from the upper frame's y=24 seats.


def washer_pocket(x, y):
    # Translate the screw independently in X and Y. This rounded square is the
    # complete continuous sweep of a Ø10 washer, plus radial installation play.
    travel = 2 * o.POST_OFFSET
    return (CrossSection.square((travel, travel), center=True)
            .offset(WASHER_RADIUS + WASHER_CLEARANCE, circular_segments=128)
            .translate((x, y)))


def outside(z0, z1):
    return o.rr(-66.8, -42.8, 66.8, 42.8, z0, z1, 5.3)


def rear_relief(x, fit):
    pocket = washer_pocket(x, fit.beam_y)
    if x == fit.post_centres[1]:
        return pocket
    # Merge each outside washer recess with the adjacent rear case-post notch.
    # Keeping a divider here would leave only 1.23 mm at the left post. Open
    # the recess to the rear edge to avoid a tapered prong beyond the notch.
    case_x = -50 if x < 0 else 50
    case = CrossSection.circle(CASE_CLEARANCE_D/2, 48).translate((case_x, REAR_CASE_Y))
    left = min(pocket.bounds()[0], case.bounds()[0])
    right = max(pocket.bounds()[2], case.bounds()[2])
    mouth = CrossSection.square((right-left, 2)).translate((left, 43.))
    return CrossSection.batch_hull([pocket, case, mouth])


def build_ring(fit=None, minimum_wall=WALL):
    """Return the ring as a manifold. Changed wall values require matching upper seats."""
    f = o.Fit() if fit is None else fit
    if not 1.0 < minimum_wall <= 2.4:
        raise ValueError("Ring wall must exceed 1 mm and stay within the 2.4 mm side waist.")
    _, ring = o.cabinets(f)
    top = o.RING_BACK - minimum_wall
    band = outside(top, o.RING_BACK)
    band -= o.rr(-62.35, -37.6, 62.35, 37.6, top-.1, o.RING_BACK+.1, 1.6)

    # Build the original donor seats back to their full height, then cut only
    # the space swept by the hardware. The web extends toward the glass to
    # leave the full design thickness even along the outer edge of each seat.
    web_top = f.washer_seat - minimum_wall
    web = o.rr(-WEB_HALF_SPAN, f.beam_y-WEB_HALF_WIDTH,
               WEB_HALF_SPAN, f.beam_y+WEB_HALF_WIDTH,
               web_top, o.RING_BACK, WEB_INSET_RADIUS)
    root_half_width = o.ROOT_ENTRY/2 + minimum_wall + .10
    land = o.rr(min(f.post_centres)-o.REAR_END_MARGIN, f.beam_y-root_half_width,
                max(f.post_centres)+o.REAR_END_MARGIN, f.beam_y+root_half_width,
                f.root_z, o.RING_BACK, .65)
    ring += band + (web ^ outside(web_top, o.RING_BACK)) + land
    for x in f.post_centres:
        ring -= o.pin(x, f.beam_y, f.root_z-.1, o.RING_BACK+.1, o.POST_BORE)
        lead_in = Manifold.cylinder(.17, o.ROOT_ENTRY/2+.01, o.POST_BORE/2-.01, 64)
        ring -= lead_in.translate((x, f.beam_y, f.root_z-.01))
        ring -= rear_relief(x, f).extrude(o.RING_BACK+.1-f.washer_seat).translate(
            (0, 0, f.washer_seat))
    for x, y in CASE_MOUNTS:
        ring -= o.pin(x, y, f.root_z-.1, o.SEAM+.1, CASE_CLEARANCE_D)
    return ring


def verify(ring, fit):
    for label, donor in o.donor_envelopes(fit).items():
        o.clear(ring, donor, "ring / "+label)
    old_ring = o.cabinets(fit)[1]
    front_region = o.box(-70, -45, 0, 70, -30, o.WAIST_FACE)
    if ((ring-old_ring) ^ front_region).volume() > 1e-5:
        raise ValueError("Front contact platform change")
    section = ring.slice(fit.washer_seat-.005)
    bearing_min = float("inf")
    for x in fit.post_centres:
        for dx, dy in product((-o.POST_OFFSET, 0., o.POST_OFFSET), repeat=2):
            xx, yy = x+dx, fit.beam_y+dy
            o.clear(o.pin(xx, yy, fit.root_z, fit.post_tip+.15, o.POST_DIAMETER+.30),
                    ring, "original stud with clearance")
            o.clear(o.pin(xx, yy, fit.washer_seat, fit.washer_seat+o.OUTER_WASHER, 10.0),
                    ring, "offset washer")
            o.clear(o.pin(xx, yy, fit.washer_seat+o.OUTER_WASHER, o.SEAM+9, 4.5),
                    ring, "screw head and driver")
            footprint = (CrossSection.circle(WASHER_RADIUS, 96) -
                         CrossSection.circle(1.1, 48)).translate((xx, yy))
            area = (section ^ footprint).area()
            bearing_min = min(bearing_min, area)
    if bearing_min < 50.0:
        raise ValueError(f"Insufficient rear washer bearing: {bearing_min:.3f} mm2")
    print(f"Minimum washer bearing across 27 post positions: {bearing_min:.3f} mm2")
    # Include the chamfered entry at its widest, the start of each roof and web,
    # and the open washer pockets. Measure bridges between separate contours.
    levels = (fit.root_z+.0001, fit.root_z+.25, fit.washer_seat-WALL+.001,
              o.WAIST_FACE+.001, o.RING_BACK-WALL+.001,
              fit.washer_seat+.001, o.RING_BACK-.001)
    for z in levels:
        edges = [shapely.LinearRing(p) for p in ring.slice(z).to_polygons()]
        spacing = min(a.distance(b) for a, b in combinations(edges, 2))
        if spacing < WALL-.0001:
            raise ValueError(f"Insufficient XY ligament at Z={z:.4f}: {spacing:.4f} mm")
        print(f"XY contour spacing at Z={z:.4f}: {spacing:.4f} mm")


def print_mesh(ring):
    raw = ring.to_mesh()
    mesh = trimesh.Trimesh(raw.vert_properties[:, :3], raw.tri_verts, process=True)
    mesh.apply_transform(trimesh.transformations.rotation_matrix(np.pi, (1, 0, 0)))
    mesh.apply_translation((0, 0, -mesh.bounds[0, 2]))
    return mesh


def vertical_wall_audit(mesh):
    # Project each top/bottom STL triangle pair that shares positive area in
    # XY. Their Z difference is affine on that overlap, so its minimum is at
    # an overlap vertex. Unlike a raster of rays, this also covers slot edges.
    tri = mesh.triangles
    n = mesh.face_normals
    # The binary STL rounds the vertices of nominally vertical facets to
    # float32; exclude normals within 0.06 degree of the horizontal plane.
    upper_ids = np.flatnonzero(n[:, 2] > .001)
    lower_ids = np.flatnonzero(n[:, 2] < -.001)
    upper = shapely.polygons(tri[upper_ids, :, :2])
    lower = shapely.polygons(tri[lower_ids, :, :2])
    a, b = shapely.STRtree(lower).query(upper, predicate="intersects")
    overlaps = shapely.intersection(upper[a], lower[b])
    keep = shapely.area(overlaps) > 1e-8  # mm2; discard shared mesh edges
    xy, patch = shapely.get_coordinates(overlaps[keep], return_index=True)

    def heights(ids):
        v = tri[ids, 0, :]
        return v[:, 2] - np.sum(n[ids, :2]*(xy-v[:, :2]), axis=1)/n[ids, 2]

    thickness = heights(upper_ids[a[keep]][patch]) - heights(lower_ids[b[keep]][patch])
    return float(thickness.min()), int(keep.sum())


if __name__ == "__main__":
    f = o.Fit()
    support = build_ring(f)
    verify(support, f)
    target = HERE / "OEM-support-ring.stl"
    blob = print_mesh(support).export(file_type="stl")
    exported = trimesh.load_mesh(BytesIO(blob), file_type="stl")
    if not (exported.is_volume and exported.is_watertight and exported.body_count == 1):
        raise ValueError("Invalid exported ring")
    measured, pairs = vertical_wall_audit(exported)
    if measured < WALL-1e-4:
        raise ValueError(f"Vertical wall {measured:.5f} mm below drawing minimum.")
    print(f"Minimum STL Z thickness: {measured:.4f} mm, {pairs} overlapping face pairs")
    target.write_bytes(blob)
    print("Exported ring dimensions (mm):", exported.extents.round(3))
