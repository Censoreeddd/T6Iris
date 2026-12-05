"""Bounded reader for legacy T6GR and T6Iris single-file recordings."""
import math
import os
import struct
from array import array
from collections import defaultdict
import numpy as np

BONE_DTYPE = np.dtype([('id', '<i2'), ('pose', '<f4', (12,))])
CATEGORIES = {0:'player', 1:'corpse', 2:'killstreak', 3:'viewmodel', 4:'zombie', 5:'projectile'}

class Recording:
    def __init__(self, path):
        self.path = os.path.abspath(path)
        with open(path, 'rb') as f:
            self.data = f.read()
        self.offset = 0
        self.version = self.read('I')
        if self.version not in (0x100, 0x101):
            raise ValueError('Unsupported T6GR format 0x%x' % self.version)
        self.models = self.dictionary('I')
        self.bones = self.dictionary('h')
        self.fps = self.read('i')
        self.frame_count = self.count(32)
        if not 0 < self.fps <= 100000 or self.frame_count == 0:
            raise ValueError('Invalid recording FPS or frame count')
        self.frame_offsets = []
        self._track_offsets = {}
        self.tracks = {}
        self.categories = set()
        self.cameras = np.empty((self.frame_count, 7), dtype=np.float64)
        last_bone_ids = {}
        for frame in range(self.frame_count):
            self.frame_offsets.append(self.offset)
            camera, entities = self._read_frame(self._track_offsets)
            if not np.isfinite(camera).all() or not 0 < camera[0] < 180:
                raise ValueError('Invalid camera at frame %d' % frame)
            self.cameras[frame] = camera
            for key, rows in entities:
                if not np.isfinite(rows['pose']).all():
                    raise ValueError('Non-finite bone transforms at frame %d' % frame)
                track = self.tracks.get(key)
                if track is None:
                    track = self.tracks[key] = {'frames': [], 'bones': set()}
                # Bone order commonly stays fixed for the lifetime of a model.
                # Compare the exact ID bytes; a changed or sparse layout still
                # gets its own duplicate/reference checks and updates the union.
                ids = rows['id']
                signature = ids.tobytes()
                if signature != last_bone_ids.get(key):
                    unique_ids = set(ids.tolist())
                    if len(unique_ids) != len(ids) or any(i not in self.bones for i in unique_ids):
                        raise ValueError('Duplicate or unknown bone IDs at frame %d' % frame)
                    track['bones'].update(unique_ids)
                    last_bone_ids[key] = signature
                track['frames'].append(frame)
        self.timeline = None
        if self.version == 0x101:
            from .iris_timeline import read_timeline
            magic, length = self.read('4sI')
            if magic != b'IRIS' or length > 32 * 1024 * 1024 or length != len(self.data) - self.offset:
                raise ValueError('Invalid embedded Iris timeline length or signature')
            self.timeline = read_timeline(self.data[self.offset:], self.frame_count, self.tracks)
            self.offset += length
        if self.offset != len(self.data):
            raise ValueError('Unexpected trailing bytes in T6GR recording')

    def read(self, fmt):
        fmt = '<' + fmt
        size = struct.calcsize(fmt)
        if self.offset + size > len(self.data):
            raise EOFError('Truncated T6GR at byte %d' % self.offset)
        values = struct.unpack_from(fmt, self.data, self.offset)
        self.offset += size
        return values[0] if len(values) == 1 else values

    def count(self, minimum):
        n = self.read('i')
        if n < 0 or n > (len(self.data) - self.offset) // minimum:
            raise ValueError('Invalid count at byte %d' % (self.offset - 4))
        return n

    def dictionary(self, fmt):
        result = {}
        for _ in range(self.count(struct.calcsize(fmt) + 1)):
            key = self.read(fmt)
            end = self.data.find(b'\0', self.offset, self.offset + 4097)
            if end < 0:
                raise ValueError('Unterminated or oversized T6GR name')
            name = self.data[self.offset:end].decode('latin1')
            self.offset = end + 1
            if not name or key in result:
                raise ValueError('Empty name or duplicate dictionary key')
            result[key] = name
        return result

    def read_frame(self):
        return self._read_frame(None)

    def _read_frame(self, track_offsets):
        camera = self.read('7f')
        items = []
        occurrences = defaultdict(int)
        for _ in range(self.count(9)):
            entity, category = self.read('iB')
            if category not in CATEGORIES:
                raise ValueError('Unknown entity category %d' % category)
            self.categories.add(category)
            for _ in range(self.count(5)):
                model, n = self.read('IB')
                if model not in self.models:
                    raise ValueError('Unknown model dictionary reference')
                if self.offset + n * 50 > len(self.data):
                    raise EOFError('Truncated bone data')
                base = (category, entity, model)
                key = (*base, occurrences[base])
                occurrences[base] += 1
                if track_offsets is not None:
                    offsets = track_offsets.get(key)
                    if offsets is None:
                        offsets = track_offsets[key] = array('Q')
                    offsets.append(self.offset)
                rows = np.frombuffer(self.data, dtype=BONE_DTYPE, count=n, offset=self.offset)
                self.offset += n * 50
                items.append((key, rows))
        return camera, items

    def frame(self, index):
        self.offset = self.frame_offsets[index]
        return self.read_frame()

    def track_rows(self, key):
        """Yield each appearance's bone rows in tracks[key]['frames'] order."""
        for offset in self._track_offsets[key]:
            # The uint8 count immediately precedes the already validated rows.
            count = self.data[offset - 1]
            yield np.frombuffer(self.data, dtype=BONE_DTYPE, count=count, offset=offset)

def find_model_files(models, roots):
    """Resolve model names under the supplied roots and retain ambiguous candidates for inspection."""
    roots = list(dict.fromkeys(os.path.abspath(root) for root in roots if root))
    matches = {}
    indexes = {}
    for mid, name in models.items():
        if name in ('.', '..') or any(c in name for c in '/\\:'):
            raise ValueError('Unsafe model name: ' + name)
        filenames = (name + '_LOD0.semodel', name + '.semodel')
        for root in roots:
            conventional = (os.path.join(root, name, filenames[0]), os.path.join(root, filenames[0]),
                            os.path.join(root, filenames[1]))
            path = next((path for path in conventional if os.path.isfile(path)), None)
            if path is not None:
                matches[mid] = [path]
                break
        else:
            matches[mid] = []
            for root in roots:
                if root not in indexes:
                    index = defaultdict(list)
                    for folder, _, files in os.walk(root):
                        for filename in files:
                            if filename.lower().endswith('.semodel'):
                                index[filename.lower()].append(os.path.join(folder, filename))
                    indexes[root] = index
                for filename in filenames:
                    candidates = indexes[root].get(filename.lower())
                    if candidates:
                        matches[mid] = sorted(candidates)
                        break
                if matches[mid]:
                    break
    return matches


def paths_from_matches(models, matches):
    paths, missing = {}, []
    for mid, candidates in matches.items():
        if len(candidates) > 1:
            raise ValueError('Ambiguous model export: ' + models[mid] + '. Use Inspect take to see candidate paths.')
        if candidates:
            paths[mid] = candidates[0]
        else:
            missing.append(models[mid])
    if missing:
        raise FileNotFoundError('Missing SEModels: ' + ', '.join(missing) + '. Use Inspect take for the full model list.')
    return paths


def resolve_models(recording, roots):
    """Compatibility entry point for callers resolving the complete model dictionary."""
    return paths_from_matches(recording.models, find_model_files(recording.models, roots))
