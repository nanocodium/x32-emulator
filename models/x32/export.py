"""Exports x32_console.glb (parts separate) and web/x32_web.glb (static parts merged, faders separate)."""
import bpy,os
H=bpy.path.abspath('//')
bpy.ops.export_scene.gltf(filepath=H+'x32_console.glb',export_format='GLB',export_yup=True,export_apply=True)
fad=[o for o in bpy.context.scene.objects if o.name.startswith('Fader ')];st=[o for o in bpy.context.scene.objects if o not in fad]
for o in st:o.data=o.data.copy()
bpy.ops.object.select_all(action='DESELECT')
for o in st:o.select_set(True)
bpy.context.view_layer.objects.active=bpy.data.objects['Chassis'];bpy.ops.object.join();bpy.context.object.name='Console'
os.makedirs(H+'web',exist_ok=True)
bpy.ops.object.select_all(action='SELECT')
bpy.ops.wm.stl_export(filepath=H+'x32_console_mm.stl',global_scale=1000,apply_modifiers=True)
bpy.ops.export_scene.gltf(filepath=H+'web/x32_web.glb',export_format='GLB',export_yup=True,export_image_format='WEBP',export_image_quality=90)
