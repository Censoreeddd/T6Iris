#pragma once
#include "StdInclude.hpp"

namespace IWXMVM::Types
{
    // The game's fog, as its scripts set it (T6's setVolFog): where it begins, how far past that it hides half of
    // what is behind it, the height it lies at and how far above that it is half as thick, its colour and how
    // bright, and towards a sun of its own another colour between two angles; how much it hides at its thickest
    struct Fog
    {
        float start = 0.0f;
        float halfDistance = 5000.0f;
        float baseHeight = 0.0f;
        float halfHeight = 1000.0f;
        glm::vec3 color{0.5f, 0.5f, 0.5f};
        float brightness = 1.0f;
        glm::vec3 sunColor{0.0f};
        float sunPitch = 45.0f;  // degrees above the horizon
        float sunYaw = 0.0f;
        float sunInnerAngle = 0.0f;
        float sunOuterAngle = 0.0f;
        float opacity = 1.0f;
    };
}  // namespace IWXMVM::Types
