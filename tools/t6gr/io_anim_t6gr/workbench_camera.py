"""Read exact rendered cameras from a Workbench take without importing Blender."""
import json
import math
from pathlib import Path


def _numbers(value, count, label):
    if not isinstance(value, list) or len(value) != count:
        raise ValueError(f'Invalid Workbench {label}')
    if any(isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v) for v in value):
        raise ValueError(f'Non-finite Workbench {label}')
    return value


def load_camera_track(recording_path, frame_count, fps):
    """An absent track preserves legacy behavior; a damaged track fails explicitly."""
    folder = Path(recording_path).resolve().parent
    candidates = [folder / 'camera.workbench.jsonl']
    if folder.name == '3D Animation':
        candidates.append(folder.parent / 'camera.workbench.jsonl')
    path = next((p for p in candidates if p.is_file()), None)
    if path is None:
        return None
    rows = []
    with path.open(encoding='utf-8') as stream:
        header = json.loads(stream.readline(4097))
        if (header.get('schema') != 1 or header.get('kind') != 'workbench-camera'
                or header.get('fps') != fps or header.get('axes') != 'forward-left-up'
                or header.get('projection') != 'tan-half-angle' or header.get('units') != 'game'):
            raise ValueError('Unsupported or mismatched Workbench camera track')
        while line := stream.readline(4097):
            if len(line) > 4096 or len(rows) >= frame_count:
                raise ValueError('Oversized Workbench camera track')
            row = json.loads(line)
            if row.get('frame') != len(rows):
                raise ValueError('Workbench camera samples are missing or out of order')
            camera = _numbers(row.get('camera'), 7, 'camera sample')
            axes = _numbers(row.get('axes'), 9, 'camera axes')
            if not 0 < camera[0] < 180:
                raise ValueError('Invalid Workbench reference FOV')
            for key in ('width', 'height'):
                if type(row.get(key)) is not int or not 0 < row[key] <= 32768:
                    raise ValueError('Invalid Workbench viewport dimensions')
            tx, ty = row.get('tan_half_fov_x'), row.get('tan_half_fov_y')
            _numbers([tx, ty], 2, 'projection')
            if tx <= 0 or ty <= 0:
                raise ValueError('Invalid Workbench projection')
            for axis in range(3):
                if abs(sum(v*v for v in axes[axis*3:axis*3+3])-1) > 0.01:
                    raise ValueError('Workbench camera axes are not unit length')
                for other in range(axis):
                    if abs(sum(axes[axis*3+i]*axes[other*3+i] for i in range(3))) > 0.01:
                        raise ValueError('Workbench camera axes are not perpendicular')
            determinant = (axes[0]*(axes[4]*axes[8]-axes[5]*axes[7])
                           - axes[1]*(axes[3]*axes[8]-axes[5]*axes[6])
                           + axes[2]*(axes[3]*axes[7]-axes[4]*axes[6]))
            if abs(determinant-1) > 0.02:
                raise ValueError('Workbench camera axes are reflected')
            tick = row.get('demo_tick')
            if type(tick) is not int or (rows and tick < rows[-1]['demo_tick']):
                raise ValueError('Invalid Workbench sample timing')
            pixel_ratio = ty / tx * row['width'] / row['height']
            if rows:
                first = rows[0]
                if ((row['width'], row['height']) != (first['width'], first['height'])
                        or abs(pixel_ratio-first['pixel_ratio']) > 0.001):
                    raise ValueError('Viewport dimensions or pixel aspect changed during the take')
            row['pixel_ratio'] = pixel_ratio
            rows.append(row)
    if len(rows) != frame_count:
        raise ValueError('3D animation and Workbench camera frame counts differ')
    return rows
