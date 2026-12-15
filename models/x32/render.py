import bpy,sys,math
from mathutils import Vector
a=sys.argv[sys.argv.index('--')+1:];out,w,h,spp=a[0],int(a[1]),int(a[2]),int(a[3]);views=a[4:]
S=bpy.context.scene;S.render.engine='CYCLES';p=bpy.context.preferences.addons['cycles'].preferences
for t in('OPTIX','CUDA'):
    try:
        p.compute_device_type=t;p.get_devices()
        for d in p.devices:d.use=True
        S.cycles.device='GPU';break
    except Exception as e:print(e)
S.cycles.samples=spp;S.cycles.use_denoising=True;S.render.resolution_x=w;S.render.resolution_y=h
S.view_settings.view_transform='Khronos PBR Neutral'
wd=bpy.data.worlds.new('W');S.world=wd;wd.use_nodes=True;wd.node_tree.nodes['Background'].inputs[0].default_value=(.5,.52,.55,1);wd.node_tree.nodes['Background'].inputs[1].default_value=.35
def area(loc,size,e,t=(0,0,.1)):
    l=bpy.data.lights.new('a','AREA');l.size=size;l.energy=e;o=bpy.data.objects.new('a',l);S.collection.objects.link(o);o.location=loc;o.rotation_euler=(Vector(t)-Vector(loc)).to_track_quat('-Z','Y').to_euler()
area((-1.1,.5,1.5),.9,26);area((1.3,-.7,1.3),.7,12);area((0,1.5,1.0),1.4,20);area((0,-1.8,.8),1.2,6)
bpy.ops.mesh.primitive_plane_add(size=80);f=bpy.context.object;m=bpy.data.materials.new('F');m.use_nodes=True;m.node_tree.nodes['Principled BSDF'].inputs[0].default_value=(.32,.32,.33,1);m.node_tree.nodes['Principled BSDF'].inputs['Roughness'].default_value=.35;f.data.materials.append(m)
c=bpy.data.cameras.new('C');o=bpy.data.objects.new('C',c);S.collection.objects.link(o);S.camera=o;c.clip_start=.005
V={'hero':((-.6,-1.2,.92),(0,-.02,.06),48),'top':((0,-.26,1.75),(0,0,.1),62),'rear':((.45,1.25,.62),(0,.1,.08),46),'faders':((-.36,-.42,.3),(-.2,-.06,.09),50),'pod':((.16,-.38,.5),(.17,.1,.14),50),'right':((.85,-.75,.45),(.15,0,.08),50),'side':((-1.5,-.1,.35),(0,0,.09),60),'io':((.12,.72,.18),(-.02,.26,.09),42)}
for v in views:
    l,t,f=V[v];o.location=l;o.rotation_euler=(Vector(t)-Vector(l)).to_track_quat('-Z','Y').to_euler();c.lens=f;S.render.filepath=out+v+'.png';bpy.ops.render.render(write_still=True)
