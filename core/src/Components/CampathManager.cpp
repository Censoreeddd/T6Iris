#include "StdInclude.hpp"
#include "CampathManager.hpp"

#include "Mod.hpp"
#include "UI/UIManager.hpp"
#include "UI/Commands.hpp"
#include "UI/Toasts.hpp"
#include "UI/TimelineSelection.hpp"
#include "Playback.hpp"

namespace IWXMVM::Components
{
    namespace
    {
        const Types::KeyframeableProperty& GetCampathProperty()
        {
            return KeyframeManager::Get().GetProperty(Types::KeyframeablePropertyType::CampathCamera);
        }

        std::optional<std::string> NotInDemo()
        {
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return "Load a demo first";
            return std::nullopt;
        }

        // Nodes are placed from where the camera is, in any camera but the dolly, which plays them
        std::optional<std::string> WhyCantPlaceNodes()
        {
            if (auto reason = NotInDemo())
                return reason;
            if (CameraManager::Get().GetActiveCamera()->GetMode() == Camera::Mode::Dolly)
                return "The dolly camera plays the campath: switch to another camera to place nodes";
            return std::nullopt;
        }

        // the node U updates: the one selected on the timeline, else the one at the playhead
        Types::Keyframe* GetNodeToUpdate()
        {
            auto& keyframeManager = KeyframeManager::Get();
            auto& nodes = keyframeManager.GetKeyframes(GetCampathProperty());
            if (const auto selected = UI::TimelineSelection::GetOnlyNode())
            {
                if (const auto it = std::ranges::find(nodes, *selected, &Types::Keyframe::id); it != nodes.end())
                    return &*it;
            }
            const auto tick = Playback::GetTimelineTick();
            const auto it = std::ranges::find(nodes, tick, &Types::Keyframe::tick);
            return it != nodes.end() ? &*it : nullptr;
        }

        // the camera, its angles the short way round from the reference's (the path's where a node is put, the
        // node's own when it is set to the camera): the nodes' angles are kept as they are, whole turns and all
        Types::CameraData GetCameraData(const std::optional<glm::vec3>& reference)
        {
            const auto& camera = CameraManager::Get().GetActiveCamera();
            Types::CameraData data;
            data.position = camera->GetPosition();
            data.rotation = camera->GetRotation();
            if (reference)
                data.rotation = KeyframeLogic::NearestTurns(data.rotation, *reference);
            data.fov = camera->GetFov();
            return data;
        }

        void AddNode()
        {
            const auto& property = GetCampathProperty();
            auto& keyframeManager = KeyframeManager::Get();
            const auto tick = Playback::GetTimelineTick();
            if (std::ranges::find(keyframeManager.GetKeyframes(property), tick, &Types::Keyframe::tick) !=
                keyframeManager.GetKeyframes(property).end())
            {
                UI::Toasts::Show(std::format("There's already a node at {}", UI::Toasts::FormatTime(tick)));
                return;
            }

            const auto node = GetCameraData(
                keyframeManager.GetKeyframes(property).empty()
                    ? std::nullopt
                    : std::optional(keyframeManager.Interpolate(property, tick).cameraData.rotation));
            keyframeManager.AddKeyframe(property, Types::Keyframe(property, tick, node));
            keyframeManager.SortAndSaveKeyframes(keyframeManager.GetKeyframes(property));
            LOG_DEBUG("Placed node at (x: {}; y: {}; z: {}) with (pitch: {}; yaw: {}; roll: {}) at tick {}",
                      node.position.x, node.position.y, node.position.z, node.rotation.x, node.rotation.y,
                      node.rotation.z, tick);
            UI::Toasts::Show(std::format("Node {} added at {}", keyframeManager.GetKeyframes(property).size(),
                                         UI::Toasts::FormatTime(tick)),
                             true);
        }

        void PlayPath()
        {
            auto& cameraManager = CameraManager::Get();
            if (cameraManager.GetActiveCamera()->GetMode() == Camera::Mode::Dolly)
            {
                cameraManager.SetActiveCamera(cameraManager.GetPreviousActiveCamera()->GetMode());
                if (cameraManager.GetActiveCamera()->GetMode() == Camera::Mode::Free)
                    UI::UIManager::Get().GetUIComponent(UI::Component::GameView)->SetHasFocus(true);
                return;
            }

            cameraManager.SetActiveCamera(Camera::Mode::Dolly);
            const auto& nodes = KeyframeManager::Get().GetKeyframes(GetCampathProperty());
            if (!nodes.empty())
                Playback::SetTickDelta(nodes.front().tick - Playback::GetTimelineTick(), true);
        }

        // The edited camera, switched to (Alt+1 to Alt+8)
        void SwitchCamera(int index)
        {
            auto& keyframeManager = KeyframeManager::Get();
            if (keyframeManager.SetEditedCamera(index))
                UI::Toasts::Show(keyframeManager.GetCameraName(index), true);
        }

        std::optional<std::string> WhyCantSwitchCamera(int index)
        {
            if (auto reason = NotInDemo())
                return reason;
            const auto& keyframeManager = KeyframeManager::Get();
            if (index >= keyframeManager.GetCameraCount())
                return std::format("There is no camera {}: add one in the Camera tab", index + 1);
            return std::nullopt;
        }

        // A cut to the edited camera at the playhead (on the timeline's Camera Cut lane); one already there is changed
        void CutHere()
        {
            auto& keyframeManager = KeyframeManager::Get();
            const auto& property = keyframeManager.GetProperty(Types::KeyframeablePropertyType::CameraCut);
            auto& cuts = keyframeManager.GetKeyframes(property);
            const auto tick = Playback::GetTimelineTick();
            const auto camera = static_cast<float>(keyframeManager.GetEditedCamera() + 1);
            if (const auto here = std::ranges::find(cuts, tick, &Types::Keyframe::tick); here != cuts.end())
            {
                if (here->value.floatingPoint == camera)
                {
                    UI::Toasts::Show(std::format("There's already a cut to {} at {}",
                                                 keyframeManager.GetCameraName(keyframeManager.GetEditedCamera()),
                                                 UI::Toasts::FormatTime(tick)));
                    return;
                }
                auto changed = *here;
                changed.value = Types::KeyframeValue(camera);
                keyframeManager.ChangeKeyframes(property, {changed}, "change a cut");
            }
            else
            {
                keyframeManager.AddKeyframe(property, Types::Keyframe(property, tick, Types::KeyframeValue(camera)));
                keyframeManager.SortAndSaveKeyframes(cuts);
            }
            UI::Toasts::Show(std::format("Cut to {} at {}", keyframeManager.GetCameraName(keyframeManager.GetEditedCamera()),
                                         UI::Toasts::FormatTime(tick)),
                             true);
        }

        void TogglePov()
        {
            auto& cameraManager = CameraManager::Get();
            if (cameraManager.GetActiveCamera()->GetMode() != Camera::Mode::FirstPerson)
            {
                cameraManager.SetActiveCamera(Camera::Mode::FirstPerson);
                return;
            }
            cameraManager.SetActiveCamera(cameraManager.GetPreviousActiveCamera()->GetMode());
            if (cameraManager.GetActiveCamera()->GetMode() == Camera::Mode::Free)
                UI::UIManager::Get().GetUIComponent(UI::Component::GameView)->SetHasFocus(true);
        }
    }  // namespace

    void CampathManager::ClearNodes()
    {
        const auto& property = GetCampathProperty();
        auto& keyframeManager = KeyframeManager::Get();
        if (keyframeManager.GetKeyframes(property).empty())
            return;
        keyframeManager.ClearKeyframes(property);
        keyframeManager.SortAndSaveKeyframes(keyframeManager.GetKeyframes(property));
        UI::Toasts::Show("Campath cleared", true);
    }

    void CampathManager::Initialize()
    {
        using UI::Commands::Bit;
        using UI::Commands::Context;
        // (K and the others also while flying, which is where nodes are placed from)
        const auto flyingOrNot = Bit(Context::Fly) | Bit(Context::Global);

        UI::Commands::Register({
            .id = "campath.addNode",
            .label = "Add a campath node",
            .category = "Campath",
            .defaults = {ImGuiKey_K},
            .contexts = flyingOrNot,
            .unavailable = WhyCantPlaceNodes,
            .run = AddNode,
            .keywords = "dolly path keyframe camera",
        });
        UI::Commands::Register({
            .id = "campath.updateNode",
            .label = "Update the node to the camera",
            .category = "Campath",
            .defaults = {ImGuiKey_U},
            .contexts = flyingOrNot,
            .unavailable =
                []() -> std::optional<std::string> {
                if (auto reason = WhyCantPlaceNodes())
                    return reason;
                if (!GetNodeToUpdate())
                    return "Select a node on the timeline, or go to one";
                return std::nullopt;
            },
            .run =
                [] {
                    auto& keyframeManager = KeyframeManager::Get();
                    auto node = GetNodeToUpdate();
                    keyframeManager.BeginModifyingKeyframeValue(*node);
                    node->value = GetCameraData(node->value.cameraData.rotation);
                    keyframeManager.EndModifyingKeyframeValue(GetCampathProperty(), *node);
                    keyframeManager.SortAndSaveKeyframes(keyframeManager.GetKeyframes(GetCampathProperty()));
                    UI::Toasts::Show(std::format("Node at {} moved to the camera", UI::Toasts::FormatTime(node->tick)),
                                     true);
                },
            .keywords = "dolly path keyframe set move",
        });
        UI::Commands::Register({
            .id = "campath.play",
            .label = "Play the campath (dolly camera) or leave it",
            .category = "Campath",
            .defaults = {ImGuiKey_J},
            .contexts = flyingOrNot,
            .unavailable = NotInDemo,
            .run = PlayPath,
            .keywords = "dolly path preview",
        });
        UI::Commands::Register({
            .id = "campath.clear",
            .label = "Clear the campath",
            .category = "Campath",
            .unavailable =
                []() -> std::optional<std::string> {
                if (auto reason = NotInDemo())
                    return reason;
                if (KeyframeManager::Get().GetKeyframes(GetCampathProperty()).empty())
                    return "The campath has no nodes";
                return std::nullopt;
            },
            .run = [this] { ClearNodes(); },
            .keywords = "dolly path delete remove nodes",
        });
        UI::Commands::Register({
            .id = "campath.constantSpeed",
            .label = "Constant speed along the campath",
            .category = "Campath",
            .unavailable = NotInDemo,
            .run =
                [] {
                    auto& keyframeManager = KeyframeManager::Get();
                    keyframeManager.SetConstantSpeed(!keyframeManager.IsConstantSpeed());
                    UI::Toasts::Show(keyframeManager.IsConstantSpeed() ? "The campath goes at constant speed"
                                                                       : "The campath goes by its nodes' times",
                                     true);
                },
            .keywords = "dolly path retime even speed velocity",
        });
        // The numbered cameras (the bare number keys are the camera modes')
        // (a command keeps views of its names, which these hold)
        static std::array<std::string, KeyframeLogic::MAX_CAMERAS> slotIds, slotLabels;
        for (int i = 0; i < KeyframeLogic::MAX_CAMERAS; ++i)
        {
            slotIds[i] = std::format("camera.slot{}", i + 1);
            slotLabels[i] = std::format("Camera {} (edit and play its campath)", i + 1);
            UI::Commands::Register({
                .id = slotIds[i],
                .label = slotLabels[i],
                .category = "Camera",
                .defaults = {static_cast<ImGuiKeyChord>(ImGuiMod_Alt | (ImGuiKey_1 + i))},
                .contexts = flyingOrNot,
                .unavailable = [i] { return WhyCantSwitchCamera(i); },
                .run = [i] { SwitchCamera(i); },
                .keywords = "numbered cameras shot angle switch",
            });
        }
        UI::Commands::Register({
            .id = "camera.add",
            .label = "Add a camera",
            .category = "Camera",
            .contexts = flyingOrNot,
            .unavailable =
                []() -> std::optional<std::string> {
                if (auto reason = NotInDemo())
                    return reason;
                if (KeyframeManager::Get().GetCameraCount() >= KeyframeLogic::MAX_CAMERAS)
                    return std::format("There are {} cameras already", KeyframeLogic::MAX_CAMERAS);
                return std::nullopt;
            },
            .run =
                [] {
                    if (KeyframeManager::Get().AddCamera())
                        UI::Toasts::Show(std::format("{} added", KeyframeManager::Get().GetCameraName(
                                                                         KeyframeManager::Get().GetEditedCamera())),
                                         true);
                },
            .keywords = "numbered cameras shot angle new",
        });
        UI::Commands::Register({
            .id = "camera.cutHere",
            .label = "Cut to this camera here",
            .category = "Camera",
            .defaults = {static_cast<ImGuiKeyChord>(ImGuiMod_Alt | ImGuiKey_C)},
            .contexts = flyingOrNot,
            .unavailable = NotInDemo,
            .run = CutHere,
            .keywords = "numbered cameras shot switch cut edit multicam",
        });
        UI::Commands::Register({
            .id = "camera.togglePov",
            .label = "First person, or back",
            .category = "Camera",
            .defaults = {ImGuiKey_F2},
            .contexts = flyingOrNot,
            .unavailable =
                []() -> std::optional<std::string> {
                if (auto reason = NotInDemo())
                    return reason;
                if (CameraManager::Get().GetActiveCamera()->GetMode() == Camera::Mode::Dolly)
                    return "Not from the dolly camera";
                return std::nullopt;
            },
            .run = TogglePov,
            .keywords = "pov player",
        });
    }
}  // namespace IWXMVM::Components
