"""Optional renderer and sound-call samples sharing the T6GR frame clock."""
from collections import defaultdict
import math
from pathlib import Path


def validate(events, frame_count):
    def integer(value, low=0, high=0xffffffff):
        return type(value) is int and low <= value <= high

    def number(value):
        return type(value) in (int, float) and math.isfinite(value) and abs(value) <= 3.4028235e38

    def vector(value):
        return isinstance(value, list) and len(value) == 3 and all(map(number, value))

    if not isinstance(events, list):
        raise ValueError('Invalid T6GR engine event list')
    for row in events:
        frame, event = row['frame'], row['event']
        if not integer(frame, 0, frame_count - 1) or not isinstance(event, dict):
            raise ValueError('Invalid T6GR engine event frame')
        kind = event.get('kind')
        if kind == 'iris_effect':
            name = event.get('name')
            scale = event.get('scale')
            if (not isinstance(name, str) or not 0 < len(name) <= 256 or
                    not number(scale) or scale <= 0 or
                    not all(vector(event.get(key)) for key in ('origin', 'forward', 'up'))):
                raise ValueError('Invalid recorded Iris effect')
            continue
        if kind not in ('player_tracer', 'sound', 'brush_pose', 'brush_hidden'):
            continue  # Future optional categories can pass through to the report.
        if not integer(event['entity'], -0x80000000, 0x7fffffff):
            raise ValueError('Invalid T6GR engine entity')
        if kind == 'player_tracer' and (not integer(event['weapon']) or
                                        not all(vector(event[key]) for key in ('start', 'end'))):
            raise ValueError('Invalid recorded player tracer')
        if kind == 'sound' and (not integer(event['alias_hash'], 1) or not number(event['volume']) or
                                ('origin' in event and not vector(event['origin']))):
            raise ValueError('Invalid engine sound event')
        if kind == 'brush_pose' and not all(vector(event[key]) for key in ('origin', 'angles')):
            raise ValueError('Invalid moving brush pose')


def import_effect_points(collection, parent, rows, world_scale, frame_offset, step):
    import bpy
    from mathutils import Vector

    samples = defaultdict(list)
    for row in rows:
        if row['event'].get('kind') == 'iris_effect':
            samples[row['frame']].append(row['event'])
    if not samples:
        return 0

    points = bpy.data.collections.new('Iris Effect Points')
    collection.children.link(points)
    for sample, events in sorted(samples.items()):
        vertices, edges = [], []
        for event in events:
            origin = Vector(event['origin']) * world_scale
            size = 6.0 * world_scale * min(event['scale'], 6.0)
            start = len(vertices)
            vertices.extend((origin, origin + Vector(event['forward']).normalized() * size,
                             origin + Vector(event['up']).normalized() * size * 0.5))
            edges.extend(((start, start + 1), (start, start + 2)))
        name = f'Iris Effects | Sample {sample}'
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata(vertices, edges, [])
        mesh.update()
        guide = bpy.data.objects.new(name, mesh)
        guide.parent = parent
        guide.hide_render = True
        guide['t6gr_effects'] = '\n'.join(event['name'] for event in events)
        points.objects.link(guide)
        frame = frame_offset + sample * step
        for time, hidden in ((frame - step, True), (frame, False), (frame + step, True)):
            guide.hide_viewport = hidden
            guide.keyframe_insert(data_path='hide_viewport', frame=time)
    return sum(map(len, samples.values()))


def import_brush_poses(collection, parent, filepath, rows, world_scale, frame_offset, step):
    import bpy
    from mathutils import Euler, Matrix
    from .external_props import load_geometry
    from .importer import bind, curves

    entities = defaultdict(dict)
    for row in rows:
        event = row['event']
        if event.get('kind') in ('brush_pose', 'brush_hidden'):
            entities[event['entity']][row['frame']] = event
    if not entities:
        return []

    brushes = bpy.data.collections.new('T6GR Moving Brush Transforms')
    collection.children.link(brushes)
    asset_folder = Path(filepath).parent / 'T6GR Brushes'
    result = []
    for entity, samples in sorted(entities.items()):
        obj = bpy.data.objects.new(f'BSP Brush | Entity {entity}', None)
        brushes.objects.link(obj)
        obj.parent = parent
        obj.empty_display_type = 'ARROWS'
        obj.rotation_mode = 'QUATERNION'
        obj['t6gr_brush_entity'] = entity
        times, locations, rotations = [], [], []
        action = bind(obj, obj.name + ' | Recorded')
        visibility_times, visibility = [frame_offset - step], [(True,)]
        for sample, event in sorted(samples.items()):
            frame = frame_offset + sample * step
            hidden = event['kind'] == 'brush_hidden'
            if visibility[-1][0] != hidden:
                visibility_times.append(frame)
                visibility.append((hidden,))
            if hidden:
                continue
            yaw_pitch_roll = event['angles']
            rotation = Euler(tuple(math.radians(yaw_pitch_roll[i]) for i in (2, 0, 1)), 'XYZ').to_quaternion()
            if rotations and sum(a * b for a, b in zip(rotations[-1], rotation)) < 0.0:
                rotation.negate()
            times.append(frame)
            locations.append(tuple(v * world_scale for v in event['origin']))
            rotations.append(tuple(rotation))
        if times:
            curves(obj, action, 'location', times, locations, constant=True)
            curves(obj, action, 'rotation_quaternion', times, rotations, constant=True)
        curves(obj, action, 'hide_viewport', visibility_times, visibility, constant=True)
        asset = asset_folder / f'{entity}.obj'
        report = {'entity': entity, 'object': obj.name, 'pose_keys': len(times), 'mesh': None}
        if asset.is_file():
            mesh = load_geometry(asset, world_scale)
            for source in list(mesh.users_collection):
                source.objects.unlink(mesh)
            brushes.objects.link(mesh)
            mesh.parent = obj
            mesh.matrix_basis = Matrix.Identity(4)
            mesh['t6gr_brush_entity'] = entity
            mesh_action = bind(mesh, mesh.name + ' | Brush visibility')
            for channel in ('hide_viewport', 'hide_render'):
                curves(mesh, mesh_action, channel, visibility_times, visibility, constant=True)
            report['mesh'] = mesh.name
        result.append(report)
    return result


def link_audio(scene, filepath, rows, frame_offset, step, created):
    folder = Path(filepath).parent / 'T6GR Audio'
    episode = [row for row in rows if row['event'].get('kind') == 'sound']
    if not episode:
        return None
    result = {'linked': [], 'missing_aliases': [], 'unlinked': []}
    missing = set()
    track_ends = {}
    editor = scene.sequence_editor
    occupied = {strip.channel for strip in editor.strips} if editor else set()
    channels = [channel for channel in range(1, 129) if channel not in occupied]
    for row in episode:
        event = row['event']
        alias = f"{event['alias_hash']:08x}"
        sound = folder / f'{alias}.wav'
        if not sound.is_file():
            missing.add(alias)
            continue
        frame = math.floor(frame_offset + row['frame'] * step + 0.5)
        channel = next((channel for channel in channels if track_ends.get(channel, -math.inf) <= frame), None)
        if channel is None:
            result['unlinked'].append({'alias': alias, 'frame': frame, 'reason': 'No free audio channel'})
            continue
        if editor is None:
            editor = scene.sequence_editor_create()
        try:
            strip = editor.strips.new_sound(f'T6GR | {alias}', str(sound), channel, frame)
        except RuntimeError as error:
            result['unlinked'].append({'alias': alias, 'frame': frame, 'reason': str(error)})
            continue
        created.append(strip)
        strip.volume = max(0.0, min(4.0, event['volume']))
        track_ends[channel] = strip.frame_final_end
        result['linked'].append({'alias': alias, 'frame': frame, 'strip': strip.name})
    result['missing_aliases'] = sorted(missing)
    return result
