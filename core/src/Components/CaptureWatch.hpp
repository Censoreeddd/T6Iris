#pragma once

namespace IWXMVM::Components::CaptureWatch
{
    // A capture that can't reach its end tick, apart from the game so the tests in
    // tests/actors-tests build it on their own. A capture ended only once the timeline passed its end tick, and wrote
    // about 1 MB a frame until then: one whose end lay past the demo's last snapshot played to the demo's end, which
    // rewinds a second and plays again, and so never ended (16.5 GB on a short cuba film). So a capture stops at the
    // demo's end, and when its timeline doesn't move for STALL_SECONDS of video.

    inline constexpr std::int32_t STALL_SECONDS = 5;

    // the frames a capture writes without its timeline moving before it stops: STALL_SECONDS of video at its
    // framerate, each pass a frame of its own (only the first pass's frame moves the timeline)
    std::uint32_t GetStallFrames(std::int32_t framerate, std::size_t passes);
    bool IsWithinStartFrame(std::uint32_t tick, std::uint32_t requested, std::int32_t framerate);

    // The first frame a BO2 capture writes, against the tick it was asked to start at. The theater's seek lands near
    // its target, not on it (from 4 ms before to 11 ms after, seen in a log), while a capture at 1000 fps has its frames
    // 1 ms apart: one that took only the frame within a frame of its tick ended every start at that rate with "Theater
    // missed the capture start" (25 of 25 in one log). So a film before the start plays on with nothing written, and a
    // frame a little after it is taken, as a seek can't be asked to land before its target. Only a film further off
    // than a seek lands is a miss.
    enum class Start
    {
        Record,  // write this frame
        Wait,    // the film is before the start: nothing is written, the game plays on
        Missed,  // the film is too far from the start
    };

    // the furthest before the start tick the game plays on from, and the furthest after it a capture starts from (the
    // theater's seek takes a landing up to 100 ms past its target as there)
    inline constexpr std::uint32_t START_WAIT_MS = 100;
    inline constexpr std::uint32_t START_LATE_MS = 100;

    // step is the film's milliseconds from one frame written to the next (a frame's time, or the frames of a
    // multi-pass capture's passes when those are more); a strict capture, which has to begin on the frame of the take
    // it repeats (a rerender), takes no frame later than a step after the start
    Start JudgeStart(std::uint32_t tick, std::uint32_t requested, std::uint32_t step, bool strict);

    // the frames drawn before the start that a capture waits for the film to reach it before it gives up: the film
    // goes on a millisecond a frame at the least, so a film that is still short of it after these isn't moving
    std::uint32_t GetStartWaitFrames(std::uint32_t step);

    // A capture's frames as written
    struct Watch
    {
        std::optional<std::uint32_t> tick;  // the timeline's tick at the last frame that moved it
        std::uint32_t still = 0;            // frames written since
    };

    enum class Stop
    {
        None,
        DemoEnded,  // the timeline is at the demo's end, or the demo read its end (and rewinds)
        Stalled,    // the timeline didn't move for STALL_SECONDS of video
    };

    // A frame written at a timeline tick, the timeline ending at timelineEnd: whether the capture stops there
    Stop Advance(Watch& watch, std::uint32_t tick, std::uint32_t timelineEnd, std::uint32_t stallFrames);

    // why, for the toast and the log: "Capture stopped at the demo's end, 0:10.80"; time is the tick's
    std::string Describe(Stop stop, std::string_view time);
}  // namespace IWXMVM::Components::CaptureWatch
