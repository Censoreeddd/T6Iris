#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/FisheyeFit.hpp"

namespace Fit = IWXMVM::Components::Lens::Fit;

namespace
{
    constexpr float WIDE = 16.0f / 9.0f;
    const float ASPECT = 1.0f / WIDE;
    const float WIDEST = std::tan(Fit::MAX_RENDER_HALF);

    // The farthest the fisheye's picture reads from the middle of the game's picture, as tan of half its width, found
    // by scanning every point of the picture (the corner's formula, checked another way)
    float ScannedTan(float fov, float aspect, bool circular)
    {
        const float half = Fit::Radians(fov) * 0.5f;
        const float unit = circular ? aspect : 1.0f;
        float need = 0.0f;
        constexpr int STEPS = 200;
        for (int j = 0; j <= STEPS; ++j)
            for (int i = 0; i <= STEPS; ++i)
            {
                const float x = -1.0f + 2.0f * i / STEPS, y = (-1.0f + 2.0f * j / STEPS) * aspect;
                const float r = std::sqrt(x * x + y * y);
                if (r <= 0.0f || (circular && r > unit))
                    continue;
                const float angle = 2.0f * std::asin(std::min(r / unit * std::sin(half * 0.5f), 0.9999f));
                const float t = std::tan(std::min(angle, Fit::LARGEST_ANGLE));
                need = std::max({need, t * std::abs(x) / r, t * std::abs(y) / r / aspect});
            }
        return need;
    }
}  // namespace

TEST("the picture a fisheye needs from the game: the corner's formula is what a scan of every point of it finds")
{
    for (const float aspect : {ASPECT, 0.75f, 9.0f / 21.0f, 1.0f})
        for (const float fov : {60.0f, 90.0f, 110.0f, 130.0f, 138.0f})
        {
            // (a fisheye wider than the game's picture can fill is never asked for: it is held to the limit first)
            if (fov > Fit::FillLimit(aspect, false, WIDEST))
                continue;
            const float scanned = ScannedTan(fov, aspect, false);
            CHECK_NEAR(Fit::NeededTan(fov, aspect, false), scanned, 0.002f * scanned);
        }
    // (a circular one: the circle's edge, at the top, is as far out as it reaches, or across for a tall picture)
    for (const float aspect : {ASPECT, 0.75f, 1.0f, 1.25f})
        for (const float fov : {60.0f, 100.0f, 140.0f})
        {
            const float scanned = ScannedTan(fov, aspect, true);
            CHECK_NEAR(Fit::NeededTan(fov, aspect, true), scanned, 0.003f * scanned);
        }
}

TEST("a wider fisheye needs more of the game's picture, a circular one the picture's height to hold the circle")
{
    float last = 0.0f;
    for (float fov = 60.0f; fov <= 138.0f; fov += 6.0f)
    {
        const float needed = Fit::NeededTan(fov, ASPECT, false);
        CHECK(needed > last);
        last = needed;
    }
    // (the circle's edge is as far out above the middle as to the sides: tan of half the view, over the aspect)
    CHECK_NEAR(Fit::NeededTan(120.0f, ASPECT, true), std::tan(Fit::Radians(60.0f)) / ASPECT, 1e-4);
    // (a picture taller than it is wide: the part of the circle in it reaches as far, over the width)
    CHECK_NEAR(Fit::NeededTan(120.0f, 1.5f, true), std::tan(Fit::Radians(60.0f)) / 1.5f, 1e-4);
}

TEST("the widest fisheye a picture fills is the widest the game draws: no more, and one degree more is too wide")
{
    for (const float aspect : {ASPECT, 0.75f, 9.0f / 21.0f, 1.0f})
        for (const bool circular : {false, true})
        {
            const float limit = Fit::FillLimit(aspect, circular, WIDEST);
            CHECK(limit >= Fit::MIN_FOV && limit < Fit::MAX_FOV);
            CHECK(Fit::NeededTan(limit, aspect, circular) * Fit::FILL_MARGIN <= WIDEST * 1.0001f);
            CHECK(Fit::NeededTan(limit + 1.0f, aspect, circular) * Fit::FILL_MARGIN > WIDEST);
        }
    // 16:9, the game drawing 160 degrees across: a fisheye of 138 fills it, and a circular one of 145
    CHECK_NEAR(Fit::FillLimit(ASPECT, false, WIDEST), 138.2f, 0.3f);
    CHECK_NEAR(Fit::FillLimit(ASPECT, true, WIDEST), 145.0f, 0.3f);
    // the default field of view fills it with room to spare
    CHECK(130.0f < Fit::FillLimit(ASPECT, false, WIDEST));
}

TEST("a squarer picture fills a narrower fisheye, a wider one a wider, and a game that draws less holds less")
{
    CHECK(Fit::FillLimit(0.75f, false, WIDEST) < Fit::FillLimit(ASPECT, false, WIDEST));
    CHECK(Fit::FillLimit(9.0f / 21.0f, false, WIDEST) > Fit::FillLimit(ASPECT, false, WIDEST));
    CHECK(Fit::FillLimit(ASPECT, false, 2.0f) < Fit::FillLimit(ASPECT, false, WIDEST));
    CHECK(Fit::FillLimit(ASPECT, true, 2.0f) < Fit::FillLimit(ASPECT, true, WIDEST));
    // (a game that draws nothing wide still leaves a fisheye of something)
    CHECK(Fit::FillLimit(ASPECT, false, 0.0f) >= Fit::MIN_SHOWN);
}

TEST("the field of view shown is what was asked while the picture fills it, and what fills it when it is wider")
{
    for (const float fov : {60.0f, 100.0f, 130.0f, 138.0f})
        CHECK_NEAR(Fit::ShownFov(fov, ASPECT, false, WIDEST), fov, 1e-3);
    for (const float fov : {140.0f, 180.0f, 220.0f, 500.0f})
        CHECK_NEAR(Fit::ShownFov(fov, ASPECT, false, WIDEST), Fit::FillLimit(ASPECT, false, WIDEST), 1e-3);
    // (asked for less than the range: the range's least)
    CHECK_NEAR(Fit::ShownFov(10.0f, ASPECT, false, WIDEST), Fit::MIN_FOV, 1e-3);
    // the game's picture as drawn for the fisheye holds what is shown: the shown never needs more than it
    for (const float fov : {90.0f, 130.0f, 160.0f, 220.0f})
    {
        const float drawn = std::min(Fit::NeededTan(Fit::ShownFov(fov, ASPECT, false, WIDEST), ASPECT, false) * Fit::FILL_MARGIN, WIDEST);
        CHECK_NEAR(Fit::ShownFov(fov, ASPECT, false, drawn), Fit::ShownFov(fov, ASPECT, false, WIDEST), 0.01f);
    }
}

TEST("a fisheye never reads past the game's picture: the corners of the picture are inside it, with the margin")
{
    for (const float aspect : {ASPECT, 0.75f, 9.0f / 21.0f})
        for (const float asked : {100.0f, 130.0f, 160.0f, 220.0f})
        {
            const float shown = Fit::ShownFov(asked, aspect, false, WIDEST);
            const float drawn = std::min(Fit::NeededTan(shown, aspect, false) * Fit::FILL_MARGIN, WIDEST);
            // the farthest read, over the game's picture's half width, stays under where a fade at the edge would start
            CHECK(ScannedTan(shown, aspect, false) / drawn < 0.995f);
        }
}
