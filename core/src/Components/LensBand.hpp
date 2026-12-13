#pragma once
#include <algorithm>
#include <cmath>

// The lens blur's tilt shift and split diopter, each a line across the picture: the tilt shift keeps a band round the
// line sharp and blurs more the farther from it, whatever the depth; the split diopter has a second focus distance
// on one side of the line, with a soft seam between. The shader reads a line as three numbers (see Line) and works
// the rest out of them as these functions do (the shader's bandDistance, tiltBlurAt and diopterAt are their twins,
// and the renderer fills the shader's constants from them).
namespace IWXMVM::Components::LensBand
{
    // A line across the picture: the way it faces (a unit normal, x and y, in picture heights: across is in the
    // aspect's units) and how far its middle is along the normal from the picture's centre
    struct Line
    {
        float x = 0.0f;
        float y = 1.0f;
        float offset = 0.0f;
    };

    // The line at an angle (degrees: 0 level, above 0 turned counter-clockwise, so it rises to the right) and a position
    // across the picture (0 to 1: one edge of the picture along the line's normal to the other, 0.5 the middle)
    // `aspect`: the picture's width / height
    inline Line MakeLine(float angleDegrees, float position, float aspect)
    {
        const float angle = angleDegrees * 0.017453292519943295f;
        Line line{std::sin(angle), std::cos(angle), 0.0f};
        // (as far as the picture reaches along the normal from its middle)
        const float reach = 0.5f * (std::abs(line.x) * aspect + std::abs(line.y));
        line.offset = (std::clamp(position, 0.0f, 1.0f) - 0.5f) * 2.0f * reach;
        return line;
    }

    // How far a point of the picture (u across, v down, 0 to 1) is from the line, in picture heights: above 0 on the
    // side its normal points to (down for a level line)
    inline float DistanceFrom(const Line& line, float u, float v, float aspect)
    {
        return (u - 0.5f) * aspect * line.x + (v - 0.5f) * line.y - line.offset;
    }

    inline float SmoothStep(float low, float high, float value)
    {
        const float t = std::clamp((value - low) / (high - low), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    // The tilt shift as the shader has it: the band's line with half its sharp width, and the most it blurs (pixels)
    // with how far past the band's edge it takes to get there (picture heights)
    struct Tilt
    {
        Line line;
        float halfWidth = 0.1f;
        float blur = 0.0f;
        float softness = 0.3f;
    };

    // blur: 0 (none) to 1 (as far as the lens may blur, `maxRadius` pixels); width and softness as parts of the
    // picture's height
    inline Tilt MakeTilt(float blur, float position, float angle, float width, float softness, float maxRadius,
                         float aspect)
    {
        Tilt tilt;
        tilt.line = MakeLine(angle, position, aspect);
        tilt.halfWidth = std::clamp(width, 0.0f, 1.0f) * 0.5f;
        tilt.blur = std::clamp(blur, 0.0f, 1.0f) * std::max(maxRadius, 0.0f);
        tilt.softness = std::clamp(softness, 0.01f, 1.0f);
        return tilt;
    }

    // the blur (pixels) it adds at a point: none inside the band, growing smoothly to the most past its edges
    inline float TiltBlurAt(const Tilt& tilt, float u, float v, float aspect)
    {
        const float away = std::max(std::abs(DistanceFrom(tilt.line, u, v, aspect)) - tilt.halfWidth, 0.0f);
        const float t = std::clamp(away / tilt.softness, 0.0f, 1.0f);
        return tilt.blur * t * t * (3.0f - 2.0f * t);
    }

    // The split diopter as the shader has it: its line, half the seam's width, and the second focus distance
    struct Diopter
    {
        bool on = false;
        Line line;
        float halfSeam = 0.05f;
        float distance = 80.0f;
    };

    inline Diopter MakeDiopter(bool on, float position, float angle, float softness, float distance, float aspect)
    {
        Diopter diopter;
        // (a second focus at no distance is none)
        diopter.on = on && distance > 0.0f;
        diopter.line = MakeLine(angle, position, aspect);
        diopter.halfSeam = std::clamp(softness, 0.008f, 1.0f) * 0.5f;
        diopter.distance = std::max(distance, 0.001f);
        return diopter;
    }

    // how much of the second focus a point has, 0 to 1: all of it on the side the line's normal points to, none on the
    // other, a smooth step across the seam
    inline float DiopterAt(const Diopter& diopter, float u, float v, float aspect)
    {
        return SmoothStep(-diopter.halfSeam, diopter.halfSeam, DistanceFrom(diopter.line, u, v, aspect));
    }
}  // namespace IWXMVM::Components::LensBand
