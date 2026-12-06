"""Put the recorded camera on a smooth clock.

Every recorded frame carries the game's own time in milliseconds (the take's frame_ticks), and
the camera of a frame is the camera at that time.  On a loaded machine the game's clock does not
advance evenly: a frame can repeat the previous tick (the camera is a copy of the frame before)
or skip one (the camera jumps two steps).  Everything else in the take moves evenly from frame
to frame, so in Blender the view lurches against the first-person gun and the people around it:
a jitter.

The fix keeps every recorded camera and changes only when it is shown: each frame gets the
camera the path has at a smoothed version of its tick, a straight-line average of the ticks
around it.  A take whose clock is already even comes out unchanged, frame for frame.

A camera can also freeze for one frame with the clock running evenly.  That one is a copy of
the frame before followed by a step twice as long, and is laid between its neighbours.
Nothing here needs Blender.
"""
import numpy as np

# Ticks are averaged over this much game time on either side of a frame.  A few game frames
# is enough to take the repeats and skips out, and short enough to follow a real speed change.
SMOOTH_SECONDS = 0.024
# A jump in the clock bigger than this (or any step back) is a cut, not timing noise: the camera
# is retimed on each side of it separately, never across it.
CUT_SECONDS = 0.05
# A frame whose smoothed time is this close to its own tick (milliseconds) keeps its camera as recorded.
SAME_TIME = 1e-6
# A camera that moves further than this in one frame was cut elsewhere (a respawn, a switch of
# player), not moved: the frames either side of it are never blended.  Nothing really moves this fast.
JUMP_INCHES_PER_SECOND = 6000.0
JUMP_DEGREES_PER_SECOND = 15000.0
JUMP_DEGREES_MOST = 120.0
# A frozen camera is followed by a step this many times the one before it, as it catches up.
CATCH_UP = (1.5, 2.6)


def _stretches(ticks, cut_ms, cuts=None):
    """The runs of frames with no cut inside them, as (first, last + 1) pairs."""
    step = np.diff(ticks)
    flags = (step < 0) | (step > cut_ms)
    if cuts is not None:
        flags = flags | cuts[1:]
    bounds = [0, *(np.flatnonzero(flags) + 1).tolist(), len(ticks)]
    return list(zip(bounds, bounds[1:]))


def camera_cuts(cameras, fps):
    """cuts[i] is True when the camera jumped between frame i - 1 and frame i by more than anything can move."""
    rows = np.asarray(cameras, dtype=np.float64)
    cuts = np.zeros(len(rows), dtype=bool)
    if len(rows) > 1:
        moved = np.linalg.norm(np.diff(rows[:, 1:4], axis=0), axis=1)
        turned = np.abs((np.diff(rows[:, 4:7], axis=0) + 180.0) % 360.0 - 180.0).max(axis=1)
        cuts[1:] = (moved > JUMP_INCHES_PER_SECOND / fps) | (turned > min(JUMP_DEGREES_PER_SECOND / fps, JUMP_DEGREES_MOST))
    return cuts


def smooth_ticks(ticks, fps, cuts=None):
    """Each frame's tick replaced by a weighted straight-line average of the ticks around it.

    The weights fall away evenly from the frame itself, so a camera held for two frames in a row
    (a game running at half the recording's rate) leaves no ripple behind.
    """
    ticks = np.asarray(ticks, dtype=np.float64)
    reach = max(2, int(round(SMOOTH_SECONDS * fps)))
    weights = np.concatenate((np.arange(1.0, reach + 2), np.arange(float(reach), 0.0, -1.0)))
    smooth = ticks.copy()
    for first, last in _stretches(ticks, CUT_SECONDS * 1000.0, cuts):
        count = last - first
        if count < 3:
            continue
        part = ticks[first:last]
        # Whole windows: a line through symmetric weights, taken at the middle, is the weighted mean.
        # Whole milliseconds and whole weights make exact sums, so an even clock comes back exactly.
        if count >= len(weights):
            smooth[first + reach:last - reach] = np.convolve(part, weights, mode='valid') / weights.sum()
        # The frames at either end have a window on one side only: fit the weighted line there.
        edge = list(range(0, min(reach, count))) + list(range(max(reach, count - reach), count))
        for index in edge:
            low, high = max(0, index - reach), min(count, index + reach + 1)
            x = np.arange(low, high, dtype=np.float64)
            y = part[low:high]
            w = weights[low - index + reach:high - index + reach]
            x_mean, y_mean = np.average(x, weights=w), np.average(y, weights=w)
            spread = (w * (x - x_mean) ** 2).sum()
            slope = (w * (x - x_mean) * (y - y_mean)).sum() / spread if spread else 0.0
            smooth[first + index] = y_mean + slope * (index - x_mean)
    return smooth


def retime_cameras(cameras, ticks, fps):
    """Return (cameras, moved): the (frames, 7) table with each frame's camera taken at its smoothed time.

    moved says which frames changed.  Frames whose time did not change are returned as recorded.
    """
    rows = np.asarray(cameras, dtype=np.float64)
    ticks = np.asarray(ticks, dtype=np.float64)
    if len(rows) != len(ticks):
        raise ValueError('The take has %d camera frames and %d frame times' % (len(rows), len(ticks)))
    cuts = camera_cuts(rows, fps)
    smooth = smooth_ticks(ticks, fps, cuts)
    moved = np.abs(smooth - ticks) > SAME_TIME
    out = rows.copy()
    if moved.any():
        # Angles are blended along the short way round, so 359 degrees to 1 degree is two degrees.
        path = rows.copy()
        path[:, 4:7] = np.degrees(np.unwrap(np.radians(rows[:, 4:7]), axis=0))
        for first, last in _stretches(ticks, CUT_SECONDS * 1000.0, cuts):
            frames = np.flatnonzero(moved[first:last]) + first
            if not len(frames):
                continue
            part = ticks[first:last]
            # One camera per distinct tick: the first frame that carries it.
            own = np.flatnonzero(np.r_[True, np.diff(part) > 0]) + first
            for column in range(rows.shape[1]):
                out[frames, column] = np.interp(smooth[frames], ticks[own], path[own, column])
    out, frozen = fill_stalls(out)
    return out, moved | frozen


def _motion(first, second):
    """How far the camera moved between two rows: inches of travel plus degrees of turn."""
    turn = (second[4:7] - first[4:7] + 180.0) % 360.0 - 180.0
    return float(np.linalg.norm(second[1:4] - first[1:4]) + np.abs(turn).max())


def fill_stalls(cameras):
    """Return (cameras, filled): frozen frames laid midway between the frames either side of them.

    A frozen frame is a copy of the frame before, on its own (not part of a longer hold), while the
    camera is moving, and followed by the catch-up step of about twice the one before it (that one
    counted as two steps when it was itself a catch-up).
    A camera that really holds still, for any length of time, is left as recorded.
    """
    source = np.asarray(cameras, dtype=np.float64)
    rows = source.copy()
    filled = np.zeros(len(rows), dtype=bool)
    if len(rows) < 4:
        return rows, filled
    repeated = np.zeros(len(rows), dtype=bool)
    repeated[1:] = np.all(source[1:] == source[:-1], axis=1)
    for index in np.flatnonzero(repeated):
        if index < 2 or index + 1 >= len(rows) or repeated[index - 1] or repeated[index + 1]:
            continue
        before = _motion(source[index - 2], source[index - 1])
        if index >= 3 and repeated[index - 2]:
            # The step into the frame before was itself a catch-up after a frozen frame: two steps.
            before /= 2.0
        after = _motion(source[index], source[index + 1])
        if before <= 0.0 or not CATCH_UP[0] <= after / before <= CATCH_UP[1]:
            continue
        rows[index, 0:4] = (source[index - 1, 0:4] + source[index + 1, 0:4]) / 2.0
        turn = (source[index + 1, 4:7] - source[index - 1, 4:7] + 180.0) % 360.0 - 180.0
        rows[index, 4:7] = source[index - 1, 4:7] + turn / 2.0
        filled[index] = True
    return rows, filled
