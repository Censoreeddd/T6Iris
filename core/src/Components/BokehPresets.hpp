#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <nlohmann/json.hpp>
#include "Types/Dof.hpp"

namespace IWXMVM::Components::BokehPresets
{
    // A bokeh preset is the lens and its bokeh as the Depth of Field section sets them: the kind (the lens, or the
    // cinematic bokeh) and these settings (the shape is a number of blades, 10 for the aperture image's), each by a
    // name that stays as it is and kept to the range its slider has. It leaves the focus (what the lens is on), the
    // depth of field's switch and the Blur section alone: they are the shot's, not the look's.
    struct Entry
    {
        const char* name;
        float Types::DoF::* setting;
        float min;
        float max;
    };

    inline constexpr std::array<Entry, 13> ENTRIES{{
        {"focalLength", &Types::DoF::focalLength, 10.0f, 300.0f},
        {"aperture", &Types::DoF::aperture, 1.0f, 22.0f},
        {"blurAmount", &Types::DoF::blurAmount, 0.0f, 4.0f},
        {"bokehShape", &Types::DoF::bokehBlades, 0.0f, 10.0f},
        {"bokehSize", &Types::DoF::bokehSize, 0.01f, 0.1f},
        {"highlights", &Types::DoF::bokehHighlights, 0.0f, 4.0f},
        {"swirl", &Types::DoF::bokehSwirl, 0.0f, 1.0f},
        {"ring", &Types::DoF::bokehRing, 0.0f, 1.0f},
        {"bokehXScale", &Types::DoF::bokehScaleX, 0.1f, 1.0f},
        {"bokehYScale", &Types::DoF::bokehScaleY, 0.1f, 1.0f},
        {"discBrightness", &Types::DoF::cinematicIntensity, 0.0f, 4.0f},
        {"discEdge", &Types::DoF::cinematicEdge, 0.0f, 1.0f},
        {"aberration", &Types::DoF::cinematicFringe, 0.0f, 1.0f},
    }};

    // The preset of the settings as they are now
    inline nlohmann::json ToJson(const Types::DoF& dof)
    {
        auto preset = nlohmann::json::object();
        preset["cinematic"] = dof.IsCinematic();
        for (const auto& entry : ENTRIES)
            preset[entry.name] = dof.*entry.setting;
        return preset;
    }

    // A preset put on the settings: what it holds, within the ranges (a number that isn't one, or a setting it lacks,
    // as a preset of an older version or one edited by hand might, leaves that setting as it is)
    inline void Apply(Types::DoF& dof, const nlohmann::json& preset)
    {
        if (!preset.is_object())
            return;
        for (const auto& entry : ENTRIES)
        {
            const auto found = preset.find(entry.name);
            if (found == preset.end() || !found->is_number())
                continue;
            const auto value = found->get<float>();
            if (std::isfinite(value))
                dof.*entry.setting = std::clamp(value, entry.min, entry.max);
        }
        // (the shape is a number of blades, none for round)
        dof.bokehBlades = std::round(dof.bokehBlades);
        if (const auto found = preset.find("cinematic"); found != preset.end() && found->is_boolean())
            dof.blurType = static_cast<float>(found->get<bool>() ? Types::DoF::BLUR_CINEMATIC : Types::DoF::BLUR_LENS);
    }

    // Whether the settings are the preset's already, to what a slider shows
    inline bool Matches(const Types::DoF& dof, const nlohmann::json& preset)
    {
        if (!preset.is_object())
            return false;
        auto applied = dof;
        Apply(applied, preset);
        for (const auto& entry : ENTRIES)
            if (std::abs(applied.*entry.setting - dof.*entry.setting) > 0.0001f)
                return false;
        return std::lround(applied.blurType) == std::lround(dof.blurType);
    }
}  // namespace IWXMVM::Components::BokehPresets
