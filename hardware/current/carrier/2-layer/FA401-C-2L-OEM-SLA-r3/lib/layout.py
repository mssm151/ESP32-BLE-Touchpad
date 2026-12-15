"""FA401-C, component-side dimensions in mm. Rear edge v=0; USB opens to -v."""
from copy import deepcopy
from pathlib import Path
from runpy import run_path

_b = run_path(str(Path(__file__).with_name("fa401_b_layout.py")))
Part, Pad = _b["Part"], _b["Pad"]
WIDTH, DEPTH, THICKNESS = 65.0, 34.0, 1.0
ANTENNA = (7.,12.3,13.,27.7)
OUTLINE = [(0,0),(59,0),(65,6),(65,34),(0,34)]
MOUNTS, MOUNT_DRILL = [*_b["MOUNTS"][:2],(42.2,30.0)], _b["MOUNT_DRILL"]
STRAP_SLOTS = []
SUPPORT_LAND = (43.2,15.2,50.0,24.8)
parts = deepcopy(_b["parts"])
by_ref = {p.ref:p for p in parts}
u = by_ref["U1"]
u.x,u.y,u.body = 20,20,(-11.75,-9,11.75,9)
for p in u.pads:
    x,y=p.x-15,p.y-11.75
    p.x,p.y=round(20-y,4),round(20+x,4)
    p.w,p.h=p.h,p.w
    if p.number=="5V":
        p.net="SYS_4V4"
    if p.number=="IO1":
        p.net="BAT_ADC"
    if p.number in ("BAT+","BAT-"):
        p.net=""
    if p.number=="IO6":
        p.net="USB_OK"
    if p.number in ("IO7","IO8"):
        p.net="USB_EN1" if p.number=="IO7" else "USB_EN2"

def move(ref,x,y):
    comp=by_ref[ref]
    for pad in comp.pads:
        pad.x,pad.y=round(pad.x+x-comp.x,4),round(pad.y+y-comp.y,4)
    comp.x,comp.y=x,y

move("J1",32.7,32.0)
for pad in by_ref["J1"].pads:
    pad.w, pad.h, pad.drill = 1.80, 2.40, 0
move("Q1",29.3,7.9)
move("Q2",34.8,7.9)
move("R1",44.8,6.15)
move("C1",34.35,28.7)
move("C2",37.65,28.7)
by_ref["J2"].pad(3,0,-4.20,2.50,1.80,"PACK_TS",label="NTC")
for pad in by_ref["J2"].pads:
    pad.w,pad.h,pad.drill=2.50,1.80,0

def add(ref, value, x, y, bounds):
    p = Part(ref,value,x,y,bounds)
    parts.append(p)
    by_ref[ref]=p
    return p

def passive(ref, value, x, y, a, b, vertical=False, size="0603"):
    dims, gap, pad = ((1.60,.80),.78,(.85,.95)) if size=="0603" else ((2.0,1.25),.95,(1.0,1.4))
    w,h=dims
    if vertical: w,h=h,w
    comp=add(ref,value+" "+size,x,y,(-w/2,-h/2,w/2,h/2))
    for i,net in enumerate((a,b)):
        t=(2*i-1)*gap
        dx,dy=(0,t) if vertical else (t,0)
        pw,ph=pad[::-1] if vertical else pad
        comp.pad(i+1,dx,dy,pw,ph,net)

# GCT drawing USB4105 Rev B4, rotated through 180 degrees from layout view.
# The little rectangles at either end combine A and B duplicate ground/power
# contacts on common lands, exactly as in the recommended footprint.
MOUTH_V=-.75
usb=add("J3","USB4105-GF-A",15,MOUTH_V,(-4.47,0,4.47,7.35))
usb_pins=[
    ("B1_A12",-3.20,"GND"),("B4_A9",-2.40,"VBUS_RAW"),
    ("B5",-1.75,"CC2"),("A8",-1.25,""),("B6",-.75,"USB_DP"),
    ("A7",-.25,"USB_DM"),("A6",.25,"USB_DP"),("B7",.75,"USB_DM"),
    ("A5",1.25,"CC1"),("B8",1.75,""),("A4_B9",2.40,"VBUS_RAW"),
    ("A1_B12",3.20,"GND")]
for num,x,net in usb_pins:
    usb.pad(num,x,7.355,.60 if abs(x)>2 else .30,1.15,net)
SLOTS={}
for i,(dx,v,outer,hole) in enumerate([(-4.32,2.60,1.80,1.40),(4.32,2.60,1.80,1.40),
                                        (-4.32,6.78,2.10,1.70),(4.32,6.78,2.10,1.70)]):
    num="SH"+str(i+1)
    usb.pad(num,dx,v,1.0,outer,"GND",.60)
    SLOTS[("J3",num)]=(.60,hole)
LOCATORS=[(15+x,MOUTH_V+6.28,.65) for x in (-2.89,2.89)]

# Data leads attach on the receptacle side of the module's original USB series
# resistors.
j4=add("J4","USB data flywire pads",40.2,9.1,(-3.2,-1.1,3.2,1.1))
for i,net in enumerate(("MOD_DP","MOD_DM","GND")):
    j4.pad(i+1,(1-i)*2.4,0,1.60,2.20,net)

# The sensor's ESD_GND is a separate shield conductor. R20 is open on
# the default assembly; J1.2 always carries the touchpad operating return.
shield=add("J5","Touchpad shield flywire pad",23.4,32,(-.90,-1.20,.90,1.20))
shield.pad(1,0,0,1.80,2.40,"ESD_GND")
WIRE_LANDS = ("J1", "J2", "J4", "J5")
passive("R20","DNP 0R",20.55,32,"GND","ESD_GND")
# BQ24074 BAT after the disconnect FETs. Sense only in battery operation:
# with a valid USB input, the charger can pulse this node with no pack fitted.
passive("R21","220k 0.1%",32.8,18.0,"VBAT_SW","BAT_ADC",True)
passive("R22","100k 0.1%",34.6,18.0,"GND","BAT_ADC",True)
passive("C11","100n 16V X7R",36.4,18.0,"GND","BAT_ADC",True)

# TI TS3USB30EDGSR (DGS0010A VSSOP). Common port at external socket.
# Rotate package 90 degrees, pin 1 toward the right/rear.
m=add("U3","TS3USB30EDGSR",24.5,4.7,(-1.5,-1.5,1.5,1.5))
for i,net in enumerate(["GND","MOD_DP","","USB_DP","GND","USB_DM","","MOD_DM","USB_VALID_N","3V3"]):
    pin=i+1
    dx=(i-2)*.5 if i<5 else (7-i)*.5
    dy=-2.2 if i<5 else 2.2
    m.pad(pin,-dx,dy,.30,1.45,net)

# TPS259470ARPWR. RPW0010A has four L-shaped end lands and *two*
# distinct long power lands; no generic QFN exposed/ground pad.
e=add("U2","TPS259470ARPWR",4.6,10.8,(-1,-1,1,1))
L_EXTENSIONS={}
for pin,net,dx,dy,w,h in [
    (1,"UVLO",-.9,-.70,.60,.30),(2,"OVLO",-.9,-.225,.60,.25),
    (3,"USB_OK",-.9,.225,.60,.25),(4,"",-.9,.70,.60,.30),
    (5,"VBUS_RAW",-.25,0,.30,2.40),(6,"VUSB_PROT",.25,0,.30,2.40),
    (7,"DVDT",.9,.70,.60,.30),(8,"GND",.9,.225,.60,.25),
    (9,"ILM",.9,-.225,.60,.25),(10,"",.9,-.70,.60,.30)]:
    e.pad(pin,dx,dy,w,h,net)
    if pin in (1,4,7,10):
        L_EXTENSIONS[("U2",str(pin))]=((-.725 if dx<0 else .725),
                                         (-.875 if dy<0 else .875),.25,.65)

q=add("Q3","AO3400A",4.5,22.4,(-.85,-1.5,.85,1.5))
for i,dx,dy,net in [(1,-1,-.95,"USB_OK"),(2,-1,.95,"GND"),(3,1,0,"USB_VALID_N")]:
    q.pad(i,dx,dy,1,.95,net)
passive("R2","5.1k 1%",8.4,5.5,"CC2","GND",True)
passive("R3","5.1k 1%",21.1,1.8,"CC1","GND",True)
passive("R4","26.1k 1%",2.2,9.7,"VBUS_RAW","UVLO")
passive("R5","10k 1%",1.75,12.0,"UVLO","GND")
passive("R6","39.2k 1%",2.2,14.3,"VBUS_RAW","OVLO")
passive("R7","10k 1%",5.2,14.3,"OVLO","GND")
passive("R8","6.65k 1%",6.75,9.65,"GND","ILM",True)
passive("R9","47k 1%",4.8,25.0,"3V3","USB_OK")
passive("R11","47k 1%",26.9,6.9,"3V3","USB_VALID_N",True)
passive("R12","4.7k 1%",5.3,4.1,"VBUS_RAW","GND",True)
passive("C3","1u 50V X7R",4.5,7.5,"GND","VBUS_RAW",False,"0805")
passive("C4","4.7u 10V X7R",5.6,16.9,"VUSB_PROT","GND",True,"0805")
passive("C5","2.2n 25V X7R",8.4,2.65,"DVDT","GND")
passive("C6","100n 16V X7R",27.2,2.5,"3V3","GND",True)
sup=add("U4","TPS3710DDCR",5.0,28.7,(-1.5,-.8,1.5,.8))
# TI DDC0006A SOT-23-THIN, 0.95 pitch, component top view.
for i,net in enumerate(("USB_OK","GND","USB_SENSE","GND","3V3","GND")):
    dx=(i-1)*.95 if i<3 else (4-i)*.95
    dy=1.35 if i<3 else -1.35
    sup.pad(i+1,dx,dy,.60,1.10,net)
passive("C7","100n 16V X7R",2.2,27.5,"3V3","GND",True)
passive("R13","105k 0.1%",5.7,32.2,"VBUS_RAW","USB_SENSE")
passive("R14","10k 0.1%",2.5,32.2,"USB_SENSE","GND")
charger=run_path(str(Path(__file__).with_name("charger.py")))
first=len(parts)
charger["populate"](add,passive)
for component in parts[first:]:
    move(component.ref,component.x+21.5,component.y)
for ref,x,y in [("R15",54.9,18.2),("R17",58.0,18.2),("C8",61.1,19.0),
                ("R16",62.1,23.0),("R18",54.0,27.8),("R19",57.6,27.8),
                ("C9",54.4,22.5)]:
    move(ref,x,y)
EP_VIAS=[(57.5+dx,23+dy) for dx in (-.42,.42) for dy in (-.42,.42)]
for ref,x,y in [("U2",54,8),("R4",50.4,5.0),("R5",47.8,6.9),
                ("R6",50.4,8.2),("R7",51.45,11.5),("R8",57.45,5.75),
                ("C3",54.0,3.45),("C4",57.1,12.5),("C5",58.6,9.3)]:
    move(ref,x,y)
SILK=[("+",3.56,4.72,.80),("-",4.60,7.9,.85),("T",3.55,2.00,.80),
      ("FA401-C",9,33,.9),("J4 USB",37.55,14.15,.82),
      ("G",37.45,11.55,.8),("D-",39.60,11.55,.8),("D+",42.00,11.55,.8),
      ("ESD",19.95,33.70,.80),("R20",16.60,32.45,.80),
      ("J1  3V3 GND SCL SDA INT",45.7,32.9,.8)]
SILK += [
    ("1",27.92,5.75,0.8),
    ("1",31.82,7.35,0.8),
    ("1",21.52,4.90,0.8),
    ("1",52.32,6.50,0.8),
    ("1",1.52,21.85,0.8),
    ("1",2.47,31.25,0.8),
    ("1",56.12,20.65,0.8),
    ("U1",19.00,20.00,1.0),
    ("SW1",36.05,6.25,0.8),
    ("OFF",30.30,5.94,0.8),
    ("ON",33.97,5.75,0.8),
    ("U2",53.23,10.80,0.8),
    ("U3",20.93,6.70,0.8),
    ("U4",1.43,25.50,0.8),
    ("U5",59.53,21.40,0.8),
    ("Q1",32.13,11.10,0.8),
    ("Q2",34.43,11.10,0.8),
    ("Q3",4.53,20.40,0.8),
    ("J3",7.83,1.65,0.8),
    ("J2",1.33,10.20,0.8),
    ("J5",22.63,27.20,0.8),
    ("C7",0.63,23.90,0.8),
    ("R14",1.15,33.85,0.80),
    ("R9",6.83,30.60,0.8),
    ("R12",4.55,2.10,0.8),
    ("R13",4.60,33.85,0.80),
    ("R2",7.63,3.50,0.8),
    ("R3",20.33,8.20,0.8),
    ("R11",23.35,9.30,0.8),
    ("C6",18.03,8.90,0.8),
    ("R21",32.05,16.00,0.8),
    ("C1",33.58,27.50,0.8),
    ("R22",33.45,20.80,0.8),
    ("C11",35.25,16.00,0.8),
    ("C2",36.88,27.50,0.8),
    ("R1",44.83,4.95,0.8),
    ("R5",47.03,5.70,0.8),
    ("R4",49.63,3.80,0.8),
    ("R6",50.03,10.60,0.8),
    ("R7",50.68,13.90,0.8),
    ("C3",53.23,2.25,0.8),
    ("R18",52.85,25.80,0.8),
    ("C9",51.63,22.90,0.8),
    ("R15",53.75,16.20,0.8),
    ("C4",54.33,12.90,0.8),
    ("R8",54.68,6.15,0.8),
    ("R19",56.45,30.60,0.8),
    ("R17",56.85,16.20,0.8),
    ("C5",58.63,8.10,0.8),
    ("C10",59.65,27.50,0.8),
    ("C8",60.33,17.80,0.8),
    ("R16",60.95,29.00,0.8),
]
