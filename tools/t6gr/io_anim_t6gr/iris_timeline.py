"""Iris-authored cues on the actual actor clock sampled during capture."""
from bisect import bisect_left, bisect_right
import json
import math


def read_timeline(payload, frame_count, tracks):
    def uint(value):
        return type(value) is int and 0 <= value <= 0xffffffff

    def named(row):
        name = row['name']
        if not isinstance(name, str) or '\0' in name or not name:
            raise ValueError('Invalid Iris timeline name')
        name.encode('utf-8')  # Reject unpaired surrogates before passing names to Blender.
        return uint(row['id'])

    try:
        data = json.loads(payload.decode('utf-8'))
        ticks = data['frame_ticks']
        if (type(data['schema']) is not int or data['schema'] != 1
                or not isinstance(ticks, list) or len(ticks) != frame_count
                or not all(map(uint, ticks)) or not isinstance(data['actors'], list)):
            raise ValueError('Invalid Iris timeline header or frame clock')
        if 'demo_ticks' in data or 'pov_clients' in data:
            for key, low, high in (('demo_ticks', 0, 0xffffffff), ('pov_clients', -1, 17)):
                values = data[key]
                if (not isinstance(values, list) or len(values) != frame_count
                        or not all(type(value) is int and low <= value <= high for value in values)):
                    raise ValueError(f'Invalid Iris {key}')
        pairs = {(key[0], key[1]) for key in tracks}
        used_ids, used_entities = set(), set()
        for actor in data['actors']:
            category, entity = actor['category'], actor['entity']
            pair = (category, entity)
            if (not named(actor) or type(category) is not int or category not in (0, 2)
                    or type(entity) is not int or pair not in pairs
                    or pair in used_entities or actor['id'] in used_ids):
                raise ValueError('Invalid or duplicate Iris actor binding')
            used_ids.add(actor['id'])
            used_entities.add(pair)
            if not actor['name'].strip():
                actor['name'] = f"Actor {actor['id']}"
            if not isinstance(actor['clips'], list) or not isinstance(actor['events'], list):
                raise ValueError('Invalid Iris actor cue list')
            for clip in actor['clips']:
                if (not named(clip) or clip['lane'] not in ('body', 'face')
                        or not uint(clip['start']) or type(clip['end']) is not int
                        or not 0 < clip['end'] - clip['start'] <= 0xffffffff
                        or type(clip['loop']) is not bool):
                    raise ValueError('Invalid Iris clip')
            for event in actor['events']:
                if not named(event) or not uint(event['tick']):
                    raise ValueError('Invalid Iris event')
        shots = data.get('shots', [])
        if not isinstance(shots, list):
            raise ValueError('Invalid Iris shot list')
        for sample in shots:
            index, shot = sample['frame'], sample['shot']
            if (type(index) is not int or not 0 <= index < frame_count
                    or not all(uint(shot[name]) for name in ('actor_id', 'event_id', 'shot_index', 'tick'))
                    or shot['tick'] > ticks[index] or shot['hit'] not in ('actor', 'surface', 'none')
                    or (shot['hit'] == 'surface' and not uint(shot.get('surface')))
                    or ('sound_alias' in shot and not isinstance(shot['sound_alias'], str))):
                raise ValueError('Invalid Iris shot event')
            for name in ('start', 'end'):
                point = shot[name]
                if (not isinstance(point, list) or len(point) != 3
                        or not all(type(value) in (int, float) and math.isfinite(value)
                                   and abs(value) <= 3.4028235e38 for value in point)):
                    raise ValueError('Invalid Iris tracer endpoint')
        if 'engine_events' in data:
            from .engine_events import validate
            validate(data['engine_events'], frame_count)
        return data
    except (KeyError, TypeError, UnicodeError, RecursionError, OverflowError) as exc:
        raise ValueError('Malformed embedded Iris timeline') from exc


def playback_runs(ticks):
    """A rewind starts a new traversal. Paused/slow-motion samples stay in the same run."""
    first = 0
    for i in range(1, len(ticks)):
        if ticks[i] < ticks[i-1]:
            yield first, i
            first = i
    yield first, len(ticks)


def match_pov(reference, take):
    """Return the first source sample of take on the explicitly chosen reference."""
    if reference.fps != take.fps:
        raise ValueError('POV takes must use the same capture FPS')
    rows = []
    for recording in (reference, take):
        timeline = recording.timeline or {}
        ticks = timeline.get('demo_ticks')
        clients = timeline.get('pov_clients')
        if not ticks or not clients or clients[0] < 0 or any(pov != clients[0] for pov in clients):
            raise ValueError('POV sync needs takes recorded from a single first-person player')
        if ticks[0] >= ticks[-1] or any(a > b for a, b in zip(ticks, ticks[1:])):
            raise ValueError('POV sync needs continuous demo playback without rewinds')
        rows.append(ticks)
    reference_ticks, take_ticks = rows
    # The first increase fixes a unique offset even if the takes start with repeated ticks.
    first_tick = take_ticks[0]
    start = bisect_right(reference_ticks, first_tick) - bisect_right(take_ticks, first_tick)
    stop = start + len(take_ticks)
    if start < 0 or stop > len(reference_ticks) or reference_ticks[start:stop] != take_ticks:
        raise ValueError('POV clocks need one exact contiguous match to synchronize')
    return start


def cues(actor, ticks, runs):
    # A tick lands on the first captured pose that has reached it, including
    # repeated ticks. End frames are exclusive, like a strip's right edge.
    for first, stop in runs:
        for clip in actor['clips']:
            start = bisect_left(ticks, clip['start'], first, stop)
            end = bisect_left(ticks, clip['end'], start, stop)
            if start < end:
                label = ('Face ' if clip['lane'] == 'face' else '') + clip['name']
                yield label, start
                yield label + ' (end)', end
        for event in actor['events']:
            if ticks[first] <= event['tick'] <= ticks[stop-1]:
                yield event['name'], bisect_left(ticks, event['tick'], first, stop)


def add_markers(scene, timeline, frame_offset, step, created):
    ticks = timeline['frame_ticks']
    runs = list(playback_runs(ticks))
    for actor in timeline['actors']:
        for label, sample in cues(actor, ticks, runs):
            exact_frame = frame_offset + sample * step
            # Blender's scene markers have integer frame positions.
            marker = scene.timeline_markers.new(f"{actor['name']} | {label}",
                                                frame=math.floor(exact_frame + 0.5))
            created.append(marker)
            marker.select = False


def add_tracer_guides(collection, parent, shots, world_scale, frame_offset, step):
    import bpy

    if not shots:
        return
    guides = bpy.data.collections.new('Iris Tracer Guides')
    collection.children.link(guides)
    by_sample = {}
    for sample in shots:
        by_sample.setdefault(sample['frame'], []).append(sample['shot'])

    for sample, events in by_sample.items():
        frame = frame_offset + sample * step
        name = f'Iris Tracers | Sample {sample}'
        vertices = [tuple(value * world_scale for value in shot[point])
                    for shot in events for point in ('start', 'end')]
        mesh = bpy.data.meshes.new(name)
        mesh.from_pydata(vertices, [(i, i + 1) for i in range(0, len(vertices), 2)], [])
        mesh.update()
        guide = bpy.data.objects.new(name, mesh)
        guides.objects.link(guide)
        guide.parent = parent
        guide.hide_render = True
        for time, hidden in ((frame - step, True), (frame, False), (frame + step, True)):
            guide.hide_viewport = hidden
            guide.keyframe_insert(data_path='hide_viewport', frame=time)
