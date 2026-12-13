#include "StdInclude.hpp"
#include "CameraMenu.hpp"

#include "Mod.hpp"
#include "Components/Actors.hpp"
#include "Components/BoneCameraLogic.hpp"
#include "UI/UIManager.hpp"
#include "UI/ImGuiEx/ImGuiExtensions.hpp"
#include "Components/CameraManager.hpp"
#include "Components/CameraShake.hpp"
#include "Components/LensFlare.hpp"
#include "Components/OpticalFlaresPreset.hpp"
#include "Components/LensDirt.hpp"
#include "Components/Lens.hpp"
#include "Components/LensTypes.hpp"
#include "Utilities/PathUtils.hpp"
#include "Components/Tracking.hpp"
#include "UI/TrackTarget.hpp"
#include "Components/KeyframeManager.hpp"
#include "Components/CampathManager.hpp"
#include "UI/Components/GameView.hpp"
#include "Events.hpp"
#include "Components/KillFinder.hpp"
#include "Components/Playback.hpp"
#include "Components/UndoHistory.hpp"
#include "UI/Components/Timeline.hpp"
#include "UI/ImGuiEx/KeyframeableControls.hpp"
#include "UI/TimelineMath.hpp"
#include "UI/TimelineSelection.hpp"
#include "UI/Commands.hpp"
#include "UI/Toasts.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "Input.hpp"
#include "Events.hpp"
#include "Utilities/MathUtils.hpp"
#include "Resources.hpp"

namespace IWXMVM::UI
{
    float fov = 90;

    namespace
    {
        // the Lens Flare section: drawn this frame (its pin shows over the picture then), and a pick waited for
        int flareRowsShownAt = -100;
        bool pickingFlare = false;
        std::string flarePresetMessage;  // what loading an Optical Flares preset made of it
        TrackPicker flarePicker;  // the flare's Follow pick (a player, or a spot of the map)

        // The flare's pin over the game view while the section is open with the Pin source, and a pick there
        void DrawFlarePin()
        {
            auto settings = Components::LensFlare::GetSettings();
            const bool shown = ImGui::GetFrameCount() - flareRowsShownAt <= 2;
            if (!settings.enabled || settings.source != Components::LensFlare::Source::Tracked || !shown ||
                Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
            {
                pickingFlare = false;
                return;
            }
            const auto gameView = UIManager::Get().GetUIComponent<GameView>(Component::Component::GameView);
            const auto position = gameView->GetViewportPosition();
            const auto size = gameView->GetViewportSize();
            if (size.x <= 0 || size.y <= 0)
                return;
            auto* drawList = ImGui::GetWindowDrawList();
            if (pickingFlare)
            {
                if (ImGui::IsKeyPressed(ImGuiKey_Escape))
                {
                    pickingFlare = false;
                    return;
                }
                const auto mouse = ImGui::GetIO().MousePos;
                if (mouse.x >= position.x && mouse.y >= position.y && mouse.x < position.x + size.x &&
                    mouse.y < position.y + size.y && !gameView->IsMouseOverOverlay())
                {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_None);
                    const auto color = IM_COL32(255, 255, 255, 230);
                    drawList->AddLine(mouse - ImVec2(14, 0), mouse + ImVec2(15, 0), color, 1.5f);
                    drawList->AddLine(mouse - ImVec2(0, 14), mouse + ImVec2(0, 15), color, 1.5f);
                    drawList->AddText(mouse + ImVec2(12, 10), color, "click where the light is");
                    // the spot of the map clicked followed (DrawLensFlare takes the pick)
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    {
                        pickingFlare = false;
                        flarePicker.Begin(glm::vec2(std::clamp((mouse.x - position.x) / size.x, 0.0f, 1.0f),
                                                    std::clamp((mouse.y - position.y) / size.y, 0.0f, 1.0f)),
                                          settings.track.bone, true);
                    }
                    return;
                }
            }
            // the spot on the picture, where it is now
            const auto projected = Components::Tracking::Project(settings.track);
            if (!projected)
                return;
            const auto pinAt = projected->uv;
            const ImVec2 pin(position.x + pinAt.x * size.x, position.y + pinAt.y * size.y);
            drawList->AddCircle(pin, 9.0f, IM_COL32(0, 0, 0, 160), 0, 3.5f);
            drawList->AddCircle(pin, 9.0f, IM_COL32(120, 200, 255, 255), 0, 2.0f);
            drawList->AddCircleFilled(pin, 2.0f, IM_COL32(120, 200, 255, 255));
        }
    }  // namespace

    void CameraMenu::Initialize()
    {
        Events::RegisterListener(EventType::OnRenderGameView, []() { DrawFlarePin(); });
    }

    void DrawFirstPersonSettings()
    {
        auto columnPercent = 0.4f;
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Field of View");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * columnPercent);
        ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1.0f - columnPercent) - ImGui::GetStyle().WindowPadding.x);
        if (ImGui::SliderFloat("##fovSlider", &fov, 45, 160, "%.1f"))
        {
            Mod::GetGameInterface()->SetFov(fov);
        }
    }

    // a row's label in the first column, its control filling the rest
    void BeginRow(const char* label)
    {
        constexpr auto COLUMN_PERCENT = 0.4f;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * COLUMN_PERCENT);
        ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1.0f - COLUMN_PERCENT) - ImGui::GetStyle().WindowPadding.x);
    }

    // a row of the bone camera's that has no keys: nothing where the keyed rows' diamond is, so that the labels line
    // up (as the Look tab's rows without keys)
    void BeginBoneRow(const char* label)
    {
        ImGui::Dummy(ImVec2(ImGui::GetFontSize() * 1.5f, ImGui::GetFrameHeight()));
        ImGui::SameLine();
        BeginRow(label);
    }

    // What the bone camera can follow: the demo's players and the scene's actors
    std::vector<Types::BoneCameraTarget> GetBoneCameraTargets()
    {
        std::vector<Types::BoneCameraTarget> targets;
        if (const auto events = Components::KillFinder::GetEvents(); events && !events->players.empty())
        {
            for (const auto& [client, player] : events->players)
                targets.push_back({Types::BoneCameraTargetKind::Player, client});
        }
        else
        {
            // a game whose demos aren't read for their events (T6): the players there now
            for (const auto& entity : Mod::GetGameInterface()->GetEntities())
            {
                if (entity.type == Types::EntityType::Player && entity.isValid && entity.clientNum >= 0)
                    targets.push_back({Types::BoneCameraTargetKind::Player, entity.clientNum});
            }
        }
        for (const auto& actor : Components::Actors::GetActors())
            targets.push_back({Types::BoneCameraTargetKind::Actor, static_cast<std::int32_t>(actor.id)});
        return targets;
    }

    std::string DescribeBoneCameraTarget(const Types::BoneCameraTarget& target)
    {
        const auto name = Components::BoneCamera::DescribeTarget(target);
        return target.kind == Types::BoneCameraTargetKind::Player ? name + " (player)" : name;
    }

    std::string DescribeBoneCameraBone(const std::string& bone)
    {
        const auto label = Components::BoneCameraLogic::DescribeBone(bone);
        return label == bone ? bone : std::format("{}  ({})", label, bone);
    }

    std::string ToLower(std::string text)
    {
        std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }

    void DrawBoneCameraSettings()
    {
        auto& boneCamera = static_cast<Components::BoneCamera&>(*Components::CameraManager::Get().GetActiveCamera());
        auto& settings = boneCamera.GetSettings();

        BeginBoneRow("Follows");
        if (ImGui::BeginCombo("##boneCameraTarget", DescribeBoneCameraTarget(settings.target).c_str()))
        {
            const auto targets = GetBoneCameraTargets();
            for (std::size_t i = 0; i < targets.size(); ++i)
            {
                if (i > 0 && targets[i].kind != targets[i - 1].kind)
                    ImGui::Separator();
                const bool selected = targets[i] == settings.target;
                if (ImGui::Selectable(
                        std::format("{}##{}", DescribeBoneCameraTarget(targets[i]), static_cast<int>(i)).c_str(),
                        selected))
                    settings.target = targets[i];
                ImGuiEx::Keyframeable::Record(std::format(
                    "camera.bone.target.{}{}",
                    targets[i].kind == Types::BoneCameraTargetKind::Actor ? "actor" : "player", targets[i].id));
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
            if (targets.empty())
                ImGui::TextDisabled("No players or actors yet");
            ImGui::EndCombo();
        }
        ImGuiEx::Keyframeable::Record("camera.bone.target");
        ImGui::SetItemTooltip("A player of the demo (through its body once it died) or an actor");

        // the target's bones, the useful ones first by what they are, the others below with a filter
        const auto bones = Mod::GetGameInterface()->GetTargetBones(settings.target);
        const auto [ordered, named] = Components::BoneCameraLogic::OrderBones(bones);
        BeginBoneRow("Bone");
        static char filter[64] = "";
        if (ImGui::BeginCombo("##boneCameraBone", DescribeBoneCameraBone(settings.bone).c_str(),
                              ImGuiComboFlags_HeightLarge))
        {
            if (ImGui::IsWindowAppearing())
            {
                filter[0] = '\0';
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##boneCameraBoneFilter", "Filter", filter, sizeof(filter));
            const auto lowerFilter = ToLower(filter);
            for (std::size_t i = 0; i < ordered.size(); ++i)
            {
                const auto label = DescribeBoneCameraBone(ordered[i]);
                if (!lowerFilter.empty() && ToLower(label).find(lowerFilter) == std::string::npos)
                    continue;
                if (i == named && named > 0 && lowerFilter.empty())
                    ImGui::Separator();
                const bool selected = ordered[i] == settings.bone;
                if (ImGui::Selectable(label.c_str(), selected))
                    settings.bone = ordered[i];
                ImGuiEx::Keyframeable::Record("camera.bone.bone." + ordered[i]);
                if (selected)
                    ImGui::SetItemDefaultFocus();
            }
            if (ordered.empty())
                ImGui::TextDisabled("Its bones show once it is drawn");
            ImGui::EndCombo();
        }
        ImGuiEx::Keyframeable::Record("camera.bone.bone");

        if (!Mod::GetGameInterface()->GetTargetBone(settings.target, settings.bone))
        {
            const bool lacksBone = !bones.empty() && std::ranges::find(bones, settings.bone) == bones.end();
            ImGui::TextDisabled(ICON_FA_TRIANGLE_EXCLAMATION " %s",
                                lacksBone ? "It has no such bone" : "It isn't in the demo now");
        }

        // the offsets and FOV are keyed on the timeline: with keys a row shows theirs at
        // the playhead and a change keys it there
        ImGui::Dummy(ImVec2(0, 4));
        Types::KeyframeValue offset(settings.positionOffset);
        ImGuiEx::Keyframeable::Row(
            "Offset", Types::KeyframeablePropertyType::BoneCameraOffset, offset,
            [](const char* id, Types::KeyframeValue& value) {
                const bool changed = ImGui::DragFloat3(id, &value.vector3.x, 0.25f, -10000, 10000, "%.1f");
                ImGuiEx::Keyframeable::Record("camera.bone.offset");
                ImGui::SetItemTooltip("Forward, left and up from the bone (from where it faces, with Turn with: "
                                      "Where it faces)");
                return changed;
            },
            "Bone Camera Offset");
        settings.positionOffset = offset.vector3;
        Types::KeyframeValue rotation(settings.rotationOffset);
        ImGuiEx::Keyframeable::Row(
            "Rotation", Types::KeyframeablePropertyType::BoneCameraRotation, rotation,
            [](const char* id, Types::KeyframeValue& value) {
                const bool changed = ImGui::DragFloat3(id, &value.vector3.x, 0.5f, -180, 180, "%.1f");
                ImGuiEx::Keyframeable::Record("camera.bone.rotation");
                ImGui::SetItemTooltip("Pitch, yaw and roll from the bone's own axes");
                return changed;
            },
            "Bone Camera Rotation");
        settings.rotationOffset = rotation.vector3;
        Types::KeyframeValue fov(settings.fov);
        ImGuiEx::Keyframeable::Row(
            "Field of View", Types::KeyframeablePropertyType::BoneCameraFov, fov,
            [](const char* id, Types::KeyframeValue& value) {
                const bool changed = ImGui::DragFloat(id, &value.floatingPoint, 0.5f, 1, 160, "%.0f",
                                                      ImGuiSliderFlags_AlwaysClamp);
                ImGuiEx::Keyframeable::Record("camera.bone.fov");
                return changed;
            },
            "Bone Camera FOV");
        settings.fov = fov.floatingPoint;

        BeginBoneRow("Steady");
        ImGui::SliderFloat("##boneCameraSteady", &settings.steady, 0.0f, 0.5f,
                           settings.steady > 0.0f ? "%.2f s" : "Off", ImGuiSliderFlags_AlwaysClamp);
        ImGuiEx::Keyframeable::Record("camera.bone.steady");
        ImGui::SetItemTooltip("Smooths the bone's sway (a head's bob) over this long, in its target's own space, so "
                              "the camera doesn't fall behind as it moves. A recording starts from the bone as it is.");

        static constexpr std::array<std::pair<Types::BoneCameraTurn, const char*>, 3> TURNS = {{
            {Types::BoneCameraTurn::Bone, "The bone"},
            {Types::BoneCameraTurn::Level, "The bone, level"},
            {Types::BoneCameraTurn::Facing, "Where it faces"},
        }};
        BeginBoneRow("Turn with");
        const auto turn = std::ranges::find_if(TURNS, [&](const auto& entry) { return entry.first == settings.turn; });
        if (ImGui::BeginCombo("##boneCameraTurn", turn != TURNS.end() ? turn->second : ""))
        {
            for (const auto& [value, label] : TURNS)
            {
                if (ImGui::Selectable(label, value == settings.turn))
                    settings.turn = value;
                ImGuiEx::Keyframeable::Record(std::format("camera.bone.turn.{}", static_cast<int>(value)));
            }
            ImGui::EndCombo();
        }
        ImGuiEx::Keyframeable::Record("camera.bone.turn");
        ImGui::SetItemTooltip("The bone: as the bone turns. The bone, level: so, with the horizon level. Where it "
                              "faces: only as its target turns the way it goes, never with the bone's sway.");

        BeginBoneRow("Show Bone");
        ImGui::Checkbox("##boneCameraShowBone", &settings.showBone);
        ImGuiEx::Keyframeable::Record("camera.bone.showbone");

        // (rows with keys keyed so at the playhead)
        if (ImGui::Button("Reset offsets"))
            boneCamera.ResetOffsets();
        ImGuiEx::Keyframeable::Record("camera.bone.reset");
        ImGui::TextDisabled("Fly to move it on the bone.");
    }

    void DrawThirdPersonSettings()
    {
        ImGui::TextDisabled("Follows the player from behind.");
    }

    void DrawDollycamSettings()
    {
        ImGui::TextWrapped("Plays the campath.");
    }

    // a speed the camera tab keeps in config.json, saved once a drag or typing ends
    void PreferenceRow(const char* label, const char* id, float* value, float speed, float min, float max,
                       const char* format)
    {
        const auto columnPercent = 0.4f;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * columnPercent);
        ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1.0f - columnPercent) - ImGui::GetStyle().WindowPadding.x);
        ImGui::DragFloat(id, value, speed, min, max, format, ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemDeactivatedAfterEdit())
            Configuration::Get().Write(true);
    }

    void DrawFreeCameraSettings()
    {
        auto& preferences = PreferencesConfiguration::Get();
        PreferenceRow("Speed", "##freeCameraSpeed", &preferences.freecamSpeed, 1.0f, 1.0f, 500.0f, "%.0f");
        ImGui::SetItemTooltip("How fast it flies; Shift and Ctrl held go faster and slower");
        PreferenceRow("Mouse sensitivity", "##freeCameraMouse", &preferences.freecamMouseSpeed, 0.01f, 0.01f, 5.0f,
                      "%.2f");
        ImGui::TextDisabled("Fly: hold the right mouse button in the view, or press %s.",
                            Commands::GetShortcut("fly.toggle").c_str());
    }

    void DrawOrbitCameraSettings()
    {
        auto& preferences = PreferencesConfiguration::Get();
        PreferenceRow("Rotation speed", "##orbitRotation", &preferences.orbitRotationSpeed, 0.01f, 0.01f, 5.0f, "%.2f");
        PreferenceRow("Movement speed", "##orbitMove", &preferences.orbitMoveSpeed, 0.01f, 0.01f, 5.0f, "%.2f");
        PreferenceRow("Zoom speed", "##orbitZoom", &preferences.orbitZoomSpeed, 0.01f, 0.01f, 5.0f, "%.2f");
        ImGui::TextDisabled("Right drag orbits, Shift+right drag pans, the wheel zooms.");
    }

    // the camera modes as buttons, three a row, with their keys
    void DrawModes()
    {
        struct Mode
        {
            Components::Camera::Mode mode;
            const char* label;
            std::string_view command;
            const char* name;  // for the harness
        };
        // (Orbit left out)
        static constexpr std::array<Mode, 5> MODES = {{
            {Components::Camera::Mode::FirstPerson, "First person", "camera.firstPerson", "first"},
            {Components::Camera::Mode::ThirdPerson, "Third person", "camera.thirdPerson", "third"},
            {Components::Camera::Mode::Free, "Free", "camera.free", "free"},
            {Components::Camera::Mode::Dolly, "Dolly", "camera.dolly", "dolly"},
            {Components::Camera::Mode::Bone, "Bone", "camera.bone", "bone"},
        }};
        const auto current = Components::CameraManager::Get().GetActiveCamera()->GetMode();
        const auto spacing = ImGui::GetStyle().ItemSpacing.x;
        const auto width = std::floor((ImGui::GetContentRegionAvail().x - spacing * 2) / 3);
        for (std::size_t i = 0; i < MODES.size(); i++)
        {
            const auto& mode = MODES[i];
            if (i % 3 != 0)
                ImGui::SameLine();
            const bool selected = mode.mode == current;
            if (selected)
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(mode.label, ImVec2(width, 0)))
                Commands::Run(mode.command);
            if (selected)
                ImGui::PopStyleColor();
            ImGuiEx::Keyframeable::Record(std::format("camera.mode.{}", mode.name));
            const auto key = Commands::GetShortcut(mode.command);
            if (!key.empty())
                ImGui::SetItemTooltip("%s (%s)", Commands::Find(mode.command)->label.data(), key.c_str());
        }

        // whose eyes: the player the demo is seen through in first and third person, where the game's demos have all
        // of them (BO2's): the one before, a list of them by name, the one after
        if (current != Components::Camera::Mode::FirstPerson && current != Components::Camera::Mode::ThirdPerson)
            return;
        const auto game = Mod::GetGameInterface();
        const auto followed = game->GetFollowedPlayer();
        if (!followed)
            return;
        std::vector<std::pair<std::int32_t, std::string>> players;
        for (std::int32_t client = 0; client < 32; ++client)
            if (auto name = game->GetPlayerName(client))
                players.emplace_back(client, std::move(*name));
        if (players.empty())
            return;
        const auto at = std::ranges::find(players, *followed, [](const auto& player) { return player.first; });
        const auto step = [&](std::ptrdiff_t by) {
            const auto from = at != players.end() ? at - players.begin() : 0;
            const auto count = static_cast<std::ptrdiff_t>(players.size());
            game->FollowPlayer(players[static_cast<std::size_t>(((from + by) % count + count) % count)].first);
        };
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Player");
        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_CHEVRON_LEFT "##followPrevious"))
            step(-1);
        ImGui::SetItemTooltip("The player before");
        ImGui::SameLine();
        const auto buttonWidth = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
        ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x - buttonWidth, ImGui::GetFontSize() * 6.0f));
        if (ImGui::BeginCombo("##followedPlayer", at != players.end() ? at->second.c_str() : "?",
                              ImGuiComboFlags_HeightLarge))
        {
            for (const auto& [client, name] : players)
                if (ImGui::Selectable(std::format("{}##follow{}", name, client).c_str(), client == *followed) &&
                    client != *followed)
                    game->FollowPlayer(client);
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Whose eyes the demo is seen through: any player or bot of the match");
        ImGui::SameLine();
        if (ImGui::Button(ICON_FA_CHEVRON_RIGHT "##followNext"))
            step(1);
        ImGui::SetItemTooltip("The player after");
    }

    // A button that runs a command, with its key; greyed out with why when it can't run now
    void CommandButton(const char* label, std::string_view id, const char* name, ImVec2 size = ImVec2(0, 0))
    {
        const auto reason = Commands::GetUnavailableReason(id);
        ImGui::BeginDisabled(reason.has_value());
        if (ImGui::Button(label, size))
            Commands::Run(id);
        ImGui::EndDisabled();
        ImGuiEx::Keyframeable::Record(name);
        const auto key = Commands::GetShortcut(id);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s%s%s", Commands::Find(id)->label.data(),
                              key.empty() ? "" : std::format(" ({})", key).c_str(),
                              reason ? std::format("\n{}", *reason).c_str() : "");
    }

    // The campath's nodes, one a row: a click selects one and goes there; its buttons go there, set it to the camera
    // and delete it (each one step with a message, as on the timeline)
    // A node's ease in or out in the node list: how much, marked Auto when it follows Auto Ease,
    // or a dash for none
    void DrawNodeEase(const Types::Keyframe& node, std::size_t index, bool in)
    {
        const auto amount = in ? node.easeIn : node.easeOut;
        const bool follows = in ? node.autoEaseIn : node.autoEaseOut;
        ImGui::AlignTextToFramePadding();
        if (amount <= 0.0f)
        {
            ImGui::TextDisabled("-");
            ImGui::SetItemTooltip("No ease %s", in ? "in" : "out");
            return;
        }
        ImGui::BeginGroup();
        ImGui::Text("%.0f%%", amount * 100.0f);
        if (follows)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("Auto");
            ImGuiEx::Keyframeable::Record(std::format("node.{}.ease{}.auto", index, in ? "in" : "out"));
        }
        ImGui::EndGroup();
        ImGui::SetItemTooltip("Ease %s %.0f%%: %s", in ? "in" : "out", amount * 100.0f,
                              follows ? "Auto Ease's" : "the node's own");
    }

    void DrawNodes(const std::vector<Types::Keyframe>& nodes)
    {
        const auto& property =
            Components::KeyframeManager::Get().GetProperty(Types::KeyframeablePropertyType::CampathCamera);
        const auto select = [&](const Types::Keyframe& node) {
            const auto item = TimelineSelection::KeyItem(property.type, node.id);
            TimelineSelection::Set(std::span(&item, 1));
            TimelineSelection::SetAnchor(item);
        };
        const auto tick = Components::Playback::GetTimelineTick();
        const auto buttonWidth = ImGui::GetFrameHeight();
        const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersOuterH;
        // (a row more for the headers)
        const auto rows = std::min<std::size_t>(nodes.size(), 8) + 1;
        const auto height = (ImGui::GetFrameHeight() + ImGui::GetStyle().CellPadding.y * 2) * rows + 2;
        if (!ImGui::BeginTable("##campathNodes", 5, flags, ImVec2(0, height)))
            return;
        const auto easeWidth = ImGui::CalcTextSize("100% Auto").x;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Node", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("At", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Ease in", ImGuiTableColumnFlags_WidthFixed, easeWidth);
        ImGui::TableSetupColumn("Ease out", ImGuiTableColumnFlags_WidthFixed, easeWidth);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed,
                                buttonWidth * 3 + ImGui::GetStyle().ItemSpacing.x * 2);
        ImGui::TableHeadersRow();

        std::optional<Types::Keyframe> toDelete;
        for (std::size_t i = 0; i < nodes.size(); i++)
        {
            const auto& node = nodes[i];
            ImGui::PushID(node.id);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const bool selected = TimelineSelection::IsSelected(TimelineSelection::KeyItem(property.type, node.id));
            const auto label = std::format("{}Node {}", node.tick == tick ? ICON_FA_CARET_RIGHT " " : "", i + 1);
            if (ImGui::Selectable(label.c_str(), selected,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap,
                                  ImVec2(0, ImGui::GetFrameHeight())))
            {
                select(node);
                Seek(node.tick, false);
            }
            ImGuiEx::Keyframeable::Record(std::format("node.{}", i));
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(TimelineMath::FormatTime(node.tick).c_str());
            ImGui::TableNextColumn();
            DrawNodeEase(node, i, true);
            ImGui::TableNextColumn();
            DrawNodeEase(node, i, false);
            ImGui::TableNextColumn();
            if (ImGui::Button(ICON_FA_ARROW_RIGHT, ImVec2(buttonWidth, 0)))
                Seek(node.tick, false);
            ImGuiEx::Keyframeable::Record(std::format("node.{}.goto", i));
            ImGui::SetItemTooltip("Go to it");
            ImGui::SameLine();
            if (ImGui::Button(ICON_FA_CAMERA_ROTATE, ImVec2(buttonWidth, 0)))
            {
                select(node);
                Commands::Run("campath.updateNode");
            }
            ImGuiEx::Keyframeable::Record(std::format("node.{}.update", i));
            ImGui::SetItemTooltip("Set it to where the camera is (%s with it selected)",
                                  Commands::GetShortcut("campath.updateNode").c_str());
            ImGui::SameLine();
            if (ImGui::Button(ICON_FA_TRASH_CAN, ImVec2(buttonWidth, 0)))
                toDelete = node;
            ImGuiEx::Keyframeable::Record(std::format("node.{}.delete", i));
            ImGui::SetItemTooltip("Delete it");
            ImGui::PopID();
        }
        ImGui::EndTable();

        // (after the table: deleting changes the nodes it went through)
        if (toDelete)
        {
            select(*toDelete);
            TimelineSelection::Delete();
        }
    }

    // The numbered cameras, above the campath: a button for each (the edited one lit, and the one the cuts have playing
    // at the playhead marked), + for another, the edited one's name, how the dolly camera picks its camera, and
    // cutting to this one here
    void DrawCameras()
    {
        auto& keyframeManager = Components::KeyframeManager::Get();
        if (!ImGuiEx::Keyframeable::PanelSection(ICON_FA_FILM "  Cameras", "cameras"))
            return;

        const auto count = keyframeManager.GetCameraCount();
        const auto edited = keyframeManager.GetEditedCamera();
        const auto tick = Components::Playback::GetTimelineTick();
        const auto playing = keyframeManager.GetPlayingCamera(tick);
        const auto& cuts =
            keyframeManager.GetKeyframes(keyframeManager.GetProperty(Types::KeyframeablePropertyType::CameraCut));
        const bool followed = keyframeManager.AreCutsFollowed() && !cuts.empty();

        ImGui::PushID("cameras");
        const auto spacing = ImGui::GetStyle().ItemSpacing.x;
        // (names need room: two to a row once a camera has one, else the numbers fit five)
        const auto perRow = keyframeManager.HasCustomCameraNames() ? 2 : 5;
        const auto width = std::floor((ImGui::GetContentRegionAvail().x - spacing * (perRow - 1)) / perRow);
        for (int i = 0; i < count; ++i)
        {
            if (i % perRow != 0)
                ImGui::SameLine();
            ImGui::PushID(i);
            const bool selected = i == edited;
            if (selected)
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            const auto& customName = keyframeManager.GetCustomCameraName(i);
            const auto name = keyframeManager.GetCameraName(i);
            // (the number, so it matches Alt+number, and the name if it has one, cut short to fit the button)
            const auto label = ImGuiEx::FitText(
                std::format("{}{}{}", followed && i == playing ? ICON_FA_CARET_RIGHT " " : "", i + 1,
                            customName.empty() ? "" : "  " + customName),
                width - ImGui::GetStyle().FramePadding.x * 2);
            if (ImGui::Button(label.c_str(), ImVec2(width, 0)))
                Commands::Run(std::format("camera.slot{}", i + 1));
            if (selected)
                ImGui::PopStyleColor();
            ImGuiEx::Keyframeable::Record(std::format("cameras.{}", i + 1));
            const auto key = Commands::GetShortcut(std::format("camera.slot{}", i + 1));
            ImGui::SetItemTooltip("%s: %zu nodes%s%s%s", name.c_str(), keyframeManager.GetCameraNodes(i).size(),
                                  followed && i == playing ? ", playing here" : "", key.empty() ? "" : " (",
                                  key.empty() ? "" : (key + ")").c_str());
            ImGui::PopID();
        }
        if (count < KeyframeLogic::MAX_CAMERAS)
        {
            if (count % perRow != 0)
                ImGui::SameLine();
            ImGui::PushID("add");
            CommandButton(ICON_FA_PLUS, "camera.add", "cameras.add", ImVec2(width, 0));
            ImGui::PopID();
        }

        // the edited camera's name: typed in, kept when it is left (Enter or a click away), and the default when it is
        // empty. The text is its own while it is typed, else the camera's.
        {
            // (room for no more than a name can have, and the end)
            static std::array<char, KeyframeLogic::MAX_CAMERA_NAME_LENGTH + 1> draft{};
            static int draftCamera = -1;
            static bool typing = false;
            const auto& customName = keyframeManager.GetCustomCameraName(edited);
            if (!typing && (draftCamera != edited || customName != draft.data()))
            {
                std::snprintf(draft.data(), draft.size(), "%s", customName.c_str());
                draftCamera = edited;
            }
            const auto defaultName = std::format("Camera {}", edited + 1);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Name");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##cameraName", defaultName.c_str(), draft.data(), draft.size());
            typing = ImGui::IsItemActive();
            if (ImGui::IsItemDeactivatedAfterEdit())
                keyframeManager.RenameCamera(draftCamera, draft.data());
            ImGuiEx::Keyframeable::Record("cameras.name");
            ImGui::SetItemTooltip("The edited camera's name, shown on its button and in the messages. Empty is %s",
                                  defaultName.c_str());
        }

        // which camera the dolly camera plays, and the cuts
        ImGui::AlignTextToFramePadding();
        if (followed)
            ImGui::TextDisabled("The dolly camera plays %s here, as the cuts say",
                                keyframeManager.GetCameraName(playing).c_str());
        else
            ImGui::TextDisabled("The dolly camera plays %s%s", keyframeManager.GetCameraName(edited).c_str(),
                                cuts.empty() ? "" : " (the cuts are off)");

        const auto half = std::floor((ImGui::GetContentRegionAvail().x - spacing) / 2);
        CommandButton(ICON_FA_SCISSORS " Cut here", "camera.cutHere", "cameras.cut", ImVec2(half, 0));
        ImGui::SameLine();
        ImGui::BeginDisabled(count < 2);
        if (ImGui::Button(ICON_FA_TRASH_CAN " Delete", ImVec2(half, 0)))
            keyframeManager.RemoveCamera(edited);
        ImGui::EndDisabled();
        ImGuiEx::Keyframeable::Record("cameras.delete");
        ImGui::SetItemTooltip("Delete %s, its nodes and the cuts to it", keyframeManager.GetCameraName(edited).c_str());

        bool follow = keyframeManager.AreCutsFollowed();
        if (ImGui::Checkbox("Follow the cuts", &follow))
            keyframeManager.SetCutsFollowed(follow);
        ImGuiEx::Keyframeable::Record("cameras.follow");
        ImGui::SetItemTooltip("Cuts are on the timeline's Camera Cut lane. Off, the dolly camera plays the edited camera");
        if (cuts.empty())
            ImGui::TextDisabled("Cut here puts a cut to %s on the timeline, and the take switches to it",
                                keyframeManager.GetCameraName(edited).c_str());
        ImGui::PopID();
    }

    void DrawDollyAim(const Types::CameraData& pathPose, std::uint32_t tick)
    {
        auto& manager = Components::KeyframeManager::Get();
        const auto& property = manager.GetProperty(Types::KeyframeablePropertyType::DollyAimTarget);
        auto& keys = manager.GetKeyframes(property);
        if (keys.empty())
        {
            if (ImGui::Button("Add look-at target"))
            {
                // Seed the first target on the viewing ray at the playhead.
                const auto target = pathPose.position + MathUtils::ForwardVectorFromAngles(pathPose.rotation) * 128.0f;
                auto& history = Components::UndoHistory::Get();
                history.BeginGroup("add dolly aim target");
                manager.SetDollyAimMuted(false);
                manager.AddKeyframe(property, Types::Keyframe(property, tick, Types::KeyframeValue(target)));
                history.EndGroup();
            }
            ImGui::SetItemTooltip("Add a world-space target ahead of the dolly at this time. Move it with its XYZ controls.");
            return;
        }

        bool enabled = !manager.IsDollyAimMuted();
        if (ImGui::Checkbox("Aim at target", &enabled))
            manager.SetDollyAimMuted(!enabled);
        ImGui::SetItemTooltip("Off uses the pitch and yaw in the campath nodes. Roll always follows the nodes.");
        Types::KeyframeValue value = manager.Interpolate(property, tick);
        ImGuiEx::Keyframeable::Row("Target XYZ", property.type, value,
            [](const char* id, Types::KeyframeValue& target) {
                return ImGui::DragFloat3(id, &target.vector3.x, 1.0f, 0.0f, 0.0f, "%.1f");
            }, "Dolly Aim Target");

        const auto& camera = Components::CameraManager::Get().GetActiveCamera();
        if (camera->GetMode() == Components::Camera::Mode::Free && ImGui::Button("Key target at free camera"))
        {
            const Types::KeyframeValue atCamera(camera->GetPosition());
            const auto here = std::ranges::find(keys, tick, &Types::Keyframe::tick);
            if (here == keys.end())
                manager.AddKeyframe(property, Types::Keyframe(property, tick, atCamera));
            else
            {
                auto changed = *here;
                changed.value = atCamera;
                manager.ChangeKeyframes(property, {changed}, "move dolly target to free camera");
            }
        }
    }

    // The whole path moved and turned as one piece, to put it on another map or turn it to face another way. Dragging a
    // field shows the path as it goes, and letting go makes the drag one step to undo; a field starts at nothing each
    // time, as a change to make. Two nodes or more selected on the timeline are what it changes, else every node, and
    // the dolly's look-at targets with it when it is all of them. Start at the camera puts the first node where the
    // camera is, facing the way it does.
    void DrawPathTransform(const std::vector<Types::Keyframe>& nodes)
    {
        using Components::CampathTransform::Pivot;
        constexpr float columnPercent = 0.4f;
        // (what is being dragged, kept from frame to frame)
        static Pivot pivot = Pivot::FirstNode;
        static glm::vec3 move(0.0f), turn(0.0f);
        static bool aimFollows = true;
        auto& manager = Components::CampathManager::Get();
        auto& keyframeManager = Components::KeyframeManager::Get();

        if (!ImGui::TreeNodeEx("Move and turn the path",
                               ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen))
            return;
        ImGui::PushID("pathTransform");

        const auto count = manager.GetTransformNodes().size();
        const bool whole = count == nodes.size();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", whole ? std::format("Every node ({})", count).c_str()
                                        : std::format("The {} selected nodes", count).c_str());
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x -
                             ImGui::CalcTextSize("Select all").x - ImGui::GetStyle().FramePadding.x * 2);
        if (ImGui::SmallButton("Select all"))
            Commands::Run("campath.selectAll");
        ImGui::SetItemTooltip("Selects every node of the path on the timeline. Two nodes or more selected are what "
                              "Move and Turn change; with fewer, they change the whole path");

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Turn about");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * columnPercent);
        ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1.0f - columnPercent) - ImGui::GetStyle().WindowPadding.x);
        constexpr std::array<const char*, 3> PIVOTS = {"First node", "Middle of the path", "Camera"};
        if (ImGui::BeginCombo("##pivot", PIVOTS[static_cast<int>(pivot)]))
        {
            for (int i = 0; i < static_cast<int>(PIVOTS.size()); ++i)
                if (ImGui::Selectable(PIVOTS[i], static_cast<int>(pivot) == i))
                    pivot = static_cast<Pivot>(i);
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("The spot the path turns about: its first node (which stays where it is), the middle of "
                              "its nodes, or where the camera is");

        const auto row = [&](const char* label, const char* id, glm::vec3& values, float speed, const char* tooltip) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::SetItemTooltip("%s", tooltip);
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * columnPercent);
            ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1.0f - columnPercent) -
                                    ImGui::GetStyle().WindowPadding.x);
            const bool changed = ImGui::DragFloat3(id, glm::value_ptr(values), speed, 0.0f, 0.0f, "%.1f");
            ImGui::SetItemTooltip("%s", tooltip);
            if (changed)
            {
                if (!manager.IsTransforming())
                    manager.BeginTransform(aimFollows);
                manager.PreviewTransform(pivot, turn, move);
            }
            // (let go of, or no field is active any more: the drag is made a step, and the fields start again)
            if (ImGui::IsItemDeactivated() || (manager.IsTransforming() && !ImGui::IsAnyItemActive()))
            {
                manager.EndTransform();
                move = turn = glm::vec3(0.0f);
            }
        };
        row("Move", "##move", move, 1.0f, "Along the map's axes (X, Y, Z), in units. Drag, or Ctrl+click to type");
        row("Turn", "##turn", turn, 0.25f,
            "Pitch, yaw, roll in degrees. Yaw turns the path about the vertical, which is its heading; pitch and roll "
            "tilt it. Drag, or Ctrl+click to type");

        const auto& targets =
            keyframeManager.GetKeyframes(keyframeManager.GetProperty(Types::KeyframeablePropertyType::DollyAimTarget));
        if (!targets.empty())
        {
            ImGui::Checkbox("Look-at targets go with it", &aimFollows);
            ImGui::SetItemTooltip("The dolly's look-at targets are points of the map: with this on they move and turn "
                                  "with the whole path, so it keeps looking at the same places from it");
        }

        const auto reason = Commands::GetUnavailableReason("campath.startAtCamera");
        ImGui::BeginDisabled(reason.has_value());
        if (ImGui::Button(ICON_FA_LOCATION_CROSSHAIRS " Start at the camera", ImVec2(-FLT_MIN, 0)))
            manager.StartAtCamera(aimFollows);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
            ImGui::SetTooltip("%s%s",
                              "Puts the whole path's first node where the camera is, turned to face the way the "
                              "camera does: fly to where it should begin on this map, and press this",
                              reason ? std::format("\n{}", *reason).c_str() : "");
        ImGui::TextDisabled("Undo takes a move or turn back.");

        ImGui::PopID();
        ImGui::TreePop();
    }

    // The campath, under every camera's settings: the node at the playhead with its diamond, its position, angles and
    // field of view (changing them keys them there, as on the Visuals tab), its interpolation and eases, and how fast
    // the camera goes along the path
    void DrawCampath()
    {
        const auto columnPercent = 0.4f;
        auto& keyframeManager = Components::KeyframeManager::Get();
        const auto& property = keyframeManager.GetProperty(Types::KeyframeablePropertyType::CampathCamera);
        auto& nodes = keyframeManager.GetKeyframes(property);
        const auto tick = Components::Playback::GetTimelineTick();

        if (!ImGuiEx::Keyframeable::PanelSection(ICON_FA_VIDEO "  Campath", "campath"))
            return;

        // a node made here from the view (as K does), or the path's values here
        const auto& camera = Components::CameraManager::Get().GetActiveCamera();
        Types::KeyframeValue value = nodes.empty()
                                         ? Types::KeyframeValue(Types::CameraData{
                                               camera->GetPosition(), camera->GetRotation(), camera->GetFov()})
                                         : keyframeManager.Interpolate(property, tick);
        // the node here, found again after what can add one (the diamond, + Node, a value changed): an added node can
        // move the nodes, and the first one is where nothing was, so one found before is no node at all
        const auto findHere = [&] { return std::ranges::find(nodes, tick, &Types::Keyframe::tick); };

        ImGui::PushID("campath");
        ImGuiEx::Keyframeable::Diamond(property, value, "The campath", ImGui::GetFontSize() * 1.5f);
        auto here = findHere();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        if (nodes.empty())
            ImGui::TextUnformatted("No nodes yet");
        else if (here != nodes.end())
            ImGui::Text("Node %d of %zu, at %s", static_cast<int>(here - nodes.begin()) + 1, nodes.size(),
                        TimelineMath::FormatTime(tick).c_str());
        else
            ImGui::Text("Between nodes, at %s", TimelineMath::FormatTime(tick).c_str());
        if (!nodes.empty())
        {
            // the nodes before and after
            ImGui::SameLine();
            const auto before = std::ranges::find_if(nodes.rbegin(), nodes.rend(),
                                                     [&](const Types::Keyframe& node) { return node.tick < tick; });
            const auto after =
                std::ranges::find_if(nodes, [&](const Types::Keyframe& node) { return node.tick > tick; });
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x -
                                 ImGui::GetFrameHeight() * 2 - ImGui::GetStyle().ItemSpacing.x);
            ImGui::BeginDisabled(before == nodes.rend());
            if (ImGui::ArrowButton("##before", ImGuiDir_Left))
                Seek(before->tick, false);
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Go to the node before");
            ImGui::SameLine();
            ImGui::BeginDisabled(after == nodes.end());
            if (ImGui::ArrowButton("##after", ImGuiDir_Right))
                Seek(after->tick, false);
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Go to the node after");
        }

        // nodes added, set to the camera, played
        const auto spacing = ImGui::GetStyle().ItemSpacing.x;
        const auto third = std::floor((ImGui::GetContentRegionAvail().x - spacing * 2) / 3);
        CommandButton(ICON_FA_PLUS " Node", "campath.addNode", "campath.add", ImVec2(third, 0));
        ImGui::SameLine();
        CommandButton(ICON_FA_CAMERA_ROTATE " Update", "campath.updateNode", "campath.update", ImVec2(third, 0));
        ImGui::SameLine();
        CommandButton(ICON_FA_PLAY " Play", "campath.play", "campath.play", ImVec2(third, 0));

        // the path kept in a file of its own, to put on another map (also in the File menu)
        {
            const auto half = std::floor((ImGui::GetContentRegionAvail().x - spacing) / 2);
            CommandButton(ICON_FA_FILE_ARROW_DOWN " Save...", "campath.save", "campath.save", ImVec2(half, 0));
            ImGui::SameLine();
            CommandButton(ICON_FA_FILE_IMPORT " Load...", "campath.load", "campath.load", ImVec2(half, 0));

            // a path saved on another map has that map's places: loaded, it starts where the camera is (or stays
            // where it was saved)
            auto& preferences = PreferencesConfiguration::Get();
            if (ImGui::Checkbox("Start a loaded path at the camera", &preferences.campathLoadsAtCamera))
                Configuration::Get().Write(true);
            ImGui::SetItemTooltip("On: Load puts the path's first node where the camera is, facing the way it does, so "
                                  "the same movement starts wherever you have flown to on this map. Off: the path "
                                  "comes in where it was saved, which suits the map it was saved on");
        }

        if (nodes.empty())
        {
            ImGui::TextDisabled("Fly and press %s, or load a saved campath.",
                                Commands::GetShortcut("campath.addNode").c_str());
            ImGui::PopID();
            return;
        }

        // its values: changing one keys it here
        const auto row = [&](const char* label, const char* id, float* values, int count, float speed) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * columnPercent);
            ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1.0f - columnPercent) -
                                    ImGui::GetStyle().WindowPadding.x);
            const bool changed = count == 3 ? ImGui::DragFloat3(id, values, speed, 0.0f, 0.0f, "%.1f")
                                            : ImGui::DragFloat(id, values, speed, 1.0f, 179.0f, "%.1f");
            ImGuiEx::Keyframeable::Record(std::format("control.CampathCamera.{}", id + 2));
            if (changed)
                ImGuiEx::Keyframeable::KeyValueHere(property, value, "the campath");
        };
        row("Position", "##position", glm::value_ptr(value.cameraData.position), 3, 1.0f);
        row("Angles", "##angles", glm::value_ptr(value.cameraData.rotation), 3, 0.25f);
        row("Field of View", "##fov", &value.cameraData.fov, 1, 0.25f);
        ImGuiEx::Keyframeable::EndEditWhenIdle();
        if (Mod::GetGameInterface()->GetGame() == Types::Game::T6)
            DrawDollyAim(value.cameraData, tick);

        // how the camera goes along the path: every node's, Mixed when they differ (one node's is set from its
        // diamond's menu on the timeline), with how many have which under it
        {
            const auto shared = KeyframeLogic::GetSharedInterpolation(nodes);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Interpolation");
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * columnPercent);
            ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1.0f - columnPercent) -
                                    ImGui::GetStyle().WindowPadding.x);
            constexpr std::array ORDER = {Types::KeyInterpolation::Auto, Types::KeyInterpolation::Smooth,
                                          Types::KeyInterpolation::Linear, Types::KeyInterpolation::Hold};
            const auto preview = shared ? std::string(magic_enum::enum_name(*shared)) : std::string("Mixed");
            if (ImGui::BeginCombo("##interpolation", preview.c_str()))
            {
                for (const auto interpolation : ORDER)
                {
                    const auto name = magic_enum::enum_name(interpolation);
                    if (ImGui::Selectable(std::string(name).c_str(), shared == interpolation) &&
                        shared != interpolation)
                    {
                        auto changed = nodes;
                        for (auto& node : changed)
                            node.interpolation = interpolation;
                        keyframeManager.ChangeKeyframes(property, std::move(changed),
                                                        std::format("make the campath {}", name));
                    }
                    ImGuiEx::Keyframeable::Record(
                        std::format("control.interpolation.{}", ToLower(std::string(name))));
                }
                ImGui::EndCombo();
            }
            ImGuiEx::Keyframeable::Record("control.interpolation");
            ImGui::SetItemTooltip(
                "Every node's: Auto (one curve through all nodes), Smooth (a curve through each node from the "
                "nodes beside it), Linear, or Hold (stays until the next node). A node's own: its diamond's menu "
                "on the timeline");
            std::string counts;
            if (shared)
                counts = nodes.size() == 1 ? "1 node" : nodes.size() == 2 ? "Both nodes"
                                                                         : std::format("All {} nodes", nodes.size());
            for (const auto interpolation : ORDER)
            {
                const auto count = std::ranges::count(nodes, interpolation, &Types::Keyframe::interpolation);
                if (!shared && count > 0)
                    counts += std::format("{}{} {}", counts.empty() ? "" : ", ", count,
                                          magic_enum::enum_name(interpolation));
            }
            ImGui::TextDisabled("%s", counts.c_str());
            ImGuiEx::Keyframeable::Record("control.interpolation.counts");
        }

        // the node's eases
        here = findHere();
        if (here != nodes.end())
        {
            const auto change = [&](const std::function<void(Types::Keyframe&)>& edit, std::string label) {
                auto changed = *here;
                edit(changed);
                keyframeManager.ChangeKeyframes(property, {changed}, std::move(label));
            };

            // how much, a drag of the amount one step; after it, Auto when it is Auto Ease's, or on a side Auto Ease
            // eases (an end of the path; with All Nodes every side between two nodes) whose ease is the node's own, a
            // button that gives it back
            const auto autoEase = keyframeManager.GetAutoEase();
            const bool allNodes = autoEase.nodes == Types::AutoEaseNodes::AllNodes;
            const auto markWidth = ImGui::CalcTextSize("Auto").x + ImGui::GetStyle().FramePadding.x * 2;
            const auto index = static_cast<std::size_t>(here - nodes.begin());
            for (const bool in : {true, false})
            {
                const auto end = in ? "in" : "out";
                // the tick where the labels are, the slider where the controls are
                ImGuiEx::Keyframeable::Ease(
                    in ? "Ease in" : "Ease out", in ? here->easeIn : here->easeOut,
                    ImGui::GetWindowWidth() * (1.0f - columnPercent) - ImGui::GetStyle().WindowPadding.x - markWidth -
                        ImGui::GetStyle().ItemSpacing.x,
                    ImGui::GetWindowWidth() * columnPercent, std::format("change the ease {} of the node", end),
                    [&](float amount, bool) {
                        change([&](Types::Keyframe& node) { (in ? node.easeIn : node.easeOut) = amount; },
                               amount > 0.0f ? std::format("ease {} the node", end)
                                             : std::format("no ease {} on the node", end));
                    },
                    in ? "Slow down to rest arriving at the node" : "Start from rest leaving the node",
                    std::format("control.ease{}", end), ImGuiEx::Keyframeable::Record);
                const bool follows = in ? here->autoEaseIn : here->autoEaseOut;
                const bool pathEnd = in ? index + 1 == nodes.size() : index == 0;
                const bool between = in ? index > 0 : index + 1 < nodes.size();
                const bool eased = pathEnd || (allNodes && between);
                if (!autoEase.on || (follows && (in ? here->easeIn : here->easeOut) <= 0.0f) || (!follows && !eased))
                    continue;
                ImGui::SameLine();
                if (follows)
                {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("Auto");
                    ImGuiEx::Keyframeable::Record(std::format("control.ease{}.auto", end));
                    ImGui::SetItemTooltip(
                        "Auto Ease's (at the bottom of the tab); a change here makes it the node's "
                        "own");
                    continue;
                }
                if (ImGui::Button(std::format("Auto##ease{}", end).c_str(), ImVec2(markWidth, 0)))
                    change([&](Types::Keyframe& node) { (in ? node.autoEaseIn : node.autoEaseOut) = true; },
                           std::format("give the ease {} back to Auto Ease", end));
                ImGuiEx::Keyframeable::Record(std::format("control.ease{}.giveback", end));
                ImGui::SetItemTooltip("Give it back to Auto Ease: %.0f%%",
                                      (in ? autoEase.end : autoEase.start) * 100.0f);
            }
        }

        // the whole path
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Constant speed");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * columnPercent);
        bool constant = keyframeManager.IsConstantSpeed();
        if (ImGui::Checkbox("##constantSpeed", &constant))
            Commands::Run("campath.constantSpeed");
        ImGuiEx::Keyframeable::Record("control.constantSpeed");
        ImGui::SetItemTooltip(
            "The camera goes along the path at one speed from the first node to the last, "
            "whenever the nodes between are (the first node's ease out and the last's ease in "
            "still slow its ends)");
        if (nodes.size() >= 2)
        {
            const auto seconds = (nodes.back().tick - nodes.front().tick) / 1000.0;
            const auto length = keyframeManager.GetCampathLength();
            ImGui::TextDisabled("%zu nodes, %.2f s, %.0f units long%s", nodes.size(), seconds, length,
                                constant && seconds > 0 ? std::format(", {:.0f} u/s", length / seconds).c_str() : "");
        }
        else
        {
            ImGui::TextDisabled("One node: add another for a path.");
        }

        ImGui::Spacing();
        DrawPathTransform(nodes);
        ImGui::Spacing();
        DrawNodes(nodes);
        ImGui::PopID();
    }

    // Auto Ease, at the bottom of the tab: new campaths ease out of their first node and
    // into their last by the amounts set, or out of and into every node (6.5); on or off, which nodes and the amounts
    // are preferences, and the campath's nodes that follow it follow them (KeyframeManager::SetAutoEase). A change is
    // one step, a slider's drag too.
    void DrawAutoEase()
    {
        static bool dragging = false;
        auto& keyframeManager = Components::KeyframeManager::Get();
        auto autoEase = keyframeManager.GetAutoEase();
        const auto columnPercent = 0.4f;

        if (!ImGuiEx::Keyframeable::PanelSection(ICON_FA_WAND_MAGIC_SPARKLES "  Auto Ease", "autoease"))
            return;

        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("On");
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() * columnPercent);
        if (ImGui::Checkbox("##autoEase", &autoEase.on))
            keyframeManager.SetAutoEase(autoEase, autoEase.on ? "Auto Ease on" : "Auto Ease off");
        ImGuiEx::Keyframeable::Record("control.autoease");
        const bool allNodes = autoEase.nodes == Types::AutoEaseNodes::AllNodes;
        ImGui::SetItemTooltip(allNodes ? "Campaths ease out of every node and into every node; off, new nodes get none "
                                         "and eases already on nodes stay"
                                       : "New campaths ease out of their first node and into their last; off, they get "
                                         "none and eases already on nodes stay");

        ImGui::BeginDisabled(!autoEase.on);
        // which nodes: the first and last, or all of them
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Nodes");
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * columnPercent);
            const auto spacing = ImGui::GetStyle().ItemSpacing.x;
            const auto width = std::floor(
                (ImGui::GetWindowWidth() * (1.0f - columnPercent) - ImGui::GetStyle().WindowPadding.x - spacing) / 2);
            struct Choice
            {
                Types::AutoEaseNodes nodes;
                const char* label;
                const char* tooltip;
                const char* record;
                const char* step;
            };
            static constexpr std::array<Choice, 2> CHOICES{{
                {Types::AutoEaseNodes::FirstAndLast, "First and Last",
                 "Eases out of the campath's first node and into its last", "control.autoease.firstandlast",
                 "Auto Ease on the first and last nodes"},
                {Types::AutoEaseNodes::AllNodes, "All Nodes",
                 "Eases out of every node and into every node, nodes added later too; an ease changed on a node stays "
                 "its own",
                 "control.autoease.allnodes", "Auto Ease on all nodes"},
            }};
            for (std::size_t i = 0; i < CHOICES.size(); ++i)
            {
                const auto& choice = CHOICES[i];
                if (i > 0)
                    ImGui::SameLine();
                const bool selected = autoEase.nodes == choice.nodes;
                if (selected)
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::Button(choice.label, ImVec2(width, 0)) && !selected)
                {
                    autoEase.nodes = choice.nodes;
                    keyframeManager.SetAutoEase(autoEase, choice.step);
                }
                if (selected)
                    ImGui::PopStyleColor();
                ImGuiEx::Keyframeable::Record(choice.record);
                ImGui::SetItemTooltip("%s", choice.tooltip);
            }
        }
        for (const bool start : {true, false})
        {
            ImGui::PushID(start ? "autoEaseStart" : "autoEaseEnd");
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(start ? "Ease start" : "Ease end");
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetWindowWidth() * columnPercent);
            ImGui::SetNextItemWidth(ImGui::GetWindowWidth() * (1.0f - columnPercent) -
                                    ImGui::GetStyle().WindowPadding.x);
            auto& amount = start ? autoEase.start : autoEase.end;
            float percent = amount * 100.0f;
            const bool changed =
                ImGui::SliderFloat("##amount", &percent, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
            ImGuiEx::Keyframeable::Record(start ? "control.autoease.start" : "control.autoease.end");
            if (allNodes)
                ImGui::SetItemTooltip(start ? "How much the camera starts from rest leaving each node"
                                            : "How much the camera slows to rest arriving at each node");
            else
                ImGui::SetItemTooltip(start ? "How much the camera starts from rest leaving the first node"
                                            : "How much the camera slows to rest arriving at the last node");
            const auto label = std::format("Auto Ease {}", start ? "start" : "end");
            if (changed)
            {
                // (a drag is one step)
                if (!dragging)
                    Components::UndoHistory::Get().BeginGroup(label);
                dragging = true;
                amount = std::clamp(percent / 100.0f, 0.0f, 1.0f);
                keyframeManager.SetAutoEase(autoEase, label, false);
            }
            if (ImGui::IsItemDeactivated() && dragging)
            {
                keyframeManager.SetAutoEase(autoEase, label);
                Components::UndoHistory::Get().EndGroup();
                dragging = false;
            }
            ImGui::PopID();
        }
        ImGui::EndDisabled();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", !autoEase.on ? "Off: new campaths get no ease."
                                  : allNodes   ? "Campaths ease out of every node by Ease start and into every node by "
                                                 "Ease end, new nodes too."
                                               : "New campaths ease out of their first node and into their last.");
        ImGui::PopTextWrapPos();
    }

    // The lens, at the top of the Lens section (with Features_LensFlare): a kind of lens to start from (with the bokeh
    // it gives), a lens to start from (a fisheye, 14 to 135 mm), its focal length and how it bends the picture, and its
    // chromatic aberration
    void DrawLensControls()
    {
        if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_LensFlare))
            return;
        namespace Lens = Components::Lens;
        auto settings = Lens::GetSettings();

        // (the controls start a little over a third across, or past the longest label if that is more)
        const float column = std::max(ImGui::GetContentRegionAvail().x * 0.35f,
                                      ImGui::CalcTextSize("Chromatic Aberration").x + ImGui::GetStyle().ItemSpacing.x * 2.0f);
        const auto label = [column](const char* text) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", text);
            ImGui::SameLine(column);
            ImGui::SetNextItemWidth(-FLT_MIN);
        };
        const auto slider = [&](const char* text, const char* id, float* value, float min, float max,
                                const char* format = "%.2f", ImGuiSliderFlags flags = 0) {
            label(text);
            ImGui::SliderFloat(id, value, min, max, format, ImGuiSliderFlags_AlwaysClamp | flags);
        };

        // the kind of lens: the lens and the bokeh it gives, picked together (the bokeh is the Depth of Field's, which
        // puts it on as it draws next, below this; picking one turns the lens on)
        {
            namespace LensTypes = Components::LensTypes;
            const auto visualsMenu = UIManager::Get().GetUIComponent<VisualsMenu>(Component::VisualsMenu);
            const auto* current = visualsMenu->GetLensType(settings);
            label("Lens Type");
            if (ImGui::BeginCombo("##lensType", current ? current->name : "Choose...", ImGuiComboFlags_HeightLarge))
            {
                for (std::size_t i = 0; i < LensTypes::TYPES.size(); ++i)
                {
                    const auto& type = LensTypes::TYPES[i];
                    if (ImGui::Selectable(type.name, current == &type))
                    {
                        settings = LensTypes::ApplyToLens(settings, type);
                        visualsMenu->RequestLensType(i);
                    }
                    ImGui::SetItemTooltip("%s", type.about);
                }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("A kind of lens to start from: its focal length, bend and chromatic aberration, and "
                                  "the bokeh it gives (the Depth of Field's aperture, discs and tilt shift), put on "
                                  "together. Its name shows while both are as it has them");
            if (!visualsMenu->GetSettings().dof.enabled)
            {
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextDisabled("Its bokeh shows once Depth of Field below is on.");
                ImGui::PopTextWrapPos();
            }
        }

        ImGui::Checkbox("Enable##lens", &settings.enabled);
        ImGui::SetItemTooltip("The editor's cameras see through this lens (not the game's own view)");
        ImGui::BeginDisabled(!settings.enabled);

        // the lenses as buttons, two rows
        const auto presets = Lens::GetPresets();
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const int perRow = 5;
        const float buttonWidth = (ImGui::GetContentRegionAvail().x - spacing * (perRow - 1)) / perRow;
        for (std::size_t i = 0; i < presets.size(); ++i)
        {
            if (i % perRow != 0)
                ImGui::SameLine();
            const bool chosen = presets[i].projection == settings.projection &&
                                (presets[i].projection == Lens::Projection::Fisheye ||
                                 std::abs(presets[i].focalLength - settings.focalLength) < 0.5f);
            if (chosen)
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(std::format("{}##lensPreset{}", presets[i].name, i).c_str(), ImVec2(buttonWidth, 0)))
                settings = Lens::ApplyPreset(settings, i);
            if (chosen)
                ImGui::PopStyleColor();
        }

        label("Kind");
        constexpr std::array PROJECTIONS = {"Rectilinear", "Fisheye"};
        int projection = static_cast<int>(settings.projection);
        if (ImGui::Combo("##lensProjection", &projection, PROJECTIONS.data(), static_cast<int>(PROJECTIONS.size())))
            settings.projection = static_cast<Lens::Projection>(projection);
        ImGui::SetItemTooltip("Rectilinear keeps straight lines straight (most lenses); a fisheye bends the whole "
                              "picture round, for a very wide view");

        if (settings.projection == Lens::Projection::Rectilinear)
        {
            slider("Focal Length", "##lensFocal", &settings.focalLength, 8, 300,
                   std::format("%.0f mm ({:.0f}\xC2\xB0)", Lens::FovOf(settings.focalLength)).c_str(),
                   ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("On a full frame camera: shorter is wider, longer zooms in");
            ImGui::Checkbox("Sets the Field of View##lensSetsFov", &settings.setsFov);
            ImGui::SetItemTooltip("The field of view from the focal length, in place of the camera's own (its keys); "
                                  "off, the lens only bends and marks the picture");
            slider("Distortion", "##lensDistortion", &settings.distortion, -1, 1);
            ImGui::SetItemTooltip("Above 0 barrel (wide lenses: the middle bulges), below 0 pincushion (long lenses)");
        }
        else
        {
            // (no wider than the game's flat picture can fill: past that the edges would have nothing to show)
            const float limit = Lens::FisheyeFillLimit(settings.circular);
            settings.fisheyeFov = std::min(settings.fisheyeFov, limit);
            slider("Field of View", "##lensFisheyeFov", &settings.fisheyeFov, 100, std::max(limit, 101.0f),
                   "%.0f\xC2\xB0");
            ImGui::SetItemTooltip("How much the fisheye sees across the picture (or the circle). It stops at %.0f\xC2\xB0, "
                                  "the most the game's flat picture can fill: wider, and the edges would go black",
                                  limit);
            ImGui::Checkbox("Circular##lensCircular", &settings.circular);
            ImGui::SetItemTooltip("The whole circle of the fisheye in the picture, black round it");
        }

        slider("Chromatic Aberration", "##lensChromatic", &settings.chromatic, 0, 1);
        ImGui::SetItemTooltip("Splits the colours apart toward the edges of the picture, as a real lens does: the red "
                              "copy of the picture moves out from the middle and the blue one in, so edges near the "
                              "corners are fringed red on one side and blue on the other. The middle stays clean");
        ImGui::Checkbox("Depth of Field uses this lens##lensDof", &settings.depthOfField);
        ImGui::SetItemTooltip("The Depth of Field's focal length is this lens's, so the blur matches it");

        ImGui::EndDisabled();
        Lens::SetSettings(settings);
    }

    // The Camera Shake section (Features_CameraShake): its style, how strong and fast, and how much it turns and moves;
    // Intensity, Rotation and Position are keyed on the timeline
    void DrawCameraShake()
    {
        if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_CameraShake))
            return;
        if (!ImGuiEx::Keyframeable::PanelSection(ICON_FA_WAVE_SQUARE "  Camera Shake", "camerashake"))
            return;
        using namespace Components;
        auto settings = CameraShake::GetSettings();

        ImGui::Checkbox("Enable##cameraShake", &settings.enabled);
        ImGui::SetItemTooltip("Shakes whichever camera is used, by the film's time: a recording shakes the same each "
                              "time");
        ImGui::BeginDisabled(!settings.enabled);

        ImGui::AlignTextToFramePadding();
        ImGui::Text("Style");
        ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.35f);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##cameraShakeStyle", CameraShake::GetStyleName(settings.style)))
        {
            for (int style = 0; style < static_cast<int>(CameraShake::Style::Count); ++style)
            {
                const auto value = static_cast<CameraShake::Style>(style);
                if (ImGui::Selectable(CameraShake::GetStyleName(value), value == settings.style))
                    settings.style = value;
            }
            ImGui::EndCombo();
        }

        ImGuiEx::Keyframeable::SliderFloat("Intensity", &settings.intensity, 0, 3,
                                           Types::KeyframeablePropertyType::CameraShakeIntensity, "%.2f",
                                           {.resetValue = 1.0f});
        ImGui::SetItemTooltip("Key it from 0 up and back for a hit");
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Speed");
        ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.35f);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::SliderFloat("##cameraShakeSpeed", &settings.speed, 0.1f, 4.0f, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("How fast it shakes, times the style's");
        ImGuiEx::Keyframeable::SliderFloat("Rotation", &settings.rotation, 0, 3,
                                           Types::KeyframeablePropertyType::CameraShakeRotation, "%.2f",
                                           {.resetValue = 1.0f});
        ImGui::SetItemTooltip("How much it turns, times the style's");
        ImGuiEx::Keyframeable::SliderFloat("Position", &settings.position, 0, 3,
                                           Types::KeyframeablePropertyType::CameraShakePosition, "%.2f",
                                           {.resetValue = 1.0f});
        ImGui::SetItemTooltip("How much it moves, times the style's");

        ImGui::EndDisabled();
        CameraShake::SetSettings(settings);
    }

    // The Lens Dirt section (with Features_LensFlare): its kind (made, or an image), how much and where it's lit, and
    // how it looks
    void DrawLensDirt()
    {
        if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_LensFlare))
            return;
        namespace Dirt = Components::LensDirt;
        // (Reset puts every setting of the dirt back to its default, off)
        bool reset = false;
        const bool open = ImGuiEx::Keyframeable::PanelSection(ICON_FA_DROPLET "  Lens Dirt", "lensdirt",
                                                              "Back to the defaults", &reset);
        if (reset)
        {
            Dirt::SetSettings({});
            Toasts::Show("Lens Dirt back to the defaults");
        }
        if (!open)
            return;
        auto settings = Dirt::GetSettings();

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
        const auto heading = [](const char* text) {
            ImGui::Dummy(ImVec2(0, 4));
            ImGui::TextDisabled("%s", text);
        };

        ImGui::Checkbox("Enable##lensDirt", &settings.enabled);
        ImGui::SetItemTooltip("Dirt on the lens, seen where bright light catches it");
        ImGui::BeginDisabled(!settings.enabled);

        label("Dirt");
        if (ImGui::BeginCombo("##lensDirtStyle", Dirt::GetStyleName(settings.style)))
        {
            for (int style = 0; style < static_cast<int>(Dirt::Style::Count); ++style)
            {
                const auto value = static_cast<Dirt::Style>(style);
                if (ImGui::Selectable(Dirt::GetStyleName(value), value == settings.style))
                    settings.style = value;
            }
            ImGui::EndCombo();
        }
        if (settings.style == Dirt::Style::Image)
        {
            label("Image");
            const auto name = settings.imagePath.empty()
                                  ? std::string("Choose...")
                                  : PathUtils::ToUtf8(PathUtils::FromUtf8(settings.imagePath).filename());
            if (ImGui::Button(std::format("{}##lensDirtImage", name).c_str(), ImVec2(-FLT_MIN, 0)))
            {
                if (const auto path = PathUtils::OpenFileDialog(
                        false, OFN_EXPLORER | OFN_FILEMUSTEXIST,
                        "Images\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.dds\0All Files\0*.*\0", "png"))
                    settings.imagePath = PathUtils::ToUtf8(*path);
            }
            ImGui::SetItemTooltip("%s", settings.imagePath.empty()
                                            ? "A lens dirt texture: the dirt light on black (it fills the picture)"
                                            : settings.imagePath.c_str());
            if (!settings.imagePath.empty())
                if (const auto problem = Dirt::GetImageError(settings.imagePath); !problem.empty())
                    ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1.0f), "Not drawn: %s", problem.c_str());
            slider("Rotation", "##lensDirtRotation", &settings.imageRotation, -180, 180, "%.0f\xC2\xB0");
            slider("Scale", "##lensDirtScale", &settings.imageScale, 0.25f, 4, "%.2fx");
            ImGui::SetItemTooltip("1 fills the picture; smaller leaves black (no dirt) round it");
        }

        label("Blend Mode");
        if (ImGui::BeginCombo("##lensDirtBlend", Dirt::GetBlendName(settings.blend)))
        {
            for (int blend = 0; blend < static_cast<int>(Dirt::Blend::Count); ++blend)
            {
                const auto value = static_cast<Dirt::Blend>(blend);
                if (ImGui::Selectable(Dirt::GetBlendName(value), value == settings.blend))
                    settings.blend = value;
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("How the dirt goes over the picture: Add and Screen brighten (Screen more gently), "
                              "Lighten only where the dirt is brighter, Overlay and Soft Light add contrast, Color Dodge "
                              "burns bright, Multiply darkens (grime)");

        slider("Amount", "##lensDirtAmount", &settings.amount, 0, 4);
        ImGui::SetItemTooltip("How bright the dirt is where it's lit");
        slider("Threshold", "##lensDirtThreshold", &settings.threshold, 0, 0.98f);
        ImGui::SetItemTooltip("How bright the picture is before it lights the dirt: lower, and more lights it");
        slider("Spread", "##lensDirtSpread", &settings.spread, 0, 1);
        ImGui::SetItemTooltip("How far from a bright spot the dirt is lit");
        label("Tint");
        ImGui::ColorEdit3("##lensDirtTint", glm::value_ptr(settings.tint), ImGuiColorEditFlags_Float);

        if (settings.style != Dirt::Style::Image)
        {
            heading("Look");
            slider("Density", "##lensDirtDensity", &settings.density, 0, 1);
            ImGui::SetItemTooltip("How much dirt there is");
            slider("Size", "##lensDirtSize", &settings.size, 0.3f, 3, "%.2fx");
            slider("Softness", "##lensDirtSoftness", &settings.softness, 0, 1);
            ImGui::SetItemTooltip("How blurred the dirt is (it's out of focus, on the lens)");
            label("Pattern");
            ImGui::SliderInt("##lensDirtSeed", &settings.seed, 1, 100, "%d", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetItemTooltip("Another scattering of the same dirt");
        }
        else
        {
            slider("Softness", "##lensDirtSoftness", &settings.softness, 0, 1);
            ImGui::SetItemTooltip("How blurred the image is");
        }

        heading("Lens Flare");
        slider("Flare Light", "##lensDirtFlare", &settings.flareLight, 0, 3);
        ImGui::SetItemTooltip("How much the Lens Flare's light lights the dirt around it (none while the flare's off "
                              "or hidden; Bright Lights' flares light it as bright parts do)");
        slider("Flare Spread", "##lensDirtFlareSpread", &settings.flareSpread, 0.05f, 1.5f);
        ImGui::SetItemTooltip("How far from the flare's light the dirt is lit");

        ImGui::EndDisabled();
        Dirt::SetSettings(settings);
    }

    // The Lens Flare section (Features_LensFlare): where its light is (the sun, or a pin picked on the picture), a
    // look to start from, and each part's amount, size and colour; Intensity and the pin are keyed on the timeline
    void DrawLensFlare()
    {
        if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_LensFlare))
            return;
        // (Reset puts every setting of the flare back to its default, off; a key it has stays)
        bool reset = false;
        const bool open = ImGuiEx::Keyframeable::PanelSection(ICON_FA_SUN "  Lens Flare", "lensflare",
                                                              "Back to the defaults", &reset);
        if (reset)
        {
            Components::LensFlare::SetSettings({});
            pickingFlare = false;
            flarePresetMessage.clear();
            Toasts::Show("Lens Flare back to the defaults");
        }
        if (!open)
            return;
        using namespace Components;
        using Type = Types::KeyframeablePropertyType;
        flareRowsShownAt = ImGui::GetFrameCount();
        auto settings = LensFlare::GetSettings();
        // (what hides the light is the game's depth buffer: where the flare can't read it, it shows over everything)
        const auto HideBehindNote = [](const LensFlare::Settings& flare) {
            if (!flare.hideBehind)
                return;
            ImGui::PushTextWrapPos(0.0f);
            if (!LensFlare::HideBehindWorks())
                ImGui::TextDisabled("Not working here: the game's depth isn't readable, so the flare can't tell what's "
                                    "in front of it and shows over everything.");
            else if (const auto open = LensFlare::LightInTheOpen())
                ImGui::TextDisabled("Its light is %.0f%% in the open now.", *open * 100.0f);
            ImGui::PopTextWrapPos();
        };

        const auto label = [](const char* text) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", text);
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.35f);
            ImGui::SetNextItemWidth(-FLT_MIN);
        };
        const auto slider = [&](const char* text, const char* id, float* value, float min, float max,
                                const char* format = "%.2f", ImGuiSliderFlags flags = 0) {
            label(text);
            ImGui::SliderFloat(id, value, min, max, format, ImGuiSliderFlags_AlwaysClamp | flags);
        };
        const auto heading = [](const char* text) {
            ImGui::Dummy(ImVec2(0, 4));
            ImGui::TextDisabled("%s", text);
        };

        ImGui::Checkbox("Enable##lensFlare", &settings.enabled);
        ImGui::BeginDisabled(!settings.enabled);

        label("Light");
        constexpr std::array SOURCES = {"The sun", "A spot of the map", "Bright lights (auto)"};
        int source = static_cast<int>(settings.source);
        if (ImGui::Combo("##lensFlareSource", &source, SOURCES.data(), static_cast<int>(SOURCES.size())))
            settings.source = static_cast<LensFlare::Source>(source);
        if (const auto picked = flarePicker.Poll())
            settings.track = *picked;
        if (settings.source == LensFlare::Source::Auto)
        {
            label("Lights");
            ImGui::SliderInt("##flareAutoLights", &settings.autoLights, 1, 8, "up to %d", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetItemTooltip("Each frame the brightest lights on the picture get a flare: the sun, lamps, "
                                  "windows, muzzle flashes...");
            slider("Brightness", "##flareAutoThreshold", &settings.autoThreshold, 0.5f, 0.99f);
            ImGui::SetItemTooltip("How bright something must be to get a flare: higher, only the brightest lights");
            slider("Spread", "##flareAutoSeparation", &settings.autoSeparation, 0.02f, 0.5f);
            ImGui::SetItemTooltip("How far apart two lights are at least (so one big light gets one flare)");
        }
        else if (settings.source == LensFlare::Source::Tracked)
        {
            // (a spot of the map only: a flare doesn't follow players)
            if (settings.track.kind == Types::TrackKind::Target)
                settings.track = {};
            if (ImGui::Button(pickingFlare             ? ICON_FA_CROSSHAIRS " Click the Picture..."
                              : flarePicker.IsWaiting() ? ICON_FA_CROSSHAIRS " Reading the depth..."
                                                        : ICON_FA_CROSSHAIRS " Pick on Picture##flareTrack"))
                pickingFlare = !pickingFlare;
            ImGui::SetItemTooltip("Then click a light of the map: the flare stays on it as the camera moves (Escape "
                                  "cancels)");
            ImGui::SameLine();
            if (settings.track.kind == Types::TrackKind::None)
                ImGui::TextDisabled("(none picked yet)");
            else if (!Components::Tracking::Project(settings.track))
                ImGui::TextDisabled("(not in view)");
            ImGui::Checkbox("Hide behind things##lensFlare", &settings.hideBehind);
            ImGui::SetItemTooltip("Fades out as walls, players and the like come in front of the spot");
            HideBehindNote(settings);
        }
        else
        {
            ImGui::Checkbox("Hide behind things##lensFlare", &settings.hideBehind);
            ImGui::SetItemTooltip("Fades out as walls, players and the like come in front of the sun");
            HideBehindNote(settings);
        }

        label("Look");
        if (ImGui::BeginCombo("##lensFlarePreset", "Start from..."))
        {
            const auto presets = LensFlare::GetPresetNames();
            for (std::size_t i = 0; i < presets.size(); ++i)
                if (ImGui::Selectable(presets[i]))
                    settings = LensFlare::ApplyPreset(settings, i);
            ImGui::EndCombo();
        }
        if (ImGui::Button("Load Optical Flares preset (.ofp)...##lensFlareOfp", ImVec2(-FLT_MIN, 0)))
        {
            if (const auto path = PathUtils::OpenFileDialog(
                    false, OFN_EXPLORER | OFN_FILEMUSTEXIST, "Optical Flares preset\0*.ofp\0All Files\0*.*\0", "ofp"))
            {
                if (const auto loaded = LensFlare::OpticalFlares::Import(*path, settings, flarePresetMessage))
                    settings = *loaded;
            }
        }
        ImGui::SetItemTooltip("Draws a Video Copilot Optical Flares preset: each of its glows, irises, streaks, rings, "
                              "hoops and spikes is drawn on its own along the line through the light, with its "
                              "brightness, size, place and colour. It is close to the plug-in's picture, not the same "
                              "(its textures, triggers and outlines are not drawn)");
        if (!settings.objects.empty())
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("Drawing %s: %zu parts. The glow, rays, streak, ghosts, arcs and halo below are off "
                                "while it's loaded; Intensity, Color (the colour of its parts that use the flare's), "
                                "Motion and Depth still apply.",
                                settings.objectsName.c_str(), settings.objects.size() / LensFlare::ObjectFloats);
            ImGui::PopTextWrapPos();
            label("Preset colors");
            constexpr const char* RECOLOR_MODES[] = {"As the preset has them", "Shift the hue", "Tint", "One color"};
            settings.recolorMode = std::clamp(settings.recolorMode, 0, 3);
            if (ImGui::BeginCombo("##lensFlareRecolor", RECOLOR_MODES[settings.recolorMode]))
            {
                for (int mode = 0; mode < 4; ++mode)
                    if (ImGui::Selectable(RECOLOR_MODES[mode], settings.recolorMode == mode))
                        settings.recolorMode = mode;
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("Changes the colors of the preset's parts: Shift the hue turns every colored part "
                                  "round the color wheel (white parts stay white), Tint multiplies them by a color, "
                                  "One color draws every part in that color at its own brightness");
            if (settings.recolorMode == 1)
                slider("Hue", "##lensFlareHueShift", &settings.hueShift, -180, 180, "%.0f\xC2\xB0");
            else if (settings.recolorMode >= 2)
            {
                label("Color");
                ImGui::ColorEdit3("##lensFlareRecolorColor", glm::value_ptr(settings.recolor),
                                  ImGuiColorEditFlags_Float);
            }
            if (ImGui::Button("Back to the built-in look##lensFlareOfpClear", ImVec2(-FLT_MIN, 0)))
            {
                settings.objects.clear();
                settings.objectsName.clear();
                flarePresetMessage.clear();
            }
        }
        if (!flarePresetMessage.empty())
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", flarePresetMessage.c_str());
            ImGui::PopTextWrapPos();
        }

        ImGuiEx::Keyframeable::SliderFloat("Intensity", &settings.intensity, 0, 3, Type::LensFlareIntensity, "%.2f",
                                           {.resetValue = 1.0f});
        label("Color");
        ImGui::ColorEdit3("##lensFlareColor", glm::value_ptr(settings.color), ImGuiColorEditFlags_Float);

        heading("Motion");
        slider("Rotation", "##flareRotation", &settings.rotation, -180, 180, "%.0f\xC2\xB0");
        ImGui::SetItemTooltip("Turns the whole flare about its light: the rays, the streak and the line of ghosts");
        slider("Spin", "##flareSpin", &settings.spin, -90, 90, "%.0f\xC2\xB0/s");
        ImGui::SetItemTooltip("Keeps turning it as the film plays (degrees a second)");
        slider("Flicker", "##flareFlicker", &settings.flicker, 0, 1);
        ImGui::SetItemTooltip("How much its brightness flickers (each auto light its own)");
        slider("Flicker Speed", "##flareFlickerSpeed", &settings.flickerSpeed, 0.5f, 30, "%.1f Hz");

        heading("Depth");
        // how far the light is now, so what these do can be seen (they change the flare as the camera moves closer
        // or away)
        if (settings.source == LensFlare::Source::Tracked)
        {
            if (const auto frame = LensFlare::GetFrame(Playback::GetTimelineTick()); frame && frame->light)
                ImGui::TextDisabled("The spot is %.0f units away (a flare's own size at 500)", frame->lightDepth);
        }
        else if (settings.source == LensFlare::Source::Sun)
        {
            ImGui::TextDisabled("The sun is as far as it gets: a Max Distance hides it");
        }
        else
        {
            ImGui::TextDisabled("Each light's distance is read from the picture");
        }
        slider("Max Distance", "##flareMaxDistance", &settings.maxDistance, 0, 10000,
               settings.maxDistance <= 0.0f ? "No limit" : "%.0f units", ImGuiSliderFlags_Logarithmic);
        // (the slider's low end is a drag from No limit: under 10 units hides every flare there is, so it is No limit)
        if (settings.maxDistance < 10.0f)
            settings.maxDistance = 0.0f;
        ImGui::SetItemTooltip("Lights farther than this fade out (from 70% of it), so a flare fades as the camera "
                              "moves away from its light");
        slider("Size by Distance", "##flareSizeByDistance", &settings.sizeByDistance, 0, 1);
        ImGui::SetItemTooltip("Lights nearer than 500 units get bigger flares, farther ones smaller (to 2x and a "
                              "quarter): the flare grows as the camera comes closer");
        ImGui::Checkbox("Blurred by Depth of Field##lensFlare", &settings.blurredByDepthOfField);
        ImGui::SetItemTooltip("The depth of field above blurs the flare as it blurs what's around the light");

        heading("Glow");
        slider("Amount", "##flareGlow", &settings.glow, 0, 2);
        slider("Size", "##flareGlowSize", &settings.glowSize, 0.01f, 0.6f, "%.3f");

        heading("Rays");
        label("Count");
        ImGui::SliderInt("##flareRays", &settings.rays, 0, 16, settings.rays == 0 ? "None" : "%d",
                         ImGuiSliderFlags_AlwaysClamp);
        slider("Amount", "##flareRayAmount", &settings.rayAmount, 0, 2);
        slider("Length", "##flareRayLength", &settings.rayLength, 0.05f, 1.5f);
        slider("Thinness", "##flareRaySharp", &settings.raySharpness, 0, 1);
        slider("Rotation", "##flareRayRotation", &settings.rayRotation, -180, 180, "%.0f\xC2\xB0");
        slider("Rainbow", "##flareRayRainbow", &settings.rayRainbow, 0, 1);
        ImGui::SetItemTooltip("Each ray its own colour");

        heading("Streak");
        slider("Amount", "##flareStreak", &settings.streak, 0, 2);
        slider("Length", "##flareStreakLength", &settings.streakLength, 0.1f, 2.5f);
        label("Color");
        ImGui::ColorEdit3("##flareStreakColor", glm::value_ptr(settings.streakColor), ImGuiColorEditFlags_Float);

        heading("Ghosts");
        label("Count");
        ImGui::SliderInt("##flareGhosts", &settings.ghosts, 0, 16, settings.ghosts == 0 ? "None" : "%d",
                         ImGuiSliderFlags_AlwaysClamp);
        label("Shape");
        constexpr std::array SHAPES = {"Round", "Hexagon", "Octagon"};
        int shape = static_cast<int>(settings.ghostShape);
        if (ImGui::Combo("##flareGhostShape", &shape, SHAPES.data(), static_cast<int>(SHAPES.size())))
            settings.ghostShape = static_cast<LensFlare::GhostShape>(shape);
        slider("Amount", "##flareGhostAmount", &settings.ghostAmount, 0, 1.5f);
        slider("Size", "##flareGhostSize", &settings.ghostSize, 0.01f, 0.25f, "%.3f");
        slider("Spacing", "##flareGhostSpacing", &settings.ghostSpacing, 0.05f, 0.6f);
        slider("Rainbow", "##flareGhostRainbow", &settings.ghostRainbow, 0, 1);
        slider("Rings", "##flareGhostRing", &settings.ghostRing, 0, 1);
        ImGui::SetItemTooltip("0 filled discs, 1 only their rims (rings)");

        heading("Arcs");
        label("Count");
        ImGui::SliderInt("##flareArcs", &settings.arcs, 0, 6, settings.arcs == 0 ? "None" : "%d",
                         ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("Crescents of big rings beyond the picture's centre, as an old lens's");
        slider("Amount", "##flareArcAmount", &settings.arcAmount, 0, 1.5f);
        slider("Size", "##flareArcSize", &settings.arcSize, 0.1f, 0.8f);

        heading("Halo");
        slider("Amount", "##flareHalo", &settings.halo, 0, 1.5f);
        slider("Radius", "##flareHaloRadius", &settings.haloRadius, 0.05f, 0.8f);
        slider("Centre", "##flareHaloCentre", &settings.haloCenter, 0, 1);
        ImGui::SetItemTooltip("Where the ring is centred: 0 on the light, 1 on the picture's centre");
        slider("Rainbow", "##flareHaloRainbow", &settings.haloRainbow, 0, 1);

        ImGui::EndDisabled();
        LensFlare::SetSettings(settings);
    }

    // The Lens section: the lens, and in it the Depth of Field, the Lens Flare and the Lens Dirt, each a band of its
    // own (open or closed as it was left) a little in from the section's. The Depth of Field is the Look menu's, drawn
    // here
    void DrawLens()
    {
        const auto visualsMenu = UIManager::Get().GetUIComponent<VisualsMenu>(Component::VisualsMenu);
        // (a key of the depth of field's or the lens flare's picked on the timeline: the section and its band open, and
        // its row shows)
        visualsMenu->ShowRequestedLensRow();
        if (!ImGuiEx::Keyframeable::PanelSection(ICON_FA_CIRCLE_DOT "  Lens", "lens"))
            return;
        DrawLensControls();
        const auto inset = std::floor(ImGui::GetFontSize() * 0.6f);
        ImGui::Indent(inset);
        visualsMenu->RenderDepthOfFieldSection();
        DrawLensFlare();
        DrawLensDirt();
        ImGui::Unindent(inset);
    }

    void CameraMenu::Render()
    {
        // (scrolls: the node list can make it longer than the panel)
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar;
        // stays behind the tool windows (Preferences, Controls...) when clicked
        flags |= ImGuiWindowFlags_NoBringToFrontOnFocus;
        ImGui::Begin("Camera", NULL, flags);

        if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
        {
            UI::DrawInaccessibleTabWarning();
            ImGui::End();
            return;
        }

        auto& cameraManager = Components::CameraManager::Get();

        if (ImGuiEx::Keyframeable::PanelSection(ICON_FA_CAMERA "  Camera", "camera"))
        {
            DrawModes();
            ImGui::Dummy(ImVec2(0.0f, 2.0f));

            switch (cameraManager.GetActiveCamera()->GetMode())
            {
                case Components::Camera::Mode::FirstPerson:
                    DrawFirstPersonSettings();
                    break;
                case Components::Camera::Mode::ThirdPerson:
                    DrawThirdPersonSettings();
                    break;
                case Components::Camera::Mode::Free:
                    DrawFreeCameraSettings();
                    break;
                case Components::Camera::Mode::Orbit:
                    DrawOrbitCameraSettings();
                    break;
                case Components::Camera::Mode::Bone:
                    DrawBoneCameraSettings();
                    break;
                case Components::Camera::Mode::Dolly:
                    DrawDollycamSettings();
                    break;
                default:
                    break;
            }
        }

        DrawLens();
        DrawCameras();
        DrawCampath();
        DrawAutoEase();
        DrawCameraShake();

        ImGui::End();
    }

    void CameraMenu::Release()
    {
    }
}  // namespace IWXMVM::UI
