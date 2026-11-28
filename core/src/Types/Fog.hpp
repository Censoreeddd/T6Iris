#pragma once
#include "StdInclude.hpp"

namespace IWXMVM::Types
{
    // The game's fog, as a map has it (T6's GfxWorldFog): where it begins, how far past that it hides half of what
    // is behind it, the height it lies at and how far above that it is half as thick, its colour and how much it
    // hides at its thickest, and towards a sun of its own (between two angles of it) another colour and opacity
    struct Fog
    {
        float start = 0.0f;
        float halfDistance = 5000.0f;
        float baseHeight = 0.0f;
        float halfHeight = 1000.0f;
        glm::vec3 color{0.5f, 0.5f, 0.5f};
        float opacity = 1.0f;
        glm::vec3 sunColor{0.5f, 0.5f, 0.5f};
        float sunOpacity = 0.0f;
        float sunPitch = 0.0f;
        float sunYaw = 0.0f;
        float sunInnerAngle = 0.0f;
        float sunOuterAngle = 0.0f;
        // how bright the two colours are: the game's picture is brighter than white can be, and a fog as bright
        // as a day's sky is several times its colour
        float brightness = 1.0f;
        float sunBrightness = 1.0f;
    };
}  // namespace IWXMVM::Types
