#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

// What a seek in the T6 theater (Theater.cpp's UpdateSeek) decides without asking the game anything, tested without it
// (tests/actors-tests/SeekPlanTests.cpp): how a jump back is sent, and how fast the film plays on to the time.
//
// The theater records a snapshot of the film as it plays, the next once a frame ends 10 s or more of film after the
// last one. demo_back <time> restores the last snapshot at or before the time and the seek plays on from it;
// demo_jumptostart restarts the film, which the game shows with its black "Preparing" screen for a couple of seconds,
// so a jump back is a restart only when there is nothing to restore.
namespace IWXMVM::T6::SeekPlan
{
    // the film's time below which a seek may be answered with a restart when the jump back didn't go
    constexpr std::int32_t RESTART_MAX_MS = 15000;
    // How far after the first snapshot a time has to be for demo_back to be sent when the first is all there is before
    // it. The game's log showed it restoring the first (722 ms) for the times 9622 and 22258 when the next snapshot was
    // at 36228; and doing nothing for 660, a few milliseconds after the first (658), so a time close to the first is
    // left to the restart.
    constexpr std::int32_t FIRST_SNAPSHOT_MARGIN_MS = 8000;

    // The seek's speed: the film plays on at up to 64 times its speed, slowing for the last SLOWDOWN_MS of film
    constexpr float MAX_SEEK_SPEED = 64.0f;
    constexpr float SLOWDOWN_MS = 60.0f;
    constexpr float MIN_SEEK_SCALE = 0.05f;
    // The most film a frame of the seek may pass, by how long the slowest of the last frames took. A frame that takes
    // long at a high speed passes a good part of the film at once (a frame of 1.7 s at 20 times is 34 s): the time is
    // overshot, and the theater records a snapshot only at the end of such a frame, so none is left in the part of the
    // film that was gone through (every jump back from there is then a restart).
    constexpr float MAX_SEEK_STEP_MS = 3000.0f;
    // the longest frame that is counted (a gap longer than that is the game not running, not a long frame)
    constexpr float MAX_FRAME_MS = 1000.0f;
    // how much of the slowest frame is kept a frame later
    constexpr float FRAME_DECAY = 0.96f;
    // what the first frames after a jump are taken to take: the film's models and effects are made again then
    constexpr float JUMP_FRAME_MS = 300.0f;

    // The snapshots' times are in time order, the first one the film's start. True when the jump back to jumpTo (the
    // seek's time less its pre-roll) has to be a restart: no snapshot to restore, or only the first of them and a time
    // too near it for demo_back to restore it (or demo_back has been found not to). With no snapshot read at all (the
    // ring unreadable for the moment) a time far into the film is gone to by demo_back all the same.
    inline bool NeedsRestart(const std::vector<std::int32_t>& snapshots, std::int32_t jumpTo, std::int32_t target,
                             bool firstSnapshotJumps)
    {
        if (snapshots.size() > 1 && jumpTo >= snapshots[1])
            return false;
        if (firstSnapshotJumps && !snapshots.empty() && jumpTo >= snapshots[0] + FIRST_SNAPSHOT_MARGIN_MS)
            return false;
        return snapshots.size() > 1 || target < RESTART_MAX_MS;
    }

    // True when demo_back to jumpTo has only the first snapshot to restore, and a time far enough after it that it is
    // expected to (the jump that goes wrong then is the one that tells demo_back can't be relied on for the first)
    inline bool RestoresFirstOnly(const std::vector<std::int32_t>& snapshots, std::int32_t jumpTo)
    {
        return !snapshots.empty() && jumpTo >= snapshots[0] + FIRST_SNAPSHOT_MARGIN_MS &&
               !(snapshots.size() > 1 && jumpTo >= snapshots[1]);
    }

    // how long the slowest of the last frames took: a long frame is taken at once, and the estimate falls back as the
    // frames after it are short
    inline float SlowFrame(float slowest, float frameMs)
    {
        return std::max(std::clamp(frameMs, 0.0f, MAX_FRAME_MS), slowest * FRAME_DECAY);
    }

    // The timescale of the next frame of a seek that has remaining ms of film to go. frameMs is what the last frame
    // moved the film at a timescale of 1 (the film's milliseconds a frame takes), slowestMs the slowest of the last
    // frames. Fast while far, down to normal speed for the last SLOWDOWN_MS; held so that a frame as long as the
    // slowest lately passes at most MAX_SEEK_STEP_MS of film, and no more than what is left; and the last frame slowed
    // to land on the time.
    inline float ForwardScale(std::int32_t remaining, float frameMs, float slowestMs)
    {
        const float left = static_cast<float>(remaining);
        float scale = std::clamp(left / SLOWDOWN_MS, 1.0f, MAX_SEEK_SPEED);
        const float hold = std::min(left, MAX_SEEK_STEP_MS) / std::clamp(slowestMs, 1.0f, MAX_FRAME_MS);
        scale = std::min(scale, std::max(hold, 1.0f));
        const float frame = std::clamp(frameMs, 1.0f, MAX_FRAME_MS);
        if (frame * scale > left)
            scale = left / frame;
        return std::max(scale, MIN_SEEK_SCALE);
    }
}  // namespace IWXMVM::T6::SeekPlan
