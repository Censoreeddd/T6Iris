"""Keep the first-person gun and hands where the game drew them in the view.

The camera is shown on a smooth clock (camera_clock), but the gun and hands are recorded as the game placed them in the
world at its own times. In the world they therefore drift against the view by half an inch on average and up to two
inches: the gun jiggles whenever the player moves. The game draws these models in view space, glued to the camera, so
the fix keeps them there: every first-person pose of a frame is moved by one rigid motion that lands the hands'
tag_camera on the camera shown at that frame. How the gun moves inside the view (sway, recoil, reloads) is untouched.

Nothing here needs Blender."""
import numpy as np

VIEWMODEL = 3
TAG_CAMERA = 'tag_camera'
# A tag_camera further than this from the camera (inches), or turned further than this away from it (degrees), is
# not a timing offset: that frame keeps its poses as recorded.
MOST_OFFSET = 8.0
MOST_TURN = 10.0


def camera_axes(row):
    """The recorded camera's forward, left and up directions as the columns of a matrix (game axes).

    Built exactly as the importer turns pitch, yaw and roll into the Blender camera, whose own axes are right, up and
    back."""
    a, b, c = np.radians((90.0 - row[4], row[6], row[5] - 90.0))
    ca, sa, cb, sb, cc, sc = np.cos(a), np.sin(a), np.cos(b), np.sin(b), np.cos(c), np.sin(c)
    rx = np.array(((1, 0, 0), (0, ca, -sa), (0, sa, ca)))
    ry = np.array(((cb, 0, sb), (0, 1, 0), (-sb, 0, cb)))
    rz = np.array(((cc, -sc, 0), (sc, cc, 0), (0, 0, 1)))
    right, up, back = (rz @ ry @ rx).T
    return np.stack((-back, -right, up), axis=1)


def pose_axes(pose):
    """The X, Y and Z axes of a bone pose [x, y, z, X(3), Y(3), Z(3)] as the columns of a matrix."""
    return np.asarray(pose[3:12], dtype=np.float64).reshape(3, 3).T


def shown_cameras(recording):
    """The cameras the take is shown with, or None when they are not a retimed copy of the recorded ones.

    import_steps leaves them on the recording (it retimes recording.cameras in place and keeps the originals in
    recorded_cameras). A recording read on its own, as the native export reads it, is retimed here the same way. A
    take with an exactly rendered Workbench camera keeps that camera and so keeps its models as recorded."""
    if hasattr(recording, 'shown_cameras'):
        return recording.shown_cameras
    from .camera_clock import fill_stalls, retime_cameras
    from .workbench_camera import load_camera_track
    if load_camera_track(recording.path, recording.frame_count, recording.fps):
        return None
    ticks = (recording.timeline or {}).get('frame_ticks')
    if ticks is not None and len(ticks) == recording.frame_count:
        return retime_cameras(recording.cameras, ticks, recording.fps)[0]
    return fill_stalls(recording.cameras)[0]


def recorded_cameras(recording):
    return getattr(recording, 'recorded_cameras', recording.cameras)


def rigid_motion(source_axes, source_position, target_axes, target_position):
    """(rotation, translation) carrying a frame of reference onto another one: p -> rotation @ p + translation."""
    rotation = target_axes @ source_axes.T
    return rotation, np.asarray(target_position, dtype=np.float64) - rotation @ np.asarray(source_position, dtype=np.float64)


def turn_degrees(rotation):
    return float(np.degrees(np.arccos(np.clip((np.trace(rotation) - 1.0) / 2.0, -1.0, 1.0))))


def corrections(recording):
    """{frame: (rotation, translation)} for every frame that carries first-person models. Cached on the recording."""
    cached = getattr(recording, '_viewmodel_corrections', None)
    if cached is not None:
        return cached
    result = {}
    shown = shown_cameras(recording)
    viewmodel_keys = [key for key in recording.tracks if key[0] == VIEWMODEL]
    if shown is not None and viewmodel_keys:
        recorded = recorded_cameras(recording)
        tag_ids = {identifier for identifier, name in recording.bones.items() if name == TAG_CAMERA}
        tags = {}
        for key in viewmodel_keys:
            for frame, rows in zip(recording.tracks[key]['frames'], recording.track_rows(key)):
                if frame not in tags:
                    found = rows['pose'][np.isin(rows['id'], list(tag_ids))] if tag_ids else rows['pose'][:0]
                    if len(found):
                        tags[frame] = found[0].astype(np.float64)
        for key in viewmodel_keys:
            for frame in recording.tracks[key]['frames']:
                if frame in result:
                    continue
                target_axes, target_position = camera_axes(shown[frame]), shown[frame][1:4]
                if frame in tags:
                    # The hands' own camera is the exact reference of the models' pose: the same game time.
                    source_axes, source_position = pose_axes(tags[frame]), tags[frame][:3]
                    motion = rigid_motion(source_axes, source_position, target_axes, target_position)
                else:
                    motion = rigid_motion(camera_axes(recorded[frame]), recorded[frame][1:4], target_axes, target_position)
                if not np.isfinite(motion[1]).all():
                    continue
                reference = tags[frame][:3] if frame in tags else recorded[frame][1:4]
                if np.linalg.norm(reference - target_position) > MOST_OFFSET or turn_degrees(motion[0]) > MOST_TURN:
                    continue
                result[frame] = motion
    recording._viewmodel_corrections = result
    return result


def moved_rows(rows, rotation, translation):
    """A copy of bone rows with every pose moved by the rigid motion."""
    moved = rows.copy()
    pose = moved['pose'].astype(np.float64)
    pose[:, 0:3] = pose[:, 0:3] @ rotation.T + translation
    for start in (3, 6, 9):
        pose[:, start:start + 3] = pose[:, start:start + 3] @ rotation.T
    moved['pose'] = pose.astype(np.float32)
    return moved


def locked_rows(recording, key):
    """Yield each appearance's bone rows of tracks[key] in order, first-person ones locked to the shown camera."""
    motions = corrections(recording) if key[0] == VIEWMODEL else {}
    frames = recording.tracks[key]['frames']
    for index, rows in enumerate(recording.track_rows(key)):
        motion = motions.get(frames[index])
        yield moved_rows(rows, *motion) if motion is not None else rows
