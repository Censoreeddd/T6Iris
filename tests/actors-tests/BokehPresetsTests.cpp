#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/BokehPresets.hpp"

using namespace IWXMVM;
namespace Presets = IWXMVM::Components::BokehPresets;

namespace
{
    // a look the way a person would have set it: not one setting at its default
    Types::DoF MadeLook()
    {
        Types::DoF dof;
        dof.blurType = static_cast<float>(Types::DoF::BLUR_CINEMATIC);
        dof.focalLength = 57.0f;
        dof.aperture = 3.5f;
        dof.blurAmount = 0.35f;
        dof.bokehBlades = 6.0f;
        dof.bokehSize = 0.029f;
        dof.bokehHighlights = 3.1f;
        dof.bokehSwirl = 0.2f;
        dof.bokehRing = 0.33f;
        dof.bokehScaleX = 0.45f;
        dof.bokehScaleY = 0.88f;
        dof.cinematicIntensity = 3.93f;
        dof.cinematicEdge = 0.98f;
        dof.cinematicFringe = 0.6f;
        return dof;
    }
}  // namespace

TEST("a bokeh preset put on other settings gives them the look, as it was")
{
    const auto look = MadeLook();
    const auto preset = Presets::ToJson(look);

    Types::DoF other;
    Presets::Apply(other, preset);
    for (const auto& entry : Presets::ENTRIES)
        CHECK(other.*entry.setting == look.*entry.setting);
    CHECK(other.IsCinematic());
    CHECK(Presets::Matches(other, preset));
}

TEST("a preset survives the config file's text")
{
    const auto look = MadeLook();
    const auto text = Presets::ToJson(look).dump();
    const auto preset = nlohmann::json::parse(text);

    Types::DoF other;
    Presets::Apply(other, preset);
    for (const auto& entry : Presets::ENTRIES)
        CHECK(other.*entry.setting == look.*entry.setting);
}

TEST("a preset leaves the focus, the switch and the Blur section alone")
{
    const auto preset = Presets::ToJson(MadeLook());

    Types::DoF dof;
    dof.enabled = true;
    dof.focusMode = static_cast<float>(Types::DoF::FOCUS_AUTO);
    dof.focusDistance = 123.0f;
    dof.focusPointX = 0.2f;
    dof.focusSmoothing = 0.9f;
    dof.autoFocusArea = 0.8f;
    dof.autoFocusSize = 0.3f;
    dof.autoFocusPeople = false;
    dof.screenBlur = 1.0f;
    dof.blurStrength = 0.2f;
    dof.farBlur = 4.0f;
    Presets::Apply(dof, preset);

    CHECK(dof.enabled);
    CHECK(dof.focusMode == static_cast<float>(Types::DoF::FOCUS_AUTO));
    CHECK(dof.focusDistance == 123.0f);
    CHECK(dof.focusPointX == 0.2f);
    CHECK(dof.focusSmoothing == 0.9f);
    CHECK(dof.autoFocusArea == 0.8f);
    CHECK(dof.autoFocusSize == 0.3f);
    CHECK(!dof.autoFocusPeople);
    CHECK(dof.screenBlur == 1.0f);
    CHECK(dof.blurStrength == 0.2f);
    CHECK(dof.farBlur == 4.0f);
}

TEST("a preset of the lens makes it the lens, one of the cinematic bokeh the cinematic bokeh")
{
    auto lens = MadeLook();
    lens.blurType = static_cast<float>(Types::DoF::BLUR_LENS);
    const auto lensPreset = Presets::ToJson(lens);
    const auto cinematicPreset = Presets::ToJson(MadeLook());

    Types::DoF dof;
    dof.blurType = static_cast<float>(Types::DoF::BLUR_CINEMATIC);
    Presets::Apply(dof, lensPreset);
    CHECK(dof.GetDepthBlur() == Types::DoF::BLUR_LENS);
    CHECK(!dof.IsCinematic());
    Presets::Apply(dof, cinematicPreset);
    CHECK(dof.IsCinematic());
}

TEST("a preset's numbers are kept to the sliders' ranges, and what isn't a number is left")
{
    auto preset = Presets::ToJson(MadeLook());
    preset["focalLength"] = 5000.0;
    preset["aperture"] = -3.0;
    preset["bokehXScale"] = 0.0;
    preset["discBrightness"] = "bright";
    preset["swirl"] = nullptr;
    preset["bokehShape"] = 4.4;

    Types::DoF dof;
    dof.cinematicIntensity = 2.0f;
    dof.bokehSwirl = 0.5f;
    Presets::Apply(dof, preset);

    CHECK(dof.focalLength == 300.0f);
    CHECK(dof.aperture == 1.0f);
    CHECK(dof.bokehScaleX == 0.1f);
    CHECK(dof.cinematicIntensity == 2.0f);
    CHECK(dof.bokehSwirl == 0.5f);
    CHECK(dof.bokehBlades == 4.0f);
}

TEST("a preset's shape may be the aperture image's (10 blades), and no more than that")
{
    Types::DoF dof;
    auto preset = Presets::ToJson(MadeLook());
    preset["bokehShape"] = 10;
    Presets::Apply(dof, preset);
    CHECK(dof.bokehBlades == 10.0f);
    CHECK(Presets::Matches(dof, preset));
    preset["bokehShape"] = 11.0;
    Presets::Apply(dof, preset);
    CHECK(dof.bokehBlades == 10.0f);
    preset["bokehShape"] = 9.6;
    Presets::Apply(dof, preset);
    CHECK(dof.bokehBlades == 10.0f);
    preset["bokehShape"] = 3;
    Presets::Apply(dof, preset);
    CHECK(dof.bokehBlades == 3.0f);
}

TEST("a preset that lacks settings, or isn't one, leaves the others as they are")
{
    nlohmann::json partial = nlohmann::json::object();
    partial["aperture"] = 1.8;

    Types::DoF dof;
    Presets::Apply(dof, partial);
    CHECK(dof.aperture == 1.8f);
    CHECK(dof.focalLength == Types::DoF{}.focalLength);
    CHECK(dof.blurType == Types::DoF{}.blurType);

    Types::DoF untouched;
    Presets::Apply(untouched, nlohmann::json());
    Presets::Apply(untouched, nlohmann::json::array({1, 2, 3}));
    Presets::Apply(untouched, nlohmann::json("text"));
    CHECK(untouched.aperture == Types::DoF{}.aperture);
    CHECK(!Presets::Matches(untouched, nlohmann::json()));
}

TEST("settings match a preset until one of them is moved a visible amount")
{
    const auto preset = Presets::ToJson(MadeLook());
    auto dof = MadeLook();
    CHECK(Presets::Matches(dof, preset));

    dof.aperture += 0.00002f;
    CHECK(Presets::Matches(dof, preset));
    dof.aperture += 0.1f;
    CHECK(!Presets::Matches(dof, preset));

    dof = MadeLook();
    dof.blurType = static_cast<float>(Types::DoF::BLUR_LENS);
    CHECK(!Presets::Matches(dof, preset));

    // (the focus isn't the preset's)
    dof = MadeLook();
    dof.focusDistance = 999.0f;
    dof.focusMode = static_cast<float>(Types::DoF::FOCUS_FOLLOW_POINT);
    CHECK(Presets::Matches(dof, preset));
}
