#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/CaptureWatch.hpp"

using namespace IWXMVM::Components;
using CaptureWatch::Start;
using CaptureWatch::Stop;

// A capture that can't reach its end tick: it stops at the demo's end, and when its
// timeline doesn't move for five seconds of video

TEST("capture watch: five seconds of video at the capture's framerate, each pass a frame")
{
    CHECK(CaptureWatch::GetStallFrames(50, 1) == 250);
    CHECK(CaptureWatch::GetStallFrames(250, 1) == 1250);
    CHECK(CaptureWatch::GetStallFrames(50, 3) == 750);
    CHECK(CaptureWatch::GetStallFrames(50, 0) == 250);
}

TEST("a BO2 capture accepts the first frame within one output frame of its requested start")
{
    CHECK(CaptureWatch::IsWithinStartFrame(50212, 50212, 50));
    CHECK(CaptureWatch::IsWithinStartFrame(50232, 50212, 50));
    CHECK(CaptureWatch::IsWithinStartFrame(50192, 50212, 50));
    CHECK(!CaptureWatch::IsWithinStartFrame(50635, 50212, 50));
    CHECK(!CaptureWatch::IsWithinStartFrame(50233, 50212, 50));
}

// The first frame a capture writes against its start tick: at 1000 fps the theater's seek lands several frames away
// (a log of 25 starts: 4 ms before to 11 ms after), and every one of them ended with "Theater missed the capture start"

TEST("capture start: at 1000 fps a film before the start plays on, and a frame a little after it is the first")
{
    const std::uint32_t start = 19645;
    // on the tick, or the frame before it
    CHECK(CaptureWatch::JudgeStart(start, start, 1, false) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start - 1, start, 1, false) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start + 1, start, 1, false) == Start::Record);
    // before it: nothing is written, the game plays on (the log's 19641 and 19642 for 19645)
    CHECK(CaptureWatch::JudgeStart(start - 2, start, 1, false) == Start::Wait);
    CHECK(CaptureWatch::JudgeStart(start - 4, start, 1, false) == Start::Wait);
    CHECK(CaptureWatch::JudgeStart(start - CaptureWatch::START_WAIT_MS, start, 1, false) == Start::Wait);
    CHECK(CaptureWatch::JudgeStart(start - CaptureWatch::START_WAIT_MS - 1, start, 1, false) == Start::Missed);
    // after it, a fresh capture starts from where the film is (the log's 19647, 19648, 19653, 19666 for 19645 and 19655)
    CHECK(CaptureWatch::JudgeStart(start + 2, start, 1, false) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start + 8, start, 1, false) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(19666, 19655, 1, false) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start + CaptureWatch::START_LATE_MS, start, 1, false) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start + CaptureWatch::START_LATE_MS + 1, start, 1, false) == Start::Missed);
}

TEST("capture start: every start in the reported log is taken or waited for, none is missed")
{
    // the tick the film was at against the start tick, 1000 fps, from the log's "Theater reached tick N for start tick M"
    const std::pair<std::uint32_t, std::uint32_t> reported[] = {
        {19641, 19645}, {19641, 19645}, {19642, 19645}, {19641, 19645}, {19648, 19645}, {19641, 19645}, {19653, 19645},
        {19648, 19645}, {19648, 19645}, {19641, 19645}, {19652, 19645}, {19648, 19645}, {19648, 19645}, {19648, 19645},
        {19666, 19655}, {19638, 19635}, {19649, 19645}, {19636, 19640}, {19636, 19640}, {19643, 19640}};
    for (const auto& [tick, start] : reported)
        CHECK(CaptureWatch::JudgeStart(tick, start, 1, false) != Start::Missed);
    // with two passes the frames written are 6 ms apart (two passes, each drawn twice before it is written)
    for (const auto& [tick, start] : reported)
        CHECK(CaptureWatch::JudgeStart(tick, start, 6, false) != Start::Missed);
}

TEST("capture start: a rerender takes no frame later than one after the start, and plays on to it from before")
{
    const std::uint32_t start = 50000;
    CHECK(CaptureWatch::JudgeStart(start, start, 1, true) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start + 1, start, 1, true) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start + 2, start, 1, true) == Start::Missed);
    CHECK(CaptureWatch::JudgeStart(start - 1, start, 1, true) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start - 4, start, 1, true) == Start::Wait);
    CHECK(CaptureWatch::JudgeStart(start - 500, start, 1, true) == Start::Missed);
    // at 60 fps a frame is 16 ms, the same for either
    CHECK(CaptureWatch::JudgeStart(start + 16, start, 16, true) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start + 17, start, 16, true) == Start::Missed);
    CHECK(CaptureWatch::JudgeStart(start + 32, start, 16, false) == Start::Record);
}

TEST("capture start: the window is a frame of the capture's own, whatever its framerate")
{
    const std::uint32_t start = 30000;
    // 60 fps: a frame is 16 ms
    CHECK(CaptureWatch::JudgeStart(start - 16, start, 16, false) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start - 17, start, 16, false) == Start::Wait);
    CHECK(CaptureWatch::JudgeStart(start + 16, start, 16, false) == Start::Record);
    // 5 fps: a frame is 200 ms, which is further than the film plays on from before the start
    CHECK(CaptureWatch::JudgeStart(start - 200, start, 200, false) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start - 201, start, 200, false) == Start::Missed);
    CHECK(CaptureWatch::JudgeStart(start + 400, start, 200, false) == Start::Record);
    CHECK(CaptureWatch::JudgeStart(start + 401, start, 200, false) == Start::Missed);
    // a step of nothing is a millisecond
    CHECK(CaptureWatch::JudgeStart(start - 2, start, 0, false) == Start::Wait);
    CHECK(CaptureWatch::JudgeStart(start - 1, start, 0, false) == Start::Record);
}

TEST("capture start: the film that is before the start gets there within the frames waited, any way it lands")
{
    // the capture's loop as CaptureManager::CaptureFrame runs it: a frame at a time, the film going on 1 ms a frame (the
    // least the game moves on), a multi-pass capture's settle frames drawn without a verdict (the film goes on during
    // them) and its passes begun again when a frame waits
    for (const bool multiPass : {false, true})
        for (const bool strict : {false, true})
        {
            const std::uint32_t settle = multiPass ? 2 : 0;
            const std::uint32_t step = multiPass ? 6 : 1;
            const std::uint32_t start = 40000;
            for (int landing = -100; landing <= 100; ++landing)
            {
                std::uint32_t tick = static_cast<std::uint32_t>(static_cast<int>(start) + landing);
                std::uint32_t slot = 0, frames = 0;
                bool recorded = false, missed = false;
                while (!recorded && !missed)
                {
                    const auto drawn = frames++;
                    if (multiPass && slot % (settle + 1) != settle)
                    {
                        ++slot;
                        ++tick;
                        continue;
                    }
                    auto verdict = CaptureWatch::JudgeStart(tick, start, step, strict);
                    if (verdict == Start::Wait && drawn >= CaptureWatch::GetStartWaitFrames(step))
                        verdict = Start::Missed;
                    if (verdict == Start::Wait)
                    {
                        slot = 0;
                        ++tick;
                        continue;
                    }
                    recorded = verdict == Start::Record;
                    missed = verdict == Start::Missed;
                }
                // the film where the first frame to write is: the settle frames before it went on
                const int first = landing + static_cast<int>(settle);
                const int latest = static_cast<int>(strict ? step : std::max(CaptureWatch::START_LATE_MS, 2 * step));
                if (first > latest)
                {
                    CHECK(missed);
                    continue;
                }
                // a film before the start is waited for, however far (up to the furthest the game plays on from)
                CHECK(recorded);
                const int at = static_cast<int>(tick) - static_cast<int>(start);
                // never a frame early by more than a step, and no later than where the film was left
                CHECK(at >= -static_cast<int>(step));
                CHECK(at <= std::max(first, 0));
            }
        }
}

TEST("capture start: a film that doesn't move isn't waited for for long")
{
    CHECK(CaptureWatch::GetStartWaitFrames(1) == CaptureWatch::START_WAIT_MS + 2 + 8);
    CHECK(CaptureWatch::GetStartWaitFrames(6) == CaptureWatch::START_WAIT_MS + 12 + 8);
    CHECK(CaptureWatch::GetStartWaitFrames(0) == CaptureWatch::GetStartWaitFrames(1));
    // more than the film needs to cover what it plays on from, at a millisecond a frame
    CHECK(CaptureWatch::GetStartWaitFrames(1) > CaptureWatch::START_WAIT_MS);
}

TEST("capture watch: a moving timeline goes on, one that stands still stops after the stall frames")
{
    CaptureWatch::Watch watch;
    // 50 fps: 20 ms a frame
    for (std::uint32_t tick = 1000; tick < 3000; tick += 20)
        CHECK(CaptureWatch::Advance(watch, tick, 34195, 250) == Stop::None);
    // held where it is: the frame that got there, then 249 frames that stay
    for (int i = 0; i < 250; i++)
        CHECK(CaptureWatch::Advance(watch, 3000, 34195, 250) == Stop::None);
    CHECK(CaptureWatch::Advance(watch, 3000, 34195, 250) == Stop::Stalled);
}

TEST("capture watch: the frames of the later passes don't move the timeline, and don't stop it by themselves")
{
    CaptureWatch::Watch watch;
    const auto stall = CaptureWatch::GetStallFrames(50, 3);
    // three passes: the timeline moves every third frame
    for (std::uint32_t frame = 0; frame < 3000; frame++)
        CHECK(CaptureWatch::Advance(watch, 1000 + frame / 3 * 20, 100000, stall) == Stop::None);
}

TEST("capture watch: a capture stops at the demo's end, where a frozen timeline is held")
{
    // intro_cinematic: the timeline ends at 34195; frozen, it is held at 34194
    CaptureWatch::Watch watch;
    CHECK(CaptureWatch::Advance(watch, 34000, 34195, 250) == Stop::None);
    CHECK(CaptureWatch::Advance(watch, 34194, 34195, 250) == Stop::DemoEnded);
    // no end known yet
    CaptureWatch::Watch unknown;
    CHECK(CaptureWatch::Advance(unknown, 0, 0, 250) == Stop::None);
}

TEST("capture watch: the toast says why and where")
{
    CHECK(CaptureWatch::Describe(Stop::DemoEnded, "0:10.80") == "Capture stopped at the demo's end, 0:10.80");
    CHECK(CaptureWatch::Describe(Stop::Stalled, "0:10.80") ==
          "Capture stopped at 0:10.80: the timeline didn't move for 5 s");
    CHECK(CaptureWatch::Describe(Stop::None, "0:10.80").empty());
}
