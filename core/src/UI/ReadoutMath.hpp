#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>

// The numbers behind the readouts a look draws over the view (UI/LookWidgets.hpp): a heading from the camera's yaw,
// its point of the compass and a clock, apart from ImGui so they can be tested
namespace IWXMVM::UI::ReadoutMath
{
    // A heading in degrees clockwise from north (0 to 360, 0 included, 360 never) from the game's yaw, which is 0 along
    // +X and grows toward +Y: the game's east and north, so a quarter turn less the yaw. (None for a yaw that is not a
    // number: north.)
    inline float HeadingFromYaw(float yawDegrees)
    {
        if (!std::isfinite(yawDegrees))
            return 0.0f;
        auto heading = std::fmod(90.0f - yawDegrees, 360.0f);
        if (heading < 0.0f)
            heading += 360.0f;
        return heading >= 360.0f ? 0.0f : heading;
    }

    // The point of the compass of a heading in degrees: "N", "NE", "E", "SE", "S", "SW", "W" or "NW", each 45 degrees
    // wide about its own heading (N from 337.5 up to 22.5)
    inline std::string Cardinal(float headingDegrees)
    {
        static constexpr std::array<const char*, 8> POINTS = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
        if (!std::isfinite(headingDegrees))
            return POINTS[0];
        auto heading = std::fmod(headingDegrees, 360.0f);
        if (heading < 0.0f)
            heading += 360.0f;
        return POINTS[static_cast<std::size_t>(std::floor(heading / 45.0f + 0.5f)) % POINTS.size()];
    }

    // Seconds as a clock: "0:07", "12:03", "1:02:03" (none before 0; a number that is not one, 0)
    inline std::string FormatClock(double seconds)
    {
        const auto whole = static_cast<std::int64_t>(std::clamp(std::isfinite(seconds) ? seconds : 0.0, 0.0, 1.0e9));
        const auto hours = whole / 3600, minutes = whole / 60 % 60, rest = whole % 60;
        return hours > 0 ? std::format("{}:{:02}:{:02}", hours, minutes, rest) : std::format("{}:{:02}", minutes, rest);
    }
}  // namespace IWXMVM::UI::ReadoutMath
