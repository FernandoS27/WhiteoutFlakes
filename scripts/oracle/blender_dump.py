# Imports one OBJ / FBX / glTF file into an empty Blender scene and writes what
# Blender made of it as JSON (FBX_OBJ_DESIGN §11, gates 1-3): the external
# answer key for the interchange exporters.
#
#   blender -b --factory-startup --python blender_dump.py -- <model> <out.json> [frame ...]
#
# Mesh and material counts prove the file parsed the way we meant it; the
# per-bone world matrices and evaluated vertex positions at the given frames
# are the referee — they come from Blender's own evaluation of the written
# bytes, never from our reader.

import json
import os
import sys

import bpy

argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
source, target = argv[0], argv[1]
frames = [float(f) for f in argv[2:]]

bpy.ops.wm.read_factory_settings(use_empty=True)
ext = os.path.splitext(source)[1].lower()
report = {'file': source, 'errors': []}
try:
    if ext == '.obj':
        bpy.ops.wm.obj_import(filepath=source)
    elif ext == '.fbx':
        # Blender starts its timelines at frame 1 by default; the referee
        # compares times, so frame f is f / fps here as in every other dump.
        bpy.ops.import_scene.fbx(filepath=source, anim_offset=0.0)
    elif ext in ('.gltf', '.glb'):
        bpy.ops.import_scene.gltf(filepath=source)
    else:
        raise RuntimeError('unknown extension ' + ext)
except Exception as error:  # noqa: BLE001 - the report is the point
    report['errors'].append(str(error))

scene = bpy.context.scene
depsgraph = bpy.context.evaluated_depsgraph_get()


def matrix(m):
    return [[round(m[r][c], 6) for c in range(4)] for r in range(4)]


meshes = []
for obj in scene.objects:
    if obj.type != 'MESH':
        continue
    mesh = obj.data
    sizes = {}
    for poly in mesh.polygons:
        sizes[poly.loop_total] = sizes.get(poly.loop_total, 0) + 1
    materials = []
    for slot in obj.material_slots:
        material = slot.material
        if material is None:
            continue
        images = []
        if material.use_nodes:
            for node in material.node_tree.nodes:
                if node.type == 'TEX_IMAGE' and node.image is not None:
                    images.append({'name': node.image.name,
                                   'loaded': bool(node.image.has_data or node.image.size[0] > 0)})
        materials.append({'name': material.name, 'images': images})
    meshes.append({
        'name': obj.name,
        'vertices': len(mesh.vertices),
        'faces': len(mesh.polygons),
        'polygonSizes': {str(k): v for k, v in sorted(sizes.items())},
        'uvLayers': len(mesh.uv_layers),
        'colorAttributes': len(mesh.color_attributes),
        'materials': materials,
        'world': matrix(obj.matrix_world),
    })

armatures = []
for obj in scene.objects:
    if obj.type != 'ARMATURE':
        continue
    armatures.append({'name': obj.name, 'bones': [b.name for b in obj.data.bones]})

report['meshes'] = meshes
report['armatures'] = armatures
report['actions'] = [{'name': a.name, 'range': list(a.frame_range)} for a in bpy.data.actions]
report['fps'] = scene.render.fps / scene.render.fps_base
report['empties'] = sorted(o.name for o in scene.objects if o.type == 'EMPTY')

# The referee: every bone's and every object's world matrix, and every mesh's
# evaluated (skinned) vertex positions, at each requested frame.
samples = []
for frame in frames:
    scene.frame_set(int(frame), subframe=frame - int(frame))
    depsgraph = bpy.context.evaluated_depsgraph_get()
    sample = {'frame': frame, 'nodes': {}, 'vertices': {}}
    for obj in scene.objects:
        sample['nodes'][obj.name] = matrix(obj.matrix_world)
        if obj.type == 'ARMATURE':
            for bone in obj.pose.bones:
                sample['nodes'][bone.name] = matrix(obj.matrix_world @ bone.matrix)
        if obj.type == 'MESH':
            evaluated = obj.evaluated_get(depsgraph)
            data = evaluated.to_mesh()
            world = obj.matrix_world
            sample['vertices'][obj.name] = [[round(c, 5) for c in (world @ v.co)]
                                           for v in data.vertices]
            evaluated.to_mesh_clear()
    samples.append(sample)
report['samples'] = samples

with open(target, 'w', encoding='utf-8') as out:
    json.dump(report, out)
print('[oracle] %s: %d mesh(es), %d armature(s), %d action(s), %d error(s)' % (
    os.path.basename(source), len(meshes), len(armatures), len(report['actions']),
    len(report['errors'])))
