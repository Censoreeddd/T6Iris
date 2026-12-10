#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>

// The numbers behind the readouts a look draws over the view (UI/LookWidgets.hpp): a clock, apart from ImGui so it can
// be tested
namespace IWXMVM::UI::ReadoutMath
{
    // Seconds as a clock: "0:07", "12:03", "1:02:03" (none before 0; a number that is not one, 0)
    inline std::string FormatClock(double seconds)
    {
        const auto whole = static_cast<std::int64_t>(std::clamp(std::isfinite(seconds) ? seconds : 0.0, 0.0, 1.0e9));
        const auto hours = whole / 3600, minutes = whole / 60 % 60, rest = whole % 60;
        return hours > 0 ? std::format("{}:{:02}:{:02}", hours, minutes, rest) : std::format("{}:{:02}", minutes, rest);
    }
}  // namespace IWXMVM::UI::ReadoutMath
