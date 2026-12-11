#include "StdInclude.hpp"
#include "PreferencesConfiguration.hpp"

#include "UI/Styles.hpp"
#include "UI/StylesJson.hpp"

namespace IWXMVM
{
    PreferencesConfiguration::PreferencesConfiguration()
    {
    }

    void PreferencesConfiguration::Deserialize(const nlohmann::json& j)
    {
        if (!j.is_object())
        {
            throw std::runtime_error("Failed to deserialize preferences configuration: root node is not an object");
        }

        Configuration::ReadValueInto<bool>(j, NODE_SHOW_KEYBIND_HINTS, showKeybindHints);
        Configuration::ReadValueInto<std::string>(j, NODE_PALETTE, palette);
        if (j.contains(NODE_APPEARANCE) && j[NODE_APPEARANCE].is_object())
        {
            const auto& a = j[NODE_APPEARANCE];
            Configuration::ReadValueInto<std::uint32_t>(a, "customBackground", customBackground);
            Configuration::ReadValueInto<std::uint32_t>(a, "customText", customText);
            Configuration::ReadValueInto<std::uint32_t>(a, "customAccent", customAccent);
            Configuration::ReadValueInto<bool>(a, "playheadOwnColor", playheadOwnColor);
            Configuration::ReadValueInto<std::uint32_t>(a, "playheadColor", playheadColor);
            Configuration::ReadValueInto<float>(a, "rounding", uiRounding);
            Configuration::ReadValueInto<int>(a, "spacing", uiSpacing);
            Configuration::ReadValueInto<bool>(a, "borders", uiBorders);
            Configuration::ReadValueInto<bool>(a, "glass", uiGlass);
            Configuration::ReadValueInto<std::string>(a, "wallpaper", uiWallpaper);
            Configuration::ReadValueInto<std::uint32_t>(a, "glassColor", uiGlassColor);
            Configuration::ReadValueInto<std::uint32_t>(a, "glassBase", uiGlassBase);
            Configuration::ReadValueInto<std::string>(a, "font", uiFont);
            Configuration::ReadValueInto<std::string>(a, "style", uiStyle);
            Configuration::ReadValueInto<std::string>(a, "motion", uiMotion);
            Configuration::ReadValueInto<bool>(a, "toolStrip", uiToolStrip);
            Configuration::ReadValueInto<bool>(a, "readouts", uiReadouts);
            Configuration::ReadValueInto<bool>(a, "sceneList", uiSceneList);
            uiRounding = std::clamp(uiRounding, 0.0f, 1.0f);
            uiSpacing = std::clamp(uiSpacing, 0, 2);
            // (a look this version doesn't have, from a newer one, is Classic)
            if (!UI::Styles::IsKnown(uiStyle))
                uiStyle = UI::Styles::CLASSIC_ID;
            // (and a style of animation this version doesn't have follows the look)
            if (!UI::Motions::IsKnown(uiMotion))
                uiMotion = std::string(UI::Motions::AUTO_ID);
            // the colors changed in each built-in look: a number for each that was, none for the look's own
            uiTints = a.contains("tints") ? UI::Styles::TintsFromJson(a["tints"]) : UI::Styles::Tints{};
        }
        if (j.contains(NODE_GAME_MOD) && j[NODE_GAME_MOD].is_string())
            gameMod = j[NODE_GAME_MOD].get<std::string>();
        Configuration::ReadValueInto<float>(j, NODE_UI_SCALE, uiScale);
        if (j.contains(NODE_VIEW_LINES))
        {
            Configuration::ReadValueInto<float>(j[NODE_VIEW_LINES], "width", viewLineWidth);
            Configuration::ReadValueInto<float>(j[NODE_VIEW_LINES], "strength", viewLineStrength);
            Configuration::ReadValueInto<bool>(j[NODE_VIEW_LINES], "refined", viewRefined);
        }
        if (j.contains(NODE_LAYOUT) && j[NODE_LAYOUT].is_object())
        {
            Configuration::ReadValueInto<float>(j[NODE_LAYOUT], "panel", layoutPanel);
            Configuration::ReadValueInto<float>(j[NODE_LAYOUT], "timeline", layoutTimeline);
            Configuration::ReadValueInto<float>(j[NODE_LAYOUT], "timelineWithGraph", layoutTimelineWithGraph);
        }
        Configuration::ReadValueInto<bool>(j, NODE_SHOW_CAMPATH, showCampath);
        Configuration::ReadValueInto<bool>(j, NODE_SHOW_ACTOR_RINGS, showActorRings);
        Configuration::ReadValueInto<bool>(j, NODE_SHOW_ACTOR_PATHS, showActorPaths);
        Configuration::ReadValueInto<bool>(j, NODE_SHOW_SAFE_FRAMES, showSafeFrames);
        Configuration::ReadValueInto<bool>(j, NODE_DEVELOPER_TOOLS, developerTools);
        Configuration::ReadValueInto<bool>(j, NODE_SCENE_IN_FILM, sceneInFilm);
        Configuration::ReadValueInto<bool>(j, "effectsAfterReShade", effectsAfterReShade);
        Configuration::ReadValueInto<bool>(j, "reshadeAntiAliasedDepth", reshadeAntiAliasedDepth);
        Configuration::ReadValueInto<bool>(j, "hideGameSunFlare", hideGameSunFlare);
        Configuration::ReadValueInto<bool>(j, "campathLoadsAtCamera", campathLoadsAtCamera);
        Configuration::ReadValueInto<bool>(j, "bestModelDetail", bestModelDetail);
        Configuration::ReadValueInto<bool>(j, "extraCharacters", extraCharacters);
        Configuration::ReadValueInto<bool>(j, "campaignCharacters", campaignCharacters);
        Configuration::ReadValueInto<bool>(j, "zombieCharacters", zombieCharacters);
        Configuration::ReadValueInto<bool>(j, "civilianCharacters", civilianCharacters);
        Configuration::ReadValueInto<bool>(j, "movingFaces", movingFaces);
        Configuration::ReadValueInto<bool>(j, "showIntroLogo", showIntroLogo);
        Configuration::ReadValueInto<int>(j, "updateCheck", updateCheck);
        updateCheck = std::clamp(updateCheck, UPDATE_CHECK_ASK, UPDATE_CHECK_NEVER);
        Configuration::ReadValueInto<float>(j, "nearClip", nearClip);
        Configuration::ReadValueInto<int>(j, "compositionGuide", compositionGuide);
        Configuration::ReadValueInto<int>(j, "compositionGuideTurn", compositionGuideTurn);
        compositionGuide = std::clamp(compositionGuide, 0, 4);
        compositionGuideTurn &= 3;
        if (j.contains(NODE_GETTING_STARTED) && j[NODE_GETTING_STARTED].is_object())
        {
            Configuration::ReadValueInto<std::vector<std::string>>(j[NODE_GETTING_STARTED], "done", gettingStartedDone);
            Configuration::ReadValueInto<bool>(j[NODE_GETTING_STARTED], "hidden", gettingStartedHidden);
        }
        Configuration::ReadValueInto<float>(j, NODE_FREECAM_SPEED, freecamSpeed);
        Configuration::ReadValueInto<float>(j, NODE_FREECAM_MOUSE_SPEED, freecamMouseSpeed);
        Configuration::ReadValueInto<float>(j, NODE_ORBIT_ROTATION_SPEED, orbitRotationSpeed);
        Configuration::ReadValueInto<float>(j, NODE_ORBIT_MOVE_SPEED, orbitMoveSpeed);
        Configuration::ReadValueInto<float>(j, NODE_ORBIT_ZOOM_SPEED, orbitZoomSpeed);
        if (j.contains(NODE_AUTO_EASE) && j[NODE_AUTO_EASE].is_object())
        {
            Configuration::ReadValueInto<bool>(j[NODE_AUTO_EASE], "on", autoEase);
            Configuration::ReadValueInto<float>(j[NODE_AUTO_EASE], "start", autoEaseStart);
            Configuration::ReadValueInto<float>(j[NODE_AUTO_EASE], "end", autoEaseEnd);
            autoEaseStart = std::clamp(autoEaseStart, 0.0f, 1.0f);
            autoEaseEnd = std::clamp(autoEaseEnd, 0.0f, 1.0f);
            std::string nodes;
            Configuration::ReadValueInto<std::string>(j[NODE_AUTO_EASE], "nodes", nodes);
            autoEaseNodes =
                magic_enum::enum_cast<Types::AutoEaseNodes>(nodes).value_or(Types::AutoEaseNodes::FirstAndLast);
        }
        Configuration::ReadValueInto<std::filesystem::path>(j, NODE_CAPTURE_OUTPUT_DIRECTORY, captureOutputDirectory);
        Configuration::ReadValueInto<std::vector<std::filesystem::path>>(j, NODE_ADDITIONAL_DEMO_SEARCH_DIRECTORIES,
                                                                         additionalDemoSearchDirectories);
        Configuration::ReadValueInto<std::vector<std::filesystem::path>>(j, NODE_RECENT_VISUAL_PRESETS,
                                                                         recentVisualPresets);
        Configuration::ReadValueInto<std::vector<std::string>>(j, NODE_FAVORITE_DEATH_ANIMATIONS,
                                                               favoriteDeathAnimations);
        Configuration::ReadValueInto<std::vector<std::string>>(j, NODE_FAVORITE_ACTOR_ANIMATIONS,
                                                               favoriteActorAnimations);
        Configuration::ReadValueInto<std::vector<std::string>>(j, NODE_FAVORITE_CHARACTERS, favoriteCharacters);
        Configuration::ReadValueInto<std::vector<std::string>>(j, NODE_RECENT_ACTOR_ANIMATIONS, recentActorAnimations);
        Configuration::ReadValueInto<std::vector<std::string>>(j, NODE_FAVORITE_EFFECTS, favoriteEffects);
        Configuration::ReadValueInto<std::vector<std::string>>(j, NODE_RECENT_EFFECTS, recentEffects);
        Configuration::ReadValueInto<std::vector<std::string>>(j, NODE_RECENT_PROPS, recentProps);
        Configuration::ReadValueInto<std::vector<std::string>>(j, NODE_ACTORS_ADVANCED, actorsAdvancedOpen);
        Configuration::ReadValueInto<std::vector<std::string>>(j, NODE_LOOK_SECTIONS_OPEN, lookSectionsOpen);
        Configuration::ReadValueInto<std::vector<std::string>>(j, NODE_PANEL_SECTIONS_CLOSED, panelSectionsClosed);
        Configuration::ReadValueInto<nlohmann::json>(j, NODE_ACTOR_PRESETS, actorPresets);
        if (!actorPresets.is_object())
            actorPresets = nlohmann::json::object();
        Configuration::ReadValueInto<nlohmann::json>(j, NODE_BOKEH_PRESETS, bokehPresets);
        if (!bokehPresets.is_object())
            bokehPresets = nlohmann::json::object();
        Configuration::ReadValueInto<nlohmann::json>(j, NODE_RELOAD_PROFILES, reloadProfiles);
        if (!reloadProfiles.is_object())
            reloadProfiles = nlohmann::json::object();
        Configuration::ReadValueInto<nlohmann::json>(j, NODE_QUALITY, quality);
        if (!quality.is_object())
            quality = nlohmann::json::object();
        Configuration::ReadValueInto<nlohmann::json>(j, NODE_HIDDEN_MAP_EFFECTS, hiddenMapEffects);
        if (!hiddenMapEffects.is_object())
            hiddenMapEffects = nlohmann::json::object();
        Configuration::ReadValueInto<nlohmann::json>(j, "lighting", lighting);
        if (!lighting.is_object())
            lighting = nlohmann::json::object();
        Configuration::ReadValueInto<nlohmann::json>(j, "weather", weather);
        if (!weather.is_object())
            weather = nlohmann::json::object();
    }

    void PreferencesConfiguration::Serialize(nlohmann::json& j) const
    {
        j[NODE_SHOW_KEYBIND_HINTS] = showKeybindHints;
        j[NODE_PALETTE] = palette;
        j[NODE_APPEARANCE] = {{"customBackground", customBackground},
                              {"customText", customText},
                              {"customAccent", customAccent},
                              {"playheadOwnColor", playheadOwnColor},
                              {"playheadColor", playheadColor},
                              {"rounding", uiRounding},
                              {"spacing", uiSpacing},
                              {"borders", uiBorders},
                              {"glass", uiGlass},
                              {"wallpaper", uiWallpaper},
                              {"glassColor", uiGlassColor},
                              {"glassBase", uiGlassBase},
                              {"font", uiFont},
                              {"style", uiStyle},
                              {"motion", uiMotion},
                              {"toolStrip", uiToolStrip},
                              {"readouts", uiReadouts},
                              {"sceneList", uiSceneList}};
        // (only the colors that were changed)
        if (const auto tints = UI::Styles::TintsToJson(uiTints); !tints.empty())
            j[NODE_APPEARANCE]["tints"] = tints;
        if (gameMod)
            j[NODE_GAME_MOD] = *gameMod;
        j[NODE_UI_SCALE] = uiScale;
        j[NODE_LAYOUT] = {
            {"panel", layoutPanel}, {"timeline", layoutTimeline}, {"timelineWithGraph", layoutTimelineWithGraph}};
        j[NODE_SHOW_CAMPATH] = showCampath;
        j[NODE_SHOW_ACTOR_RINGS] = showActorRings;
        j[NODE_SHOW_ACTOR_PATHS] = showActorPaths;
        j[NODE_SHOW_SAFE_FRAMES] = showSafeFrames;
        j[NODE_VIEW_LINES] = {{"width", viewLineWidth}, {"strength", viewLineStrength}, {"refined", viewRefined}};
        j[NODE_DEVELOPER_TOOLS] = developerTools;
        j[NODE_SCENE_IN_FILM] = sceneInFilm;
        j["effectsAfterReShade"] = effectsAfterReShade;
        j["reshadeAntiAliasedDepth"] = reshadeAntiAliasedDepth;
        j["hideGameSunFlare"] = hideGameSunFlare;
        j["campathLoadsAtCamera"] = campathLoadsAtCamera;
        j["bestModelDetail"] = bestModelDetail;
        j["extraCharacters"] = extraCharacters;
        j["campaignCharacters"] = campaignCharacters;
        j["zombieCharacters"] = zombieCharacters;
        j["civilianCharacters"] = civilianCharacters;
        j["movingFaces"] = movingFaces;
        j["showIntroLogo"] = showIntroLogo;
        j["updateCheck"] = updateCheck;
        j["nearClip"] = nearClip;
        j["compositionGuide"] = compositionGuide;
        j["compositionGuideTurn"] = compositionGuideTurn;
        j[NODE_GETTING_STARTED] = {{"done", gettingStartedDone}, {"hidden", gettingStartedHidden}};
        j[NODE_FREECAM_SPEED] = freecamSpeed;
        j[NODE_FREECAM_MOUSE_SPEED] = freecamMouseSpeed;
        j[NODE_ORBIT_ROTATION_SPEED] = orbitRotationSpeed;
        j[NODE_ORBIT_MOVE_SPEED] = orbitMoveSpeed;
        j[NODE_ORBIT_ZOOM_SPEED] = orbitZoomSpeed;
        j[NODE_AUTO_EASE] = {{"on", autoEase},
                             {"start", autoEaseStart},
                             {"end", autoEaseEnd},
                             {"nodes", std::string(magic_enum::enum_name(autoEaseNodes))}};
        j[NODE_CAPTURE_OUTPUT_DIRECTORY] = captureOutputDirectory;
        
        j[NODE_ADDITIONAL_DEMO_SEARCH_DIRECTORIES] = nlohmann::json::array();
        for (const auto& dir : additionalDemoSearchDirectories)
        {
			j[NODE_ADDITIONAL_DEMO_SEARCH_DIRECTORIES].push_back(dir);
        }

        j[NODE_RECENT_VISUAL_PRESETS] = nlohmann::json::array();
        for (const auto& preset : recentVisualPresets)
        {
            j[NODE_RECENT_VISUAL_PRESETS].push_back(preset);
        }

        j[NODE_FAVORITE_DEATH_ANIMATIONS] = favoriteDeathAnimations;
        j[NODE_FAVORITE_ACTOR_ANIMATIONS] = favoriteActorAnimations;
        j[NODE_FAVORITE_CHARACTERS] = favoriteCharacters;
        j[NODE_RECENT_ACTOR_ANIMATIONS] = recentActorAnimations;
        j[NODE_FAVORITE_EFFECTS] = favoriteEffects;
        j[NODE_RECENT_EFFECTS] = recentEffects;
        j[NODE_RECENT_PROPS] = recentProps;
        j[NODE_ACTORS_ADVANCED] = actorsAdvancedOpen;
        j[NODE_LOOK_SECTIONS_OPEN] = lookSectionsOpen;
        j[NODE_PANEL_SECTIONS_CLOSED] = panelSectionsClosed;
        j[NODE_ACTOR_PRESETS] = actorPresets;
        j[NODE_BOKEH_PRESETS] = bokehPresets;
        j[NODE_RELOAD_PROFILES] = reloadProfiles;
        j[NODE_QUALITY] = quality;
        j[NODE_HIDDEN_MAP_EFFECTS] = hiddenMapEffects;
        j["lighting"] = lighting;
        j["weather"] = weather;
    }
}  // namespace IWXMVM