#pragma once
#include "StdInclude.hpp"

namespace IWXMVM::Types
{
    // One of the game's dvars as a control shows it (the Look tab's Fog and Dvars sections): what kind of value it
    // has, the value now and the game's own, and the range the game allows
    struct DvarInfo
    {
        enum class Kind
        {
            Bool,
            Int,
            Float,
            Enum,    // one of options, by index
            Vector,  // count floats
            Color,   // count (3 or 4) floats, each 0 to 1, as a colour row has them
        };
        Kind kind = Kind::Float;
        int count = 1;
        std::array<float, 4> value{};
        std::array<float, 4> reset{};
        float min = 0.0f;
        float max = 1.0f;
        std::vector<std::string> options;
    };
}  // namespace IWXMVM::Types
