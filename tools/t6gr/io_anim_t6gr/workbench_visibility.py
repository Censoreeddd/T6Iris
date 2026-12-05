"""Recorded DObj part visibility; absent sidecars preserve legacy imports."""
import json
from collections import defaultdict
from pathlib import Path


class VisibilityTracks(defaultdict):
    def __init__(self):
        super().__init__(dict)
        self.camera_hidden = defaultdict(dict)


def load_visibility(path, frame_count, fps):
    sidecar = Path(path).with_name('visibility.workbench.jsonl')
    if not sidecar.is_file():
        return None
    tracks = VisibilityTracks()
    with sidecar.open(encoding='utf-8') as source:
        header = json.loads(next(source))
        if header.get('schema') != 1 or header.get('kind') != 'workbench-visibility' or header.get('fps') != fps:
            raise ValueError('Unsupported animation visibility sidecar')
        count = 0
        for index, line in enumerate(source):
            frame = json.loads(line)
            if frame.get('frame') != index or index >= frame_count:
                raise ValueError('Animation visibility frames are out of sync')
            occurrences = defaultdict(int)
            for model in frame['models']:
                base = (model['category'], model['entity'], model['model'])
                key = (*base, occurrences[base])
                occurrences[base] += 1
                names = model['hidden_bones']
                if not isinstance(names, list) or any(not isinstance(name, str) for name in names):
                    raise ValueError('Invalid hidden bone names')
                tracks[key][index] = frozenset(names)
                camera_hidden = model.get('camera_hidden', False)
                if not isinstance(camera_hidden, bool):
                    raise ValueError('Invalid camera visibility flag')
                tracks.camera_hidden[key][index] = camera_hidden
            count += 1
    if count != frame_count:
        raise ValueError('Animation and visibility frame counts differ')
    return tracks


def animate_pov_visibility(mesh, master, action, present, camera_hidden, frame_count, offset, step, curves):
    """Retain the spectated body for editing without putting it over the POV."""
    if not any(camera_hidden.values()):
        return False
    if 't6gr_show_pov_body' not in master:
        master['t6gr_show_pov_body'] = False
        master.id_properties_ui('t6gr_show_pov_body').update(
            description='Show the recorded third-person body when editing from another camera')
    mesh['t6gr_missing'] = False
    mesh['t6gr_camera_hidden'] = False
    for property_name, values in (
        ('t6gr_missing', [frame not in present for frame in range(frame_count+1)]),
        ('t6gr_camera_hidden', [camera_hidden.get(frame, False) for frame in range(frame_count+1)])):
        switches = {offset-step: True if property_name == 't6gr_missing' else False}
        for frame, value in enumerate(values):
            if value != next(reversed(switches.values())):
                switches[offset+frame*step] = value
        curves(mesh, action, '["'+property_name+'"]', list(switches), list(switches.values()), True)
    for property_name in ('hide_viewport', 'hide_render'):
        driver = mesh.driver_add(property_name).driver
        driver.expression = 'missing or (pov and not show_body)'
        for name, owner, path in (('missing', mesh, '["t6gr_missing"]'),
                                  ('pov', mesh, '["t6gr_camera_hidden"]'),
                                  ('show_body', master, '["t6gr_show_pov_body"]')):
            variable = driver.variables.new()
            variable.name = name
            variable.type = 'SINGLE_PROP'
            variable.targets[0].id = owner
            variable.targets[0].data_path = path
    return True


def animate_hidden_parts(mesh, action, states, frame_count, frame_offset, step, curves):
    """Keep the original mesh editable; masks follow recorded part toggles."""
    hidden = set().union(*states.values()) if states else set()
    for bone in sorted(hidden):
        if bone not in mesh.vertex_groups:
            continue
        mask = mesh.modifiers.new('Recorded visibility | ' + bone, 'MASK')
        mask.mode = 'VERTEX_GROUP'
        mask.vertex_group = bone
        mask.invert_vertex_group = True
        mask.threshold = 0.0
        switches = {frame_offset-step: False}
        previous = False
        for frame in range(frame_count+1):
            current = bone in states.get(frame, ())
            if current != previous:
                switches[frame_offset+frame*step] = current
            previous = current
        for property_name in ('show_viewport', 'show_render'):
            curves(mesh, action, mask.path_from_id(property_name),
                   list(switches), list(switches.values()), True)
    return len(hidden)
