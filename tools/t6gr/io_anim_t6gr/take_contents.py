"""Describe a validated T6GR take using its existing track index."""
from collections import Counter, defaultdict
import os

from .reader import CATEGORIES, find_model_files


def collect(recording, roots, selected=None):
    allowed = set(CATEGORIES.values()) if selected is None else set(selected)
    if unknown := allowed.difference(CATEGORIES.values()):
        raise ValueError('Unknown T6GR categories: ' + ', '.join(sorted(unknown)))
    roots = list(dict.fromkeys(os.path.abspath(root) for root in roots if root))
    tracks = {}
    entities = defaultdict(set)
    by_model = defaultdict(Counter)
    counts = Counter()
    selected_counts = Counter()
    actors = {(actor['category'], actor['entity']) for actor in recording.timeline['actors']} if recording.timeline else set()
    for key, track in recording.tracks.items():
        category, entity, mid, _ = key
        label = CATEGORIES[category]
        group = 'iris_actor' if key[:2] in actors else label
        counts[group] += 1
        entities[group].add(entity)
        by_model[mid][group] += 1
        if label in allowed:
            tracks[key] = track
            selected_counts[group] += 1

    model_ids = {key[2] for key in tracks}
    models = {mid: name for mid, name in recording.models.items() if mid in model_ids}
    matches = find_model_files(models, roots)
    rows = []
    for mid, name in sorted(recording.models.items(), key=lambda item: (item[1].casefold(), item[0])):
        candidates = matches.get(mid, [])
        if mid not in by_model:
            status = 'unused'
        elif mid not in model_ids:
            status = 'excluded'
        elif not roots:
            status = 'model_folder_needed'
        elif not candidates:
            status = 'missing'
        else:
            status = 'found' if len(candidates) == 1 else 'ambiguous'
        row = {'model': name, 'model_id': mid, 'status': status,
               'tracks_by_category': dict(sorted(by_model.get(mid, {}).items()))}
        if len(candidates) == 1:
            row['path'] = candidates[0]
        elif candidates:
            row['candidates'] = candidates
        rows.append(row)

    summary = {'format': hex(recording.version), 'camera_samples': recording.frame_count,
               'source_sample_rate': recording.fps, 'selected_categories': sorted(allowed),
               'source_tracks': len(recording.tracks), 'selected_tracks': len(tracks),
               'tracks_by_category': dict(sorted(counts.items())),
               'entities_by_category': {name: len(ids) for name, ids in sorted(entities.items())},
               'selected_tracks_by_category': dict(sorted(selected_counts.items())),
               'model_folders': roots, 'unavailable_model_folders': [root for root in roots if not os.path.isdir(root)],
               'required_model_ids': len(models),
               'models_by_status': dict(sorted(Counter(row['status'] for row in rows).items())),
               'models': rows}
    if recording.timeline:
        authored = recording.timeline['actors']
        summary['iris'] = {'actors': len(authored), 'clips': sum(len(actor['clips']) for actor in authored),
                           'events': sum(len(actor['events']) for actor in authored)}
    return summary, tracks, matches

