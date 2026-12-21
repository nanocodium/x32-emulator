"""Builds the X32 console at 1:1 scale (1 Blender unit = 1 m). Run: blender -b -P build_x32.py"""
import bpy,math,os,sys
from mathutils import Matrix,Vector
HERE=os.path.dirname(os.path.abspath(__file__));sys.path.insert(0,HERE)
from layout import *
bpy.ops.wm.read_factory_settings(use_empty=True)
SC=bpy.context.scene;SC.unit_settings.system='METRIC';SC.unit_settings.length_unit='MILLIMETERS'
R=math.radians;pi=math.pi
MM=Matrix.Scale(.001,4)@Matrix.Translation((-450,-264,0))
# ---------- materials ----------
MAT={}
def mat(n,c,rough=.5,metal=0,em=None,es=0,tex=None,coat=0,ior=None):
    m=bpy.data.materials.new(n);m.use_nodes=True;b=m.node_tree.nodes['Principled BSDF'];i=b.inputs
    def lin(h): 
        h=h.lstrip('#');v=[int(h[k:k+2],16)/255 for k in(0,2,4)];return [x/12.92 if x<=.04045 else((x+.055)/1.055)**2.4 for x in v]+[1]
    i['Base Color'].default_value=lin(c);i['Roughness'].default_value=rough;i['Metallic'].default_value=metal
    if coat:i['Coat Weight'].default_value=coat;i['Coat Roughness'].default_value=.08
    if em:i['Emission Color'].default_value=lin(em);i['Emission Strength'].default_value=es
    if tex:
        t=m.node_tree.nodes.new('ShaderNodeTexImage');t.image=bpy.data.images.load(HERE+'/textures/'+tex+'.png');t.image.pack()
        m.node_tree.links.new(t.outputs[0],i['Base Color'])
        if es:
            m.node_tree.links.new(t.outputs[0],i['Emission Color']);i['Emission Strength'].default_value=es
    MAT[n]=m
mat('Deck print','#47433f',.52,.15,tex='deck');mat('Rear print','#3f3b38',.5,.15,tex='rear');mat('Pod print','#161616',.42,tex='pod')
mat('Displays','#000000',.12,es=1.0,tex='display')
mat('Chassis metal','#47433f',.5,.15);mat('Black plastic','#171717',.42);mat('Soft rubber','#101010',.72);mat('Recess','#040404',.9)
mat('Knob','#141414',.38);mat('Encoder ring','#0b0b0c',.2);mat('Button grey','#77787a',.45);mat('Button dark','#26282a',.45);mat('Bezel','#0c0c0c',.5)
mat('Lit amber','#ffa814',.4,em='#ff8c00',es=.75);mat('Lit green','#3bef8e',.4,em='#10d868',es=.55);mat('Lit red','#f23a3c',.4,em='#ff1a20',es=.7)
mat('LED red','#ff3a1c',.3,em='#ff2a0c',es=2);mat('LED green','#2dff86',.3,em='#14f06a',es=1.3);mat('LED amber','#ff9a20',.3,em='#ff8408',es=1.6);mat('LED off','#2b1512',.3)
mat('Fader cap','#c9cacb',.24,.92);mat('Steel','#b9babb',.28,1);mat('Screw','#2a2a2a',.35,.9);mat('White mark','#e8e6e2',.5);mat('Gold','#d6a648',.25,1);mat('RCA red','#b3161b',.4);mat('RCA white','#d9d7d2',.4)
MN=list(MAT)
COL={}
def coll(n):
    if n not in COL:
        COL[n]=bpy.data.collections.new(n);SC.collection.children.link(COL[n])
    return COL[n]
# ---------- mesh kit (mm) ----------
class G:
    def __init__(s):s.v=[];s.f=[];s.m=[];s.uv={}
    def add(s,vs,fs,m,M=None,uv=None):
        o=len(s.v);s.v+=[tuple((M@Vector(p)) if M else p) for p in vs]
        for k,f in enumerate(fs):
            if uv:s.uv[len(s.f)]=uv[k]
            s.f.append([a+o for a in f]);s.m.append(m)
        return s
    def join(s,g,M=None):
        o=len(s.v);s.v+=[tuple((M@Vector(p)) if M else p) for p in g.v]
        for k,f in enumerate(g.f):
            if k in g.uv:s.uv[len(s.f)]=g.uv[k]
            s.f.append([a+o for a in f]);s.m.append(g.m[k])
        return s
    def mesh(s,name,angle=35):
        me=bpy.data.meshes.new(name);me.from_pydata(s.v,[],s.f)
        us=[n for n in MN if n in set(s.m)]
        for n in us:me.materials.append(MAT[n])
        ix={n:i for i,n in enumerate(us)};me.polygons.foreach_set('material_index',[ix[a] for a in s.m])
        u=me.uv_layers.new(name='UV')
        for k,c in s.uv.items():
            for li,q in zip(me.polygons[k].loop_indices,c):u.data[li].uv=q
        me.shade_smooth();me.set_sharp_from_angle(angle=R(angle));me.update();return me
def obj(name,me,M,c):
    o=bpy.data.objects.new(name,me);o.matrix_world=MM@M;coll(c).objects.link(o);return o
def rr(w,h,r,n=5):
    r=min(r,w/2,h/2);P=[]
    for cx,cy,a in((w/2-r,h/2-r,0),(-w/2+r,h/2-r,90),(-w/2+r,-h/2+r,180),(w/2-r,-h/2+r,270)):
        P+=[(cx+r*math.cos(R(a+90*k/n)),cy+r*math.sin(R(a+90*k/n))) for k in range(n+1)]
    return P
def circ(r,n=28):return[(r*math.cos(2*pi*k/n),r*math.sin(2*pi*k/n)) for k in range(n)]
def loft(g,rings,m,cap=True,bot=False,M=None):
    n=len(rings[0]);vs=[p for q in rings for p in q];fs=[]
    for j in range(len(rings)-1):
        for k in range(n):a=j*n+k;b2=j*n+(k+1)%n;fs.append([a,b2,b2+n,a+n])
    if cap:fs.append([len(vs)-n+k for k in range(n)])
    if bot:fs.append([n-1-k for k in range(n)])
    return g.add(vs,fs,m,M)
def z(P,h):return[(x,y,h) for x,y in P]
def rbox(g,w,h,t,r,m,e=.8,z0=0,M=None):
    return loft(g,[z(rr(w,h,r),z0),z(rr(w,h,r),z0+t-e),z(rr(w-e*.6,h-e*.6,r),z0+t-e*.3),z(rr(w-2*e,h-2*e,r),z0+t)],m,M=M)
def lathe(g,prof,m,n=28,cap=True,M=None):return loft(g,[z(circ(r,n),h) for r,h in prof],m,cap,M=M)
def disc(g,r,h,m,n=20,M=None):return g.add(z(circ(r,n),h),[list(range(n))],m,M)
def at(x,y,h=0):return Matrix.Translation((x,y,h))
def screw(g,M,r=2.6):
    lathe(g,[(r,0),(r,.5),(r*.8,1.0),(r*.4,1.2)],'Screw',14,M=M)
    for a in(0,90):g.add([(-r*.6,-.28,1.28),(r*.6,-.28,1.28),(r*.6,.28,1.28),(-r*.6,.28,1.28)],[[0,1,2,3]],'Recess',M@Matrix.Rotation(R(a+20),4,'Z'))
TH=R(15);Z0=50.9
def DECK(x,d,h=0,rot=0):return Matrix.Translation((x,0,Z0))@Matrix.Rotation(TH,4,'X')@Matrix.Translation((0,d,h))@Matrix.Rotation(rot,4,'Z')
def D(u,v,h=0,rot=0):return DECK(ux(u),vd(v),h,rot)
I=Matrix.Identity(4)
XL,XR=43,857
# ---------- body ----------
d0,d1=31.9/math.cos(TH),496/math.cos(TH)
nose=[(31.9,Z0+31.9*math.tan(TH)),(23,57),(15.3,54.6),(8.6,51.2),(4.3,47.2),(1.6,42.6),(.4,38),(.3,32.8),(2,26.9),(5.2,21.9),(9.5,18.2),(14.7,15.8),(20.5,15)]
rear=[(496,183.8),(500.6,184.6),(505,184.5),(509.4,183.4),(513.4,181.6),(517,179.2),(520.2,176),(523,172.2),(525.2,168),(526.6,163.6),(527.2,159)]
g=G()
def ext(P,m,x0=XL,x1=XR):
    g.add([(x0,y,q) for y,q in P]+[(x1,y,q) for y,q in P],[[i,i+len(P),i+len(P)+1,i+1] for i in range(len(P)-1)],m)
ext(nose[::-1],'Black plastic');ext(rear,'Chassis metal');ext([(527.2,15),(20.5,15)],'Chassis metal')
g.add([(XR,527.2,15),(XL,527.2,15),(XL,527.2,159),(XR,527.2,159)],[[0,1,2,3]],'Rear print',uv=[[(0,0),(1,0),(1,1),(0,1)]])
prof=nose[::-1]+rear+[(527.2,15)]
for x,s in((XL,1),(XR,-1)):g.add([(x,y,q) for y,q in prof],[list(range(len(prof)))[::s]],'Chassis metal')
# deck with real fader slots
sa,sb=vd(SLOT[1]),vd(SLOT[0]);hw=1.5
xs=[XL]+[t for n,u in STRIPS for t in(ux(u)-hw,ux(u)+hw)]+[XR]
def quad(x0,a,x1,b_,h=0):
    U=lambda x:(x-XL)/(XR-XL);V=lambda d:(d-d0)/(d1-d0)
    g.add([(x0,a,h),(x1,a,h),(x1,b_,h),(x0,b_,h)],[[0,1,2,3]],'Deck print',DECK(0,0),[[(U(x0),V(a)),(U(x1),V(a)),(U(x1),V(b_)),(U(x0),V(b_))]])
for i in range(len(xs)-1):
    quad(xs[i],d0,xs[i+1],sa);quad(xs[i],sb,xs[i+1],d1)
    if i%2==0:quad(xs[i],sa,xs[i+1],sb)
    else:
        a,b2=xs[i],xs[i+1];vs=[(a,sa,0),(b2,sa,0),(b2,sb,0),(a,sb,0),(a,sa,-9),(b2,sa,-9),(b2,sb,-9),(a,sb,-9)]
        g.add(vs,[[0,4,5,1],[1,5,6,2],[2,6,7,3],[3,7,4,0],[4,7,6,5]],'Recess',DECK(0,0))
        g.add([(a+.8,sa,-6),(b2-.8,sa,-6),(b2-.8,sb,-6),(a+.8,sb,-6)],[[0,1,2,3]],'Steel',DECK(0,0))
obj('Chassis',g.mesh('Chassis',25),I,'Body')
# vents along the rear shoulder
arc=[0]
for p,q in zip(rear,rear[1:]):arc.append(arc[-1]+math.dist(p,q))
vent=G()
for row in range(7):
    s=5+row*4.1;i=max(k for k in range(len(arc)-1) if arc[k]<=s) if s<arc[-1] else None
    if i is None:p,q,t=(527.2,159),(527.2,150),(s-arc[-1])/9
    else:p,q,t=rear[i],rear[i+1],(s-arc[i])/(arc[i+1]-arc[i])
    y,h=p[0]+(q[0]-p[0])*t,p[1]+(q[1]-p[1])*t;a=math.atan2(q[1]-p[1],q[0]-p[0])
    for x0 in(93,504):
        for k in range(60):vent.add(z(circ(1.65,10),.16),[list(range(10))],'Recess',Matrix.Translation((x0+k*5.1+(row%2)*2.55,y,h))@Matrix.Rotation(a,4,'X'))
obj('Vent perforation',vent.mesh('Vents'),I,'Body')
# side cheeks
side=nose[::-1]+[(y,55+(y-15.3)*.2679+1.2) for y in range(60,490,30)]+[(y,q+1.2) for y,q in rear]+[(528.6,150),(528.6,120),(528.6,90),(528.6,60),(528.6,30),(526,17),(518,14)]+[(y,14) for y in range(490,30,-30)]
def bow(y):
    K=[(0,11.5),(40,20),(120,31.5),(220,39.6),(330,42.1),(430,37),(528,28)]
    for (a,p),(b2,q) in zip(K,K[1:]):
        if y<=b2:
            t=(max(y,0)-a)/(b2-a);t=t*t*(3-2*t)*.35+t*.65;return p+(q-p)*t
    return 29
def spine(y,q):
    yy=min(max(y,36),478);return yy,(14+55+(yy-15.3)*.2679)/2
def cheek(s):
    rings=[]
    for d,f in((0,-.02),(0,.22),(1,.40),(3.5,.58),(8,.74),(14,.85),(22,.925),(34,.975),(60,.997),(1e3,1.0)):
        ring=[]
        for y,q in side:
            sy,sz=spine(y,q);L=math.dist((y,q),(sy,sz));t=min(.985,d/L)
            yy,qq=y+(sy-y)*t,q+(sz-q)*t;ring.append(((XR+bow(yy)*f) if s>0 else (XL-bow(yy)*f),yy,qq))
        rings.append(ring if s<0 else ring[::-1])
    c=G();loft(c,rings,'Black plastic',cap=True,bot=True)
    def surf(y,h):
        best=0
        for r0 in rings:
            xs_=[abs(p[0]-450) for p in r0 if math.dist(p[1:],(y,h))<9]
            if xs_:best=max(best,max(xs_))
        return best or bow(y)+407
    def S(y,h,out=0,ref=None):
        X=450+s*((ref or surf(y,h))+out)
        return Matrix.Translation((X,y,h))@(Matrix.Rotation(pi/2,4,'Z')@Matrix.Rotation(pi/2,4,'X') if s>0 else Matrix.Rotation(-pi/2,4,'Z')@Matrix.Rotation(pi/2,4,'X'))
    GM=S(288,88)@Matrix.Rotation(R(15)*s,4,'Z');SCW=((478,139),(358,107),(218,69),(48,30),(478,30))
    cuts=[]
    q=G();loft(q,[z(rr(84,24,11.8,8),-9),z(rr(86,26,12.8,8),-7.5),z(rr(92,32,15.8,8),30)],'Recess',bot=True,M=GM);cuts.append(q)
    for y,h in SCW:
        q=G();lathe(q,[(4.6,-5),(5.2,40)],'Recess',24,M=S(y,h));loft(q,[],'Recess',False) if 0 else q.f.append(list(range(24))[::-1]);q.m.append('Recess') if len(q.m)<len(q.f) else None;cuts.append(q)
    base=bpy.data.objects.new('tmpc',c.mesh('tmpc'));SC.collection.objects.link(base)
    import bmesh
    def clean(me):
        bm=bmesh.new();bm.from_mesh(me);bmesh.ops.remove_doubles(bm,verts=bm.verts,dist=.02);bmesh.ops.dissolve_degenerate(bm,edges=bm.edges,dist=.02);bmesh.ops.triangulate(bm,faces=[f for f in bm.faces if len(f.verts)>4],ngon_method='BEAUTY');bmesh.ops.recalc_face_normals(bm,faces=bm.faces);bm.to_mesh(me);bm.free()
    clean(base.data);tmp=[base]
    for q in cuts:
        o=bpy.data.objects.new('cut',q.mesh('cut'));SC.collection.objects.link(o);clean(o.data);md=base.modifiers.new('b','BOOLEAN');md.operation='DIFFERENCE';md.solver='EXACT';md.object=o;tmp.append(o)
    for o in tmp:
        bm=bmesh.new();bm.from_mesh(o.data);print('CHK',s,o.name,'open',sum(not e.is_manifold for e in bm.edges),'vol',round(bm.calc_volume(signed=True)),'x',round(min(v.co.x for v in bm.verts),1),round(max(v.co.x for v in bm.verts),1));bm.free()
    me=bpy.data.meshes.new_from_object(base.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    out=G();names=[m.name for m in me.materials]
    out.add([tuple(v.co) for v in me.vertices],[],'Black plastic')
    for p in me.polygons:out.f.append(list(p.vertices));out.m.append(names[p.material_index] if names else 'Black plastic')
    for o in tmp:bpy.data.objects.remove(o)
    for y,h in SCW:screw(out,S(y,h,-4.9),3.6)
    J=S(317,97,-8.9,surf(288,88));lathe(out,[(8,0),(8,1.6),(7.2,2.2),(4.6,2.2),(4.6,1.0)],'Steel',24,False,J);disc(out,4.6,1.0,'Recess',M=J)
    return out
obj('Side cheek L',cheek(-1).mesh('CheekL',40),I,'Body');obj('Side cheek R',cheek(1).mesh('CheekR',40),I,'Body')
ft=G();lathe(ft,[(17.5,0),(19,1.2),(19,15.2)],'Soft rubber',36,False);ft.add(z(circ(17.5,36),0)[::-1],[list(range(36))],'Soft rubber');disc(ft,5,-.05,'Recess')
fm=ft.mesh('Foot')
for i,(x,y) in enumerate(((93.4,83),(803.4,83),(449,273),(93.4,476),(803.4,476))):obj('Foot %d'%(i+1),fm,at(x,y),'Body')
# ---------- buttons ----------
BT={'':'Button grey','Y':'Lit amber','G':'Lit green','R':'Lit red'};SZ={'N':(12.4,9.8),'S':(8.6,6.8),'T':(8.2,6.6)}
bm={}
for s,(w,h) in SZ.items():
    for c,m in BT.items():
        q=G();rbox(q,w+1.9,h+1.9,.55,2.0,'Bezel',.3);rbox(q,w,h,2.7,1.5,m,.7);bm[s,c]=q.mesh('Button_%s%s'%(s,c or 'off'))
for i,(u,v,c,s) in enumerate(B):obj('Button %03d'%i,bm[s,c],D(u,v),'Buttons')
# ---------- encoders, pots ----------
def knob(g,r0,r1,h,m='Knob',fl=18,M=None):
    n=fl*4;rings=[]
    for t,rr_,dp in((0,r0,0),(.06,r0,.0),(.10,r0*.97,.45),(.8,r1*1.03,.45),(.93,r1*.98,.2),(.985,r1*.9,0),(1,r1*.78,0)):
        rings.append([((rr_-(dp if k%4 in(0,1) else 0))*math.cos(2*pi*k/n),(rr_-(dp if k%4 in(0,1) else 0))*math.sin(2*pi*k/n),h*t) for k in range(n)])
    loft(g,rings,m,M=M)
for i,(u,v,a,b2) in enumerate(K):
    q=G();lathe(q,[(12.6,0),(12.6,.9),(11.9,1.5),(7,1.7)],'Encoder ring',48);knob(q,7.4,5.9,17.5,M=at(0,0,1.6))
    for k in range(13):
        M=Matrix.Rotation(R(225-22.5*k),4,'Z')@at(10.1,0,1.35);rbox(q,3.0,.95,.4,.3,'LED red' if a<=k<=b2 else 'LED off',.12,M=M)
    obj('Encoder %02d'%(i+1),q.mesh('Encoder%02d'%i),D(u,v),'Knobs')
q=G();lathe(q,[(8,0),(8,.5),(7.4,.8)],'Bezel',32);knob(q,7.2,5.7,18,M=at(0,0,.8));rbox(q,.9,4.6,.2,.3,'White mark',.08,M=at(0,3,18.75));pm=q.mesh('Pot')
for i,(u,v,a) in enumerate(POTS):obj('Pot %d'%(i+1),pm,D(u,v,0,R(a)),'Knobs')
# ---------- faders: 25 x 100 mm ----------
q=G();W2=6.4
pr=[(-13.3,0),(-13.5,7.2),(-13,9.4),(-11.6,10.4),(-9.6,10.2),(-7,8.9),(-4,7.9),(-1,7.4),(-.45,7.4),(-.35,6.9),(.35,6.9),(.45,7.4),(1,7.4),(4,7.9),(7,8.9),(9.6,10.2),(11.6,10.4),(13,9.4),(13.5,7.2),(13.3,0)]
n=len(pr);sec=[(-W2,-.0),(-W2+.15,.0),(-W2+.9,.45),(W2-.9,.45),(W2-.15,0),(W2,0)]
vs=[];
for x,up in((-W2,-.9),(-W2+.35,-.25),(-W2+1,0),(W2-1,0),(W2-.35,-.25),(W2,-.9)):vs+=[(x,y,(hh+up) if hh>0 else 0) for y,hh in pr]
fs=[[j*n+i,(j+1)*n+i,(j+1)*n+i+1,j*n+i+1][::-1] for j in range(5) for i in range(n-1)]
fc=[f for f in fs if f[-1]%n!=9];ln=[f for f in fs if f[-1]%n==9]
lift=at(0,0,3.2)
q.add(vs,fc,'Fader cap',lift);q.add(vs,ln,'White mark',lift);q.add(vs,[list(range(n)),[5*n+i for i in range(n)][::-1]],'Fader cap',lift)
rbox(q,1.6,9,12,.4,'Steel',.2,-7);fm=q.mesh('FaderCap',30)
lv=[833,846,872,812,858,840,840,866,880,852,852,905,890,960,985,870,833,833,820,862,848,880,958,833,833]
for (nm,u),v in zip(STRIPS,lv):obj('Fader '+nm,fm,D(u,v),'Faders')
# ---------- strip meters, scribble strips ----------
AT=lambda i:((i%8)*256,890+(i//8)*152,256,150)
def dispuv(x,y,w,h):return[(x/2048,1-(y+h)/1536),((x+w)/2048,1-(y+h)/1536),((x+w)/2048,1-y/1536),(x/2048,1-y/1536)]
def scribble(nm,u,v,i):
    q=G();rbox(q,21.4,16.2,.9,1.2,'Bezel',.4);q.add([(-9.6,-6.6,1),(9.6,-6.6,1),(9.6,6.6,1),(-9.6,6.6,1)],[[0,1,2,3]],'Displays',uv=[dispuv(*AT(i))]);obj(nm,q.mesh('Scribble%02d'%i),D(u,v),'Displays')
def meter(nm,u,v,vs,lit,w=5,c='Displays'):
    q=G();h=(max(vs)-min(vs))*.4507+6;mid=(max(vs)+min(vs))/2;rbox(q,w,h,.6,1.2,'Encoder ring',.25)
    for k,y in enumerate(vs):rbox(q,2.6,1.25,.35,.3,lit.get(k,'LED off'),.1,.55,M=at(0,(mid-y)*.4507))
    obj(nm,q.mesh(nm),D(u,mid),c)
lg={0:{}, 1:{6:'LED green'},2:{5:'LED green',6:'LED green'},3:{4:'LED amber',5:'LED green',6:'LED green'},4:{3:'LED amber',4:'LED amber',5:'LED green',6:'LED green'}}
for i,(nm,u) in enumerate(STRIPS):
    scribble('Scribble '+nm,u,653,i)
    if nm!='MAIN':meter('Meter '+nm,u-4.6,0,[518,530,537,544,551,558,565,576],lg[(1,3,2,4,3,2,2,1,0,2,4,1,3,0,1,2,3,2,2,3,1,1,0,2)[i]])
meter('Comp LED',MAIN-4,0,[518],{0:'LED red'})
meter('Preamp meter',276,0,[173+8.3*i for i in range(8)],{5:'LED amber',6:'LED green',7:'LED green'});meter('GR meter',276,0,[320+8.3*i for i in range(8)],{5:'LED amber',6:'LED amber'})
meter('USB access LED',957.5,0,[133],{0:'LED green'},4)
for i,u in enumerate(A4):scribble('Assign display %d'%(i+1),u,653,25+i)
q=G();screw(q,I,2.3);sm=q.mesh('DeckScrew')
for i,(x,y) in enumerate(SCR):obj('Screw %02d'%i,sm,DECK(x/2.1+19.4,(550.3-y/2.1)/math.cos(TH)),'Hardware')
# ---------- connectors ----------
def xlr(g,fem,M,pins=3,black=True):
    b_='Black plastic'
    lathe(g,[(12,0),(12,1.4),(11.5,1.9)],b_,40,M=M)
    for x,y in((-9.9,11.6),(9.9,-11.6)):lathe(g,[(3.3,0),(3.3,1.4),(2.9,1.85)],b_,18,M=M@at(x,y))
    lathe(g,[(11.6,1.9),(11.6,3.4),(11,3.9),(9.7,3.9),(9.5,2.2)],b_,36,False,M)
    if fem:
        disc(g,9.6,2.25,'Recess',32,M);lathe(g,[(8.2,2.2),(8.2,3.2),(7.8,3.5)],'Button dark',32,M=M)
        rbox(g,7.6,5.4,1.6,1.8,'Steel',.5,2.6,M@at(0,11.6))
    else:disc(g,9.6,2.25,'Recess',32,M)
    for k in range(pins):
        a=R(90+ (360/pins)*k+(60 if pins==3 else 36)) if pins!=3 else R((150,30,270)[k]);P=M@at(4.3*math.cos(a),4.3*math.sin(a))
        if fem:disc(g,1.25,3.56,'Recess',12,P)
        else:lathe(g,[(1.1,2.2),(1.1,3.4),(.5,3.8)],'Steel',12,M=P)
    for x,y in((-9.9,11.6),(9.9,-11.6)):screw(g,M@at(x,y,1.8),2)
def trs(g,M,m='Steel'):
    loft(g,[z(circ(6.6,6),0),z(circ(6.6,6),1.6),z(circ(6.1,6),2)],m,M=M);lathe(g,[(5,2),(5,3.8),(4.6,4.2),(3.4,4.2),(3.3,2.4)],m,24,False,M);disc(g,3.4,2.4,'Recess',M=M)
def rca(g,M,c):
    lathe(g,[(4.8,0),(4.8,2.2),(4.4,2.6)],c,24,M=M);lathe(g,[(3.1,2.6),(3.1,7),(2.7,7.3),(1.7,7.3)],'Steel',24,False,M);disc(g,1.8,7.0,'Recess',M=M)
def port(g,M,w,h,lip='Steel'):
    rbox(g,w+1.6,h+1.6,.9,.5,lip,.2,M=M);g.add(z(rr(w,h,.4,2),.95),[list(range(12))],'Recess',M)
def rj(g,M):
    port(g,M,12.4,10.8)
    for k in range(8):g.add([(-4.2+k*1.1,2.6,1),(-3.7+k*1.1,2.6,1),(-3.7+k*1.1,4.8,1),(-4.2+k*1.1,4.8,1)],[[0,1,2,3]],'Gold',M)
BK=Matrix(((-1,0,0,0),(0,0,1,527.2),(0,1,0,0),(0,0,0,1)))
def RB(px,py):return BK@at(-(923.9-px/2.1),143.4-py/2.1)
# BK maps local x -> -X, so local x = -(world x)
for i in range(8):
    for y,n in((50,8-i),(132,16-i)):
        q=G();xlr(q,False,I);obj('XLR OUT %02d'%n,q.mesh('XLR_M'),RB(409+54.7*i,y),'Rear connectors')
for i in range(16):
    for y,n in((50,16-i),(132,32-i)):
        q=G();xlr(q,True,I);lathe(q,[(1.2,0),(1.2,.6),(.7,1)],'LED red' if (n*7)%3 else 'LED off',12,M=at(-10.7,-10.5));obj('XLR IN %02d'%n,q.mesh('XLR_F'),RB((888+54.7*i) if i<8 else 1369+54.7*(i-8),y),'Rear connectors')
def one(n,f,px,py,*a):
    q=G();f(q,*a) if not a else f(q,*a);obj(n,q.mesh(n),RB(px,py),'Rear connectors')
for n,x in(('Monitor R',234),('Monitor L',288)):one(n,lambda q:xlr(q,False,I),x,50)
one('AES-EBU out',lambda q:xlr(q,False,I),982,214)
for n,x in(('AES50 B',1096),('AES50 A',1151)):
    def eth(q):xlr(q,True,I,0);port(q,at(0,-1,3.2),11,9,'Black plastic');[q.add([(-4.2+k*1.1,1.4,4.2),(-3.7+k*1.1,1.4,4.2),(-3.7+k*1.1,3.2,4.2),(-4.2+k*1.1,3.2,4.2)],[[0,1,2,3]],'Gold') for k in range(8)]
    one(n,eth,x,214)
for x,y in((342,30),(342,71)):one('Monitor TRS %d'%y,lambda q:trs(q,I),x,y)
for k,x in zip((6,5,4,3,2,1),(1399,1532,1587,1642,1696,1751)):
    for nm,y in(('in',194),('out',235)):one('Aux %s %d'%(nm,k),lambda q:trs(q,I),x,y)
for x,y,c in((1451,200,'RCA red'),(1481,200,'RCA white'),(1451,229,'RCA red'),(1481,229,'RCA white')):one('RCA %d %d'%(x,y),lambda q:rca(q,I,c),x,y)
def usbb(q):port(q,I,8.4,7.8);rbox(q,5.4,3.2,.5,.3,'White mark',.1,.95)
one('USB-B remote',usbb,748,230);one('Ethernet',lambda q:rj(q,I),795,226);one('Ultranet',lambda q:rj(q,I),1042,226)
def midi(q):
    lathe(q,[(9.4,0),(9.4,.9),(8.9,1.3),(7.8,1.3),(7.7,.5)],'Steel',32,False);disc(q,7.8,.5,'Black plastic',28)
    for k in range(5):disc(q,.85,.6,'Recess',10,at(4.9*math.cos(R(180+45*k)),4.9*math.sin(R(180+45*k))))
for n,x in(('MIDI in',861),('MIDI out',915)):one(n,midi,x,219)
def iec(q):
    loft(q,[z(rr(29,44,3),0),z(rr(29,44,3),2.4),z(rr(27.6,42.6,2.6),3)],'Black plastic');loft(q,[z(rr(14,57,7,8),0),z(rr(14,57,7,8),1.8)],'Black plastic')
    for y in(-26,26):screw(q,at(0,y,1.8),2.6)
    q.add(z(rr(23,17,1.5),3.05),[list(range(24))],'Recess',at(0,10));rbox(q,20,14,3,1,'Button dark',.8,3,at(0,10)@Matrix.Rotation(R(7),4,'X'))
    rbox(q,.9,3.6,.12,.2,'White mark',.05,6.15,at(0,13.5,.3)@Matrix.Rotation(R(7),4,'X'));lathe(q,[(1.9,6.3),(1.9,6.42),(1.2,6.42)],'White mark',20,False,at(0,6.2,-.6)@Matrix.Rotation(R(7),4,'X'))
    q.add(z(rr(24,17,3.5),3.05),[list(range(24))],'Recess',at(0,-11))
    for x,y in((-6,-12),(6,-12),(0,-9)):rbox(q,1.9,5,2.4,.2,'Steel',.2,3,at(x,y))
one('Mains inlet',iec,249,190)
def card(q):
    rbox(q,165,29.5,1.8,3,'Black plastic',.5)
    for x in(-78.5,78.5):screw(q,at(x,0,1.7),2.3)
    for x in(-60.5,60.5):lathe(q,[(2.2,1.8),(2.2,9),(3.4,10),(3.4,12.5),(2.9,13)],'Steel',20,M=at(x,0))
    port(q,at(27,-2,1.8),8.4,7.8);rbox(q,5.4,3.2,.5,.3,'White mark',.1,2.75,at(27,-2));lathe(q,[(1.4,1.8),(1.4,2.4),(.8,2.8)],'LED red',12,M=at(10,-4))
one('Expansion card',card,542,222)
q=G()
for x in(158,398,638,878,1118,1358,1598,1840):screw(q,Matrix.Translation((900-x*.45,527.2,152.6))@Matrix.Rotation(-pi/2,4,'X'),2.4)
obj('Rear screws',q.mesh('RearScrews'),I,'Hardware')
for n,v,f,p in(('Lamp socket',103,True,4),('Talkback XLR',183,True,3)):
    q=G();xlr(q,f,I,p);obj(n,q.mesh(n),D(1825,v),'Hardware')
q=G();port(q,I,13.2,5.8);rbox(q,11,2,.4,.2,'White mark',.1,.96,at(0,1.2));obj('USB-A recorder',q.mesh('USBA'),D(925,94),'Hardware')
# ---------- screen pod ----------
PA=math.atan2(210.3-151.8,471.5-340.1);PN=Vector((0,-math.sin(PA),math.cos(PA)))
def pz(y):return 151.8+(y-340.1)*math.tan(PA)
pcx=604;q=G()
def pring(w,y0,y1,r,zf,wb=None,n=8):
    P=rr(w,y1-y0,r,n);wb=wb or w;out=[]
    for x,y in P:
        t=(y+(y1-y0)/2)/(y1-y0);xx=x*(1+(wb/w-1)*t);yy=y+(y0+y1)/2;out.append((pcx+xx,yy,zf(yy)))
    return out
dz=lambda y:Z0+y*math.tan(TH)-1
mix=lambda t,o=0:(lambda y:dz(y)*(1-t)+(pz(y)-o)*t)
loft(q,[pring(285,328,503,17,dz,281),pring(285,328,502,17,mix(.45),280),pring(284,328,497,17,mix(.7),277),pring(283,328.6,489,16,mix(.9,1),274),pring(281,330,482,15,mix(1,2.2),271),pring(278,332,478,14,mix(1,.7),268),pring(274,334.5,475,13,mix(1),264)],'Black plastic',False)
top=pring(274,334.5,475,13,pz,264)
def puv(x,y):
    px=(x-19.4)*2.1;py=(550.3-y)*2.1;return((px-928)/599,1-(py-100)/365)
q.add(top,[list(range(len(top)))],'Pod print',uv=[[puv(a,b2) for a,b2,_ in top]])
obj('Screen pod',q.mesh('Pod',38),I,'Display pod')
def PP(px,py,h=0):
    x=px/2.1+19.4;y=550.3-py/2.1;return Matrix.Translation((x,y,pz(y)))@Matrix.Rotation(PA,4,'X')@at(0,0,h)
ca=math.cos(PA);q=G();gw,gh=(1407-986)/2.1,(341-160)/2.1/ca
rbox(q,gw+5,gh+5,1.0,2.5,'Encoder ring',.5);q.add([(-gw/2,-gh/2,1.05),(gw/2,-gh/2,1.05),(gw/2,gh/2,1.05),(-gw/2,gh/2,1.05)],[[0,1,2,3]],'Displays',uv=[dispuv(0,0,2048,886)])
obj('7 inch display',q.mesh('Screen'),PP(1196.5,250.5),'Display pod')
q=G();knob(q,7.6,6.5,12.5,fl=16);em=q.mesh('PodEncoder')
for i,x in enumerate((1016,1069,1122,1176,1229,1282)):obj('Display encoder %d'%(i+1),em,PP(x,396),'Display pod')
def txt(q,s,size,m,M):
    cu=bpy.data.curves.new('t','FONT');cu.body=s;cu.size=size;cu.align_x='CENTER';cu.align_y='CENTER';cu.resolution_u=2;cu.font=FONT
    o=bpy.data.objects.new('t',cu);SC.collection.objects.link(o);me=o.evaluated_get(bpy.context.evaluated_depsgraph_get()).to_mesh()
    q.add([tuple(v.co) for v in me.vertices],[list(p.vertices) for p in me.polygons],m,M);bpy.data.objects.remove(o)
FONT=bpy.data.fonts.load('/usr/share/fonts/noto/NotoSans-Bold.ttf')
for i,(t,c) in enumerate((('HOME','LED green'),('METERS','LED amber'),('ROUTING','White mark'),('SETUP','White mark'),('LIBRARY','White mark'),('EFFECTS','White mark'),('MUTE GRP','LED red'),('UTILITY','LED green'))):
    q=G();rbox(q,26.5,10.4,.5,2.4,'Bezel',.2);rbox(q,25,9,2.2,2,'Button dark',.6);txt(q,t,4.6,c,at(0,0,2.24));obj('Key '+t,q.mesh(t),PP(1449,166+25.4*i),'Display pod')
for n,x,y,a in(('Layer up',1380,383,0),('Layer down',1380,403,180),('Page left',1432,393,90),('Page right',1467,393,-90)):
    q=G();w,h=(11,8.6);rbox(q,w+1.4,h+1.4,.5,2,'Bezel',.2);rbox(q,w,h,2.2,1.6,'Button dark',.6);q.add([(-2,-1.4,2.25),(2,-1.4,2.25),(0,2,2.25)],[[0,1,2]],'White mark',Matrix.Rotation(R(a),4,'Z'));obj(n,q.mesh(n),PP(x,y),'Display pod')
q=G()
for k in range(3):rbox(q,1.1,4.2,.12,.5,'Recess',.05,M=at((k-1)*3,0))
obj('Talkback mic',q.mesh('Mic'),PP(970,443),'Display pod')
# ---------- hand rest ----------
q=G();cx=807;a0,a1=(-1)/math.cos(TH),148.4/math.cos(TH);w=71.5
def hr(i,h,r=9,f=0):
    H=a1-a0-2*i;P=[(x,y) for x,y in rr(w-2*i,H,max(r-6,4),10) if y>0]+[(x,y) for x,y in rr(w-2*i,H,r+12,10) if y<=0];m0=(a0+a1)/2;o=[]
    for x,y in P:
        if y<0 and abs(x)>0: pass
        o.append((x,y+m0,h))
    return o
loft(q,[hr(0,-9,16),hr(0,4.2,16),hr(.6,6,15.6),hr(2,7,14.6),hr(3.2,7.1,13.6),hr(4.2,6.1,12.6)],'Black plastic',True,M=DECK(cx,0))
pw,ph=62,122;loft(q,[z(rr(pw,ph,7),0),z(rr(pw,ph,7),1.3),z(rr(pw-1.4,ph-1.4,6.4),1.9)],'Soft rubber',M=DECK(cx,86,5.6))
for j in range(38):
    for i in range(19):lathe(q,[(.75,0),(.5,.42)],'Soft rubber',6,M=DECK(cx-27+i*3,86-56+j*3.03,7.5))
obj('Hand rest',q.mesh('HandRest',40),I,'Body')
# ---------- save ----------
bpy.context.view_layer.update()
lo=[1e9]*3;hi=[-1e9]*3;tri=0
for o in SC.objects:
    for v in o.data.vertices:
        p=o.matrix_world@v.co
        for k in range(3):lo[k]=min(lo[k],p[k]);hi[k]=max(hi[k],p[k])
    tri+=sum(len(p.vertices)-2 for p in o.data.polygons)
print('SIZE mm',[round((h-l)*1000,1) for l,h in zip(lo,hi)],'objects',len(SC.objects),'tris',tri)
bpy.ops.wm.save_as_mainfile(filepath=HERE+'/x32_console.blend',compress=True)
