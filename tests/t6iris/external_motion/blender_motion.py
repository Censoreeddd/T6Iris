"""Install the shipped ZIP and compare its evaluated Blender objects against a C++ motion export."""
from bisect import bisect_right
import copy
import hashlib
import json
import math
from pathlib import Path
import sys
import tempfile

import bpy
from mathutils import Matrix, Vector

archive, take, motion = (Path(v).resolve() for v in sys.argv[sys.argv.index('--')+1:])
bpy.ops.wm.read_factory_settings(use_empty=True)
assert bpy.ops.preferences.addon_install(filepath=str(archive)) == {'FINISHED'}
assert bpy.ops.preferences.addon_enable(module='io_anim_t6gr') == {'FINISHED'}
import io_anim_t6gr
from io_anim_t6gr import importer
assert io_anim_t6gr.bl_info['version'] == (1, 8, 1)
assert 'addons' in Path(io_anim_t6gr.__file__).parts
data = json.loads(motion.read_text(encoding='utf-8'))
expected = data['take']
assert hashlib.sha256(take.read_bytes()).hexdigest() == expected['sha256']
scene = bpy.context.scene
scene.render.fps, scene.render.fps_base = 30, 1.001
offset=31
step=(scene.render.fps/scene.render.fps_base)/expected['fps']
args=dict(filepath=str(take), contents='CAMERA', obj_snapshot_path=str(motion), frame_offset=offset, timing='SCENE')
assert bpy.ops.t6gr.importer('EXEC_DEFAULT', **args) == {'FINISHED'}
def check():
    scene=bpy.context.scene
    report=json.loads(next(t for t in bpy.data.texts if t.name.startswith('T6GR Import Report')).as_string())['external_props']
    assert report['mode'] == 'sampled_motion' and report['take_sha256'] == expected['sha256']
    roots={o['iris_prop_id']:o for o in bpy.data.objects if 'iris_prop_id' in o}
    assert roots and set(roots) == {e['id'] for e in data['instances']}
    geometry={}
    limits=[0, expected['frame_count']]
    stops={-0.25,0, expected['frame_count']-.25,expected['frame_count']+.25}
    tracks=[]
    for row in data['instances']:
        obj=roots[row['id']]
        for material_name, rgb in row.get('material_tints', {}).items():
            slot = next(s for s in obj.material_slots if s.material and s.material.name.endswith(' | ' + material_name))
            assert slot.link == 'OBJECT'
            mix = next(n for n in slot.material.node_tree.nodes if n.type == 'MIX_RGB' and n.blend_type == 'MULTIPLY')
            assert list(mix.inputs[2].default_value)[:3] == rgb
            assert mix.inputs[1].is_linked and mix.outputs[0].is_linked
        asset=(motion.parent/row['obj']).resolve()
        assert asset not in geometry or geometry[asset] == obj.data
        geometry[asset]=obj.data
        assert obj.animation_data.action and obj.parent.get('t6gr_source')
        entries=row['samples']; indexes=[i for i,_ in entries]
        tracks.append((obj,entries,indexes))
        # Check just before and after transitions. Avoid frame-boundary rounding for fractional Blender FPS.
        selected=indexes if len(indexes)<=24 else indexes[:8] + indexes[len(indexes)//2:len(indexes)//2+6]+indexes[-8:]
        for i in selected:
            stops.update((i-.15,i+.15))
    for pos in sorted(stops,reverse=True):
        when=offset+pos*step
        at=math.floor(when)
        scene.frame_set(at,subframe=when-at)
        for obj,entries,indexes in tracks:
            idx=bisect_right(indexes,pos)-1
            rows=entries[idx][1] if idx>=0 and 0 <= pos < expected['frame_count'] else None
            assert (obj.hide_viewport,obj.hide_render) == (rows is None,rows is None), (obj.name,pos,rows,obj.hide_viewport)
            if rows is not None:
                matrix=Matrix(rows)
                matrix.translation *= .0254
                actual=obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).matrix_world
                for pt in ((0,0,0), (0.14,-0.39,1.2)):
                    assert (actual@Vector(pt)-matrix@Vector(pt)).length < 2e-4, (obj.name,pos,actual,matrix)
    print('PASS',len(stops),'reverse-ordered checks on fractional scene frames for',len(tracks),'instances;',len(geometry),'unique meshes')
check()
with tempfile.TemporaryDirectory() as temp:
    root=Path(temp)
    blend=root/'motion.blend'
    bpy.ops.wm.save_as_mainfile(filepath=str(blend))
    bpy.ops.wm.open_mainfile(filepath=str(blend))
    check()
    # Reject a different same-length/same-rate take and bad samples without leaving objects, actions or assets.
    for kind in ('mismatched take','invalid sample index','malformed pose'):
        bad=copy.deepcopy(data)
        for e in bad['instances']: e['obj']=str((motion.parent/e['obj']).resolve())
        if kind=='mismatched take':
            bad['take']['sha256']='0'*64
        elif kind=='invalid sample index':
            bad['instances'][0]['samples']=[[expected['frame_count'],None]]
        else:
            bad['instances'][0]['samples']=[[0,[[1,0],[0,1]]]]
        target=root/'damaged.json'; target.write_text(json.dumps(bad))
        before=importer.snapshot()
        try:
            res=bpy.ops.t6gr.importer('EXEC_DEFAULT', **(args | {'obj_snapshot_path':str(target)}))
            assert res=={'CANCELLED'}
        except RuntimeError as exc:
            assert 'Error:' in str(exc)
        assert importer.snapshot() == before, kind
        print('PASS',kind,'rolled back cleanly')
print('PASS exact add-on ZIP import, editable tracks, shared meshes, step poses/visibility and save/reopen at 29.97 fps with a scene offset.')
