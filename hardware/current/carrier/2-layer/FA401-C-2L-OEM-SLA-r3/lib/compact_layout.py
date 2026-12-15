"""Two-layer carrier, same rear-panel and M2 mounting datums as revision C."""
from copy import deepcopy
import layout

WIDTH, DEPTH = 59.0, layout.DEPTH
OUTLINE = [(0,0),(55,0),(59,4),(59,28),(55,34),(0,34)]
SUPPORT_LAND = (44.5,16.75,50.,23.25)
PART_SHIFT = {ref:-3.0 for ref in ("U2","R4","R6","R7","R8","C3","C4","C5")}
PART_SHIFT.update({ref:-5.6 for ref in ("U5","R15","R16","R17","R18","R19","C8","C9","C10")})
PART_SHIFT["R5"]=-1.15
PART_SHIFT["R1"]=-1.60
PART_DY={"R1":.45}
# Leave the factory SuperMini receptacle and its side-entry plug corridor clear.
for ref in ("R21", "R22", "C11"):
    PART_SHIFT[ref] = 5.4
    PART_DY[ref] = -5.9
parts = deepcopy(layout.parts)
for part in parts:
    dx=PART_SHIFT.get(part.ref,0)
    dy=PART_DY.get(part.ref,0)
    part.x=round(part.x+dx,4)
    part.y=round(part.y+dy,4)
    for pad in part.pads:
        pad.x=round(pad.x+dx,4)
        pad.y=round(pad.y+dy,4)
EP_VIAS=[(round(x+PART_SHIFT["U5"],4),y) for x,y in layout.EP_VIAS]
