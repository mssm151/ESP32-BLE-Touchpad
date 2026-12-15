"""9600 SLA base for the FACE-UP EDGE carrier. Assembly units are mm, +Z towards desk."""
from pathlib import Path
import sys
from math import atan, hypot

import numpy as np
import trimesh
from manifold3d import Manifold

import face_up_case as m

o, c, e, rear = m.o, m.o.c, m.e, m.rear
FLOOR_ADDITION = 0.55
SW_OUTSIDE = 47.90
SW_INNER_STOP = 45.90
RING_CAPTURE_GAP = .25


def case_mounts():
    # Move the two side fasteners outboard so a 128 mm glass can pass the upper
    # pillars. Move the back pair a further 0.20 towards the rear for the
    # enlarged M2 clearance holes beside the capacitor. The PCB axes stay put.
    return [(float(np.sign(x))*67.05 if y == 0 else x, 42.70 if y > 0 else y)
            for x, y in o.CASE_MOUNTS]


def slope_cut(shape, inset):
    """Clip in assembly coordinates; inset is vertical, relative to the old desk plane."""
    return c.below_plane(shape.translate((0, 0, -m.L)), inset).translate((0, 0, m.L))


def case_recess(x, y):
    head = e.bottom_z(y) - 0.48 + m.L
    bore = (e.post(x, y, o.SEAM-.1, 35, 2.45)
            + e.post(x, y, head-1.03, head, 2.45, 4.48)
            + e.post(x, y, head, 35, 4.48))
    length = head - 1.03 - o.SEAM
    if length > 3 * 2.45:
        # Give the middle and rear M2 passages direct rinse access from the
        # open housing. Each enclosed bore segment is shorter than three diameters.
        mid = o.SEAM + length / 2 + (.85 if y == 0 else 0)
        port = e.post(x, y, mid-1.35, mid+1.35, 2.45)
        delta = (-float(np.sign(x))*8, 0, 0) if y == 0 else (0, -6, 0)
        bore += Manifold.batch_hull([port, port.translate(delta)])
    return bore


def board_recess(x, y):
    head = e.bottom_z(y-2.25) - .20 + m.L
    return (e.post(x, y, m.B-.1, 35, 2.45)
            + e.post(x, y, head-1.03, head+.02, 2.45, 4.40)
            + e.post(x, y, head, 35, 4.40))


def base_before_sla():
    base = m.mirror(o.bottom_shell(wing_center=e.enclos_xy(47.25, 20)))
    bridge = e.box(11.15, 2.4, 6.1, 21.95, 4.80, 25)
    return base - m.installed(c.below_plane(bridge, c.FLOOR))


def rear_ports(base):
    def at_rear(x, z, width, height, radius, start, end):
        return m.installed(rear.rounded(x, z, width, height, radius, start, end))

    # Fill the thin shelf between the PCB installation pocket and the old
    # parting plane. Keep material above the PCB insertion height.
    base += e.box(-45, 43.00, o.SEAM, 33, 45, o.SEAM+2.10)
    for x0, x1 in ((-45., -7.05), (7.05, 18.)):
        cheek = e.box(x0, 44.95, o.SEAM, x1, 45.65, 32)
        base += slope_cut(cheek, 0.)
    # Through aperture for both the metal nose and cable. Removes the previous
    # sub-millimetre inward lip while retaining the PCB edge below the opening.
    base += at_rear(0, rear.USB_Z, 15.0, 8.1, 2.5, 43.60, 45.25)
    base -= at_rear(0, rear.USB_Z, 9.60, 4.00, 1.50, 40.70, 46)
    # Extend the housing away from the PCB to keep room for a 1.55 mm skirt,
    # its sliding clearance and a 2.00 mm wall in front of the actuator.
    base += at_rear(rear.SW_X, rear.SW_Z, 26.0, 12.65, 2.9, 43.75, SW_OUTSIDE)
    cavity = at_rear(rear.SW_X, rear.SW_Z, 20.30, 8.45, 1.55, 39.30, SW_INNER_STOP)
    h2x, h2y = m.pos(42.2, 3.2)
    cavity -= e.post(h2x, h2y, m.B, 32, 5.70)
    base -= cavity
    base -= at_rear(rear.SW_X, rear.SW_Z, 12.0, 5.60, 2.10, SW_INNER_STOP-.05, SW_OUTSIDE+.20)
    # Cut past the side of the blind pocket, avoiding a narrow vertical fin
    # between the two ports. The external plug has a 13 x 7 mm molded grip;
    # clearance also accommodates an 18 x 9 mm gauge. The end of the visible
    # slider slot keeps a 1.70 mm wide bridge to this notch.
    base -= e.box(-11.30, 45.35, 8, 10.2, 52, 22.5)
    base -= e.box(-34, 43.70, 0, -5.90, 50, o.SEAM)
    # The original seam crosses just above the new skirt pocket. Bring the
    # whole roof into the base; the upper frame has a matching open rebate.
    roof = o.rr(-31.65, 42.95, -6.35, SW_OUTSIDE, 9.00, 11.025, .80)
    roof -= e.box(-11.30, 45.35, 8, 10.2, 52, 12)
    return base + roof


def build_base():
    base = base_before_sla()
    # Extend only the outside desk face. The 423450 adhesive floor and carrier
    # height stay in their original positions. Re-cut all old head recesses.
    outline = o.rr(-69, -45, 69, 45, o.SEAM, 32, 7.5)
    skin = slope_cut(outline, -FLOOR_ADDITION) - slope_cut(outline, .025)
    shell = outline - o.rr(-66.95, -42.95, 66.95, 42.95, o.SEAM-.1, 33, 5.45)
    # Control-panel cutouts are handled separately. Preserve the PCB feed corridor.
    shell -= e.box(-45, 39, o.SEAM-.1, 33, 47, 33)
    base += skin + slope_cut(shell, 0.)
    for (old_x, old_y), (x, y) in zip(o.CASE_MOUNTS, case_mounts()):
        # Flare the screw boss only near the desk. At the rim the original
        # footprint stays flush with the top frame. Axis and head seat are fixed.
        boss = e.post(x, y, o.SEAM, 32, 5.80)
        if x == -50 and y > 0:
            # The tilted Ø9 EDGE capacitor and its vent occupy the inboard
            # face of this pillar. A local flat leaves room for the full envelope.
            boss -= e.box(-54, 38, 14., -46, 39.91, 18.3)
        pad = e.post(x, y, e.bottom_z(y)+m.L-3.2, 32, 8.60)
        if y == 0:
            # Replace the entire old pilot and countersink before cutting the
            # displaced one. Keep the scallop outside as a continuous buttress.
            base += slope_cut(e.post(old_x, old_y, o.SEAM, 32, 4.95), -FLOOR_ADDITION)
        base += slope_cut(boss + pad, -FLOOR_ADDITION)
        base -= case_recess(x, y)
    for u, v in m.MOUNTS:
        x, y = m.pos(u, v)
        seat = e.post(x, y, m.B, 32, 5.70)
        seat -= m.installed(e.solder_tails(.26, rear.CARRIER_INSERT))
        base += slope_cut(seat, 0.)
        base -= board_recess(x, y)
    # Thicken each battery stop away from the protected pouch.
    for y in (c.CELL_Y-27.65, c.CELL_Y+27.65):
        side = -1 if y < c.CELL_Y else 1
        for x in (e.CELL_X-11, e.CELL_X+11):
            tab = o.rr(x-2.8, y+side*.28-1.10, x+2.8, y+side*.28+1.10,
                       e.bottom_z(y)-c.FLOOR-1.55, c.CAP, .74)
            base += m.installed(c.below_plane(tab, .65))
    for x in (e.CELL_X-18.82, e.CELL_X+18.82):
        side = -1 if x < e.CELL_X else 1
        for y in (c.CELL_Y-22.0, c.CELL_Y+21.7):
            tab = o.rr(x+side*.40-1.10, y-2.4, x+side*.40+1.10, y+2.4,
                       e.bottom_z(y)-c.FLOOR-1.55, c.CAP, .64)
            base += m.installed(c.below_plane(tab, .65))
    # Retain the old wire tunnel and its routing axis, with a 2 mm roof and
    # a 2 mm inboard cheek. The rear case wall closes the other side.
    guide = o.rr(-27, 38.84, -23.5, 44.0, 11.98, c.CAP, .40)
    guide -= e.box(-28, 40.84, 13.98, -23, 43.04, 16.15)
    base += m.installed(c.below_plane(guide, .65))
    base = rear_ports(base)
    # The front S1 platform has a load-bearing contact. The other locating
    # rails and the two rear shoulders need clearance for the separate ring.
    limit = o.RING_BACK + RING_CAPTURE_GAP
    for x0, x1 in ((-68.5, -59.), (59., 68.5)):
        base -= e.box(x0, -36.70, 9.7, x1, 36.70, limit)
    base -= e.box(-45.1, 38.75, 9.7, 45.1, 42.35, limit)
    return base


def print_mesh(solid):
    raw = solid.to_mesh()
    mesh = trimesh.Trimesh(raw.vert_properties[:, :3], raw.tri_verts, process=True)
    angle = np.pi - atan(c.SLOPE)
    mesh.apply_transform(trimesh.transformations.rotation_matrix(angle, (1, 0, 0)))
    mesh.apply_translation((0, 0, -mesh.bounds[0, 2]))
    return mesh


if __name__ == '__main__':
    solid = build_base()
    mesh = print_mesh(solid)
    if not mesh.is_volume or not mesh.is_watertight or mesh.body_count != 1:
        raise ValueError("Base is not a single closed solid")
    mesh.export(HERE / 'OEM-Base-59mm.stl')
    print("Base exported; nominal floor normal to desk:",
          round((c.FLOOR+FLOOR_ADDITION)/hypot(1, c.SLOPE), 3), "mm")
