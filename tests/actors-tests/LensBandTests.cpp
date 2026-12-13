#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/LensBand.hpp"

using namespace IWXMVM;
namespace Band = IWXMVM::Components::LensBand;

namespace
{
    constexpr float ASPECT = 16.0f / 9.0f;
    constexpr float MAX_BLUR = 40.0f;

    Band::Tilt Level(float blur = 1.0f, float position = 0.5f, float angle = 0.0f, float width = 0.2f,
                     float softness = 0.3f)
    {
        return Band::MakeTilt(blur, position, angle, width, softness, MAX_BLUR, ASPECT);
    }
}  // namespace

TEST("a line is a normal and a place along it: level at 0 degrees, its position from one edge to the other")
{
    const auto level = Band::MakeLine(0.0f, 0.5f, ASPECT);
    CHECK_NEAR(level.x, 0.0f, 1e-6);
    CHECK_NEAR(level.y, 1.0f, 1e-6);
    CHECK_NEAR(level.offset, 0.0f, 1e-6);
    // (a level line runs from the top, half a picture up, to the bottom)
    CHECK_NEAR(Band::MakeLine(0.0f, 0.0f, ASPECT).offset, -0.5f, 1e-6);
    CHECK_NEAR(Band::MakeLine(0.0f, 1.0f, ASPECT).offset, 0.5f, 1e-6);
    // an upright one from the left edge to the right, which is as wide as the picture is across
    const auto upright = Band::MakeLine(90.0f, 1.0f, ASPECT);
    CHECK_NEAR(upright.x, 1.0f, 1e-6);
    CHECK_NEAR(upright.y, 0.0f, 1e-6);
    CHECK_NEAR(upright.offset, 0.5f * ASPECT, 1e-5);
    // a position out of the picture is at its edge
    CHECK_NEAR(Band::MakeLine(0.0f, 3.0f, ASPECT).offset, 0.5f, 1e-6);
    CHECK_NEAR(Band::MakeLine(0.0f, -3.0f, ASPECT).offset, -0.5f, 1e-6);
}

TEST("a line's distance is in picture heights, above 0 on the side its normal points to: below, for a level line")
{
    const auto line = Band::MakeLine(0.0f, 0.5f, ASPECT);
    CHECK_NEAR(Band::DistanceFrom(line, 0.3f, 0.5f, ASPECT), 0.0f, 1e-6);
    CHECK_NEAR(Band::DistanceFrom(line, 0.9f, 0.5f, ASPECT), 0.0f, 1e-6);
    CHECK_NEAR(Band::DistanceFrom(line, 0.3f, 0.8f, ASPECT), 0.3f, 1e-6);
    CHECK_NEAR(Band::DistanceFrom(line, 0.3f, 0.1f, ASPECT), -0.4f, 1e-6);
    // across the picture is counted in heights too: the upright line's distance from the edge
    const auto upright = Band::MakeLine(90.0f, 0.5f, ASPECT);
    CHECK_NEAR(Band::DistanceFrom(upright, 1.0f, 0.5f, ASPECT), 0.5f * ASPECT, 1e-5);
    CHECK_NEAR(Band::DistanceFrom(upright, 0.0f, 0.5f, ASPECT), -0.5f * ASPECT, 1e-5);
}

TEST("an angle above 0 turns the line counter-clockwise: it rises to the right")
{
    const float angle = 30.0f;
    const auto line = Band::MakeLine(angle, 0.5f, ASPECT);
    // a step to the right by du along the line goes up by du * aspect * tan(angle) in picture heights
    const float du = 0.1f;
    const float dv = -du * ASPECT * std::tan(angle * 0.017453292519943295f);
    CHECK_NEAR(Band::DistanceFrom(line, 0.5f + du, 0.5f + dv, ASPECT), 0.0f, 1e-5);
    // and the other way round it does not lie on the line (it would for a line falling to the right)
    CHECK(std::abs(Band::DistanceFrom(line, 0.5f + du, 0.5f - dv, ASPECT)) > 0.05f);
    // the line moved by its position stays parallel
    const auto moved = Band::MakeLine(angle, 0.8f, ASPECT);
    CHECK_NEAR(Band::DistanceFrom(moved, 0.5f + du, 0.5f + dv, ASPECT),
               Band::DistanceFrom(moved, 0.5f, 0.5f, ASPECT), 1e-5);
}

TEST("the tilt shift is sharp in its band and blurs more past its edges, up to the most, alike on both sides")
{
    const auto tilt = Level();
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.5f, 0.5f, ASPECT), 0.0f, 1e-6);
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.1f, 0.45f, ASPECT), 0.0f, 1e-6);
    // (the band is 0.2 of the height wide: its edges are a tenth either side)
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.5f, 0.6f, ASPECT), 0.0f, 1e-4);
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.5f, 0.4f, ASPECT), 0.0f, 1e-4);
    // half way along the softness it has half the blur, and the ramp is a smooth step (slow at its ends)
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.5f, 0.6f + 0.15f, ASPECT), MAX_BLUR * 0.5f, 1e-3);
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.5f, 0.4f - 0.15f, ASPECT), MAX_BLUR * 0.5f, 1e-3);
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.5f, 0.6f + 0.075f, ASPECT), MAX_BLUR * 0.15625f, 1e-3);
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.5f, 0.6f + 0.225f, ASPECT), MAX_BLUR * 0.84375f, 1e-3);
    // past it, the most
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.5f, 0.6f + 0.3f, ASPECT), MAX_BLUR, 1e-3);
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.5f, 1.0f, ASPECT), MAX_BLUR, 1e-3);
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.5f, 0.0f, ASPECT), MAX_BLUR, 1e-3);
    // never less going away from the band
    float before = 0.0f;
    for (int i = 0; i <= 50; ++i)
    {
        const float v = 0.5f + 0.5f * static_cast<float>(i) / 50.0f;
        const float blur = Band::TiltBlurAt(tilt, 0.5f, v, ASPECT);
        CHECK(blur >= before - 1e-5f);
        CHECK(blur <= MAX_BLUR + 1e-4f);
        before = blur;
    }
    // and the same across a level band (the blur doesn't depend on the depth, or on where across)
    CHECK_NEAR(Band::TiltBlurAt(tilt, 0.05f, 0.9f, ASPECT), Band::TiltBlurAt(tilt, 0.95f, 0.9f, ASPECT), 1e-6);
}

TEST("the tilt shift's amount, position, angle and width move its blur")
{
    // the amount: a part of the most the lens blurs; none at 0
    CHECK_NEAR(Band::TiltBlurAt(Level(0.5f), 0.5f, 1.0f, ASPECT), MAX_BLUR * 0.5f, 1e-3);
    for (int i = 0; i <= 20; ++i)
        CHECK_NEAR(Band::TiltBlurAt(Level(0.0f), 0.3f, static_cast<float>(i) / 20.0f, ASPECT), 0.0f, 1e-6);
    // the position: the band is where it was put
    const auto high = Level(1.0f, 0.2f);
    CHECK_NEAR(Band::TiltBlurAt(high, 0.5f, 0.2f, ASPECT), 0.0f, 1e-6);
    CHECK(Band::TiltBlurAt(high, 0.5f, 0.8f, ASPECT) > MAX_BLUR * 0.99f);
    // the angle: upright at 90, its band up and down the picture
    const auto upright = Level(1.0f, 0.5f, 90.0f);
    CHECK_NEAR(Band::TiltBlurAt(upright, 0.5f, 0.05f, ASPECT), 0.0f, 1e-5);
    CHECK_NEAR(Band::TiltBlurAt(upright, 0.5f, 0.95f, ASPECT), 0.0f, 1e-5);
    CHECK(Band::TiltBlurAt(upright, 0.05f, 0.5f, ASPECT) > MAX_BLUR * 0.99f);
    // a tilted band takes the diagonal: its blur is less than the most where a level one's would be
    const auto tilted = Level(1.0f, 0.5f, 30.0f);
    CHECK_NEAR(Band::TiltBlurAt(tilted, 0.5f, 0.5f, ASPECT), 0.0f, 1e-6);
    CHECK(Band::TiltBlurAt(tilted, 0.9f, 0.5f, ASPECT) > 1.0f);
    CHECK(Band::TiltBlurAt(tilted, 0.9f, 0.5f, ASPECT) != Band::TiltBlurAt(tilted, 0.1f, 0.5f, ASPECT));
    // the width: a wider band keeps more sharp
    CHECK_NEAR(Band::TiltBlurAt(Level(1.0f, 0.5f, 0.0f, 0.6f), 0.5f, 0.75f, ASPECT), 0.0f, 1e-4);
    CHECK(Band::TiltBlurAt(Level(1.0f, 0.5f, 0.0f, 0.1f), 0.5f, 0.75f, ASPECT) > 1.0f);
    // the softness: a sharper start gets to the most sooner
    CHECK(Band::TiltBlurAt(Level(1.0f, 0.5f, 0.0f, 0.2f, 0.1f), 0.5f, 0.75f, ASPECT) >
          Band::TiltBlurAt(Level(1.0f, 0.5f, 0.0f, 0.2f, 0.5f), 0.5f, 0.75f, ASPECT));
}

TEST("the tilt shift and the split diopter keep to their ranges and never divide by nothing")
{
    const auto edge = Band::MakeTilt(5.0f, 3.0f, 400.0f, -1.0f, 0.0f, -10.0f, 0.0001f);
    CHECK(edge.blur == 0.0f);
    CHECK(edge.softness >= 0.01f);
    CHECK(edge.halfWidth == 0.0f);
    CHECK(std::isfinite(Band::TiltBlurAt(edge, 0.3f, 0.3f, 1.0f)));
    const auto hard = Band::MakeTilt(1.0f, 0.5f, 0.0f, 0.0f, 0.0f, MAX_BLUR, ASPECT);
    for (int i = 0; i <= 100; ++i)
    {
        const float blur = Band::TiltBlurAt(hard, 0.5f, static_cast<float>(i) / 100.0f, ASPECT);
        CHECK(std::isfinite(blur));
        CHECK(blur >= 0.0f && blur <= MAX_BLUR + 1e-4f);
    }
    const auto seam = Band::MakeDiopter(true, 0.5f, 0.0f, 0.0f, 80.0f, ASPECT);
    CHECK(seam.halfSeam > 0.0f);
    for (int i = 0; i <= 100; ++i)
    {
        const float mask = Band::DiopterAt(seam, 0.5f, static_cast<float>(i) / 100.0f, ASPECT);
        CHECK(std::isfinite(mask));
        CHECK(mask >= 0.0f && mask <= 1.0f);
    }
}

TEST("the split diopter has its second focus on one side of its line with a soft seam between")
{
    const auto diopter = Band::MakeDiopter(true, 0.5f, 0.0f, 0.1f, 80.0f, ASPECT);
    CHECK(diopter.on);
    CHECK_NEAR(diopter.distance, 80.0f, 1e-6);
    // level: the lower side has it
    CHECK_NEAR(Band::DiopterAt(diopter, 0.5f, 0.9f, ASPECT), 1.0f, 1e-6);
    CHECK_NEAR(Band::DiopterAt(diopter, 0.5f, 0.1f, ASPECT), 0.0f, 1e-6);
    CHECK_NEAR(Band::DiopterAt(diopter, 0.5f, 0.5f, ASPECT), 0.5f, 1e-6);
    // the seam is a tenth of the height wide (a twentieth each side of the line)
    CHECK_NEAR(Band::DiopterAt(diopter, 0.5f, 0.55f, ASPECT), 1.0f, 1e-5);
    CHECK_NEAR(Band::DiopterAt(diopter, 0.5f, 0.45f, ASPECT), 0.0f, 1e-5);
    CHECK_NEAR(Band::DiopterAt(diopter, 0.5f, 0.525f, ASPECT), 0.84375f, 1e-4);  // smoothstep(0.75)
    float before = 0.0f;
    for (int i = 0; i <= 100; ++i)
    {
        const float mask = Band::DiopterAt(diopter, 0.5f, static_cast<float>(i) / 100.0f, ASPECT);
        CHECK(mask >= before - 1e-6f);
        before = mask;
    }
    // the angles: 90 the right side, -90 the left, 180 the upper
    const auto right = Band::MakeDiopter(true, 0.5f, 90.0f, 0.1f, 80.0f, ASPECT);
    CHECK_NEAR(Band::DiopterAt(right, 0.9f, 0.5f, ASPECT), 1.0f, 1e-6);
    CHECK_NEAR(Band::DiopterAt(right, 0.1f, 0.5f, ASPECT), 0.0f, 1e-6);
    CHECK_NEAR(Band::DiopterAt(right, 0.9f, 0.1f, ASPECT), 1.0f, 1e-6);
    const auto left = Band::MakeDiopter(true, 0.5f, -90.0f, 0.1f, 80.0f, ASPECT);
    CHECK_NEAR(Band::DiopterAt(left, 0.1f, 0.5f, ASPECT), 1.0f, 1e-6);
    CHECK_NEAR(Band::DiopterAt(left, 0.9f, 0.5f, ASPECT), 0.0f, 1e-6);
    const auto upper = Band::MakeDiopter(true, 0.5f, 180.0f, 0.1f, 80.0f, ASPECT);
    CHECK_NEAR(Band::DiopterAt(upper, 0.5f, 0.1f, ASPECT), 1.0f, 1e-5);
    CHECK_NEAR(Band::DiopterAt(upper, 0.5f, 0.9f, ASPECT), 0.0f, 1e-5);
    // the position moves the line: at 0.25 more of the picture is on the second side
    const auto moved = Band::MakeDiopter(true, 0.25f, 0.0f, 0.1f, 80.0f, ASPECT);
    CHECK_NEAR(Band::DiopterAt(moved, 0.5f, 0.3f, ASPECT), 1.0f, 1e-5);
    CHECK_NEAR(Band::DiopterAt(moved, 0.5f, 0.25f, ASPECT), 0.5f, 1e-6);
    // a wider seam is softer: the same place has less of the second focus
    const auto soft = Band::MakeDiopter(true, 0.5f, 0.0f, 0.6f, 80.0f, ASPECT);
    CHECK(Band::DiopterAt(soft, 0.5f, 0.6f, ASPECT) < Band::DiopterAt(diopter, 0.5f, 0.6f, ASPECT));
    // off, or at no distance, it is none
    CHECK(!Band::MakeDiopter(false, 0.5f, 0.0f, 0.1f, 80.0f, ASPECT).on);
    CHECK(!Band::MakeDiopter(true, 0.5f, 0.0f, 0.1f, 0.0f, ASPECT).on);
}
