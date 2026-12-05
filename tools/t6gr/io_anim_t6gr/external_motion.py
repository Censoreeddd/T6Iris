"""Place Iris's evaluated OBJ motion on the exact samples of its companion T6GR take."""
from dataclasses import dataclass
import hashlib
import math

import bpy
from mathutils import Matrix

from .external_props import apply_materials, create_instance, placement_reference


@dataclass
class PropMotion:
    path: object
    digest: str
    first_tick: int
    last_tick: int
    placements: list


def uint(value):
    return type(value) is int and 0 <= value <= 0xffffffff


def pose_matrix(rows, name):
    if (not isinstance(rows, list) or len(rows) != 4
            or any(not isinstance(row, list) or len(row) != 4 for row in rows)
            or any(type(value) not in (int, float) or abs(value) > 3.4e38 or not math.isfinite(value)
                   for row in rows for value in row)
            or rows[3] != [0, 0, 0, 1]):
        raise ValueError(f'Invalid motion transform for {name}.')
    return Matrix(rows)


def read_motion(data, path, recording):
    take = data.get('take')
    if (type(data.get('version')) is not int or data['version'] != 1
            or not isinstance(take, dict) or not isinstance(data.get('instances'), list)):
        raise ValueError('Unsupported Iris OBJ motion file.')
    if recording is None or recording.version != 0x101:
        raise ValueError('Iris OBJ motion requires its matching T6GR 0x101 recording.')
    digest = take.get('sha256')
    if (type(take.get('fps')) is not int or take['fps'] != recording.fps
            or type(take.get('frame_count')) is not int or take['frame_count'] != recording.frame_count
            or not isinstance(digest, str) or len(digest) != 64
            or digest != hashlib.sha256(recording.data).hexdigest()):
        raise ValueError('This OBJ motion belongs to a different recording. Choose the T6GR used for its export.')
    span = data.get('range')
    if (not isinstance(span, dict) or not uint(span.get('start_tick')) or not uint(span.get('end_tick'))
            or span['start_tick'] > span['end_tick']):
        raise ValueError('Invalid B/N range in the Iris OBJ motion file.')

    seen = set()
    placements = []
    for instance in data['instances']:
        if not isinstance(instance, dict):
            raise ValueError('Invalid OBJ motion instance.')
        identifier, name, asset, tints, textures = placement_reference(instance, path, seen)
        samples = instance.get('samples')
        if not isinstance(samples, list) or len(samples) > recording.frame_count:
            raise ValueError(f'Invalid OBJ motion sample count for {name}.')
        previous = -1
        for change in samples:
            if (not isinstance(change, list) or len(change) != 2 or not uint(change[0])
                    or not previous < change[0] < recording.frame_count):
                raise ValueError(f'Invalid or unordered OBJ sample for {name}.')
            previous = change[0]
        placements.append((identifier, name, asset, tints, textures, samples))
    return PropMotion(path, digest, span['start_tick'], span['end_tick'], placements)


def animate_object(obj, samples, frame_count, offset, step, world_scale):
    from .importer import bind, curves
    action = bind(obj, obj.name + ' | Iris OBJ motion')
    obj.rotation_mode = 'QUATERNION'
    # Both ends need explicit hidden keys so the object does not leak into adjoining takes.
    visibility_times = [offset - step]
    hidden_values = [True]
    times, locations, rotations, scales = [], [], [], []
    previous_rotation = None
    for index, rows in samples:
        when = offset + index * step
        hidden = rows is None
        if hidden != hidden_values[-1]:
            visibility_times.append(when)
            hidden_values.append(hidden)
        if hidden:
            continue
        matrix = pose_matrix(rows, obj.name)
        location, rotation, scale = matrix.decompose()
        if previous_rotation is not None:
            rotation.make_compatible(previous_rotation)
        previous_rotation = rotation
        times.append(when)
        locations.append(tuple(location * world_scale))
        rotations.append(tuple(rotation))
        scales.append(tuple(scale))
    if not hidden_values[-1]:
        visibility_times.append(offset + frame_count * step)
        hidden_values.append(True)
    for channel in ('hide_viewport', 'hide_render'):
        curves(obj, action, channel, visibility_times, hidden_values, constant=True)
    if times:
        # Exact per-sample poses preserve pauses, rewinds, cuts and timeline-rate changes.
        for channel, values in (('location', locations), ('rotation_quaternion', rotations), ('scale', scales)):
            curves(obj, action, channel, times, values, constant=True)


def import_motion(motion, take_collection, master, world_scale, recording, frame_offset, step):
    collection = bpy.data.collections.new('OBJ motion')
    take_collection.children.link(collection)
    collection['iris_source'] = str(motion.path)
    collection['iris_take_sha256'] = motion.digest
    collection['iris_range_start'] = motion.first_tick
    collection['iris_range_end'] = motion.last_tick
    templates = {}
    change_count = 0
    for identifier, name, asset, tints, textures, samples in motion.placements:
        obj = create_instance(templates, collection, master, identifier, name, asset, world_scale)
        apply_materials(obj, tints, textures)
        animate_object(obj, samples, recording.frame_count, frame_offset, step, world_scale)
        change_count += len(samples)
    return {'mode': 'sampled_motion', 'instances': len(motion.placements), 'assets': len(templates),
            'changes': change_count, 'range_start': motion.first_tick, 'range_end': motion.last_tick,
            'take_sha256': motion.digest, 'collection': collection.name, 'source': str(motion.path)}
