#include "StdInclude.hpp"
#include "GameView.hpp"
#include "UI/Components/CaptureMenu.hpp"

#include "UI/Theme.hpp"

#include "UI/ImGuiEx/ImGuiExtensions.hpp"
#include "Mod.hpp"
#include "D3D9.hpp"
#ifdef IRIS_RT
#include "D3D11.hpp"
#endif
#include "Renderer.hpp"
#include "UI/UIManager.hpp"
#include "Utilities/PathUtils.hpp"
#include "Utilities/MathUtils.hpp"
#include "Events.hpp"
#include "Input.hpp"
#include "Components/Rewinding.hpp"
#include "Components/CaptureManager.hpp"
#include "Graphics/Graphics.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "Components/Playback.hpp"
#include "Components/KeyframeManager.hpp"
#include "UI/Commands.hpp"
#include "UI/CameraSwitch.hpp"
#include "UI/Toasts.hpp"
#include "UI/Layout.hpp"
#include "UI/LookWidgets.hpp"
#include "UI/ReadoutMath.hpp"
#include "UI/TimelineMath.hpp"
#include "UI/AreaMap.hpp"
#include "UI/ViewMenu.hpp"
#include "UI/ActorActions.hpp"
#include "UI/ImGuiEx/KeyframeableControls.hpp"
#include "Components/Actors.hpp"
#include "Components/LiveActors.hpp"
#include "Components/QualityLogic.hpp"
#include "Components/AddressSpaceLogic.hpp"

#include "imgui_internal.h"

namespace IWXMVM::UI
{
    ImVec2 ClampImage(ImVec2 window)
    {
        // the shape of the frame the game draws (its back buffer), else of the window
        float aspectRatio = ImGui::GetIO().DisplaySize.x / ImGui::GetIO().DisplaySize.y;
        if (const auto backBuffer = Renderer::GetBackBufferSize(); backBuffer && backBuffer->x > 0 && backBuffer->y > 0)
            aspectRatio = backBuffer->x / backBuffer->y;

        if (window.x / window.y > aspectRatio)
        {
            // If too wide, adjust width
            window.x = window.y * aspectRatio;
        }
        else if (window.x / window.y < aspectRatio)
        {
            // If too tall, adjust height
            window.y = window.x / aspectRatio;
        }

        return ImVec2(window.x, window.y);
    }

    bool wasGizmoButtonClickedThisFrame = false;

    namespace
    {
        // The outline of a button drawn by hand here, as ImGui draws its own in a built-in look that has frames
        // outlined (Classic's are as they have always been: filled alone)
        void DrawButtonOutline(ImDrawList* drawList, ImVec2 min, ImVec2 max, float alpha)
        {
            const auto& style = ImGui::GetStyle();
            if (Theme::CurrentLook() && style.FrameBorderSize > 0.0f)
                drawList->AddRect(min, max, ImGui::GetColorU32(ImGuiCol_Border, alpha), style.FrameRounding,
                                  ImDrawFlags_None, style.FrameBorderSize);
        }

        // What the gizmo has hold of, which its buttons say and do differently for
        struct GizmoSubject
        {
            // (an actor walking a path turns its whole path around where it stands, as on the Actors tab)
            bool onPath = false;
            bool isProp = false;
            // (one that turns up and down and over too, not about up alone: an effect, a person, a dog, a killstreak)
            bool tilts = false;
        };

        GizmoSubject GetGizmoSubject()
        {
            GizmoSubject subject;
            if (GFX::GraphicsManager::Get().GetGizmoTarget() == GFX::GizmoTarget::Actor)
            {
                const auto selected = Components::Actors::GetSelected();
                const auto actor = selected ? Components::Actors::GetActor(*selected) : std::nullopt;
                subject.onPath = actor && actor->movement == Types::ActorMovement::Path;
                subject.isProp = actor && actor->placedProp.has_value();
                subject.tilts = actor && !subject.isProp && Components::Actors::CanTilt(*actor);
            }
            return subject;
        }

        // Turn's name, which says it turns a path whole when that is what it does
        const char* GetTurnName(const GizmoSubject& subject)
        {
            return subject.onPath && !Components::Actors::GetSelectedWaypoint()
                       ? "Turn its whole path around where it stands"
                       : "Turn";
        }

        // What a gizmo button says over it, in the row and in a look's strip alike: its name and key and, for Turn,
        // how it snaps and what its rings do
        std::string GetGizmoTooltip(GFX::GizmoMode mode, const char* name, bool disabled, const GizmoSubject& subject)
        {
            auto& graphicsManager = GFX::GraphicsManager::Get();
            // (Turn's key, R unless changed)
            const auto key = mode == GFX::GizmoMode::Rotate && !disabled ? Commands::GetShortcut("gizmo.rotate")
                                                                         : std::string();
            const bool actorRotation =
                mode == GFX::GizmoMode::Rotate && graphicsManager.GetGizmoTarget() == GFX::GizmoTarget::Actor;
            const auto lead = std::format("{}{}{}", name, key.empty() ? "" : "  ", key);
            if (actorRotation && subject.isProp)
                return std::format("{}\nHold Shift to snap by 15 degrees.\nRight-click to switch rotation space ({}).",
                                   lead, graphicsManager.UsesWorldRotation() ? "World" : "Local");
            if (actorRotation && subject.tilts)
                return std::format("{}\nHold Shift to snap by 15 degrees.\nThe green ring tilts it up and down, "
                                   "the red one leans it over.",
                                   lead);
            if (actorRotation)
                return std::format("{}\nHold Shift to snap by 15 degrees.", lead);
            return key.empty() ? std::string(name) : std::format("{} ({})", name, key);
        }
    }  // namespace

    // The gizmo's modes at the top left of the picture, for campath nodes and actors alike. Over the image, so in its
    // window, which takes no mouse input (see Render): they are drawn and hit-tested by hand, and are part of the
    // overlay, so the view's picking and gizmo leave their clicks.
    void GameView::DrawGizmoControls(bool viewHovered)
    {
        auto& graphicsManager = GFX::GraphicsManager::Get();
        const bool gizmoShown = graphicsManager.IsGizmoShown();
        const auto subject = GetGizmoSubject();

        struct Button
        {
            const char* icon;
            GFX::GizmoMode mode;
            const char* tooltip;
            const char* name;  // for the harness
            bool disabled = false;
        };
        const std::array<Button, 3> buttons = {{
            {ICON_FA_MAXIMIZE, GFX::GizmoMode::TranslateLocal, "Move along its own axes", "view.gizmo.local"},
            {ICON_FA_ARROWS_UP_DOWN_LEFT_RIGHT, GFX::GizmoMode::TranslateGlobal, "Move along the world's axes",
             "view.gizmo.world"},
            {ICON_FA_ROTATE, GFX::GizmoMode::Rotate, GetTurnName(subject), "view.gizmo.rotate"},
        }};

        const auto& style = ImGui::GetStyle();
        const auto size = ImGui::GetFontSize() * 2;
        const auto spacing = size / 10;
        const auto offset = ImGui::GetFontSize() * 0.833f;
        auto drawList = ImGui::GetWindowDrawList();
        auto min = viewportPosition + ImVec2(offset, offset);
        for (const auto& button : buttons)
        {
            if (!gizmoShown)
                break;
            const auto max = min + ImVec2(size, size);
            const bool hovered = viewHovered && ImGui::IsMouseHoveringRect(min, max);
            const bool current = graphicsManager.GetGizmoMode() == button.mode;
            if (hovered && !button.disabled && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                graphicsManager.SetGizmoMode(button.mode);
                wasGizmoButtonClickedThisFrame = true;
            }
            const bool actorRotation = button.mode == GFX::GizmoMode::Rotate &&
                                       graphicsManager.GetGizmoTarget() == GFX::GizmoTarget::Actor;
            if (hovered && actorRotation && subject.isProp && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            {
                graphicsManager.SetWorldRotation(!graphicsManager.UsesWorldRotation());
                wasGizmoButtonClickedThisFrame = true;
            }

            // as ImGui's buttons look, the current mode's pressed
            const auto color = button.disabled                                        ? ImGuiCol_Button
                               : hovered && ImGui::IsMouseDown(ImGuiMouseButton_Left) ? ImGuiCol_ButtonActive
                               : hovered                                              ? ImGuiCol_ButtonHovered
                               : current                                              ? ImGuiCol_ButtonActive
                                                                                      : ImGuiCol_Button;
            const auto alpha = button.disabled ? style.DisabledAlpha : 1.0f;
            drawList->AddRectFilled(min, max, ImGui::GetColorU32(color, alpha), style.FrameRounding);
            DrawButtonOutline(drawList, min, max, alpha);
            const auto iconSize = ImGui::CalcTextSize(button.icon);
            drawList->AddText(ImFloor(min + (ImVec2(size, size) - iconSize) * 0.5f),
                              ImGui::GetColorU32(ImGuiCol_Text, alpha), button.icon);
            if (hovered)
                ImGui::SetTooltip("%s", GetGizmoTooltip(button.mode, button.tooltip, button.disabled, subject).c_str());

            overlay.emplace_back(min, max);
            ImGuiEx::Keyframeable::RecordRect(button.name, min, max);
            min.x = max.x + spacing;
        }

        DrawPathPointRow(viewHovered, min, gizmoShown, subject.onPath);
    }

    // The selected point of an actor's path, as a row of buttons from min: after the gizmo's buttons, or beside a
    // look's strip
    void GameView::DrawPathPointRow(bool viewHovered, ImVec2 min, bool gizmoShown, bool onPath)
    {
        auto& graphicsManager = GFX::GraphicsManager::Get();
        const auto& style = ImGui::GetStyle();
        const auto size = ImGui::GetFontSize() * 2;
        const auto spacing = size / 10;
        auto drawList = ImGui::GetWindowDrawList();

        // the selected point of its path, after them: take it out, insert one before the next, or click more after it
        if (!onPath || graphicsManager.IsPlacingPathPoints() ||
            !UIManager::Get().IsShown(PanelLogic::Page::Actors))
            return;
        const auto selected = Components::Actors::GetSelected();
        const auto actor = selected ? Components::Actors::GetActor(*selected) : std::nullopt;
        const auto point = Components::Actors::GetSelectedWaypoint();
        if (!actor || !point || *point >= actor->path.size())
            return;
        const auto id = actor->id;
        const auto at = *point;
        const bool last = at + 1 >= actor->path.size();
        const auto middle = last ? actor->path[at] : (actor->path[at] + actor->path[at + 1]) * 0.5f;
        if (gizmoShown)
            min.x += spacing * 4;
        // (its name, as a chip)
        const auto name = at == 0 ? std::string("Start") : std::format("Point {}", at);
        const auto nameSize = ImGui::CalcTextSize(name.c_str());
        const auto nameMax = min + ImVec2(nameSize.x + style.FramePadding.x * 2, size);
        drawList->AddRectFilled(min, nameMax, ImGui::GetColorU32(ImGuiCol_FrameBg), style.FrameRounding);
        DrawButtonOutline(drawList, min, nameMax, 1.0f);
        drawList->AddText(ImFloor(ImVec2(min.x + style.FramePadding.x, min.y + (size - nameSize.y) * 0.5f)),
                          ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
        overlay.emplace_back(min, nameMax);
        min.x = nameMax.x + spacing;

        struct PointButton
        {
            const char* icon;
            std::string tooltip;
            const char* name;
            bool disabled;
            std::function<void()> run;
        };
        const auto deleteKey = Commands::GetShortcut("edit.delete");
        const std::array<PointButton, 3> pointButtons = {{
            {ICON_FA_TRASH,
             actor->path.size() <= 1 ? std::string("A path keeps at least one point")
             : deleteKey.empty()     ? std::string("Removes this point")
                                     : std::format("Removes this point ({})", deleteKey),
             "view.point.delete", actor->path.size() <= 1, [id, at] { ActorActions::DeletePathPoint(id, at); }},
            {ICON_FA_CODE_COMMIT,
             last ? std::string("The last point: click more after it with Add points")
                  : std::string("Puts a point halfway to the next one"),
             "view.point.insert", last,
             [id, at, middle] {
                 ActorActions::InsertPathPoint(id, at, middle + glm::vec3(0.0f, 0.0f, 64.0f),
                                               glm::vec3(0.0f, 0.0f, -1.0f));
             }},
            {ICON_FA_PLUS, "Add points after this one: click the ground for each, Enter when done", "view.point.add",
             false,
             [at] {
                 Components::Actors::SelectWaypoint(at);
                 GFX::GraphicsManager::Get().SetPlacingPathPoints(true);
             }},
        }};
        for (const auto& button : pointButtons)
        {
            const auto max = min + ImVec2(size, size);
            const bool hovered = viewHovered && ImGui::IsMouseHoveringRect(min, max);
            if (hovered && !button.disabled && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            {
                button.run();
                wasGizmoButtonClickedThisFrame = true;
            }
            const auto color = button.disabled                                        ? ImGuiCol_Button
                               : hovered && ImGui::IsMouseDown(ImGuiMouseButton_Left) ? ImGuiCol_ButtonActive
                               : hovered                                              ? ImGuiCol_ButtonHovered
                                                                                      : ImGuiCol_Button;
            const auto alpha = button.disabled ? style.DisabledAlpha : 1.0f;
            drawList->AddRectFilled(min, max, ImGui::GetColorU32(color, alpha), style.FrameRounding);
            DrawButtonOutline(drawList, min, max, alpha);
            const auto iconSize = ImGui::CalcTextSize(button.icon);
            drawList->AddText(ImFloor(min + (ImVec2(size, size) - iconSize) * 0.5f),
                              ImGui::GetColorU32(ImGuiCol_Text, alpha), button.icon);
            if (hovered)
                ImGui::SetTooltip("%s", button.tooltip.c_str());
            overlay.emplace_back(min, max);
            ImGuiEx::Keyframeable::RecordRect(button.name, min, max);
            min.x = max.x + spacing;
        }
    }

    bool GameView::UsesToolStrip()
    {
        return Theme::CurrentLook() && PreferencesConfiguration::Get().uiToolStrip;
    }

    bool GameView::UsesReadouts()
    {
        return Theme::CurrentLook() && PreferencesConfiguration::Get().uiReadouts;
    }

    bool GameView::UsesSceneList()
    {
        return UsesToolStrip() && PreferencesConfiguration::Get().uiSceneList;
    }

    namespace
    {
        // the numbers of the strip's buttons and the chips, for their motion (UI/LookWidgets.hpp)
        enum WidgetId : std::uint32_t
        {
            ADD_ID = 0x5101,
            SCENE_ID,
            CAMERA_ID,
            MOVE_LOCAL_ID,
            MOVE_WORLD_ID,
            TURN_ID,
            REC_ID,
            FORMAT_ID,
            TIME_ID,
        };

        // the camera in use, as the strip's camera button sees it (UI/CameraSwitch.hpp)
        CameraSwitch::Kind CameraInUse()
        {
            switch (Components::CameraManager::Get().GetActiveCamera()->GetMode())
            {
                case Components::Camera::Mode::Free:
                    return CameraSwitch::Kind::Free;
                case Components::Camera::Mode::Dolly:
                    return CameraSwitch::Kind::Dolly;
                default:
                    return CameraSwitch::Kind::Other;
            }
        }
    }  // namespace

    // A built-in look's strip down the picture's left edge, in the gizmo row's place: Add, which opens the view's menu
    // for the ground where the camera looks, the scene list, the camera, which switches between the free and the dolly
    // camera as Blender's camera icon does and, while the gizmo is up, its three modes. Over the image, so drawn and
    // hit-tested by hand as the row is, and part of the overlay, so the view's picking and gizmo leave its clicks.
    void GameView::DrawToolStrip(bool viewHovered)
    {
        namespace Widgets = LookWidgets;
        auto& graphicsManager = GFX::GraphicsManager::Get();
        const bool gizmoShown = graphicsManager.IsGizmoShown();
        const auto subject = GetGizmoSubject();

        enum class Kind
        {
            Add,
            Scene,
            Camera,
            Gizmo
        };
        struct Entry
        {
            Kind kind;
            GFX::GizmoMode mode;
            const char* name;  // for the harness
        };
        std::vector<Entry> entries;
        std::vector<Widgets::StripButton> buttons;

        entries.push_back({Kind::Add, GFX::GizmoMode::TranslateLocal, "view.strip.add"});
        buttons.push_back({ADD_ID, "+", "Add an actor, a killstreak, an effect or a prop where the camera looks",
                           false, true, true});

        // (the scene list beside the strip: lit while it is open)
        entries.push_back({Kind::Scene, GFX::GizmoMode::TranslateLocal, "view.strip.scene"});
        buttons.push_back({SCENE_ID, ICON_FA_LIST,
                           "The scene list: its actors, effects, props and lights, to select, hide or fly to",
                           PreferencesConfiguration::Get().uiSceneList, true, false});

        // (the camera: the free camera and the dolly camera, back and forth, as Blender's camera icon switches its
        // view; lit in the dolly camera. Out of a demo it says why not.)
        {
            const auto inUse = CameraInUse();
            const auto reason = Commands::GetUnavailableReason("camera.toggle");
            auto& cameraManager = Components::CameraManager::Get();
            entries.push_back({Kind::Camera, GFX::GizmoMode::TranslateLocal, "view.strip.camera"});
            buttons.push_back({CAMERA_ID, ICON_FA_VIDEO,
                               reason ? *reason
                                      : CameraSwitch::Tooltip(
                                            inUse, cameraManager.GetCameraModeLabel(cameraManager.GetActiveCamera()->GetMode()),
                                            Commands::GetShortcut("camera.toggle")),
                               CameraSwitch::IsLit(inUse), !reason.has_value(), false});
        }

        if (gizmoShown)
        {
            buttons.back().separatorAfter = true;
            const auto current = graphicsManager.GetGizmoMode();
            const auto addMode = [&](std::uint32_t id, const char* icon, GFX::GizmoMode mode, const char* label,
                                     const char* name) {
                entries.push_back({Kind::Gizmo, mode, name});
                buttons.push_back({id, icon, GetGizmoTooltip(mode, label, false, subject), current == mode, true, false});
            };
            addMode(MOVE_LOCAL_ID, ICON_FA_MAXIMIZE, GFX::GizmoMode::TranslateLocal, "Move along its own axes",
                    "view.gizmo.local");
            addMode(MOVE_WORLD_ID, ICON_FA_ARROWS_UP_DOWN_LEFT_RIGHT, GFX::GizmoMode::TranslateGlobal,
                    "Move along the world's axes", "view.gizmo.world");
            addMode(TURN_ID, ICON_FA_ROTATE, GFX::GizmoMode::Rotate, GetTurnName(subject), "view.gizmo.rotate");
        }

        Widgets::Pointer pointer;
        pointer.position = ImGui::GetIO().MousePos;
        // (only over the picture: a button the picture is too small for is cut off, and takes no click either)
        pointer.hovering = viewHovered && ImGui::IsMouseHoveringRect(viewportPosition, viewportPosition + viewportSize);
        pointer.clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        pointer.down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        pointer.rightClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Right);

        const auto fontSize = ImGui::GetFontSize();
        const auto offset = std::floor(fontSize * 0.85f);
        const auto strip = Widgets::DrawStrip(ImGui::GetWindowDrawList(), UIManager::Get().GetIconFont(),
                                              viewportPosition + ImVec2(offset, offset), buttons, pointer);

        // (a panel is one piece: its clicks between the buttons are the strip's too; round buttons float apart)
        const auto* look = Theme::CurrentLook();
        if (!look || look->tabs != Styles::Tabs::Round)
            overlay.emplace_back(strip.min, strip.max);
        for (std::size_t i = 0; i < entries.size(); ++i)
        {
            overlay.emplace_back(strip.buttonMin[i], strip.buttonMax[i]);
            ImGuiEx::Keyframeable::RecordRect(entries[i].name, strip.buttonMin[i], strip.buttonMax[i]);
        }

        if (strip.clicked >= 0)
        {
            const auto index = static_cast<std::size_t>(strip.clicked);
            wasGizmoButtonClickedThisFrame = true;
            switch (entries[index].kind)
            {
                case Kind::Add:
                {
                    // the right-click menu of the ground at the middle of the picture, beside the button
                    const auto middle = viewportPosition + viewportSize * 0.5f;
                    const auto [origin, direction] = GFX::GetViewRay({middle.x, middle.y});
                    ViewMenu::Open(std::nullopt,
                                   {strip.buttonMax[index].x + std::floor(fontSize * 0.4f), strip.buttonMin[index].y},
                                   origin, direction);
                    break;
                }
                case Kind::Scene:
                    Commands::Run("view.sceneList");
                    break;
                case Kind::Camera:
                    Commands::Run("camera.toggle");
                    break;
                case Kind::Gizmo:
                    graphicsManager.SetGizmoMode(entries[index].mode);
                    break;
            }
        }
        // (right-clicking Turn on a prop switches its rotation space, as it does in the row)
        if (strip.rightClicked >= 0)
        {
            const auto& entry = entries[static_cast<std::size_t>(strip.rightClicked)];
            if (entry.kind == Kind::Gizmo && entry.mode == GFX::GizmoMode::Rotate && subject.isProp &&
                graphicsManager.GetGizmoTarget() == GFX::GizmoTarget::Actor)
            {
                graphicsManager.SetWorldRotation(!graphicsManager.UsesWorldRotation());
                wasGizmoButtonClickedThisFrame = true;
            }
        }

        // (the scene list's card beside the strip, if it is open; the selected path point's buttons beside that)
        const auto beside = std::floor(fontSize * 0.5f);
        if (UsesSceneList())
            PlaceSceneList(ImVec2(strip.max.x + beside, strip.min.y));
        DrawPathPointRow(viewHovered,
                         ImVec2((sceneList ? sceneList->second.x : strip.max.x) + beside, strip.buttonMin.front().y),
                         false, subject.onPath);
    }

    // The actors of the scene as the scene list shows them: the group each is in, its icon (a light's in its color),
    // its name and whether it is hidden; kept until the actors change, as copying them all is for a frame that does.
    void GameView::UpdateSceneItems()
    {
        const auto generation = Components::Actors::GetGeneration();
        if (sceneItemsGeneration == generation)
            return;
        sceneItemsGeneration = generation;
        sceneItems.clear();
        using SceneListMath::Group;
        for (const auto& actor : Components::Actors::GetActors())
        {
            SceneList::Item item;
            item.id = actor.id;
            item.name = actor.name;
            item.hidden = actor.hidden;
            item.group = SceneListMath::GroupOf(actor.effect.has_value(), actor.light.has_value(),
                                                actor.light && actor.light->particles.has_value(),
                                                actor.placedProp.has_value());
            switch (item.group)
            {
                case Group::Effects:
                    item.icon = ICON_FA_WAND_MAGIC_SPARKLES;
                    break;
                case Group::Props:
                    item.icon = actor.placedProp->IsImage() ? ICON_FA_IMAGE : ICON_FA_CUBE;
                    break;
                case Group::Lights:
                case Group::Particles:
                {
                    item.icon = item.group == Group::Particles ? ICON_FA_FIRE : ICON_FA_LIGHTBULB;
                    // (bright enough to see, however dark the light is)
                    const auto color =
                        actor.light->color /
                        std::max({actor.light->color.r, actor.light->color.g, actor.light->color.b, 0.01f});
                    item.tint = IM_COL32(static_cast<int>(color.r * 255.0f + 0.5f),
                                         static_cast<int>(color.g * 255.0f + 0.5f),
                                         static_cast<int>(color.b * 255.0f + 0.5f), 255);
                    break;
                }
                case Group::Actors:
                    switch (Components::Actors::GetActorKind(actor))
                    {
                        case Types::ActorKind::Dog:
                            item.icon = ICON_FA_DOG;
                            break;
                        case Types::ActorKind::Vehicle:
                            item.icon = ICON_FA_HELICOPTER;
                            break;
                        case Types::ActorKind::Mortar:
                            item.icon = ICON_FA_BOMB;
                            break;
                        default:
                            item.icon = ICON_FA_PERSON;
                            break;
                    }
                    break;
            }
            sceneItems.push_back(std::move(item));
        }
    }

    // Where the scene list's card goes, from topLeft: as big as its lines and the room the picture leaves it allow
    // (clear of the mode strip and the messages along its bottom). Its pane is drawn here, in the picture's own draw
    // list, and its rectangle is part of the overlay, so the view's picking and gizmo leave its clicks; its rows follow
    // after the picture (DrawSceneList), where a child window can scroll and be clicked.
    void GameView::PlaceSceneList(ImVec2 topLeft)
    {
        sceneList.reset();
        UpdateSceneItems();
        const auto fontSize = ImGui::GetFontSize();
        const auto bottom = std::min(viewportPosition.y + viewportSize.y - std::floor(fontSize * 3.0f),
                                     topLeft.y + viewportSize.y * 0.8f);
        const auto right = viewportPosition.x + viewportSize.x - std::floor(fontSize * 0.85f);
        const auto card = SceneList::Fit(fontSize, ImVec2(right - topLeft.x, bottom - topLeft.y), sceneItems);
        if (!card.shown)
            return;
        const ImVec2 max(topLeft.x + card.width, topLeft.y + card.height);
        sceneList = std::make_pair(topLeft, max);
        LookWidgets::DrawCard(ImGui::GetWindowDrawList(), topLeft, max);
        overlay.emplace_back(topLeft, max);
        ImGuiEx::Keyframeable::RecordRect("view.scene.card", topLeft, max);
    }

    // The scene list's rows, in a child window over the card's pane, and what was asked of them: a click selects an
    // actor, a double-click flies the camera to it, the eye hides it, the menu duplicates or deletes it, the cross
    // closes the list. The actor under the mouse is lit in the view.
    void GameView::DrawSceneList()
    {
        auto& graphicsManager = GFX::GraphicsManager::Get();
        if (!sceneList)
        {
            graphicsManager.SetOutlinerHoveredActor(std::nullopt);
            return;
        }
        const auto result = SceneList::Draw(sceneList->first, sceneList->second, sceneItems,
                                            Components::Actors::GetSelected(), UIManager::Get().GetIconFont());
        graphicsManager.SetOutlinerHoveredActor(result.hovered);
        switch (result.act)
        {
            case SceneList::Result::Act::Select:
                Components::Actors::Select(result.id);
                graphicsManager.FocusActor(result.id);
                break;
            case SceneList::Result::Act::GoTo:
                ActorActions::GoTo(result.id);
                graphicsManager.FocusActor(result.id);
                break;
            case SceneList::Result::Act::Duplicate:
                ActorActions::Duplicate(result.id);
                break;
            case SceneList::Result::Act::Delete:
                ActorActions::Delete(result.id);
                break;
            case SceneList::Result::Act::ToggleHidden:
                if (auto actor = Components::Actors::GetActor(result.id))
                {
                    actor->hidden = !actor->hidden;
                    Components::Actors::Update(*actor);
                }
                break;
            case SceneList::Result::Act::Close:
                Commands::Run("view.sceneList");
                break;
            case SceneList::Result::Act::None:
                break;
        }
    }

    // A built-in look's chips in a row along the picture's foot, just over its bar of shortcuts (bottom is that bar's
    // top): REC and how long it has recorded, the output's size and rate, and the film's time, at the left, in the
    // middle or at the right as the look has them. They take no clicks, so they are not part of the overlay. Returns
    // the top of the row, or bottom if none is drawn, which the messages stand over.
    float GameView::DrawReadouts(float bottom)
    {
        namespace Widgets = LookWidgets;
        const auto* look = Theme::CurrentLook();
        if (!look)
            return bottom;
        const auto fontSize = ImGui::GetFontSize();
        const auto margin = std::floor(fontSize * 0.85f);
        const auto gap = std::floor(fontSize * 0.4f);

        auto& captureManager = Components::CaptureManager::Get();
        const auto& settings = captureManager.GetCaptureSettings();
        std::vector<Widgets::Chip> chips;
        if (captureManager.IsCapturing() && !captureManager.IsRestarting())
        {
            const auto seconds = settings.framerate > 0 ? static_cast<double>(captureManager.GetCapturedFrameCount()) /
                                                              static_cast<double>(settings.framerate)
                                                        : 0.0;
            chips.push_back({REC_ID, "", "REC", ReadoutMath::FormatClock(seconds), true});
        }
        if (settings.resolution.width > 0 && settings.resolution.height > 0 && settings.framerate > 0)
            chips.push_back({FORMAT_ID, ICON_FA_FILM, settings.resolution.ToString(),
                             std::format("{} fps", settings.framerate)});
        const auto tick = Components::Playback::GetTimelineTick();
        const auto end = Components::Playback::GetTimelineEnd();
        auto time = ReadoutMath::FormatClock(tick / 1000.0);
        if (end > 0)
            time += " / " + ReadoutMath::FormatClock(end / 1000.0);
        chips.push_back({TIME_ID, ICON_FA_CLOCK, "", time});

        // (a narrow picture has room for the chips of what matters most only: the output's go first, then REC's)
        const auto available = viewportSize.x - margin * 2.0f;
        const auto widthOf = [&] {
            auto total = gap * static_cast<float>(chips.size() - 1);
            for (const auto& chip : chips)
                total += Widgets::MeasureChip(chip).x;
            return total;
        };
        for (const auto id : {FORMAT_ID, REC_ID})
            if (widthOf() > available)
                std::erase_if(chips, [&](const Widgets::Chip& chip) { return chip.id == id && chips.size() > 1; });
        const auto total = std::floor(widthOf());
        const auto height = Widgets::MeasureChip(chips.back()).y;
        // a picture too short for the row and its bar has none
        if (total > available ||
            viewportSize.y < height + (viewportPosition.y + viewportSize.y - bottom) + margin * 2.0f)
            return bottom;

        const auto rowBottom = std::floor(bottom - std::floor(fontSize * 0.5f));
        const auto rowTop = rowBottom - height;
        float x = viewportPosition.x + margin;
        switch (look->readouts)
        {
            case Styles::Readouts::Centre:
                x = viewportPosition.x + std::floor((viewportSize.x - total) * 0.5f);
                break;
            case Styles::Readouts::Right:
                x = viewportPosition.x + viewportSize.x - margin - total;
                break;
            case Styles::Readouts::Left:
                // (not under the strip or the scene list, which a short picture lets reach down to its foot)
                for (const auto& [from, to] : overlay)
                    if (to.y > rowTop && from.y < rowBottom && from.x < x + total && to.x > x)
                        x = std::max(x, to.x + gap);
                break;
        }
        auto* drawList = ImGui::GetWindowDrawList();
        for (const auto& chip : chips)
        {
            const auto drawn = Widgets::DrawChip(drawList, ImVec2(x + Widgets::MeasureChip(chip).x, rowTop), chip);
            x = drawn.second.x + gap;
        }
        return rowTop;
    }

    // A click on nothing in the view (not in the panels around it, nor on the gizmo's buttons, the strip or a
    // message, where it was pressed either) puts the gizmo away
    void GameView::PutGizmoAwayOnClick()
    {
        auto& graphicsManager = GFX::GraphicsManager::Get();
        if (graphicsManager.IsGizmoShown() && Input::KeyUp(ImGuiKey_MouseLeft) &&
            !graphicsManager.WasObjectHoveredThisFrame() && !graphicsManager.WasObjectDraggedThisFrame() &&
            !wasGizmoButtonClickedThisFrame && ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows) &&
            !IsMouseOverOverlay() && !IsOverOverlay(ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Left]))
        {
            graphicsManager.ResetSelection();
        }
    }

    namespace
    {
        // a key (or keys) and what it does, in the strip
        struct Hint
        {
            std::string keys;
            std::string_view what;
        };

        // every key of a command, "Enter/Esc"
        std::string AllShortcuts(std::string_view id)
        {
            std::string text;
            for (const auto chord : Commands::GetChords(id))
                text += (text.empty() ? "" : "/") + Commands::FormatChord(chord);
            return text;
        }

        // "WASD" for single letters, else the keys with slashes
        std::string JoinShortcuts(std::initializer_list<std::string_view> ids)
        {
            std::vector<std::string> keys;
            bool letters = true;
            for (const auto id : ids)
            {
                keys.push_back(Commands::GetShortcut(id));
                letters = letters && keys.back().size() == 1;
            }
            std::string text;
            for (const auto& key : keys)
                text += (text.empty() || letters ? "" : "/") + key;
            return text;
        }
    }  // namespace

    // The mode the view is in and three or four keys for it, along the bottom of the view: flying, placing path
    // points, recording, with time frozen; else how to fly (or orbit). Returns the strip's top.
    float GameView::DrawModeStrip(ImVec2 min, ImVec2 max, bool viewHovered)
    {
        struct Mode
        {
            std::string_view name;
            ImU32 color;
        };
        std::vector<Mode> modes;
        std::vector<Hint> hints;

        const auto shortcut = [](std::string_view id) { return Commands::GetShortcut(id); };
        const auto cameraMode = Components::CameraManager::Get().GetActiveCamera()->GetMode();
        // (Freeze time, or bullet time while the playhead is in a span of it)
        if (Components::Playback::IsGameFrozen() || Components::Playback::GetCurrentFrozenSpan())
            modes.push_back({"FROZEN", IM_COL32(60, 170, 200, 255)});
        if (Components::CaptureManager::Get().IsCapturing() && !Components::CaptureManager::Get().IsRestarting())
        {
            modes.push_back({"RECORDING", IM_COL32(210, 50, 50, 255)});
            hints = {{shortcut("capture.stop"), "stop"}, {shortcut("view.toggleOverlay"), "hide the editor"}};
        }
        else if (UIManager::Get().IsFlying())
        {
            modes.push_back({"FLY", IM_COL32(60, 120, 230, 255)});
            hints = {{JoinShortcuts({"fly.forward", "fly.left", "fly.backward", "fly.right"}), "move"},
                     {JoinShortcuts({"fly.down", "fly.up"}), "down/up"},
                     {JoinShortcuts({"fly.faster", "fly.slower"}), "faster/slower"},
                     {"Wheel", "FOV"}};
            if (cameraMode != Components::Camera::Mode::Bone)
                hints.push_back({shortcut("campath.addNode"), "add node"});
            hints.push_back(flyingWhileHeld ? Hint{"Release right mouse", "stop"}
                                            : Hint{shortcut("fly.toggle") + "/" + shortcut("fly.stop"), "stop"});
        }
        else if (GFX::GraphicsManager::Get().IsPlacingPathPoints())
        {
            modes.push_back({"PLACING", IM_COL32(60, 170, 90, 255)});
            hints = {{"Click", "add a point"},
                     {shortcut("placing.removeLast"), "remove it"},
                     {AllShortcuts("placing.finish"), "done"}};
        }
        else if (cameraMode == Components::Camera::Mode::Orbit)
        {
            hints = {{"Right drag", "orbit"}, {"Shift+right drag", "pan"}, {"Wheel", "zoom"}};
        }
        else if (UIManager::Get().IsControllableCameraModeSelected())
        {
            hints = {{shortcut("fly.toggle") + " or hold right mouse", "fly"}};
            if (cameraMode != Components::Camera::Mode::Bone)
                hints.push_back({shortcut("campath.addNode"), "add node"});
        }
        if (!PreferencesConfiguration::Get().showKeybindHints)
            hints.clear();
        std::erase_if(hints, [](const Hint& hint) { return hint.keys.empty(); });

        const auto fontSize = ImGui::GetFontSize();
        const auto padding = ImVec2(fontSize * 0.5f, fontSize * 0.3f);
        const auto height = ImGui::GetTextLineHeight() + padding.y * 2;
        const auto top = max.y - height;
        auto drawList = ImGui::GetWindowDrawList();
        drawList->AddRectFilled(ImVec2(min.x, top), max, IM_COL32(15, 15, 15, 170));

        // "? shortcuts" on the right, which opens them
        const auto sheetKey = shortcut("help.shortcuts");
        const auto sheetLabel = sheetKey.empty() ? std::string("Shortcuts") : sheetKey + "  all shortcuts";
        const auto sheetSize = ImGui::CalcTextSize(sheetLabel.c_str());
        const auto sheetPosition = ImVec2(max.x - padding.x - sheetSize.x, top + padding.y);
        const bool sheetHovered = viewHovered && ImGui::IsMouseHoveringRect(sheetPosition, sheetPosition + sheetSize);
        if (sheetHovered)
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (sheetHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
            Commands::Run("help.shortcuts");
        drawList->AddText(sheetPosition, ImGui::GetColorU32(sheetHovered ? ImGuiCol_Text : ImGuiCol_TextDisabled),
                          sheetLabel.c_str());

        auto x = min.x + padding.x;
        const auto right = sheetPosition.x - fontSize;
        ImGui::PushFont(UIManager::Get().GetBoldFont());
        for (const auto& mode : modes)
        {
            const auto size = ImGui::CalcTextSize(mode.name.data(), mode.name.data() + mode.name.size());
            const auto badgeMin = ImVec2(x, top + padding.y * 0.5f);
            const auto badgeMax = ImVec2(x + size.x + padding.x * 2, max.y - padding.y * 0.5f);
            drawList->AddRectFilled(badgeMin, badgeMax, mode.color, 4.0f);
            drawList->AddText(ImVec2(x + padding.x, top + padding.y), IM_COL32_WHITE, mode.name.data(),
                              mode.name.data() + mode.name.size());
            x = badgeMax.x + padding.x;
        }
        ImGui::PopFont();

        for (const auto& hint : hints)
        {
            const auto keysSize = ImGui::CalcTextSize(hint.keys.c_str());
            const auto whatSize = ImGui::CalcTextSize(hint.what.data(), hint.what.data() + hint.what.size());
            const auto width = keysSize.x + padding.x + fontSize * 0.3f + whatSize.x;
            // (what doesn't fit is left out, rather than running off the view)
            if (x + width > right)
                break;
            const auto boxMin = ImVec2(x, top + padding.y * 0.5f);
            const auto boxMax = ImVec2(x + keysSize.x + padding.x, max.y - padding.y * 0.5f);
            drawList->AddRectFilled(boxMin, boxMax, IM_COL32(70, 70, 70, 255), 4.0f);
            drawList->AddText(ImVec2(x + padding.x / 2, top + padding.y), ImGui::GetColorU32(ImGuiCol_Text),
                              hint.keys.c_str());
            drawList->AddText(ImVec2(boxMax.x + fontSize * 0.3f, top + padding.y), ImGui::GetColorU32(ImGuiCol_Text),
                              hint.what.data(), hint.what.data() + hint.what.size());
            x += width + fontSize;
        }
        return top;
    }

    bool GameView::IsMouseOverOverlay() const
    {
        return IsOverOverlay(ImGui::GetIO().MousePos);
    }

    bool GameView::IsOverOverlay(ImVec2 point) const
    {
        return std::ranges::any_of(overlay, [&](const std::pair<ImVec2, ImVec2>& rect) {
            return point.x >= rect.first.x && point.y >= rect.first.y && point.x < rect.second.x &&
                   point.y < rect.second.y;
        });
    }

    void GameView::LockMouse()
    {
        auto windowPosition = UIManager::Get().GetWindowPosition();

        POINT cursorPosition;
        GetCursorPos(&cursorPosition);

        ImVec2 viewportCenter = ImVec2(glm::floor(windowPosition.x + GetPosition().x + GetSize().x / 2),
                                       glm::floor(windowPosition.y + GetPosition().y + GetSize().y / 2));
        ImGui::GetIO().MousePosPrev += ImVec2(viewportCenter.x - cursorPosition.x, viewportCenter.y - cursorPosition.y);
        SetCursorPos(static_cast<int32_t>(viewportCenter.x), static_cast<int32_t>(viewportCenter.y));
    }

    void GameView::Initialize()
    {
        // (Layout places it)
        Events::RegisterListener(EventType::OnCameraChanged, [&]() {
            if (UIManager::Get().IsControllableCameraModeSelected())
            {
                SetHasFocus(false);
                flyingWhileHeld = false;
            }
        });

        RegisterCommands();
    }

    void GameView::RegisterCommands()
    {
        AreaMap::RegisterCommands();

        using Commands::Bit;
        using Commands::Context;

        const auto notInDemo = []() -> std::optional<std::string> {
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return "Load a demo first";
            return std::nullopt;
        };

        Commands::Register({
            .id = "fly.toggle",
            .label = "Fly the free camera",
            .category = "Fly",
            .defaults = {ImGuiKey_F},
            .contexts = Bit(Context::Fly) | Bit(Context::Global),
            .unavailable =
                [notInDemo]() -> std::optional<std::string> {
                if (auto reason = notInDemo())
                    return reason;
                if (!UIManager::Get().IsControllableCameraModeSelected())
                    return "Only the free and bone cameras fly";
                return std::nullopt;
            },
            .run =
                [this] {
                    // while the right mouse button flies, F keeps flying after it is let go
                    if (flyingWhileHeld)
                    {
                        flyingWhileHeld = false;
                        return;
                    }
                    SetHasFocus(!HasFocus());
                    if (!HasFocus())
                        ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
                },
            .keywords = "free camera move mouse look",
        });
        Commands::Register({
            .id = "fly.stop",
            .label = "Stop flying",
            .category = "Fly",
            .defaults = {ImGuiKey_Escape},
            .contexts = Bit(Context::Fly),
            .run =
                [this] {
                    SetHasFocus(false);
                    flyingWhileHeld = false;
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
                },
        });

        // Held while flying; in the orbit camera while the right mouse button orbits over the view. Modifiers only
        // change the speed, so Ctrl+D is flying right slowly.
        const auto canMove = []() -> std::optional<std::string> {
            const auto mode = Components::CameraManager::Get().GetActiveCamera()->GetMode();
            if (UIManager::Get().IsFlying() ||
                (mode == Components::Camera::Mode::Orbit && ImGui::IsMouseDown(ImGuiMouseButton_Right)))
                return std::nullopt;
            return "Fly first: F, or hold the right mouse button in the view";
        };
        const std::array<std::tuple<std::string_view, std::string_view, ImGuiKey>, 9> moves = {{
            {"fly.forward", "Forward", ImGuiKey_W},
            {"fly.backward", "Backward", ImGuiKey_S},
            {"fly.left", "Left", ImGuiKey_A},
            {"fly.right", "Right", ImGuiKey_D},
            {"fly.up", "Up", ImGuiKey_E},
            {"fly.down", "Down", ImGuiKey_Q},
            {"fly.faster", "Faster (hold)", ImGuiKey_LeftShift},
            {"fly.slower", "Slower (hold)", ImGuiKey_LeftCtrl},
            {"fly.reset", "Level the camera, FOV 90", ImGuiKey_MouseMiddle},
        }};
        for (const auto& [id, label, key] : moves)
        {
            Commands::Register({
                .id = id,
                .label = label,
                .category = "Fly",
                .defaults = {key},
                .contexts = Bit(Context::Fly) | Bit(Context::Viewport),
                .held = true,
                .unavailable = canMove,
            });
        }

        // (Orbit left out)
        const std::array<std::tuple<std::string_view, std::string_view, ImGuiKey, Components::Camera::Mode>, 5> modes = {{
            {"camera.firstPerson", "First person camera", ImGuiKey_1, Components::Camera::Mode::FirstPerson},
            {"camera.thirdPerson", "Third person camera", ImGuiKey_2, Components::Camera::Mode::ThirdPerson},
            {"camera.free", "Free camera", ImGuiKey_3, Components::Camera::Mode::Free},
            {"camera.dolly", "Dolly camera (campath)", ImGuiKey_5, Components::Camera::Mode::Dolly},
            {"camera.bone", "Bone camera", ImGuiKey_6, Components::Camera::Mode::Bone},
        }};
        for (const auto& [id, label, key, mode] : modes)
        {
            Commands::Register({
                .id = id,
                .label = label,
                .category = "Camera",
                .defaults = {key},
                .contexts = Bit(Context::Fly) | Bit(Context::Global),
                .unavailable = notInDemo,
                .run = [mode] { Components::CameraManager::Get().SetActiveCamera(mode); },
            });
        }

        // Blender's camera icon: the free camera and the dolly camera, back and forth (the strip's camera button runs it);
        // from any other camera it goes to the free one
        Commands::Register({
            .id = "camera.toggle",
            .label = "Switch between the free and dolly camera",
            .category = "Camera",
            .defaults = {ImGuiKey_C},
            .contexts = Bit(Context::Fly) | Bit(Context::Global),
            .unavailable = notInDemo,
            .run =
                [] {
                    const auto next = CameraSwitch::Next(CameraInUse());
                    Components::CameraManager::Get().SetActiveCamera(next == CameraSwitch::Kind::Dolly
                                                                         ? Components::Camera::Mode::Dolly
                                                                         : Components::Camera::Mode::Free);
                },
            .keywords = "blender camera view toggle switch dolly free campath",
        });

        Commands::Register({
            .id = "orbit.rotate",
            .label = "Orbit (hold; with Shift, pan)",
            .category = "Camera",
            .defaults = {ImGuiKey_MouseRight},
            .held = true,
            .unavailable =
                [] {
                    return Components::CameraManager::Get().GetActiveCamera()->GetMode() == Components::Camera::Mode::Orbit
                               ? std::nullopt
                               : std::optional<std::string>("Only in the orbit camera");
                },
        });
        Commands::Register({
            .id = "orbit.reset",
            .label = "Reset the orbit camera",
            .category = "Camera",
            .defaults = {ImGuiKey_F4},
            .held = true,
            .unavailable =
                [] {
                    return Components::CameraManager::Get().GetActiveCamera()->GetMode() == Components::Camera::Mode::Orbit
                               ? std::nullopt
                               : std::optional<std::string>("Only in the orbit camera");
                },
        });
    }

    void GameView::DrawTopBar()
    {
        auto& cameraManager = Components::CameraManager::Get();
        auto& currentCamera = cameraManager.GetActiveCamera();

        const auto PADDING = 10;
        ImGui::SetCursorPos(ImVec2(PADDING, PADDING));

        // (not yet while a capture holds at its start behind the loading screen)
        const auto& capture = Components::CaptureManager::Get();
        if (capture.IsCapturing() && !capture.IsRestarting())
        {
            ImGui::SetCursorPos(ImGui::GetCursorPos() + ImVec2(PADDING, PADDING * 0.5f));
            ImGui::PushFont(UIManager::Get().GetBoldFont());
            ImGui::TextColored(Theme::Problem(), ICON_FA_CIRCLE " Recording...");
            ImGui::PopFont();
            return;
        }
        
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);

        if (ImGui::BeginCombo("##gameViewCameraCombo",
                              cameraManager.GetCameraModeLabel(currentCamera->GetMode()).data()))
        {
            for (auto cameraMode : cameraManager.GetCameraModes())
            {
                bool isSelected = currentCamera->GetMode() == cameraMode;
                if (ImGui::Selectable(cameraManager.GetCameraModeLabel(cameraMode).data(),
                                      currentCamera->GetMode() == cameraMode))
                {
                    cameraManager.SetActiveCamera(cameraMode);
                }

                if (isSelected)
                {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }

        // the numbered cameras, once there are more than one: the edited one lit, the one the cuts have playing
        // marked, a click or Alt+number switches
        auto& keyframeManager = Components::KeyframeManager::Get();
        const auto cameraCount = keyframeManager.GetCameraCount();
        if (cameraCount > 1)
        {
            const auto edited = keyframeManager.GetEditedCamera();
            const auto playing = keyframeManager.GetPlayingCamera(Components::Playback::GetTimelineTick());
            for (int i = 0; i < cameraCount; ++i)
            {
                ImGui::SameLine();
                ImGui::PushID(i);
                const bool selected = i == edited;
                if (selected)
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                const auto command = std::format("camera.slot{}", i + 1);
                // (the number, and the name if it has one, cut short so the bar keeps its room)
                const auto& customName = keyframeManager.GetCustomCameraName(i);
                const auto label =
                    ImGuiEx::FitText(std::format("{}{}", i + 1, customName.empty() ? "" : "  " + customName), 110.0f);
                const auto width = std::max(ImGui::GetFrameHeight(),
                                            ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().FramePadding.x * 2);
                if (ImGui::Button(label.c_str(), ImVec2(width, 0)))
                    Commands::Run(command);
                if (selected)
                    ImGui::PopStyleColor();
                const auto key = Commands::GetShortcut(command);
                ImGui::SetItemTooltip("%s%s%s%s", keyframeManager.GetCameraName(i).c_str(),
                                      i == playing ? " (plays now)" : "", key.empty() ? "" : " - ", key.c_str());
                ImGui::PopID();
            }
        }
    }

    // Safe frames over the image (View > Show safe frames): what stays clear of a screen's edges, 90% of it for action
    // and 80% for titles, and its middle; only the editor shows them, not the recording
    void DrawSafeFrames(ImVec2 min, ImVec2 max)
    {
        auto drawList = ImGui::GetWindowDrawList();
        const auto size = max - min;
        for (const auto [share, alpha] : {std::pair(0.9f, 120), std::pair(0.8f, 90)})
        {
            const auto margin = size * (1.0f - share) * 0.5f;
            drawList->AddRect(ImFloor(min + margin), ImFloor(max - margin), IM_COL32(255, 255, 255, alpha));
        }
        const auto middle = ImFloor((min + max) * 0.5f);
        const auto arm = ImGui::GetFontSize() * 0.6f;
        drawList->AddLine(middle - ImVec2(arm, 0), middle + ImVec2(arm + 1, 0), IM_COL32(255, 255, 255, 120));
        drawList->AddLine(middle - ImVec2(0, arm), middle + ImVec2(0, arm + 1), IM_COL32(255, 255, 255, 120));
    }

    constexpr ImU32 GUIDE_LINE = IM_COL32(255, 255, 255, 150), GUIDE_SHADE = IM_COL32(0, 0, 0, 90),
                    GUIDE_FAINT = IM_COL32(255, 255, 255, 70);

    // A guide for framing over the image (the timeline's Guides button, View > Composition guide): the rule of
    // thirds, the golden ratio's lines, the golden spiral or the diagonals, stretched to the picture as After
    // Effects' are; only the editor shows them, not the recording
    void DrawCompositionGuide(ImVec2 min, ImVec2 max, int guide, int turn)
    {
        auto drawList = ImGui::GetWindowDrawList();
        const auto size = max - min;
        // (each line over a dark one a pixel off, so it shows on a bright picture too)
        const auto line = [&](ImVec2 from, ImVec2 to, ImU32 color = GUIDE_LINE) {
            drawList->AddLine(ImFloor(from) + ImVec2(1, 1), ImFloor(to) + ImVec2(1, 1), GUIDE_SHADE);
            drawList->AddLine(ImFloor(from), ImFloor(to), color);
        };
        const auto grid = [&](float first) {
            for (const float share : {first, 1.0f - first})
            {
                line(ImVec2(min.x + size.x * share, min.y), ImVec2(min.x + size.x * share, max.y));
                line(ImVec2(min.x, min.y + size.y * share), ImVec2(max.x, min.y + size.y * share));
            }
        };
        constexpr float PHI = 1.6180339887f;
        switch (guide)
        {
            case 1:
                grid(1.0f / 3.0f);
                break;
            case 2:
                grid(1.0f / (1.0f + PHI));
                break;
            case 3:
            {
                // in a golden rectangle (PHI wide, 1 high) laid over the picture: a square cut from its left, then
                // from the top, the right and the bottom of what is left, a quarter circle through each
                const auto place = [&](float x, float y) {
                    float u = x / PHI, v = y;
                    if (turn & 1)
                        u = 1.0f - u;
                    if (turn & 2)
                        v = 1.0f - v;
                    return ImVec2(min.x + size.x * u, min.y + size.y * v);
                };
                float x = 0.0f, y = 0.0f, w = PHI, h = 1.0f;
                std::vector<ImVec2> curve;
                for (int step = 0; step < 10; ++step)
                {
                    const int side = step % 4;
                    const float r = (side % 2 == 0) ? h : w;
                    ImVec2 centre;
                    switch (side)
                    {
                        case 0:
                            centre = ImVec2(x + h, y + h);
                            line(place(x + h, y), place(x + h, y + h), GUIDE_FAINT);
                            x += h;
                            w -= h;
                            break;
                        case 1:
                            centre = ImVec2(x, y + w);
                            line(place(x, y + w), place(x + w, y + w), GUIDE_FAINT);
                            y += w;
                            h -= w;
                            break;
                        case 2:
                            centre = ImVec2(x + w - h, y);
                            line(place(x + w - h, y), place(x + w - h, y + h), GUIDE_FAINT);
                            w -= h;
                            break;
                        default:
                            centre = ImVec2(x + w, y + h - w);
                            line(place(x, y + h - w), place(x + w, y + h - w), GUIDE_FAINT);
                            h -= w;
                            break;
                    }
                    constexpr int PARTS = 24;
                    for (int part = step == 0 ? 0 : 1; part <= PARTS; ++part)
                    {
                        const float angle = glm::radians(180.0f + 90.0f * side + 90.0f * part / PARTS);
                        curve.push_back(place(centre.x + r * std::cos(angle), centre.y + r * std::sin(angle)));
                    }
                }
                for (std::size_t i = 1; i < curve.size(); ++i)
                    line(curve[i - 1], curve[i]);
                break;
            }
            case 4:
                line(min, max);
                line(ImVec2(max.x, min.y), ImVec2(min.x, max.y));
                break;
            default:
                break;
        }
    }

    void GameView::DrawRenderSizeSwitch()
    {
        auto& captureManager = Components::CaptureManager::Get();
        const auto label = captureManager.GetRestartLabel();
        const auto screen = captureManager.GetRestartScreen();
        captureManager.OnRestartScreenDrawn();

        const auto position = ImGui::GetCursorScreenPos();
        const auto drawList = ImGui::GetWindowDrawList();
        drawList->AddRectFilled(position, position + textureSize, IM_COL32(18, 18, 18, 255));
        ImGui::Dummy(textureSize);

        ImGui::PushFont(UIManager::Get().GetBoldFont());
        const auto y = (textureSize.y - ImGui::GetTextLineHeight()) / 2.0f;
        ImGui::SetCursorPos(ImVec2((textureSize.x - ImGui::CalcTextSize(label.c_str()).x) / 2.0f, y));
        ImGui::TextUnformatted(label.c_str());
        ImGui::PopFont();

        // under it, in a row: the ring, what is waited for and the time once it's a while
        constexpr float TAU = 6.2831853f;
        const auto fontSize = ImGui::GetFontSize();
        const auto ringSide = fontSize * 1.25f;
        const auto gap = fontSize * 0.5f;
        const auto rowY = y + fontSize * 1.8f;
        const auto lineWidth = ImGui::CalcTextSize(screen.line.c_str()).x;
        const auto timeWidth = screen.time.empty() ? 0.0f : ImGui::CalcTextSize(screen.time.c_str()).x + gap * 2.0f;
        const auto rowX = (textureSize.x - ringSide - gap - lineWidth - timeWidth) / 2.0f;
        const auto textY = rowY + (ringSide - ImGui::GetTextLineHeight()) / 2.0f;

        const auto& palette = Theme::Current();
        const ImVec2 ring = position + ImVec2(rowX + ringSide / 2.0f, rowY + ringSide / 2.0f);
        const auto radius = ringSide * 9.0f / 24.0f;
        const auto thickness = ringSide * 3.0f / 24.0f;
        const auto start = Components::RestartLogic::GetRingTurn(GetTickCount64()) * TAU - TAU / 4.0f;
        drawList->AddCircle(ring, radius, Theme::U32(palette.raised), 32, thickness);
        drawList->PathArcTo(ring, radius, start, start + Components::RestartLogic::RING_ARC * TAU, 16);
        drawList->PathStroke(Theme::U32(palette.accent), ImDrawFlags_None, thickness);
        D3D9::SetRestartRing(ring.x, ring.y, radius, thickness, palette.raised.rgb, palette.accent.rgb);

        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::SetCursorPos(ImVec2(rowX + ringSide + gap, textY));
        ImGui::TextUnformatted(screen.line.c_str());
        if (!screen.time.empty())
        {
            ImGui::SetCursorPos(ImVec2(rowX + ringSide + gap + lineWidth + gap * 2.0f, textY));
            ImGui::TextUnformatted(screen.time.c_str());
        }
        if (!screen.note.empty())
        {
            const auto note = screen.note.data();
            const auto noteEnd = note + screen.note.size();
            ImGui::SetCursorPos(
                ImVec2((textureSize.x - ImGui::CalcTextSize(note, noteEnd).x) / 2.0f, rowY + ringSide + gap));
            ImGui::TextUnformatted(note, noteEnd);
        }
        ImGui::PopStyleColor();
    }

    // A right-click on the picture let go at once without moving the mouse opens the view's menu for what is under it,
    // in the free and orbit cameras; held, moved or with a key pressed meanwhile, it flies the free camera (or orbits).
    // Returns whether a press became a hold this frame: at once where there is no menu (the bone camera, off the
    // picture), else once it is one, so a click doesn't fly (which holds the mouse in the middle, turning the camera).
    bool GameView::HandleRightClick(bool pressed)
    {
        constexpr double TAP_SECONDS = 0.3;
        constexpr float TAP_PIXELS = 6.0f;
        const auto mode = Components::CameraManager::Get().GetActiveCamera()->GetMode();
        const auto mouse = ImGui::GetIO().MousePos;
        if (pressed)
        {
            const bool overPicture = mouse.x >= viewportPosition.x && mouse.y >= viewportPosition.y &&
                                     mouse.x < viewportPosition.x + viewportSize.x &&
                                     mouse.y < viewportPosition.y + viewportSize.y && !IsMouseOverOverlay();
            // (not while flying already, which has the mouse)
            const bool menu = overPicture && !UIManager::Get().IsFlying() &&
                              ((mode == Components::Camera::Mode::Free || mode == Components::Camera::Mode::Orbit) &&
                                   Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo ||
                               Mod::GetGameInterface()->IsHostingLiveGame());
            const auto [origin, direction] = GFX::GetViewRay({mouse.x, mouse.y});
            const auto gizmo = GFX::GetGizmoState();
            rightPress = RightPress{ImGui::GetTime(), mouse, 0.0f,  gizmo.hoveredActor, origin,
                                    direction,        menu,  !menu, gizmo.hoveredPoint, gizmo.hoveredLine};
            return !menu;
        }
        if (!rightPress)
            return false;
        const auto delta = ImGui::GetIO().MouseDelta;
        rightPress->moved += std::sqrt(delta.x * delta.x + delta.y * delta.y);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Right))
        {
            // (in a live game no menu: a right-click is an actor there)
            if (rightPress->menu && !rightPress->held && Mod::GetGameInterface()->IsHostingLiveGame())
                Components::LiveActors::AddNew(
                    std::array{(rightPress->position.x - viewportPosition.x) / viewportSize.x * 2.0f - 1.0f,
                               1.0f - (rightPress->position.y - viewportPosition.y) / viewportSize.y * 2.0f});
            else if (rightPress->menu && !rightPress->held)
                ViewMenu::Open(rightPress->actor, {rightPress->position.x, rightPress->position.y}, rightPress->origin,
                               rightPress->direction, rightPress->point, rightPress->line);
            rightPress.reset();
            return false;
        }
        if (rightPress->held)
            return false;
        // a key (W to fly forward, Shift to go faster...) makes it a hold too
        bool keyDown = false;
        for (auto key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END && !keyDown;
             key = static_cast<ImGuiKey>(key + 1))
            keyDown = !ImGui::IsMouseKey(key) && ImGui::IsKeyDown(key);
        rightPress->held =
            ImGui::GetTime() - rightPress->time >= TAP_SECONDS || rightPress->moved >= TAP_PIXELS || keyDown;
        return rightPress->held;
    }

    void GameView::Render()
    {
        wasGizmoButtonClickedThisFrame = false;

        // where the layout puts it (its splitters size it)
        const auto rect = Layout::GetView();
        SetPosition(rect.Min);
        SetSize(rect.GetSize());
        ImGui::SetNextWindowPos(GetPosition());
        ImGui::SetNextWindowSize(GetSize());

#ifdef IRIS_RT
        // (the ray tracing panels' pickers: a click in the picture chooses a surface, screen, material or part)
        if (D3D11::IsLedScreenPicking() && ImGui::IsKeyPressed(ImGuiKey_Escape))
            D3D11::CancelLedScreenPicking();
        if (D3D11::IsMapMaterialPicking() && ImGui::IsKeyPressed(ImGuiKey_Escape))
            D3D11::CancelMapMaterialPicking();
        if (D3D11::IsSurfacePicking() && ImGui::IsKeyPressed(ImGuiKey_Escape))
            D3D11::CancelSurfacePicking();
        const bool pickingSurface = D3D11::IsSurfacePicking();
        const bool pickingScreen = D3D11::IsLedScreenPicking();
        const bool pickingMapMaterial = D3D11::IsMapMaterialPicking();
        // picking a player material takes the left click only: flying with the right mouse button goes on
        if (D3D11::IsActorPicking() && ImGui::IsKeyPressed(ImGuiKey_Escape))
            D3D11::CancelActorPicking();
        if (pickingSurface || pickingScreen || pickingMapMaterial)
        {
            SetHasFocus(false);
            flyingWhileHeld = false;
            rightPress.reset();
        }
        else
#endif
        if (HasFocus() && UIManager::Get().IsControllableCameraModeSelected())
            LockMouse();

        const auto windowPadding = ImGui::GetStyle().WindowPadding;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});

        ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav |
                                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize;
        // stays behind the tool windows (Preferences, Player Loadouts...) when clicked
        flags |= ImGuiWindowFlags_NoBringToFrontOnFocus;
        // (the view of a look of cards is a square frame: the picture fills it to its corners)
        const bool square = Theme::CurrentLook() && Layout::GetPlacement().inset > 0.0f;
        if (square)
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::Begin("GameView", NULL, flags);
        if (square)
            ImGui::PopStyleVar();

        // F and Escape (the fly commands) give the free camera the keyboard and mouse and take them back; holding the
        // right mouse button in the view flies until it is let go. The other cameras have them while the view has
        // the focus, which the right mouse button gives it too, so it orbits at once.
        const auto isGameFocused = Renderer::FindWindowHandle() == GetForegroundWindow();
        const bool viewHovered = ImGui::IsWindowHovered();
        const bool rightClickedView = viewHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
#ifdef IRIS_RT
        const bool rightHeld = !pickingScreen && !pickingMapMaterial && HandleRightClick(rightClickedView);
#else
        const bool rightHeld = HandleRightClick(rightClickedView);
#endif
        if (!isGameFocused || (flyingWhileHeld && !ImGui::IsMouseDown(ImGuiMouseButton_Right)))
        {
            if (HasFocus() && UIManager::Get().IsControllableCameraModeSelected())
                ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
            SetHasFocus(false);
            flyingWhileHeld = false;
        }
        else if (UIManager::Get().IsControllableCameraModeSelected())
        {
            // (a press flies once it is held; a click opens the view's menu instead)
            if (rightHeld && !HasFocus() && Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
            {
                SetHasFocus(true);
                flyingWhileHeld = true;
            }
        }
        else
        {
            // (until something else is clicked)
            if (rightClickedView)
                ImGui::SetWindowFocus();
            SetHasFocus(ImGui::IsWindowFocused());
        }

        auto topBarHeight = 0.0f;
        if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
        {
            DrawTopBar();
            // (the combo and a margin under it as above it, as UI::Layout makes room for)
            topBarHeight = ImGui::GetFrameHeight() + 20;
        }

        auto viewportSize = ImGui::GetContentRegionMax();
        viewportSize.y -= topBarHeight;

        // (whole pixels, so the picture isn't scaled across half a pixel as well)
        auto newTextureSize = ImFloor(ClampImage(viewportSize));
        if (textureSize.x != newTextureSize.x || textureSize.y != newTextureSize.y)
        {
            textureSize = newTextureSize;
            texture.Resize(textureSize);
        }

        // the game shows black frames while it restarts its renderer (a capture's render size, Shadow quality), and
        // ReShade then loads its effects, see DrawRenderSizeSwitch
        const auto& captureManager = Components::CaptureManager::Get();
        const auto switchingRenderSize = captureManager.IsRestarting();

        // only update the game view if we're not rewinding to reduce "glitchiness"
        // otherwise, for a brief second, you'd see the first frame of the demo
        if (!Components::Rewinding::IsRewinding() && !switchingRenderSize)
        {
            if (!texture.Capture())
            {
                throw std::exception("Failed to capture game view");
            }
        }

        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));

        ImGui::SetCursorPos(ImFloor(
            ImVec2((viewportSize.x - textureSize.x) / 2.0f, (viewportSize.y - textureSize.y) / 2.0f + topBarHeight)));
        ImGui::BeginChildFrame(ImGui::GetID("gameViewportInternal"), textureSize,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMouseInputs);
        this->viewportPosition = ImGui::GetCurrentWindow()->DC.CursorPos;
        this->viewportSize = textureSize;
        D3D9::SetGameViewRect({static_cast<LONG>(viewportPosition.x), static_cast<LONG>(viewportPosition.y),
                               static_cast<LONG>(viewportPosition.x + textureSize.x),
                               static_cast<LONG>(viewportPosition.y + textureSize.y)});

        const auto loadingFilm = [&]() -> std::optional<std::string> {
            const auto game = Mod::GetGameInterface();
            if (game->GetGame() != Types::Game::T6 || game->GetGameState() == Types::GameState::InDemo)
                return std::nullopt;
            const auto loader = UIManager::Get().GetUIComponent<DemoLoader>(Component::DemoLoader);
            return loader ? loader->GetLoadingDemo() : std::nullopt;
        }();
        if (switchingRenderSize)
        {
            DrawRenderSizeSwitch();
        }
        else if (loadingFilm)
        {
            // The native Theater splash can show artwork from a different map.
            const auto at = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(at, at + textureSize, IM_COL32(18, 18, 18, 255));
            ImGui::Dummy(textureSize);

            constexpr auto title = "Loading film";
            const auto line = ImGui::GetTextLineHeightWithSpacing();
            const auto x = [&](const char* label) {
                return std::max(0.0f, (textureSize.x - ImGui::CalcTextSize(label).x) / 2.0f);
            };
            ImGui::SetCursorPos(ImVec2(x(title), textureSize.y / 2.0f - line));
            ImGui::TextUnformatted(title);
            ImGui::SetCursorPos(ImVec2(x(loadingFilm->c_str()), textureSize.y / 2.0f));
            ImGui::TextUnformatted(loadingFilm->c_str());
        }
        else if (captureManager.IsCapturing() && captureManager.MultiPassEnabled())
        {
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.05f);
            texture.Draw(textureSize);
            ImGui::PopStyleVar();

            const char* label = "PREVIEW IS DIMMED DURING MULTIPASS RECORDING";
            ImGui::PushFont(UIManager::Get().GetBoldFont());
            ImGui::SetCursorPos(ImVec2((textureSize.x - ImGui::CalcTextSize(label).x) / 2.0f,
                                       (textureSize.y - ImGui::GetTextLineHeight()) / 2.0f));
            ImGui::Text(label);
            ImGui::PopFont();
        }
        else
        {
            texture.Draw(textureSize);
            // (a pass looked at, without recording: said, as it stays on in the other tabs)
            const auto captureMenu = UIManager::Get().GetUIComponent<CaptureMenu>(Component::CaptureMenu);
            if (const auto pass = captureMenu ? captureMenu->GetDisplayPassIndex() : std::nullopt)
            {
                const auto& passes = Components::CaptureManager::Get().GetCaptureSettings().passes;
                const auto name = *pass >= 0 && static_cast<std::size_t>(*pass) < passes.size()
                                      ? Components::GetPassName(passes[*pass])
                                      : std::string("Stream");
                const auto label = std::format(ICON_FA_EYE " Previewing {} (stream {}): click its eye in the Record "
                                               "tab to stop", name, *pass + 1);
                const auto at = ImGui::GetCursorPos();
                // (clear of the gizmo's row, or of a look's strip)
                ImGui::SetCursorPos(UsesToolStrip()
                                        ? ImVec2(at.x + std::max(ImGui::GetFontSize() * 4.4f,
                                                                 sceneListRight + ImGui::GetFontSize() * 0.6f),
                                                 ImGui::GetFontSize() * 3.4f)
                                        : ImVec2(at.x + ImGui::GetFontSize() * 0.6f, ImGui::GetFontSize() * 2.6f));
                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "%s", label.c_str());
                ImGui::SetCursorPos(at);
            }
        }

        Events::Invoke(EventType::OnRenderGameView);

        // a D3D11 game's view lines, over the picture (a D3D9 game's are in it)
        if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo && !switchingRenderSize)
            GFX::GraphicsManager::Get().DrawOverlay(ImGui::GetWindowDrawList());

        // Over the image, so in its window, which takes no mouse input: the mouse over it is this window's, so what
        // can be clicked there (the gizmo's buttons, the messages' Undo, "? all shortcuts") is hit-tested by hand
        overlay.clear();
        sceneList.reset();
        if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
        {
            if (PreferencesConfiguration::Get().showSafeFrames && !switchingRenderSize)
                DrawSafeFrames(viewportPosition, viewportPosition + this->viewportSize);
            if (PreferencesConfiguration::Get().compositionGuide != 0 && !switchingRenderSize)
                DrawCompositionGuide(viewportPosition, viewportPosition + this->viewportSize,
                                     PreferencesConfiguration::Get().compositionGuide,
                                     PreferencesConfiguration::Get().compositionGuideTurn);
            if (UsesToolStrip())
                DrawToolStrip(viewHovered);
            else
                DrawGizmoControls(viewHovered);
        }
        sceneListRight = sceneList ? sceneList->second.x - viewportPosition.x : 0.0f;

        auto messagesBottom = viewportPosition.y + this->viewportSize.y;
        // (the messages stand over the readouts, which stand over the bar of shortcuts)
        auto toastsBottom = messagesBottom;
        if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
        {
            messagesBottom = DrawModeStrip(viewportPosition, viewportPosition + this->viewportSize, viewHovered);
            overlay.emplace_back(ImVec2(viewportPosition.x, messagesBottom), viewportPosition + this->viewportSize);
            toastsBottom = UsesReadouts() ? DrawReadouts(messagesBottom) : messagesBottom;
        }
        // the note when the game's effects run out: some of what plays didn't spawn
        static Components::QualityLogic::EffectsNote effectsNote;
        if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo &&
            Components::QualityLogic::ShouldNoteRefusedEffects(
                effectsNote, Mod::GetGameInterface()->CountRefusedEffects(), GetTickCount64()))
            Toasts::Show(std::format("Some effects didn't play at {}: the game's 1,024 are all in use",
                                     Toasts::FormatTime(Components::Playback::GetTimelineTick())));
        // the note when the game's address space runs low: what wants a big piece of it fails, and the game may crash
        static Components::AddressSpaceLogic::NearlyOutNote nearlyOutNote;
        if (const auto largestBlock = Mod::GetGameInterface()->GetLargestFreeBlock();
            Components::AddressSpaceLogic::ShouldNoteNearlyOut(nearlyOutNote, largestBlock, GetTickCount64()))
            Toasts::Show(Components::AddressSpaceLogic::DescribeNearlyOut(*largestBlock));
        const auto messages = Toasts::Draw(
            viewportPosition,
            ImVec2(viewportPosition.x + this->viewportSize.x, toastsBottom - ImGui::GetFontSize() * 0.5f),
            viewHovered);
        overlay.insert(overlay.end(), messages.begin(), messages.end());
#ifdef IRIS_RT
        D3D11::DrawSurfaceSelection(viewportPosition.x, viewportPosition.y, textureSize.x, textureSize.y);
        if ((pickingSurface || pickingScreen || pickingMapMaterial) && viewHovered && !IsMouseOverOverlay())
        {
            const auto mouse = ImGui::GetMousePos() - viewportPosition;
            if (mouse.x >= 0 && mouse.y >= 0 && mouse.x < textureSize.x && mouse.y < textureSize.y)
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsKeyPressed(ImGuiKey_Escape))
                {
                    if (pickingSurface)
                        D3D11::PickSurface(mouse.x / textureSize.x, mouse.y / textureSize.y);
                    else if (pickingScreen)
                        D3D11::PickLedScreen(mouse.x / textureSize.x, mouse.y / textureSize.y);
                    else
                        D3D11::PickMapMaterial(mouse.x / textureSize.x, mouse.y / textureSize.y);
                }
            }
        }
        else if (D3D11::IsActorPicking() && !HasFocus() && viewHovered && !IsMouseOverOverlay())
        {
            const auto mouse = ImGui::GetMousePos() - viewportPosition;
            if (mouse.x >= 0 && mouse.y >= 0 && mouse.x < textureSize.x && mouse.y < textureSize.y)
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    D3D11::PickActorPart(mouse.x / textureSize.x, mouse.y / textureSize.y);
            }
        }
        else
#endif
        if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
            PutGizmoAwayOnClick();
        // while path points are placed: by the mouse, how long the stretch to it takes, and what the clicks do
        if (const auto preview = GFX::GraphicsManager::Get().GetPlacingPreview())
        {
            auto* drawList = ImGui::GetWindowDrawList();
            const auto chip = [&](ImVec2 at, const std::string& text) {
                const auto size = ImGui::CalcTextSize(text.c_str());
                const auto padding = ImVec2(6, 3);
                drawList->AddRectFilled(at, ImVec2(at.x + size.x + padding.x * 2, at.y + size.y + padding.y * 2),
                                        IM_COL32(0, 0, 0, 200), 2.0f);
                drawList->AddText(ImVec2(at.x + padding.x, at.y + padding.y), IM_COL32_WHITE, text.c_str());
            };
            // (below the mouse, or above it near the view's bottom; left of it near its right edge)
            const auto below = preview->mouse.y + ImGui::GetFontSize() * 4.0f < messagesBottom;
            const auto widest =
                ImGui::CalcTextSize("Click: point · Double-click: last · Esc: done · 1 2 3: Walk Run Sprint").x + 12;
            const auto right = viewportPosition.x + this->viewportSize.x;
            const auto at =
                ImVec2(preview->mouse.x + 18 + widest > right ? preview->mouse.x - 18 - widest : preview->mouse.x + 18,
                       below ? preview->mouse.y + 14 : preview->mouse.y - ImGui::GetFontSize() * 3.6f);
            if (!preview->gait.empty())
                chip(at, std::format("+{:.1f} s · {}", preview->seconds, preview->gait));
            chip(ImVec2(at.x, at.y + ImGui::GetFontSize() * 1.6f),
                 "Click: point · Double-click: last · Esc: done · 1 2 3: Walk Run Sprint");
        }
        ImGui::EndChildFrame();

        ImGui::PopStyleVar();

        // (padded as windows are, not as the view)
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, windowPadding);
        DrawSceneList();
        ViewMenu::Draw();
        AreaMap::Draw();
        ImGui::PopStyleVar();

        ImGui::End();

        ImGui::PopStyleVar();
    }

    void GameView::Release()
    {
        textureSize = ImVec2(0, 0);
        texture.Release();
    }
}  // namespace IWXMVM::UI
