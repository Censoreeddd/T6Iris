#include "StdInclude.hpp"
#include <random>
#include <unordered_map>
#include "Renderer.hpp"
#include "UI/ImGuiEx/ImGuiExtensions.hpp"
#include "VisualsMenu.hpp"
#include "Components/DvarControls.hpp"
#include "Mod.hpp"
#include "D3D11.hpp"
#include "Graphics/WeatherPresets.hpp"
#include "UI/TrackTarget.hpp"
#include "Components/SkyReplace.hpp"
#include "Utilities/PathUtils.hpp"
#include <sstream>
#include "Components/KeyframeSerializer.hpp"
#include "Components/Tracking.hpp"
#include "Components/Lens.hpp"
#include "Components/LensFlare.hpp"
#include "Components/BokehPresets.hpp"
#include "Components/LensTypes.hpp"
#include "Components/ApertureImage.hpp"
#include "Utilities/MathUtils.hpp"

#include "UI/UIManager.hpp"
#include "UI/Components/GameView.hpp"
#include "UI/ImGuiEx/KeyframeableControls.hpp"
#include "UI/Toasts.hpp"
#include "Components/KeyframeManager.hpp"
#include "Components/CaptureManager.hpp"
#include "Components/Playback.hpp"
#include "Components/UndoHistory.hpp"
#include "Components/KeyframeLogic.hpp"
#include "Components/ReShadeKeys.hpp"
#include "Components/RuntimeProperties.hpp"
#include "Components/SurfaceDepth.hpp"
#include "Components/SurfaceLogic.hpp"
#include "Components/TexturePack.hpp"
#include "UI/Theme.hpp"
#include "Events.hpp"
#include "Resources.hpp"
#include "Utilities/PathUtils.hpp"
#include "Configuration/Configuration.hpp"
#include "Configuration/PreferencesConfiguration.hpp"

namespace IWXMVM::UI
{
    constexpr std::size_t MAX_RECENT_PRESETS = 10;
    // where the tab's controls start, a fraction of its width: wide enough for Shadow distance
    constexpr float LOOK_COLUMN = 0.45f;
    // how far the Sun section's Global Lighting goes either way, in stops (the game's side stops at 8)
    constexpr float GLOBAL_LIGHT_STOPS = 6.0f;

    using Settings = Components::VisualConfiguration::Settings;
    using Property = Types::KeyframeablePropertyType;

    namespace
    {
        void SetMapValues(Settings& settings, const Types::MapVisuals& map)
        {
            settings.dof = map.dof;
            settings.sunColor = map.sun.color;
            settings.sunDirection = map.sun.direction;
            settings.sunBrightness = map.sun.brightness;
            settings.skyRotation = map.sun.skyRotation;
            settings.globalLight = map.sun.globalLight;
            settings.filmtweaks = map.filmtweaks;
        }
    }  // namespace

    // the Light section's values (and the sun's shine), put back from the preferences at start
    void LoadLightingSettings();
    // the Weather section's, the same way
    void LoadWeatherSettings();

    void VisualsMenu::Initialize()
    {
        LoadLightingSettings();
        LoadWeatherSettings();
        for (const auto& path : PreferencesConfiguration::Get().recentVisualPresets)
        {
            // (config.json can have one more than once: AddPresetToRecent took out only the first)
            if (std::filesystem::exists(path) &&
                std::ranges::find(recentPresets, path, &Preset::path) == recentPresets.end())
                recentPresets.push_back({path.filename().string(), path});
        }

        Events::RegisterListener(EventType::OnRenderGameView, [this]() {
            DrawFocusPin();
            DrawSunAim();
        });

        quality = Components::QualityLogic::FromJson(PreferencesConfiguration::Get().quality);
        Components::TexturePack::SetOn(quality.texturePack);

        // the map effects hidden on each level, as config.json keeps them
        for (const auto& [level, hidden] : PreferencesConfiguration::Get().hiddenMapEffects.items())
            if (hidden.is_array())
                Mod::GetGameInterface()->SetHiddenMapEffects(level, hidden.get<std::set<std::string>>());

        static bool justLoadedDemo = false;
        // The scene's Shadow quality restarts the renderer, whose loading screen keeps the window's picture around the
        // game view: some frames into the demo, so the picture has the timeline, not the game under it
        static constexpr std::int32_t SCENE_SHADOWS_FRAMES = 10;
        static std::int32_t framesToSceneShadows = 0;

        Events::RegisterListener(EventType::PostDemoLoad, [&]() {
            justLoadedDemo = true;
        });

        Events::RegisterListener(EventType::OnFrame, [&]() {
            const bool inDemo = IWXMVM::Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo;
            if (inDemo && framesToSceneShadows > 0 && --framesToSceneShadows == 0)
            {
                // (some frames in: right after a demo's command the game can still say it's in the last demo)
                ApplySceneShadows();
                TakeMapDefaults();
            }

            if (inDemo && justLoadedDemo)
            {
                justLoadedDemo = false;
                framesToSceneShadows = SCENE_SHADOWS_FRAMES;
                keptReShadeEffects.clear();

                if (visualsInitialized)
                    return;

                auto sun = Mod::GetGameInterface()->GetSun();
                auto dof = Mod::GetGameInterface()->GetDof();
                auto filmtweaks = Mod::GetGameInterface()->GetFilmtweaks();
                auto hudInfo = Mod::GetGameInterface()->GetHudInfo();

                visuals = {dof, sun.color, sun.direction, sun.brightness, filmtweaks, hudInfo};
                visuals.skyRotation = sun.skyRotation;
                visuals.globalLight = sun.globalLight;
                // (the demo's own reach, as the map is now)
                const auto& game = Mod::GetGameInterface();
                const auto size = game->GetSunShadowMapSize();
                if (const auto dvar = game->GetDvar("sm_sunSampleSizeNear");
                    dvar && size && game->GetSupportedFeatures() & Types::Features_ShadowQuality)
                    visuals.shadowDistance =
                        Components::QualityLogic::GetShadowDistance(dvar->value->floating_point, *size);

                // We do this once to force r_dof_enable and r_dof_tweak
                // into sync with each other
                UpdateDof();

                defaultVisuals = visuals;
                if (const auto map = Mod::GetGameInterface()->GetMapVisuals())
                    SetMapValues(defaultVisuals, *map);
                defaultPreset = {"Default"};
                currentPreset = defaultPreset;

                visualsInitialized = true;
            }
		});

        // keyed visuals follow the timeline, those the tab doesn't show too
        Events::RegisterListener(EventType::OnFrame, [&]() {
            // (an edit in a control ends when no control is active, drawn or not)
            ImGuiEx::Keyframeable::EndEditWhenIdle();
            EndEditWhenIdle();
            Components::ReShadeKeys::EndPresetEditWhenIdle(ImGui::IsAnyItemActive() ||
                                                           ImGui::IsMouseDown(ImGuiMouseButton_Left));
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;

            // a project's depth of field, once the tab has its map's settings
            if (pendingDepthOfField && visualsInitialized)
            {
                for (const auto& [dvar, values] : pendingDepthOfField->items())
                {
                    const auto setting = Components::VisualsLogic::FindSetting(dvar);
                    if (!setting || !values.is_array() || values.size() < setting->valueCount)
                        continue;
                    std::array<float, 4> read{};
                    for (std::size_t i = 0; i < setting->valueCount && i < read.size(); ++i)
                        read[i] = values[i].is_number() ? values[i].get<float>() : 0.0f;
                    setting->read(visuals, read.data());
                }
                pendingDepthOfField.reset();
                UpdateDof();
            }

            ApplyKeyed();
            UpdateShadows();
            UpdateSurfaces();
            // as RenderHud does: the game brings parts of the HUD back now and then
            if (UIManager::Get().GetSelectedTab() != Tab::Look && !UIManager::Get().IsOverlayHidden())
                UpdateHudInfo();
        });

        // a key added on the timeline to a property without keys takes the value it is set to here
        Components::KeyframeManager::Get().AddUnkeyedValues(
            [this](Types::KeyframeablePropertyType type) -> std::optional<Types::KeyframeValue> {
                if (Components::RuntimeProperties::IsActorProperty(type))
                    return std::nullopt;
                if (Components::RuntimeProperties::IsRuntime(type))
                    return Components::ReShadeKeys::GetPresetKey(type);
                if (!visualsInitialized)
                    return std::nullopt;
                return Components::VisualsLogic::GetValue(visuals, type);
            });
    }

    void VisualsMenu::Render()
    {
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar;
        // stays behind the tool windows (Preferences, Player Loadouts...) when clicked
        flags |= ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (ImGui::Begin("Visuals", NULL, flags))
        {
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
            {
                UI::DrawInaccessibleTabWarning();
                ImGui::End();
                return;
            }

            UpgradeOlderBlurType();

            // what the controls change is an edit, a step to undo
            const auto frameStart = visuals;
            const auto presetBefore = currentPreset;

            const ImGuiEx::Keyframeable::LabelColumn labels(LOOK_COLUMN);
            ShowRequestedRow();
            RenderConfigSection();
            RenderHud();
            RenderMapEffects();
            RenderSun();
            RenderLighting();
            RenderWeather();
            RenderQuality();
            RenderLowPoly();
            RenderFilmtweaks();
            // (no ReShade section: not used here, RenderReShade kept for another build)
            // (the Depth of Field is in the Camera tab's Lens section: RenderDepthOfFieldSection)
            RenderBlur();
            RenderSky();
            RenderFog();
            RenderDvars();
#ifdef IRIS_RT
            // (the experimental ray tracing: its own panels, last)
            if (Renderer::GetApi() == Types::GraphicsApi::D3D11)
            {
                D3D11::DrawLightingLabControls();
                D3D11::DrawLedScreenEditor();
                D3D11::DrawMapMaterialEditor();
                D3D11::DrawActorMaterialEditor();
            }
#endif

            TrackEdit(frameStart, presetBefore);
            EndEditWhenIdle();

            ImGui::End();
        }
    }

    bool VisualsMenu::DrawSection(Components::VisualsLogic::Section section, const char* label,
                                  const char* resetTooltip, bool* reset)
    {
        namespace VisualsLogic = Components::VisualsLogic;
        const auto name = std::string(VisualsLogic::GetSectionName(section));
        auto& names = PreferencesConfiguration::Get().lookSectionsOpen;
        auto sections = VisualsLogic::ReadOpenSections(names);
        const bool wasOpen = sections.contains(section);
        // (the Depth of Field is alone among the Look sections in the Camera tab: no others to open with Alt)
        const bool alone = section == VisualsLogic::Section::DepthOfField;

        ImGui::Dummy(ImVec2(0.0f, 1.0f));
        sectionTop = ImGui::GetCursorPosY();
        ImGui::SetNextItemOpen(wasOpen);
        const bool open = ImGuiEx::CollapsingHeader(std::format("{}##lookSection{}", label, name).c_str(),
                                                  ImGuiTreeNodeFlags_AllowOverlap);
        ImGuiEx::Keyframeable::Record("visuals.section." + name);
        // (late: a band is where the mouse stays after opening one, over the rows)
        if (!alone && ImGui::IsItemHovered() && ImGui::GetCurrentContext()->HoveredIdTimer > 1.0f)
            ImGui::SetTooltip("Alt+click: every section");
        const auto headerMin = ImGui::GetItemRectMin(), headerMax = ImGui::GetItemRectMax();
        // Alt: every section's, as Advanced on the Actors page (a header takes no click with a modifier held)
        const bool alt = ImGui::GetIO().KeyAlt && !alone;
        const bool altClicked = alt && ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (open != wasOpen || altClicked)
        {
            if (alt)
                sections = wasOpen ? std::set<VisualsLogic::Section>{}
                                   : std::set(VisualsLogic::SECTIONS.begin(), VisualsLogic::SECTIONS.end());
            else if (open)
                sections.insert(section);
            else
                sections.erase(section);
            names = VisualsLogic::WriteOpenSections(sections);
            Configuration::Get().Write(true);
            if (open)
                sectionToShow = section;
        }

        // at the header's right: Reset, and left of it the closed section's marks
        const auto after = ImGui::GetCursorScreenPos();
        const auto& style = ImGui::GetStyle();
        auto right = headerMax.x - style.FramePadding.x;
        const auto middle = (headerMin.y + headerMax.y) / 2.0f;
        if (resetTooltip)
        {
            const char* resetLabel = ICON_FA_REPEAT " Reset";
            const auto height = ImGui::GetFontSize() + 2.0f;
            const auto width = ImGui::CalcTextSize(resetLabel).x + style.FramePadding.x * 2.0f;
            ImGui::SetCursorScreenPos(ImVec2(right - width, middle - height / 2.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x, 1.0f));
            ImGui::PushID(name.c_str());
            if (ImGui::Button(resetLabel) && reset)
                *reset = true;
            ImGui::PopID();
            ImGui::PopStyleVar();
            ImGuiEx::Keyframeable::Record(std::format("visuals.reset.{}", name));
            ImGui::SetItemTooltip("%s", resetTooltip);
            right -= width + style.ItemSpacing.x;
        }
        if (!open)
        {
            const auto marks = GetSectionMarks(section);
            const auto size = ImGui::GetFontSize() * 0.55f;
            auto* drawList = ImGui::GetWindowDrawList();
            const auto mark = [&](bool shown, const char* markName, const char* tooltip, auto draw) {
                if (!shown)
                    return;
                const auto center = ImVec2(right - size / 2.0f, middle);
                ImGui::SetCursorScreenPos(ImVec2(right - size, middle - size / 2.0f));
                ImGui::Dummy(ImVec2(size, size));
                ImGuiEx::Keyframeable::Record(std::format("visuals.section.{}.{}", name, markName));
                ImGui::SetItemTooltip("%s", tooltip);
                draw(center);
                right -= size + style.ItemSpacing.x;
            };
            mark(marks.changed, "changed", "Changed", [&](ImVec2 center) {
                drawList->AddCircleFilled(center, size * 0.45f, ImGui::GetColorU32(Theme::Note()));
            });
            mark(marks.keyed, "keyed", "Has keys", [&](ImVec2 center) {
                const auto half = size * 0.6f;
                drawList->AddQuadFilled(ImVec2(center.x, center.y - half), ImVec2(center.x + half, center.y),
                                        ImVec2(center.x, center.y + half), ImVec2(center.x - half, center.y),
                                        ImGui::GetColorU32(ImGuiCol_CheckMark));
            });
        }
        ImGui::SetCursorScreenPos(after);
        return open;
    }

    void VisualsMenu::EndSection(Components::VisualsLogic::Section section)
    {
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        if (sectionToShow != section)
            return;
        sectionToShow.reset();
        // just opened: its rows in view, without scrolling by hand
        const auto bottom = ImGui::GetCursorPosY();
        const auto height = ImGui::GetWindowHeight();
        if (bottom - ImGui::GetScrollY() > height)
            ImGui::SetScrollY(std::min(sectionTop, bottom - height));
    }

    void VisualsMenu::ShowRow(Types::KeyframeablePropertyType type)
    {
        requestedRow = type;
    }

    void VisualsMenu::ShowRequestedRow()
    {
        namespace VisualsLogic = Components::VisualsLogic;
        const auto row = std::exchange(requestedRow, std::nullopt);
        // (a row of the Camera tab's Lens section: the section opens first)
        if (row && VisualsLogic::IsLensProperty(*row))
            ImGuiEx::Keyframeable::SetPanelSectionOpen("lens", true);
        const auto section = row ? VisualsLogic::GetSection(*row) : std::nullopt;
        if (!section)
        {
            // (the lens flare's: a band of the Camera menu's, open and its row shown)
            if (row && VisualsLogic::IsLensProperty(*row))
            {
                ImGuiEx::Keyframeable::SetPanelSectionOpen("lensflare", true);
                ImGuiEx::Keyframeable::FlashRow(*row);
            }
            return;
        }
        SetSectionOpen(*section, true);
        ImGuiEx::Keyframeable::FlashRow(*row);
        if (*section == VisualsLogic::Section::ReShade)
            if (const auto property = Components::RuntimeProperties::Find(*row))
                reShadeRowToShow = property->id;
    }

    void VisualsMenu::SetSectionOpen(Components::VisualsLogic::Section section, bool open)
    {
        namespace VisualsLogic = Components::VisualsLogic;
        auto& names = PreferencesConfiguration::Get().lookSectionsOpen;
        auto sections = VisualsLogic::ReadOpenSections(names);
        if (open == sections.contains(section))
            return;
        if (open)
            sections.insert(section);
        else
            sections.erase(section);
        names = VisualsLogic::WriteOpenSections(sections);
        Configuration::Get().Write(true);
    }

    void VisualsMenu::RequestPreset(std::optional<std::filesystem::path> path)
    {
        requestedPreset = std::move(path);
    }

    void VisualsMenu::RenderConfigSection()
    {
        // (asked for by the harness, as if chosen here)
        if (const auto requested = std::exchange(requestedPreset, std::nullopt))
        {
            if (requested->has_value())
                LoadPreset({requested->value().filename().string(), requested->value()});
            else
                LoadDefaultPreset();
        }

        const auto saveLabel = ICON_FA_FLOPPY_DISK " Save";
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(saveLabel).x -
                                ImGui::GetStyle().FramePadding.x * 2.0f - ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::BeginCombo("##configCombo", currentPreset.name.c_str()))
        {
            if (ImGui::Selectable(ICON_FA_CHESS_KING " Default Preset", currentPreset.name == "Default"))
            {
                LoadDefaultPreset();
            }

            ImGui::Separator();


            for (auto& preset : recentPresets)
            {
                auto label = std::string(ICON_FA_ARROW_ROTATE_RIGHT) + " " + preset.name + "##" + preset.path.string();
                if (ImGui::Selectable(label.c_str(), currentPreset.name == preset.name))
                {
                    LoadPreset(preset);
                }
            }

            ImGui::Separator();
            if (ImGui::Selectable(ICON_FA_FOLDER_OPEN " Load from file", false))
            {
                auto path =
                    PathUtils::OpenFileDialog(false, OFN_EXPLORER | OFN_FILEMUSTEXIST, "Config\0*.cfg\0All Files\0*.*\0", "cfg");
                if (path.has_value())
                {
                    Preset preset;
                    preset.name = path.value().filename().string();
                    preset.path = path.value();
                    LoadPreset(preset);
                }
            }

            ImGui::EndCombo();
        }

        ImGui::SameLine();

        if (ImGui::Button(saveLabel))
        {
            auto path = PathUtils::OpenFileDialog(
                true, OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT, "Config\0*.cfg\0", "cfg");
            if (path.has_value())
            {
                Components::VisualConfiguration::Save(path.value(), visuals);
                Preset preset = {path.value().filename().string(), path.value()};
                AddPresetToRecent(preset);
                currentPreset = preset;
            }
        }
        ImGui::SetItemTooltip("Save this tab as a preset");

        RenderGameConfigs();

        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("Drag to change \xC2\xB7 double-click to type \xC2\xB7 right-click to reset");
        ImGui::PopStyleColor();
    }

    namespace
    {
        // Game .cfgs run from the Visuals tab: the ones picked before (kept in recent_cfgs.txt), the one running now,
        // and the values the dvars they set had before any of them ran, which Default puts back. Picking another
        // puts those back first, so two don't pile up.
        struct GameConfigs
        {
            std::vector<std::filesystem::path> recent;
            std::optional<std::filesystem::path> running;
            std::map<std::string, std::string> before;  // dvar -> its value before
            bool loaded = false;
        };
        GameConfigs gameConfigs;

        std::filesystem::path RecentConfigsFile()
        {
            return PathUtils::GetModPath() / "recent_cfgs.txt";
        }

        void LoadRecentConfigs()
        {
            if (std::exchange(gameConfigs.loaded, true))
                return;
            std::ifstream file(RecentConfigsFile());
            for (std::string line; std::getline(file, line);)
                if (!line.empty() && std::filesystem::exists(std::filesystem::path(line)))
                    gameConfigs.recent.push_back(std::filesystem::path(line));
        }

        void SaveRecentConfigs()
        {
            std::ofstream file(RecentConfigsFile(), std::ios::trunc);
            for (const auto& path : gameConfigs.recent)
                file << path.string() << '\n';
        }

        // the dvars a .cfg sets: each line's first word (or the one after set, seta, sets, setu, setdvar) that is one
        std::vector<std::string> ConfigDvars(std::string_view text)
        {
            std::vector<std::string> dvars;
            for (std::size_t from = 0; from < text.size();)
            {
                auto end = text.find('\n', from);
                if (end == std::string_view::npos)
                    end = text.size();
                std::istringstream line{std::string(text.substr(from, end - from))};
                from = end + 1;
                std::string word;
                if (!(line >> word) || word.starts_with("//") || word.starts_with('#'))
                    continue;
                std::string lower = word;
                std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (lower == "set" || lower == "seta" || lower == "sets" || lower == "setu" || lower == "setdvar")
                    if (!(line >> word))
                        continue;
                if (word.starts_with('"'))
                    continue;
                if (Mod::GetGameInterface()->GetDvarText(word) && std::ranges::find(dvars, word) == dvars.end())
                    dvars.push_back(word);
            }
            return dvars;
        }

        // the dvars back as they were before any .cfg ran
        void RestoreDefaultConfig()
        {
            std::string text;
            for (const auto& [dvar, value] : gameConfigs.before)
            {
                std::string quoted;
                for (const auto c : value)
                    if (c != '"')
                        quoted += c;
                text += std::format("set {} \"{}\"\n", dvar, quoted);
            }
            if (!text.empty())
            {
                Mod::GetGameInterface()->RunConfig(text);
                Components::DvarControls::ApplyConfig(text);
            }
            LOG_INFO("Game .cfg: {} dvars back to their values before", gameConfigs.before.size());
            gameConfigs.before.clear();
            gameConfigs.running.reset();
        }

        void RunGameConfig(const std::filesystem::path& path)
        {
            std::ifstream file(path, std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            if (text.empty())
            {
                Toasts::Show(std::format("Couldn't read {}", path.filename().string()));
                return;
            }
            // (the one running before undone first)
            if (gameConfigs.running)
                RestoreDefaultConfig();
            for (const auto& dvar : ConfigDvars(text))
                if (!gameConfigs.before.contains(dvar))
                    if (const auto value = Mod::GetGameInterface()->GetDvarText(dvar))
                        gameConfigs.before.emplace(dvar, *value);
            if (!Mod::GetGameInterface()->RunConfig(text))
            {
                Toasts::Show("This game can't run a .cfg from here");
                return;
            }
            // (and written straight in: the console refuses the dvars the game protects, as the sky's)
            const auto written = Components::DvarControls::ApplyConfig(text);
            LOG_INFO("Game .cfg: {} of its dvars written straight into the game", written);
            gameConfigs.running = path;
            std::erase(gameConfigs.recent, path);
            gameConfigs.recent.insert(gameConfigs.recent.begin(), path);
            if (gameConfigs.recent.size() > 10)
                gameConfigs.recent.resize(10);
            SaveRecentConfigs();
            Toasts::Show(std::format("Ran {} ({} dvars it sets can go back with Default)", path.filename().string(),
                                     gameConfigs.before.size()));
        }
    }  // namespace

    // A game .cfg (its dvars and commands) run in the console as exec would: picked from those run before, or a
    // file; Default puts the dvars it set back
    void VisualsMenu::RenderGameConfigs()
    {
        LoadRecentConfigs();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(ICON_FA_TERMINAL " Game .cfg");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        const auto shown = gameConfigs.running ? gameConfigs.running->filename().string() : std::string("Default");
        if (ImGui::BeginCombo("##gameConfig", shown.c_str()))
        {
            if (ImGui::Selectable(ICON_FA_ARROW_ROTATE_LEFT " Default", !gameConfigs.running))
                RestoreDefaultConfig();
            ImGui::SetItemTooltip("Puts back the dvars the .cfgs set, as they were before");
            if (!gameConfigs.recent.empty())
                ImGui::Separator();
            for (const auto& path : std::vector(gameConfigs.recent))
            {
                const auto label = std::format("{}##{}", path.filename().string(), path.string());
                if (ImGui::Selectable(label.c_str(), gameConfigs.running == path))
                    RunGameConfig(path);
                ImGui::SetItemTooltip("%s", path.string().c_str());
            }
            ImGui::Separator();
            if (ImGui::Selectable(ICON_FA_FOLDER_OPEN " Run from file..."))
                if (const auto path = PathUtils::OpenFileDialog(false, OFN_EXPLORER | OFN_FILEMUSTEXIST,
                                                                "Config\0*.cfg\0All Files\0*.*\0", "cfg"))
                    RunGameConfig(*path);
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Runs a game .cfg's commands and dvars now, as exec would; Default puts its dvars back");
    }

    void VisualsMenu::RenderHud()
    {
        using Components::VisualsLogic::Section;
        bool reset = false;
        const bool open = DrawSection(Section::Hud, ICON_FA_BURGER "  HUD", "Back to the game's", &reset);
        if (reset)
        {
            visuals.hudInfo = defaultVisuals.hudInfo;
            NameChange("reset the HUD", "The HUD back to the game's");
        }
        if (open)
        {
            const auto x = ImGui::GetWindowWidth() * LOOK_COLUMN;
            const auto check = [&](const char* label, const char* id, bool* value) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(label);
                ImGui::SameLine();
                ImGui::SetCursorPosX(x);
                ImGui::Checkbox(id, value);
                ImGuiEx::Keyframeable::Record(std::format("visuals.hud.{}", id + 2));
            };

            check("2D Elements", "##show2DElementsCheckbox", &visuals.hudInfo.show2DElements);
            if (visuals.hudInfo.show2DElements)
            {
                check("Player HUD", "##showPlayerHUDCheckbox", &visuals.hudInfo.showPlayerHUD);
                // (BO2 has no switch for the score or the blood, and its shellshock's isn't offered: not shown there)
                const bool t6 = Mod::GetGameInterface()->GetGame() == Types::Game::T6;
                if (!t6)
                    check("Shellshock/Flashbang", "##showFlashbangCheckbox", &visuals.hudInfo.showShellshock);
                check("Crosshair", "##showCrosshairCheckbox", &visuals.hudInfo.showCrosshair);
                if (!t6)
                    check("Score", "##showScoreCheckbox", &visuals.hudInfo.showScore);
                check("Icons and Text", "##showOtherTextCheckbox", &visuals.hudInfo.showIconsAndText);
                if (!t6)
                    check("Blood Overlay", "##showBloodOverlayCheckbox", &visuals.hudInfo.showBloodOverlay);

                ImGui::Dummy(ImVec2(0.0f, 8.0f));

                check("Killfeed", "##showKillfeedCheckbox", &visuals.hudInfo.showKillfeed);
                const auto width = ImGui::GetWindowWidth() * (1.0f - LOOK_COLUMN) - ImGui::GetStyle().WindowPadding.x;
                const auto color = [&](const char* label, const char* id, glm::vec3& value) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(label);
                    ImGui::SameLine();
                    ImGui::SetCursorPosX(x);
                    ImGui::SetNextItemWidth(width);
                    ImGui::ColorEdit3(id, glm::value_ptr(value));
                };
                if (Mod::GetGameInterface()->HasKillfeedColors())
                {
                    color("Team 1 Color", "##killfeedTeam1Color", visuals.hudInfo.killfeedTeam1Color);
                    color("Team 2 Color", "##killfeedTeam2Color", visuals.hudInfo.killfeedTeam2Color);
                }
            }
            EndSection(Section::Hud);
        }

        // Since the hud occasionally re-appears more or less randomly,
        // we update the hud settings every frame, regardless of whether they were modified
        UpdateHudInfo();
    }

    void VisualsMenu::SetHiddenMapEffects(const std::string& level, const std::set<std::string>& hidden)
    {
        Mod::GetGameInterface()->SetHiddenMapEffects(level, hidden);
        auto& kept = PreferencesConfiguration::Get().hiddenMapEffects;
        if (hidden.empty())
            kept.erase(level);
        else
            kept[level] = hidden;
        Configuration::Get().Write(true);
    }

    void VisualsMenu::RenderMapEffects()
    {
        using Components::VisualsLogic::Section;
        const auto effects = Mod::GetGameInterface()->GetMapEffects();
        if (!effects || effects->kinds.empty())
            return;

        bool reset = false;
        const bool open = DrawSection(Section::MapEffects, ICON_FA_FIRE "  Map Effects", "Back to the game's", &reset);
        std::set<std::string> hidden;
        std::uint32_t placed = 0, playing = 0;
        for (const auto& kind : effects->kinds)
        {
            if (!kind.shown)
                hidden.insert(kind.definition);
            placed += kind.placed;
            playing += kind.playing;
        }
        auto changed = hidden;
        std::string label;
        if (reset)
        {
            changed.clear();
            label = "reset Map Effects";
        }

        if (open)
        {
            // the switch of all of them in the rows' column, each effect's further right: names are long
            const auto x = ImGui::GetWindowWidth() * LOOK_COLUMN;
            const auto checkboxColumn = ImGui::GetWindowWidth() * 0.6f;

            // all of them, on while any is
            bool all = hidden.size() < effects->kinds.size();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Show Map Effects");
            ImGui::SameLine();
            ImGui::SetCursorPosX(x);
            if (ImGui::Checkbox("##mapEffects", &all))
            {
                changed.clear();
                if (!all)
                    for (const auto& kind : effects->kinds)
                        changed.insert(kind.definition);
                label = all ? "show Map Effects" : "hide Map Effects";
            }
            ImGuiEx::Keyframeable::Record("visuals.mapeffects");
            ImGui::SetItemTooltip("The level's own fire, smoke, dust and lights");
            ImGui::TextDisabled("%u placed, %u playing", placed, playing);

            // each definition: its name and how many the level places, in a fold (a level has up to 53)
            const bool listOpen =
                ImGui::TreeNodeEx(std::format("Each effect ({})##mapEffectsList", effects->kinds.size()).c_str());
            ImGuiEx::Keyframeable::Record("visuals.mapeffects.list");
            for (const auto& kind : listOpen ? effects->kinds : std::vector<Types::MapEffectKind>{})
            {
                bool shown = kind.shown;
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%s", kind.name.c_str());
                ImGui::SetItemTooltip("%s: %u placed, %u playing", kind.definition.c_str(), kind.placed,
                                      kind.playing);
                ImGui::SameLine();
                ImGui::TextDisabled("%u", kind.placed);
                ImGui::SameLine();
                ImGui::SetCursorPosX(std::max(checkboxColumn, ImGui::GetCursorPosX()));
                if (ImGui::Checkbox(std::format("##mapEffect{}", kind.definition).c_str(), &shown))
                {
                    if (shown)
                        changed.erase(kind.definition);
                    else
                        changed.insert(kind.definition);
                    label = std::format("{} {}", shown ? "show" : "hide", kind.name);
                }
                ImGuiEx::Keyframeable::Record("visuals.mapeffects." + kind.name);
                ImGui::SetItemTooltip("%s: %u placed, %u playing", kind.definition.c_str(), kind.placed,
                                      kind.playing);
            }
            if (listOpen)
                ImGui::TreePop();
            EndSection(Section::MapEffects);
        }

        if (changed == hidden)
            return;
        SetHiddenMapEffects(effects->level, changed);
        Components::UndoHistory::Get().Push(
            label, [this, level = effects->level, hidden] { SetHiddenMapEffects(level, hidden); },
            [this, level = effects->level, changed] { SetHiddenMapEffects(level, changed); });
    }

    void VisualsMenu::RenderFilmtweaks()
    {
        using Components::VisualsLogic::Section;
        bool modified = false;

        const bool open =
            DrawSection(Section::Filmtweaks, ICON_FA_IMAGE "  Filmtweaks", "Back to the game's", &modified);
        if (modified)
        {
            visuals.filmtweaks = defaultVisuals.filmtweaks;
            NameChange("reset Filmtweaks", "Filmtweaks back to the game's");
        }
        if (!open)
        {
            if (modified)
                UpdateFilmtweaks();
            return;
        }

        auto& filmtweaks = visuals.filmtweaks;
        const auto& defaults = defaultVisuals.filmtweaks;

        // the rows are named like the ones of other sections
        ImGui::PushID("Filmtweaks");

        modified =
            ImGuiEx::Keyframeable::Checkbox("Enable", &filmtweaks.enabled, Property::FilmtweakEnabled, "Filmtweaks") ||
            modified;

        // the game ignores the other settings while filmtweaks are off
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (filmtweaks.enabled ? 1.0f : 0.5f));

        const auto features = Mod::GetGameInterface()->GetSupportedFeatures();
        if (features & Types::Features_FilmtweakRanges)
        {
            // (Brightness and Invert over all ranges, for a game that offers them)
            if (features & Types::Features_FilmtweakBrightness)
            {
                modified = ImGuiEx::Keyframeable::SliderFloat("Brightness", &filmtweaks.brightness, -1, 1,
                                                              Types::KeyframeablePropertyType::FilmtweakBrightness,
                                                              "%.2f", {.resetValue = defaults.brightness}) ||
                           modified;
                modified = ImGuiEx::Keyframeable::Checkbox("Invert", &filmtweaks.invert, Property::FilmtweakInvert,
                                                           "Invert") ||
                           modified;
            }
            modified = RenderFilmtweakRanges() || modified;
        }
        else
        {
            modified = ImGuiEx::Keyframeable::SliderFloat("Brightness", &filmtweaks.brightness, -1, 1,
                                                          Types::KeyframeablePropertyType::FilmtweakBrightness, "%.2f",
                                                          {.resetValue = defaults.brightness}) ||
                       modified;
            modified = ImGuiEx::Keyframeable::SliderFloat("Contrast", &filmtweaks.contrast, 0, 4,
                                                          Types::KeyframeablePropertyType::FilmtweakContrast, "%.2f",
                                                          {.origin = 1.0f, .resetValue = defaults.contrast}) ||
                       modified;
            modified = ImGuiEx::Keyframeable::SliderFloat("Desaturation", &filmtweaks.desaturation, 0, 4,
                                                          Types::KeyframeablePropertyType::FilmtweakDesaturation,
                                                          "%.2f", {.resetValue = defaults.desaturation}) ||
                       modified;
            modified = ImGuiEx::Keyframeable::ColorEdit3("Tint Light", glm::value_ptr(filmtweaks.tintLight),
                                                         Types::KeyframeablePropertyType::FilmtweakTintLight,
                                                         defaults.tintLight) ||
                       modified;
            modified = ImGuiEx::Keyframeable::ColorEdit3("Tint Dark", glm::value_ptr(filmtweaks.tintDark),
                                                         Types::KeyframeablePropertyType::FilmtweakTintDark,
                                                         defaults.tintDark) ||
                       modified;
            modified =
                ImGuiEx::Keyframeable::Checkbox("Invert", &filmtweaks.invert, Property::FilmtweakInvert, "Invert") ||
                modified;
        }

        ImGui::PopStyleVar();
        ImGui::PopID();

        if (modified)
        {
            UpdateFilmtweaks();
        }

        EndSection(Section::Filmtweaks);
    }

    // Black Ops grades three ranges of the image separately, kept in x, y and z of the range values
    constexpr std::size_t DARK_RANGE = 0;
    constexpr std::size_t MID_RANGE = 1;
    constexpr std::size_t LIGHT_RANGE = 2;

    struct FilmtweakRangeProperty
    {
        const char* label;
        glm::vec3 Types::Filmtweaks::*value;
        Property property;  // the keyframeable property of all three ranges
        float min;
        float max;
        const char* format;
        float neutral;  // the bar fills from here
    };

    // the limits are the ones the game registers the dvars with
    const std::array FILMTWEAK_RANGE_PROPERTIES = {
        // (T6 alone: the others' grades are the game's dvars, which have no exposure)
        FilmtweakRangeProperty{"Exposure", &Types::Filmtweaks::exposureRanges, Property::FilmtweakExposureRanges, -4, 4,
                               "%+.2f EV", 0},
        FilmtweakRangeProperty{"Contrast", &Types::Filmtweaks::contrastRanges, Property::FilmtweakContrastRanges, 0, 2,
                               "%.2f", 1},
        FilmtweakRangeProperty{"Saturation", &Types::Filmtweaks::saturationRanges, Property::FilmtweakSaturationRanges,
                               0, 2, "%.2f", 1},
        FilmtweakRangeProperty{"Hue", &Types::Filmtweaks::hueRanges, Property::FilmtweakHueRanges, -180, 180,
                               "%.0f\xC2\xB0", 0},
        FilmtweakRangeProperty{"Temperature", &Types::Filmtweaks::colorTemperatureRanges,
                               Property::FilmtweakTemperatureRanges, 1650, 25000, "%.0f K", 6500},
        FilmtweakRangeProperty{"Bleach", &Types::Filmtweaks::bleachRanges, Property::FilmtweakBleachRanges, 0, 1,
                               "%.2f", 0},
    };

    // the tints of the dark, mid and light range
    constexpr std::array TINT_PROPERTIES = {Property::FilmtweakTintDark, Property::FilmtweakTintMid,
                                            Property::FilmtweakTintLight};

    // The "All" tab edits the three ranges together: it shows their average and moves all three by the same amount,
    // so the differences between them stay. Its reset puts back all three.
    bool DragAllRanges(const char* id, glm::vec3& values, const glm::vec3& defaults,
                       const FilmtweakRangeProperty& property)
    {
        const float average = (values.x + values.y + values.z) / 3.0f;
        const bool mixed = values.x != values.y || values.y != values.z;
        const auto format = std::string(property.format) + (mixed ? " (avg)" : "");

        float edited = average;
        bool changed = ImGuiEx::DragSlider(id, &edited, property.min, property.max, format.c_str(),
                                           {.origin = property.neutral, .flags = ImGuiSliderFlags_AlwaysClamp});
        if (changed)
        {
            values = glm::clamp(values + (edited - average), property.min, property.max);
        }

        if (ImGuiEx::ResetMenu("the game's") && values != defaults)
        {
            values = defaults;
            changed = true;
        }

        return changed;
    }

    // A black to white bar with lines where the mid range starts and ends. The selected range is underlined.
    void DrawToneRanges(const Types::Filmtweaks& filmtweaks, std::optional<std::size_t> range)
    {
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        const float height = ImGui::GetFontSize() * 0.6f;
        const float underlineHeight = 3.0f;
        ImGui::Dummy(ImVec2(width, height + underlineHeight + 2.0f));

        auto drawList = ImGui::GetWindowDrawList();
        const auto accent = ImGui::GetColorU32(ImGuiCol_SliderGrab);
        const std::array bounds = {0.0f, std::clamp(filmtweaks.midStart, 0.0f, 1.0f),
                                   std::clamp(filmtweaks.midEnd, 0.0f, 1.0f), 1.0f};
        // the shadows, midtones and highlights as three flat greys (no gradient)
        const std::array greys = {ImGui::GetColorU32(ImVec4(0.08f, 0.08f, 0.08f, 1)),
                                  ImGui::GetColorU32(ImVec4(0.44f, 0.44f, 0.44f, 1)),
                                  ImGui::GetColorU32(ImVec4(0.86f, 0.86f, 0.86f, 1))};
        for (std::size_t i = 0; i < greys.size(); ++i)
            drawList->AddRectFilled(ImVec2(min.x + bounds[i] * width, min.y),
                                    ImVec2(min.x + bounds[i + 1] * width, min.y + height), greys[i]);
        for (auto bound : {bounds[1], bounds[2]})
        {
            const float x = min.x + bound * width;
            drawList->AddLine(ImVec2(x, min.y), ImVec2(x, min.y + height), accent, 2.0f);
        }

        if (range.has_value())
        {
            const float top = min.y + height + 2.0f;
            drawList->AddRectFilled(ImVec2(min.x + bounds[range.value()] * width, top),
                                    ImVec2(min.x + bounds[range.value() + 1] * width, top + underlineHeight), accent);
        }
    }

    // Black Ops' film system: the image is split into dark, mid and light ranges that are graded separately. It
    // registers r_filmTweakBrightness, r_filmTweakDesaturation and r_filmTweakInvert but never reads them (the film's
    // constants are made from the dvars below and Enable), so the other games' Brightness, Desaturation and Invert
    // aren't offered (VisualsLogic::IsUsed).
    bool VisualsMenu::RenderFilmtweakRanges()
    {
        bool modified = false;

        ImGui::Dummy(ImVec2(0.0f, 5.0f));

        if (ImGui::BeginTabBar("##filmtweakRanges"))
        {
            // the tab for all ranges, then one per range (the harness clicks them as "visuals.range.<name>")
            constexpr std::array TABS = {"All", "Shadows", "Midtones", "Highlights"};
            constexpr std::array TAB_NAMES = {"all", "shadows", "midtones", "highlights"};
            for (std::size_t tab = 0; tab < TABS.size(); tab++)
            {
                const bool open = ImGui::BeginTabItem(TABS[tab]);
                ImGuiEx::Keyframeable::Record(std::format("visuals.range.{}", TAB_NAMES[tab]));
                if (open)
                {
                    // rows such as Feather are in more than one tab
                    ImGui::PushID(static_cast<int>(tab));
                    modified = RenderFilmtweakRange(tab == 0 ? std::nullopt : std::optional(tab - 1)) || modified;
                    ImGui::PopID();
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        }

        return modified;
    }

    bool VisualsMenu::RenderFilmtweakRange(std::optional<std::size_t> range)
    {
        auto& filmtweaks = visuals.filmtweaks;
        const auto& defaults = defaultVisuals.filmtweaks;
        bool modified = false;

        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        DrawToneRanges(filmtweaks, range);

        // each row keys all three ranges of its property, whichever tab it is in
        for (const auto& property : FILMTWEAK_RANGE_PROPERTIES)
        {
            if (property.property == Property::FilmtweakExposureRanges &&
                Mod::GetGameInterface()->GetGame() != Types::Game::T6)
                continue;
            auto& values = filmtweaks.*property.value;
            const auto& defaultValues = defaults.*property.value;

            Types::KeyframeValue value(values);
            modified =
                ImGuiEx::Keyframeable::Row(property.label, property.property, value,
                                           [&](const char* id, Types::KeyframeValue& edited) {
                                               if (!range.has_value())
                                                   return DragAllRanges(id, edited.vector3, defaultValues, property);

                                               return ImGuiEx::DragSlider(id, &edited.vector3[range.value()],
                                                                          property.min, property.max, property.format,
                                                                          {.origin = property.neutral,
                                                                           .resetValue = defaultValues[range.value()],
                                                                           .flags = ImGuiSliderFlags_AlwaysClamp});
                                           }) ||
                modified;
            values = value.vector3;
        }

        // the game allows tints up to 6, so the color edit goes above 1
        const std::array tints = {&filmtweaks.tintDark, &filmtweaks.tintMid, &filmtweaks.tintLight};
        const std::array defaultTints = {&defaults.tintDark, &defaults.tintMid, &defaults.tintLight};
        constexpr auto tintFlags = ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoOptions;
        if (range.has_value())
        {
            auto& tint = *tints[range.value()];
            const auto& defaultTint = *defaultTints[range.value()];
            Types::KeyframeValue value(tint);
            modified = ImGuiEx::Keyframeable::Row(
                           "Tint", TINT_PROPERTIES[range.value()], value,
                           [&](const char* id, Types::KeyframeValue& edited) {
                               bool changed = ImGui::ColorEdit3(id, glm::value_ptr(edited.vector3), tintFlags);
                               if (ImGuiEx::ResetMenu(std::format("{:.2f}, {:.2f}, {:.2f}", defaultTint.x,
                                                                  defaultTint.y, defaultTint.z)
                                                          .c_str(),
                                                      "##tintReset") &&
                                   edited.vector3 != defaultTint)
                               {
                                   edited.vector3 = defaultTint;
                                   changed = true;
                               }
                               return changed;
                           }) ||
                       modified;
            tint = value.vector3;
        }
        else
        {
            // like DragAllRanges: the average color, and changes move all three tints (keying those with keys)
            std::array<Types::KeyframeValue, 3> values = {
                Types::KeyframeValue(*tints[0]), Types::KeyframeValue(*tints[1]), Types::KeyframeValue(*tints[2])};
            modified = ImGuiEx::Keyframeable::GroupRow(
                           "Tint", TINT_PROPERTIES, values,
                           [&](const char* id) {
                               const auto average = (values[0].vector3 + values[1].vector3 + values[2].vector3) / 3.0f;
                               auto edited = average;
                               bool changed = ImGui::ColorEdit3(id, glm::value_ptr(edited), tintFlags);
                               if (changed)
                               {
                                   for (auto& value : values)
                                       value.vector3 = glm::clamp(value.vector3 + (edited - average), 0.0f, 6.0f);
                               }
                               if (ImGuiEx::ResetMenu("the game's", "##tintReset"))
                               {
                                   for (std::size_t i = 0; i < values.size(); i++)
                                       values[i].vector3 = *defaultTints[i];
                                   changed = true;
                               }
                               return changed;
                           }) ||
                       modified;
            for (std::size_t i = 0; i < tints.size(); i++)
                *tints[i] = values[i].vector3;
        }

        // where the ranges meet, from 0 (black) to 1 (white); each range tab shows its own edges. Says whether the
        // user changed it (keys may change it too).
        auto edgeRow = [&](const char* label, const char* name, Property property, float& setting, float defaultValue,
                           const char* tooltip) {
            bool changed = false;
            Types::KeyframeValue value(setting);
            modified = ImGuiEx::Keyframeable::Row(
                           label, property, value,
                           [&](const char* id, Types::KeyframeValue& edited) {
                               changed = ImGuiEx::DragSlider(
                                   id, &edited.floatingPoint, 0, 1, "%.2f",
                                   {.resetValue = defaultValue, .flags = ImGuiSliderFlags_AlwaysClamp});
                               return changed;
                           },
                           name) ||
                       modified;
            ImGui::SetItemTooltip("%s", tooltip);
            setting = value.floatingPoint;
            return changed;
        };

        bool midStartChanged = false;
        bool midEndChanged = false;
        // (only a game that can move where the ranges meet shows their edges)
        const bool edges = Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_FilmtweakRangeEdges;
        if (!edges)
        {
            // (the map's own edges)
        }
        else if (range == DARK_RANGE)
        {
            midStartChanged =
                edgeRow("Ends At", "Mid Start", Property::FilmtweakMidStart, filmtweaks.midStart, defaults.midStart,
                        "Where shadows end");
            edgeRow("Feather", "Dark Feather", Property::FilmtweakDarkFeather, filmtweaks.darkFeather,
                    defaults.darkFeather, "How soft that edge is");
        }
        else if (range == MID_RANGE)
        {
            midStartChanged =
                edgeRow("Starts At", "Mid Start", Property::FilmtweakMidStart, filmtweaks.midStart, defaults.midStart,
                        "Where shadows end");
            midEndChanged = edgeRow("Ends At", "Mid End", Property::FilmtweakMidEnd, filmtweaks.midEnd, defaults.midEnd,
                                    "Where highlights start");
        }
        else if (range == LIGHT_RANGE)
        {
            midEndChanged =
                edgeRow("Starts At", "Mid End", Property::FilmtweakMidEnd, filmtweaks.midEnd, defaults.midEnd,
                        "Where highlights start");
            edgeRow("Feather", "Light Feather", Property::FilmtweakLightFeather, filmtweaks.lightFeather,
                    defaults.lightFeather, "How soft that edge is");
        }

        // The mid range can't end before it starts, so the edge being dragged pushes the other one, keying it at the
        // playhead too when it has keys (in the same step)
        auto& keyframeManager = Components::KeyframeManager::Get();
        if (midStartChanged && filmtweaks.midEnd < filmtweaks.midStart)
        {
            filmtweaks.midEnd = filmtweaks.midStart;
            ImGuiEx::Keyframeable::KeyValueHere(keyframeManager.GetProperty(Property::FilmtweakMidEnd),
                                                Types::KeyframeValue(filmtweaks.midEnd), "Mid Start");
        }
        if (midEndChanged && filmtweaks.midStart > filmtweaks.midEnd)
        {
            filmtweaks.midStart = filmtweaks.midEnd;
            ImGuiEx::Keyframeable::KeyValueHere(keyframeManager.GetProperty(Property::FilmtweakMidStart),
                                                Types::KeyframeValue(filmtweaks.midStart), "Mid End");
        }

        return modified || midStartChanged || midEndChanged;
    }

    // One dvar's row: a switch, a number to drag, a list or a color by what the dvar is, the game's own value until
    // one is set here (then held: Components::DvarControls). Right-click puts the game's own back. Returns whether
    // its remove button (a dvar the user added) was pressed.
    bool VisualsMenu::DrawDvarRow(std::string_view dvar, const char* label, const char* tooltip, bool removable)
    {
        namespace DvarControls = Components::DvarControls;
        const auto info = Mod::GetGameInterface()->GetDvarInfo(dvar);
        const auto id = std::string(dvar);
        ImGui::PushID(id.c_str());
        ImGui::AlignTextToFramePadding();
        if (!info)
            ImGui::TextDisabled("%s", label);
        else
            ImGui::TextUnformatted(label);
        if (tooltip)
            ImGui::SetItemTooltip("%s (%s)", tooltip, id.c_str());
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * LOOK_COLUMN);
        const auto remove = removable ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x : 0.0f;
        const auto width =
            ImGui::GetWindowWidth() * (1.0f - LOOK_COLUMN) - ImGui::GetStyle().WindowPadding.x - remove;
        bool removed = false;
        if (!info)
        {
            ImGui::TextDisabled("not in this game");
        }
        else
        {
            using Kind = Types::DvarInfo::Kind;
            const auto heldValue = DvarControls::GetHeld(dvar);
            auto value = heldValue.value_or(info->value);
            bool changed = false;
            ImGui::SetNextItemWidth(width);
            switch (info->kind)
            {
                case Kind::Bool:
                {
                    bool on = value[0] != 0.0f;
                    if (ImGui::Checkbox("##value", &on))
                    {
                        value[0] = on ? 1.0f : 0.0f;
                        changed = true;
                    }
                    break;
                }
                case Kind::Enum:
                {
                    int index = std::clamp(static_cast<int>(value[0]), 0, static_cast<int>(info->options.size()) - 1);
                    if (ImGui::BeginCombo("##value", info->options[index].c_str()))
                    {
                        for (int option = 0; option < static_cast<int>(info->options.size()); ++option)
                            if (ImGui::Selectable(info->options[option].c_str(), option == index) && option != index)
                            {
                                value[0] = static_cast<float>(option);
                                changed = true;
                            }
                        ImGui::EndCombo();
                    }
                    break;
                }
                case Kind::Int:
                {
                    int number = static_cast<int>(value[0]);
                    const auto range = info->max - info->min;
                    const auto speed = range < 400.0f ? 0.1f : std::max(1.0f, std::abs(value[0]) * 0.01f);
                    if (ImGui::DragInt("##value", &number, speed, static_cast<int>(info->min),
                                       static_cast<int>(info->max), "%d", ImGuiSliderFlags_AlwaysClamp))
                    {
                        value[0] = static_cast<float>(number);
                        changed = true;
                    }
                    break;
                }
                case Kind::Float:
                case Kind::Vector:
                {
                    // (a range of thousands or without end: a drag by the value's own size; a small one by the range)
                    const auto range = info->max - info->min;
                    float biggest = 0.0f;
                    for (int i = 0; i < info->count; ++i)
                        biggest = std::max(biggest, std::abs(value[i]));
                    const auto speed = range <= 1000.0f ? range / 400.0f : std::max(0.05f, biggest * 0.01f);
                    const char* format = range <= 20.0f ? "%.3f" : "%.2f";
                    changed = ImGui::DragScalarN("##value", ImGuiDataType_Float, value.data(), info->count, speed,
                                                 &info->min, &info->max, format, ImGuiSliderFlags_AlwaysClamp);
                    break;
                }
                case Kind::Color:
                    changed = info->count == 4
                                  ? ImGui::ColorEdit4("##value", value.data(), ImGuiColorEditFlags_Float)
                                  : ImGui::ColorEdit3("##value", value.data(), ImGuiColorEditFlags_Float);
                    break;
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && heldValue)
                DvarControls::Release(dvar);
            else if (changed)
                DvarControls::Hold(dvar, value);
            // (a value held here, not the game's own: marked, as a changed row is)
            if (heldValue)
            {
                const auto min = ImGui::GetItemRectMin();
                ImGui::GetWindowDrawList()->AddCircleFilled(
                    ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth() * LOOK_COLUMN - ImGui::GetFontSize() * 0.6f,
                           (min.y + ImGui::GetItemRectMax().y) * 0.5f),
                    ImGui::GetFontSize() * 0.18f, ImGui::GetColorU32(ImGuiCol_ButtonActive));
            }
        }
        if (removable)
        {
            ImGui::SameLine();
            removed = ImGui::Button(ICON_FA_XMARK "##remove", ImVec2(ImGui::GetFrameHeight(), 0));
            ImGui::SetItemTooltip("Take %s out of the list (its value back to the game's)", id.c_str());
        }
        ImGui::PopID();
        return removed;
    }

    // The game's fog, set as its scripts set it (Components::DvarControls keeps it and puts it in each frame)
    void VisualsMenu::RenderFog()
    {
        namespace DvarControls = Components::DvarControls;
        using Components::VisualsLogic::Section;
        if (!Mod::GetGameInterface()->HasFogControls())
            return;
        bool reset = false;
        const bool open = DrawSection(Section::Fog, ICON_FA_SMOG "  Fog", "Back to the map's fog", &reset);
        auto state = DvarControls::GetFog();
        bool changed = false;
        // (Reset: the map's fog back, and the values here forgotten: the next time starts over)
        if (reset && (state.on || state.set))
        {
            state.on = false;
            state.set = false;
            changed = true;
        }
        if (open)
        {
            if (ImGui::Checkbox("Set the Fog##fog", &state.on))
            {
                // (the first time: a fog that shows, a light haze from the camera on at every height, lying where the
                // map's does; after that the values set here, kept while it is off)
                if (state.on && !state.set)
                {
                    Types::Fog first;
                    first.start = 0.0f;
                    first.halfDistance = 1200.0f;
                    first.halfHeight = 20000.0f;
                    first.color = {0.55f, 0.6f, 0.66f};
                    first.opacity = 0.85f;
                    first.sunColor = first.color;
                    first.sunOpacity = 0.0f;
                    if (const auto own = Mod::GetGameInterface()->GetFog())
                    {
                        first.baseHeight = own->baseHeight;
                        first.sunPitch = own->sunPitch;
                        first.sunYaw = own->sunYaw;
                        first.sunInnerAngle = own->sunInnerAngle;
                        first.sunOuterAngle = own->sunOuterAngle;
                    }
                    state.fog = first;
                    state.set = true;
                }
                changed = true;
            }
            ImGui::SetItemTooltip("The fog from the values below instead of the map's own. Turned off and on again it "
                                  "keeps them; Reset starts over");
            // fogs kept by name, to set again, and one by chance
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
            if (ImGui::BeginCombo("##fogPreset", "Presets"))
            {
                static char name[64] = "";
                // (copied: saving or deleting one changes the list)
                const auto presets = DvarControls::GetFogPresets();
                std::string deleted;
                for (const auto& [kept, fog] : presets)
                {
                    ImGui::PushID(kept.c_str());
                    if (ImGui::Selectable(kept.c_str(), false, ImGuiSelectableFlags_AllowOverlap,
                                          ImVec2(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() -
                                                     ImGui::GetStyle().ItemSpacing.x,
                                                 0)))
                    {
                        state.fog = fog;
                        state.on = state.set = true;
                        changed = true;
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton(ICON_FA_XMARK))
                        deleted = kept;
                    ImGui::SetItemTooltip("Delete this preset");
                    ImGui::PopID();
                }
                if (!deleted.empty())
                    DvarControls::DeleteFogPreset(deleted);
                if (presets.empty())
                    ImGui::TextDisabled("None yet");
                ImGui::Separator();
                ImGui::BeginDisabled(!state.on);
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
                const bool entered = ImGui::InputTextWithHint("##fogPresetName", "name", name, sizeof(name),
                                                              ImGuiInputTextFlags_EnterReturnsTrue);
                ImGui::SameLine();
                if ((ImGui::Button(ICON_FA_FLOPPY_DISK " Save##fogPreset") || entered) && name[0])
                {
                    DvarControls::SaveFogPreset(name, state.fog);
                    name[0] = 0;
                }
                ImGui::SetItemTooltip("Keeps the fog as it is set now under this name (a name there is, is replaced)");
                ImGui::EndDisabled();
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("Fogs you saved, to set again; save the one set now under a name");
            ImGui::SameLine();
            if (ImGui::Button(ICON_FA_DICE "##fogRandom", ImVec2(ImGui::GetFrameHeight(), 0)))
            {
                static std::mt19937 chance{std::random_device{}()};
                const auto between = [&](float low, float high) {
                    return std::uniform_real_distribution<float>(low, high)(chance);
                };
                Types::Fog fog = state.set ? state.fog : Types::Fog{};
                fog.start = between(0.0f, 300.0f);
                fog.halfDistance = std::exp(between(std::log(300.0f), std::log(12000.0f)));
                fog.halfHeight = std::exp(between(std::log(500.0f), std::log(60000.0f)));
                ImGui::ColorConvertHSVtoRGB(between(0.0f, 1.0f), between(0.2f, 0.9f), 1.0f, fog.color.r, fog.color.g,
                                            fog.color.b);
                fog.brightness = std::exp(between(std::log(1.0f), std::log(40.0f)));
                fog.opacity = between(0.5f, 1.0f);
                ImGui::ColorConvertHSVtoRGB(between(0.0f, 1.0f), between(0.2f, 0.9f), 1.0f, fog.sunColor.r,
                                            fog.sunColor.g, fog.sunColor.b);
                fog.sunBrightness = fog.brightness * between(0.8f, 2.0f);
                fog.sunOpacity = between(0.0f, 1.0f);
                fog.sunInnerAngle = between(0.0f, 20.0f);
                fog.sunOuterAngle = fog.sunInnerAngle + between(10.0f, 60.0f);
                // (lying where the map's does, the first time)
                if (!state.set)
                    if (const auto own = Mod::GetGameInterface()->GetFog())
                    {
                        fog.baseHeight = own->baseHeight;
                        fog.sunPitch = own->sunPitch;
                        fog.sunYaw = own->sunYaw;
                    }
                state.fog = fog;
                state.on = state.set = true;
                changed = true;
            }
            ImGui::SetItemTooltip("A fog by chance: its distances, colors and brightness");
            if (state.on)
            {
                auto& fog = state.fog;
                const auto x = ImGui::GetWindowWidth() * LOOK_COLUMN;
                const auto width = ImGui::GetWindowWidth() * (1.0f - LOOK_COLUMN) - ImGui::GetStyle().WindowPadding.x;
                const auto label = [&](const char* text, const char* tooltip) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(text);
                    ImGui::SetItemTooltip("%s", tooltip);
                    ImGui::SameLine();
                    ImGui::SetCursorPosX(x);
                    ImGui::SetNextItemWidth(width);
                };
                const auto number = [&](const char* text, const char* id, float* value, float min, float max,
                                        float speed, const char* format, const char* tooltip) {
                    label(text, tooltip);
                    changed |= ImGui::DragFloat(id, value, speed, min, max, format, ImGuiSliderFlags_AlwaysClamp);
                };
                number("Start", "##fogStart", &fog.start, 0.0f, 100000.0f, std::max(1.0f, fog.start * 0.01f), "%.0f",
                       "How far from the camera the fog begins");
                number("Half Distance", "##fogHalf", &fog.halfDistance, 1.0f, 1000000.0f,
                       std::max(1.0f, fog.halfDistance * 0.01f), "%.0f",
                       "How far past its start the fog hides half of what is behind it: smaller is thicker");
                number("Height", "##fogBase", &fog.baseHeight, -100000.0f, 100000.0f, 5.0f, "%.0f",
                       "The height the fog lies at: under it the fog is whole");
                number("Height Falloff", "##fogHalfHeight", &fog.halfHeight, 1.0f, 1000000.0f,
                       std::max(1.0f, fog.halfHeight * 0.01f), "%.0f",
                       "How far above its height the fog is half as thick");
                label("Color", "The fog's color");
                changed |= ImGui::ColorEdit3("##fogColor", glm::value_ptr(fog.color), ImGuiColorEditFlags_Float);
                number("Brightness", "##fogBrightness", &fog.brightness, 0.0f, 200.0f,
                       std::max(0.01f, fog.brightness * 0.01f), "%.2f",
                       "How bright the fog's color is: 1 is dark in a day's light, a day's haze about 10");
                number("Opacity", "##fogOpacity", &fog.opacity, 0.0f, 1.0f, 0.005f, "%.2f",
                       "How much the fog hides at its thickest");
                label("Sun Color", "The fog's color towards its sun (between the two angles below)");
                changed |= ImGui::ColorEdit3("##fogSunColor", glm::value_ptr(fog.sunColor), ImGuiColorEditFlags_Float);
                number("Sun Brightness", "##fogSunBrightness", &fog.sunBrightness, 0.0f, 200.0f,
                       std::max(0.01f, fog.sunBrightness * 0.01f), "%.2f", "How bright the color towards the sun is");
                number("Sun Opacity", "##fogSunOpacity", &fog.sunOpacity, 0.0f, 1.0f, 0.005f, "%.2f",
                       "How much the fog hides towards its sun");
                number("Sun Inner Angle", "##fogSunInner", &fog.sunInnerAngle, 0.0f, 180.0f, 0.5f, "%.0f\xC2\xB0",
                       "Within this angle of its sun the fog is all the sun's color");
                number("Sun Outer Angle", "##fogSunOuter", &fog.sunOuterAngle, 0.0f, 180.0f, 0.5f, "%.0f\xC2\xB0",
                       "Past this angle of its sun the fog is all its own color");
                number("Sun Elevation", "##fogSunPitch", &fog.sunPitch, -180.0f, 180.0f, 0.5f, "%.0f\xC2\xB0",
                       "The fog's sun: how high it is");
                number("Sun Rotation", "##fogSunYaw", &fog.sunYaw, -360.0f, 360.0f, 0.5f, "%.0f\xC2\xB0",
                       "The fog's sun: which way it is, round the horizon");
            }
        }
        if (changed)
            DvarControls::SetFog(state);
        EndSection(Section::Fog);
    }

    // The Low Poly look (a D3D11 game's): small blocky textures and simple models, in the view and in what is recorded
    void VisualsMenu::RenderLowPoly()
    {
        namespace DvarControls = Components::DvarControls;
        using Components::VisualsLogic::Section;
        if (Renderer::GetApi() != Types::GraphicsApi::D3D11)
            return;
        bool reset = false;
        const bool open = DrawSection(Section::LowPoly, ICON_FA_CUBES "  Low Poly", "Back to off", &reset);
        auto state = DvarControls::GetRetro();
        bool changed = false;
        if (reset)
        {
            const DvarControls::RetroState defaults{};
            changed = state.on != defaults.on || state.blockyTextures != defaults.blockyTextures ||
                      state.textureDetail != defaults.textureDetail ||
                      state.modelSimplicity != defaults.modelSimplicity;
            state = defaults;
        }
        if (open)
        {
            const auto x = ImGui::GetWindowWidth() * LOOK_COLUMN;
            const auto width = ImGui::GetWindowWidth() * (1.0f - LOOK_COLUMN) - ImGui::GetStyle().WindowPadding.x;
            const auto label = [&](const char* text, const char* tooltip) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(text);
                ImGui::SetItemTooltip("%s", tooltip);
                ImGui::SameLine();
                ImGui::SetCursorPosX(x);
                ImGui::SetNextItemWidth(width);
            };
            label("Low Poly Look", "Small blocky textures and simple models, as set below");
            changed |= ImGui::Checkbox("##lowPolyOn", &state.on);
            ImGui::BeginDisabled(!state.on);
            label("Blocky Textures", "The textures unfiltered: each of their pixels a square");
            changed |= ImGui::Checkbox("##lowPolyBlocky", &state.blockyTextures);
            ImGui::BeginDisabled(!state.blockyTextures);
            label("Texture Size", "How small the textures are: each step halves them. The same at any distance");
            const auto size = state.textureDetail == 0 ? std::string("full")
                                                       : std::format("1/{}", 1 << state.textureDetail);
            changed |= ImGui::SliderInt("##lowPolyDetail", &state.textureDetail, 0, 6, size.c_str(),
                                        ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
            label("Simple Models", "How much sooner the models turn to their simpler ones (1: as the game does)");
            changed |= ImGui::SliderFloat("##lowPolyModels", &state.modelSimplicity, 1.0f, 8.0f, "%.1fx",
                                          ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
        }
        if (changed)
            DvarControls::SetRetro(state);
        EndSection(Section::LowPoly);
    }

    // Dvars of the game's the user adds by name, each with a control by what it is
    void VisualsMenu::RenderDvars()
    {
        namespace DvarControls = Components::DvarControls;
        using Components::VisualsLogic::Section;
        // (a game without them: GetDvarInfo has none for a dvar every game has)
        if (!Mod::GetGameInterface()->GetDvarInfo("timescale"))
            return;
        const bool open = DrawSection(Section::Dvars, ICON_FA_TERMINAL "  Dvars", nullptr, nullptr);
        if (open)
        {
            static char name[96] = "";
            static std::string why;
            const auto add = ImGui::CalcTextSize(ICON_FA_PLUS " Add").x + ImGui::GetStyle().FramePadding.x * 2;
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - add - ImGui::GetStyle().ItemSpacing.x);
            const bool entered = ImGui::InputTextWithHint("##dvarName", "part of a dvar's name, or a name and a value", name,
                                                          sizeof(name), ImGuiInputTextFlags_EnterReturnsTrue);
            const bool boxClicked = ImGui::IsItemActivated();
            ImGui::SameLine();
            if ((ImGui::Button(ICON_FA_PLUS " Add##dvar") || entered) && name[0])
            {
                why.clear();
                if (DvarControls::Add(name, why))
                    name[0] = 0;
            }
            ImGui::SetItemTooltip("Adds the dvar with a control of its own. What is set here is kept and set again "
                                  "each time; right-click a value for the game's own");
            // (the game's dvars with the letters typed in their names, to pick from: read as the box is clicked)
            static std::vector<std::string> names;
            static bool namesRead = false;
            if (boxClicked || !std::exchange(namesRead, true))
            {
                names = Mod::GetGameInterface()->GetDvarNames();
                std::ranges::sort(names);
            }
            if (!why.empty())
                ImGui::TextDisabled("%s", why.c_str());
            {
                std::string typed(name);
                if (const auto space = typed.find(' '); space != std::string::npos)
                    typed.erase(space);
                std::ranges::transform(typed, typed.begin(), [](unsigned char c) { return std::tolower(c); });
                if (typed.size() >= 2)
                {
                    constexpr std::size_t SHOWN = 12;
                    const auto& added = DvarControls::GetAdded();
                    std::vector<const std::string*> matches;
                    std::size_t more = 0;
                    for (const auto& each : names)
                    {
                        std::string lower(each);
                        std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return std::tolower(c); });
                        if (lower.find(typed) == std::string::npos || std::ranges::find(added, each) != added.end())
                            continue;
                        if (matches.size() < SHOWN)
                            matches.push_back(&each);
                        else
                            ++more;
                    }
                    for (const auto match : matches)
                        if (ImGui::Selectable(std::format(ICON_FA_PLUS "  {}##suggest", *match).c_str()))
                        {
                            why.clear();
                            if (DvarControls::Add(*match, why))
                                name[0] = 0;
                            break;
                        }
                    if (more > 0)
                        ImGui::TextDisabled("... and %zu more: type more of the name", more);
                    if (!matches.empty())
                        ImGui::Separator();
                }
            }
            // the basic ones (those this game has), folded away until asked for
            if (ImGui::TreeNodeEx("Basic##dvarsBasic", ImGuiTreeNodeFlags_SpanAvailWidth))
            {
                const auto half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
                if (ImGui::Button("Set movie values##dvarsBasic", ImVec2(half, 0)))
                {
                    const auto set = DvarControls::ApplyBasic();
                    Toasts::Show(std::format("{} of {} basic dvars set", set, DvarControls::BASIC.size()), true);
                }
                ImGui::SetItemTooltip("Sets every one of these to a movie config's usual value (no HUD icons or names, "
                                      "best texture filtering and detail, and so on) and keeps them there");
                ImGui::SameLine();
                if (ImGui::Button("Back to the game's##dvarsBasic", ImVec2(half, 0)))
                    DvarControls::ReleaseBasic();
                ImGui::SetItemTooltip("Lets go of all of these: each back to the game's own value");
                const auto& added = DvarControls::GetAdded();
                for (const auto& basic : DvarControls::BASIC)
                    if (std::ranges::find(added, basic.name) == added.end() &&
                        Mod::GetGameInterface()->GetDvarInfo(basic.name))
                        DrawDvarRow(basic.name, std::string(basic.name).c_str(), nullptr, false);
                ImGui::TreePop();
            }
            std::optional<std::string> removed;
            for (const auto& dvar : DvarControls::GetAdded())
                if (DrawDvarRow(dvar, dvar.c_str(), nullptr, true))
                    removed = dvar;
            if (removed)
                DvarControls::Remove(*removed);
        }
        EndSection(Section::Dvars);
    }

    // The pin over the game view while the Lens rows are shown, and a pick there while Pick Focus waits for one
    glm::vec3 VisualsMenu::ToSun() const
    {
        auto toSun = MathUtils::AnglesToAxis(visuals.sunDirection)[0];
        return toSun.z < 0.0f ? -toSun : toSun;
    }

    glm::vec3 VisualsMenu::SunAngles(glm::vec3 toSun) const
    {
        // (the map's angles give the light's way, down, when their forward is down: kept so)
        const bool lightsWay = MathUtils::AnglesToAxis(defaultVisuals.sunDirection)[0].z < 0.0f;
        const auto forward = lightsWay ? -toSun : toSun;
        const float pitch = -glm::degrees(std::asin(std::clamp(forward.z, -1.0f, 1.0f)));
        const float yaw = glm::degrees(std::atan2(forward.y, forward.x));
        return {pitch, yaw, visuals.sunDirection.z};
    }

    void VisualsMenu::DrawSunAim()
    {
        const bool shown = ImGui::GetFrameCount() - sunRowsShownAt <= 2;
        const auto view = Components::Tracking::GetView();
        if (!shown || !view || Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
        {
            aimingSun = draggingSun = false;
            return;
        }
        const auto gameView = UIManager::Get().GetUIComponent<GameView>(Component::Component::GameView);
        const auto position = gameView->GetViewportPosition();
        const auto size = gameView->GetViewportSize();
        if (size.x <= 0 || size.y <= 0)
            return;
        auto* drawList = ImGui::GetWindowDrawList();
        const auto mouse = ImGui::GetIO().MousePos;

        // aiming: the sun follows the mouse while it's held on the picture, a key (or a step) on letting go
        if (aimingSun)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                aimingSun = draggingSun = false;
                return;
            }
            const bool over = mouse.x >= position.x && mouse.y >= position.y && mouse.x < position.x + size.x &&
                              mouse.y < position.y + size.y && !gameView->IsMouseOverOverlay();
            if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                draggingSun = true;
            if (draggingSun)
            {
                const glm::vec2 uv = Components::Lens::PictureToRender(
                    glm::vec2(std::clamp((mouse.x - position.x) / size.x, 0.0f, 1.0f),
                              std::clamp((mouse.y - position.y) / size.y, 0.0f, 1.0f)));
                const auto point = Components::Tracking::Unproject(uv, 1000.0f, *view);
                visuals.sunDirection = SunAngles(glm::normalize(point - view->position));
                UpdateSun();
                if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                {
                    draggingSun = false;
                    aimingSun = false;
                    ImGuiEx::Keyframeable::KeyValueHere(
                        Components::KeyframeManager::Get().GetProperty(Property::SunLightDirection),
                        Types::KeyframeValue(visuals.sunDirection), "Aim the Sun");
                    NameChange("aim the sun", "Sun aimed");
                }
            }
            if (over || draggingSun)
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_None);
                const auto color = IM_COL32(255, 230, 150, 230);
                drawList->AddLine(mouse - ImVec2(14, 0), mouse + ImVec2(15, 0), color, 1.5f);
                drawList->AddLine(mouse - ImVec2(0, 14), mouse + ImVec2(0, 15), color, 1.5f);
                drawList->AddText(mouse + ImVec2(12, 10), color, draggingSun ? "let go to place it" : "drag the sun");
            }
        }

        // where the sun is: its disc and rays, or an arrow at the edge toward it (behind or off the picture)
        const auto toSun = ToSun();
        const auto color = ImGui::GetColorU32(ImVec4(std::min(visuals.sunColor.x, 1.0f) * 0.5f + 0.5f,
                                                     std::min(visuals.sunColor.y, 1.0f) * 0.5f + 0.5f,
                                                     std::min(visuals.sunColor.z, 1.0f) * 0.5f + 0.5f, 0.95f));
        const auto shadow = IM_COL32(0, 0, 0, 140);
        const auto projected = Components::Tracking::Project(view->position + toSun * 10000.0f, *view);
        // (the mark's place and the lens flare's sun, now and then in the log, side by side: they're meant to be the
        // same place)
        static std::uint64_t sunLoggedAt = 0;
        if (GetTickCount64() - sunLoggedAt >= 2000)
        {
            sunLoggedAt = GetTickCount64();
            const auto where = [](const std::optional<glm::vec2>& uv) {
                return uv ? std::format("({:.3f} {:.3f})", uv->x, uv->y) : std::string("none");
            };
            LOG_DEBUG("Sun aim: the editor's sun angles ({:.1f} {:.1f} {:.1f}), toward the sky ({:.2f} {:.2f} {:.2f}); "
                      "its mark is at {}, the lens flare's sun at {}",
                      visuals.sunDirection.x, visuals.sunDirection.y, visuals.sunDirection.z, toSun.x, toSun.y,
                      toSun.z,
                      where(projected ? std::optional<glm::vec2>(projected->uv) : std::nullopt),
                      where(Components::LensFlare::GetSunPosition()));
        }
        const ImVec2 middle = position + size * 0.5f;
        if (projected && projected->uv.x >= 0.0f && projected->uv.x <= 1.0f && projected->uv.y >= 0.0f &&
            projected->uv.y <= 1.0f)
        {
            const ImVec2 at = position + ImVec2(projected->uv.x * size.x, projected->uv.y * size.y);
            drawList->AddLine(middle, at, IM_COL32(255, 255, 255, 50), 1.0f);
            drawList->AddCircle(at, 9.0f, shadow, 24, 4.0f);
            drawList->AddCircle(at, 9.0f, color, 24, 2.0f);
            for (int i = 0; i < 8; ++i)
            {
                const float a = i * 0.785398f;
                const ImVec2 d(std::cos(a), std::sin(a));
                drawList->AddLine(at + d * 13.0f, at + d * 19.0f, color, 2.0f);
            }
        }
        else
        {
            // toward it on the picture's plane (its direction in the view's left and up)
            const glm::vec2 way(-glm::dot(toSun, view->axis[1]), -glm::dot(toSun, view->axis[2]));
            if (glm::length(way) < 0.0001f)
                return;
            const auto unit = glm::normalize(way);
            const float reach = std::min(std::abs(size.x * 0.5f / std::max(std::abs(unit.x), 0.0001f)),
                                         std::abs(size.y * 0.5f / std::max(std::abs(unit.y), 0.0001f))) -
                                24.0f;
            const ImVec2 tip = middle + ImVec2(unit.x, unit.y) * reach;
            const ImVec2 side(-unit.y * 8.0f, unit.x * 8.0f);
            const ImVec2 back = tip - ImVec2(unit.x, unit.y) * 14.0f;
            drawList->AddTriangleFilled(tip, back + side, back - side, color);
            drawList->AddText(back - ImVec2(unit.x, unit.y) * 18.0f - ImVec2(14.0f, 7.0f), color, "sun");
        }
    }

    void VisualsMenu::DrawFocusPin()
    {
        auto& dof = visuals.dof;
        const bool lensOn = dof.enabled && dof.GetDepthBlur() == Types::DoF::BLUR_LENS;
        const bool shown = ImGui::GetFrameCount() - lensRowsShownAt <= 2;
        // (Auto focus has no pin, it finds the subject itself: what it looks at and found is drawn instead)
        const bool automatic = static_cast<int>(dof.focusMode) == Types::DoF::FOCUS_AUTO;
        const bool active = lensOn && shown && Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo;
        if (!active || automatic)
        {
            pickingFocus = false;
            pickingFocus2 = false;
        }
        if (!active)
            return;
        const auto gameView = UIManager::Get().GetUIComponent<GameView>(Component::Component::GameView);
        const auto position = gameView->GetViewportPosition();
        const auto size = gameView->GetViewportSize();
        if (size.x <= 0 || size.y <= 0)
            return;
        if (automatic)
        {
            DrawAutoFocusView(position, size);
            return;
        }
        auto* drawList = ImGui::GetWindowDrawList();

        // the second sharp point's pick: what's clicked is followed (RenderLens takes the pick)
        if (pickingFocus2)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                pickingFocus2 = false;
                return;
            }
            const auto mouse = ImGui::GetIO().MousePos;
            const bool over = mouse.x >= position.x && mouse.y >= position.y && mouse.x < position.x + size.x &&
                              mouse.y < position.y + size.y && !gameView->IsMouseOverOverlay();
            if (over)
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_None);
                const auto color = IM_COL32(120, 220, 255, 230);
                drawList->AddLine(mouse - ImVec2(14, 0), mouse + ImVec2(15, 0), color, 1.5f);
                drawList->AddLine(mouse - ImVec2(0, 14), mouse + ImVec2(0, 15), color, 1.5f);
                drawList->AddText(mouse + ImVec2(12, 10), color, "click the second place to keep sharp");
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    pickingFocus2 = false;
                    focusPicker2.Begin(glm::vec2(std::clamp((mouse.x - position.x) / size.x, 0.0f, 1.0f),
                                                 std::clamp((mouse.y - position.y) / size.y, 0.0f, 1.0f)),
                                       Components::Tracking::GetFocusTrack2().bone);
                }
                return;
            }
        }

        // the second sharp point: a ring with a dot, in blue, where it is now
        if (const auto second = D3D11::GetTrackedFocus2())
        {
            const ImVec2 pin2(position.x + second->x * size.x, position.y + second->y * size.y);
            drawList->AddCircle(pin2, 9.0f, IM_COL32(0, 0, 0, 160), 0, 3.5f);
            drawList->AddCircle(pin2, 9.0f, IM_COL32(120, 220, 255, 255), 0, 2.0f);
            drawList->AddCircleFilled(pin2, 2.0f, IM_COL32(120, 220, 255, 255));
        }

        if (pickingFocus)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                pickingFocus = false;
                return;
            }
            const auto mouse = ImGui::GetIO().MousePos;
            const bool over = mouse.x >= position.x && mouse.y >= position.y && mouse.x < position.x + size.x &&
                              mouse.y < position.y + size.y && !gameView->IsMouseOverOverlay();
            if (over)
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_None);
                const auto color = IM_COL32(255, 255, 255, 230);
                drawList->AddLine(mouse - ImVec2(14, 0), mouse + ImVec2(15, 0), color, 1.5f);
                drawList->AddLine(mouse - ImVec2(0, 14), mouse + ImVec2(0, 15), color, 1.5f);
                drawList->AddText(mouse + ImVec2(12, 10), color, "click where it should be sharp");
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                    static_cast<int>(dof.focusMode) == Types::DoF::FOCUS_TRACK)
                {
                    // Track: what's clicked followed (RenderLens takes the pick)
                    pickingFocus = false;
                    focusPicker.Begin(glm::vec2(std::clamp((mouse.x - position.x) / size.x, 0.0f, 1.0f),
                                                std::clamp((mouse.y - position.y) / size.y, 0.0f, 1.0f)),
                                      Components::Tracking::GetFocusTrack().bone);
                }
                else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                {
                    pickingFocus = false;
                    // (where it is in the picture the game drew, under the lens's bend)
                    const auto picked = glm::clamp(
                        Components::Lens::PictureToRender(glm::vec2((mouse.x - position.x) / size.x,
                                                                    (mouse.y - position.y) / size.y)),
                        glm::vec2(0.0f), glm::vec2(1.0f));
                    dof.focusPointX = picked.x;
                    dof.focusPointY = picked.y;
                    auto& keyframes = Components::KeyframeManager::Get();
                    ImGuiEx::Keyframeable::KeyValueHere(keyframes.GetProperty(Property::DepthOfFieldFocusPointX),
                                                        Types::KeyframeValue(dof.focusPointX), "Pick Focus");
                    ImGuiEx::Keyframeable::KeyValueHere(keyframes.GetProperty(Property::DepthOfFieldFocusPointY),
                                                        Types::KeyframeValue(dof.focusPointY), "Pick Focus");
                    applyPickedDistance = static_cast<int>(dof.focusMode) == Types::DoF::FOCUS_DISTANCE;
                    pickedAtFrame = ImGui::GetFrameCount();
                    NameChange("pick the focus", "Focus picked");
                    UpdateDof();
                }
                return;
            }
        }

        // the pin: a ring with a dot (on what Track follows, where it is now)
        auto pinAt = glm::vec2(dof.focusPointX, dof.focusPointY);
        if (static_cast<int>(dof.focusMode) == Types::DoF::FOCUS_TRACK)
        {
            const auto tracked = D3D11::GetTrackedFocus();
            if (!tracked)
                return;
            pinAt = *tracked;
        }
        const ImVec2 pin(position.x + pinAt.x * size.x, position.y + pinAt.y * size.y);
        drawList->AddCircle(pin, 9.0f, IM_COL32(0, 0, 0, 160), 0, 3.5f);
        drawList->AddCircle(pin, 9.0f, IM_COL32(255, 210, 60, 255), 0, 2.0f);
        drawList->AddCircleFilled(pin, 2.0f, IM_COL32(255, 210, 60, 255));
    }

    // Auto focus over the game view, so its settings can be seen at work: the rings of its Look Area (it counts mostly
    // what's inside the inner one, a little what's between them and hardly what's outside the outer: the lens's shader
    // weighs the picture by a gaussian 0.45 of the picture's height times the Look Area wide, one and two of its widths
    // out being the rings), and where it found the subject, a green ring with its distance and, while the focus is on
    // its way there (Smoothing), the distance it is at. Only while Smoothing, Look Area or Subject Size is hovered or
    // being dragged (autoFocusTouchedAt), and a moment after: held, then faded out
    void VisualsMenu::DrawAutoFocusView(ImVec2 position, ImVec2 size)
    {
        constexpr double HOLD = 0.6;  // seconds
        constexpr double FADE = 0.5;
        const double age = ImGui::GetTime() - autoFocusTouchedAt;
        const float visible = age <= HOLD ? 1.0f : static_cast<float>(std::clamp(1.0 - (age - HOLD) / FADE, 0.0, 1.0));
        if (visible <= 0.0f)
            return;
        const auto faded = [visible](ImU32 color) {
            const auto alpha = static_cast<ImU32>(static_cast<float>(color >> IM_COL32_A_SHIFT) * visible);
            return (color & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
        };

        const auto& dof = visuals.dof;
        auto* drawList = ImGui::GetWindowDrawList();
        const ImVec2 corner(position.x + size.x, position.y + size.y);
        drawList->PushClipRect(position, corner, true);

        const float width = std::max(dof.autoFocusArea, 0.1f) * 0.45f * size.y;
        const ImVec2 middle(position.x + size.x * 0.5f, position.y + size.y * 0.5f);
        const auto inner = faded(IM_COL32(255, 210, 60, 220));
        const auto outer = faded(IM_COL32(255, 210, 60, 130));
        drawList->AddCircle(middle, width, faded(IM_COL32(0, 0, 0, 90)), 96, 3.5f);
        drawList->AddCircle(middle, width, inner, 96, 1.75f);
        drawList->AddCircle(middle, width * 2.0f, faded(IM_COL32(0, 0, 0, 60)), 128, 3.0f);
        drawList->AddCircle(middle, width * 2.0f, outer, 128, 1.25f);
        const auto shadowed = [&](ImVec2 at, ImU32 color, const std::string& text) {
            drawList->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), faded(IM_COL32(0, 0, 0, 230)), text.c_str());
            drawList->AddText(at, color, text.c_str());
        };
        shadowed(ImVec2(middle.x + 6.0f, middle.y - width - 16.0f), inner, "look area");

        const auto found = D3D11::GetAutoFocusInfo();
        const auto marker = faded(IM_COL32(110, 255, 150, 255));
        if (found && found->subject > 0.0f)
        {
            const ImVec2 at(position.x + found->at.x * size.x, position.y + found->at.y * size.y);
            drawList->AddCircle(at, 11.0f, faded(IM_COL32(0, 0, 0, 170)), 0, 4.0f);
            drawList->AddCircle(at, 11.0f, marker, 0, 2.25f);
            drawList->AddCircleFilled(at, 2.5f, marker);
            // (the distance the focus is at is shown while it differs from the subject's by a few percent)
            auto label = std::format("{} {:.0f}", found->person ? "person" : "subject", found->subject);
            if (found->focus > 0.0f && std::abs(found->focus / found->subject - 1.0f) > 0.03f)
                label += std::format(", focus {:.0f}", found->focus);
            shadowed(ImVec2(at.x + 16.0f, at.y - 7.0f), marker, label);
        }
        else if (found)
        {
            shadowed(ImVec2(middle.x - 64.0f, middle.y - 7.0f), marker, "no subject in range");
        }
        drawList->PopClipRect();
    }

    // The Lens blur's rows: where it's sharp (with the distance at the picture's centre to focus on), the lens, and
    // the bokeh. Says whether a setting changed.
    // Bokeh presets: a combo that applies one (right-click deletes it; its name shows while the settings are as it
    // has them) and a button that saves the lens and bokeh as they are, by a name. What a preset holds is the lens and
    // its bokeh down to the last of them, not the focus (see Components::BokehPresets)
    bool VisualsMenu::RenderBokehPresets()
    {
        namespace Presets = Components::BokehPresets;
        auto& saved = PreferencesConfiguration::Get().bokehPresets;
        if (!saved.is_object())
            saved = nlohmann::json::object();
        auto& dof = visuals.dof;
        bool modified = false;

        std::vector<std::string> names;
        for (const auto& [name, _] : saved.items())
            names.push_back(name);
        std::string current;
        for (const auto& name : names)
            if (Presets::Matches(dof, saved[name]))
            {
                current = name;
                break;
            }

        const auto& style = ImGui::GetStyle();
        const auto saveWidth = ImGui::CalcTextSize(ICON_FA_FLOPPY_DISK " Save").x + style.FramePadding.x * 2;
        ImGui::PushID("bokehPresets");

        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - saveWidth - style.ItemSpacing.x);
        const auto preview = std::format(ICON_FA_BOOKMARK " {}", current.empty() ? "Bokeh Presets" : current);
        if (ImGui::BeginCombo("##presets", preview.c_str(), ImGuiComboFlags_HeightLarge))
        {
            if (names.empty())
                ImGui::TextDisabled("No presets yet: save one with the button next to this");
            for (const auto& name : names)
            {
                if (ImGui::Selectable(name.c_str(), name == current))
                {
                    Presets::Apply(dof, saved[name]);
                    NameChange(std::format("apply bokeh preset {}", name), std::format("Bokeh preset {} applied", name));
                    modified = true;
                }
                ImGui::SetItemTooltip("Right-click to delete it");
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
                {
                    saved.erase(name);
                    Configuration::Get().Write(true);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Puts a lens and bokeh saved before on this one: the lens, its shape, size and discs, "
                              "not the focus");

        ImGui::SameLine();
        constexpr auto SAVE_POPUP = "##saveBokehPreset";
        if (ImGui::Button(ICON_FA_FLOPPY_DISK " Save", ImVec2(saveWidth, 0)))
        {
            bokehPresetName = current;
            ImGui::OpenPopup(SAVE_POPUP);
        }
        ImGui::SetItemTooltip("Saves the lens and its bokeh as they are now, as a preset (not the focus)");
        if (ImGui::BeginPopup(SAVE_POPUP))
        {
            if (ImGui::IsWindowAppearing())
                ImGui::SetKeyboardFocusHere();
            char buffer[64];
            strncpy_s(buffer, bokehPresetName.c_str(), _TRUNCATE);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
            const bool entered = ImGui::InputTextWithHint("##bokehPresetName", "Name", buffer, sizeof(buffer),
                                                          ImGuiInputTextFlags_EnterReturnsTrue);
            bokehPresetName = buffer;
            // (spaces at its ends aren't a name)
            auto name = bokehPresetName;
            name.erase(0, name.find_first_not_of(' '));
            name.erase(name.find_last_not_of(' ') + 1);
            const bool exists = std::ranges::find(names, name) != names.end();
            ImGui::BeginDisabled(name.empty());
            if (ImGui::Button(exists ? "Replace" : "Save") || (entered && !name.empty()))
            {
                saved[name] = Presets::ToJson(dof);
                Configuration::Get().Write(true);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            if (exists)
                ImGui::SetItemTooltip("A preset of that name is replaced");
            ImGui::EndPopup();
        }
        ImGui::PopID();
        return modified;
    }

    // The aperture image's rows: the picture (a light shape on black, or one cut out of a transparent picture), how it is
    // turned and Invert. What the renderer says of the picture is shown under it (it draws a round bokeh till it can use
    // one). The picture is a project's (Components::ApertureImage), not a key's, so these rows have no diamonds.
    void VisualsMenu::RenderApertureImage()
    {
        namespace Aperture = Components::ApertureImage;
        auto settings = Aperture::GetSettings();
        const auto x = ImGui::GetWindowWidth() * LOOK_COLUMN;
        const auto width = ImGui::GetWindowWidth() * (1.0f - LOOK_COLUMN) - ImGui::GetStyle().WindowPadding.x;
        // (a label past the diamond's room, as the keyed rows have it, and the control in their column)
        const auto label = [&](const char* text) {
            ImGui::Dummy(ImVec2(ImGui::GetFontSize() * 1.5f, ImGui::GetFrameHeight()));
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            ImGui::SameLine();
            ImGui::SetCursorPosX(x);
            ImGui::SetNextItemWidth(width);
        };

        label("Aperture Image");
        const auto name = settings.imagePath.empty()
                              ? std::string("Choose...")
                              : PathUtils::ToUtf8(PathUtils::FromUtf8(settings.imagePath).filename());
        if (ImGui::Button(std::format("{}##apertureImage", name).c_str(), ImVec2(width, 0)))
        {
            if (const auto path = PathUtils::OpenFileDialog(
                    false, OFN_EXPLORER | OFN_FILEMUSTEXIST,
                    "Images\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.dds\0All Files\0*.*\0", "png"))
                settings.imagePath = PathUtils::ToUtf8(*path);
        }
        ImGui::SetItemTooltip("%s", settings.imagePath.empty()
                                        ? "The shape every out of focus light is blurred into: a light shape on black "
                                          "(a heart, a star, a logo), or a shape cut out of a transparent picture"
                                        : settings.imagePath.c_str());
        ImGui::PushTextWrapPos(0.0f);
        if (settings.imagePath.empty())
        {
            ImGui::TextDisabled("Until one is chosen the bokeh is round.");
        }
        else if (const auto problem = Aperture::GetImageError(settings.imagePath); !problem.empty())
        {
            ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1.0f), "Not used, the bokeh is round: %s", problem.c_str());
        }
        ImGui::PopTextWrapPos();

        label("Image Rotation");
        ImGuiEx::DragSlider("##apertureRotation", &settings.rotation, -180, 180, "%.0f\xC2\xB0", {.resetValue = 0.0f});
        ImGui::SetItemTooltip("Turns the shape, counter-clockwise about its middle");
        label("Invert Image");
        ImGui::Checkbox("##apertureInvert", &settings.invert);
        ImGui::SetItemTooltip("The dark of the picture is the shape, the light round it is not: for a dark shape on a "
                              "light picture");
        Aperture::SetSettings(settings);
    }

    // The Lens's tilt shift and its split diopter: two ways to put the sharpness in a part of the picture, whatever the
    // depth. Both are the lens blur's: the tilt shift's blur grows away from its band, and the split diopter has a
    // second sharp distance on one side of its line.
    bool VisualsMenu::RenderLensBands()
    {
        auto& dof = visuals.dof;
        const auto& defaults = defaultVisuals.dof;
        bool modified = false;
        constexpr auto DEGREES = "%.0f\xC2\xB0";

        ImGui::Dummy(ImVec2(0.0f, 5.0f));
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Tilt Shift");
        ImGui::SetItemTooltip("A band across the picture stays sharp, whatever the depth, and the rest blurs more the "
                              "farther it is from the band: how a tilted lens makes a scene look like a miniature "
                              "model's");
        modified = ImGuiEx::Keyframeable::SliderFloat("Tilt Amount", &dof.tiltBlur, 0, 1,
                                                      Property::DepthOfFieldTiltBlur, "%.2f",
                                                      {.resetValue = defaults.tiltBlur}) ||
                   modified;
        ImGui::SetItemTooltip("How much it blurs away from the band, as a part of the Bokeh Size (0 is off). It "
                              "joins the depth of field's blur, the larger of the two where they meet: with Blur "
                              "Amount at 0 the tilt shift is all there is");
        modified = ImGuiEx::Keyframeable::SliderFloat("Tilt Position", &dof.tiltPosition, 0, 1,
                                                      Property::DepthOfFieldTiltPosition, "%.2f",
                                                      {.resetValue = defaults.tiltPosition}) ||
                   modified;
        ImGui::SetItemTooltip("Where the band is, across the way it faces: 0 at one edge of the picture, 1 at the "
                              "other, 0.5 in the middle");
        modified = ImGuiEx::Keyframeable::SliderFloat("Tilt Angle", &dof.tiltAngle, -90, 90,
                                                      Property::DepthOfFieldTiltAngle, DEGREES,
                                                      {.resetValue = defaults.tiltAngle}) ||
                   modified;
        ImGui::SetItemTooltip("How the band is turned: 0 is level across the picture, 90 upright; above 0 it rises to "
                              "the right");
        modified = ImGuiEx::Keyframeable::SliderFloat("Tilt Width", &dof.tiltWidth, 0, 1,
                                                      Property::DepthOfFieldTiltWidth, "%.2f",
                                                      {.resetValue = defaults.tiltWidth}) ||
                   modified;
        ImGui::SetItemTooltip("How wide the sharp band is, as a part of the picture's height");
        modified = ImGuiEx::Keyframeable::SliderFloat("Tilt Softness", &dof.tiltSoftness, 0.01f, 1,
                                                      Property::DepthOfFieldTiltSoftness, "%.2f",
                                                      {.resetValue = defaults.tiltSoftness}) ||
                   modified;
        ImGui::SetItemTooltip("How far past the band's edge it takes to reach the most blur, as a part of the "
                              "picture's height: low is a quick change, high a gentle one");

        ImGui::Dummy(ImVec2(0.0f, 5.0f));
        modified = ImGuiEx::Keyframeable::Checkbox("Split Diopter", &dof.diopter,
                                                   Property::DepthOfFieldDiopterEnabled, "Split Diopter") ||
                   modified;
        ImGui::SetItemTooltip("Splits the picture along a line, with a second distance sharp on one side of it (a "
                              "half lens in front of the camera does that): a near thing on one side and a far one on "
                              "the other both sharp. Needs a Diopter Distance above 0");
        modified = ImGuiEx::Keyframeable::SliderFloat("Diopter Distance", &dof.diopterDistance, 0, 5000,
                                                      Property::DepthOfFieldDiopterDistance, "%.0f",
                                                      {.resetValue = defaults.diopterDistance}) ||
                   modified;
        ImGui::SetItemTooltip("How far away is sharp on the second side, in the game's units (about an inch each); "
                              "the Focus is sharp on the other");
        modified = ImGuiEx::Keyframeable::SliderFloat("Diopter Position", &dof.diopterPosition, 0, 1,
                                                      Property::DepthOfFieldDiopterPosition, "%.2f",
                                                      {.resetValue = defaults.diopterPosition}) ||
                   modified;
        ImGui::SetItemTooltip("Where the split is, across the way it faces: 0 at one edge of the picture, 1 at the "
                              "other, 0.5 in the middle");
        modified = ImGuiEx::Keyframeable::SliderFloat("Diopter Angle", &dof.diopterAngle, -180, 180,
                                                      Property::DepthOfFieldDiopterAngle, DEGREES,
                                                      {.resetValue = defaults.diopterAngle}) ||
                   modified;
        ImGui::SetItemTooltip("Which side has the second distance: 90 the right, -90 the left, 0 the bottom, 180 the "
                              "top, and a slanted split between");
        modified = ImGuiEx::Keyframeable::SliderFloat("Diopter Softness", &dof.diopterSoftness, 0.01f, 1,
                                                      Property::DepthOfFieldDiopterSoftness, "%.2f",
                                                      {.resetValue = defaults.diopterSoftness}) ||
                   modified;
        ImGui::SetItemTooltip("How wide the seam between the two sides is, as a part of the picture's height: low is "
                              "a sharp line, high a blend");
        return modified;
    }

    bool VisualsMenu::RenderLens()
    {
        auto& dof = visuals.dof;
        const auto& defaults = defaultVisuals.dof;
        bool modified = false;

        lensRowsShownAt = ImGui::GetFrameCount();
        ImGui::Dummy(ImVec2(0.0f, 5.0f));

        // where it focuses: a distance, or whatever is under the pin each frame
        {
            constexpr std::array MODES = {"Distance", "Follow Pin", "Track", "Auto"};
            Types::KeyframeValue value(dof.focusMode);
            modified = ImGuiEx::Keyframeable::Row(
                           "Focus", Property::DepthOfFieldFocusMode, value,
                           [&](const char* id, Types::KeyframeValue& edited) {
                               int mode = std::clamp(static_cast<int>(std::round(edited.floatingPoint)), 0, 3);
                               const bool changed =
                                   ImGui::Combo(id, &mode, MODES.data(), static_cast<int>(MODES.size()));
                               if (changed)
                                   edited.floatingPoint = static_cast<float>(mode);
                               return changed;
                           },
                           "Focus Mode") ||
                       modified;
            dof.focusMode = std::clamp(std::round(value.floatingPoint), 0.0f, 3.0f);
            ImGui::SetItemTooltip("Distance: sharp at the Focus Distance. Follow Pin: sharp at whatever is under the "
                                  "pin, as it moves. Track: sharp on a player (or a spot of the map) wherever it goes, "
                                  "without keys. Auto: sharp on the subject in frame, found by itself: the nearest "
                                  "sizeable thing about the picture's middle.");
        }
        const bool followPin = static_cast<int>(dof.focusMode) == Types::DoF::FOCUS_FOLLOW_POINT;
        const bool track = static_cast<int>(dof.focusMode) == Types::DoF::FOCUS_TRACK;
        const bool automatic = static_cast<int>(dof.focusMode) == Types::DoF::FOCUS_AUTO;

        // Track: what it follows, chosen or clicked on the picture
        auto focusTrack = Components::Tracking::GetFocusTrack();
        if (const auto picked = focusPicker.Poll())
        {
            focusTrack = *picked;
            Components::Tracking::SetFocusTrack(focusTrack);
            Components::KeyframeSerializer::WriteRecentSoon();
            modified = true;
        }
        if (track)
        {
            if (DrawTrackTarget("focusTrack", focusTrack))
            {
                Components::Tracking::SetFocusTrack(focusTrack);
                Components::KeyframeSerializer::WriteRecentSoon();
                modified = true;
            }
            if (ImGui::Button(pickingFocus             ? ICON_FA_CROSSHAIRS " Click the Picture..."
                              : focusPicker.IsWaiting() ? ICON_FA_CROSSHAIRS " Reading the depth..."
                                                        : ICON_FA_CROSSHAIRS " Pick on Picture"))
                pickingFocus = !pickingFocus;
            ImGui::SetItemTooltip("Then click a player to follow them, or a spot of the map to stay on it (Escape "
                                  "cancels)");
            if (focusTrack.kind != Types::TrackKind::None && !D3D11::GetTrackedFocus())
            {
                ImGui::SameLine();
                ImGui::TextDisabled("(not in view: its last distance kept)");
            }
        }

        if (track)
        {
        }
        else if (automatic)
        {
            // (while one of the three is hovered or dragged, the picture shows what Auto looks at and found:
            // DrawAutoFocusView)
            modified = ImGuiEx::Keyframeable::SliderFloat("Smoothing", &dof.focusSmoothing, 0, 2,
                                                          Property::DepthOfFieldFocusSmoothing, "%.2f s",
                                                          {.resetValue = defaults.focusSmoothing}) ||
                       modified;
            if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                autoFocusTouchedAt = ImGui::GetTime();
            ImGui::SetItemTooltip("How long the focus takes to move to a new subject, in the film's time\n(0 at once). A "
                                  "subject that moves is followed closely whatever this is");
            modified = ImGuiEx::Keyframeable::SliderFloat("Look Area", &dof.autoFocusArea, 0.2f, 1,
                                                          Property::DepthOfFieldAutoFocusArea, "%.2f",
                                                          {.resetValue = defaults.autoFocusArea}) ||
                       modified;
            if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                autoFocusTouchedAt = ImGui::GetTime();
            ImGui::SetItemTooltip("How much of the picture's middle it looks at for the subject:\nless ignores what is "
                                  "near the edges");
            modified = ImGuiEx::Keyframeable::SliderFloat("Subject Size", &dof.autoFocusSize, 0.02f, 0.4f,
                                                          Property::DepthOfFieldAutoFocusSize, "%.2f",
                                                          {.resetValue = defaults.autoFocusSize}) ||
                       modified;
            if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                autoFocusTouchedAt = ImGui::GetTime();
            ImGui::SetItemTooltip("How big a part of what it looks at a thing must be to be the\nsubject: smaller "
                                  "finds smaller and nearer things, larger only big ones");
            // (a person in that middle, found by where their head and chest are, before the nearest sizeable thing)
            if (ImGui::Checkbox("Prefer People", &dof.autoFocusPeople))
                modified = true;
            if (ImGui::IsItemHovered())
                autoFocusTouchedAt = ImGui::GetTime();
            ImGui::SetItemTooltip("Focus on a player or an actor in the middle of the picture (by where their head\nand "
                                  "chest are) before the nearest sizeable thing, so a gun or a wall in front\ndoesn't "
                                  "take the focus off them. Off: the nearest sizeable thing only");
            // what it found, so the settings can be seen at work
            if (const auto found = D3D11::GetAutoFocusInfo())
            {
                const auto focusedAt = found->focus <= 0.0f      ? std::string("not yet")
                                       : found->focus >= 50000.0f ? std::string("far away")
                                                                  : std::format("{:.0f}", found->focus);
                if (found->subject > 0.0f)
                    ImGui::TextDisabled("%s at %.0f, focused at %s", found->person ? "Person" : "Subject",
                                        found->subject, focusedAt.c_str());
                else
                    ImGui::TextDisabled("No subject in range, focused at %s", focusedAt.c_str());
            }
        }
        else if (followPin)
        {
            modified = ImGuiEx::Keyframeable::SliderFloat("Smoothing", &dof.focusSmoothing, 0, 2,
                                                          Property::DepthOfFieldFocusSmoothing, "%.2f s",
                                                          {.resetValue = defaults.focusSmoothing}) ||
                       modified;
            ImGui::SetItemTooltip("About how long the focus takes to get to something new under the pin, in the "
                                  "film's time (0 at once)");
        }
        else
        {
            modified = ImGuiEx::Keyframeable::SliderFloat("Focus Distance", &dof.focusDistance, 0, 5000,
                                                          Property::DepthOfFieldFocusDistance, "%.0f",
                                                          {.resetValue = defaults.focusDistance}) ||
                       modified;
            ImGui::SetItemTooltip("How far away is sharp, in the game's units (about an inch each)");
        }

        // the pin: picked on the picture, or moved with its rows
        if (!track && !automatic && ImGui::Button(pickingFocus ? ICON_FA_CROSSHAIRS " Click the Picture..."
                                                               : ICON_FA_CROSSHAIRS " Pick Focus"))
            pickingFocus = !pickingFocus;
        if (!track && !automatic)
            ImGui::SetItemTooltip("Then click on the picture where it should be sharp (Escape cancels)");
        if (const auto distance = D3D11::GetPointDepth(); distance && !track && !automatic)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("at the pin: %.0f", *distance);
            if (!followPin)
            {
                ImGui::SameLine();
                if (ImGui::SmallButton("Focus Here"))
                {
                    dof.focusDistance = std::clamp(*distance, 0.0f, 100000.0f);
                    ImGuiEx::Keyframeable::KeyValueHere(
                        Components::KeyframeManager::Get().GetProperty(Property::DepthOfFieldFocusDistance),
                        Types::KeyframeValue(dof.focusDistance), "Focus Distance");
                    modified = true;
                }
            }
        }
        if (!track && !automatic)
        {
            modified = ImGuiEx::Keyframeable::SliderFloat("Pin X", &dof.focusPointX, 0, 1,
                                                          Property::DepthOfFieldFocusPointX, "%.3f",
                                                          {.resetValue = defaults.focusPointX}) ||
                       modified;
            modified = ImGuiEx::Keyframeable::SliderFloat("Pin Y", &dof.focusPointY, 0, 1,
                                                          Property::DepthOfFieldFocusPointY, "%.3f",
                                                          {.resetValue = defaults.focusPointY}) ||
                       modified;
        }

        // a pick in Distance mode sets the distance once the depth there is read (a few frames later)
        if (applyPickedDistance && !followPin)
        {
            if (const auto distance = D3D11::GetPointDepth();
                distance && ImGui::GetFrameCount() - pickedAtFrame > 6)
            {
                applyPickedDistance = false;
                dof.focusDistance = std::clamp(*distance, 0.0f, 100000.0f);
                ImGuiEx::Keyframeable::KeyValueHere(
                    Components::KeyframeManager::Get().GetProperty(Property::DepthOfFieldFocusDistance),
                    Types::KeyframeValue(dof.focusDistance), "Focus Distance");
                modified = true;
            }
            else if (ImGui::GetFrameCount() - pickedAtFrame > 120)
            {
                applyPickedDistance = false;
            }
        }

        // a second sharp point: another place kept sharp as well (what is as far as it is, as far as the first focus),
        // followed as the first's Track is, not keyed
        {
            ImGui::Dummy(ImVec2(0.0f, 5.0f));
            auto focusTrack2 = Components::Tracking::GetFocusTrack2();
            if (const auto picked = focusPicker2.Poll())
            {
                focusTrack2 = *picked;
                Components::Tracking::SetFocusTrack2(focusTrack2);
                Components::KeyframeSerializer::WriteRecentSoon();
                modified = true;
            }
            const bool has = focusTrack2.kind != Types::TrackKind::None;
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Second sharp point");
            if (!has)
            {
                if (ImGui::Button(pickingFocus2             ? ICON_FA_CROSSHAIRS " Click the Picture..."
                                  : focusPicker2.IsWaiting() ? ICON_FA_CROSSHAIRS " Reading the depth..."
                                                             : ICON_FA_PLUS " Add a Second Point"))
                    pickingFocus2 = !pickingFocus2;
                ImGui::SetItemTooltip("Keeps a second place sharp as well: click on the picture, and whatever is as far "
                                      "away as it (a player, or a spot of the map that stays put as the camera moves) "
                                      "is sharp too, with the blur growing away from both (Escape cancels)");
            }
            else
            {
                if (DrawTrackTarget("focusTrack2", focusTrack2))
                {
                    Components::Tracking::SetFocusTrack2(focusTrack2);
                    Components::KeyframeSerializer::WriteRecentSoon();
                    modified = true;
                }
                if (ImGui::Button(pickingFocus2             ? ICON_FA_CROSSHAIRS " Click the Picture..."
                                  : focusPicker2.IsWaiting() ? ICON_FA_CROSSHAIRS " Reading the depth..."
                                                             : ICON_FA_CROSSHAIRS " Pick on Picture"))
                    pickingFocus2 = !pickingFocus2;
                ImGui::SetItemTooltip("Then click a player to follow them, or a spot of the map to stay on it (Escape "
                                      "cancels)");
                ImGui::SameLine();
                if (ImGui::Button(ICON_FA_XMARK " Remove"))
                {
                    Components::Tracking::SetFocusTrack2({});
                    Components::KeyframeSerializer::WriteRecentSoon();
                    pickingFocus2 = false;
                    modified = true;
                }
                ImGui::SetItemTooltip("Back to one sharp point");
                if (!D3D11::GetTrackedFocus2())
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(not in view: its last distance kept)");
                }
            }
        }

        ImGui::Dummy(ImVec2(0.0f, 5.0f));
        modified = RenderBokehPresets() || modified;
        ImGui::Dummy(ImVec2(0.0f, 5.0f));
        modified = ImGuiEx::Keyframeable::SliderFloat("Focal Length", &dof.focalLength, 10, 300,
                                                      Property::DepthOfFieldFocalLength, "%.0f mm",
                                                      {.resetValue = defaults.focalLength}) ||
                   modified;
        ImGui::SetItemTooltip("A longer lens blurs more away from the focus");
        modified = ImGuiEx::Keyframeable::SliderFloat("Aperture", &dof.aperture, 1, 22, Property::DepthOfFieldAperture,
                                                      "f/%.1f", {.resetValue = defaults.aperture}) ||
                   modified;
        ImGui::SetItemTooltip("A lower f-number blurs more");

        modified = ImGuiEx::Keyframeable::SliderFloat("Blur Amount", &dof.blurAmount, 0, 4,
                                                      Property::DepthOfFieldBlurAmount, "%.2fx",
                                                      {.origin = 1.0f, .resetValue = defaults.blurAmount}) ||
                   modified;
        ImGui::SetItemTooltip("How much it blurs, times what the lens would");

        ImGui::Dummy(ImVec2(0.0f, 5.0f));
        // the bokeh's shape, kept as the number of the aperture's blades (0 round)
        {
            constexpr std::array SHAPES = {"Round", "Triangle", "Square", "Pentagon", "Hexagon",
                                           "Heptagon", "Octagon", "Nonagon", "Image"};
            // (10: the shape of the aperture image's picture)
            constexpr std::array BLADES = {0, 3, 4, 5, 6, 7, 8, 9, 10};
            Types::KeyframeValue value(dof.bokehBlades);
            modified = ImGuiEx::Keyframeable::Row(
                           "Bokeh Shape", Property::DepthOfFieldBokehBlades, value,
                           [&](const char* id, Types::KeyframeValue& edited) {
                               const auto blades = static_cast<int>(std::round(edited.floatingPoint));
                               int shape = 0;
                               for (std::size_t i = 0; i < BLADES.size(); ++i)
                                   if (BLADES[i] == blades)
                                       shape = static_cast<int>(i);
                               const bool changed =
                                   ImGui::Combo(id, &shape, SHAPES.data(), static_cast<int>(SHAPES.size()));
                               if (changed)
                                   edited.floatingPoint = static_cast<float>(BLADES[static_cast<std::size_t>(shape)]);
                               return changed;
                           },
                           "Bokeh Shape") ||
                       modified;
            dof.bokehBlades = std::round(value.floatingPoint);
            ImGui::SetItemTooltip("Round, or the corners of an aperture of that many blades. Image: a picture of "
                                  "your own, a heart or a star or a logo, that every out of focus light is blurred "
                                  "into");
        }
        if (std::lround(dof.bokehBlades) >= 10)
            RenderApertureImage();
        modified = ImGuiEx::Keyframeable::SliderFloat("Bokeh Size", &dof.bokehSize, 0.01f, 0.1f,
                                                      Property::DepthOfFieldBokehSize, "%.3f",
                                                      {.resetValue = defaults.bokehSize}) ||
                   modified;
        ImGui::SetItemTooltip("How big the blur and its discs may grow, as a part of the picture's height");
        modified = ImGuiEx::Keyframeable::SliderFloat("Highlights", &dof.bokehHighlights, 0, 4,
                                                      Property::DepthOfFieldBokehHighlights, "%.2f",
                                                      {.resetValue = defaults.bokehHighlights}) ||
                   modified;
        ImGui::SetItemTooltip("How much bright spots stand out as discs");
        modified = ImGuiEx::Keyframeable::SliderFloat("Swirl", &dof.bokehSwirl, 0, 1, Property::DepthOfFieldBokehSwirl,
                                                      "%.2f", {.resetValue = defaults.bokehSwirl}) ||
                   modified;
        ImGui::SetItemTooltip("Squeezes the discs to cat's eyes towards the picture's edges, so the blur swirls round "
                              "its middle, as an old portrait lens's does");
        modified = ImGuiEx::Keyframeable::SliderFloat("Ring", &dof.bokehRing, 0, 1, Property::DepthOfFieldBokehRing,
                                                      "%.2f", {.resetValue = defaults.bokehRing}) ||
                   modified;
        ImGui::SetItemTooltip("Brighter rims on the discs, like soap bubbles");
        modified = ImGuiEx::Keyframeable::SliderFloat("Bokeh X Scale", &dof.bokehScaleX, 0.1f, 1,
                                                      Property::DepthOfFieldBokehScaleX, "%.2f",
                                                      {.resetValue = defaults.bokehScaleX}) ||
                   modified;
        ImGui::SetItemTooltip("How wide the discs are: under 1 they're ovals, tall and thin like an anamorphic lens's");
        modified = ImGuiEx::Keyframeable::SliderFloat("Bokeh Y Scale", &dof.bokehScaleY, 0.1f, 1,
                                                      Property::DepthOfFieldBokehScaleY, "%.2f",
                                                      {.resetValue = defaults.bokehScaleY}) ||
                   modified;
        ImGui::SetItemTooltip("How tall the discs are: under 1 they're ovals, wide and flat");
        if (dof.IsCinematic())
        {
            modified = ImGuiEx::Keyframeable::SliderFloat("Disc Brightness", &dof.cinematicIntensity, 0, 4,
                                                          Property::DepthOfFieldCinematicIntensity, "%.2f",
                                                          {.origin = 1.0f, .resetValue = defaults.cinematicIntensity}) ||
                       modified;
            ImGui::SetItemTooltip("How bright the discs of the far lights are (they are added up where they overlap)");
            modified = ImGuiEx::Keyframeable::SliderFloat("Disc Edge", &dof.cinematicEdge, 0, 1,
                                                          Property::DepthOfFieldCinematicEdge, "%.2f",
                                                          {.resetValue = defaults.cinematicEdge}) ||
                       modified;
            ImGui::SetItemTooltip("How soft the discs' edges are: 0 is crisp, 1 is soft");
            modified = ImGuiEx::Keyframeable::SliderFloat("Chromatic Aberration", &dof.cinematicFringe, 0, 1,
                                                          Property::DepthOfFieldCinematicFringe, "%.2f",
                                                          {.resetValue = defaults.cinematicFringe}) ||
                       modified;
            ImGui::SetItemTooltip("A lens's chromatic aberration on the discs: red's copy of each moved out from the "
                                  "picture's middle and blue's in, so one side of a disc is edged red and the other "
                                  "blue, more towards the picture's edges. A little is a real lens's, a lot is "
                                  "a glitch's");
        }

        modified = RenderLensBands() || modified;

        ImGui::Dummy(ImVec2(0.0f, 5.0f));
        if (ImGui::Checkbox("Show Focus", &dof.showFocus))
            UpdateDof();
        ImGui::SetItemTooltip("Tints the picture while this is on: green is sharp, blue nearer, red farther. Not "
                              "recorded.");
        return modified;
    }

    // (the game's depth of field was off with it, as it stays)
    void VisualsMenu::UpgradeOlderBlurType()
    {
        auto& keyframeManager = Components::KeyframeManager::Get();
        if (visuals.dof.HasOlderBlurType() &&
            keyframeManager
                .GetKeyframes(keyframeManager.GetProperty(Types::KeyframeablePropertyType::DepthOfFieldBlurType))
                .empty())
        {
            visuals.dof.screenBlur = static_cast<float>(visuals.dof.GetScreenBlur());
            if (visuals.dof.screenBlur != 0.0f)
                visuals.dof.enabled = false;
            visuals.dof.blurType = static_cast<float>(Types::DoF::BLUR_DEPTH);
            UpdateDof();
        }
    }

    // The Depth of Field as a band of the Camera tab's Lens section (the Camera menu calls this): what its controls
    // change is an edit, a step to undo, as in the Look tab
    void VisualsMenu::RenderDepthOfFieldSection()
    {
        UpgradeOlderBlurType();
        const auto frameStart = visuals;
        const auto presetBefore = currentPreset;
        // (a Lens Type picked above, in the lens's rows: its bokeh goes on as a preset's does, for a game that has it)
        if (const auto picked = std::exchange(requestedLensType, std::nullopt);
            picked && *picked < Components::LensTypes::TYPES.size() &&
            (Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_LensBlur))
        {
            const auto& type = Components::LensTypes::TYPES[*picked];
            Components::LensTypes::ApplyToDof(visuals.dof, type);
            NameChange(std::format("apply lens type {}", type.name), std::format("Lens type {} applied", type.name));
            UpdateDof();
        }
        {
            const ImGuiEx::Keyframeable::LabelColumn labels(LOOK_COLUMN);
            RenderDOF();
        }
        TrackEdit(frameStart, presetBefore);
        EndEditWhenIdle();
    }

    const Components::LensTypes::Type* VisualsMenu::GetLensType(const Components::Lens::Settings& lens) const
    {
        return Components::LensTypes::Find(lens, visuals.dof);
    }

    void VisualsMenu::RequestLensType(std::size_t type)
    {
        requestedLensType = type;
    }

    // A key of the depth of field's or the lens flare's picked on the timeline: its bands open and its row flashes.
    // Only for those: a request for a row of the Look tab stays for the Look tab
    void VisualsMenu::ShowRequestedLensRow()
    {
        if (requestedRow && Components::VisualsLogic::IsLensProperty(*requestedRow))
            ShowRequestedRow();
    }

    void VisualsMenu::RenderDOF()
    {
        using Components::VisualsLogic::Section;
        bool modified = false;

        const bool open =
            DrawSection(Section::DepthOfField, ICON_FA_CAMERA "  Depth of Field", "Back to the game's", &modified);
        if (modified)
        {
            // (the Blur section's settings are its own to reset)
            const auto kept = visuals.dof;
            visuals.dof = defaultVisuals.dof;
            visuals.dof.screenBlur = static_cast<float>(kept.GetScreenBlur());
            visuals.dof.blurStrength = kept.blurStrength;
            visuals.dof.blurAngle = kept.blurAngle;
            visuals.dof.blurCenterX = kept.blurCenterX;
            visuals.dof.blurCenterY = kept.blurCenterY;
            visuals.dof.blurClearRadius = kept.blurClearRadius;
            NameChange("reset Depth of Field", "Depth of Field back to the game's");
        }
        if (!open)
        {
            if (modified)
                UpdateDof();
            return;
        }

        auto& dof = visuals.dof;
        const auto& defaults = defaultVisuals.dof;

        ImGui::PushID("DepthOfField");
        modified =
            ImGuiEx::Keyframeable::Checkbox("Enable", &dof.enabled, Property::DepthOfFieldEnabled, "Depth of Field") ||
            modified;
        ImGui::PopID();

        // the depth of field's kind: the game's, or the mod's Lens for a game that gives its depth
        const auto features = Mod::GetGameInterface()->GetSupportedFeatures();
        if ((features & Types::Features_ScreenBlur) && (features & Types::Features_LensBlur))
        {
            constexpr std::array DOF_TYPES = {"Depth of Field", "Lens (Bokeh)", "Cinematic Bokeh"};
            Types::KeyframeValue value(dof.blurType);
            modified = ImGuiEx::Keyframeable::Row(
                           "Type", Property::DepthOfFieldBlurType, value,
                           [&](const char* id, Types::KeyframeValue& edited) {
                               const auto now = static_cast<int>(std::round(edited.floatingPoint));
                               int type = now == Types::DoF::BLUR_CINEMATIC ? 2 : (now == Types::DoF::BLUR_LENS ? 1 : 0);
                               const bool changed =
                                   ImGui::Combo(id, &type, DOF_TYPES.data(), static_cast<int>(DOF_TYPES.size()));
                               if (changed)
                                   edited.floatingPoint = static_cast<float>(
                                       type == 2 ? Types::DoF::BLUR_CINEMATIC
                                                 : (type == 1 ? Types::DoF::BLUR_LENS : Types::DoF::BLUR_DEPTH));
                               return changed;
                           },
                           "Depth of Field Type") ||
                       modified;
            // (an older project's directional or radial type stays until another is picked: the Blur section shows it)
            const auto picked = static_cast<int>(std::round(value.floatingPoint));
            const bool toCinematic = picked == Types::DoF::BLUR_CINEMATIC && !dof.IsCinematic();
            dof.blurType = static_cast<float>(std::clamp(picked, 0, 4));
            // (the cinematic look's start, picked: a cat's eye towards the picture's edges and softly brighter rims,
            // where they were still at nothing)
            if (toCinematic)
            {
                if (dof.bokehSwirl == defaults.bokehSwirl)
                    dof.bokehSwirl = 0.35f;
                if (dof.bokehRing == defaults.bokehRing)
                    dof.bokehRing = 0.15f;
                modified = true;
            }

            if (dof.GetDepthBlur() == Types::DoF::BLUR_LENS)
            {
                modified = RenderLens() || modified;
                if (modified)
                    UpdateDof();
                EndSection(Section::DepthOfField);
                return;
            }
            ImGui::Dummy(ImVec2(0.0f, 5.0f));
        }

        modified = ImGuiEx::Keyframeable::SliderFloat("Far Blur", &dof.farBlur, 0, 10,
                                                      Types::KeyframeablePropertyType::DepthOfFieldFarBlur, "%.2f",
                                                      {.resetValue = defaults.farBlur}) ||
                   modified;
        modified = ImGuiEx::Keyframeable::SliderFloat("Far Start", &dof.farStart, 0, 5000,
                                                      Types::KeyframeablePropertyType::DepthOfFieldFarStart, "%.0f",
                                                      {.resetValue = defaults.farStart}) ||
                   modified;
        modified = ImGuiEx::Keyframeable::SliderFloat("Far End", &dof.farEnd, 0, 10000,
                                                      Types::KeyframeablePropertyType::DepthOfFieldFarEnd, "%.0f",
                                                      {.resetValue = defaults.farEnd}) ||
                   modified;

        ImGui::Dummy(ImVec2(0.0f, 20.0f));  // Spacing

        modified = ImGuiEx::Keyframeable::SliderFloat("Near Blur", &dof.nearBlur, 0, 10,
                                                      Types::KeyframeablePropertyType::DepthOfFieldNearBlur, "%.2f",
                                                      {.resetValue = defaults.nearBlur}) ||
                   modified;
        modified = ImGuiEx::Keyframeable::SliderFloat("Near Start", &dof.nearStart, 0, 5000,
                                                      Types::KeyframeablePropertyType::DepthOfFieldNearStart, "%.0f",
                                                      {.resetValue = defaults.nearStart}) ||
                   modified;
        modified = ImGuiEx::Keyframeable::SliderFloat("Near End", &dof.nearEnd, 0, 5000,
                                                      Types::KeyframeablePropertyType::DepthOfFieldNearEnd, "%.0f",
                                                      {.resetValue = defaults.nearEnd}) ||
                   modified;

        ImGui::Dummy(ImVec2(0.0f, 20.0f));  // Spacing

        modified = ImGuiEx::Keyframeable::SliderFloat("Bias", &dof.bias, 0.1f, 10,
                                                      Types::KeyframeablePropertyType::DepthOfFieldBias, "%.2f",
                                                      {.resetValue = defaults.bias}) ||
                   modified;

        if (modified)
        {
            UpdateDof();
        }

        EndSection(Section::DepthOfField);
    }

    // The Sky section (Features_SkyReplace): the mod's sky in place of the map's, from an image or a gradient
    void VisualsMenu::RenderBlur()
    {
        using Components::VisualsLogic::Section;
        if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_ScreenBlur))
            return;
        bool modified = false;

        const bool open = DrawSection(Section::Blur, ICON_FA_WIND "  Blur", "Back to none", &modified);
        auto& dof = visuals.dof;
        const auto& defaults = defaultVisuals.dof;
        if (modified)
        {
            dof.screenBlur = defaults.screenBlur;
            if (dof.HasOlderBlurType())
                dof.blurType = static_cast<float>(Types::DoF::BLUR_DEPTH);
            dof.blurStrength = defaults.blurStrength;
            dof.blurAngle = defaults.blurAngle;
            dof.blurCenterX = defaults.blurCenterX;
            dof.blurCenterY = defaults.blurCenterY;
            dof.blurClearRadius = defaults.blurClearRadius;
            NameChange("reset Blur", "Blur back to none");
        }
        if (!open)
        {
            if (modified)
                UpdateDof();
            return;
        }

        constexpr std::array BLUR_TYPES = {"None", "Directional", "Radial"};
        Types::KeyframeValue value(static_cast<float>(dof.GetScreenBlur()));
        modified = ImGuiEx::Keyframeable::Row(
                       "Type", Property::ScreenBlurType, value,
                       [&](const char* id, Types::KeyframeValue& edited) {
                           int type = std::clamp(static_cast<int>(std::round(edited.floatingPoint)), 0, 2);
                           const bool changed = ImGui::Combo(id, &type, BLUR_TYPES.data(), 3);
                           if (changed)
                               edited.floatingPoint = static_cast<float>(type);
                           return changed;
                       },
                       "Blur Type") ||
                   modified;
        dof.screenBlur = std::clamp(std::round(value.floatingPoint), 0.0f, 2.0f);
        ImGui::SetItemTooltip("Directional smears the picture along a direction, as if moving fast; Radial streaks "
                              "it out from a point, as if zooming. Over the depth of field and the flare.");
        const auto type = static_cast<int>(dof.screenBlur);

        if (type != 0)
        {
            ImGui::Dummy(ImVec2(0.0f, 5.0f));
            modified = ImGuiEx::Keyframeable::SliderFloat("Strength", &dof.blurStrength, 0, 0.3f,
                                                          Property::DepthOfFieldBlurStrength, "%.3f",
                                                          {.resetValue = defaults.blurStrength}) ||
                       modified;
            if (type == Types::DoF::BLUR_DIRECTIONAL)
            {
                modified = ImGuiEx::Keyframeable::SliderFloat("Angle", &dof.blurAngle, -180, 180,
                                                              Property::DepthOfFieldBlurAngle, "%.0f\xC2\xB0",
                                                              {.resetValue = defaults.blurAngle}) ||
                           modified;
            }
            else
            {
                modified = ImGuiEx::Keyframeable::SliderFloat("Center X", &dof.blurCenterX, 0, 1,
                                                              Property::DepthOfFieldBlurCenterX, "%.2f",
                                                              {.resetValue = defaults.blurCenterX}) ||
                           modified;
                modified = ImGuiEx::Keyframeable::SliderFloat("Center Y", &dof.blurCenterY, 0, 1,
                                                              Property::DepthOfFieldBlurCenterY, "%.2f",
                                                              {.resetValue = defaults.blurCenterY}) ||
                           modified;
                modified = ImGuiEx::Keyframeable::SliderFloat("Clear Radius", &dof.blurClearRadius, 0, 1,
                                                              Property::DepthOfFieldBlurClearRadius, "%.2f",
                                                              {.resetValue = defaults.blurClearRadius}) ||
                           modified;
                ImGui::SetItemTooltip("How far out from the centre stays sharp");
            }
        }

        if (modified)
            UpdateDof();
        EndSection(Section::Blur);
    }

    void VisualsMenu::RenderSky()
    {
        if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_SkyReplace))
            return;
        using Components::VisualsLogic::Section;
        namespace Sky = Components::SkyReplace;
        auto settings = Sky::GetSettings();
        bool reset = false;
        const bool open = DrawSection(Section::Sky, ICON_FA_CLOUD "  Sky", "Back to the map's sky", &reset);
        if (reset)
        {
            settings = Sky::Settings{};
            Sky::SetSettings(settings);
        }
        if (!open)
            return;

        const auto label = [](const char* text) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", text);
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.35f);
            ImGui::SetNextItemWidth(-FLT_MIN);
        };
        const auto slider = [&](const char* text, const char* id, float* value, float min, float max,
                                const char* format = "%.2f") {
            label(text);
            ImGui::SliderFloat(id, value, min, max, format, ImGuiSliderFlags_AlwaysClamp);
        };

        ImGui::Checkbox("Replace the Sky##sky", &settings.enabled);
        ImGui::SetItemTooltip("Draws this sky where the map's is (wherever nothing is in front)");
        ImGui::BeginDisabled(!settings.enabled);

        label("Sky");
        constexpr std::array KINDS = {"An image", "A gradient"};
        int kind = static_cast<int>(settings.kind);
        if (ImGui::Combo("##skyKind", &kind, KINDS.data(), static_cast<int>(KINDS.size())))
            settings.kind = static_cast<Sky::Kind>(kind);

        if (settings.kind == Sky::Kind::Image)
        {
            label("Image");
            const auto name = settings.imagePath.empty()
                                  ? std::string("Choose...")
                                  : PathUtils::ToUtf8(PathUtils::FromUtf8(settings.imagePath).filename());
            if (ImGui::Button(std::format("{}##skyImage", name).c_str(), ImVec2(-FLT_MIN, 0)))
            {
                if (const auto path = PathUtils::OpenFileDialog(
                        false, OFN_EXPLORER | OFN_FILEMUSTEXIST,
                        "Images\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.dds;*.hdr;*.exr\0HDRIs\0*.hdr;*.exr\0All Files\0*.*\0",
                        "png"))
                    settings.imagePath = PathUtils::ToUtf8(*path);
            }
            ImGui::SetItemTooltip("%s", settings.imagePath.empty() ? "A PNG, JPEG, BMP, TIFF or DDS, or an HDRI (.hdr, .exr)"
                                                                   : settings.imagePath.c_str());
            if (!settings.imagePath.empty())
                if (const auto problem = Sky::GetImageError(settings.imagePath); !problem.empty())
                    ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1.0f), "Not drawn: %s", problem.c_str());
            // an HDRI's exposure, before it's tone mapped to the picture
            const auto extension = PathUtils::FromUtf8(settings.imagePath).extension().string();
            if (extension == ".hdr" || extension == ".exr" || extension == ".HDR" || extension == ".EXR")
            {
                slider("Exposure", "##skyExposure", &settings.exposure, -8, 8, "%+.1f stops");
                ImGui::SetItemTooltip("An HDRI is brighter than a screen shows: this sets how bright, before it's "
                                      "tone mapped");
            }
            label("Kind of Image");
            constexpr std::array MAPPINGS = {"360\xC2\xB0 panorama", "Photo"};
            int mapping = static_cast<int>(settings.mapping);
            if (ImGui::Combo("##skyMapping", &mapping, MAPPINGS.data(), static_cast<int>(MAPPINGS.size())))
                settings.mapping = static_cast<Sky::Mapping>(mapping);
            ImGui::SetItemTooltip("A panorama covers the whole sky (2:1, equirectangular); a photo stands on the "
                                  "horizon, mirrored round");
            if (settings.mapping == Sky::Mapping::Photo)
                slider("Photo Width", "##skyPhotoWidth", &settings.photoWidth, 20, 360, "%.0f\xC2\xB0");
        }
        else
        {
            label("Start from");
            if (ImGui::BeginCombo("##skyGradient", "..."))
            {
                const auto names = Sky::GetGradientNames();
                for (std::size_t i = 0; i < names.size(); ++i)
                    if (ImGui::Selectable(names[i]))
                        settings = Sky::ApplyGradient(settings, i);
                ImGui::EndCombo();
            }
            label("Top");
            ImGui::ColorEdit3("##skyTop", glm::value_ptr(settings.top), ImGuiColorEditFlags_Float);
            label("Horizon");
            ImGui::ColorEdit3("##skyHorizon", glm::value_ptr(settings.horizonColor), ImGuiColorEditFlags_Float);
            label("Below");
            ImGui::ColorEdit3("##skyBottom", glm::value_ptr(settings.bottom), ImGuiColorEditFlags_Float);
            slider("Softness", "##skySoftness", &settings.horizonSoftness, 0.02f, 1.0f);
        }

        ImGui::Dummy(ImVec2(0, 4));
        slider("Rotation", "##skyRotation", &settings.rotation, -180, 180, "%.0f\xC2\xB0");
        slider("Drift", "##skyDrift", &settings.drift, -10, 10, "%.2f\xC2\xB0/s");
        ImGui::SetItemTooltip("Keeps turning it as the film plays, as clouds move");
        slider("Horizon Height", "##skyHorizonHeight", &settings.horizon, -30, 30, "%.1f\xC2\xB0");

        ImGui::Dummy(ImVec2(0, 4));
        slider("Brightness", "##skyBrightness", &settings.brightness, 0, 3);
        slider("Saturation", "##skySaturation", &settings.saturation, 0, 2);
        label("Tint");
        ImGui::ColorEdit3("##skyTint", glm::value_ptr(settings.tint), ImGuiColorEditFlags_Float);
        slider("Opacity", "##skyOpacity", &settings.opacity, 0, 1);
        ImGui::SetItemTooltip("0 the map's sky, 1 this one");
        slider("Edge Softness", "##skyFeather", &settings.feather, 0, 4, "%.1f px");
        ImGui::SetItemTooltip("How softly it meets what's in front of it");
        slider("Far Is Sky", "##skyFarAsSky", &settings.farAsSky, 0, 30000, "%.0f");
        ImGui::SetItemTooltip("Specks and splatters farther than this (game units) against the sky are the sky too: "
                              "the game's blood leaves marks on the far walls of the map's sky, which show as a ghost "
                              "of the map's own sky colour. Lower it if one is still there; 0 turns it off");

        ImGui::Dummy(ImVec2(0, 4));
        ImGui::Checkbox("Match the Map's Lighting##skyMatch", &settings.matchLighting);
        ImGui::SetItemTooltip("Lights the map to go with this sky: the colour of its light, its brightness, and haze "
                              "toward the distance");
        if (settings.matchLighting)
        {
            slider("Light Color", "##skyLightColor", &settings.lightColor, 0, 1);
            ImGui::SetItemTooltip("How much the map takes on the colour of the sky's light (warm at sunset, blue at "
                                  "night)");
            slider("Light Brightness", "##skyLightBrightness", &settings.lightBrightness, 0, 1);
            ImGui::SetItemTooltip("How much the map takes on the sky's brightness: darker under a night or overcast "
                                  "sky, brighter under a bright one");
            slider("Haze", "##skyHaze", &settings.haze, 0, 1);
            ImGui::SetItemTooltip("Far things fade into the sky's colour, as with air in the distance");
            if (settings.haze > 0.0f)
            {
                slider("Haze Start", "##skyHazeStart", &settings.hazeStart, 0, 5000, "%.0f");
                ImGui::SetItemTooltip("Nothing nearer than this is hazed (game units)");
                slider("Haze Distance", "##skyHazeDistance", &settings.hazeDistance, 200, 30000, "%.0f");
                ImGui::SetItemTooltip("How far past the start most of the haze is (game units)");
            }
        }

        ImGui::EndDisabled();
        Sky::SetSettings(settings);
        EndSection(Section::Sky);
    }

    namespace
    {
        // the Sun section's shine and its gloss (not kept with the look)
        float sunShine = 0.0f;
        float sunShineGloss = 0.5f;
        // a Light or Shine value changed, to be kept once the mouse is let go
        bool lightingDirty = false;
    }  // namespace

    void VisualsMenu::RenderSun()
    {
        using Components::VisualsLogic::Section;
        bool modified = false;

        const bool open = DrawSection(Section::Sun, ICON_FA_SUN "  Sun", "Back to the map's", &modified);
        if (modified)
        {
            visuals.sunBrightness = defaultVisuals.sunBrightness;
            visuals.sunColor = defaultVisuals.sunColor;
            visuals.sunDirection = defaultVisuals.sunDirection;
            visuals.skyRotation = defaultVisuals.skyRotation;
            visuals.globalLight = defaultVisuals.globalLight;
            sunShine = 0.0f;
            sunShineGloss = 0.5f;
            D3D11::SetShine(sunShine, sunShineGloss);
            lightingDirty = true;
            NameChange("reset the Sun", "The Sun back to the map's");
        }
        if (!open)
        {
            if (modified)
                UpdateSun();
            return;
        }

        sunRowsShownAt = ImGui::GetFrameCount();
        // Night and Day (T6): one press for a night's look out of what the editor already sets, every value of
        // which stays its row's to change. The sun a dim blue moon (this section's Color and Strength); the sky and
        // the light that isn't the sun's turned down and cooled (their dvars, held in the Dvars section's Basic
        // group); the world's light down (Global Lighting: the baked light too, which the dvars don't reach), and
        // the grade less coloured and bluer (the Filmtweaks' Saturation and tints).
        if (Mod::GetGameInterface()->GetGame() == Types::Game::T6)
        {
            namespace DvarControls = Components::DvarControls;
            // (the world's light by the game's own exposure, where it is found: else the picture's grade is darkened)
            const bool worldLight = Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_GlobalLighting;
            constexpr std::array<std::string_view, 5> NIGHT_DVARS{"r_sky_intensity_factor0", "r_sky_intensity_factor1",
                                                                  "r_skyColorTemp", "r_lightTweakAmbient",
                                                                  "r_lightTweakAmbientColor"};
            // how much darker the world's light is at night: a stop and a half, about a third of the day's
            constexpr float NIGHT_STOPS = 1.5f;
            const auto half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
            if (ImGui::Button(ICON_FA_MOON "  Night##sunNight", ImVec2(half, 0)))
            {
                const auto game = Mod::GetGameInterface();
                // (a dvar at a share of the game's own value, or at a value; one the game hasn't is passed over)
                const auto scaled = [&](std::string_view name, float share) {
                    if (const auto info = game->GetDvarInfo(name); info && info->kind == Types::DvarInfo::Kind::Float)
                        DvarControls::Hold(name, {std::clamp(info->reset[0] * share, info->min, info->max), 0, 0, 0});
                };
                scaled("r_sky_intensity_factor0", 0.12f);
                scaled("r_sky_intensity_factor1", 0.12f);
                scaled("r_lightTweakAmbient", 0.35f);
                if (const auto info = game->GetDvarInfo("r_skyColorTemp");
                    info && info->kind == Types::DvarInfo::Kind::Float)
                    DvarControls::Hold("r_skyColorTemp", {std::clamp(11000.0f, info->min, info->max), 0, 0, 0});
                if (const auto info = game->GetDvarInfo("r_lightTweakAmbientColor"); info && info->count >= 3)
                    DvarControls::Hold("r_lightTweakAmbientColor", {0.55f, 0.7f, 1.0f, info->value[3]});
                visuals.sunColor = {0.5f, 0.64f, 1.0f};
                visuals.sunBrightness = defaultVisuals.sunBrightness * 0.3f;
                auto& film = visuals.filmtweaks;
                film.enabled = true;
                if (worldLight)
                    visuals.globalLight = defaultVisuals.globalLight - NIGHT_STOPS;
                else
                    film.exposureRanges = {-1.3f, -1.0f, -0.5f};
                film.saturationRanges = defaultVisuals.filmtweaks.saturationRanges * 0.7f;
                film.tintDark = {0.8f, 0.95f, 1.15f};
                film.tintMid = {0.88f, 0.97f, 1.1f};
                UpdateFilmtweaks();
                modified = true;
                NameChange("night", "A night's look");
            }
            ImGui::SetItemTooltip("A night's look in one press: the sun a dim blue moon, the sky and the other light "
                                  "turned down, the world's light lower (Global Lighting) and the picture less "
                                  "coloured and bluer. Every value it sets is still yours to change: here, in "
                                  "Filmtweaks (Saturation, tints) and in Dvars > Basic");
            ImGui::SameLine();
            if (ImGui::Button(ICON_FA_SUN "  Day##sunDay", ImVec2(half, 0)))
            {
                for (const auto name : NIGHT_DVARS)
                    DvarControls::Release(name);
                visuals.sunColor = defaultVisuals.sunColor;
                visuals.sunBrightness = defaultVisuals.sunBrightness;
                visuals.globalLight = defaultVisuals.globalLight;
                auto& film = visuals.filmtweaks;
                // (Night leaves the Exposure alone where it moves the world's light instead)
                if (!worldLight)
                    film.exposureRanges = defaultVisuals.filmtweaks.exposureRanges;
                film.saturationRanges = defaultVisuals.filmtweaks.saturationRanges;
                film.tintDark = defaultVisuals.filmtweaks.tintDark;
                film.tintMid = defaultVisuals.filmtweaks.tintMid;
                UpdateFilmtweaks();
                modified = true;
                NameChange("day", "Back to the map's daylight");
            }
            ImGui::SetItemTooltip("Undoes Night: the sun's color and strength, the sky's and the other light's dvars, "
                                  "Global Lighting and the Filmtweaks' Saturation and dark and mid tints back to the "
                                  "map's");
        }
        // The world's light, all of it (the sun, the sky, the baked lighting of the map, the lights), in stops: set by
        // the game's own exposure, where it shades the light, so what it brightens isn't clipped as a grade on the
        // finished picture clips it, and each area keeps its own exposure
        if (Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_GlobalLighting)
        {
            modified = ImGuiEx::Keyframeable::SliderFloat("Global Lighting", &visuals.globalLight, -GLOBAL_LIGHT_STOPS,
                                                          GLOBAL_LIGHT_STOPS,
                                                          Types::KeyframeablePropertyType::SunGlobalLighting,
                                                          "%+.2f stops", {.resetValue = defaultVisuals.globalLight},
                                                          "Global Lighting") ||
                       modified;
            ImGui::SetItemTooltip("How much light the world has, in stops: +1 doubles all of it, -1 halves it, 0 is "
                                  "the map's. It changes the light itself (the sun, the sky, the map's baked "
                                  "lighting and the lights) before the picture is made, so unlike the Filmtweaks' "
                                  "Exposure it doesn't clip what it brightens, and each area of the map keeps its "
                                  "own exposure. Keyframe it for a day turning to night");
        }
        modified = ImGuiEx::Keyframeable::ColorEdit3("Color", glm::value_ptr(visuals.sunColor),
                                                     Types::KeyframeablePropertyType::SunLightColor,
                                                     defaultVisuals.sunColor, "Sun Color") ||
                   modified;

        // the color from a temperature, as Blender's blackbody (warm low, blue high)
        {
            Types::KeyframeValue value(visuals.sunColor);
            if (ImGuiEx::Keyframeable::Row("Temperature", Types::KeyframeablePropertyType::SunLightColor, value,
                                           [&](const char* id, Types::KeyframeValue& edited) {
                                               if (!ImGuiEx::DragSlider(id, &sunTemperature, 1000.0f, 12000.0f,
                                                                        "%.0f K", {.resetValue = 5500.0f}))
                                                   return false;
                                               edited.vector3 = Components::VisualsLogic::Blackbody(sunTemperature);
                                               return true;
                                           },
                                           "Sun Color"))
            {
                visuals.sunColor = value.vector3;
                modified = true;
            }
            ImGui::SetItemTooltip("Sets the Color from a temperature: 1900 K candle, 3000 K sunrise, 5500 K midday, "
                                  "6500 K overcast, 10000 K blue sky");
        }

        // (a map's sun is 13 or 14: the bar goes to twice the map's)
        const auto brightest = Components::VisualsLogic::GetSunBrightnessMax(defaultVisuals.sunBrightness);
        modified = ImGuiEx::Keyframeable::SliderFloat("Strength", &visuals.sunBrightness, 0, brightest,
                                                      Types::KeyframeablePropertyType::SunLightBrightness, "%.2f",
                                                      {.resetValue = defaultVisuals.sunBrightness}, "Sun Strength") ||
                   modified;

        // The shine: the sun's highlights added to every surface in view (worked out of the depth buffer, so any
        // game's: a surface with no spec map of its own too), the strength and how tight they are. Not kept with the
        // look; a Reset below puts it back to none.
        {
            const auto row = [&](const char* text, const char* id, const char* tooltip, float* value, float most) {
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(text);
                ImGui::SetItemTooltip("%s", tooltip);
                ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.35f);
                ImGui::SetNextItemWidth(-FLT_MIN);
                return ImGuiEx::DragSlider(id, value, 0.0f, most, "%.2f", {.resetValue = value == &sunShineGloss ? 0.5f : 0.0f});
            };
            bool changed = row("Shine", "##sunShine",
                               "The sun's highlights added to every surface in view, as if all of them were a little "
                               "glossy. It reads the shape of what's there from the depth buffer, so a surface with "
                               "no shine of its own gets it too, and shadows stay dark",
                               &sunShine, 2.0f);
            changed = row("Shine Gloss", "##sunShineGloss",
                          "How tight the highlights are: low a broad sheen, high a small bright glint", &sunShineGloss,
                          1.0f) ||
                      changed;
            if (changed)
            {
                D3D11::SetShine(sunShine, sunShineGloss);
                lightingDirty = true;
            }
        }

        // the direction as elevation (above the horizon) and rotation (round it), as Blender's sun is aimed
        {
            const auto toSun = ToSun();
            float elevation = glm::degrees(std::asin(std::clamp(toSun.z, -1.0f, 1.0f)));
            float rotation = glm::degrees(std::atan2(toSun.y, toSun.x));
            if (rotation < 0.0f)
                rotation += 360.0f;
            const auto directionOf = [&](float e, float r) {
                const float pitch = glm::radians(e), yaw = glm::radians(r);
                return SunAngles({std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)});
            };
            Types::KeyframeValue value(visuals.sunDirection);
            bool turned = ImGuiEx::Keyframeable::Row("Elevation", Types::KeyframeablePropertyType::SunLightDirection,
                                                     value,
                                                     [&](const char* id, Types::KeyframeValue& edited) {
                                                         if (!ImGuiEx::DragSlider(id, &elevation, -10.0f, 90.0f,
                                                                                  "%.1f\xC2\xB0"))
                                                             return false;
                                                         edited.vector3 = directionOf(elevation, rotation);
                                                         return true;
                                                     },
                                                     "Sun Direction");
            ImGui::SetItemTooltip("How high the sun is: 0 on the horizon (long shadows), 90 straight above");
            turned = ImGuiEx::Keyframeable::Row("Rotation", Types::KeyframeablePropertyType::SunLightDirection, value,
                                                [&](const char* id, Types::KeyframeValue& edited) {
                                                    if (!ImGuiEx::DragSlider(id, &rotation, 0.0f, 360.0f,
                                                                             "%.1f\xC2\xB0"))
                                                        return false;
                                                    edited.vector3 = directionOf(elevation, rotation);
                                                    return true;
                                                },
                                                "Sun Direction") ||
                     turned;
            ImGui::SetItemTooltip("Which way the sun is, round the horizon");
            if (turned)
            {
                visuals.sunDirection = value.vector3;
                modified = true;
            }

            // aimed from the view
            const auto view = Components::Tracking::GetView();
            const float third = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
            if (ImGui::Button(aimingSun ? ICON_FA_CROSSHAIRS " Drag on Picture..." : ICON_FA_CROSSHAIRS " Aim on Picture",
                              ImVec2(third, 0)))
                aimingSun = !aimingSun;
            ImGui::SetItemTooltip("Then drag on the picture to where the sun should be (Escape to stop)");
            ImGui::SameLine();
            ImGui::BeginDisabled(!view);
            const auto aim = [&](glm::vec3 direction, const char* step) {
                visuals.sunDirection = SunAngles(glm::normalize(direction));
                ImGuiEx::Keyframeable::KeyValueHere(
                    Components::KeyframeManager::Get().GetProperty(Types::KeyframeablePropertyType::SunLightDirection),
                    Types::KeyframeValue(visuals.sunDirection), step);
                modified = true;
            };
            if (ImGui::Button("From Camera", ImVec2(third, 0)) && view)
                aim(-view->axis[0], "Aim the Sun");
            ImGui::SetItemTooltip("The sun behind the camera: it lights what you see head on");
            ImGui::SameLine();
            if (ImGui::Button("Into Camera", ImVec2(third, 0)) && view)
                aim(view->axis[0], "Aim the Sun");
            ImGui::SetItemTooltip("The sun in the middle of the view: backlight, and the lens flare's sun there");
            ImGui::EndDisabled();
        }

        // (a game whose sky turns: the sky with the sun, as its picture of the sun's place)
        if (Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_SkyRotation)
            modified = ImGuiEx::Keyframeable::SliderFloat("Sky Rotation", &visuals.skyRotation, 0.0f, 360.0f,
                                                          Types::KeyframeablePropertyType::SunSkyRotation, "%.1f",
                                                          {.resetValue = defaultVisuals.skyRotation}, "Sky Rotation") ||
                       modified;

        if (modified)
        {
            UpdateSun();
        }

        EndSection(Section::Sun);
    }

    namespace
    {
        // the Lighting section's ambient occlusion and volumetric light (not kept with the look)
        float occlusionStrength = 0.0f;
        float occlusionRadius = 40.0f;
        float volumetricSun = 0.0f;
        float volumetricLights = 0.0f;
        float volumetricGlow = 0.0f;
        float volumetricReach = 0.8f;
        float volumetricHaze = 1.0f;
        float fogDensity = 0.0f;
        float fogHeight = 500.0f;
        float fogLevel = 0.0f;

        bool LightingChanged()
        {
            return occlusionStrength != 0.0f || occlusionRadius != 40.0f || volumetricSun != 0.0f ||
                   volumetricLights != 0.0f || volumetricGlow != 0.0f || volumetricReach != 0.8f ||
                   volumetricHaze != 1.0f || fogDensity != 0.0f || fogHeight != 500.0f || fogLevel != 0.0f;
        }
    }  // namespace

    namespace
    {
        // every value kept by name, for the preferences
        const std::array<std::pair<const char*, float*>, 12> LIGHTING_VALUES{{
            {"occlusionStrength", &occlusionStrength},
            {"occlusionRadius", &occlusionRadius},
            {"volumetricSun", &volumetricSun},
            {"volumetricLights", &volumetricLights},
            {"volumetricGlow", &volumetricGlow},
            {"volumetricReach", &volumetricReach},
            {"volumetricHaze", &volumetricHaze},
            {"fogDensity", &fogDensity},
            {"fogHeight", &fogHeight},
            {"fogLevel", &fogLevel},
            {"sunShine", &sunShine},
            {"sunShineGloss", &sunShineGloss},
        }};

        void ApplyLightingSettings()
        {
            D3D11::SetOcclusion(occlusionStrength, occlusionRadius);
            D3D11::SetVolumetrics(volumetricSun, volumetricLights, volumetricGlow, volumetricReach, volumetricHaze);
            D3D11::SetFog(fogDensity, fogHeight, fogLevel);
            D3D11::SetShine(sunShine, sunShineGloss);
        }

        // kept once the mouse is let go (a drag changes a value every frame)
        void KeepLightingSettings()
        {
            if (!lightingDirty || ImGui::IsMouseDown(ImGuiMouseButton_Left))
                return;
            lightingDirty = false;
            auto& kept = PreferencesConfiguration::Get().lighting;
            kept = nlohmann::json::object();
            for (const auto& [name, value] : LIGHTING_VALUES)
                kept[name] = *value;
            Configuration::Get().Write(true);
        }
    }  // namespace

    void LoadLightingSettings()
    {
        const auto& kept = PreferencesConfiguration::Get().lighting;
        if (!kept.is_object() || kept.empty())
            return;
        for (const auto& [name, value] : LIGHTING_VALUES)
            if (kept.contains(name) && kept[name].is_number())
                *value = kept[name].get<float>();
        ApplyLightingSettings();
    }

    void VisualsMenu::RenderLighting()
    {
        using Components::VisualsLogic::Section;
        // (the passes are Direct3D 11's: Black Ops II's)
        if (Mod::GetGameInterface()->GetGame() != Types::Game::T6)
            return;
        KeepLightingSettings();
        bool reset = false;
        const bool open = DrawSection(Section::Lighting, ICON_FA_LIGHTBULB "  Light",
                                      "Ambient occlusion, volumetric light, and fog off", &reset);
        if (reset)
        {
            occlusionStrength = 0.0f;
            occlusionRadius = 40.0f;
            volumetricSun = 0.0f;
            volumetricLights = 0.0f;
            volumetricGlow = 0.0f;
            volumetricReach = 0.8f;
            volumetricHaze = 1.0f;
            fogDensity = 0.0f;
            fogHeight = 500.0f;
            fogLevel = 0.0f;
            D3D11::SetFog(fogDensity, fogHeight, fogLevel);
            D3D11::SetOcclusion(occlusionStrength, occlusionRadius);
            D3D11::SetVolumetrics(volumetricSun, volumetricLights, volumetricGlow, volumetricReach, volumetricHaze);
            lightingDirty = true;
            NameChange("reset the lighting", "Ambient occlusion, volumetric light, and fog off");
        }
        if (!open)
            return;

        const auto row = [&](const char* text, const char* id, const char* tooltip, float* value, float least,
                             float most, float resetValue, const char* format) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            ImGui::SetItemTooltip("%s", tooltip);
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.35f);
            ImGui::SetNextItemWidth(-FLT_MIN);
            return ImGuiEx::DragSlider(id, value, least, most, format, {.resetValue = resetValue});
        };

        ImGui::TextDisabled("Ambient occlusion");
        bool occlusionChanged = row("Strength", "##occlusionStrength",
                                    "The dark where surfaces meet: a corner, under a prop, a foot on the floor. It "
                                    "reads the shape of what's there from the depth buffer. 0 is off",
                                    &occlusionStrength, 0.0f, 3.0f, 0.0f, "%.2f");
        occlusionChanged = row("Radius", "##occlusionRadius",
                               "How far from a surface things darken it (game units): small for creases, large for "
                               "a shadow round a whole prop",
                               &occlusionRadius, 5.0f, 200.0f, 40.0f, "%.0f") ||
                           occlusionChanged;
        if (occlusionChanged)
        {
            D3D11::SetOcclusion(occlusionStrength, occlusionRadius);
            lightingDirty = true;
        }

        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::TextDisabled("Volumetric light");
        bool rayChanged = row("Sun", "##volumetricSun",
                              "Shafts of the sun through gaps in what stands before it, seen in the air. Look "
                              "towards the sun past trees, buildings or a prop. 0 is off",
                              &volumetricSun, 0.0f, 3.0f, 0.0f, "%.2f");
        rayChanged = row("Lights", "##volumetricLights",
                         "The light of the lights you place (Add > Light) seen in the air: a spot's beam, a point "
                         "light's glow, cut off by what stands in the way. 0 is off",
                         &volumetricLights, 0.0f, 3.0f, 0.0f, "%.2f") ||
                     rayChanged;
        rayChanged = row("Glow", "##volumetricGlow",
                         "Bright things (a lamp, a screen, a muzzle flash, what a light shines on) glowing into "
                         "the air round them, behind them and not in front. 0 is off",
                         &volumetricGlow, 0.0f, 3.0f, 0.0f, "%.2f") ||
                     rayChanged;
        rayChanged = row("Reach", "##volumetricReach",
                         "How far the sun's shafts and the glow reach across the picture: short for a glow close "
                         "round, long for rays right across",
                         &volumetricReach, 0.1f, 2.0f, 0.8f, "%.2f") ||
                     rayChanged;
        rayChanged = row("Haze", "##volumetricHaze",
                         "How much air there is for the light to show in: low for a clear day, high for a "
                         "dusty or misty one",
                         &volumetricHaze, 0.0f, 5.0f, 1.0f, "%.2f") ||
                     rayChanged;
        if (rayChanged)
        {
            D3D11::SetVolumetrics(volumetricSun, volumetricLights, volumetricGlow, volumetricReach, volumetricHaze);
            lightingDirty = true;
        }

        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::TextDisabled("Fog");
        bool fogChanged = row("Density", "##fogDensity",
                              "How thick the fog is. It hides the distance and is lit by the sun, the lights you "
                              "place and what glows (set those above to show them in it). 0 is off",
                              &fogDensity, 0.0f, 5.0f, 0.0f, "%.2f");
        fogChanged = row("Height", "##fogHeight",
                         "How high the fog reaches (game units): low for mist lying on the ground, high for fog "
                         "that fills the air",
                         &fogHeight, 50.0f, 3000.0f, 500.0f, "%.0f") ||
                     fogChanged;
        fogChanged = row("Level", "##fogLevel",
                         "Moves the fog up or down from where it is thickest, which is just below where the "
                         "camera was when the fog was turned on",
                         &fogLevel, -1500.0f, 1500.0f, 0.0f, "%.0f") ||
                     fogChanged;
        if (fogChanged)
        {
            D3D11::SetFog(fogDensity, fogHeight, fogLevel);
            lightingDirty = true;
        }

        EndSection(Section::Lighting);
    }

    namespace
    {
        // the Weather section's values: what is falling and the air it falls in, as the D3D11 pass has them (kept for the
        // next time the game runs, as the Light section's are; not part of a film's look)
        D3D11::Weather weatherNow;
        bool weatherDirty = false;

        bool WeatherChanged()
        {
            return weatherNow.amount != 0.0f || weatherNow.mist != 0.0f || weatherNow.overcast != 0.0f ||
                   weatherNow.clouds != 0.0f || weatherNow.wetness != 0.0f || weatherNow.puddles != 0.0f ||
                   weatherNow.cover != 0.0f || weatherNow.lensRain != 0.0f;
        }

        using WeatherPreset = D3D11::Presets::Preset;
        const std::array<WeatherPreset, 8>& WeatherPresets()
        {
            return D3D11::Presets::All();
        }

        // every number kept by name, for the preferences
        std::vector<std::pair<const char*, float*>> WeatherValues()
        {
            auto& w = weatherNow;
            return {{"amount", &w.amount},         {"speed", &w.speed},       {"wind", &w.wind},
                    {"windYaw", &w.windYaw},       {"size", &w.size},         {"streak", &w.streak},
                    {"sway", &w.sway},             {"opacity", &w.opacity},   {"colorR", &w.color.x},
                    {"colorG", &w.color.y},        {"colorB", &w.color.z},    {"glow", &w.glow},
                    {"dim", &w.dim},               {"lift", &w.lift},         {"mist", &w.mist},
                    {"mistR", &w.mistColor.x},     {"mistG", &w.mistColor.y}, {"mistB", &w.mistColor.z},
                    {"overcast", &w.overcast},     {"shelter", &w.shelter},   {"lightning", &w.lightning},
                    {"lightningEvery", &w.lightningEvery}, {"boltYaw", &w.boltYaw}, {"boltSpread", &w.boltSpread},
                    {"wetness", &w.wetness},       {"puddles", &w.puddles},   {"splashes", &w.splashes},
                    {"cover", &w.cover},           {"coverR", &w.coverColor.x}, {"coverG", &w.coverColor.y},
                    {"coverB", &w.coverColor.z},   {"clouds", &w.clouds}, {"cloudDark", &w.cloudDark},
                    {"turbulence", &w.turbulence}, {"reflections", &w.reflections}, {"lensRain", &w.lensRain},
                    {"lensSize", &w.lensSize},     {"lensSpeed", &w.lensSpeed}};
        }

        // kept once the mouse is let go (a drag changes a value every frame)
        void KeepWeatherSettings()
        {
            if (!weatherDirty || ImGui::IsMouseDown(ImGuiMouseButton_Left))
                return;
            weatherDirty = false;
            auto& kept = PreferencesConfiguration::Get().weather;
            kept = nlohmann::json::object();
            for (const auto& [name, value] : WeatherValues())
                kept[name] = *value;
            kept["round"] = weatherNow.round;
            Configuration::Get().Write(true);
        }
    }  // namespace

    void LoadWeatherSettings()
    {
        const auto& kept = PreferencesConfiguration::Get().weather;
        if (!kept.is_object() || kept.empty())
            return;
        for (const auto& [name, value] : WeatherValues())
            if (kept.contains(name) && kept[name].is_number())
                *value = kept[name].get<float>();
        if (kept.contains("round") && kept["round"].is_boolean())
            weatherNow.round = kept["round"].get<bool>();
        D3D11::SetWeather(weatherNow);
    }

    void VisualsMenu::RenderWeather()
    {
        using Components::VisualsLogic::Section;
        // (the pass is Direct3D 11's: Black Ops II's)
        if (Mod::GetGameInterface()->GetGame() != Types::Game::T6)
            return;
        KeepWeatherSettings();
        bool reset = false;
        const bool open = DrawSection(Section::Weather, ICON_FA_CLOUD_RAIN "  Weather", "Weather off", &reset);
        if (reset)
        {
            // (what falls and the air are off; how they look is left as it was set)
            weatherNow.amount = 0.0f;
            weatherNow.mist = 0.0f;
            weatherNow.overcast = 0.0f;
            weatherNow.lightning = 0.0f;
            weatherNow.wetness = 0.0f;
            weatherNow.puddles = 0.0f;
            weatherNow.splashes = 0.0f;
            weatherNow.cover = 0.0f;
            weatherNow.clouds = 0.0f;
            weatherNow.turbulence = 0.0f;
            weatherNow.lensRain = 0.0f;
            D3D11::SetWeather(weatherNow);
            weatherDirty = true;
            NameChange("turn the weather off", "Weather off");
        }
        if (!open)
            return;

        bool changed = false;
        // the kinds, side by side as far as they fit (the rest go on the next row: all of them can be reached)
        {
            // where the row ends, on the screen: what the next button has to fit before
            const float rightEdge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            const auto& presets = WeatherPresets();
            for (std::size_t i = 0; i < presets.size(); ++i)
            {
                const float wide = ImGui::CalcTextSize(presets[i].name).x + ImGui::GetStyle().FramePadding.x * 2.0f;
                // (after a button the cursor is at the start of the next line, so where the last one ended is read
                // from its rectangle)
                if (i > 0 && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + wide <= rightEdge)
                    ImGui::SameLine();
                if (ImGui::Button(std::format("{}##weatherKind{}", presets[i].name, i).c_str()))
                {
                    weatherNow = presets[i].values;
                    changed = true;
                    NameChange(std::format("set the weather to {}", presets[i].name), presets[i].name);
                }
                ImGui::SetItemTooltip("%s", presets[i].tip);
            }
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
        }

        const auto row = [&](const char* text, const char* id, const char* tooltip, float* value, float least,
                             float most, float resetValue, const char* format) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            ImGui::SetItemTooltip("%s", tooltip);
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.35f);
            ImGui::SetNextItemWidth(-FLT_MIN);
            return ImGuiEx::DragSlider(id, value, least, most, format, {.resetValue = resetValue});
        };
        const auto colorRow = [&](const char* text, const char* id, const char* tooltip, glm::vec3& value) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(text);
            ImGui::SetItemTooltip("%s", tooltip);
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.35f);
            return ImGui::ColorEdit3(id, glm::value_ptr(value), ImGuiColorEditFlags_NoInputs);
        };

        ImGui::TextDisabled("What falls");
        changed = row("Amount", "##weatherAmount",
                      "How much falls: a light fall at 1, a downpour or a blizzard at 4. 0 is none (the mist and "
                      "the overcast below still show)",
                      &weatherNow.amount, 0.0f, 4.0f, 0.0f, "%.2f") ||
                  changed;
        changed = row("Fall Speed", "##weatherSpeed",
                      "How fast it falls, in the game's units a second: fast for rain, slow for snow. Below 0 it "
                      "rises, as embers do",
                      &weatherNow.speed, -300.0f, 1200.0f, 400.0f, "%.0f") ||
                  changed;
        changed = row("Wind", "##weatherWind",
                      "How fast the wind takes it sideways: it slants the rain and drives the snow",
                      &weatherNow.wind, 0.0f, 1000.0f, 0.0f, "%.0f") ||
                  changed;
        changed = row("Wind Direction", "##weatherWindYaw",
                      "Which way the wind blows, in degrees round from the map's x axis", &weatherNow.windYaw, 0.0f,
                      360.0f, 180.0f, "%.0f") ||
                  changed;
        changed = row("Size", "##weatherSize",
                      "How big each drop or flake is where it is nearest (game units): small for fine rain, large "
                      "for big flakes. Further ones are bigger and sparser so they keep their size on the picture",
                      &weatherNow.size, 0.05f, 2.0f, 0.14f, "%.2f") ||
                  changed;
        changed = row("Streak", "##weatherStreak",
                      "How long a streak a drop makes as it moves, as the camera's shutter would: 1 is what a 24th "
                      "of a second makes. 0 for still flakes",
                      &weatherNow.streak, 0.0f, 3.0f, 0.6f, "%.2f") ||
                  changed;
        changed = row("Sway", "##weatherSway",
                      "How far each one wanders from its path (game units): a little for drifting snow, more for "
                      "ash and embers",
                      &weatherNow.sway, 0.0f, 30.0f, 0.0f, "%.1f") ||
                  changed;
        changed = row("Opacity", "##weatherOpacity", "How much of what is behind each one it hides", &weatherNow.opacity,
                      0.0f, 1.0f, 0.5f, "%.2f") ||
                  changed;
        changed = colorRow("Colour", "##weatherColor", "The colour of what falls", weatherNow.color) || changed;
        changed = row("Glow", "##weatherGlow",
                      "0 lit by the scene's light, as rain and snow are; 1 shining on its own, as embers do",
                      &weatherNow.glow, 0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Round");
            ImGui::SetItemTooltip("Flakes and grains (round) instead of streaks (drops)");
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.35f);
            changed = ImGui::Checkbox("##weatherRound", &weatherNow.round) || changed;
        }
        {
            float variation = 1.0f - weatherNow.dim;
            if (row("Variation", "##weatherVariation", "How much brighter some are than others", &variation, 0.0f, 1.0f,
                    0.5f, "%.2f"))
            {
                weatherNow.dim = 1.0f - variation;
                changed = true;
            }
        }
        changed = row("Keep Bright", "##weatherLift",
                      "1: never darker than what is behind it, so snow stays white against a bright sky",
                      &weatherNow.lift, 0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;
        changed = row("Under Cover", "##weatherShelter",
                      "1: nothing falls under a roof, an awning or indoors. It is judged from the picture, so it "
                      "is best where the roof can be seen above",
                      &weatherNow.shelter, 0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;

        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::TextDisabled("The air");
        changed = row("Mist", "##weatherMist",
                      "How thick the mist is: it takes the distance, the further the more, and hazes the sky down "
                      "to the horizon. 0 is none",
                      &weatherNow.mist, 0.0f, 5.0f, 0.0f, "%.2f") ||
                  changed;
        changed = colorRow("Mist Colour", "##weatherMistColor", "The colour of the mist", weatherNow.mistColor) ||
                  changed;
        changed = row("Billows", "##weatherTurbulence",
                      "How much the mist varies as the wind carries it: 0 an even haze, 1 billows and walls of "
                      "dust or smoke that drift past (best with some wind)",
                      &weatherNow.turbulence, 0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;
        changed = row("Overcast", "##weatherOvercast",
                      "Draws the colour out of the picture and lowers its light, as a heavy cloud does", &weatherNow.overcast,
                      0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;

        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::TextDisabled("The sky");
        changed = row("Clouds", "##weatherClouds",
                      "How much of the sky is cloud: 0 leaves the game's own sky, 1 covers it with a layer of cloud "
                      "that drifts with the wind and takes the mist's colour",
                      &weatherNow.clouds, 0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;
        changed = row("Cloud Darkness", "##weatherCloudDark",
                      "How dark and heavy the clouds are: 0 a light grey, 1 a storm's", &weatherNow.cloudDark, 0.0f,
                      1.0f, 0.0f, "%.2f") ||
                  changed;

        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::TextDisabled("Lightning");
        {
            // (it goes with rain: drops that fall as streaks, not flakes, grains or embers)
            const bool rain = weatherNow.amount > 0.0f && !weatherNow.round && weatherNow.speed > 0.0f;
            if (!rain)
                ImGui::TextDisabled("Lightning goes with rain: pick Rain or Storm");
            ImGui::BeginDisabled(!rain);
            changed = row("Flashes", "##weatherLightning",
                          "How bright the flashes are, and how bright the bolts in the sky. 0 is none. The whole "
                          "picture lights up for a moment, in a few flickers",
                          &weatherNow.lightning, 0.0f, 1.0f, 0.0f, "%.2f") ||
                      changed;
            changed = row("Every", "##weatherLightningEvery",
                          "About how many seconds of the film go between strikes (they come at random, a few missed)",
                          &weatherNow.lightningEvery, 2.0f, 40.0f, 10.0f, "%.0f s") ||
                      changed;
            changed = row("Bolt Direction", "##weatherBoltYaw",
                          "Which way the bolts strike in the sky, in degrees round from the map's x axis; face it to "
                          "see them",
                          &weatherNow.boltYaw, 0.0f, 360.0f, 0.0f, "%.0f") ||
                      changed;
            changed = row("Bolt Spread", "##weatherBoltSpread",
                          "How wide an arc of the sky the bolts come in, in degrees: narrow to keep them in front of "
                          "the camera, wide for all round",
                          &weatherNow.boltSpread, 10.0f, 360.0f, 70.0f, "%.0f") ||
                      changed;
            if (ImGui::Button("Aim at the View##weatherAim"))
            {
                if (const auto view = Components::Tracking::GetView())
                {
                    float degrees = glm::degrees(std::atan2(view->axis[0].y, view->axis[0].x));
                    weatherNow.boltYaw = degrees < 0.0f ? degrees + 360.0f : degrees;
                    changed = true;
                }
            }
            ImGui::SetItemTooltip("Points the bolts where the camera looks now");
            ImGui::EndDisabled();
        }

        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::TextDisabled("The ground");
        changed = row("Wetness", "##weatherWet",
                      "Darkens the ground that faces up and gives it a wet sheen, in the open (judged from the "
                      "depth buffer)",
                      &weatherNow.wetness, 0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;
        changed = row("Puddles", "##weatherPuddles",
                      "How much of the wet ground is puddles: patches that show the sky", &weatherNow.puddles, 0.0f,
                      1.0f, 0.0f, "%.2f") ||
                  changed;
        changed = row("Splashes", "##weatherSplashes",
                      "Rings spreading on wet ground where the rain lands, and the spot where each drop hits. Rain "
                      "only",
                      &weatherNow.splashes, 0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;
        changed = row("Reflections", "##weatherReflections",
                      "How much the wet ground and the puddles mirror what is above and round them: buildings, "
                      "people and the sky. It mirrors only what is on the picture, so what is out of view shows "
                      "the sky instead. Needs Wetness or Puddles",
                      &weatherNow.reflections, 0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;
        changed = row("Cover", "##weatherCover",
                      "How much of the ground that faces up is covered: snow, ash or sand by the colour below. "
                      "Walls and slopes stay bare",
                      &weatherNow.cover, 0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;
        changed = colorRow("Cover Colour", "##weatherCoverColor", "What covers it: white for snow, grey for ash",
                           weatherNow.coverColor) ||
                  changed;

        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::TextDisabled("The lens");
        changed = row("Rain on the Lens", "##weatherLensRain",
                      "Drops on the glass in front of the camera: each shows the picture upside down, small ones "
                      "stay and big ones run down leaving a trail. It needs none of the weather above. 0 is a dry "
                      "lens",
                      &weatherNow.lensRain, 0.0f, 1.0f, 0.0f, "%.2f") ||
                  changed;
        changed = row("Drop Size", "##weatherLensSize", "How big the drops are: 1 is the usual", &weatherNow.lensSize,
                      0.4f, 2.5f, 1.0f, "%.2f") ||
                  changed;
        changed = row("Run Speed", "##weatherLensSpeed",
                      "How fast the big drops run down the glass: 1 is the usual, 0 holds them still",
                      &weatherNow.lensSpeed, 0.0f, 3.0f, 1.0f, "%.2f") ||
                  changed;

        if (changed)
        {
            D3D11::SetWeather(weatherNow);
            weatherDirty = true;
        }
        EndSection(Section::Weather);
    }

    namespace
    {
        // the shadow qualities side by side in a column, the chosen one selected; the one clicked
        std::optional<Components::QualityLogic::ShadowQuality> DrawShadowQualities(
            const char* id, Components::QualityLogic::ShadowQuality chosen, float width)
        {
            using namespace Components::QualityLogic;
            std::optional<ShadowQuality> clicked;
            const auto each = (width - 2.0f) / static_cast<float>(SHADOW_QUALITIES.size());
            ImGui::PushID(id);
            // (narrow: "Game" fits a third of a column)
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, ImGui::GetStyle().FramePadding.y));
            for (const auto shadows : SHADOW_QUALITIES)
            {
                if (shadows != SHADOW_QUALITIES.front())
                    ImGui::SameLine(0, 1.0f);
                const bool selected = shadows == chosen;
                if (selected)
                {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_Header));
                }
                const auto name = std::string(GetName(shadows));
                if (ImGui::Button(name.c_str(), ImVec2(each, 0)))
                    clicked = shadows;
                if (selected)
                    ImGui::PopStyleColor(2);
                auto lower = name;
                std::ranges::transform(lower, lower.begin(), [](char c) { return static_cast<char>(std::tolower(c)); });
                ImGuiEx::Keyframeable::Record(std::format("visuals.quality.{}.{}", id, lower));
                const auto size = GetShadowMapSize(shadows);
                ImGui::SetItemTooltip("%s", std::format("{} × {}{}", size, size,
                                                        shadows == ShadowQuality::Game ? " (the game's)" : "")
                                                .c_str());
            }
            ImGui::PopStyleVar();
            ImGui::PopID();
            return clicked;
        }
    }  // namespace

    void VisualsMenu::RenderTextureRow(float x, float width)
    {
        // Textures: Game / Pack, this PC's like Shadow quality, the same while Record
        // runs; Pack greyed when the map has no pack
        namespace TextureLogic = Components::TextureLogic;
        const auto status = Components::TexturePack::GetStatus();
        const bool noPack = !status.map.empty() && !status.mapHasPack;
        ImGui::Dummy(ImVec2(ImGui::GetFontSize() * 1.5f, ImGui::GetFrameHeight()));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Textures");
        ImGui::SameLine();
        ImGui::SetCursorPosX(x);
        auto changed = quality;
        const auto each = (width - 1.0f) / 2.0f;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, ImGui::GetStyle().FramePadding.y));
        // (a map without a pack shows Game, the setting kept for maps that have one)
        const bool drawsPack = quality.texturePack && !noPack;
        for (const bool pack : {false, true})
        {
            if (pack)
                ImGui::SameLine(0, 1.0f);
            const bool selected = drawsPack == pack;
            if (selected)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_Header));
            }
            ImGui::BeginDisabled(pack && noPack);
            if (ImGui::Button(pack ? "Pack##textures" : "Game##textures", ImVec2(each, 0)))
                changed.texturePack = pack;
            ImGui::EndDisabled();
            if (selected)
                ImGui::PopStyleColor(2);
            ImGuiEx::Keyframeable::Record(pack ? "visuals.quality.textures.pack" : "visuals.quality.textures.game");
            ImGui::SetItemTooltip("%s", pack ? "Upscaled by Iris Studio" : "The game's own");
        }
        ImGui::PopStyleVar();
        if (changed != quality)
            SetQuality(changed);

        // what the pack has for the map, under the label: its name brighter, or the map without one in the note's
        // colour (none until a demo's map is in)
        if (status.map.empty())
            return;
        const auto indent = ImGui::GetFontSize() * 1.5f + ImGui::GetStyle().ItemSpacing.x;
        ImGui::Indent(indent);
        auto line = TextureLogic::GetStatusLine(status);
        const auto lead = std::min(noPack ? line.find('.') + 1 : TextureLogic::GetStatusLead(status), line.size());
        // (the repair's note, in the note's colour, after the rest)
        const bool repair = status.repair && status.mapHasPack && line.ends_with(TextureLogic::REPAIR_NOTE);
        if (repair)
            line.resize(line.size() - TextureLogic::REPAIR_NOTE.size());
        // the lead in its colour, then as many words as fit after it, the rest wrapped from the line's start
        auto rest = line.substr(lead);
        if (lead > 0)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, noPack ? Theme::Note() : Theme::Done());
            ImGui::TextUnformatted(line.substr(0, lead).c_str());
            ImGui::PopStyleColor();
            const auto room = ImGui::GetContentRegionAvail().x - ImGui::GetItemRectSize().x;
            std::size_t fits = 0;
            for (auto space = rest.find(' ', 1); ; space = rest.find(' ', space + 1))
            {
                const auto end = space == std::string::npos ? rest.size() : space;
                if (ImGui::CalcTextSize(rest.substr(0, end).c_str()).x > room)
                    break;
                fits = end;
                if (space == std::string::npos)
                    break;
            }
            if (fits > 0)
            {
                ImGui::SameLine(0, 0);
                ImGui::TextDisabled("%s", rest.substr(0, fits).c_str());
                rest = rest.substr(std::min(fits + 1, rest.size()));
            }
        }
        if (!rest.empty())
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", rest.c_str());
            ImGui::PopTextWrapPos();
        }
        if (repair)
        {
            const std::string note(TextureLogic::REPAIR_NOTE);
            const auto after = ImGui::GetItemRectMax().x + ImGui::CalcTextSize(note.c_str()).x;
            if (after <= ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x)
                ImGui::SameLine(0, 0);
            ImGui::TextColored(Theme::Note(), "%s", note.c_str());
        }
        ImGui::Unindent(indent);
    }

    void VisualsMenu::RenderSurfaceRows(float x, float width)
    {
        namespace SurfaceLogic = Components::SurfaceLogic;

        // Surface depth: Off or On (no key: its Depth and Bump strength are keyed)
        ImGui::Dummy(ImVec2(ImGui::GetFontSize() * 1.5f, ImGui::GetFrameHeight()));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Surface depth");
        ImGui::SameLine();
        ImGui::SetCursorPosX(x);
        ImGui::PushID("surface");
        const auto each = (width - 1.0f) / 2.0f;
        for (const bool on : {false, true})
        {
            if (on)
                ImGui::SameLine(0, 1.0f);
            const bool selected = visuals.surfaceDepth == on;
            if (selected)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_Header));
            }
            if (ImGui::Button(on ? "On" : "Off", ImVec2(each, 0)))
                visuals.surfaceDepth = on;
            if (selected)
                ImGui::PopStyleColor(2);
            ImGuiEx::Keyframeable::Record(on ? "visuals.quality.surface.on" : "visuals.quality.surface.off");
            ImGui::SetItemTooltip(on ? "Relief from the normal maps" : "The game's surfaces");
        }
        ImGui::PopID();

        // Depth: dimmed while Off; changing it turns Surface depth on
        if (!visuals.surfaceDepth)
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        const auto depthBefore = visuals.surfaceDepthAmount;
        ImGuiEx::Keyframeable::SliderFloat("Depth", &visuals.surfaceDepthAmount, SurfaceLogic::MIN_DEPTH,
                                           SurfaceLogic::MAX_DEPTH, Types::KeyframeablePropertyType::SurfaceDepth,
                                           "%.1f in", {.resetValue = SurfaceLogic::DEFAULT_DEPTH}, "Surface Depth");
        if (!visuals.surfaceDepth)
            ImGui::PopStyleColor();
        if (visuals.surfaceDepthAmount != depthBefore && !visuals.surfaceDepth)
            visuals.surfaceDepth = true;

        // Bump strength: works On or Off, 1 the game's (T1)
        ImGuiEx::Keyframeable::SliderFloat(
            "Bump strength", &visuals.bumpStrength, SurfaceLogic::MIN_BUMP_STRENGTH, SurfaceLogic::MAX_BUMP_STRENGTH,
            Types::KeyframeablePropertyType::BumpStrength, visuals.bumpStrength == 1.0f ? "%.1f (game)" : "%.1f",
            {.origin = 1.0f, .resetValue = 1.0f}, "Bump Strength");
    }

    void VisualsMenu::SetSurface(bool on, float depth, float bumpStrength)
    {
        visuals.surfaceDepth = on;
        visuals.surfaceDepthAmount = depth;
        visuals.bumpStrength = bumpStrength;
    }

    void VisualsMenu::UpdateSurfaces()
    {
        if (!visualsInitialized || !(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_SurfaceDepth))
            return;
        Components::SurfaceDepth::SetOn(visuals.surfaceDepth);
        Components::SurfaceDepth::SetDepth(visuals.surfaceDepthAmount);
        Components::SurfaceDepth::SetBumpStrength(visuals.bumpStrength);
    }

    void VisualsMenu::RenderQuality()
    {
        using namespace Components::QualityLogic;
        const auto& game = Mod::GetGameInterface();
        if (!(game->GetSupportedFeatures() & Types::Features_ShadowQuality))
            return;

        using Components::VisualsLogic::Section;
        bool reset = false;
        const bool open = DrawSection(Section::Quality, ICON_FA_SLIDERS "  Quality", "Back to the game's", &reset);
        if (reset)
        {
            visuals.shadowDistance = defaultVisuals.shadowDistance;
            visuals.surfaceDepth = defaultVisuals.surfaceDepth;
            visuals.surfaceDepthAmount = defaultVisuals.surfaceDepthAmount;
            visuals.bumpStrength = defaultVisuals.bumpStrength;
            SetQuality({});
            NameChange("reset the Quality", "The Quality back to the game's");
        }

        if (!open)
            return;

        // the rows' controls from x to the right
        const auto x = ImGui::GetWindowWidth() * LOOK_COLUMN;
        const auto width = ImGui::GetWindowWidth() * (1.0f - LOOK_COLUMN) - ImGui::GetStyle().WindowPadding.x;

        ImGuiEx::Keyframeable::SliderFloat("Shadow distance", &visuals.shadowDistance, MIN_SHADOW_DISTANCE,
                                           MAX_SHADOW_DISTANCE, Types::KeyframeablePropertyType::ShadowDistance, "%.0f",
                                           {.resetValue = defaultVisuals.shadowDistance}, "Shadow Distance");

        // (where the rows' diamonds are, none: this PC's values aren't keyed)
        ImGui::Dummy(ImVec2(ImGui::GetFontSize() * 1.5f, ImGui::GetFrameHeight()));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Shadow quality");
        ImGui::SameLine();
        ImGui::SetCursorPosX(x);
        auto changed = quality;
        if (const auto clicked = DrawShadowQualities("scene", quality.sceneShadows, width))
            changed.sceneShadows = *clicked;
        if (changed != quality)
            SetQuality(changed);

        if (game->GetSupportedFeatures() & Types::Features_TexturePack)
            RenderTextureRow(x, width);
        if (game->GetSupportedFeatures() & Types::Features_SurfaceDepth)
            RenderSurfaceRows(x, width);

        // the value comes in with a restart of the renderer, with the game view's loading screen; none while a
        // capture runs or the renderer restarts
        const auto& capture = Components::CaptureManager::Get();
        const auto size = game->GetSunShadowMapSize();
        if (size && *size != GetShadowMapSize(quality.sceneShadows) && !capture.IsCapturing() &&
            !capture.IsRestarting())
        {
            if (ImGui::Button(std::format("Apply {}", GetName(quality.sceneShadows)).c_str(),
                              ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                ApplySceneShadows();
            ImGuiEx::Keyframeable::Record("visuals.quality.apply");
            ImGui::SetItemTooltip("Restarts the renderer");
        }

        EndSection(Section::Quality);
    }

    namespace
    {
        constexpr auto RESHADE_HEADER = ICON_FA_WAND_MAGIC_SPARKLES "  ReShade";

        // the property of a ReShade id, among those keys can be added to
        const Types::KeyframeableProperty* FindReShadeProperty(const std::string& id)
        {
            const auto type = Components::ReShadeKeys::FindType(id);
            auto& keyframeManager = Components::KeyframeManager::Get();
            return type && keyframeManager.HasProperty(*type) ? &keyframeManager.GetProperty(*type) : nullptr;
        }

        // ReShade's ids with keys, those of effects not loaded too
        std::vector<std::string> GetKeyedReShadeIds()
        {
            auto& keyframeManager = Components::KeyframeManager::Get();
            std::vector<std::string> ids;
            for (const auto type : Components::RuntimeProperties::GetAll())
            {
                if (!Components::RuntimeProperties::IsActorProperty(type) && keyframeManager.HasProperty(type) &&
                    !keyframeManager.GetKeyframes(keyframeManager.GetProperty(type)).empty())
                    ids.push_back(Components::RuntimeProperties::Find(type)->id);
            }
            return ids;
        }

        // A value's format as ReShade's menu shows it: whole numbers for ints and lists, three decimals otherwise,
        // its units, and an arrow when it is past its range (ReShade's Ctrl+click allows it)
        std::string GetReShadeFormat(const ReShade::Uniform& uniform, float value)
        {
            std::string format = uniform.integer ? "%.0f" : "%.3f";
            for (const auto c : uniform.units)
                format += c == '%' ? std::string("%%") : std::string(1, c);
            if (const auto out = Components::ReShadeLogic::OutOfRange(uniform, value))
                format += out > 0 ? " " ICON_FA_ARROW_UP_LONG : " " ICON_FA_ARROW_DOWN_LONG;
            return format;
        }

        // A value of an effect as a row: its diamond, label and control, keyed as the other rows are; changed
        // without keys, the preset's own value changes, as in ReShade's menu (D1)
        // What a row last set, until ReShade reads back as set (its values reach the editor a frame or more late: a
        // control that began each frame from the stale value it read would not move, but flicker back to it)
        struct AskedValue
        {
            ReShade::Value value{};
            std::chrono::steady_clock::time_point at;
        };
        std::unordered_map<std::string, AskedValue> askedValues;

        void DrawReShadeValue(const ReShade::Uniform& uniform, const Types::KeyframeableProperty& property,
                              const ReShade::Value& read, const std::string& effectName)
        {
            using namespace Components;
            auto& keyframeManager = KeyframeManager::Get();
            const bool keyed = !keyframeManager.GetKeyframes(property).empty();
            // (the value the row works from: what it set last while ReShade hasn't read it back as set yet)
            auto preset = read;
            bool waiting = false;
            if (const auto asked = askedValues.find(uniform.id); asked != askedValues.end())
            {
                const bool settled = asked->second.value == read || keyed;
                const bool lapsed = std::chrono::steady_clock::now() - asked->second.at > std::chrono::milliseconds(750);
                if (settled || lapsed)
                {
                    if (lapsed && !settled)
                        LOG_DEBUG("ReShade: {} was set to {:.3f} and reads {:.3f} {:.3f} {:.3f} {:.3f}", uniform.id,
                                  asked->second.value[0], read[0], read[1], read[2], read[3]);
                    askedValues.erase(asked);
                }
                else
                {
                    preset = asked->second.value;
                    waiting = true;
                }
            }
            const auto shown = keyed ? ReShadeLogic::FromKey(
                                           uniform, keyframeManager.Interpolate(property, Playback::GetTimelineTick()),
                                           preset)
                                     : preset;
            const auto name = std::format("{} {}", effectName, uniform.label);
            const auto label = uniform.label.c_str();
            auto value = preset;

            switch (uniform.kind)
            {
                case ReShade::Kind::Slider:
                case ReShade::Kind::Drag:
                {
                    const auto [low, high] = ReShadeLogic::GetSliderRange(uniform, shown[0], preset[0]);
                    const auto format = GetReShadeFormat(uniform, shown[0]);
                    ImGuiEx::Keyframeable::SliderFloat(label, &value[0], low, high, property.type, format.c_str(),
                                                       {.resetValue = preset[0]}, name.c_str());
                    break;
                }
                case ReShade::Kind::Bool:
                {
                    bool on = value[0] >= 0.5f;
                    ImGuiEx::Keyframeable::Checkbox(label, &on, property.type, name.c_str());
                    value[0] = on ? 1.0f : 0.0f;
                    break;
                }
                case ReShade::Kind::List:
                {
                    Types::KeyframeValue key(value[0]);
                    ImGuiEx::Keyframeable::Row(
                        label, property.type, key,
                        [&](const char* id, Types::KeyframeValue& edited) {
                            const auto last = static_cast<long>(uniform.items.size()) - 1;
                            const auto item =
                                static_cast<std::size_t>(std::clamp(std::lround(edited.floatingPoint), 0l, last));
                            bool changed = false;
                            if (ImGui::BeginCombo(id, uniform.items[item].c_str()))
                            {
                                for (std::size_t i = 0; i < uniform.items.size(); ++i)
                                {
                                    if (ImGui::Selectable(uniform.items[i].c_str(), i == item) && i != item)
                                    {
                                        edited.floatingPoint = static_cast<float>(i);
                                        changed = true;
                                    }
                                }
                                ImGui::EndCombo();
                            }
                            return changed;
                        },
                        name.c_str());
                    value[0] = key.floatingPoint;
                    break;
                }
                case ReShade::Kind::Color:
                    ImGuiEx::Keyframeable::ColorEdit3(label, value.data(), property.type,
                                                      glm::vec3(preset[0], preset[1], preset[2]), name.c_str());
                    break;
                case ReShade::Kind::Vector:
                {
                    auto key = ReShadeLogic::ToKey(uniform, value);
                    const auto [low, high] =
                        ReShadeLogic::GetSliderRange(uniform, std::max({shown[0], shown[1], shown[2]}),
                                                     std::max({preset[0], preset[1], preset[2]}));
                    const auto format = GetReShadeFormat(uniform, 0.0f);
                    ImGuiEx::Keyframeable::Row(
                        label, property.type, key,
                        [&](const char* id, Types::KeyframeValue& edited) {
                            bool changed = false;
                            const auto count = static_cast<int>(std::min(uniform.components, 3u));
                            ImGui::PushID(id);
                            ImGui::PushMultiItemsWidths(count, ImGui::CalcItemWidth());
                            for (int i = 0; i < count; ++i)
                            {
                                if (i > 0)
                                    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
                                ImGui::PushID(i);
                                changed = ImGuiEx::DragSlider("##component", &edited.vector3[i], low, high,
                                                              format.c_str(), {.resetValue = preset[i]}) ||
                                          changed;
                                ImGui::PopID();
                                ImGui::PopItemWidth();
                            }
                            ImGui::PopID();
                            return changed;
                        },
                        name.c_str());
                    value = ReShadeLogic::FromKey(uniform, key, preset);
                    break;
                }
            }
            if (!uniform.tooltip.empty())
                ImGui::SetItemTooltip("%s", uniform.tooltip.c_str());

            // (with keys the row keyed it at the playhead)
            if (!keyed && value != preset)
            {
                ReShadeKeys::ChangePreset(uniform.id, false, read, value, "change " + name);
                askedValues[uniform.id] = {value, std::chrono::steady_clock::now()};
            }
            else if (!keyed && waiting && ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                // (held on, not moved: asked again, in case what ReShade read was before the last was applied)
                ReShadeKeys::ChangePreset(uniform.id, false, read, preset, "change " + name);
            }
        }
    }  // namespace

    void VisualsMenu::SetReShadeFoldOpen(const std::string& techniqueId, bool open)
    {
        if (open)
            openReShadeFolds.insert(techniqueId);
        else
            openReShadeFolds.erase(techniqueId);
    }

    void VisualsMenu::RenderReShadeTab()
    {
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar;
        flags |= ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (!ImGui::Begin("ReShade", NULL, flags))
        {
            ImGui::End();
            return;
        }
        const auto reload = ReShade::GetReload();
        const auto status = ReShade::GetStatus();
        ImGui::PushTextWrapPos(0.0f);
        if (!reload.present || status == ReShade::Status::NotFound)
        {
            ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.5f));
            ImGui::PushFont(UIManager::Get().GetBoldFont());
            ImGui::TextUnformatted(ICON_FA_WAND_MAGIC_SPARKLES "  ReShade isn't in the game");
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0, 5));
            ImGui::TextWrapped("Install ReShade with full add-on support (reshade.me) into the game's folder and start "
                               "the game again. Its effects then show here: on and off, their values, and keys on "
                               "the timeline.");
            ImGui::PopTextWrapPos();
            ImGui::End();
            return;
        }
        // (its effects are compiled as the game starts and after the picture's size changes: the more of them
        // installed, the longer)
        static std::optional<double> loadingSince;
        if (reload.loading)
        {
            if (!loadingSince)
                loadingSince = ImGui::GetTime();
            ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.5f));
            ImGui::PushFont(UIManager::Get().GetBoldFont());
            ImGui::Text(ICON_FA_HOURGLASS "  ReShade is loading its effects (%.0f s)", ImGui::GetTime() - *loadingSince);
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0, 5));
            ImGui::TextWrapped("It compiles every effect it has installed, so the more there are the longer this "
                               "takes: a few seconds, or minutes the first time at a picture size. The effects show "
                               "here once it is done.");
            ImGui::PopTextWrapPos();
            ImGui::End();
            return;
        }
        loadingSince.reset();
        ImGui::PopTextWrapPos();

        bool on = reload.effectsOn;
        if (ImGui::Checkbox("Effects on##reshadeEffects", &on))
            ReShade::SetEffectsOn(on);
        ImGui::SetItemTooltip("All of ReShade's effects on or off, as its own toggle key does");

        if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
        {
            UI::DrawInaccessibleTabWarning();
            ImGui::End();
            return;
        }
        const ImGuiEx::Keyframeable::LabelColumn labels(LOOK_COLUMN);
        ShowRequestedRow();
        // (its own tab: open when it is first shown, whatever it was in the Look tab; after that the header's own to
        // close and open, as forcing it open every frame left it a button that did nothing)
        static bool shownOnce = false;
        if (!std::exchange(shownOnce, true))
            SetSectionOpen(Components::VisualsLogic::Section::ReShade, true);
        RenderReShade();
        ImGui::End();
    }

    void VisualsMenu::RenderReShade()
    {
        using namespace Components;
        using VisualsLogic::Section;
        const auto status = ReShade::GetStatus();
        const auto effects = ReShade::GetEffects();
        const auto values = ReShade::GetValues();
        if (status != ReShade::Status::Ready || !effects || values.generation != effects->generation)
        {
            if (!DrawSection(Section::ReShade, RESHADE_HEADER))
                return;
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", status == ReShade::Status::NotFound ? "ReShade not found"
                                      : status == ReShade::Status::PerformanceMode
                                          ? "Turn off ReShade's Performance Mode (Home tab) to edit here"
                                          : "Waiting for ReShade's first frame");
            ImGui::PopTextWrapPos();
            ImGuiEx::Keyframeable::Record("visuals.reshade.state");
            EndSection(Section::ReShade);
            return;
        }

        auto& keyframeManager = KeyframeManager::Get();
        const auto keyedIds = GetKeyedReShadeIds();
        bool reset = false;
        const bool open = DrawSection(Section::ReShade, RESHADE_HEADER, "Back to the preset's", &reset);
        if (reset)
        {
            // (the keys of effects that aren't loaded are kept: they have their own fold)
            UndoHistory::Get().BeginGroup("reset ReShade");
            for (const auto& id : keyedIds)
            {
                if (const auto property = FindReShadeProperty(id))
                {
                    keyframeManager.ClearKeyframes(*property);
                    keyframeManager.SortAndSaveKeyframes(keyframeManager.GetKeyframes(*property));
                }
            }
            UndoHistory::Get().EndGroup();
            Toasts::Show("ReShade back to the preset's values", true);
        }
        if (!open)
            return;

        std::vector<bool> on(effects->techniques.size());
        std::size_t onCount = 0;
        for (std::size_t i = 0; i < on.size(); ++i)
        {
            const bool presetOn = i < values.presetOn.size() && values.presetOn[i];
            on[i] = presetOn || (i < values.drawnOn.size() && values.drawnOn[i]);
            onCount += presetOn ? 1 : 0;
        }
        const std::set<std::string> keyed(keyedIds.begin(), keyedIds.end());
        const auto folds = ReShadeLogic::GetFolds(*effects, on, keyed, keptReShadeEffects);
        const auto presetName =
            std::filesystem::path(std::u8string(effects->presetPath.begin(), effects->presetPath.end())).filename();
        const auto keyedCount = folds.listed.size() - folds.kept - std::min(onCount, folds.listed.size() - folds.kept);
        ImGui::TextDisabled("%s \xC2\xB7 %zu on, %zu keyed",
                            presetName.string().c_str(), onCount, keyedCount);
        ImGui::SetItemTooltip("Its clock follows the demo");

        // (a key picked on the timeline: the fold of its row)
        if (const auto row = std::exchange(reShadeRowToShow, std::nullopt))
        {
            for (const auto* list : {&folds.listed, &folds.others})
                for (const auto& fold : *list)
                    if (effects->techniques[fold.technique].id == *row ||
                        std::ranges::any_of(fold.uniforms,
                                            [&](std::size_t u) { return effects->uniforms[u].id == *row; }))
                        SetReShadeFoldOpen(effects->techniques[fold.technique].id, true);
        }

        for (const auto& fold : folds.listed)
            RenderReShadeFold(*effects, values, fold);
        for (const auto& missing : ReShadeLogic::GetMissing(*effects, keyedIds))
            RenderReShadeMissing(missing);

        const bool allOpen = ImGui::TreeNodeEx(std::format("All effects ({})##reshadeAll", folds.others.size()).c_str(),
                                               ImGuiTreeNodeFlags_SpanAvailWidth);
        ImGuiEx::Keyframeable::Record("visuals.reshade.all");
        if (allOpen)
        {
            ImGui::TreePop();
            for (const auto& fold : folds.others)
                RenderReShadeFold(*effects, values, fold);
        }

        EndSection(Section::ReShade);
    }

    Components::VisualsLogic::SectionMarks VisualsMenu::GetSectionMarks(Components::VisualsLogic::Section section)
    {
        using namespace Components;
        using VisualsLogic::Section;
        auto& keyframeManager = KeyframeManager::Get();
        const auto keyed = [&](Types::KeyframeablePropertyType type) {
            return !keyframeManager.GetKeyframes(keyframeManager.GetProperty(type)).empty();
        };
        auto marks = VisualsLogic::GetMarks(section, visuals, defaultVisuals, keyed);
        // (what isn't a setting of the tab: this PC's Quality, ReShade's keys, the level's effects)
        if (section == Section::Lighting)
            marks.changed = LightingChanged();
        else if (section == Section::Weather)
            marks.changed = WeatherChanged();
        else if (section == Section::Quality)
            marks.changed = marks.changed || quality != QualityLogic::Settings{};
        else if (section == Section::LowPoly)
            marks.changed = Components::DvarControls::GetRetro().on;
        else if (section == Section::ReShade)
            marks.keyed = !GetKeyedReShadeIds().empty();
        else if (section == Section::MapEffects)
            if (const auto effects = Mod::GetGameInterface()->GetMapEffects())
                marks.changed = std::ranges::any_of(effects->kinds, [](const auto& kind) { return !kind.shown; });
        return marks;
    }

    void VisualsMenu::RenderReShadeFold(const ReShade::Effects& effects, const ReShade::Values& values,
                                        const Components::ReShadeLogic::Fold& fold)
    {
        using namespace Components;
        const auto& technique = effects.techniques[fold.technique];
        const auto property = FindReShadeProperty(technique.id);
        if (!property)
            return;
        auto& keyframeManager = KeyframeManager::Get();
        const bool keyed = !keyframeManager.GetKeyframes(*property).empty();
        const bool presetOn = fold.technique < values.presetOn.size() && values.presetOn[fold.technique];
        const bool on =
            keyed ? KeyframeLogic::GetStepValue(
                        keyframeManager.Interpolate(*property, Playback::GetTimelineTick()).floatingPoint) != 0.0f
                  : presetOn;
        const bool hasValues = !fold.uniforms.empty();
        const bool open = hasValues && openReShadeFolds.contains(technique.id);

        ImGui::PushID(technique.id.c_str());
        // the fold's line, a click on it opens or closes it: its arrow, on/off, diamond, name and file
        const auto start = ImGui::GetCursorPos();
        if (ImGui::Selectable("##fold", false, ImGuiSelectableFlags_AllowOverlap,
                              ImVec2(0.0f, ImGui::GetFrameHeight())) &&
            hasValues)
            SetReShadeFoldOpen(technique.id, !open);
        ImGuiEx::Keyframeable::Record("visuals.reshade.fold." + technique.id);
        if (!technique.tooltip.empty())
            ImGui::SetItemTooltip("%s", technique.tooltip.c_str());
        ImGui::SetCursorPos(start);
        ImGui::AlignTextToFramePadding();
        const auto arrowWidth = ImGui::GetFontSize() * 1.1f;
        if (hasValues)
            ImGui::TextDisabled("%s", open ? ICON_FA_CHEVRON_DOWN : ICON_FA_CHEVRON_RIGHT);
        else
            ImGui::Dummy(ImVec2(arrowWidth, ImGui::GetFontSize()));
        ImGui::SameLine(start.x + arrowWidth + ImGui::GetStyle().ItemSpacing.x);

        const auto onName = technique.label + " on";
        bool checked = on;
        if (ImGui::Checkbox("##on", &checked))
        {
            const auto step = std::format("turn {} {}", technique.label, checked ? "on" : "off");
            if (keyed)
                ImGuiEx::Keyframeable::KeyValueHere(*property, Types::KeyframeValue(checked ? 1.0f : 0.0f),
                                                    onName.c_str(), step);
            else
                ReShadeKeys::ChangePreset(technique.id, true, {presetOn ? 1.0f : 0.0f}, {checked ? 1.0f : 0.0f}, step);
        }
        ImGuiEx::Keyframeable::Record("visuals.reshade.on." + technique.id);
        ImGui::SetItemTooltip("%s", keyed ? "Keyed at the playhead" : "On or off in the preset");
        ImGui::SameLine();
        ImGuiEx::Keyframeable::Diamond(*property, Types::KeyframeValue(on ? 1.0f : 0.0f), onName.c_str(),
                                       ImGui::GetFontSize() * 1.5f);
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        // the name, then the file at the right when both fit; a name longer than the line ends with "..." and shows
        // whole in a tooltip
        const auto& style = ImGui::GetStyle();
        const auto right = ImGui::GetWindowWidth() - style.WindowPadding.x;
        const auto nameSize = ImGui::CalcTextSize(technique.label.c_str());
        const auto fileWidth = ImGui::CalcTextSize(technique.file.c_str()).x;
        const auto nameX = ImGui::GetCursorPosX();
        const bool withFile = nameX + nameSize.x + 20.0f + fileWidth <= right;
        const auto room = right - nameX;
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(on ? ImGuiCol_Text : ImGuiCol_TextDisabled));
        if (nameSize.x > room && room > 0.0f)
        {
            const auto at = ImGui::GetCursorScreenPos() + ImVec2(0.0f, style.FramePadding.y);
            ImGui::Dummy(ImVec2(room, nameSize.y));
            ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), at, at + ImVec2(room, nameSize.y), at.x + room,
                                      at.x + room, technique.label.c_str(), nullptr, &nameSize);
            ImGui::SetItemTooltip("%s (%s)", technique.label.c_str(), technique.file.c_str());
        }
        else
        {
            ImGui::TextUnformatted(technique.label.c_str());
        }
        ImGui::PopStyleColor();
        if (withFile)
        {
            ImGui::SameLine(right - fileWidth);
            ImGui::TextDisabled("%s", technique.file.c_str());
        }
        ImGui::PopID();

        if (!open)
            return;
        // (ReShade's labels are longer than the Look tab's others)
        const ImGuiEx::Keyframeable::LabelColumn labels(0.55f);
        const auto indent = ImGui::GetFontSize() * 0.6f;
        ImGui::Indent(indent);
        std::string category;
        for (const auto index : fold.uniforms)
        {
            const auto& uniform = effects.uniforms[index];
            const auto valueProperty = FindReShadeProperty(uniform.id);
            if (!valueProperty || index >= values.preset.size())
                continue;
            if (uniform.category != category && !uniform.category.empty())
                ImGui::TextDisabled("%s", uniform.category.c_str());
            category = uniform.category;
            DrawReShadeValue(uniform, *valueProperty, values.preset[index], technique.label);
        }
        ImGui::Unindent(indent);
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
    }

    void VisualsMenu::RenderReShadeMissing(const Components::ReShadeLogic::Missing& missing)
    {
        using namespace Components;
        auto& keyframeManager = KeyframeManager::Get();
        std::size_t keys = 0;
        for (const auto& id : missing.ids)
        {
            if (const auto type = RuntimeProperties::FindById(id); type && keyframeManager.HasProperty(*type))
                keys += keyframeManager.GetKeyframes(keyframeManager.GetProperty(*type)).size();
        }
        const auto name =
            missing.file.ends_with(".fx") ? missing.file.substr(0, missing.file.size() - 3) : missing.file;

        ImGui::PushID(("missing" + missing.file).c_str());
        const auto start = ImGui::GetCursorPos();
        ImGui::Selectable("##fold", false, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, ImGui::GetFrameHeight()));
        ImGuiEx::Keyframeable::Record("visuals.reshade.missing." + missing.file);
        ImGui::SetItemTooltip("%s isn't loaded; its keys are kept. Right-click to delete them.",
                              missing.file.c_str());
        if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            ImGui::OpenPopup("##missingMenu");
        if (ImGui::BeginPopup("##missingMenu"))
        {
            if (ImGui::MenuItem(ICON_FA_TRASH_CAN " Delete their keys"))
            {
                UndoHistory::Get().BeginGroup(std::format("delete the keys of {}", name));
                for (const auto& id : missing.ids)
                {
                    if (const auto type = RuntimeProperties::FindById(id); type && keyframeManager.HasProperty(*type))
                    {
                        const auto& property = keyframeManager.GetProperty(*type);
                        keyframeManager.ClearKeyframes(property);
                        keyframeManager.SortAndSaveKeyframes(keyframeManager.GetKeyframes(property));
                    }
                }
                UndoHistory::Get().EndGroup();
                Toasts::Show(std::format("Deleted the keys of {}", name), true);
            }
            ImGui::EndPopup();
        }
        ImGui::SetCursorPos(start);
        ImGui::AlignTextToFramePadding();
        // (where the arrow and the on/off are on the others' lines: the diamond of keys)
        ImGui::Dummy(ImVec2(ImGui::GetFontSize() * 1.1f + ImGui::GetFrameHeight(), ImGui::GetFontSize()));
        ImGui::SameLine();
        ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_CheckMark), ICON_FA_DIAMOND);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", name.c_str());
        const auto note = std::format("missing \xC2\xB7 {} kept", keys == 1 ? std::string("1 key")
                                                                            : std::format("{} keys", keys));
        ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x -
                        ImGui::CalcTextSize(note.c_str()).x);
        ImGui::TextDisabled("%s", note.c_str());
        ImGui::PopID();
    }

    void VisualsMenu::UpdateShadows()
    {
        const auto& game = Mod::GetGameInterface();
        if (!visualsInitialized || !(game->GetSupportedFeatures() & Types::Features_ShadowQuality))
            return;
        const auto size = game->GetSunShadowMapSize();
        const auto dvar = game->GetDvar("sm_sunSampleSizeNear");
        if (!size || !dvar)
            return;
        const auto value = Components::QualityLogic::GetSampleSize(visuals.shadowDistance, *size);
        if (dvar->value->floating_point != value)
            dvar->value->floating_point = value;
    }

    void VisualsMenu::ApplySceneShadows()
    {
        const auto& game = Mod::GetGameInterface();
        auto& capture = Components::CaptureManager::Get();
        const auto size = game->GetSunShadowMapSize();
        const auto wanted = Components::QualityLogic::GetShadowMapSize(quality.sceneShadows);
        if (size && *size != wanted && !capture.IsCapturing() && !capture.IsRestarting())
            capture.RestartForShadows(wanted, Components::QualityLogic::GetName(quality.sceneShadows));
    }

    void VisualsMenu::SetQuality(const Components::QualityLogic::Settings& settings)
    {
        quality = settings;
        Components::TexturePack::SetOn(quality.texturePack);
        PreferencesConfiguration::Get().quality = Components::QualityLogic::ToJson(quality);
        Configuration::Get().Write(true);
    }

    void VisualsMenu::ApplyKeyed()
    {
        if (!visualsInitialized)
            return;

        auto& keyframeManager = Components::KeyframeManager::Get();
        const auto tick = Components::Playback::GetTimelineTick();
        bool sun = false, filmtweaks = false, dof = false;
        for (const auto& [property, keys] : keyframeManager.GetKeyframes())
        {
            // (the campath sets none of them)
            if (keys.empty() || !Components::VisualsLogic::SetValue(visuals, property.type,
                                                                    keyframeManager.Interpolate(property, tick)))
                continue;
            keyedSettings.insert(property.type);
            const auto name = magic_enum::enum_name(property.type);
            sun = sun || name.starts_with("Sun");
            filmtweaks = filmtweaks || name.starts_with("Filmtweak");
            dof = dof || name.starts_with("DepthOfField");
        }
        if (sun)
            UpdateSun();
        if (filmtweaks)
            UpdateFilmtweaks();
        if (dof)
            UpdateDof();
    }

    void VisualsMenu::TakeMapDefaults()
    {
        const auto map = Mod::GetGameInterface()->GetMapVisuals();
        if (!visualsInitialized || !map)
            return;

        auto defaults = defaultVisuals;
        SetMapValues(defaults, *map);
        visuals = Components::VisualsLogic::FollowMap(
            visuals, defaultVisuals, defaults,
            [this](Types::KeyframeablePropertyType type) { return keyedSettings.contains(type); });
        defaultVisuals = defaults;
        keyedSettings.clear();
        UpdateAll();
    }

    void VisualsMenu::NameChange(std::string label, std::string message)
    {
        namedChange = std::move(label);
        namedMessage = std::move(message);
    }

    void VisualsMenu::TrackEdit(const Settings& frameStart, const Preset& presetBefore)
    {
        // (what the frame said about itself goes with it)
        const auto row = ImGuiEx::Keyframeable::TakeChanged();
        auto label = std::exchange(namedChange, std::nullopt);
        auto message = std::exchange(namedMessage, std::nullopt);
        if (!visualsInitialized)
            return;

        auto& keyframeManager = Components::KeyframeManager::Get();
        const auto keyed = [&](Types::KeyframeablePropertyType type) {
            return !keyframeManager.GetKeyframes(keyframeManager.GetProperty(type)).empty();
        };
        const auto changed = Components::VisualsLogic::GetChanged(frameStart, visuals, keyed);
        if (changed.empty())
            return;

        // named as the tab said, else after the row changed ("change Temperature", as its keys' steps are), but a
        // switch, which is turned on or off ("turn Invert on")
        if (!label)
        {
            const auto& settings = Components::VisualsLogic::GetSettings();
            const auto kind = settings[changed.front()].kind;
            const bool aSwitch = changed.size() == 1 && (kind == Components::VisualsLogic::Kind::Switch ||
                                                         kind == Components::VisualsLogic::Kind::Shown);
            label = row && !aSwitch ? "change " + *row : Components::VisualsLogic::DescribeChange(changed, visuals);
        }
        if (edit.Track(frameStart, visuals, keyed, label))
        {
            // (a group, so that the steps the keys of the same control push meanwhile are one with it)
            Components::UndoHistory::Get().BeginGroup(*label);
            editPresets.reset();
            editMessage = message;
        }
        else if (message && !editMessage)
        {
            editMessage = message;
        }
        if (presetBefore.name != currentPreset.name || presetBefore.path != currentPreset.path)
            editPresets = std::pair(editPresets ? editPresets->first : presetBefore, currentPreset);
    }

    void VisualsMenu::EndEditWhenIdle()
    {
        if (!edit.IsOpen() || ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left))
            return;

        const auto presets = std::exchange(editPresets, std::nullopt);
        const auto message = std::exchange(editMessage, std::nullopt);
        if (const auto step = edit.End(visuals))
        {
            // puts the settings it changed back as they were before or after it (and the preset it chose)
            const auto restore = [this](const Settings& from, const std::vector<std::size_t>& settings,
                                        const std::optional<Preset>& preset) {
                Components::VisualsLogic::Copy(from, visuals, settings);
                if (preset)
                    currentPreset = *preset;
                UpdateAll();
            };
            Components::UndoHistory::Get().Push(
                step->label,
                [restore, step = *step, presets] {
                    restore(step.before, step.settings, presets ? std::optional(presets->first) : std::nullopt);
                },
                [restore, step = *step, presets] {
                    restore(step.after, step.settings, presets ? std::optional(presets->second) : std::nullopt);
                });
            if (message)
                Toasts::Show(*message, true);
        }
        Components::UndoHistory::Get().EndGroup();
    }

    void VisualsMenu::UpdateDof()
    {
        Mod::GetGameInterface()->SetDof(visuals.dof);
    }

    void VisualsMenu::UpdateSun()
    {
        IWXMVM::Types::Sun sunSettings = {glm::make_vec3(visuals.sunColor), glm::make_vec3(visuals.sunDirection),
                                          visuals.sunBrightness, visuals.skyRotation, visuals.globalLight};
        Mod::GetGameInterface()->SetSun(sunSettings);
    }

    void VisualsMenu::UpdateFilmtweaks()
    {
        Mod::GetGameInterface()->SetFilmtweaks(visuals.filmtweaks);
    }

    void VisualsMenu::UpdateHudInfo()
    {
        // Do not update HUD settings when using any free-floating camera
        // We do not want to overwrite cg_draw2D for example
        auto& camera = Components::CameraManager::Get().GetActiveCamera();
        if (camera->IsModControlledCameraMode() && !Mod::GetGameInterface()->AppliesHudInModCameras())
            return;

        Mod::GetGameInterface()->SetHudInfo(visuals.hudInfo);
    }

    void VisualsMenu::UpdateAll()
    {
        UpdateDof();
        UpdateSun();
        UpdateFilmtweaks();
        UpdateHudInfo();
    }

    nlohmann::json VisualsMenu::WriteDepthOfField() const
    {
        auto saved = nlohmann::json::object();
        auto& keyframeManager = Components::KeyframeManager::Get();
        for (const auto& setting : Components::VisualsLogic::GetSettings())
        {
            if (!setting.dvar.starts_with("r_dof"))
                continue;
            // (one with keys is the keys' as the film plays: not saved here, or it would count as changed each
            // moment and the project be written again and again)
            if (setting.property && keyframeManager.HasProperty(*setting.property) &&
                !keyframeManager.GetKeyframes(keyframeManager.GetProperty(*setting.property)).empty())
                continue;
            std::array<float, 4> values{};
            setting.write(visuals, values.data());
            saved[std::string(setting.dvar)] = std::vector<float>(values.begin(), values.begin() + setting.valueCount);
        }
        return saved;
    }

    void VisualsMenu::ReadDepthOfField(const nlohmann::json& saved)
    {
        if (saved.is_object())
            pendingDepthOfField = saved;
    }

    void VisualsMenu::LoadPreset(Preset preset)
    {
        Components::VisualConfiguration::Settings newVisuals = defaultVisuals;

        if (Components::VisualConfiguration::Load(preset.path, newVisuals))
        {
            visuals = newVisuals;
            UpdateAll();

            AddPresetToRecent(preset);
            currentPreset = preset;
            NameChange(std::format("load preset {}", preset.name), std::format("Loaded preset {}", preset.name));
        }
    }

    void VisualsMenu::LoadDefaultPreset()
    {
        visuals = defaultVisuals;
        currentPreset = defaultPreset;
        UpdateAll();
        NameChange("load the Default preset", "Loaded the Default preset");
    }

    void VisualsMenu::AddPresetToRecent(Preset newPreset)
    {
        for (size_t i = 0; i < recentPresets.size(); ++i)
        {
            Preset preset = recentPresets[i];
            if (preset.path == newPreset.path)
            {
                recentPresets.erase(recentPresets.begin() + i);
                break;
            }
        }
        recentPresets.push_back(newPreset);

        while (recentPresets.size() > MAX_RECENT_PRESETS)
            recentPresets.erase(recentPresets.begin());

        // the list is kept in the config, so presets saved or loaded before are still there when the mod starts again
        auto& savedPresets = PreferencesConfiguration::Get().recentVisualPresets;
        savedPresets.clear();
        for (const auto& preset : recentPresets)
            savedPresets.push_back(preset.path);
        Configuration::Get().Write(true);
    }

    void VisualsMenu::Release()
    {
    }
}  // namespace IWXMVM::UI
