#include "StdInclude.hpp"
#include "Renderer.hpp"
#include "Components/DvarControls.hpp"
#include "CaptureMenu.hpp"

#include "Resources.hpp"
#include "Graphics/Graphics.hpp"
#include "UI/ImGuiEx/KeyframeableControls.hpp"
#include "Events.hpp"
#include "Mod.hpp"
#include "UI/UIManager.hpp"
#include "Components/CaptureManager.hpp"
#include "Components/CaptureFileName.hpp"
#include "Components/CameraManager.hpp"
#include "Utilities/PathUtils.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "UI/TaskbarProgress.hpp"
#include "UI/Components/Timeline.hpp"
#include "UI/Toasts.hpp"
#include "Components/Playback.hpp"
#include "Components/ShotRanges.hpp"
#include "Components/TakeRecipe.hpp"
#include "Components/ActorCueSheet.hpp"
#include "Components/Actors.hpp"

#include <cstdio>

namespace IWXMVM::UI
{
    enum class MenuMode
    {
        SinglePass,
        MultiPass
    };

    constexpr auto fieldLayoutPercentage = 0.4f;
    std::optional<int32_t> displayPassIndex = std::nullopt;

    std::optional<int32_t> CaptureMenu::GetDisplayPassIndex() const
    {
        return displayPassIndex;
    }

    void CaptureMenu::ResetPassPreview()
    {
        displayPassIndex = std::nullopt;
        Components::Rendering::ResetVisibleElements();
    }

    void CaptureMenu::Initialize()
    {
    }

    void CaptureMenu::DrawStreamsSection(Components::CaptureSettings& captureSettings)
    {
        using namespace Components;

        // the streams this game can draw (a D3D11 game's gun alone needs the D3D9 games' shader)
        const bool d3d11 = Renderer::GetApi() == Types::GraphicsApi::D3D11;
        // (and a Wireframe where the game can draw one)
        const bool wireframe = Mod::GetGameInterface()->HasWireframe();
        const auto offered = [&](const PassPreset& preset) {
            // (nor, there, the frame without the first person gun)
            const bool plain = preset.type == PassType::Default && preset.elements == VisibleElements::WorldAndPlayers;
            return !(d3d11 && (preset.elements == VisibleElements::OnlyGun || plain)) &&
                   (wireframe || preset.type != PassType::Wireframe) &&
                   (d3d11 || (preset.type != PassType::Matte && preset.type != PassType::LumaMatte && preset.type != PassType::Effects &&
                              preset.type != PassType::EffectsMatte));
        };

        // (a game that tells its people apart: BO2's, see its Props)
        const bool greenKeeps = d3d11;

        ImGui::Dummy(ImVec2(0, 5));
        ImGui::Indent();

        if (captureSettings.passes.empty())
        {
            ImGui::TextWrapped("Each stream is recorded as its own video of the same shot. Add the ones you want to "
                               "combine in your editor.");
            ImGui::Dummy(ImVec2(0, 3));
        }

        const float buttons = ImGui::GetStyle().ItemSpacing.x * 2 + ImGui::GetFrameHeight() * 2;
        const float fieldWidth = ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) -
                                 ImGui::GetStyle().WindowPadding.x;

        for (auto it = captureSettings.passes.begin(); it != captureSettings.passes.end();)
        {
            auto i = std::distance(captureSettings.passes.begin(), it);
            ImGui::PushID(std::format("##pass{}", i).c_str());

            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 0.1f);
            ImGui::AlignTextToFramePadding();
            ImGui::Text(ICON_FA_LAYER_GROUP "  Stream %d", static_cast<int>(i + 1));

            // its stream, by name
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
            ImGui::SetNextItemWidth(fieldWidth - buttons);
            const auto name = GetPassName(*it);
            if (ImGui::BeginCombo("##passStreamCombo", name.c_str()))
            {
                for (const auto& preset : PASS_PRESETS)
                {
                    if (!offered(preset))
                        continue;
                    const bool isSelected = it->type == preset.type && it->elements == preset.elements;
                    if (ImGui::Selectable(preset.name, isSelected))
                    {
                        it->type = preset.type;
                        it->elements = preset.elements;
                        it->useReshade = preset.type == PassType::Default;
                    }
                    ImGui::SetItemTooltip("%s", preset.description);
                    if (isSelected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }

            // its eye: shows it in the game view (another's then off), again to stop; its bin deletes it, whether one
            // is looked at or not
            const bool shown = displayPassIndex.has_value() && displayPassIndex.value() == i;
            ImGui::SameLine();
            if (ImGui::Button(shown ? ICON_FA_EYE_SLASH : ICON_FA_EYE, ImVec2(ImGui::GetFrameHeight(), 0)))
            {
                if (shown)
                    ResetPassPreview();
                else
                {
                    displayPassIndex = static_cast<std::int32_t>(i);
                    Components::Rendering::SetVisiblePass(*it);
                }
            }
            else if (shown)
            {
                Components::Rendering::SetVisiblePass(*it);
            }
            ImGui::SetItemTooltip(shown ? "Stop previewing this stream" : "Preview this stream in the game view");

            ImGui::SameLine();
            if (ImGui::Button(ICON_FA_TRASH_CAN, ImVec2(ImGui::GetFrameHeight(), 0)))
            {
                // (the one looked at goes off with it; one after it is looked at where it moved to)
                if (shown)
                    ResetPassPreview();
                else if (displayPassIndex.has_value() && displayPassIndex.value() > i)
                    displayPassIndex = displayPassIndex.value() - 1;
                captureSettings.passes.erase(it);
                ImGui::PopID();
                break;
            }
            ImGui::SetItemTooltip("Remove this stream");

            // (a Green screen's: what stays over the green, each on or off)
            if ((it->type == PassType::Default || it->type == PassType::Matte || it->type == PassType::LumaMatte) &&
                it->elements == VisibleElements::OnlyPlayers && greenKeeps)
            {
                ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                ImGui::Checkbox("Players##keepPlayers", &it->keepPlayers);
                ImGui::SetItemTooltip("The demo's players stay over the green");
                ImGui::SameLine();
                ImGui::Checkbox("Actors##keepActors", &it->keepActors);
                ImGui::SetItemTooltip("The actors you added stay over the green");
                ImGui::SameLine();
                ImGui::Checkbox("Props##keepProps", &it->keepProps);
                ImGui::SetItemTooltip("The props you added stay over the green");
                ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                ImGui::Checkbox("Guns##keepGuns", &it->keepGuns);
                ImGui::SetItemTooltip("The guns the players and actors hold, and the first person gun, stay over the green");
                ImGui::SameLine();
                ImGui::Checkbox("World##keepWorld", &it->keepWorld);
                ImGui::SetItemTooltip(it->type == PassType::Matte ? "The map is white too (only the sky is black)"
                                                                  : "The map stays too (the green only where the sky is)");
                ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                ImGui::Checkbox("Effects##keepEffects", &it->keepEffects);
                ImGui::SetItemTooltip(it->type == PassType::Matte
                                          ? "The particle emitters are white too, hidden by what is kept in front of them"
                                          : "The particle emitters stay over the green, hidden by what is kept in front "
                                            "of them (the map's too when World is on)");
                if (it->type == PassType::Default)
                {
                    ImGui::SameLine();
                    ImGui::ColorEdit3("Color##keyColor", glm::value_ptr(it->keyColor),
                                      ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
                    ImGui::SetItemTooltip("The screen's color: green, or any other to key against (blue, black, ...)");
                }
            }

            // (the effects alone: the screen's colour, and what is in them)
            if (it->type == PassType::Effects)
            {
                ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                ImGui::ColorEdit3("Color##effectsKeyColor", glm::value_ptr(it->keyColor),
                                  ImGuiColorEditFlags_NoInputs);
                ImGui::SetItemTooltip("The screen's color: green, or any other to key against (blue, black, ...)");
            }
            if (it->type == PassType::Effects || it->type == PassType::EffectsMatte)
            {
                ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                ImGui::TextDisabled("The particle emitters, hidden by the map and players in front of them");
            }

            // (a Wireframe's: its lines' colour and what is behind them)
            if (it->type == PassType::Wireframe)
            {
                ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                ImGui::BeginDisabled(!d3d11);
                ImGui::ColorEdit3("Lines##wireColor", glm::value_ptr(it->wireColor), ImGuiColorEditFlags_NoInputs);
                ImGui::SetItemTooltip("The color of the lines");
                ImGui::SameLine();
                ImGui::ColorEdit3("Back##wireBackground", glm::value_ptr(it->wireBackground),
                                  ImGuiColorEditFlags_NoInputs);
                ImGui::SetItemTooltip("The color behind the lines: black lines on white for a drawing's look");
                ImGui::EndDisabled();
                // (what its lines show: the rest is left out, for another stream of it to be combined with in your
                // editor, such as the map's lines under a Full frame's players)
                ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                ImGui::BeginDisabled(!greenKeeps);
                ImGui::Checkbox("Map##wireWorld", &it->wireWorld);
                ImGui::SetItemTooltip("The map's lines");
                ImGui::SameLine();
                ImGui::Checkbox("Players##wirePlayers", &it->wirePlayers);
                ImGui::SetItemTooltip("The demo's players' lines");
                ImGui::SameLine();
                ImGui::Checkbox("Actors##wireActors", &it->wireActors);
                ImGui::SetItemTooltip("The actors you added: their lines");
                ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                ImGui::Checkbox("Props##wireProps", &it->wireProps);
                ImGui::SetItemTooltip("The props you added: their lines");
                ImGui::SameLine();
                ImGui::Checkbox("Guns##wireGuns", &it->wireGuns);
                ImGui::SetItemTooltip("The guns the players and actors hold, and the first person gun: their lines");
                ImGui::EndDisabled();
                if (greenKeeps && !it->WireShowsAll())
                {
                    ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                    ImGui::TextDisabled("What is left out isn't drawn: add another stream for it");
                }
            }

            // (a D3D11 game's Depth: how far is black, under the stream itself)
            if (d3d11 && it->type == PassType::Depth)
            {
                ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                ImGui::SetNextItemWidth(fieldWidth - buttons);
                ImGui::DragFloat("##captureDepthDistance", &captureSettings.depthDistance, 10.0f, 50.0f, 100000.0f,
                                 "Fades out at %.0f units");
                ImGui::SetItemTooltip("How far away the depth reaches black: drag, or double-click to type");
            }

            if (Renderer::IsReshadePresent())
            {
                if (it->type == PassType::Default)
                {
                    ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                    ImGui::Checkbox("ReShade", &it->useReshade);
                    ImGui::SetItemTooltip("This stream with ReShade's effects, or without them (ReShade's effects "
                                          "must be on)");
                }
                else
                {
                    it->useReshade = false;
                }
            }

            ImGui::Dummy(ImVec2(0, 3));

            ImGui::PopID();
            it++;
        }

        // a stream to add, picked from the list (one already there isn't offered twice)
        ImGui::Dummy(ImVec2(0, 3));
        if (ImGui::Button(ICON_FA_PLUS " Add stream"))
            ImGui::OpenPopup("##addStream");
        if (ImGui::BeginPopup("##addStream"))
        {
            for (const auto& preset : PASS_PRESETS)
            {
                if (!offered(preset))
                    continue;
                // (a Wireframe can be added again, for another part of the scene)
                const bool there = preset.type != PassType::Wireframe &&
                                   std::ranges::any_of(captureSettings.passes, [&](const PassData& pass) {
                                       return pass.type == preset.type && pass.elements == preset.elements;
                                   });
                ImGui::BeginDisabled(there);
                if (ImGui::Selectable(preset.name))
                    captureSettings.passes.push_back({preset.type, preset.elements, nullptr, preset.type == PassType::Default});
                ImGui::EndDisabled();
                ImGui::SameLine(ImGui::GetFontSize() * 7.5f);
                ImGui::TextDisabled("%s", there ? "already added" : preset.description);
            }
            ImGui::EndPopup();
        }

        ImGui::Unindent();
    }

    // Motion blur (Features_Shutter): a camera's shutter speed, the frames rendered for each one recorded, and the
    // estimate in the editor while the film plays
    void CaptureMenu::DrawShutter(Components::CaptureSettings& captureSettings)
    {
        using namespace Components;
        if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_Shutter))
            return;
        auto& shutter = captureSettings.shutter;
        auto& captureManager = CaptureManager::Get();
        const auto fieldWidth =
            ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) - ImGui::GetStyle().WindowPadding.x;
        const auto row = [&](const char* label) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", label);
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
            ImGui::SetNextItemWidth(fieldWidth);
        };

        ImGui::Dummy(ImVec2(0, 10));
        row("Motion Blur");
        ImGui::Checkbox("##shutterEnabled", &shutter.enabled);
        ImGui::SetItemTooltip("Blurs what moves as a camera's shutter would: each recorded frame blends several the "
                              "game renders while the shutter is open");
        if (!shutter.enabled)
            return;

        // the shutter speeds, as a camera shows them, with the 180 degree rule's (half a frame) named
        constexpr std::array SPEEDS = {1000, 500, 250, 125, 100, 60, 50, 30, 25, 15, 8, 4, 2};
        const auto name = [&](float seconds) {
            const auto denominator = static_cast<int>(std::lround(1.0f / seconds));
            const bool halfFrame = captureSettings.framerate > 0 && denominator == captureSettings.framerate * 2;
            return std::format("1/{} s{}", denominator, halfFrame ? "  (180\xC2\xB0)" : "");
        };
        row("Shutter Speed");
        if (ImGui::BeginCombo("##shutterSpeed", name(shutter.seconds).c_str()))
        {
            for (const auto speed : SPEEDS)
            {
                const float seconds = 1.0f / static_cast<float>(speed);
                if (ImGui::Selectable(name(seconds).c_str(), std::abs(shutter.seconds - seconds) < 0.00001f))
                    shutter.seconds = seconds;
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Slower (1/30, 1/8...) smears more. Longer than a frame, the frames before it blend in "
                              "too, up to %d frames' time.",
                              MAX_SHUTTER_FRAMES);

        row("Samples");
        ImGui::SliderInt("##shutterSamples", &shutter.samples, 2, 64, "%d", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("Frames rendered for each one recorded: more is smoother and records slower");

        row("Preview");
        ImGui::Checkbox("##shutterPreview", &shutter.preview);
        ImGui::SetItemTooltip("An estimate in the editor while the film plays (the recording renders it properly)");

        const auto plan = captureManager.GetShutterPlan();
        const auto frameTime = 1000 / std::max(captureSettings.framerate, 1);
        ImGui::TextDisabled("Renders %d frames for each one recorded%s", plan.count,
                            plan.count < shutter.samples ? " (the shutter's time in milliseconds allows no more)" : "");
        if (shutter.seconds * 1000.0f > static_cast<float>(frameTime * MAX_SHUTTER_FRAMES))
            ImGui::TextDisabled("(at most %d frames' time at this framerate)", MAX_SHUTTER_FRAMES);
        if (captureManager.MultiPassEnabled())
            ImGui::TextDisabled("(not with multi-pass streams)");
    }

    namespace
    {
        void DrawActorCueExport(const Components::CaptureSettings& capture)
        {
            const bool ready = !Components::Actors::IsSceneLoadPending() && capture.startTick < capture.endTick;
            ImGui::BeginDisabled(!ready);
            if (ImGui::Button("Export actor cues..."))
            {
                const auto path = PathUtils::OpenFileDialog(true, OFN_EXPLORER | OFN_PATHMUSTEXIST |
                    OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR, "Actor cues (*.json)\0*.json\0", "json",
                    PreferencesConfiguration::Get().captureOutputDirectory);
                if (path)
                {
                    try
                    {
                        const auto spans = Components::Playback::GetFrozenSpans();
                        const auto sheet = Components::ActorCueSheet::Build(Mod::GetGameInterface()->GetDemoInfo().name,
                            Components::Actors::GetActors(), *spans, capture.startTick, capture.endTick);
                        Components::ActorCueSheet::Write(*path, sheet);
                        Toasts::Show(std::format("Exported {} actor cues", sheet.at("cues").size()));
                    }
                    catch (const std::exception& error)
                    {
                        LOG_ERROR("Actor cue sheet export failed: {}", error.what());
                        Toasts::Show(std::string("Cue sheet export failed: ") + error.what());
                    }
                }
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Save authored actor events in this B/N range for sound and FX editing. "
                                  "Includes individual shots and their Iris timeline times.");
        }

        struct SavedTakePanel
        {
            std::filesystem::path file;
            std::optional<Components::TakeRecipe> take;
            std::size_t stream = 0;
            std::string error;
            std::string checkedFilm;
            std::optional<bool> sameFilm;
            std::optional<bool> sceneChanged;

            void CheckScene(const Types::DemoInfo& demo)
            {
                checkedFilm = demo.path;
                sameFilm.reset();
                sceneChanged.reset();
                if (!take || demo.path.empty())
                    return;
                sameFilm = take->MatchesFilm(demo.path, demo.endTick);
                if (*sameFilm && !take->sceneRevision.empty())
                    sceneChanged = take->sceneRevision != Components::TakeRecipe::CurrentSceneRevision();
            }

            void Open(const std::filesystem::path& path, const Types::DemoInfo& demo)
            {
                file = path;
                take.reset();
                stream = 0;
                error.clear();
                take = Components::TakeRecipe::Read(file);
                CheckScene(demo);
            }
        };

        void DrawSavedTake(CaptureMenu& menu, Components::CaptureManager& manager, const Types::DemoInfo& demo)
        {
            using namespace Components;
            static SavedTakePanel panel;
            try
            {
                if (ImGui::Button("Open take..."))
                {
                    const auto directory = panel.file.empty() ? PreferencesConfiguration::Get().captureOutputDirectory
                                                               : panel.file.parent_path();
                    const auto path = PathUtils::OpenFileDialogWide(false, OFN_EXPLORER | OFN_FILEMUSTEXIST |
                        OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR, L"Iris take (*.iris-take.json)\0*.iris-take.json\0"
                        L"JSON (*.json)\0*.json\0", L"json", directory);
                    if (path)
                        panel.Open(*path, demo);
                }
                const auto latest = manager.GetLastTakeRecipe();
                if (!latest.empty())
                {
                    ImGui::SameLine();
                    if (ImGui::Button("Last take"))
                        panel.Open(latest, demo);
                }
                if (panel.take)
                {
                    const auto& take = *panel.take;
                    const auto& saved = take.settings;
                    const auto u8 = panel.file.filename().u8string();
                    ImGui::TextWrapped("%s", std::string(u8.begin(), u8.end()).c_str());
                    ImGui::TextWrapped("%s  |  %s camera", take.filmName.c_str(),
                                       CameraManager::Get().GetCameraModeLabel(take.camera).data());
                    ImGui::TextWrapped("%s to %s  |  %s  |  %d fps", Toasts::FormatTime(saved.startTick).c_str(),
                                       Toasts::FormatTime(saved.endTick).c_str(), saved.resolution.ToString().c_str(),
                                       saved.framerate);

                    const auto streamLabel = [&](std::size_t index)
                    {
                        return std::format("{}  {}", index + 1, take.StreamName(index));
                    };
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    if (ImGui::BeginCombo("##savedTakeStream", streamLabel(panel.stream).c_str()))
                    {
                        for (std::size_t i = 0; i < take.StreamCount(); ++i)
                        {
                            const bool selected = i == panel.stream;
                            if (ImGui::Selectable(streamLabel(i).c_str(), selected))
                                panel.stream = i;
                            if (selected)
                                ImGui::SetItemDefaultFocus();
                        }
                        ImGui::EndCombo();
                    }

                    if (ImGui::TreeNode("Compare Record settings"))
                    {
                        const auto& current = manager.GetCaptureSettings();
                        if (ImGui::BeginTable("##takeSettings", 3, ImGuiTableFlags_SizingStretchProp))
                        {
                            ImGui::TableSetupColumn("Setting");
                            ImGui::TableSetupColumn("Take");
                            ImGui::TableSetupColumn("Record tab");
                            ImGui::TableHeadersRow();
                            const auto row = [](const char* setting, const std::string& previous, const std::string& now) {
                                ImGui::TableNextRow();
                                ImGui::TableNextColumn();
                                ImGui::TextUnformatted(setting);
                                ImGui::TableNextColumn();
                                ImGui::TextWrapped("%s", previous.c_str());
                                ImGui::TableNextColumn();
                                ImGui::TextWrapped("%s", now.c_str());
                            };
                            const auto range = [](const CaptureSettings& s) {
                                // ("to", not an en dash: the editor loads only Latin-1's characters, so it would show as "?")
                                return std::format("{} to {} ms", s.startTick, s.endTick);
                            };
                            const auto format = [&](const CaptureSettings& s) {
                                return std::string(s.outputFormat == OutputFormat::Video && s.videoCodec
                                    ? manager.GetVideoCodecLabel(*s.videoCodec) : manager.GetOutputFormatLabel(s.outputFormat));
                            };
                            row("In / Out", range(saved), range(current));
                            row("Render at", take.actualRender.ToString(),
                                current.renderResolution.value_or(manager.GetGameResolution()).ToString());
                            row("Output size", saved.resolution.ToString(), current.resolution.ToString());
                            row("FPS", std::to_string(saved.framerate), std::to_string(current.framerate));
                            row("Format", format(saved), format(current));
                            if (!saved.passes.empty() && saved.passes[panel.stream].type == PassType::Depth)
                                row("Depth fade", std::format("{:.0f}", saved.depthDistance),
                                    std::format("{:.0f}", current.depthDistance));
                            ImGui::EndTable();
                        }
                        ImGui::TreePop();
                    }

                    if (ImGui::SmallButton("Check scene edits"))
                    {
                        panel.error.clear();
                        panel.CheckScene(demo);
                    }
                    const bool checked = panel.checkedFilm == demo.path;
                    if (checked && panel.sceneChanged)
                        ImGui::TextWrapped("%s", *panel.sceneChanged
                            ? "Authored actors or placed objects differed at the last check."
                            : "Authored actors and placed objects matched at the last check.");

                    auto reason = manager.GetTakeStreamBlockReason(take, panel.stream);
                    if (!reason && checked && panel.sameFilm == false)
                        reason = "Open the film used for this take, then check the scene again.";
                    if (reason)
                        ImGui::TextWrapped("%s", reason->c_str());
                    ImGui::BeginDisabled(reason.has_value());
                    const bool record = ImGui::Button("Re-record selected stream", ImVec2(-FLT_MIN, 0));
                    ImGui::EndDisabled();
                    ImGui::SetItemTooltip("Apply the saved capture settings to the current scene and record this stream in a new take folder.");
                    if (record)
                    {
                        panel.error.clear();
                        if (menu.GetDisplayPassIndex())
                            menu.ResetPassPreview();
                        manager.StartTakeStream(take, panel.stream);
                    }
                }
                else if (panel.error.empty())
                    ImGui::TextWrapped("Open the .iris-take.json saved with a recording to re-record one stream.");
            }
            catch (const std::exception& e)
            {
                panel.error = e.what();
                LOG_ERROR("Re-record stream: {}", panel.error);
            }
            if (!panel.error.empty())
                ImGui::TextWrapped("%s", panel.error.c_str());
        }

        struct ShotRangePanel
        {
            std::filesystem::path file;
            std::vector<Components::ShotRanges::Range> ranges;
            std::optional<Components::ShotRanges::Range> selected;
            char name[Components::ShotRanges::MaxNameBytes + 1]{};
            std::string error;

            void Select(const Components::ShotRanges::Range* range)
            {
                selected = range ? std::optional(*range) : std::nullopt;
                std::snprintf(name, sizeof(name), "%s", range ? range->name.c_str() : "");
            }

            void Load(std::filesystem::path path)
            {
                file = std::move(path);
                Select(nullptr);
                ranges.clear();
                error.clear();
                if (file.empty())
                    return;
                try
                {
                    ranges = Components::ShotRanges::Read(file);
                }
                catch (const std::exception& e)
                {
                    error = e.what();
                }
            }

            void Save(const Components::ShotRanges::Range* original, const Components::ShotRanges::Range* replacement)
            {
                try
                {
                    ranges = Components::ShotRanges::Change(file, original, replacement);
                    Select(replacement);
                    error.clear();
                }
                catch (const std::exception& e)
                {
                    error = e.what();
                }
            }
        };

        void DrawShotRanges(Components::CaptureSettings& capture, const Types::DemoInfo& demo)
        {
            using namespace Components::ShotRanges;
            static ShotRangePanel panel;
            const auto file = PathFor(demo.path);
            if (file != panel.file)
                panel.Load(file);
            if (file.empty())
            {
                ImGui::TextWrapped("Saved ranges become available when Iris locates this film on disk.");
                return;
            }

            if (ImGui::BeginCombo("##savedShot", panel.selected ? panel.selected->name.c_str() : "Select a saved range"))
            {
                if (panel.ranges.empty())
                    ImGui::TextDisabled("No saved ranges");
                for (std::size_t i = 0; i < panel.ranges.size(); ++i)
                {
                    const auto& range = panel.ranges[i];
                    ImGui::PushID(static_cast<int>(i));
                    const auto pos = ImGui::GetCursorScreenPos();
                    if (ImGui::Selectable("##shot", panel.selected && panel.selected->name == range.name))
                        panel.Select(&range);
                    ImGui::GetWindowDrawList()->AddText(pos, ImGui::GetColorU32(ImGuiCol_Text), range.name.c_str());
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            if (ImGui::Button("Reload##shots"))
                panel.Load(file);
            ImGui::SetItemTooltip("Reload the shot ranges stored beside this film.");

            const auto timelineEnd = Components::Playback::GetTimelineEnd();
            if (panel.selected)
            {
                const auto& shot = *panel.selected;
                ImGui::Text("%s - %s", Toasts::FormatTime(shot.first).c_str(), Toasts::FormatTime(shot.last).c_str());
                ImGui::BeginDisabled(shot.last > timelineEnd);
                if (ImGui::Button("Use range"))
                    ApplySavedCaptureRange(shot.first, shot.last, shot.name);
                ImGui::EndDisabled();
                if (shot.last > timelineEnd)
                    ImGui::TextWrapped("This range extends past the current timeline.");
            }

            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##shotName", "Shot name", panel.name, sizeof(panel.name));
            const Range current{panel.name, capture.startTick, capture.endTick};
            const bool validBounds = current.first < current.last && current.last <= timelineEnd;
            const bool validName = ValidName(current.name);
            ImGui::BeginDisabled(!validName || !validBounds);
            if (ImGui::Button("Save new range"))
                panel.Save(nullptr, &current);
            ImGui::SetItemTooltip("Save the current In and Out (B and N) for this film.");
            ImGui::EndDisabled();

            if (panel.selected)
            {
                auto selected = *panel.selected;
                ImGui::BeginDisabled(!validBounds ||
                                     (selected.first == current.first && selected.last == current.last));
                if (ImGui::Button("Update In/Out"))
                {
                    const Range updated{selected.name, current.first, current.last};
                    panel.Save(&selected, &updated);
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(!validName || selected.name == current.name);
                if (ImGui::Button("Rename##shot"))
                {
                    const Range renamed{current.name, selected.first, selected.last};
                    panel.Save(&selected, &renamed);
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (ImGui::Button("Delete##shot"))
                    ImGui::OpenPopup("Delete saved range");
                if (ImGui::BeginPopup("Delete saved range"))
                {
                    ImGui::TextWrapped("Delete %s?", selected.name.c_str());
                    if (ImGui::Button("Delete range"))
                    {
                        panel.Save(&selected, nullptr);
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Cancel"))
                        ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                }
            }
            if (!panel.error.empty())
                ImGui::TextWrapped("%s", panel.error.c_str());
        }
    }  // namespace

    void CaptureMenu::DrawSettings(Components::CaptureSettings& captureSettings)
    {
        using namespace Components;

        auto& captureManager = CaptureManager::Get();

        auto halfWidth = ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) - ImGui::GetStyle().WindowPadding.x;
        halfWidth /= 2;
        halfWidth -= ImGui::GetStyle().ItemSpacing.x / 2;
        auto endTick = Components::Playback::GetTimelineEnd();

        ImGui::AlignTextToFramePadding();
        if (Mod::GetGameInterface()->GetGame() == Types::Game::T6)
        {
            if (captureSettings.outputFormat != OutputFormat::T6Recording)
            {
                ImGui::Checkbox("Also save T6GR camera data with footage", &captureSettings.saveCameraRecording);
                ImGui::SetItemTooltip(
                    "Adds a camera/optional character T6GR sidecar to video or image capture. This is separate from the full "
                    "animated-scene and map export in T6GR to Blender below.");
            }
            if (captureSettings.saveCameraRecording || captureSettings.outputFormat == OutputFormat::T6Recording)
                ImGui::Checkbox("Include imported skinned characters", &captureSettings.recordImportedCharacters);
            const auto result = captureManager.GetT6RecordingResult();
            if (!result.empty())
                ImGui::TextWrapped("Last T6GR result: %s", result.c_str());
        }
        ImGui::Text("Timeframe");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
        ImGui::SetNextItemWidth(halfWidth);
        ImGui::DragInt("##startTickInput", (int32_t*)&captureSettings.startTick, 10, 0, captureSettings.endTick);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(halfWidth);
        ImGui::DragInt("##endTickInput", (int32_t*)&captureSettings.endTick, 10, captureSettings.startTick, endTick);

        ImGui::AlignTextToFramePadding();
        ImGui::Text("Output Format");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
        ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) -
                                ImGui::GetStyle().WindowPadding.x);
        if (ImGui::BeginCombo("##captureMenuOutputFormatCombo",
                              captureManager.GetOutputFormatLabel(captureSettings.outputFormat).data()))
        {
            for (auto outputFormat = 0; outputFormat < (int)OutputFormat::Count; outputFormat++)
            {
                // (EXR images are written by the editor itself, from a D3D11 game's frames)
                if ((OutputFormat)outputFormat == OutputFormat::ExrSequence &&
                    Renderer::GetApi() != Types::GraphicsApi::D3D11)
                    continue;
                if (static_cast<OutputFormat>(outputFormat) == OutputFormat::T6Recording &&
                    Mod::GetGameInterface()->GetGame() != Types::Game::T6) continue;
                bool isSelected = captureSettings.outputFormat == (OutputFormat)outputFormat;
                if (ImGui::Selectable(captureManager.GetOutputFormatLabel((OutputFormat)outputFormat).data(),
                        captureSettings.outputFormat == (OutputFormat)outputFormat))
                {
                    captureSettings.outputFormat = (OutputFormat)outputFormat;
                }

                if (isSelected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        if (captureSettings.outputFormat == OutputFormat::T6Recording)
            ImGui::SetItemTooltip("Camera and optional imported character tracks only. Use T6GR to Blender below for the "
                                  "full scene, map, actors, props and effects.");

        if (captureSettings.outputFormat == OutputFormat::ExrSequence)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Precision");
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
            ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) -
                                    ImGui::GetStyle().WindowPadding.x);
            const char* precision = captureSettings.exrFloat32 ? "32 bit float (128 bit RGBA)"
                                                               : "16 bit half (64 bit RGBA)";
            if (ImGui::BeginCombo("##captureMenuExrPrecisionCombo", precision))
            {
                if (ImGui::Selectable("16 bit half (64 bit RGBA)", !captureSettings.exrFloat32))
                    captureSettings.exrFloat32 = false;
                ImGui::SetItemTooltip("Half float red, green, blue and alpha: 64 bits a pixel, smaller files, what "
                                      "most compositing uses");
                if (ImGui::Selectable("32 bit float (128 bit RGBA)", captureSettings.exrFloat32))
                    captureSettings.exrFloat32 = true;
                ImGui::SetItemTooltip("Full float channels: 128 bits a pixel, twice the size. The game draws 8 bits a "
                                      "channel, so it adds no detail, only room to grade without banding");
                ImGui::EndCombo();
            }
            ImGui::TextDisabled("One file per stream and frame, with alpha. Colour is made linear. Depth and Normals "
                                "are always full 32 bit float, whatever the precision. Depth has a Z channel");
        }

        // a take for the After Effects tools of HLAE: its own folder, and the camera as a .cam file
        {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("HLAE take");
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
            ImGui::Checkbox("##captureMenuHlaeTake", &captureSettings.hlaeTake);
            ImGui::SetItemTooltip("Records into a folder of its own (take0000, take0001, ...) with the camera of every "
                                  "frame as camera.cam, for hlae-ae-tool and the relighting tool in After Effects. "
                                  "EXR streams get a folder each, like 6depthEXR (the number is the stream's place "
                                  "in the list)");
        }

        if (captureSettings.outputFormat == OutputFormat::Video)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Video Codec");
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
            ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) -
                                                    ImGui::GetStyle().WindowPadding.x);
            if (ImGui::BeginCombo("##captureMenuVideoCodecCombo",
                                    captureManager.GetVideoCodecLabel(captureSettings.videoCodec.value())
                                        .data()))
            {
                for (auto videoCodec = 0; videoCodec < (int)VideoCodec::Count; videoCodec++)
                {
                    bool isSelected = captureSettings.videoCodec == (VideoCodec)videoCodec;
                    if (ImGui::Selectable(captureManager.GetVideoCodecLabel((VideoCodec)videoCodec).data(),
                            captureSettings.videoCodec == (VideoCodec)videoCodec))
                    {
                        captureSettings.videoCodec = (VideoCodec)videoCodec;
                    }

                    if (isSelected)
                    {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
        }
        
        // rendering larger than the window gives a sharper capture, which an output below it supersamples
        if (const auto renderResolutions = captureManager.GetRenderResolutions(); !renderResolutions.empty())
        {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Render at");
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
            ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) -
                                    ImGui::GetStyle().WindowPadding.x);
            const auto windowLabel =
                std::format("Window ({})", captureManager.GetGameResolution().ToString());
            // (a size named with its shape: 16:9, 21:9 wide (and cinema's 2.39:1 scope), upright...)
            const auto describe = [](const Components::Resolution& resolution) {
                const auto ratio = static_cast<float>(resolution.width) / static_cast<float>(std::max(resolution.height, 1));
                const char* shape = std::abs(ratio - 16.0f / 9.0f) < 0.02f    ? "16:9"
                                    : ratio > 2.3f && ratio < 2.45f           ? "21:9 wide"
                                    : std::abs(ratio - 1.896f) < 0.01f        ? "1.9:1 cinema"
                                    : std::abs(ratio - 9.0f / 16.0f) < 0.02f  ? "9:16 upright"
                                    : std::abs(ratio - 4.0f / 3.0f) < 0.02f   ? "4:3"
                                                                               : "";
                const auto name = resolution.height == 2160 || resolution.width == 4096 || resolution.width == 3840
                                      ? " 4K"
                                  : resolution.width == 2048 || resolution.height == 1440 ? " 2K"
                                                                                          : "";
                return *shape ? std::format("{}  ({}{})", resolution.ToString(), shape, name)
                              : std::format("{}{}", resolution.ToString(), name);
            };
            const auto currentLabel = captureSettings.renderResolution ? describe(*captureSettings.renderResolution)
                                                                       : windowLabel;
            if (ImGui::BeginCombo("##captureMenuRenderResolutionCombo", currentLabel.c_str(),
                                  ImGuiComboFlags_HeightLarge))
            {
                if (ImGui::Selectable(windowLabel.c_str(), !captureSettings.renderResolution.has_value()))
                {
                    captureSettings.renderResolution.reset();
                    if (!captureSettings.customOutputSize)
                        captureSettings.resolution = captureManager.GetGameResolution();
                }
                for (const auto& resolution : renderResolutions)
                {
                    if (ImGui::Selectable(describe(resolution).c_str(), captureSettings.renderResolution == resolution))
                    {
                        captureSettings.renderResolution = resolution;
                        if (!captureSettings.customOutputSize)
                            captureSettings.resolution = resolution;
                    }
                }
                // any other size, typed in
                ImGui::SeparatorText("Custom");
                static int custom[2] = {3840, 1634};
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
                ImGui::InputInt2("##captureMenuCustomRender", custom);
                custom[0] = std::clamp(custom[0] & ~1, 320, 8192);
                custom[1] = std::clamp(custom[1] & ~1, 240, 8192);
                ImGui::SameLine();
                if (ImGui::Button("Use##captureMenuCustomRenderUse"))
                {
                    captureSettings.renderResolution = Components::Resolution{custom[0], custom[1]};
                    captureSettings.resolution = *captureSettings.renderResolution;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SetItemTooltip("Width and height (even numbers, up to 8192)");
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip(
                "The game switches to this size while it captures, whatever your screen's size or shape (it's\n"
                "rendered at it, and the window shows it scaled down). The output below is set to it; pick a\n"
                "smaller one to supersample it.");
        }

        ImGui::AlignTextToFramePadding();
        ImGui::Text("Resolution");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
        ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) -
                                ImGui::GetStyle().WindowPadding.x);
        const auto customDimension = [](int size) { return std::clamp(size, 16, 8192) & ~1; };
        const auto outputSizeLabel = captureSettings.customOutputSize
                                         ? std::format("Custom ({})", captureSettings.resolution.ToString())
                                         : captureSettings.resolution.ToString();
        if (ImGui::BeginCombo("##captureMenuResolutionCombo", outputSizeLabel.c_str()))
        {
            for (auto resolution : captureManager.GetSupportedResolutions())
            {
                const bool isSelected = !captureSettings.customOutputSize && captureSettings.resolution == resolution;
                if (ImGui::Selectable(resolution.ToString().c_str(), isSelected))
                {
                    captureSettings.customOutputSize = false;
                    captureSettings.resolution = resolution;
                }

                if (isSelected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            if (ImGui::Selectable("Custom...", captureSettings.customOutputSize))
            {
                captureSettings.customOutputSize = true;
                auto& [width, height] = captureSettings.resolution;
                width = customDimension(width);
                height = customDimension(height);
            }
            ImGui::EndCombo();
        }
        if (captureSettings.customOutputSize)
        {
            int size[] = {captureSettings.resolution.width, captureSettings.resolution.height};
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragInt2("##customOutputSize", size, 2.0f, 16, 8192, "%d px", ImGuiSliderFlags_AlwaysClamp))
                captureSettings.resolution = {customDimension(size[0]), customDimension(size[1])};
            ImGui::SetItemTooltip("Sets output width and height. Fits the game image without stretching.");
        }

        ImGui::AlignTextToFramePadding();
        ImGui::Text("Framerate");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
        ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) -
                                ImGui::GetStyle().WindowPadding.x);
        if (ImGui::BeginCombo("##captureMenuFramerateCombo", std::to_string(captureSettings.framerate).c_str()))
        {
            for (auto framerate : captureManager.GetSupportedFramerates())
            {
                bool isSelected = captureSettings.framerate == framerate;
                if (ImGui::Selectable(std::to_string(framerate).c_str(),
                                      captureSettings.framerate == framerate))
                {
                    captureSettings.framerate = framerate;
                }

                if (isSelected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }

        DrawShutter(captureSettings);

        ImGui::Dummy(ImVec2(0, 10));

        ImGui::AlignTextToFramePadding();
        ImGui::Text("Record");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
        ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) -
                                ImGui::GetStyle().WindowPadding.x);

        ImGui::BeginDisabled(displayPassIndex.has_value());
        static MenuMode menuMode;
        const auto modeName = [](MenuMode mode) { return mode == MenuMode::SinglePass ? "One video" : "Multi-pass streams"; };
        if (ImGui::BeginCombo("##captureMenuModeCombo", modeName(menuMode)))
        {
            for (const auto mode : {MenuMode::SinglePass, MenuMode::MultiPass})
            {
                // (streams start with the full frame and the green screen, the usual pair)
                if (ImGui::Selectable(modeName(mode), menuMode == mode) && std::exchange(menuMode, mode) != mode &&
                    mode == MenuMode::MultiPass && captureSettings.passes.empty())
                {
                    captureSettings.passes.push_back({PassType::Default, VisibleElements::Everything});
                    captureSettings.passes.push_back({PassType::Default, VisibleElements::OnlyPlayers});
                }
            }

            ImGui::EndCombo();
        }
        ImGui::EndDisabled();

        if (menuMode == MenuMode::MultiPass)
        {
            DrawStreamsSection(captureSettings);
        }
        else
        {
            captureSettings.passes.clear();
        }
    }

    void CaptureMenu::Render()
    {
        using namespace Components;

        ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar;
        // stays behind the tool windows (Preferences, Player Loadouts...) when clicked
        flags |= ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (ImGui::Begin("Capture", NULL, flags))
        {
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
            {
                UI::DrawInaccessibleTabWarning();
                ImGui::End();
                return;
            }

            auto& captureManager = CaptureManager::Get();
            auto& captureSettings = captureManager.GetCaptureSettings();

            ImGui::BeginDisabled(captureManager.IsCapturing() || captureManager.IsRestarting());

            if (!captureManager.IsRerendering() && ImGuiEx::Keyframeable::PanelSection(ICON_FA_VIDEO "  Footage / image capture", "capture"))
                DrawSettings(captureSettings);

            if (!captureManager.IsRerendering() && SceneExport::Get().Supported() &&
                ImGuiEx::Keyframeable::PanelSection(ICON_FA_CUBE "  T6GR export", "t6grExport"))
            {
                auto& settings = captureSettings.sceneExport;
                auto& build = captureSettings.blenderBuild;
                build.Load();
                const auto mapId = Mod::GetGameInterface()->GetDvarText("mapname").value_or("");
                const bool ready = build.Ready(mapId);
                const bool validRange = captureSettings.startTick < captureSettings.endTick;
                const auto field = [](const char* label) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(label);
                    ImGui::SameLine();
                    ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                    ImGui::SetNextItemWidth(-FLT_MIN);
                };
                static int source = 0;
                field("Source");
                ImGui::Combo("##t6grSource", &source, "Current capture range\0Existing T6GR file\0");
                const bool existingTake = source == 1;

                if (!existingTake)
                {
                    const auto count = std::ranges::count(settings.objects, true);
                    const auto selected = count == static_cast<decltype(count)>(settings.objects.size())
                                              ? std::string("All objects")
                                              : std::format("{} of {} selected", count, settings.objects.size());
                    field("Objects");
                    if (ImGui::BeginCombo("##t6grObjects", selected.c_str()))
                    {
                        for (std::size_t i = 0; i < settings.objects.size(); ++i)
                            ImGui::Checkbox(SceneObjectLabels[i], &settings.objects[i]);
                        ImGui::EndCombo();
                    }
                    ImGui::SetItemTooltip("The active camera and BO2 map are included automatically.");
                }

                int renderer = build.octane ? 1 : 0;
                field("Renderer");
                if (ImGui::Combo("##t6grRenderer", &renderer, "Cycles\0Octane\0"))
                {
                    build.octane = renderer == 1;
                    build.Save();
                }

                ImGui::BeginDisabled(!ready || (!existingTake && !validRange));
                if (ImGui::Button(existingTake ? "Build Blender scene..." : "Export Blender scene", ImVec2(-FLT_MIN, 0)))
                {
                    if (!existingTake)
                    {
                        settings.enabled = true;
                        settings.only = true;
                        build.requested = true;
                        captureManager.StartCapture();
                    }
                    else if (const auto take = PathUtils::OpenFileDialogWide(
                                 false, OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR,
                                 L"T6GR recording\0*.t6gr\0", L"t6gr"))
                    {
                        try
                        {
                            build.Launch(*take, mapId);
                        }
                        catch (const std::exception& error)
                        {
                            LOG_ERROR("Blender build: {}", error.what());
                            Toasts::Show("Could not start the Blender build.");
                        }
                    }
                }
                ImGui::SetItemTooltip("Builds an editable Blender scene with the active BO2 map and recorded animation.");
                ImGui::EndDisabled();

                if (!std::filesystem::is_regular_file(build.blender))
                    ImGui::TextDisabled("Choose Blender in Blender setup.");
                else if (!BlenderBuildSettings::ResolveMapZone(mapId))
                    ImGui::TextDisabled("The active map's BO2 zone was not found in this game install.");
                else if (!existingTake && !validRange)
                    ImGui::TextDisabled("Set a capture range first.");
                if (!std::filesystem::is_regular_file(BlenderBuildSettings::Script()) ||
                    !std::filesystem::is_regular_file(BlenderBuildSettings::RunnerScript()) ||
                    !std::filesystem::is_regular_file(BlenderBuildSettings::AssetExporter()))
                    ImGui::TextWrapped("The T6GR map-to-Blender build files are missing from the Iris installation.");

                if (!ready)
                    ImGui::SetNextItemOpen(true, ImGuiCond_Once);
                if (ImGui::TreeNode("Blender setup"))
                {
                    const auto file = [&build](const char* label, auto& path, const wchar_t* filter, const wchar_t* extension) {
                        if (ImGui::Button(label))
                            if (const auto picked = PathUtils::OpenFileDialogWide(
                                    false, OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR, filter, extension))
                            {
                                path = *picked;
                                build.Save();
                            }
                        if (!path.empty())
                        {
                            ImGui::SameLine();
                            ImGui::TextWrapped("%s", PathUtils::ToUtf8(path.filename()).c_str());
                            ImGui::SetItemTooltip("%s", PathUtils::ToUtf8(path).c_str());
                        }
                    };
                    file("Blender executable", build.blender, L"Blender\0blender.exe\0", L"exe");
                    ImGui::TreePop();
                }
                if (ImGui::TreeNode("Capture options"))
                {
                    ImGui::Checkbox("Players in camera frame only", &settings.playersInCameraOnly);
                    ImGui::Checkbox("Drawn FX sprites", &settings.drawnEffects);
                    ImGui::Separator();
                    ImGui::Checkbox("Include T6GR in Capture", &settings.enabled);
                    ImGui::SetItemTooltip("Adds T6GR scene data when you use the main Capture button below.");
                    ImGui::BeginDisabled(!settings.enabled);
                    ImGui::Checkbox("Scene data only (skip footage)", &settings.only);
                    ImGui::SetItemTooltip("Makes the main Capture button record T6GR scene data only.");
                    ImGui::EndDisabled();
                    ImGui::TreePop();
                }
                if (!build.statusFile.empty())
                {
                    std::ifstream status(build.statusFile);
                    if (std::string line; std::getline(status, line))
                        ImGui::TextWrapped("%s", line.c_str());
                    ImGui::SetItemTooltip("%s", PathUtils::ToUtf8(build.statusFile.parent_path()).c_str());
                }
            }

            if (Mod::GetGameInterface()->GetGame() == Types::Game::T6 &&
                ImGuiEx::Keyframeable::PanelSection(ICON_FA_BOOKMARK "  Saved ranges", "savedShotRanges"))
            {
                ImGui::BeginDisabled(captureManager.IsRestarting());
                DrawShotRanges(captureSettings, Mod::GetGameInterface()->GetDemoInfo());
                ImGui::EndDisabled();
            }

            if (Mod::GetGameInterface()->GetGame() == Types::Game::T6 &&
                ImGuiEx::Keyframeable::PanelSection(ICON_FA_LIST "  Actor cues", "actorCues"))
            {
                ImGui::BeginDisabled(captureManager.IsRestarting());
                DrawActorCueExport(captureSettings);
                ImGui::EndDisabled();
            }

            if (Mod::GetGameInterface()->GetGame() == Types::Game::T6 &&
                ImGuiEx::Keyframeable::PanelSection(ICON_FA_VIDEO "  Re-record a stream", "savedTakeStream"))
                DrawSavedTake(*this, captureManager, Mod::GetGameInterface()->GetDemoInfo());

            ImGui::EndDisabled();

            if (ImGuiEx::Keyframeable::PanelSection(ICON_FA_FOLDER_OPEN "  Output", "output"))
            {
                // the folder, then Browse at the rows' right edge
                const auto browseLabel = "Browse";
                const auto browseWidth =
                    ImGui::CalcTextSize(browseLabel).x + ImGui::GetStyle().FramePadding.x * 2.0f;
                const auto right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
                const auto& outputDirectory = PreferencesConfiguration::Get().captureOutputDirectory;
                ImGui::AlignTextToFramePadding();
                ImGui::PushTextWrapPos(right - browseWidth - ImGui::GetStyle().ItemSpacing.x);
                ImGui::TextWrapped("%s", outputDirectory.string().c_str());
                ImGui::PopTextWrapPos();
                ImGui::SameLine(right - browseWidth);
                ImGui::BeginDisabled(captureManager.IsCapturing() || captureManager.IsRestarting());
                if (ImGui::Button(browseLabel, ImVec2(browseWidth, 0)))
                {
                    auto folder = PathUtils::OpenFolderBrowseDialog();
                    if (folder.has_value())
                    {
                        LOG_INFO("Set recording output directory to: {}", folder.value().string());
                        PreferencesConfiguration::Get().captureOutputDirectory = folder.value();
                        Configuration::Get().Write(true);
                    }
                }
                ImGui::EndDisabled();

                // What the files are called: the name typed in place of "Pass 0" (or the passes' own), and below it what
                // that makes of the first file. Left empty they are named as they always were. Not shown for what has no
                // such files (a T6GR recording, an HLAE take's folders), nor while a stream is being re-recorded (by
                // its own name).
                if (!captureManager.IsRerendering() &&
                    !GetFirstCaptureFileName(captureSettings, captureSettings.fileName).empty())
                {
                    const char* tip =
                        "What the recorded files are called, in place of \"Pass 0\". A video is \"<name>.mov\"; with "
                        "several passes each file has its pass after the name (\"<name> - Pass 2 - Green screen.mov\"), "
                        "and an image sequence's frames are \"<name>_000001.png\" in the take's folder. A video that is "
                        "already there is never written over: (1), (2)... is added to the new one's name. Letters, "
                        "digits, spaces and _ - . ( ) [ ] + , = # @ ' only: what Windows and the command that writes the "
                        "file can take. Empty: named as before";
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted("Name");
                    ImGui::SetItemTooltip("%s", tip);
                    ImGui::SameLine();
                    ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    ImGui::BeginDisabled(captureManager.IsCapturing() || captureManager.IsRestarting());
                    char typed[Components::MAX_CAPTURE_FILE_NAME + 1];
                    std::snprintf(typed, sizeof(typed), "%s", captureSettings.fileName.c_str());
                    const auto automatic = GetFirstCaptureFileStem(captureSettings, {});
                    if (ImGui::InputTextWithHint("##captureFileName", automatic.c_str(), typed, sizeof(typed),
                                                 ImGuiInputTextFlags_CallbackCharFilter,
                                                 [](ImGuiInputTextCallbackData* data) -> int {
                                                     // (1 leaves the character out: what can't be in the name isn't typed)
                                                     return Components::IsCaptureFileNameCharacter(data->EventChar) ? 0 : 1;
                                                 }))
                        captureSettings.fileName = typed;
                    ImGui::EndDisabled();
                    ImGui::SetItemTooltip("%s", tip);

                    const auto first = GetFirstCaptureFileName(captureSettings, captureSettings.fileName);
                    const auto passes = captureSettings.passes.size();
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    if (passes > 1)
                        ImGui::TextWrapped("%s  (and %zu more, one for each pass)", first.c_str(), passes - 1);
                    else
                        ImGui::TextWrapped("%s", first.c_str());
                    ImGui::PopStyleColor();
                }
            }

            // The Low Poly look (a D3D11 game's): small blocky textures and simple models, in the view and in what
            // is recorded
            if (Renderer::GetApi() == Types::GraphicsApi::D3D11 &&
                ImGuiEx::Keyframeable::PanelSection(ICON_FA_CUBES "  Low Poly", "lowPoly"))
            {
                namespace DvarControls = Components::DvarControls;
                auto state = DvarControls::GetRetro();
                bool changed = false;
                const auto row = [&](const char* text, const char* tooltip) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(text);
                    ImGui::SetItemTooltip("%s", tooltip);
                    ImGui::SameLine();
                    ImGui::SetCursorPosX(ImGui::GetWindowWidth() * fieldLayoutPercentage);
                    ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1 - fieldLayoutPercentage) -
                                            ImGui::GetStyle().WindowPadding.x);
                };
                row("Low Poly Look", "Small blocky textures and simple models, as set below");
                changed |= ImGui::Checkbox("##lowPolyOn", &state.on);
                ImGui::BeginDisabled(!state.on);
                row("Blocky Textures", "The textures unfiltered: each of their pixels a square");
                changed |= ImGui::Checkbox("##lowPolyBlocky", &state.blockyTextures);
                ImGui::BeginDisabled(!state.blockyTextures);
                row("Texture Size", "How small the textures are: each step halves them. The same at any distance");
                const auto size = state.textureDetail == 0 ? std::string("full")
                                                           : std::format("1/{}", 1 << state.textureDetail);
                changed |= ImGui::SliderInt("##lowPolyDetail", &state.textureDetail, 0, 6, size.c_str(),
                                            ImGuiSliderFlags_AlwaysClamp);
                ImGui::EndDisabled();
                row("Simple Models", "How much sooner the models turn to their simpler ones (1: as the game does)");
                changed |= ImGui::SliderFloat("##lowPolyModels", &state.modelSimplicity, 1.0f, 8.0f, "%.1fx",
                                              ImGuiSliderFlags_AlwaysClamp);
                ImGui::EndDisabled();
                if (changed)
                    DvarControls::SetRetro(state);
            }

            ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y));
            auto label = captureManager.IsRestarting() ? ICON_FA_HOURGLASS " Switching"
                         : captureManager.IsCapturing() ? ICON_FA_STOP " Stop"
                                                        : ICON_FA_CIRCLE " Capture";
            ImGui::BeginDisabled(captureManager.IsRestarting());
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            const bool capturePressed =
                ImGui::Button(label, ImVec2(-FLT_MIN, ImGui::GetFontSize() * 2));
            ImGui::PopStyleColor();
            ImGui::EndDisabled();
            if (capturePressed)
            {
                if (captureManager.IsCapturing())
                    captureManager.StopCapture();
                else
                    captureManager.StartCapture();
            }

            if (captureSettings.outputFormat != Components::OutputFormat::T6Recording && !captureManager.IsFFmpegPresent())
            {
                ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y * 4));
                ImGui::PushStyleColor(ImGuiCol_Text, {249.0f / 255.0f, 22.0f / 255.0f, 22.0f / 255.0f, 1.0f});
                ImGui::PushFont(UIManager::Get().GetBoldFont());
                ImGui::TextWrapped("FFmpeg not found. Start from Iris Studio.");
                ImGui::PopFont();
                ImGui::PopStyleColor();
            }

            // a capture held back for the game's memory (StartCapture): why, and what to do
            if (const auto held = captureManager.GetMemoryWarning(); held && !captureManager.IsCapturing())
            {
                ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y * 2));
                ImGui::PushStyleColor(ImGuiCol_Text, {249.0f / 255.0f, 22.0f / 255.0f, 22.0f / 255.0f, 1.0f});
                ImGui::PushFont(UIManager::Get().GetBoldFont());
                ImGui::TextWrapped("Not enough memory for this render size");
                ImGui::PopFont();
                ImGui::PopStyleColor();
                ImGui::TextWrapped("%s", held->c_str());
            }

            if (captureManager.IsCapturing())
            {
                ImGui::Dummy(ImVec2(0, ImGui::GetStyle().ItemSpacing.y * 4));
                ImGui::PushFont(UIManager::Get().GetBoldFont());
                ImGui::Text("Progress");
                ImGui::PopFont();
                ImGui::Text("Captured %d frames", captureManager.GetCapturedFrameCount());

                auto totalFrames = (captureSettings.endTick - captureSettings.startTick) * (captureSettings.framerate / 1000.0f);
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImGui::GetColorU32(ImGuiCol_Button));

                if (CaptureManager::Get().MultiPassEnabled())
                {
                    ImGui::ProgressBar((float)(captureManager.GetCapturedFrameCount() / captureSettings.passes.size()) / totalFrames, ImVec2(-1, 0), "");
                }
                else
                {
                    ImGui::ProgressBar((float)captureManager.GetCapturedFrameCount() / totalFrames, ImVec2(-1, 0), "");
                }
                ImGui::PopStyleColor();

                // (the frames of all passes, as the bar above)
                const auto passes = CaptureManager::Get().MultiPassEnabled() ? captureSettings.passes.size() : 1;
                TaskbarProgress::SetProgressValue(static_cast<int>(captureManager.GetCapturedFrameCount() / passes),
                                                  static_cast<unsigned long long>(totalFrames));
                TaskbarProgress::SetProgressState(TBPF_NORMAL);
            }
            else
            {
                TaskbarProgress::SetProgressState(TBPF_NOPROGRESS);
            }
        }
        ImGui::End();
    }

    void CaptureMenu::Release()
    {
    }
}  // namespace IWXMVM::UI
