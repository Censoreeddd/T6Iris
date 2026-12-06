import importlib
import json
import math
import os
import struct
import time
import bpy
import numpy as np
from mathutils import Matrix, Vector, Euler
from .reader import Recording, CATEGORIES, paths_from_matches
from .camera_clock import retime_cameras, fill_stalls
from .viewmodel_lock import locked_rows
from .take_contents import collect
from .rig_display import configure_rig_display

# Remove owners before their dependencies so a camera's lens action and a material's image can be released.
DATA_TYPES = ('objects', 'collections', 'meshes', 'curves', 'armatures', 'cameras',
              'materials', 'node_groups', 'images', 'actions', 'texts')

def snapshot():
    return {name: set(getattr(bpy.data, name)) for name in DATA_TYPES}

def rollback(before):
    if bpy.context.object and bpy.context.object.mode != 'OBJECT':
        bpy.ops.object.mode_set(mode='OBJECT')
    for name in DATA_TYPES:
        data = getattr(bpy.data, name)
        for item in set(data) - before[name]:
            if name in ('objects', 'collections'):
                data.remove(item, do_unlink=True)
            elif item.users == 0 or item.use_fake_user and item.users == 1:
                data.remove(item)

def bind(owner, name):
    owner.animation_data_create()
    action = bpy.data.actions.new(name)
    slot = action.slots.new(id_type=owner.id_type, name=owner.name)
    owner.animation_data.action = action
    owner.animation_data.action_slot = slot
    action.use_fake_user = True
    return action

def curve_clock(action, times, constant=False):
    compact = bool(action.get('t6gr_compact_pending'))
    if compact:
        source_times = ((np.asarray(times, dtype=np.float64) - action['t6gr_frame_offset'])
                        / action['t6gr_scene_step'] + 1)
        rounded = np.rint(source_times)
        if not np.allclose(source_times, rounded, rtol=0, atol=0.0005):
            raise ValueError('Compact T6GR curve is off the integer source clock: '+action.name)
        times = rounded
    coords = np.empty((len(times), 2), dtype=np.float32)
    coords[:, 0] = times
    prop = bpy.types.Keyframe.bl_rna.properties['interpolation']
    value = prop.enum_items['CONSTANT' if constant else 'LINEAR'].value
    interpolation = np.full(len(times), value, dtype=np.int32)
    sample_range = None
    if compact and not constant:
        first = max(1, int(coords[0, 0]))
        last = max(first, min(int(action['t6gr_source_frames']), int(coords[-1, 0])))
        sample_range = first, last
    dense_samples = (sample_range is not None and sample_range[1] - sample_range[0] + 1 == len(times)
                     and np.all(np.diff(times) == 1))
    return coords, interpolation, sample_range, dense_samples


def curves(owner, action, path, times, values, constant=False, *, clock=None):
    coords, interpolation, sample_range, dense_samples = clock or curve_clock(action, times, constant)
    flat_coords = coords.ravel()
    values = np.asarray(values)
    if values.ndim == 1:
        values = values[:, None]
    for axis in range(values.shape[1]):
        curve = action.fcurve_ensure_for_datablock(owner, path, index=axis)
        coords[:, 1] = values[:, axis]
        if dense_samples:
            # Blender allocates sample storage through convert_to_samples.
            # One seed suffices when every output sample is explicitly known.
            curve.keyframe_points.add(1)
            curve.keyframe_points[0].co = coords[0]
        else:
            curve.keyframe_points.add(len(coords))
            curve.keyframe_points.foreach_set('co', flat_coords)
            curve.keyframe_points.foreach_set('interpolation', interpolation)
            curve.update()
        if sample_range is not None:
            # Compact each curve immediately, rather than retaining millions
            # of heavyweight editable keyframes until the import finishes.
            first, last = sample_range
            # Python RNA convert_to_samples has an exclusive end parameter.
            curve.convert_to_samples(start=first, end=last+1)
            if (len(curve.sampled_points) != last-first+1
                    or curve.sampled_points[0].co.x != first
                    or curve.sampled_points[-1].co.x != last):
                raise RuntimeError('Sampled T6GR endpoint/count mismatch: '+path)
            if dense_samples:
                curve.sampled_points.foreach_set('co', flat_coords)

_BONE_ROW = struct.Struct('<h12f')
_LOCAL_POSE = struct.Struct('=10f')


def sample_rig(recording, key, layout, translation_factor, buffer):
    """Write every source pose in bone-major order, including poses across gaps."""
    prior_ids = None
    prior_rows = None
    previous = [None] * len(layout)
    frame_count = len(recording.tracks[key]['frames'])
    convert_pose = [bone.bone.convert_local_to_pose for _, _, _, bone, _ in layout]
    for frame, rows in enumerate(locked_rows(recording, key)):
        row_bytes = rows.tobytes()
        if row_bytes == prior_rows:
            # The pose and its quaternion signs are unchanged. Still write a
            # sample at this frame so the action keeps the capture's timing.
            for index in range(len(layout)):
                target = (index * frame_count + frame) * _LOCAL_POSE.size
                buffer[target:target + _LOCAL_POSE.size] = buffer[target - _LOCAL_POSE.size:target]
            if (frame + 1) % 20 == 0:
                yield frame + 1
            continue
        prior_rows = row_bytes
        ids = rows['id'].tobytes()
        if ids != prior_ids:
            # A capture may omit, reorder, or alias bone names on any frame.
            by_name = {recording.bones[i]: n for n, i in enumerate(rows['id'].tolist())}
            row_indices = [by_name.get(name) for name, *_ in layout]
            prior_ids = ids
        poses = list(_BONE_ROW.iter_unpack(rows))
        desired = []
        for index, ((_, _, rest, _, parent), row_index) in enumerate(zip(layout, row_indices)):
            if row_index is not None:
                _, x, y, z, xx, xy, xz, yx, yy, yz, zx, zy, zz = poses[row_index]
                # Both factors are binary32. Matrix rounds their product to
                # the same binary32 value as mathutils vector multiplication.
                matrix = Matrix(((xx, yx, zx, x * translation_factor),
                                 (xy, yy, zy, y * translation_factor),
                                 (xz, yz, zz, z * translation_factor), (0, 0, 0, 1)))
            elif parent is not None:
                parent_index, _, parent_inverse = parent
                matrix = desired[parent_index] @ parent_inverse @ rest
            else:
                matrix = rest
            desired.append(matrix)
            if parent is None:
                basis = convert_pose[index](matrix=matrix, matrix_local=rest, invert=True)
            else:
                parent_index, parent_rest, _ = parent
                basis = convert_pose[index](matrix=matrix, matrix_local=rest,
                                            parent_matrix=desired[parent_index],
                                            parent_matrix_local=parent_rest, invert=True)
            loc, quat, scale = basis.decompose()
            last_rotation = previous[index]
            if last_rotation is not None and last_rotation.dot(quat) < 0:
                quat.negate()
            previous[index] = quat
            _LOCAL_POSE.pack_into(buffer, (index * frame_count + frame) * _LOCAL_POSE.size,
                                  *loc, *quat, *scale)
        if (frame + 1) % 20 == 0:
            yield frame + 1


def pose_layout(root):
    """Cache immutable rest transforms and RNA references before sampling."""
    if root.type != 'ARMATURE':
        return []
    ordered = sorted(root.pose.bones, key=lambda bone: len(bone.parent_recursive))
    indexes = {bone.name: index for index, bone in enumerate(ordered)}
    rest = [bone.bone.matrix_local.copy() for bone in ordered]
    inverse = [matrix.inverted() for matrix in rest]
    layout = []
    for index, bone in enumerate(ordered):
        bone.rotation_mode = 'QUATERNION'
        parent = indexes[bone.parent.name] if bone.parent else None
        parent_info = (parent, rest[parent], inverse[parent]) if parent is not None else None
        layout.append((bone.name, bone.path_from_id(), rest[index], bone, parent_info))
    return layout

def source_resolution(path):
    folder = os.path.join(os.path.dirname(os.path.dirname(path)), 'STREAMS', os.path.splitext(os.path.basename(path))[0], 'Default')
    if os.path.isdir(folder):
        for file in os.scandir(folder):
            if file.name.lower().endswith('.png'):
                with open(file.path, 'rb') as f:
                    header = f.read(24)
                if header[:8] == b'\x89PNG\r\n\x1a\n':
                    return struct.unpack('>II', header[16:24])
    return None


def model_bone_names(sm, path):
    # SEModel places every bone name before the transforms and mesh payload.
    # The SEModel import API validates the full file when it creates the rig.
    with open(path, 'rb') as stream:
        sm.Info(stream)
        header = sm.Header(stream)
        if header.dataPresenceFlags & sm.SEMODEL_PRESENCE_FLAGS.SEMODEL_PRESENCE_BONE:
            return {sm.Bone(stream).name for _ in range(header.boneCount)}
        if not header.boneCount:
            return set()
    return {bone.name for bone in sm.Model(path).bones}

def import_recording(context, filepath, roots, *, progress=None, **options):
    """Synchronous API; closing its step iterator also rolls back a cancelled UI import."""
    steps = import_steps(context, filepath, roots, **options)
    try:
        while True:
            try:
                value = next(steps)
            except StopIteration as done:
                return done.value
            if progress:
                progress(value)
    finally:
        steps.close()


def inspect_take(filepath, roots, names_only=False):
    recording = Recording(filepath)
    contents, _, _ = collect(recording, roots)
    suffix = '.txt' if names_only else '.json'
    text = bpy.data.texts.new('T6GR models - ' + os.path.basename(filepath) + suffix)
    try:
        if names_only:
            names = dict.fromkeys(row['model'] for row in contents['models'] if row['status'] != 'unused')
            text.write(''.join(name + '\n' for name in names))
        else:
            text.write(json.dumps({'source': recording.path, 'take': contents}, indent=2))
        text.use_fake_user = True
    except BaseException:
        bpy.data.texts.remove(text)
        raise
    return text, contents


def semodel_api(context, bo2_camo):
    if 'io_model_semodel_blender_28' not in context.preferences.addons:
        raise RuntimeError('Enable SEModel Support 0.2.0 or newer before importing T6GR models')
    api = importlib.import_module('io_model_semodel_blender_28.api')
    if api.API_VERSION[0] != 1 or api.API_VERSION < (1, 1):
        raise RuntimeError('Update SEModel Support to 0.2.0 or newer for COD Shader support')
    if bo2_camo != 'NONE' and api.API_VERSION < (1, 2):
        raise RuntimeError('Update SEModel Support for optional BO2 camo overrides')
    return api, importlib.import_module('io_model_semodel_blender_28.semodel')


def import_steps(context, filepath, roots, *, preset='BO2_C2M', world_scale=0.0254,
                     model_units='CM', material_type='AUTO', texture_folder='',
                     frame_offset=0, timing='AUTO', camera_active=True, bo2_camo='NONE',
                     motion_storage='EDITABLE', categories=None, cue_sheet_path='', obj_snapshot_path='',
                     pov_reference_path='', scene_effects=None, fx_texture_root='',
                     retime_camera=True):
    started = time.perf_counter()
    if bo2_camo not in ('NONE', 'AFTERLIFE'):
        raise ValueError('Unknown BO2 camo override: ' + str(bo2_camo))
    if preset == 'BO2_C2M':
        world_scale, model_units = 0.0254, 'CM'
    unit_scale = {'RAW':1.0, 'CM':0.01, 'INCH':0.0254, 'M':1.0}[model_units]
    if not math.isfinite(world_scale) or world_scale <= 0:
        raise ValueError('World scale must be finite and positive')
    recording = Recording(filepath)
    if scene_effects is None:
        scene_effects = categories is None or bool(categories)
    pov_start = None
    if pov_reference_path:
        from .iris_timeline import match_pov
        pov_start = match_pov(Recording(pov_reference_path), recording)
    prop_snapshot = None
    if obj_snapshot_path:
        from .external_props import read_snapshot
        prop_snapshot = read_snapshot(obj_snapshot_path, recording)
    sheet = None
    if cue_sheet_path:
        if not recording.timeline:
            raise ValueError('The selected Iris cue sheet needs a T6GR 0x101 take with its recorded actor clock')
        from .cue_markers import read_sheet
        sheet = read_sheet(cue_sheet_path)
    from .workbench_camera import load_camera_track
    workbench_track = load_camera_track(filepath, recording.frame_count, recording.fps)
    from .workbench_visibility import load_visibility, animate_hidden_parts, animate_pov_visibility
    visibility_track = load_visibility(filepath, recording.frame_count, recording.fps)
    retimed = 0
    frame_ticks = (recording.timeline or {}).get('frame_ticks')
    recording.recorded_cameras = recording.cameras
    recording.shown_cameras = None
    if workbench_track:
        recording.cameras = np.asarray([row['camera'] for row in workbench_track], dtype=np.float64)
    elif retime_camera:
        # The game's clock repeats and skips ticks on a loaded machine, and the camera follows it while
        # everything else moves evenly: the view lurches against the gun. Show each camera at a smooth time.
        if frame_ticks is not None and len(frame_ticks) == recording.frame_count:
            recording.cameras, moved = retime_cameras(recording.cameras, frame_ticks, recording.fps)
        else:
            recording.cameras, moved = fill_stalls(recording.cameras)
        retimed = int(moved.sum())
        # The first-person gun and hands follow the camera shown, not the one recorded (viewmodel_lock).
        recording.shown_cameras = recording.cameras
    contents, tracks, matches = collect(recording, roots, categories)
    paths = paths_from_matches(recording.models, matches)
    bone_sets = {}
    if tracks:
        api, sm = semodel_api(context, bo2_camo)
        bone_sets = {mid: model_bone_names(sm, path) for mid, path in paths.items()}
    for key, track in tracks.items():
        missing = {recording.bones[i] for i in track['bones']} - bone_sets[key[2]]
        if missing:
            raise ValueError('SEModel bone mismatch in %s: %s' % (recording.models[key[2]], ', '.join(sorted(missing))))
    scene = context.scene
    renderer = ('OCTANE' if scene.render.engine == 'octane' else 'BLENDER') if material_type == 'AUTO' else material_type
    if bo2_camo != 'NONE' and renderer != 'OCTANE':
        raise ValueError('The BO2 Afterlife override requires Octane materials')
    if tracks and renderer == 'OCTANE' and not importlib.import_module('io_model_semodel_blender_28.material_builder').octane_available():
        raise RuntimeError('Octane is unavailable; select Blender materials or enable Octane')
    prior_active, prior_selection = context.view_layer.objects.active, list(context.selected_objects)
    prior_mode = prior_active.mode if prior_active else 'OBJECT'
    prior_timing = (scene.render.fps, scene.render.fps_base, scene.frame_start, scene.frame_end, scene.frame_current, scene.frame_subframe)
    prior_camera = scene.camera
    prior_resolution = (scene.render.resolution_x, scene.render.resolution_y, scene.render.pixel_aspect_x, scene.render.pixel_aspect_y)
    animated = any(o.animation_data and (o.animation_data.action or o.animation_data.nla_tracks) for o in scene.objects)
    animated |= any(o.data and o.data.animation_data and o.data.animation_data.action for o in scene.objects if hasattr(o.data, 'animation_data'))
    before = snapshot()
    created_markers = []
    created_audio = []
    had_sequence_editor = scene.sequence_editor is not None
    iris_actors = {(a['category'], a['entity']): a for a in recording.timeline['actors']} if recording.timeline else {}
    report = {'source':recording.path, 'version':hex(recording.version), 'source_fps':recording.fps,
              'frames':recording.frame_count, 'models':len(paths), 'tracks':len(tracks),
              'categories':[CATEGORIES[c] for c in sorted(recording.categories)], 'issues':[],
              'source_tracks_by_category':contents['tracks_by_category'], 'take_contents':contents,
              'scene_engine':scene.render.engine,
              'world_scale':world_scale, 'model_units':model_units, 'model_root_scale':unit_scale,
              'assets':paths, 'fov_reference':'GAME_4_3'}
    try:
        if prior_active and prior_mode != 'OBJECT':
            bpy.ops.object.mode_set(mode='OBJECT')
        requested_fps = scene.render.fps / scene.render.fps_base
        if timing == 'SOURCE' or timing == 'AUTO' and not animated and requested_fps <= recording.fps:
            scene.render.fps = min(32767, recording.fps)
            scene.render.fps_base = scene.render.fps / recording.fps
        fps = scene.render.fps / scene.render.fps_base
        step = fps / recording.fps
        if pov_start is not None:
            frame_offset += pov_start * step
            report['pov_sync'] = {'reference': pov_reference_path, 'sample_offset': pov_start,
                                  'scene_start': frame_offset}
        if motion_storage not in ('EDITABLE', 'SAMPLED'):
            raise ValueError('Unknown motion storage mode: '+motion_storage)
        compact_owners = []
        def make_action(owner, name, compact=True):
            action = bind(owner, name)
            if motion_storage == 'SAMPLED' and compact:
                action['t6gr_compact_pending'] = True
                action['t6gr_frame_offset'] = frame_offset
                action['t6gr_scene_step'] = step
                action['t6gr_source_frames'] = recording.frame_count
                action['t6gr_source_fps'] = recording.fps
                compact_owners.append(owner)
            return action
        last = frame_offset + (recording.frame_count-1)*step
        # At a lower scene FPS the next whole frame can already be outside
        # the take. Its visibility keys use Blender's single-precision clock.
        absent_from = float(np.float32(frame_offset + recording.frame_count*step))
        end_frame = max(math.floor(frame_offset), min(math.ceil(last), math.ceil(absent_from)-1))
        if not animated:
            scene.frame_start, scene.frame_end = math.floor(frame_offset), end_frame
        else:
            scene.frame_start = min(scene.frame_start, math.floor(frame_offset))
            scene.frame_end = max(scene.frame_end, end_frame)
        collection = bpy.data.collections.new('T6GR | '+os.path.splitext(os.path.basename(filepath))[0])
        scene.collection.children.link(collection)
        master = bpy.data.objects.new(collection.name, None)
        collection.objects.link(master)
        master['t6gr_source'] = recording.path
        master['t6gr_world_scale'] = world_scale
        master['t6gr_source_fps'] = recording.fps
        instances, templates = {}, {}
        translation_factor = (Vector((1.0, 0.0, 0.0)) * (world_scale / unit_scale)).x
        for count, (key, track) in enumerate(tracks.items()):
            mid = key[2]
            if mid not in templates:
                result = api.import_model(context, paths[mid], source_units=model_units,
                                          material_type=renderer, set_octane_engine=False, texture_folder=texture_folder,
                                          specular_alpha='GLOSS' if preset == 'BO2_C2M' else 'AUTO',
                                          **({'bo2_camo': bo2_camo} if bo2_camo != 'NONE' else {}))
                root, meshes = result.root, result.meshes
                if root.type == 'ARMATURE':
                    configure_rig_display(root)
                report['issues'].extend(result.diagnostics.issues)
                # Move only newly imported model collections beneath this take.
                for parent in [scene.collection, *bpy.data.collections]:
                    if result.collection.name in parent.children:
                        parent.children.unlink(result.collection)
                collection.children.link(result.collection)
                templates[mid] = (root, meshes)
            else:
                original, children = templates[mid]
                root = original.copy()
                if root.data: root.data = original.data.copy()
                root.animation_data_clear()
                collection.objects.link(root)
                meshes = []
                for source in children:
                    mesh = source.copy()
                    mesh.animation_data_clear()
                    mesh.parent = root
                    for modifier in mesh.modifiers:
                        if modifier.type == 'ARMATURE': modifier.object = root
                    collection.objects.link(mesh)
                    meshes.append(mesh)
            label = '%s_%d_%s_%d' % (CATEGORIES[key[0]], key[1], recording.models[mid], key[3])
            root.name = label
            root.parent = master
            root['t6gr_track_key'] = json.dumps(key)
            root['t6gr_source'] = recording.path
            root['t6gr_world_scale'] = world_scale
            actor = iris_actors.get(key[:2])
            if actor is not None:
                label = actor['name'] + ' | ' + recording.models[mid]
                root.name = label
                root['t6gr_iris_actor'] = actor['name']
                root['t6gr_iris_actor_id'] = actor['id']
            action = make_action(root, label+' | Recorded')
            action['t6gr_source_fps'] = recording.fps
            action['t6gr_frame_offset'] = frame_offset
            instances[key] = {'root':root, 'meshes':meshes, 'action':action}
            yield 0.15 + 0.15*(count+1)/len(tracks)
        from .rig_visibility import animate_rig_visibility, refresh_visibility
        rig_presence = make_action(master, master.name+' | Rig presence', compact=False) if tracks else None
        total_frames = sum(len(track['frames']) for track in tracks.values())
        completed_frames = 0
        for key, instance in instances.items():
            root, action = instance['root'], instance['action']
            frames = recording.tracks[key]['frames']
            layout = pose_layout(root)
            if layout:
                # Only this rig's temporary transform channels are resident.
                buffer = bytearray(len(layout) * len(frames) * _LOCAL_POSE.size)
                for sampled in sample_rig(recording, key, layout, translation_factor, buffer):
                    yield 0.3 + 0.65 * (completed_frames + sampled) / total_frames
                channels = np.frombuffer(buffer, dtype=np.float32).reshape(len(layout), len(frames), 10)
                times = frame_offset + np.asarray(frames, dtype=np.float64) * step
                clock = curve_clock(action, times)
                for (_, base, _, _, _), values in zip(layout, channels):
                    curves(root, action, base+'.location', times, values[:,:3], clock=clock)
                    curves(root, action, base+'.rotation_quaternion', times, values[:,3:7], clock=clock)
                    if not np.allclose(np.asarray(values[:,7:], dtype=np.float64), 1.0, atol=1e-5):
                        curves(root, action, base+'.scale', times, values[:,7:], clock=clock)
                del values, channels, buffer
            present = set(frames)
            switches = {frame_offset-step:True}
            previous = False
            for frame in range(recording.frame_count+1):
                visible = frame in present
                if visible != previous:
                    switches[frame_offset+frame*step] = not visible
                previous = visible
            # Separate visibility actions on meshes keep geometry hidden in gaps,
            # even when the armature's pose action is switched in the Action Editor.
            visibility_key = (key[0], key[1], recording.models[key[2]], key[3])
            camera_hidden = (visibility_track.camera_hidden.get(visibility_key, {})
                             if visibility_track is not None else {})
            animate_rig_visibility(root, master, rig_presence, key, present, camera_hidden,
                                   recording.frame_count, frame_offset, step, curves)
            for mesh in instance['meshes']:
                # These small keyed actions keep exact scene-clock boundaries;
                # NLA float time remapping can move a visibility edge slightly.
                visibility = make_action(mesh, mesh.name+' | Presence', compact=False)
                visibility_key = (key[0], key[1], recording.models[key[2]], key[3])
                has_pov_visibility = visibility_track is not None and animate_pov_visibility(
                    mesh, master, visibility, present, visibility_track.camera_hidden.get(visibility_key, {}),
                    recording.frame_count, frame_offset, step, curves)
                if not has_pov_visibility:
                    curves(mesh, visibility, 'hide_viewport', list(switches), list(switches.values()), True)
                    curves(mesh, visibility, 'hide_render', list(switches), list(switches.values()), True)
                if visibility_track is not None:
                    animate_hidden_parts(mesh, visibility, visibility_track.get(visibility_key, {}),
                                         recording.frame_count, frame_offset, step, curves)
            completed_frames += len(frames)
            yield 0.3 + 0.65 * completed_frames / total_frames
        data = bpy.data.cameras.new('T6GR POV')
        # Photographer otherwise resets scene grading on every frame for a new
        # camera, even with its per-camera exposure/white-balance controls off.
        # Configure only this new camera; retain values if Photographer is
        # enabled later when the saved recording is opened in another profile.
        from .camera_compat import preserve_grading
        preserve_grading(data, mark=True)
        camera = bpy.data.objects.new('T6GR POV', data)
        collection.objects.link(camera)
        camera.parent = master
        camera.rotation_mode = 'QUATERNION'
        data.sensor_fit = 'HORIZONTAL'
        data.clip_start, data.clip_end = 0.001, 100000*world_scale
        data.dof.use_dof = False
        if hasattr(data, 'octane'):
            # Octane has a separate default aperture even when Blender DOF is
            # disabled. T6GR stores no focus/aperture track, so start sharp.
            data.octane.use_fstop = False
            data.octane.aperture = 0
            data.octane.autofocus = False
        else:
            data['octane'] = {'use_fstop':False, 'aperture':0.0, 'autofocus':False}
        # Preserve exact recorded POV/FOV timing. These small actions remain
        # keyed; actor bone actions supply nearly all compact-motion savings.
        action = make_action(camera, camera.name+' | Recorded', compact=False)
        lens_action = make_action(data, data.name+' | Lens', compact=False)
        times = frame_offset + np.arange(recording.frame_count)*step
        poses, prev = [], None
        for index, row in enumerate(recording.cameras):
            if workbench_track:
                axes = workbench_track[index]['axes']
                # Game: forward/left/up. Blender camera: right/up/back.
                q = Matrix((tuple(-v for v in axes[3:6]), axes[6:9],
                            tuple(-v for v in axes[0:3]))).transposed().to_quaternion()
            else:
                q = Euler(tuple(math.radians(v) for v in (90-row[4], row[6], row[5]-90)), 'XYZ').to_quaternion()
            if prev and prev.dot(q) < 0: q.negate()
            poses.append(tuple(q)); prev = q
        report['camera_retimed_frames'] = retimed
        curves(camera, action, 'location', times, recording.cameras[:,1:4]*world_scale)
        curves(camera, action, 'rotation_quaternion', times, poses)
        resolution = ((workbench_track[0]['width'], workbench_track[0]['height'])
                      if workbench_track else source_resolution(filepath))
        if resolution and camera_active:
            scene.render.resolution_x, scene.render.resolution_y = resolution
            scene.render.pixel_aspect_x = 1
            scene.render.pixel_aspect_y = workbench_track[0]['pixel_ratio'] if workbench_track else 1
        aspect = scene.render.resolution_x*scene.render.pixel_aspect_x/(scene.render.resolution_y*scene.render.pixel_aspect_y)
        if workbench_track:
            tangent = np.asarray([row['tan_half_fov_x'] for row in workbench_track])
        else:
            tangent = np.tan(np.radians(recording.cameras[:,0])/2)
            # Legacy recordings store a 4:3 reference FOV.
            tangent *= aspect/(4/3)
        curves(data, lens_action, 'lens', times, data.sensor_width/(2*tangent))
        if compact_owners:
            from .sampled_motion import finalize_owner
            for owner in compact_owners:
                pending = owner.animation_data.action
                finalize_owner(owner, recording.frame_count+1, frame_offset, step)
                del pending['t6gr_compact_pending']
            report['motion_storage'] = 'SAMPLED_SOURCE_NLA'
        else:
            report['motion_storage'] = 'SEPARATE_EDITABLE_ACTIONS'
        if camera_active: scene.camera = camera
        from .collection_layout import organize_take
        report['collection_layout'] = organize_take(collection, master, camera, instances)
        if prop_snapshot is not None:
            from .external_motion import PropMotion, import_motion
            if isinstance(prop_snapshot, PropMotion):
                report['external_props'] = import_motion(prop_snapshot, collection, master, world_scale,
                                                        recording, frame_offset, step)
            else:
                from .external_props import import_snapshot
                report['external_props'] = import_snapshot(prop_snapshot, collection, master, world_scale)
        if recording.timeline:
            from .iris_timeline import add_markers, add_tracer_guides
            imported_entities = {key[:2] for key in tracks}
            timeline = {**recording.timeline, 'actors': [actor for actor in recording.timeline['actors']
                        if (actor['category'], actor['entity']) in imported_entities]}
            add_markers(scene, timeline, frame_offset, step, created_markers)
            report['iris_timeline'] = {'actors': timeline['actors'], 'markers': len(created_markers)}
            if 'demo_ticks' in timeline:
                report['iris_timeline']['demo_ticks'] = timeline['demo_ticks']
                report['iris_timeline']['pov_clients'] = timeline['pov_clients']
            shots = timeline.get('shots', [])
            if shots:
                report['iris_timeline']['shots'] = shots
                if categories is None or 'player' in categories:
                    add_tracer_guides(collection, master, shots, world_scale, frame_offset, step)
            if engine_events := timeline.get('engine_events'):
                from .engine_events import import_brush_poses, import_effect_points, link_audio
                report['iris_timeline']['engine_events'] = engine_events
                if categories is None or 'player' in categories:
                    player_tracers = [{'frame': row['frame'], 'shot': row['event']} for row in engine_events
                                      if row['event'].get('kind') == 'player_tracer']
                    add_tracer_guides(collection, master, player_tracers, world_scale, frame_offset, step)
                if scene_effects:
                    from .tracer_streaks import draw as draw_tracers
                    if streaks := draw_tracers(collection, master, engine_events, world_scale, frame_offset, step, fps):
                        report['iris_timeline']['tracer_streaks'] = streaks
                    report['iris_timeline']['effect_points'] = import_effect_points(
                        collection, master, engine_events, world_scale, frame_offset, step)
                    report['iris_timeline']['brushes'] = import_brush_poses(
                        collection, master, filepath, engine_events, world_scale, frame_offset, step)
                    if audio := link_audio(scene, filepath, engine_events, frame_offset, step, created_audio):
                        report['iris_timeline']['audio'] = audio
            if sheet is not None:
                from . import cue_markers
                report['iris_cue_sheet'] = cue_markers.add_markers(
                    scene, sheet, recording.timeline, frame_offset, step, created_markers,
                    embedded_markers=timeline['actors'])
        if scene_effects:
            from pathlib import Path
            from .drawn_fx import import_drawn_fx, sprite_file
            take = Path(filepath)
            if sprite_file(take)[0] is not None:
                before_fx = snapshot()
                try:
                    drawn = import_drawn_fx(take, {'recording': recording, 'master': master}, renderer,
                                            frame_offset=frame_offset, step=step, parent_collection=collection,
                                            texture_root=fx_texture_root or None)
                    if drawn is not None:
                        report['drawn_fx'] = drawn
                        if drawn['skipped'] or drawn['untextured_quads']:
                            report['issues'].append('Some sprite quads were skipped or could not be matched to textures.')
                except (OSError, ValueError, RuntimeError, TypeError, KeyError) as error:
                    rollback(before_fx)
                    report['issues'].append(f'Drawn FX could not be imported: {error}')
        report.update(status='partial' if report['issues'] else 'success', scene_fps=fps,
                      resolution=resolution, collection=collection.name, camera=camera.name,
                      seconds=round(time.perf_counter()-started, 3))
        text = bpy.data.texts.new('T6GR Import Report.json')
        text.write(json.dumps(report, indent=2))
        master['t6gr_report'] = text.name
        refresh_visibility(context.view_layer, master,
                           (obj for item in instances.values() for obj in (item['root'], *item['meshes'])))
        scene.frame_set(math.floor(frame_offset))
        context.view_layer.update()
        return {'report':report, 'recording':recording, 'instances':instances, 'master':master, 'camera':camera}
    except BaseException:
        if scene.sequence_editor:
            if not had_sequence_editor:
                scene.sequence_editor_clear()
            else:
                for strip in reversed(created_audio):
                    scene.sequence_editor.strips.remove(strip)
        for marker in created_markers:
            scene.timeline_markers.remove(marker)
        rollback(before)
        scene.render.fps, scene.render.fps_base, scene.frame_start, scene.frame_end = prior_timing[:4]
        scene.camera = prior_camera
        scene.render.resolution_x, scene.render.resolution_y, scene.render.pixel_aspect_x, scene.render.pixel_aspect_y = prior_resolution
        scene.frame_set(prior_timing[4], subframe=prior_timing[5])
        raise
    finally:
        for obj in context.selected_objects: obj.select_set(False)
        for obj in prior_selection:
            if obj.name in context.view_layer.objects: obj.select_set(True)
        context.view_layer.objects.active = prior_active
        if prior_active and prior_mode != 'OBJECT':
            bpy.ops.object.mode_set(mode=prior_mode)
