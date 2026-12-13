#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/UndoHistory.hpp"
#include "Components/VisualsLogic.hpp"

using namespace IWXMVM;
namespace VisualsLogic = Components::VisualsLogic;
using VisualsLogic::Settings;
using Property = Types::KeyframeablePropertyType;

namespace
{
    // settings as a demo might start with them
    Settings MakeSettings()
    {
        Settings settings{};
        settings.dof = {false, 1.0f, 1000.0f, 5000.0f, 0.0f, 0.0f, 100.0f, 2.0f};
        settings.sunColor = glm::vec3(1.0f, 0.9f, 0.8f);
        settings.sunDirection = glm::vec3(-30.0f, 120.0f, 0.0f);
        settings.sunBrightness = 1.5f;
        settings.shadowDistance = 3300.0f;
        settings.surfaceDepth = true;
        settings.surfaceDepthAmount = 2.5f;
        settings.bumpStrength = 1.5f;
        settings.filmtweaks.enabled = true;
        settings.filmtweaks.brightness = 0.1f;
        settings.filmtweaks.contrast = 1.0f;
        settings.filmtweaks.desaturation = 0.2f;
        settings.filmtweaks.tintLight = glm::vec3(1.0f);
        settings.filmtweaks.tintDark = glm::vec3(1.0f);
        settings.hudInfo.show2DElements = true;
        settings.hudInfo.showPlayerHUD = true;
        settings.hudInfo.showKillfeed = true;
        return settings;
    }

    // the same with another map's sun
    Settings MakeOtherMap()
    {
        auto settings = MakeSettings();
        settings.sunColor = glm::vec3(0.5f, 0.6f, 0.7f);
        settings.sunDirection = glm::vec3(-60.0f, 20.0f, 0.0f);
        settings.sunBrightness = 2.0f;
        return settings;
    }

    std::vector<std::size_t> IndexOf(std::initializer_list<std::string_view> dvars)
    {
        std::vector<std::size_t> indices;
        const auto& settings = VisualsLogic::GetSettings();
        for (const auto dvar : dvars)
            indices.push_back(static_cast<std::size_t>(VisualsLogic::FindSetting(dvar) - settings.data()));
        return indices;
    }

    // every property, the campath's too
    std::vector<Property> AllProperties()
    {
        std::vector<Property> all;
        for (int i = 0; i <= static_cast<int>(Property::FilmtweakLightFeather); ++i)
            all.push_back(static_cast<Property>(i));
        return all;
    }
}  // namespace

TEST("every keyframeable property but the campath animates one setting of the Visuals tab")
{
    for (const auto property : AllProperties())
    {
        const auto count =
            std::ranges::count(VisualsLogic::GetSettings(), std::optional(property), &VisualsLogic::Setting::property);
        CHECK(count == (property == Property::CampathCamera ? 0 : 1));
    }
    // (names in presets are unique)
    for (const auto& setting : VisualsLogic::GetSettings())
        CHECK(VisualsLogic::FindSetting(setting.dvar) == &setting);
}

TEST("a property's value goes into the settings and comes out the same, a switch on from a half up")
{
    auto settings = MakeSettings();
    CHECK(VisualsLogic::SetValue(settings, Property::FilmtweakBrightness, Types::KeyframeValue(-0.25f)));
    CHECK(settings.filmtweaks.brightness == -0.25f);
    CHECK(VisualsLogic::GetValue(settings, Property::FilmtweakBrightness)->floatingPoint == -0.25f);

    CHECK(VisualsLogic::SetValue(settings, Property::FilmtweakTemperatureRanges,
                                 Types::KeyframeValue(glm::vec3(3000.0f, 6500.0f, 9000.0f))));
    CHECK(settings.filmtweaks.colorTemperatureRanges == glm::vec3(3000.0f, 6500.0f, 9000.0f));
    CHECK(VisualsLogic::GetValue(settings, Property::FilmtweakTemperatureRanges)->vector3 ==
          glm::vec3(3000.0f, 6500.0f, 9000.0f));

    CHECK(VisualsLogic::SetValue(settings, Property::SunLightColor, Types::KeyframeValue(glm::vec3(0.5f))));
    CHECK(settings.sunColor == glm::vec3(0.5f));
    CHECK(VisualsLogic::SetValue(settings, Property::FilmtweakMidEnd, Types::KeyframeValue(0.6f)));
    CHECK(settings.filmtweaks.midEnd == 0.6f);
    CHECK(VisualsLogic::SetValue(settings, Property::DepthOfFieldBias, Types::KeyframeValue(3.0f)));
    CHECK(settings.dof.bias == 3.0f);

    CHECK(VisualsLogic::SetValue(settings, Property::FilmtweakInvert, Types::KeyframeValue(0.6f)));
    CHECK(settings.filmtweaks.invert);
    CHECK(VisualsLogic::GetValue(settings, Property::FilmtweakInvert)->floatingPoint == 1.0f);
    CHECK(VisualsLogic::SetValue(settings, Property::FilmtweakInvert, Types::KeyframeValue(0.4f)));
    CHECK(!settings.filmtweaks.invert);
    CHECK(VisualsLogic::SetValue(settings, Property::DepthOfFieldEnabled, Types::KeyframeValue(1.0f)));
    CHECK(settings.dof.enabled);
    CHECK(VisualsLogic::SetValue(settings, Property::FilmtweakEnabled, Types::KeyframeValue(0.0f)));
    CHECK(!settings.filmtweaks.enabled);

    // the campath is no setting
    CHECK(!VisualsLogic::GetValue(settings, Property::CampathCamera));
    CHECK(!VisualsLogic::SetValue(settings, Property::CampathCamera, Types::KeyframeValue(1.0f)));
}

TEST("what changed between two settings, those with keys left out, and copied back one by one")
{
    const auto before = MakeSettings();
    auto after = before;
    after.filmtweaks.brightness = 0.5f;
    after.filmtweaks.hueRanges.y = 20.0f;
    after.hudInfo.showKillfeed = false;
    after.dof.farBlur = 4.0f;
    CHECK(VisualsLogic::GetChanged(before, after) ==
          IndexOf({"r_dof_farblur", "r_filmtweakbrightness", "r_filmtweakhue", "ui_hud_obituaries"}));
    // keys set what they animate: not a change of the settings
    const auto keyed = [](Property property) { return property == Property::FilmtweakBrightness; };
    CHECK(VisualsLogic::GetChanged(before, after, keyed) ==
          IndexOf({"r_dof_farblur", "r_filmtweakhue", "ui_hud_obituaries"}));
    CHECK(VisualsLogic::GetChanged(before, before).empty());

    // copying some of them back leaves the others
    auto copied = after;
    VisualsLogic::Copy(before, copied, IndexOf({"r_filmtweakhue", "ui_hud_obituaries"}));
    CHECK(copied.filmtweaks.hueRanges == before.filmtweaks.hueRanges);
    CHECK(copied.hudInfo.showKillfeed);
    CHECK(copied.filmtweaks.brightness == 0.5f);
    CHECK(copied.dof.farBlur == 4.0f);
    CHECK(VisualsLogic::GetChanged(before, copied) == IndexOf({"r_dof_farblur", "r_filmtweakbrightness"}));
}

TEST("a change is named as the undo history shows it")
{
    auto settings = MakeSettings();
    const auto describe = [&](std::initializer_list<std::string_view> dvars) {
        const auto indices = IndexOf(dvars);
        return VisualsLogic::DescribeChange(indices, settings);
    };
    CHECK(describe({"r_dof_farblur"}) == "change Far Blur");
    CHECK(describe({"r_filmtweakcolortemp"}) == "change Temperature");
    settings.filmtweaks.enabled = false;
    CHECK(describe({"r_filmtweakenable"}) == "turn Filmtweaks off");
    settings.dof.enabled = true;
    CHECK(describe({"r_dof_enable"}) == "turn Depth of Field on");
    settings.hudInfo.showKillfeed = false;
    CHECK(describe({"ui_hud_obituaries"}) == "hide Killfeed");
    // (a hardcore HUD is a hidden player HUD)
    settings.hudInfo.showPlayerHUD = true;
    CHECK(describe({"ui_hud_hardcore"}) == "show Player HUD");
    settings.hudInfo.showPlayerHUD = false;
    CHECK(describe({"ui_hud_hardcore"}) == "hide Player HUD");
    CHECK(describe({"r_dof_farblur", "r_dof_farend"}) == "change the visuals");
}

TEST("Black Ops' per range filmtweaks have controls only in games that report them")
{
    constexpr auto RANGES = Types::Features_FilmtweakRanges;
    constexpr auto NONE = Types::Features_None;
    CHECK(VisualsLogic::IsUsed(Property::FilmtweakTemperatureRanges, RANGES));
    CHECK(!VisualsLogic::IsUsed(Property::FilmtweakTemperatureRanges, NONE));
    // where the ranges meet only in a game that can move it
    CHECK(!VisualsLogic::IsUsed(Property::FilmtweakDarkFeather, RANGES));
    CHECK(VisualsLogic::IsUsed(Property::FilmtweakDarkFeather,
                               static_cast<Types::Features>(RANGES | Types::Features_FilmtweakRangeEdges)));
    CHECK(!VisualsLogic::IsUsed(Property::FilmtweakMidStart, NONE));
    CHECK(!VisualsLogic::IsUsed(Property::FilmtweakTintMid, NONE));
    CHECK(!VisualsLogic::IsUsed(Property::FilmtweakContrast, RANGES));
    CHECK(VisualsLogic::IsUsed(Property::FilmtweakContrast, NONE));
    // (Black Ops registers these dvars but never reads them)
    for (const auto property :
         {Property::FilmtweakBrightness, Property::FilmtweakDesaturation, Property::FilmtweakInvert})
    {
        CHECK(!VisualsLogic::IsUsed(property, RANGES));
        CHECK(VisualsLogic::IsUsed(property, NONE));
    }
    // (Black Ops II grades the ranges in the mod, which offers Brightness and Invert over them)
    constexpr auto RANGES_BRIGHTNESS = static_cast<Types::Features>(RANGES | Types::Features_FilmtweakBrightness);
    CHECK(VisualsLogic::IsUsed(Property::FilmtweakBrightness, RANGES_BRIGHTNESS));
    CHECK(VisualsLogic::IsUsed(Property::FilmtweakInvert, RANGES_BRIGHTNESS));
    CHECK(!VisualsLogic::IsUsed(Property::FilmtweakDesaturation, RANGES_BRIGHTNESS));
    for (const auto property : {Property::FilmtweakTintLight, Property::FilmtweakTintDark, Property::FilmtweakEnabled,
                                Property::DepthOfFieldEnabled, Property::SunLightColor})
    {
        CHECK(VisualsLogic::IsUsed(property, RANGES));
        CHECK(VisualsLogic::IsUsed(property, NONE));
    }
    // the Quality section's Shadow Distance only in a game that sets it
    CHECK(VisualsLogic::IsUsed(Property::ShadowDistance, Types::Features_ShadowQuality));
    CHECK(!VisualsLogic::IsUsed(Property::ShadowDistance, RANGES));
    // and Surface depth's only in a game that draws it
    for (const auto property : {Property::SurfaceDepth, Property::BumpStrength})
    {
        CHECK(VisualsLogic::IsUsed(property, Types::Features_SurfaceDepth));
        CHECK(!VisualsLogic::IsUsed(property, Types::Features_ShadowQuality));
    }
}

TEST("Surface depth's rows: On or Off, Depth and Bump strength in presets, the two numbers keyed")
{
    Settings settings;
    CHECK(!settings.surfaceDepth && settings.surfaceDepthAmount == 1.0f && settings.bumpStrength == 1.0f);
    const auto on = VisualsLogic::FindSetting("iris_surface");
    const auto depth = VisualsLogic::FindSetting("iris_surfacedepth");
    const auto bump = VisualsLogic::FindSetting("iris_bumpstrength");
    CHECK(on && depth && bump);
    if (!on || !depth || !bump)
        return;
    CHECK(on->kind == VisualsLogic::Kind::Switch && !on->property);
    CHECK(depth->property == Property::SurfaceDepth && bump->property == Property::BumpStrength);
    const float values[] = {1.0f, 2.5f, 1.5f};
    on->read(settings, &values[0]);
    depth->read(settings, &values[1]);
    bump->read(settings, &values[2]);
    CHECK(settings.surfaceDepth && settings.surfaceDepthAmount == 2.5f && settings.bumpStrength == 1.5f);
    CHECK(VisualsLogic::SetValue(settings, Property::SurfaceDepth, Types::KeyframeValue(3.0f)));
    CHECK(VisualsLogic::GetValue(settings, Property::SurfaceDepth)->floatingPoint == 3.0f);
    const std::size_t index = on - VisualsLogic::GetSettings().data();
    CHECK(VisualsLogic::DescribeChange(std::vector{index}, settings) == "turn Surface Depth on");
}

TEST("a slider's drag over many frames is one edit: the settings before it and after it")
{
    VisualsLogic::Edit edit;
    const auto keyed = [](Property property) { return property == Property::FilmtweakBrightness; };
    const auto start = MakeSettings();
    auto now = start;

    // a frame that changes nothing begins nothing
    CHECK(!edit.Track(now, now, keyed, std::nullopt));
    CHECK(!edit.IsOpen());

    // the drag: each frame moves it on
    auto frameStart = now;
    now.dof.farBlur = 2.0f;
    CHECK(edit.Track(frameStart, now, keyed, "change Far Blur"));
    CHECK(edit.IsOpen());
    for (const float blur : {3.0f, 4.0f, 5.0f})
    {
        frameStart = now;
        now.dof.farBlur = blur;
        // (a keyed setting the keys move meanwhile is theirs)
        now.filmtweaks.brightness += 0.1f;
        CHECK(!edit.Track(frameStart, now, keyed, "change something else"));
    }
    const auto step = edit.End(now);
    CHECK(!edit.IsOpen());
    CHECK(step.has_value());
    CHECK(step->label == "change Far Blur");
    CHECK(step->settings == IndexOf({"r_dof_farblur"}));
    CHECK(step->before.dof.farBlur == 1.0f);
    CHECK(step->after.dof.farBlur == 5.0f);

    // named after what it changed without a label
    frameStart = now;
    now.hudInfo.show2DElements = false;
    CHECK(edit.Track(frameStart, now, keyed, std::nullopt));
    CHECK(edit.End(now)->label == "hide 2D Elements");

    // dragged back to where it was: nothing to undo
    frameStart = now;
    now.dof.farEnd = 100.0f;
    edit.Track(frameStart, now, keyed, std::nullopt);
    frameStart = now;
    now.dof.farEnd = start.dof.farEnd;
    edit.Track(frameStart, now, keyed, std::nullopt);
    CHECK(!edit.End(now).has_value());
    CHECK(!edit.End(now).has_value());
}

TEST("an edit's step undoes and redoes only what it changed, and joins a key's edit of the same gesture")
{
    // the tab's settings and the history, as the Visuals tab keeps them
    auto visuals = MakeSettings();
    Components::UndoHistory history;
    VisualsLogic::Edit edit;
    const auto push = [&](const VisualsLogic::Edit::Step& step) {
        history.Push(
            step.label, [&visuals, step] { VisualsLogic::Copy(step.before, visuals, step.settings); },
            [&visuals, step] { VisualsLogic::Copy(step.after, visuals, step.settings); });
    };

    auto frameStart = visuals;
    visuals.filmtweaks.saturationRanges = glm::vec3(1.5f);
    edit.Track(frameStart, visuals, {}, "change Saturation");
    push(*edit.End(visuals));
    // something else changed meanwhile (keys followed, another step) stays as it is
    visuals.sunBrightness = 3.0f;
    CHECK(history.Undo() == "change Saturation");
    CHECK(visuals.filmtweaks.saturationRanges == glm::vec3(1.0f));
    CHECK(visuals.sunBrightness == 3.0f);
    CHECK(history.Redo() == "change Saturation");
    CHECK(visuals.filmtweaks.saturationRanges == glm::vec3(1.5f));

    // a control changing a keyed tint and an unkeyed one at once: the key's edit and the tab's are one step
    int keyChanges = 0;
    history.BeginGroup("change Tint");
    history.Push("change key", [&] { --keyChanges; }, [&] { ++keyChanges; });
    ++keyChanges;
    frameStart = visuals;
    visuals.filmtweaks.tintMid = glm::vec3(2.0f);
    CHECK(edit.Track(frameStart, visuals, {}, "change Tint"));
    history.BeginGroup("change Tint");
    // (the key's edit ends first, then the tab's)
    history.EndGroup();
    push(*edit.End(visuals));
    history.EndGroup();
    CHECK(history.GetUndoLabel() == "change Tint");
    CHECK(history.Undo() == "change Tint");
    CHECK(keyChanges == 0);
    CHECK(visuals.filmtweaks.tintMid == glm::vec3(1.0f));
    CHECK(history.GetUndoLabel() == "change Saturation");
}

TEST("every setting of the tab is in presets, as before: names, values and the colors' fourth value")
{
    const auto& settings = VisualsLogic::GetSettings();
    // Existing saved presets refer to these names. Adding a new control keeps older presets valid.
    static constexpr std::string_view presetNames[] = {
        "r_dof_enable", "r_dof_farblur", "r_dof_farstart", "r_dof_farend", "r_dof_nearblur",
        "r_dof_nearstart", "r_dof_nearend", "r_dof_bias", "r_dof_iris_blurtype", "r_blur_iris_type",
        "r_dof_iris_blurstrength", "r_dof_iris_blurangle", "r_dof_iris_blurcenterx", "r_dof_iris_blurcentery",
        "r_dof_iris_blurclearradius", "r_dof_iris_focusdistance", "r_dof_iris_focallength",
        "r_dof_iris_aperture", "r_dof_iris_bokehblades", "r_dof_iris_bokehhighlights",
        "r_dof_iris_bluramount", "r_dof_iris_bokehsize", "r_dof_iris_focusmode", "r_dof_iris_focuspointx",
        "r_dof_iris_focuspointy", "r_dof_iris_focussmoothing", "r_lighttweaksuncolor",
        "r_lighttweaksundirection", "r_lighttweaksunlight", "r_skyrotation", "r_filmtweakenable",
        "r_filmtweakbrightness", "r_filmtweakcontrast", "r_filmtweakdesaturation", "r_filmtweaklighttint",
        "r_filmtweakdarktint", "r_filmtweakinvert", "r_filmtweakcontrastranges", "r_filmtweaksaturation",
        "r_filmtweakhue", "r_filmtweakcolortemp", "r_filmtweakbleach", "r_filmtweakmidtint",
        "r_filmtweakmidstart", "r_filmtweakmidend", "r_filmtweakdarkfeather", "r_filmtweaklightfeather",
        "iris_shadowdistance", "iris_surface", "iris_surfacedepth", "iris_bumpstrength", "cg_draw2d",
        "ui_hud_hardcore", "cg_drawshellshock", "ui_drawcrosshair", "iwxmvm_ui_showscore",
        "iwxmvm_ui_showothertext", "iwxmvm_ui_showbloodoverlay", "ui_hud_obituaries", "g_teamcolor_allies",
        "g_teamcolor_axis",
    };
    for (const auto name : presetNames)
        CHECK(VisualsLogic::FindSetting(name) != nullptr);
    for (const auto& setting : settings)
        CHECK(VisualsLogic::FindSetting(setting.dvar) == &setting);
    // (the sky's rotation, Features_SkyRotation, keyed with the sun)
    CHECK(VisualsLogic::FindSetting("r_skyrotation")->valueCount == 1);
    CHECK(VisualsLogic::FindSetting(Types::KeyframeablePropertyType::SunSkyRotation) ==
          VisualsLogic::FindSetting("r_skyrotation"));
    // (the Quality section's Shadow Distance in units, and Surface depth's three rows, under names of the mod's: not
    // the game's dvars)
    CHECK(VisualsLogic::FindSetting("iris_shadowdistance")->valueCount == 1);
    CHECK(VisualsLogic::FindSetting(Types::KeyframeablePropertyType::ShadowDistance) ==
          VisualsLogic::FindSetting("iris_shadowdistance"));
    CHECK(VisualsLogic::FindSetting("r_lighttweaksuncolor")->valueCount == 4);
    CHECK(VisualsLogic::FindSetting("g_teamcolor_axis")->valueCount == 4);
    CHECK(VisualsLogic::FindSetting("r_filmtweaklighttint")->valueCount == 3);
    CHECK(VisualsLogic::FindSetting("r_filmtweakcolortemp")->valueCount == 3);
    CHECK(VisualsLogic::FindSetting("r_filmtweakbrightness")->valueCount == 1);

    // written and read back through the list: the same settings
    const auto original = MakeSettings();
    Settings read{};
    for (const auto& setting : settings)
    {
        std::array<float, 4> values{};
        setting.write(original, values.data());
        setting.read(read, values.data());
    }
    CHECK(VisualsLogic::GetChanged(original, read).empty());
}

TEST("Visuals: on a new map, what was changed stays and the rest takes the map's values (#80)")
{
    const auto lastDefaults = MakeSettings();
    const auto defaults = MakeOtherMap();

    // nothing changed: all of it is the new map's
    auto settings = lastDefaults;
    auto followed = VisualsLogic::FollowMap(settings, lastDefaults, defaults, {});
    CHECK(followed.sunColor == defaults.sunColor);
    CHECK(followed.sunDirection == defaults.sunDirection);
    CHECK(followed.sunBrightness == defaults.sunBrightness);

    // a colour changed stays, the other two rows of the Sun follow the map, the rest is left as it was
    settings.sunColor = glm::vec3(1.0f, 0.0f, 0.0f);
    settings.dof.farBlur = 9.0f;
    settings.hudInfo.showKillfeed = false;
    followed = VisualsLogic::FollowMap(settings, lastDefaults, defaults, {});
    CHECK(followed.sunColor == settings.sunColor);
    CHECK(followed.sunDirection == defaults.sunDirection);
    CHECK(followed.sunBrightness == defaults.sunBrightness);
    CHECK(followed.dof.farBlur == 9.0f);
    CHECK(!followed.hudInfo.showKillfeed);

    // what keys were setting isn't the user's: a demo's sun doesn't stay on the next map
    const auto keyed = [](Property property) { return property == Property::SunLightColor; };
    followed = VisualsLogic::FollowMap(settings, lastDefaults, defaults, keyed);
    CHECK(followed.sunColor == defaults.sunColor);
    CHECK(followed.dof.farBlur == 9.0f);

    // a setting back at the old map's value counts as not changed
    settings = lastDefaults;
    followed = VisualsLogic::FollowMap(settings, lastDefaults, lastDefaults, {});
    CHECK(VisualsLogic::GetChanged(followed, lastDefaults).empty());
}

TEST("Visuals: the Look tab's sections are saved by name, none open at first")
{
    namespace Logic = VisualsLogic;
    const std::vector<std::string> nothing;
    CHECK(Logic::ReadOpenSections(nothing).empty());
    const std::set sections = {Logic::Section::DepthOfField, Logic::Section::Sun};
    const auto names = Logic::WriteOpenSections(sections);
    // (in the tab's order)
    CHECK(names == std::vector<std::string>({"sun", "dof"}));
    CHECK(Logic::ReadOpenSections(names) == sections);
    // the Low Poly section, after Quality
    const std::set lowPoly = {Logic::Section::LowPoly, Logic::Section::Quality, Logic::Section::Filmtweaks};
    const auto lowPolyNames = Logic::WriteOpenSections(lowPoly);
    CHECK(lowPolyNames == std::vector<std::string>({"quality", "lowpoly", "filmtweaks"}));
    CHECK(Logic::ReadOpenSections(lowPolyNames) == lowPoly);
    // (every section has its own name)
    std::set<std::string> seen;
    for (const auto section : Logic::SECTIONS)
        CHECK(seen.insert(std::string(Logic::GetSectionName(section))).second);
    // what an older or newer version wrote is dropped
    const std::vector<std::string> unknown = {"sun", "nothing"};
    CHECK(Logic::ReadOpenSections(unknown).size() == 1);
}

TEST("Visuals: a key's row is in its section")
{
    namespace Logic = VisualsLogic;
    CHECK(Logic::GetSection(Property::SunLightBrightness) == Logic::Section::Sun);
    CHECK(Logic::GetSection(Property::DepthOfFieldFarBlur) == Logic::Section::DepthOfField);
    CHECK(Logic::GetSection(Property::ScreenBlurType) == Logic::Section::Blur);
    CHECK(Logic::GetSection(Property::DepthOfFieldBlurAngle) == Logic::Section::Blur);
    CHECK(Logic::GetSection(Property::DepthOfFieldBlurType) == Logic::Section::DepthOfField);
    CHECK(Logic::GetSection(Property::DepthOfFieldBlurAmount) == Logic::Section::DepthOfField);
    CHECK(Logic::GetSection(Property::FilmtweakTintMid) == Logic::Section::Filmtweaks);
    CHECK(Logic::GetSection(Property::ShadowDistance) == Logic::Section::Quality);
    CHECK(Logic::GetSection(Property::BumpStrength) == Logic::Section::Quality);
    // (not the tab's)
    CHECK(!Logic::GetSection(Property::CampathCamera).has_value());
}

TEST("Visuals: the Camera tab's Lens section shows the depth of field's rows and the lens flare's intensity")
{
    namespace Logic = VisualsLogic;
    CHECK(Logic::IsLensProperty(Property::DepthOfFieldEnabled));
    CHECK(Logic::IsLensProperty(Property::DepthOfFieldFarBlur));
    CHECK(Logic::IsLensProperty(Property::DepthOfFieldBias));
    CHECK(Logic::IsLensProperty(Property::DepthOfFieldBlurType));
    CHECK(Logic::IsLensProperty(Property::DepthOfFieldFocusDistance));
    CHECK(Logic::IsLensProperty(Property::DepthOfFieldFocalLength));
    CHECK(Logic::IsLensProperty(Property::DepthOfFieldAperture));
    CHECK(Logic::IsLensProperty(Property::DepthOfFieldBokehBlades));
    CHECK(Logic::IsLensProperty(Property::DepthOfFieldFocusMode));
    CHECK(Logic::IsLensProperty(Property::DepthOfFieldFocusSmoothing));
    CHECK(Logic::IsLensProperty(Property::LensFlareIntensity));
    // the Blur section stays in the Look tab, though its rows are kept in the depth of field's settings
    CHECK(!Logic::IsLensProperty(Property::ScreenBlurType));
    CHECK(!Logic::IsLensProperty(Property::DepthOfFieldBlurAngle));
    CHECK(!Logic::IsLensProperty(Property::DepthOfFieldBlurStrength));
    // and the rest of the Look tab, the camera's and the campath's
    CHECK(!Logic::IsLensProperty(Property::SunLightBrightness));
    CHECK(!Logic::IsLensProperty(Property::FilmtweakTintMid));
    CHECK(!Logic::IsLensProperty(Property::ShadowDistance));
    CHECK(!Logic::IsLensProperty(Property::CampathCamera));
    CHECK(!Logic::IsLensProperty(Property::CameraShakeIntensity));
}

TEST("Visuals: a closed section marks its keys and what isn't at its default")
{
    namespace Logic = VisualsLogic;
    const auto defaults = MakeSettings();
    auto settings = defaults;
    CHECK(!Logic::GetMarks(Logic::Section::Sun, settings, defaults, {}).changed);
    CHECK(!Logic::GetMarks(Logic::Section::Sun, settings, defaults, {}).keyed);

    settings.sunBrightness = 3.0f;
    auto marks = Logic::GetMarks(Logic::Section::Sun, settings, defaults, {});
    CHECK(marks.changed);
    CHECK(!marks.keyed);
    // (only in its own section)
    CHECK(!Logic::GetMarks(Logic::Section::DepthOfField, settings, defaults, {}).changed);

    // keyed, what keys set is a key's, not a change
    const auto keyed = [](Property property) { return property == Property::SunLightBrightness; };
    marks = Logic::GetMarks(Logic::Section::Sun, settings, defaults, keyed);
    CHECK(marks.keyed);
    CHECK(!marks.changed);
    CHECK(!Logic::GetMarks(Logic::Section::Filmtweaks, settings, defaults, keyed).keyed);

    // the HUD has no keys, and changes show
    settings = defaults;
    settings.hudInfo.showKillfeed = false;
    marks = Logic::GetMarks(Logic::Section::Hud, settings, defaults, keyed);
    CHECK(marks.changed);
    CHECK(!marks.keyed);
}

TEST("Visuals: the Sun's Brightness bar holds the map's own")
{
    CHECK(VisualsLogic::GetSunBrightnessMax(14.0f) == 28.0f);
    CHECK(VisualsLogic::GetSunBrightnessMax(13.0f) == 26.0f);
    // (a dim map keeps a bar to drag on)
    CHECK(VisualsLogic::GetSunBrightnessMax(1.0f) == 4.0f);
}

TEST("Visuals: the lens's tilt shift and split diopter are depth of field settings, each animated by its own property")
{
    namespace Logic = VisualsLogic;
    constexpr std::array NEW = {Property::DepthOfFieldTiltBlur,      Property::DepthOfFieldTiltPosition,
                                Property::DepthOfFieldTiltAngle,     Property::DepthOfFieldTiltWidth,
                                Property::DepthOfFieldTiltSoftness,  Property::DepthOfFieldDiopterEnabled,
                                Property::DepthOfFieldDiopterPosition, Property::DepthOfFieldDiopterAngle,
                                Property::DepthOfFieldDiopterSoftness, Property::DepthOfFieldDiopterDistance};
    for (const auto property : NEW)
    {
        CHECK(std::ranges::count(Logic::GetSettings(), std::optional(property), &Logic::Setting::property) == 1);
        CHECK(Logic::GetSection(property) == Logic::Section::DepthOfField);
        CHECK(Logic::IsLensProperty(property));
        const auto* setting = Logic::FindSetting(property);
        CHECK(setting != nullptr);
        if (setting)
        {
            // (a project saves each by its dvar's name with the depth of field's, not the Blur section's)
            CHECK(setting->dvar.starts_with("r_dof_iris_"));
            CHECK(!setting->dvar.starts_with("r_dof_iris_blur"));
            CHECK(Logic::FindSetting(setting->dvar) == setting);
        }
        // only in a game with the mod's lens blur
        constexpr auto LENS = static_cast<Types::Features>(Types::Features_ScreenBlur | Types::Features_LensBlur);
        CHECK(Logic::IsUsed(property, LENS));
        CHECK(!Logic::IsUsed(property, Types::Features_None));
        CHECK(!Logic::IsUsed(property, Types::Features_ScreenBlur));
        CHECK(!Logic::IsUsed(property, Types::Features_LensBlur));
    }

    // none is on to begin with: a project from before has the lens as it was
    const auto fresh = MakeSettings();
    CHECK(fresh.dof.tiltBlur == 0.0f);
    CHECK(!fresh.dof.diopter);

    auto settings = fresh;
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldTiltBlur, Types::KeyframeValue(0.7f)));
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldTiltPosition, Types::KeyframeValue(0.3f)));
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldTiltAngle, Types::KeyframeValue(-20.0f)));
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldTiltWidth, Types::KeyframeValue(0.15f)));
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldTiltSoftness, Types::KeyframeValue(0.4f)));
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldDiopterPosition, Types::KeyframeValue(0.6f)));
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldDiopterAngle, Types::KeyframeValue(-90.0f)));
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldDiopterSoftness, Types::KeyframeValue(0.25f)));
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldDiopterDistance, Types::KeyframeValue(35.0f)));
    CHECK(settings.dof.tiltBlur == 0.7f);
    CHECK(settings.dof.tiltPosition == 0.3f);
    CHECK(settings.dof.tiltAngle == -20.0f);
    CHECK(settings.dof.tiltWidth == 0.15f);
    CHECK(settings.dof.tiltSoftness == 0.4f);
    CHECK(settings.dof.diopterPosition == 0.6f);
    CHECK(settings.dof.diopterAngle == -90.0f);
    CHECK(settings.dof.diopterSoftness == 0.25f);
    CHECK(settings.dof.diopterDistance == 35.0f);
    CHECK(Logic::GetValue(settings, Property::DepthOfFieldTiltAngle)->floatingPoint == -20.0f);
    CHECK(Logic::GetValue(settings, Property::DepthOfFieldDiopterDistance)->floatingPoint == 35.0f);

    // the split diopter's switch is on from a half up, as the others' are
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldDiopterEnabled, Types::KeyframeValue(0.6f)));
    CHECK(settings.dof.diopter);
    CHECK(Logic::GetValue(settings, Property::DepthOfFieldDiopterEnabled)->floatingPoint == 1.0f);
    CHECK(Logic::SetValue(settings, Property::DepthOfFieldDiopterEnabled, Types::KeyframeValue(0.4f)));
    CHECK(!settings.dof.diopter);

    // each shows as a change from the defaults, and only its own
    const auto changed = Logic::GetChanged(fresh, settings, {});
    CHECK(changed.size() == 9);
    // and every one is in the section's marks
    CHECK(Logic::GetMarks(Logic::Section::DepthOfField, settings, fresh, {}).changed);
    CHECK(!Logic::GetMarks(Logic::Section::Sun, settings, fresh, {}).changed);

    // a preset names them, and a preset that doesn't (from a version before) leaves them as they are
    auto copy = fresh;
    for (const auto index : changed)
        Logic::GetSettings()[index].read(copy, std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f}.data());
    CHECK(copy.dof.tiltBlur == 1.0f);
    CHECK(copy.dof.diopterDistance == 1.0f);
}
