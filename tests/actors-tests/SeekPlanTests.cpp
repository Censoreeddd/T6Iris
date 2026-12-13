#include "StdInclude.hpp"
#include "Test.hpp"

#include "../../t6/src/SeekPlan.hpp"

using namespace IWXMVM::T6::SeekPlan;

// What a seek in the T6 theater decides without the game (t6/src/SeekPlan.hpp): how a jump back is sent (a restart of the
// film shows the game's "Preparing" screen, a restored snapshot doesn't) and how fast the film plays on to the time.
// The snapshot lists are the ones the game's log showed.

namespace
{
    using Ring = std::vector<std::int32_t>;

    // the film as the theater plays it: a frame of frameMs of the wall clock moves the film by that times the
    // timescale, and a snapshot is recorded as a frame ends 10 s or more of film after the last
    struct Film
    {
        double time = 722.0;
        Ring ring{722};
        float scale = 1.0f;
    };

    void Frame(Film& film, double frameMs)
    {
        film.time += frameMs * film.scale;
        const auto now = static_cast<std::int32_t>(film.time);
        if (now - film.ring.back() >= 10000)
            film.ring.push_back(now);
    }

    struct Played
    {
        std::int32_t landed = 0;
        double biggestStep = 0.0;
        int frames = 0;
        double seconds = 0.0;
    };

    // a seek forward as UpdateSeek runs it, a frame at a time: the speed for the next frame from what the last ones took
    template <typename Cost>
    Played SeekForward(Film& film, std::int32_t target, float slowest, Cost frameCost)
    {
        Played played;
        float msPerFrame = 16.0f;
        for (; played.frames < 100000; ++played.frames)
        {
            const auto remaining = target - static_cast<std::int32_t>(film.time);
            if (remaining <= 0)
                break;
            film.scale = ForwardScale(remaining, msPerFrame, slowest);
            const double cost = frameCost(played.frames);
            const double before = film.time;
            Frame(film, cost);
            const double step = film.time - before;
            played.biggestStep = std::max(played.biggestStep, step);
            played.seconds += cost / 1000.0;
            slowest = SlowFrame(slowest, static_cast<float>(cost));
            msPerFrame = std::clamp(static_cast<float>(step / film.scale), 1.0f, MAX_FRAME_MS);
        }
        played.landed = static_cast<std::int32_t>(film.time);
        return played;
    }
}  // namespace

TEST("seek plan: a jump back goes to a snapshot after the first, as before")
{
    // the first session's film: a snapshot every 10 s, and a time well after the second one
    const Ring played{850, 10881, 21034};
    CHECK(!NeedsRestart(played, 22273, 23273, true));
    CHECK(!NeedsRestart(played, 22273, 23273, false));
    CHECK(!NeedsRestart(played, 10881, 11881, true));
    // (between the second and the third, with nothing relied on of the first)
    CHECK(!NeedsRestart(played, 15000, 16000, false));
    CHECK(!NeedsRestart(played, 10881, 11881, false));
    // (before the second: from the first alone, as below)
    CHECK(NeedsRestart(played, 5000, 6000, true));
    CHECK(NeedsRestart(played, 5000, 6000, false));
}

TEST("seek plan: the first snapshot alone is gone to by demo_back for a time well after it")
{
    // the film of the log that showed the Preparing screen on every wrap of a looped range
    const Ring sparse{722, 36228};
    CHECK(!NeedsRestart(sparse, 22273, 23273, true));
    CHECK(NeedsRestart(sparse, 22273, 23273, false));
    CHECK(!NeedsRestart(sparse, 9622, 10622, true));
    // a time close to the first is the film's start, with it or without it
    CHECK(NeedsRestart(sparse, 584, 584, true));
    CHECK(NeedsRestart(sparse, 722 + FIRST_SNAPSHOT_MARGIN_MS - 1, 9000, true));
    CHECK(!NeedsRestart(sparse, 722 + FIRST_SNAPSHOT_MARGIN_MS, 9000, true));
    // only the first snapshot recorded so far
    const Ring one{722};
    CHECK(!NeedsRestart(one, 22273, 23273, true));
    CHECK(NeedsRestart(one, 3000, 4000, true));
    // the ring unreadable for the moment: a time far into the film is gone to by demo_back, a time near its start isn't
    const Ring none;
    CHECK(!NeedsRestart(none, 29000, 30000, true));
    CHECK(NeedsRestart(none, 4000, 5000, true));
    CHECK(NeedsRestart(none, 4000, RESTART_MAX_MS - 1, false));
}

TEST("seek plan: which jumps rely on the first snapshot")
{
    const Ring sparse{722, 36228};
    CHECK(RestoresFirstOnly(sparse, 22273));
    CHECK(!RestoresFirstOnly(sparse, 40000));
    CHECK(!RestoresFirstOnly(sparse, 3000));
    CHECK(!RestoresFirstOnly(Ring{}, 22273));
    CHECK(!RestoresFirstOnly(Ring{850, 10881, 21034}, 22273));
    CHECK(RestoresFirstOnly(Ring{722}, 9000));
}

TEST("seek plan: the slowest frame is taken at once and falls back as the frames after it are short")
{
    float slowest = 16.0f;
    slowest = SlowFrame(slowest, 500.0f);
    CHECK_NEAR(slowest, 500.0f, 0.001f);
    int frames = 0;
    while (slowest > 50.0f && frames < 1000)
    {
        slowest = SlowFrame(slowest, 16.0f);
        ++frames;
    }
    CHECK(frames > 20 && frames < 60);
    // never under the frame itself, and a gap that is not a frame (the game not running) is cut
    CHECK_NEAR(SlowFrame(10.0f, 40.0f), 40.0f, 0.001f);
    CHECK_NEAR(SlowFrame(0.0f, 60000.0f), MAX_FRAME_MS, 0.001f);
    CHECK_NEAR(SlowFrame(0.0f, -5.0f), 0.0f, 0.001f);
}

TEST("seek plan: the speed is up to 64 times while far, and down to a frame's step at the end")
{
    CHECK_NEAR(ForwardScale(100000, 16.0f, 16.0f), MAX_SEEK_SPEED, 0.001f);
    // 60 ms of film left is normal speed
    CHECK_NEAR(ForwardScale(60, 16.0f, 16.0f), 1.0f, 0.001f);
    // the last step lands on the time: the frame moves the film by the time left
    CHECK_NEAR(ForwardScale(8, 16.0f, 16.0f), 0.5f, 0.001f);
    CHECK_NEAR(ForwardScale(223, 150.0f, 150.0f), 223.0f / 150.0f, 0.001f);
    // never stopped
    CHECK(ForwardScale(1, 1000.0f, 1000.0f) >= MIN_SEEK_SCALE);
    for (std::int32_t remaining = 1; remaining < 200000; remaining += 37)
    {
        const float scale = ForwardScale(remaining, 16.0f, 40.0f);
        CHECK(scale >= MIN_SEEK_SCALE && scale <= MAX_SEEK_SPEED);
    }
}

TEST("seek plan: after a long frame the speed is held so that such a frame passes little of the film")
{
    // a frame as long as the slowest lately passes at most MAX_SEEK_STEP_MS
    for (const float slowest : {20.0f, 60.0f, 150.0f, 500.0f, 1000.0f})
    {
        const float scale = ForwardScale(500000, 16.0f, slowest);
        CHECK(scale * slowest <= MAX_SEEK_STEP_MS + 0.5f || scale <= 1.0f);
        CHECK(scale >= 1.0f);
    }
    CHECK_NEAR(ForwardScale(500000, 16.0f, 500.0f), 6.0f, 0.001f);
    CHECK_NEAR(ForwardScale(500000, 16.0f, 20.0f), MAX_SEEK_SPEED, 0.001f);
}

TEST("seek plan: a seek forward over short frames lands on the time and leaves snapshots on the way")
{
    Film film;
    const auto played = SeekForward(film, 23050, 40.0f, [](int) { return 16.0; });
    CHECK(played.landed >= 23050 && played.landed < 23050 + 60);
    // a snapshot after the first about every 10 s: the jump back for a wrap at 23.3 s has one to restore
    CHECK(film.ring.size() >= 3);
    CHECK(film.ring.size() >= 3 && film.ring[1] < 12000 && film.ring[2] < 23000);
    CHECK(!NeedsRestart(film.ring, 22273, 23273, false));
    CHECK(played.biggestStep <= 1100.0);
    // (fast: a second or two of the wall clock for 22 s of film)
    CHECK(played.seconds < 1.5);
}

TEST("seek plan: a seek that began after a jump goes carefully while the frames are long, then fast")
{
    Film film;
    // the first frames after a restart are long (the models made again), then short
    const auto cost = [](int frame) { return frame < 3 ? 400.0 : (frame < 12 ? 120.0 : 16.0); };
    const auto played = SeekForward(film, 23050, JUMP_FRAME_MS, cost);
    CHECK(played.landed >= 23050 && played.landed < 23050 + 400);
    // no step passes more than the cap makes of a frame as long as the slowest lately; the first is the estimate's
    CHECK(played.biggestStep <= MAX_SEEK_STEP_MS * 1.5 + 1.0);
    // the film wasn't gone through in a few steps: snapshots are left in it
    CHECK(film.ring.size() >= 3);
    CHECK(!NeedsRestart(film.ring, 22273, 23273, false));
}

TEST("seek plan: a long frame now and then keeps the steps near the cap")
{
    Film film;
    // every eighth frame takes 400 ms, the rest 16; one such frame has been seen already (the first of them can't be
    // known beforehand)
    const auto cost = [](int frame) { return frame % 8 == 7 ? 400.0 : 16.0; };
    const auto played = SeekForward(film, 45000, 400.0f, cost);
    CHECK(played.landed >= 45000 && played.landed < 45000 + 800);
    CHECK(played.biggestStep < MAX_SEEK_STEP_MS * 2.5);
    // a snapshot at least every 16 s or so over the whole way
    CHECK(film.ring.size() >= 4);
    for (std::size_t i = 1; i < film.ring.size(); ++i)
        CHECK(film.ring[i] - film.ring[i - 1] < 16000);
}

TEST("seek plan: the first long frame of a seek is not known beforehand")
{
    // at a speed of 64 over 16 ms frames a frame of 400 ms passes 25 s: the time is passed by the seek's own jump back
    Film film;
    const auto cost = [](int frame) { return frame == 7 ? 400.0 : 16.0; };
    const auto played = SeekForward(film, 12000, 40.0f, cost);
    CHECK(played.biggestStep > 20000.0);
    CHECK(played.landed > 12000 + 5000);
}

TEST("seek plan: without the cap the same long frame leaves the film in one step")
{
    // what happened in the game: a frame of 1.7 s at a speed of 20 passed 34 s, past the time and every snapshot slot
    Film film;
    film.time = 1929.0;
    film.ring = {722};
    film.scale = 20.0f;
    Frame(film, 1728.0);
    CHECK(film.time > 36000.0);
    CHECK(film.ring.size() == 2 && film.ring[1] > 36000);
    // with a jump's long frames taken as long, the speed at that frame is 10 and the film is at 19 s
    Film capped;
    capped.time = 1929.0;
    capped.ring = {722};
    capped.scale = ForwardScale(21000, 16.0f, JUMP_FRAME_MS);
    CHECK_NEAR(capped.scale, 10.0f, 0.001f);
    Frame(capped, 1728.0);
    CHECK(capped.time < 20000.0);
}
