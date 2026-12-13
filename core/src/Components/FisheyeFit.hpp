#pragma once
#include <algorithm>
#include <cmath>

// What a fisheye can show of the game's picture. The game draws a flat (rectilinear) picture and the fisheye is made
// of it: each point of the fisheye's picture reads the point of the game's picture that lies in its direction. The
// game's picture only holds so much (it is asked for at most MAX_RENDER_HALF off its middle across), so a fisheye wider
// than that picture can fill has nothing to read at its edges and corners, and shows black there. These say how wide the
// game must draw for a fisheye, and how wide a fisheye a picture of a given width can fill, for a picture of an aspect
// (its height / its width), or for a circular fisheye (the circle as wide as the picture is high).
namespace IWXMVM::Components::Lens::Fit
{
    inline constexpr float MAX_RENDER_HALF = 1.3962634f;  // 80 degrees: half the widest picture the game is asked for
    inline constexpr float FILL_MARGIN = 1.006f;          // drawn a hair wider than the corners need, so none fade
    inline constexpr float MIN_FOV = 60.0f;               // the fisheye's range, degrees across
    inline constexpr float MAX_FOV = 220.0f;
    inline constexpr float MIN_SHOWN = 10.0f;             // (all that a game's picture much narrower than that holds)
    inline constexpr float LARGEST_ANGLE = 1.5533f;       // 89 degrees: where the tangent is cut off

    inline float Radians(float degrees)
    {
        return degrees * 0.017453292519943295f;
    }

    inline float Degrees(float radians)
    {
        return radians * 57.29577951308232f;
    }

    // tan of half the picture the game must draw (across it) so a fisheye of this field of view across (degrees) has
    // something to read at every point: it is the corner of the picture that reads farthest out, or, for a circular
    // fisheye, the circle's edge (the circle is as high as the picture, so it is the picture's height that holds it)
    inline float NeededTan(float fov, float aspect, bool circular)
    {
        aspect = std::max(aspect, 0.01f);
        const float half = Radians(std::clamp(fov, MIN_SHOWN, MAX_FOV)) * 0.5f;
        if (circular)
            return std::tan(std::min(half, LARGEST_ANGLE)) / aspect;
        const float corner = std::sqrt(1.0f + aspect * aspect);
        const float angle = 2.0f * std::asin(std::min(corner * std::sin(half * 0.5f), 0.9999f));
        return std::tan(std::min(angle, LARGEST_ANGLE)) / corner;
    }

    // the widest field of view across (degrees) a game's picture of this width (tan of half of it) can fill: the
    // reverse of NeededTan, with the margin that picture is drawn wider by
    inline float FillLimit(float aspect, bool circular, float renderTan)
    {
        aspect = std::max(aspect, 0.01f);
        const float reach = std::max(renderTan, 0.0f) / FILL_MARGIN;
        float fov;
        if (circular)
        {
            fov = 2.0f * std::atan(reach * aspect);
        }
        else
        {
            const float corner = std::sqrt(1.0f + aspect * aspect);
            const float farthest = std::atan(reach * corner);
            fov = 4.0f * std::asin(std::min(std::sin(farthest * 0.5f) / corner, 1.0f));
        }
        return std::clamp(Degrees(fov), MIN_SHOWN, MAX_FOV);
    }

    // the field of view a fisheye shows: what was asked for, or less where the game's picture can't fill the picture
    // with it
    inline float ShownFov(float requested, float aspect, bool circular, float renderTan)
    {
        const float asked = std::clamp(requested, MIN_FOV, MAX_FOV);
        return std::clamp(std::min(asked, FillLimit(aspect, circular, renderTan)), MIN_SHOWN, MAX_FOV);
    }
}  // namespace IWXMVM::Components::Lens::Fit
