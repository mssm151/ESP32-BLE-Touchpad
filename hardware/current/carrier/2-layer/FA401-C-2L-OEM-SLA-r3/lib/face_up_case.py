"""Build and fit-check the 59 mm OEM base. All assembly coordinates are in mm."""
from pathlib import Path
from itertools import product
import io
import json
import re
import sys
from zipfile import ZipFile

import numpy as np
import trimesh
from manifold3d import CrossSection, Manifold, OpType

HERE=Path(__file__).resolve().parent
import make_oem as o
import compact_layout as pcb
from layout import ANTENNA, MOUNTS, MOUNT_DRILL

e, rear=o.e,o.rear_panel
L=o.LIFT
F=e.CARRIER_FACE+L
B=e.CARRIER_BACK+L
INSERT=6.8
def mirror(s):
    return s.mirror((1,0,0))
def installed(s):
    return mirror(s).translate((0,0,L))
def pos(u,v):
    # Gerber stores (u,-v), with positive z on the component side.
    # Transform Gerber axes with a proper 180-degree rotation about Y.
    return (15-u,43.3-v)
def board_body():
    # Component side faces the glass (housing -Z). Back side faces the desk.
    section=CrossSection([list(map(lambda p:pos(*p),pcb.OUTLINE))])
    a,b,c,d=ANTENNA
    section-=CrossSection([[pos(a,b),pos(c,b),pos(c,d),pos(a,d)]])
    for u,v in MOUNTS:
        section-=CrossSection.circle(MOUNT_DRILL/2,64).translate(pos(u,v))
    return section.extrude(B-F).translate((0,0,F))
def sweep(s,delta):
    # Sweep each connected solid separately so the gap between parts stays open.
    return Manifold.batch_boolean([Manifold.batch_hull([p,p.translate(delta)]) for p in s.decompose()],OpType.Add)
def exact_sweep(s, delta):
    # A thin line-segment kernel preserves the skirt relief and the drive socket.
    eps=1e-6
    lo=[min(0,d)-eps for d in delta]
    hi=[max(0,d)+eps for d in delta]
    return s.minkowski_sum(e.box(*lo,*hi))
def check_clear(a,b,name):
    o.c.clear(a,b,name)
def switch_tails():
    sw=next(p for p in pcb.parts if p.ref=="SW1")
    return sum((e.post(*pos(p.x,p.y),B-.01,B+2.05,.8 if p.number in ('1','2','3') else 1.40) for p in sw.pads),Manifold())
def fit_and_export():
    fit=o.Fit()
    frame,ring=o.cabinets(fit)
    base=mirror(o.bottom_shell(wing_center=e.enclos_xy(47.25,20)))
    # Remove the old five-wire bridge in the loading corridor. Bound the cut by
    # the inside face of the original floor, leaving the floor intact.
    bridge=e.box(11.15,2.4,6.1,21.95,4.80,25)
    base-=installed(o.c.below_plane(bridge,o.c.FLOOR))
    board=board_body()
    assert abs(board.volume()-(1986-6*15.4-3*np.pi*(1.15**2)))<.15
    assert np.linalg.det(np.diag([-1,1,-1]))==1
    with ZipFile(HERE/'FA401-C-2L-Gerber.zip') as z:
        npth=z.read('Drill_NPTH_Through.DRL').decode()
        pth=z.read('Drill_PTH_Through.DRL').decode()
    for u,v in MOUNTS:
        assert f'X{u}Y-{v}' in npth
        x,y=pos(u,v)
        # In each boss a screw shaft of diameter 2.0 must pass into the PCB.
        check_clear(e.post(x,y,F-.5,e.bottom_z(y)+L+1,2.0),base,'mount bore')
        bearing=base.slice(B+.015)^CrossSection.circle(2.55,64).translate((x,y))
        if bearing.area()<12:raise ValueError('Missing mounting seat')
    sw=next(p for p in pcb.parts if p.ref=='SW1')
    drills={(float(x),float(y)) for x,y in re.findall(r'(?m)^X([-\d.]+)Y([-\d.]+)\s*$',pth)}
    assert all((p.x,-p.y) in drills for p in sw.pads)
    assert pos(sw.x,sw.y)[0]==-19 and pos(15,0)[0]==0
    socket=installed(rear.shell_gauge(rear.MOUTH_Y-7.35,rear.MOUTH_Y))
    metal=installed(e.box(14.65,38.40,e.CARRIER_FACE-4.70,23.35,42.90,e.CARRIER_FACE))
    parts={'carrier':board,'USB-C shell':socket,'SW1 body':metal,'switch tails incl solder':switch_tails(),
           'SuperMini':installed(e.module_body()),'other solder tails':installed(e.solder_tails()),
           'SMD envelopes':installed(sum((e.chip_body(p) for p in pcb.parts if p.ref[0] in 'QRCUD' and p.ref!='U1'),Manifold()))}
    for name,part in parts.items():
        for target,label in ((base,'base'),(frame,'upper frame'),(ring,'OEM ring')):
            check_clear(part,target,name+' / '+label)
        # Sweep the nonconvex PCB by its extrusion of the swept XY cross section
        # in a separate test; other items use conservative per-body convex hulls.
        if name!='carrier':
            check_clear(sweep(part,(0,-INSERT,0)),base,name+' / slide')
            check_clear(sweep(part.translate((0,-INSERT,0)),(0,0,-17)),base,name+' / drop')
    # A swept footprint expanded by the insertion distance conservatively
    # covers the moving board, including screw bores and antenna aperture.
    full_outline=CrossSection([[pos(*p) for p in pcb.OUTLINE]])
    swept_outline=CrossSection.batch_hull([full_outline,full_outline.translate((0,-INSERT))])
    check_clear(swept_outline.extrude(B-F).translate((0,0,F)),base,'board slide')
    check_clear(full_outline.extrude(B-F+17).translate((0,-INSERT,F-17)),base,'board drop')
    for detent in (-1,1):
        cap=installed(rear.slider(detent));lever=installed(rear.lever(detent))
        cap_start=cap.translate((0,-INSERT,0))
        check_clear(exact_sweep(cap_start,(0,0,-19)),base,'insert separate slider from above')
        check_clear(exact_sweep(cap,(0,-INSERT,0)),base,'feed separate slider into rear wall')
        check_clear(sweep(lever,(0,-INSERT,0)),cap,'engagement at detent')
        check_clear(sweep(lever,(0,-INSERT,0)),base,'lever slide')
        check_clear(sweep(lever.translate((0,-INSERT,0)),(0,0,-17)),cap,'lever drop')
        check_clear(sweep(metal,(0,-INSERT,0)),cap,'housing / slider')
        check_clear(swept_outline.extrude(B-F).translate((0,0,F)),cap,'board / slider')
        # Left/right mirror of centred cap has the same printable shape.
        same=rear.slider(detent).translate((-2*(rear.SW_X+detent),0,L))
        assert (cap-same).volume()<1e-5 and (same-cap).volume()<1e-5
    cap_sweep=exact_sweep(installed(rear.slider(-1.24)),(-2.48,0,0))
    check_clear(cap_sweep,base,'entire slider stroke')
    check_clear(cap_sweep,frame,'slider / upper frame')
    check_clear(installed(rear.plug_gauge()),base,'plug access')
    for target,label in ((frame,'upper frame'),(ring,'OEM ring')):
        check_clear(target,base,label+' / corrected base')
        check_clear(installed(o.c.installed_cell(36.2,53.21,4.6)),target,'battery / '+label)
    check_clear(installed(o.c.installed_cell(36.2,53.21,4.6)),base,'battery pocket')
    for name,part in o.donor_envelopes(fit).items():
        check_clear(part,base,'donor / '+name)
        for comp in parts.values():check_clear(part,comp,'donor / installed PCB')
    o.check_platform(ring,base)
    seam=frame.slice(o.SEAM-.002)^base.slice(o.SEAM+.002)
    assert len(seam.decompose())==1 and seam.area()>850
    contact=base.slice(o.RING_BACK+o.RING_PLAY+.002)^ring.slice(o.RING_BACK-.002)
    for sign in (-1,1):
        waist=contact ^ CrossSection.square((12,.02),center=True).translate((sign*63,0))
        assert waist.area()/.02>2.49
    for x,y in o.CASE_MOUNTS:
        shaft=e.post(x,y,o.SEAM+.005,e.bottom_z(y)+L,2)
        check_clear(shaft,base,'six external case screw bores')
        check_clear(shaft,ring,'case screw / ring')
    for x in fit.post_centres:
        for dx,dy in product((-o.POST_OFFSET,0,o.POST_OFFSET),repeat=2):
            xx,yy=x+dx,fit.beam_y+dy
            stud=o.pin(xx,yy,fit.root_z,fit.post_tip,o.POST_DIAMETER)
            flange=o.pin(xx,yy,fit.washer_seat,fit.washer_seat+o.OUTER_WASHER,10)
            head=o.pin(xx,yy,fit.washer_seat+o.OUTER_WASHER,fit.washer_seat+o.OUTER_WASHER+1.5,4.5)
            check_clear(stud,ring,'asymmetric original stud / retaining rail')
            for item in [base,*parts.values()]:
                check_clear(stud+flange+head,item,'original rear hardware / corrected lower assembly')
    screws=installed(e.fasteners(e.bottom_z))
    for key,obj in parts.items():
        check_clear(screws,obj,'carrier screws / '+key)
    cell=installed(o.c.installed_cell(36.2,53.21,4.6))
    for key,obj in parts.items():
        check_clear(cell,obj,'battery / '+key)
    # In plan, the internal socket faces +u. Test the full width of a 13 mm
    # plug overmold through the resistor row, irrespective of insertion height.
    refs={p.ref:p for p in pcb.parts}
    min_shell=float('inf');min_plug=float('inf')
    for ref in ('R21','R22','C11'):
        comp=refs[ref]
        for pad in comp.pads:
            assert pad.y+pad.h/2<20-6.5
            min_plug=min(min_plug,20-6.5-(pad.y+pad.h/2))
            min_shell=min(min_shell,pad.x-pad.w/2-33.85)
        check_clear(installed(e.chip_body(comp)),parts['SuperMini'],ref+' / factory USB')
    print(f'Separate slider insertion, case rim {seam.area():.1f} mm2, OEM hardware, PCB screws and internal USB clearance checked: shell to pad {min_shell:.3f} mm, plug flank to pad {min_plug:.3f} mm.')
    # Check native editor placement and artwork as independent sources, before
    # comparing actual print meshes in their slicer orientations with the CAD.
    rows={}
    for row in next((HERE/'FA401-C-2L'/'pcb').glob('*.epcb2')).read_text('utf8').splitlines():
        head,body=row.split('||',1);head=json.loads(head)
        if head['type']=='DOCHEAD': rows={}
        key=(head['type'],head.get('id'))
        if body.startswith('{'):rows[key]=json.JSONDecoder().raw_decode(body)[0]
        else:rows.pop(key,None)
    ref_by_id={b['parentId']:b['value'] for (t,_),b in rows.items() if t=='ATTR' and b.get('key')=='Designator'}
    checked=set()
    for (kind,uid),b in rows.items():
        if kind!='COMPONENT':continue
        ref=ref_by_id[uid]; part=refs[ref]
        # For USB4105 the native footprint datum is 3.50 mm behind the lip.
        xy=[part.x,part.y+(3.5 if ref=='J3' else 0)]
        assert b['layerId']==1 and np.allclose([b['x']*.0254,-b['y']*.0254],xy,atol=.001),ref
        checked.add(ref)
    assert checked==set(refs)
    for x in (12.11,17.89):assert f'X{x}Y-5.53' in npth
    for x in (10.68,19.32):
        for a,b in [(1.45,2.25),(5.48,6.58)]:assert f'X{x}Y-{a}G85X{x}Y-{b}' in pth
    for ref,number,expected in [('U1','TX',(30.16,11)),('U1','5V',(30.16,29)),('SW1','2',(34,2.65))]:
        pin=next(p for p in refs[ref].pads if p.number==number)
        assert (pin.x,pin.y)==expected
    assert len(base.decompose())==1
    raw=base.to_mesh()
    mesh=trimesh.Trimesh(raw.vert_properties[:,:3],raw.tri_verts,process=True)
    mesh.apply_transform(trimesh.transformations.rotation_matrix(np.pi-np.arctan(o.c.SLOPE),(1,0,0)))
    mesh.apply_translation((0,0,-mesh.bounds[0,2]))
    blob=mesh.export(file_type='stl')
    loaded=trimesh.load_mesh(io.BytesIO(blob),file_type='stl')
    assert loaded.is_volume and loaded.is_watertight and loaded.body_count==1
    from scipy.spatial import cKDTree
    for name,solid,angle in [('Top-frame',frame,0),('OEM-support-ring',ring,np.pi),('Switch-slider',rear.slider().translate((0,0,L)),-np.pi/2),('OEM-Base-59mm',base,np.pi-np.arctan(o.c.SLOPE))]:
        shipped=loaded if name=='OEM-Base-59mm' else trimesh.load_mesh(o.ROOT/(name+'.stl'))
        assert shipped.is_volume and shipped.is_watertight and shipped.body_count==1
        verts=solid.to_mesh().vert_properties[:,:3]
        verts=trimesh.transform_points(verts,trimesh.transformations.rotation_matrix(angle,(1,0,0)))
        verts[:,2]-=verts[:,2].min()
        actual=shipped.vertices
        assert cKDTree(verts).query(actual)[0].max()<.0002 and cKDTree(actual).query(verts)[0].max()<.0002, name
        assert abs(solid.volume()-shipped.volume)<.04,name
    (HERE/'OEM-Base-59mm.stl').write_bytes(blob)
    print('Verified component-side-up base, three PTH-switch contacts and two stakes, three M2 seats, 6.80 mm insertion and 2 mm travel.')
    return base
if __name__=='__main__':
    sys.stdout.reconfigure(encoding='utf8')
    fit_and_export()
