"""Integral printed USB-C aperture and serviceable slide cap.

All dimensions are millimetres in the enclosure frame (+Y out of the rear,
+Z toward the desk). The front and rear fixing holes come from the carrier.
"""
from manifold3d import CrossSection, Manifold

SW_X, SW_Z = 19.0, 9.50
SW_Y = 42.85                 # Face of the C&K OS102011MA1QN1 metal housing
SW_TRAVEL = 2.0
STOCK_LENGTH, TRIM_LENGTH = 4.0, 1.45
SW_END = SW_Y + TRIM_LENGTH
USB_X, USB_Z = 0.0, 10.37
USB_WIDTH, USB_HEIGHT, USB_RADIUS = 8.94, 3.31, 1.35
PORT_WIDTH, PORT_HEIGHT, PORT_RADIUS = 8.80, 3.00, 1.16
MOUTH_Y = 44.05
LIP_Y = MOUTH_Y + .15
LEAD_IN = .20
MATED_SHOULDER = 1.85  # GCT USB4105 drawing, page 1, Plug and Receptacle Mating View
REAR_Y, PCB_EDGE = 45.0,43.30
CARRIER_INSERT = 2.60
CAP_PROJECTION = .40
GROOVE_DEPTH = .15
STOP_FACE_Y = SW_Y + .05
DRIVE_END_Y = STOP_FACE_Y + TRIM_LENGTH + .10


def block(x0, y0, z0, x1, y1, z1):
    return Manifold.cube((x1-x0,y1-y0,z1-z0)).translate((x0,y0,z0))


def rounded(x, z, w, h, r, y0, y1):
    """Rounded rectangle in the XZ plane, extruded towards the cable."""
    outline = CrossSection.square((w-2*r,h-2*r),center=True).offset(r,circular_segments=48)
    return outline.extrude(y1-y0).rotate((-90,0,0)).translate((x,y0,z))


def shell_gauge(y0,y1):
    return rounded(USB_X,USB_Z,USB_WIDTH,USB_HEIGHT,USB_RADIUS,y0,y1)


def lever(x_offset):
    x = SW_X+x_offset
    return block(x-1,SW_Y-.10,SW_Z-1,x+1,SW_END,SW_Z+1)


def slider(x_offset=1.0):
    x = SW_X+x_offset
    # The opaque skirt spans the whole aperture at either switch detent,
    # including the +/-0.24 mm backlash and oblique sightlines.
    skirt = rounded(x,SW_Z,16.4,6.95,1.2,43.09,44.03)
    pad = rounded(x,SW_Z,7.0,4.10,1.70,43.99,REAR_Y+CAP_PROJECTION)
    # The broad seat meets the metal housing before the trimmed lever can
    # bottom in the socket. It also supports the cap around the square drive.
    seat = block(x-2.95,STOP_FACE_Y,SW_Z-1.75,x+2.95,43.14,SW_Z+1.75)
    cap = skirt + pad + seat
    cap -= block(x-1.24,42.55,SW_Z-1.25,x+1.24,DRIVE_END_Y,SW_Z+1.25)
    face_y = REAR_Y + CAP_PROJECTION
    # The centred groove and drive socket share a common centreline. The
    # distance between their floors is 0.80 mm at the nominal projection.
    cap -= rounded(x,SW_Z,.92,4.40,.31,face_y-GROOVE_DEPTH,face_y+.2)
    # Keep the wide skirt off the edge of the carrier and leave room to
    # couple the lever without bumping the solder mask at the end of insertion.
    cap -= block(x-9,42.85,11.90,x+9,43.54,14)
    return cap


def plug_gauge():
    """External part of a seated plug, including a 13 x 6.5 mm overmold."""
    shoulder = MOUTH_Y + MATED_SHOULDER
    nose = rounded(USB_X, USB_Z, 8.30, 2.46, 1.10, MOUTH_Y, shoulder + .01)
    return nose + block(-6.5, shoulder, USB_Z-3.25, 6.5, 58, USB_Z+3.25)


def prepare_shells(frame,base):
    # The internal pocket receives the metal socket during horizontal insertion.
    # Its blind end is a continuous wall over the PCB edge, pierced only for
    # the plug nose. Both faces share the same USB centre.
    # Three sides of a blind hood extend behind the socket. This catches
    # oblique views past its sides before they can reach the face of the PCB.
    # The roof of the board pocket gives the soldered carrier a sliding fit.
    base += block(-7.5,42.78,6.50,7.5,44.50,13.80)
    base -= block(-15.3,40.70,11.85,30.3,PCB_EDGE+.17,14.00)
    socket_pocket = rounded(USB_X,USB_Z,9.44,3.81,1.35,40.70,LIP_Y)
    throat = rounded(USB_X,USB_Z,PORT_WIDTH,PORT_HEIGHT,PORT_RADIUS,LIP_Y-.02,REAR_Y+.1)
    chamfer_start = rounded(USB_X,USB_Z,PORT_WIDTH,PORT_HEIGHT,PORT_RADIUS,
                            REAR_Y-LEAD_IN-.01,REAR_Y-LEAD_IN)
    chamfer_end = rounded(USB_X,USB_Z,PORT_WIDTH+2*LEAD_IN,PORT_HEIGHT+2*LEAD_IN,
                          PORT_RADIUS+LEAD_IN,REAR_Y,REAR_Y+.1)
    base -= socket_pocket + throat + Manifold.batch_hull([chamfer_start,chamfer_end])
    # Slider back cavity and an in-plane oval slot. The rim never projects
    # beyond Y=45. The skirt is installed from inside, before the carrier.
    base -= rounded(SW_X,SW_Z,20.0,8.40,1.15,39.3,44.32)
    base -= rounded(SW_X,SW_Z,10.03,4.83,2.00,44.27,46.0)
    guide = rounded(SW_X,SW_Z,10.06,4.86,2.0,44.70,44.73)
    edge = rounded(SW_X,SW_Z,10.55,5.30,2.18,44.99,45.2)
    base -= Manifold.batch_hull([guide, edge])
    return frame,base



