"""Map Iris Record-tab actor cues to the sampled actor clock in a T6GR take."""
from bisect import bisect_left, bisect_right
import json
import math

from .iris_timeline import playback_runs


def read_sheet(path):
    with open(path, encoding='utf-8') as stream:
        sheet = json.load(stream)
    def uint(row, key):
        value = row.get(key)
        if type(value) is not int or not 0 <= value <= 0xffffffff:
            raise ValueError(f'Invalid actor cue field: {key}')
        return value
    if (not isinstance(sheet, dict) or sheet.get('format') != 'T6Iris.actor-cues'
            or type(sheet.get('version')) is not int or sheet['version'] != 1
            or sheet.get('clock') != 'iris_timeline_ms' or not isinstance(sheet.get('cues'), list)):
        raise ValueError('Choose an actor cue sheet exported by Iris from the Record tab.')
    first, last = uint(sheet, 'range_start'), uint(sheet, 'range_end')
    if last < first or len(sheet['cues']) > 50000:
        raise ValueError('Invalid Iris cue range or cue count.')
    for cue in sheet['cues']:
        if not isinstance(cue, dict):
            raise ValueError('Invalid Iris actor cue.')
        for field in ('actor_id', 'event_id', 'actor_tick', 'offset_ms'):
            uint(cue, field)
        tick = uint(cue, 'timeline_tick')
        if not first <= tick <= last or tick - first != cue['offset_ms']:
            raise ValueError('An actor cue falls outside the named timeline range.')
        for key in ('actor', 'event'):
            if not isinstance(cue.get(key), str) or '\0' in cue[key]:
                raise ValueError(f'Invalid actor cue field: {key}')
            cue[key].encode('utf-8')
        if not cue['event'] or ('shot' in cue and uint(cue, 'shot') == 0):
            raise ValueError('An actor cue has an invalid event or shot number.')
    return sheet


def add_markers(scene, sheet, timeline, frame_offset, step, created, embedded_markers=()):
    if not timeline or not timeline.get('frame_ticks'):
        raise ValueError('Actor cues require a T6GR take with an embedded Iris actor clock (0x101).')
    ticks = timeline['frame_ticks']
    embedded = {(actor['id'], event['id'], event['tick'])
                for actor in embedded_markers for event in actor['events']}
    cues = sorted(sheet['cues'], key=lambda cue: cue['actor_tick'])
    times = [cue['actor_tick'] for cue in cues]
    matched = set()
    duplicates = added = 0
    for first, stop in playback_runs(ticks):
        left = bisect_left(times, ticks[first])
        right = bisect_right(times, ticks[stop - 1])
        for i in range(left, right):
            cue = cues[i]
            matched.add(i)
            identity = (cue['actor_id'], cue['event_id'], times[i])
            if cue.get('shot', 1) == 1 and identity in embedded:
                duplicates += 1
                continue
            sample = bisect_left(ticks, times[i], first, stop)
            frame = math.floor(frame_offset + sample * step + 0.5)
            detail = f" #{cue['shot']}" if 'shot' in cue else ''
            actor = cue['actor'] or f"Actor {cue['actor_id']}"
            marker = scene.timeline_markers.new(f"{actor} | {cue['event']}{detail}", frame=frame)
            created.append(marker)
            marker.select = False
            added += 1
    return {'added': added, 'outside_capture': len(cues) - len(matched), 'embedded_duplicates': duplicates}
