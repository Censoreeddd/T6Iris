"""Exercise the registered T6GR import operator with the native snapshot and the slate fixture."""
import json
from pathlib import Path
import sys
import tempfile

import bpy
from mathutils import Vector

module_path, take, filename = (Path(arg).resolve() for arg in sys.argv[sys.argv.index('--') + 1:])
if module_path.is_file():
    assert bpy.ops.preferences.addon_install(filepath=str(module_path)) == {'FINISHED'}
    assert bpy.ops.preferences.addon_enable(module='io_anim_t6gr') == {'FINISHED'}
else:
    sys.path.insert(0, str(module_path))
    import io_anim_t6gr
    io_anim_t6gr.register()
import io_anim_t6gr
from io_anim_t6gr import importer
assert (1, 7, 0) <= io_anim_t6gr.bl_info['version'] < (2, 0, 0)
if module_path.is_file():
    assert 'addons' in Path(io_anim_t6gr.__file__).parts

def check_objects():
    objects = {obj['iris_prop_id']: obj for obj in bpy.data.objects if 'iris_prop_id' in obj}
    assert set(objects) == {17, 24}
    first, second = objects[17], objects[24]
    assert first.data == second.data and first != second
    mesh = first.data
    assert len(mesh.polygons) == 48
    assert len(mesh.materials) == 2
    assert {m.name.split('.')[0] for m in mesh.materials} == {'SlatePaint', 'HingeMetal'}
    assert len({p.material_index for p in mesh.polygons}) == 2
    tex = next(node.image for m in mesh.materials if m.node_tree for node in m.node_tree.nodes
               if node.type == 'TEX_IMAGE' and node.image)
    assert tuple(tex.size) == (1024, 1024), tuple(tex.size)
    assert Path(bpy.path.abspath(tex.filepath)).name == 'slate-color.png'
    # On the board's first vertex (+X face, lower left), UV V is the authored value, not a second flipped V.
    point = Vector((0.18, -6.0, 0.0)) * 0.0254
    uv = mesh.uv_layers.active
    found = False
    for polygon in mesh.polygons:
        if mesh.materials[polygon.material_index].name.split('.')[0] != 'SlatePaint':
            continue
        for loop in polygon.loop_indices:
            co = mesh.vertices[mesh.loops[loop].vertex_index].co
            if (co - point).length < 2e-6 and (uv.data[loop].uv - Vector((.006, .3359375))).length < 2e-6:
                found = True
    assert found, 'OBJ axes, units, material assignment or UV orientation differ from Iris'
    # Native basis for #17 scales by two and yaws 90 degrees. The second instance stays unrotated.
    assert (first.matrix_world @ point - Vector((112, 50.36, 10)) * .0254).length < 1e-5
    assert (second.matrix_world @ point - Vector((-9.82, -6, 3)) * .0254).length < 1e-5
    return first, second

options = dict(filepath=str(take), contents='CAMERA', obj_snapshot_path=str(filename))
assert bpy.ops.t6gr.importer('EXEC_DEFAULT', **options) == {'FINISHED'}
first, second = check_objects()
report = json.loads(bpy.data.texts['T6GR Import Report.json'].as_string())
assert report['external_props']['assets'] == 1 and report['external_props']['instances'] == 2
assert report['external_props']['timeline_tick'] == 420 and report['external_props']['actor_tick'] == 230
assert first.name == 'Slate A' and second.name == 'Slate B'
with tempfile.TemporaryDirectory() as tmp:
    scene_file = Path(tmp) / 'placed-props.blend'
    bpy.ops.wm.save_as_mainfile(filepath=str(scene_file))
    bpy.ops.wm.open_mainfile(filepath=str(scene_file))
    first, second = check_objects()
    old = second.matrix_world.copy()
    first.location.x += 1
    bpy.context.view_layer.update()
    assert second.matrix_world == old
    source = json.loads(filename.read_text(encoding='utf-8'))
    for row in source['instances']:
        row['obj'] = str((filename.parent / row['obj']).resolve())
    broken = Path(tmp) / 'empty.obj'
    broken.write_text('# No faces\n')
    source['instances'][1]['obj'] = str(broken)
    snap = Path(tmp) / 'rollback.json'
    snap.write_text(json.dumps(source))
    before = importer.snapshot()
    error = None
    try:
        result = bpy.ops.t6gr.importer('EXEC_DEFAULT', filepath=str(take), contents='CAMERA',
                                       obj_snapshot_path=str(snap))
        assert result == {'CANCELLED'}
    except RuntimeError as exc:
        error = str(exc)
    after = importer.snapshot()
    differences = {kind: [item.name for item in after[kind] - before[kind]]
                   for kind in before if after[kind] != before[kind]}
    assert not differences, f'failed OBJ left Blender data behind: {differences}'
    print('PASS rollback of new camera, objects, meshes, materials, images, actions and collections after bad OBJ', error)
print('PASS two editable native OBJ placements, linked geometry, 48 triangles, 2 materials, original UVs, full 1024x1024 image, transformed vertices and save/reopen')
