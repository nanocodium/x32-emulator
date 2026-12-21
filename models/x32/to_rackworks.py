"""Writes this model, whole, into the RackWorks asset pipeline (Rackworks/tools/sources/x32.*), with every live part's place.

  blender -b x32_console.blend --python to_rackworks.py && python3 to_rackworks_prints.py

x32.npz   every face but the fader caps' (the mod draws those where the motors put them), in RackWorks' frame
          (mm: +X the operator's left, +Y up, the front to -Z), lit keys and LEDs built dark
x32.json  materials, and the frames of the live parts: screens, LEDs, rings, controls, faders, sockets
x32_*.png the printed deck, pod, rear and display glass
rackworks_keys.json (next to this file) says which emulator control and LED each object is.
Then in Rackworks/: see tools/models_console.py console_x32.
"""
import bpy,json,math,os,sys
import numpy as np
from mathutils import Matrix,Vector
H=os.path.dirname(os.path.abspath(__file__));sys.path.insert(0,H)
OUT=os.path.join(H,'../../Rackworks/tools/sources');KEYS=json.load(open(H+'/rackworks_keys.json'))
DARK={'Lit amber':'Button grey','Lit green':'Button grey','Lit red':'Button grey','LED red':'LED off','LED green':'LED off','LED amber':'LED off'}
def modv(v):return(-v[0],v[2],v[1])     # Blender's axes (x right, y back, z up) -> RackWorks'
SC=bpy.context.scene;O=SC.objects
P=[];F=[];UV=[];SN=[];MT=[];GR=[];mats=[];groups=[]
def idx(l,x):
    if x not in l:l.append(x)
    return l.index(x)
for o in O:
    if o.type!='MESH' or o.name.startswith('Fader '):continue
    me=o.data;W=o.matrix_world;N=W.to_3x3();uv=me.uv_layers[0].data;cn=me.corner_normals;g=idx(groups,o.users_collection[0].name)
    vs=[W@v.co for v in me.vertices]
    for p in me.polygons:
        m=me.materials[p.material_index].name;m=idx(mats,DARK.get(m,m));li=list(p.loop_indices);n=len(li)
        if n<=4:parts=[li]
        else:parts=[[li[0]]+li[k:k+3] for k in range(1,n-1,2)]
        if n>4 and len({tuple(round(c,9) for c in vs[me.loops[l].vertex_index]) for l in li})>4:
            # only a convex outline can be cut as a fan: the others by Blender's triangulation
            c=[me.vertices[me.loops[l].vertex_index].co for l in li];s=[(c[(i+1)%n]-c[i]).cross(c[(i+2)%n]-c[(i+1)%n]).dot(p.normal) for i in range(n)]
            if min(s)<-1e-12:
                from mathutils.geometry import tessellate_polygon
                parts=[]
                for t in tessellate_polygon([c]):
                    a,b,d=(c[i] for i in t);t=list(t)
                    if (b-a).cross(d-a).dot(p.normal)<0:t=t[::-1]
                    parts.append([li[i] for i in t])
        for q in parts:
            q=q if len(q)==4 else q+[q[-1]]
            F.append(len(F));MT.append(m);GR.append(g)
            for l in q:
                v=vs[me.loops[l].vertex_index];P.append((-v.x*1000,v.z*1000,v.y*1000));SN.append(modv((N@Vector(cn[l].vector)).normalized()));UV.append(tuple(uv[l].uv))
P=np.array(P,np.float32).reshape(-1,4,3);SN=np.array(SN,np.float32).reshape(-1,4,3);UV=np.array(UV,np.float32).reshape(-1,4,2)
np.savez_compressed(OUT+'/x32.npz',P=P,N=np.round(SN,3).astype(np.float16),uv=UV.astype(np.float32),M=np.array(MT,np.uint8),G=np.array(GR,np.uint8))
# ---------- live parts ----------
def frame(o,x=0,y=0,h=0):
    """a point of an object's own face (mm) and the face's right and up"""
    W=o.matrix_world;c=W@Vector((x,y,h));R=W.to_3x3();u=(R@Vector((1,0,0))).normalized();v=(R@Vector((0,1,0))).normalized()
    f=lambda t,k=1:[round(float(a)*k,5) for a in t]
    return dict(o=f(modv((c.x,c.y,c.z)),1000),u=f(modv(u)),v=f(modv(v)))
screens=[];controls=[];faders=[];conns=[]
def screen(role,o,ww,hh,**k):screens.append(dict(frame(o,**k),role=role,w=round(ww,2),h=round(hh,2)))
def control(kind,key,o,w,h,d,**k):controls.append(dict(frame(o,**k),kind=kind,key=key,w=w,h=h,d=d))
def size(o):
    c=[v.co for v in o.data.vertices];return[max(a[k] for a in c)-min(a[k] for a in c) for k in range(3)]
GREEN,AMBER,RED='33D95C','FAA61F','F0332E'
# keys: a control where the key is, its LED the key's own face
for name,k in KEYS['keys'].items():
    o=O[name];w,h,top=size(o);w-=1.9 if name.startswith('Button') else 1.5;h-=1.9 if name.startswith('Button') else 1.4
    control('button',k['key'],o,w+.6,h+.6,top)
    if k.get('led'):screen('lamp_key:%s:%s'%(k['colour'],k['led']),o,round(w-1.3,2),round(h-1.3,2),h=top-.3)
for name,key in KEYS['encoders'].items():
    o=O[name];pod=name.startswith('Display');control('knob',key,o,15.2,15.2,12.5 if pod else 19.1)
    if pod:control('button','push_'+key,o,12,5,3,y=-9.2)     # the lower lip: pressing it, beside turning the cap
    else:screen('ring:'+key,o,24,24,h=1.35)
# strips: UART meter bits 0..4 are -60..-6, 5 is CLIP, 6 GATE, 7 COMP (emulator surface_proto.h)
import layout
for i,(nm,u) in enumerate(layout.STRIPS):
    screen('x32_scrib:%d'%i,O['Scribble '+nm],19.2,13.2,h=1.0)
    key='fader_main' if nm=='MAIN' else 'fader%d'%(i+1);o=O['Fader '+nm];a,b=layout.vd(layout.SLOT[1]),layout.vd(layout.SLOT[0]);mid=(a+b)/2
    # how far up the deck this cap stands now, to measure the bottom of its travel from it
    d=(Matrix.Rotation(math.radians(-15),3,'X')@((o.matrix_world.translation*1000)+Vector((450,264,0))-Vector((0,0,50.9)))).y
    f=frame(o,y=mid-50-d);faders.append(dict(f,key=key,travel=100,w=12.8,l=27.0,colour='C9CACB'))
    if nm=='MAIN':screen('lamp_bar:%s:x32_mtr_s24_7'%AMBER,O['Comp LED'],2.6,1.25,h=.6);continue
    o=O['Meter '+nm];vs=[518,530,537,544,551,558,565,576];m=(518+576)/2
    for k,(y,bit,c) in enumerate(zip(vs,(7,5,4,3,2,1,0,6),(AMBER,RED,AMBER,GREEN,GREEN,GREEN,GREEN,GREEN))):screen('lamp_bar:%s:x32_mtr_s%d_%d'%(c,i,bit),o,2.6,1.25,y=(m-y)*.4507,h=.6)
for nm,pre,y0,cols in(('Preamp meter','in',173,(RED,RED,AMBER,AMBER,GREEN,GREEN,GREEN,GREEN)),('GR meter','gr',320,(AMBER,)*8)):
    for k in range(8):screen('lamp_bar:%s:x32_mtr_%s_%d'%(cols[k],pre,7-k),O[nm],2.6,1.25,y=(29.05-8.3*k)*.4507,h=.6)
screen('lamp_bar:%s:x32_led_1_33'%GREEN,O['USB access LED'],2.6,1.25,h=.6)
# the EQ mode indicator: printed unlit on the deck, the curve in use lit over it (client/DeskPainters.eqCurve)
for code,_,v,_ in layout.EQ:screen('lamp_bar:FF5A36:x32_led_1_%d'%code,O['Button 014'],round(layout.EQW*.4484,2),round(layout.EQH*.4507,2),x=(layout.EQU-493)*.4484,y=(264-v)*.4507)
for i in range(4):screen('x32_ascrib:%d'%i,O['Assign display %d'%(i+1)],19.2,13.2,h=1.0)
# the glass: the 800 x 480 TFT at its left, the three 24-LED meters at its right (bit 23 CLIP)
PA=math.atan2(210.3-151.8,471.5-340.1);GW,GH=(1407-986)/2.1,(341-160)/2.1/math.cos(PA);o=O['7 inch display']
gx=lambda px:(px/2048-.5)*GW
gy=lambda py:(.5-py/886)*GH
tw=GW*1500/2048-2.4;screen('x32_screen',o,tw,tw*.6,x=gx(750),h=1.05)
MY=lambda k:800-k*30.2
for px,key in((1660,'solo'),(1820,'main_l'),(1920,'main_r')):
    for k in range(24):screen('lamp_bar:%s:x32_mtr_%s_%d'%(RED if k==23 else AMBER if k>15 else GREEN,key,k),o,4.9,2.0,x=gx(px),y=gy(MY(k)),h=1.05)
# sockets, in the order SignalSpecs numbers them: inputs 1-32, outputs 1-16, AES50 A and B, the mains inlet
def conn(kind,o,w,h,d,**a):conns.append(dict(frame(o),kind=kind,w=w,h=h,d=d,attrs=a))
for n in range(1,33):conn('xlr',O['XLR IN %02d'%n],26,31,6,male=False,pins=3)
for n in range(1,17):conn('xlr',O['XLR OUT %02d'%n],26,31,6,male=True,pins=3)
for n in'AB':conn('ethercon',O['AES50 '+n],26,31,4)
conn('iec',O['Mains inlet'],33,25.5,3,inlet=True)
def srgb(c):return[round(12.92*x if x<=.0031308 else 1.055*x**(1/2.4)-.055,4) for x in c[:3]]
M={}
for m in mats:
    i=bpy.data.materials[m].node_tree.nodes['Principled BSDF'].inputs;M[m]=dict(colour=srgb(i['Base Color'].default_value),metal=round(i['Metallic'].default_value,2),rough=round(i['Roughness'].default_value,2))
json.dump(dict(note='Written by models/x32/to_rackworks.py',mats=[dict(M[m],name=m) for m in mats],groups=groups,screens=screens,controls=controls,faders=faders,connectors=conns),open(OUT+'/x32.json','w'),indent=0)
print('OK faces',len(F),'screens',len(screens),'controls',len(controls),'faders',len(faders),'conns',len(conns),'bounds',P.reshape(-1,3).min(0),P.reshape(-1,3).max(0))
