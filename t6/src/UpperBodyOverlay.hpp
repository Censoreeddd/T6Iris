#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace IWXMVM::T6::Props
{
    constexpr std::vector<std::uint16_t> GetBoneBranchMask(std::span<const std::uint16_t> bones,
                                                       std::span<const std::uint8_t> parents,
                                                       std::span<const std::uint16_t> roots)
    {
        std::vector<std::uint16_t> names;
        std::array<bool, 256> selected{};
        if (bones.size() > selected.size() || parents.size() > bones.size())
            return names;
        const auto firstChild = bones.size() - parents.size();
        for (std::size_t b = 0; b < bones.size(); ++b)
        {
            const std::size_t back = b < firstChild ? 0 : parents[b - firstChild];
            const bool inherits = back > 0 && back <= b && selected[b - back];
            selected[b] = inherits || std::ranges::find(roots, bones[b]) != roots.end();
            if (selected[b])
                names.push_back(bones[b]);
        }
        return names;
    }

    // Evaluate from the playhead so recording and scrubbing use the same blend.
    constexpr float OverlayBlend(std::uint32_t tick, std::uint32_t start,
                                 std::uint32_t duration, std::uint32_t fade)
    {
        if (tick < start || tick - start >= duration)
            return 0.0f;
        fade = std::min(fade, duration / 2);
        if (fade == 0)
            return 1.0f;

        const auto elapsed = tick - start;
        const auto edge = std::min(elapsed, duration - elapsed);
        const float amount = static_cast<float>(std::min(edge, fade)) / static_cast<float>(fade);
        return amount * amount * (3.0f - 2.0f * amount);
    }
}
