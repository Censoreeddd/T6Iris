#pragma once
#include "Graphics/Weather.hpp"

// The weather's kinds, as the Weather section's buttons set them: every number each kind has, in one place so the section,
// the tests and the preview of the shader agree.
namespace IWXMVM::D3D11::Presets
{
    struct Preset
    {
        const char* name;
        const char* tip;
        Weather values;
    };
    inline const std::array<Preset, 8>& All()
    {
        static const std::array<Preset, 8> presets{{
            {"Rain", "A steady rain under a grey sky",
             {.amount = 1.6f, .speed = 520.0f, .wind = 40.0f, .windYaw = 180.0f, .size = 0.14f, .streak = 0.7f,
              .opacity = 0.5f, .color = {0.78f, 0.84f, 0.95f}, .dim = 0.5f, .mist = 0.35f,
              .mistColor = {0.58f, 0.63f, 0.7f}, .overcast = 0.45f, .wetness = 0.55f, .puddles = 0.35f,
              .splashes = 0.6f, .clouds = 0.85f, .cloudDark = 0.3f, .turbulence = 0.1f, .reflections = 0.7f, .lensRain = 0.3f}},
            {"Storm", "Heavy rain driven by the wind, dark and misty",
             {.amount = 3.6f, .speed = 640.0f, .wind = 220.0f, .windYaw = 180.0f, .size = 0.16f, .streak = 0.9f,
              .opacity = 0.55f, .color = {0.78f, 0.84f, 0.95f}, .dim = 0.45f, .mist = 1.0f,
              .mistColor = {0.5f, 0.55f, 0.62f}, .overcast = 0.75f, .lightning = 0.8f, .lightningEvery = 7.0f,
              .wetness = 0.9f, .puddles = 0.7f, .splashes = 1.0f, .clouds = 1.0f, .cloudDark = 0.85f,
              .turbulence = 0.2f, .reflections = 0.85f, .lensRain = 0.65f}},
            {"Snow", "Snow falling slowly, drifting a little",
             {.amount = 2.4f, .speed = 55.0f, .wind = 25.0f, .windYaw = 180.0f, .size = 0.5f, .streak = 0.0f,
              .sway = 5.0f, .opacity = 0.95f, .color = {1.0f, 1.0f, 1.0f}, .round = true, .dim = 0.85f,
              .lift = 0.9f, .mist = 0.45f, .mistColor = {0.8f, 0.84f, 0.9f}, .overcast = 0.3f, .cover = 0.6f,
              .coverColor = {0.92f, 0.95f, 1.0f}, .clouds = 0.9f, .cloudDark = 0.1f, .turbulence = 0.2f}},
            {"Blizzard", "Snow blown flat by a hard wind, the distance lost in white",
             {.amount = 4.0f, .speed = 100.0f, .wind = 420.0f, .windYaw = 180.0f, .size = 0.5f, .streak = 0.35f,
              .sway = 3.0f, .opacity = 0.9f, .color = {1.0f, 1.0f, 1.0f}, .round = true, .dim = 0.85f,
              .lift = 0.9f, .mist = 2.2f, .mistColor = {0.86f, 0.89f, 0.93f}, .overcast = 0.45f, .cover = 1.0f,
              .coverColor = {0.92f, 0.95f, 1.0f}, .clouds = 1.0f, .cloudDark = 0.2f, .turbulence = 0.7f}},
            {"Sandstorm", "Grit on a strong wind in an orange haze",
             {.amount = 4.0f, .speed = 15.0f, .wind = 650.0f, .windYaw = 180.0f, .size = 0.3f, .streak = 0.3f,
              .sway = 2.0f, .opacity = 0.45f, .color = {0.88f, 0.72f, 0.5f}, .round = true, .dim = 0.7f,
              .lift = 0.5f, .mist = 2.4f, .mistColor = {0.78f, 0.6f, 0.38f}, .overcast = 0.25f, .cover = 0.25f,
              .coverColor = {0.74f, 0.58f, 0.38f}, .clouds = 1.0f, .cloudDark = 0.35f, .turbulence = 1.0f}},
            {"Ash", "Ash falling through smoky air",
             {.amount = 2.5f, .speed = 40.0f, .wind = 70.0f, .windYaw = 180.0f, .size = 0.4f, .streak = 0.2f,
              .sway = 8.0f, .opacity = 0.75f, .color = {0.62f, 0.6f, 0.58f}, .round = true, .dim = 0.6f,
              .lift = 0.2f, .mist = 0.7f, .mistColor = {0.36f, 0.34f, 0.33f}, .overcast = 0.55f, .cover = 0.5f,
              .coverColor = {0.28f, 0.27f, 0.26f}, .clouds = 1.0f, .cloudDark = 0.6f, .turbulence = 0.5f}},
            {"Embers", "Glowing embers rising on the wind",
             {.amount = 1.4f, .speed = -80.0f, .wind = 90.0f, .windYaw = 180.0f, .size = 0.35f, .streak = 0.3f,
              .sway = 22.0f, .opacity = 1.0f, .color = {1.0f, 0.55f, 0.15f}, .glow = 1.0f, .round = true,
              .dim = 0.4f, .mist = 0.2f, .mistColor = {0.25f, 0.15f, 0.1f}, .overcast = 0.2f, .clouds = 0.5f,
              .cloudDark = 0.7f, .turbulence = 0.4f}},
            {"Mist", "No particles: a mist over the distance and a flat light",
             {.amount = 0.0f, .mist = 1.6f, .mistColor = {0.72f, 0.76f, 0.8f}, .overcast = 0.2f, .clouds = 0.75f,
              .cloudDark = 0.0f, .turbulence = 0.3f}},
        }};
        return presets;
    }
}  // namespace IWXMVM::D3D11::Presets
