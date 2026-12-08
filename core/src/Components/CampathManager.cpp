#include "StdInclude.hpp"
#include "CampathManager.hpp"

#include "CampathFile.hpp"
#include "Mod.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "UI/UIManager.hpp"
#include "UI/Commands.hpp"
#include "UI/Toasts.hpp"
#include "UI/TimelineSelection.hpp"
#include "UndoHistory.hpp"
#include "Playback.hpp"
#include "Utilities/MathUtils.hpp"
#include "Utilities/PathUtils.hpp"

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
            const auto& placed = keyframeManager.GetKeyframes(property);
            if (const auto here = std::ranges::find(placed, tick, &Types::Keyframe::tick); here != placed.end())
            {
                // a node placed over another replaces it (as Update does for the one at the playhead), one step of the
                // undo history, its ease kept; the camera where the node already is changes nothing
                auto replaced = *here;
                replaced.value = GetCameraData(here->value.cameraData.rotation);
                if (KeyframeLogic::IsSameCamera(here->value.cameraData, replaced.value.cameraData))
                {
                    UI::Toasts::Show(
                        std::format("The node at {} is already where the camera is", UI::Toasts::FormatTime(tick)));
                    return;
                }
                const auto& camera = replaced.value.cameraData;
                keyframeManager.ChangeKeyframes(property, {replaced}, "replace node");
                LOG_DEBUG("Replaced the node at tick {} with (x: {}; y: {}; z: {}) and (pitch: {}; yaw: {}; roll: {})",
                          tick, camera.position.x, camera.position.y, camera.position.z, camera.rotation.x,
                          camera.rotation.y, camera.rotation.z);
                UI::Toasts::Show(std::format("Node at {} replaced", UI::Toasts::FormatTime(tick)), true);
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

        const Types::KeyframeableProperty& GetAimProperty()
        {
            return KeyframeManager::Get().GetProperty(Types::KeyframeablePropertyType::DollyAimTarget);
        }

        std::optional<std::string> WhyNoNodes()
        {
            if (auto reason = NotInDemo())
                return reason;
            if (KeyframeManager::Get().GetKeyframes(GetCampathProperty()).empty())
                return "The campath has no nodes";
            return std::nullopt;
        }

        // The camera a path is put by: the one flying, or the one before it while the dolly plays the path (whose
        // view is the path's, not a place to put it)
        Camera& GetPlacementCamera()
        {
            auto& cameraManager = CameraManager::Get();
            auto& active = cameraManager.GetActiveCamera();
            if (active->GetMode() == Camera::Mode::Dolly && cameraManager.GetPreviousActiveCamera())
                return *cameraManager.GetPreviousActiveCamera();
            return *active;
        }

        // whether there is a camera to put a path by: not when the dolly is the only one there has been
        bool HasPlacementCamera()
        {
            auto& cameraManager = CameraManager::Get();
            return cameraManager.GetActiveCamera()->GetMode() != Camera::Mode::Dolly ||
                   static_cast<bool>(cameraManager.GetPreviousActiveCamera());
        }

        // the nodes and look-at targets a drag of Move or Turn is on, as they were when it began
        struct Drag
        {
            std::vector<Types::Keyframe> nodes;
            std::vector<Types::Keyframe> aim;
            bool wholePath = false;
            CampathTransform::Change change;
        };
        std::optional<Drag> drag;

        const Types::Keyframe* FindKey(const std::vector<Types::Keyframe>& keys, std::int32_t id)
        {
            const auto it = std::ranges::find(keys, id, &Types::Keyframe::id);
            return it == keys.end() ? nullptr : &*it;
        }

        // the keys as they were, back in the live ones (a preview moved them)
        void PutBack(const Drag& taken)
        {
            auto& keyframeManager = KeyframeManager::Get();
            auto& live = keyframeManager.GetKeyframes(GetCampathProperty());
            for (const auto& before : taken.nodes)
                if (auto it = std::ranges::find(live, before.id, &Types::Keyframe::id); it != live.end())
                    it->value = before.value;
            if (!taken.aim.empty())
            {
                auto& targets = keyframeManager.GetKeyframes(GetAimProperty());
                for (const auto& before : taken.aim)
                    if (auto it = std::ranges::find(targets, before.id, &Types::Keyframe::id); it != targets.end())
                        it->value = before.value;
                keyframeManager.SortAndSaveKeyframes(targets);
            }
        }

        // the live keys put as the change has them, the keys it began from kept as they were
        void PutChanged(const Drag& taken, const CampathTransform::Change& change)
        {
            auto& keyframeManager = KeyframeManager::Get();
            auto& live = keyframeManager.GetKeyframes(GetCampathProperty());
            for (const auto& before : taken.nodes)
                if (auto it = std::ranges::find(live, before.id, &Types::Keyframe::id); it != live.end())
                    it->value.cameraData =
                        CampathTransform::Apply(before.value.cameraData, change, MathUtils::NearestAngles);
            if (!taken.aim.empty())
            {
                auto& targets = keyframeManager.GetKeyframes(GetAimProperty());
                for (const auto& before : taken.aim)
                    if (auto it = std::ranges::find(targets, before.id, &Types::Keyframe::id); it != targets.end())
                        it->value = Types::KeyframeValue(CampathTransform::Apply(before.value.vector3, change));
                // (the dolly camera aims at what it has published)
                keyframeManager.SortAndSaveKeyframes(targets);
            }
        }

        // what a change is called in the undo history ("turn the campath", "move 3 nodes")
        std::string Describe(const CampathTransform::Change& change, const Drag& taken)
        {
            const bool moves = change.move != glm::vec3(0.0f);
            const bool turns = change.turn != glm::vec3(0.0f);
            const char* what = moves && turns ? "move and turn" : turns ? "turn" : "move";
            if (taken.wholePath)
                return std::format("{} the campath", what);
            return std::format("{} {}", what, KeyframeManager::DescribeKeys(GetCampathProperty(), taken.nodes.size()));
        }

        // The change made as one step to undo, from the keys as they were: the live ones are put back first, so the
        // step has the true "before" however the preview moved them
        void Commit(const Drag& taken, const CampathTransform::Change& change, const std::string& label)
        {
            auto& keyframeManager = KeyframeManager::Get();
            PutBack(taken);
            auto nodes = taken.nodes;
            for (auto& node : nodes)
                node.value.cameraData =
                    CampathTransform::Apply(node.value.cameraData, change, MathUtils::NearestAngles);
            auto targets = taken.aim;
            for (auto& target : targets)
                target.value = Types::KeyframeValue(CampathTransform::Apply(target.value.vector3, change));

            auto& history = UndoHistory::Get();
            history.BeginGroup(label);
            keyframeManager.ChangeKeyframes(GetCampathProperty(), std::move(nodes), label);
            if (!targets.empty())
                keyframeManager.ChangeKeyframes(GetAimProperty(), std::move(targets), label);
            history.EndGroup();
        }

        // the keys of a path as the timeline's selection
        std::vector<UI::TimelineSelection::Item> NodeItems(const std::vector<Types::Keyframe>& nodes)
        {
            std::vector<UI::TimelineSelection::Item> items;
            for (const auto& node : nodes)
                items.push_back(UI::TimelineSelection::KeyItem(Types::KeyframeablePropertyType::CampathCamera, node.id));
            return items;
        }

        // a file written beside its place first, so a crash while writing doesn't leave half a file
        bool WriteFile(const std::filesystem::path& path, const std::string& text)
        {
            std::error_code error;
            if (path.has_parent_path())
                std::filesystem::create_directories(path.parent_path(), error);
            auto temporary = path;
            temporary += ".tmp";
            {
                std::ofstream file(temporary, std::ios::binary);
                file << text;
                if (!file)
                    return false;
            }
            std::filesystem::rename(temporary, path, error);
            return !error;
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

    std::filesystem::path CampathManager::GetFolder()
    {
        const auto folder = PathUtils::GetModPath() / "campaths";
        std::error_code error;
        std::filesystem::create_directories(folder, error);
        return folder;
    }

    bool CampathManager::Save(const std::filesystem::path& path)
    {
        auto& keyframeManager = KeyframeManager::Get();
        CampathFile::Campath campath;
        campath.nodes = keyframeManager.GetKeyframes(GetCampathProperty());
        if (campath.nodes.empty())
        {
            UI::Toasts::Show("The campath has no nodes to save");
            return false;
        }
        campath.game = std::string(magic_enum::enum_name(Mod::GetGameInterface()->GetGame()));
        campath.demo = Mod::GetGameInterface()->GetDemoInfo().name;
        campath.constantSpeed = keyframeManager.IsConstantSpeed();
        const auto& targets = keyframeManager.GetKeyframes(GetAimProperty());
        campath.hasAim = !targets.empty();
        campath.aimMuted = keyframeManager.IsDollyAimMuted();
        campath.aim = targets;
        campath.start = CampathFile::GetStart(campath);

        if (!WriteFile(path, CampathFile::Write(campath).dump(2)))
        {
            LOG_ERROR("Failed to write the campath to {}", path.string());
            UI::Toasts::Show(std::format("Couldn't write {}", path.filename().string()));
            return false;
        }
        LOG_INFO("Saved the campath ({} nodes) to {}", campath.nodes.size(), path.string());
        UI::Toasts::Show(std::format("Campath saved as {}: {} nodes", path.stem().string(), campath.nodes.size()));
        return true;
    }

    bool CampathManager::Load(const std::filesystem::path& path, bool atCamera)
    {
        const auto name = path.filename().string();
        nlohmann::json root;
        {
            std::ifstream file(path, std::ios::binary);
            if (!file)
            {
                LOG_ERROR("Failed to open the campath {}", path.string());
                UI::Toasts::Show(std::format("Couldn't open {}", name));
                return false;
            }
            try
            {
                root = nlohmann::json::parse(file);
            }
            catch (const std::exception& e)
            {
                LOG_ERROR("Failed to parse the campath {} ({})", path.string(), e.what());
                UI::Toasts::Show(std::format("{} isn't a campath file", name));
                return false;
            }
        }
        std::string why;
        auto campath = CampathFile::Read(root, GetCampathProperty(), GetAimProperty(), Playback::GetTimelineTick(), &why);
        if (!campath)
        {
            LOG_ERROR("Failed to read the campath {}: {}", path.string(), why);
            UI::Toasts::Show(std::format("{}: {}", name, why));
            return false;
        }

        auto& keyframeManager = KeyframeManager::Get();
        if (drag)
            CancelTransform();
        // The path from another map isn't where you are: with the camera for it, the path (and its look-at targets) is
        // put with its first node there, facing the way the camera does, before it is added, so it is the same step
        const bool put = atCamera && HasPlacementCamera();
        if (put)
        {
            auto& camera = GetPlacementCamera();
            CampathTransform::PlaceAtCamera(campath->nodes, campath->aim, camera.GetPosition(), camera.GetRotation().y,
                                            MathUtils::NearestAngles);
        }
        // (one step: the old nodes out, the file's in, its speed, and the look-at targets with them)
        auto& history = UndoHistory::Get();
        history.BeginGroup("load a campath");
        const auto old = keyframeManager.GetKeyframes(GetCampathProperty());
        if (!old.empty())
            keyframeManager.RemoveKeyframes(GetCampathProperty(), old, "load a campath");
        keyframeManager.AddKeyframes(GetCampathProperty(), campath->nodes);
        keyframeManager.SetConstantSpeed(campath->constantSpeed);
        if (campath->hasAim)
        {
            const auto oldTargets = keyframeManager.GetKeyframes(GetAimProperty());
            if (!oldTargets.empty())
                keyframeManager.RemoveKeyframes(GetAimProperty(), oldTargets, "load a campath");
            if (!campath->aim.empty())
                keyframeManager.AddKeyframes(GetAimProperty(), campath->aim);
            keyframeManager.SetDollyAimMuted(campath->aimMuted);
        }
        history.EndGroup();
        UI::TimelineSelection::Set(NodeItems(keyframeManager.GetKeyframes(GetCampathProperty())));

        const auto length = CampathFile::GetLength(*campath);
        auto message = std::format("Loaded {}: {} nodes{}", path.stem().string(), campath->nodes.size(),
                                   length > 0 ? std::format(", {:.1f} s", length / 1000.0) : std::string());
        message += put ? ", starting at the camera" : ", where it was saved";
        if (const auto end = Mod::GetGameInterface()->GetDemoInfo().endTick; end > 0 && campath->start + length > end)
            message += " (past the end of this demo)";
        if (campath->skipped > 0)
            message += std::format(" ({} left out)", campath->skipped);
        LOG_INFO("Loaded the campath {} ({} nodes, first at tick {}{})", path.string(), campath->nodes.size(),
                 campath->start, put ? ", started at the camera" : "");
        UI::Toasts::Show(std::move(message), true);
        return true;
    }

    std::vector<std::int32_t> CampathManager::GetTransformNodes() const
    {
        const auto& nodes = KeyframeManager::Get().GetKeyframes(GetCampathProperty());
        std::vector<std::int32_t> selected;
        for (const auto& item : UI::TimelineSelection::Get())
        {
            if (item.kind != UI::TimelineSelection::Kind::Key ||
                item.owner != static_cast<std::uint32_t>(Types::KeyframeablePropertyType::CampathCamera))
                continue;
            const auto id = static_cast<std::int32_t>(item.id);
            if (FindKey(nodes, id))
                selected.push_back(id);
        }
        if (selected.size() >= 2)
            return selected;
        selected.clear();
        for (const auto& node : nodes)
            selected.push_back(node.id);
        return selected;
    }

    bool CampathManager::IsTransforming() const
    {
        return drag.has_value();
    }

    void CampathManager::BeginTransform(bool aimFollows)
    {
        if (drag)
            CancelTransform();
        auto& keyframeManager = KeyframeManager::Get();
        const auto& nodes = keyframeManager.GetKeyframes(GetCampathProperty());
        const auto ids = GetTransformNodes();
        Drag taken;
        for (const auto& node : nodes)
            if (std::ranges::find(ids, node.id) != ids.end())
                taken.nodes.push_back(node);
        if (taken.nodes.empty())
            return;
        taken.wholePath = taken.nodes.size() == nodes.size();
        if (aimFollows && taken.wholePath)
            taken.aim = keyframeManager.GetKeyframes(GetAimProperty());
        drag = std::move(taken);
    }

    void CampathManager::PreviewTransform(CampathTransform::Pivot pivot, glm::vec3 turn, glm::vec3 move)
    {
        if (!drag)
            return;
        // (the pivot from the nodes as they began, so it stays while they move)
        drag->change = CampathTransform::Change{
            .pivot = CampathTransform::GetPivot(pivot, drag->nodes, GetPlacementCamera().GetPosition()),
            .turn = turn,
            .move = move};
        PutChanged(*drag, drag->change);
    }

    void CampathManager::CancelTransform()
    {
        if (!drag)
            return;
        PutBack(*drag);
        drag.reset();
    }

    void CampathManager::EndTransform()
    {
        if (!drag)
            return;
        const auto taken = std::move(*drag);
        drag.reset();
        if (taken.change.IsNone())
        {
            PutBack(taken);
            return;
        }
        Commit(taken, taken.change, Describe(taken.change, taken));
    }

    bool CampathManager::StartAtCamera(bool aimFollows)
    {
        auto& keyframeManager = KeyframeManager::Get();
        const auto& nodes = keyframeManager.GetKeyframes(GetCampathProperty());
        const auto first = CampathTransform::GetFirst(nodes);
        if (!first)
        {
            UI::Toasts::Show("The campath has no nodes");
            return false;
        }
        if (drag)
            CancelTransform();
        auto& camera = GetPlacementCamera();
        const auto change = CampathTransform::StartAt(first->value.cameraData, camera.GetPosition(), camera.GetRotation().y);
        if (change.IsNone())
        {
            UI::Toasts::Show("The campath already starts at the camera");
            return false;
        }
        Drag taken;
        taken.nodes = nodes;
        taken.wholePath = true;
        if (aimFollows)
            taken.aim = keyframeManager.GetKeyframes(GetAimProperty());
        Commit(taken, change, "start the campath at the camera");
        UI::Toasts::Show("Campath moved to the camera", true);
        return true;
    }

    void CampathManager::SelectAllNodes()
    {
        UI::TimelineSelection::Set(NodeItems(KeyframeManager::Get().GetKeyframes(GetCampathProperty())));
    }

    void CampathManager::Initialize()
    {
        using UI::Commands::Bit;
        using UI::Commands::Context;
        // (K and the others also while flying, which is where nodes are placed from)
        const auto flyingOrNot = Bit(Context::Fly) | Bit(Context::Global);

        UI::Commands::Register({
            .id = "campath.addNode",
            .label = "Add a campath node (replaces the one at the playhead)",
            .category = "Campath",
            .defaults = {ImGuiKey_K},
            .contexts = flyingOrNot,
            .unavailable = WhyCantPlaceNodes,
            .run = AddNode,
            .keywords = "dolly path keyframe camera replace overwrite",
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
        // the campath in a file of its own, to load on another map
        UI::Commands::Register({
            .id = "campath.save",
            .label = "Save the campath to a file...",
            .category = "Campath",
            .unavailable = WhyNoNodes,
            .run =
                [this] {
                    const auto path = PathUtils::OpenFileDialog(
                        true, OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT, "Campath (*.json)\0*.json\0",
                        "json", GetFolder());
                    if (path)
                        Save(*path);
                },
            .keywords = "dolly path nodes export file keep",
        });
        UI::Commands::Register({
            .id = "campath.load",
            .label = "Load a campath from a file...",
            .category = "Campath",
            .unavailable = NotInDemo,
            .run =
                [this] {
                    const auto path = PathUtils::OpenFileDialog(
                        false, OFN_EXPLORER | OFN_FILEMUSTEXIST, "Campath (*.json)\0*.json\0", "json", GetFolder());
                    // (at the camera or where it was saved, as the Camera tab's tick says)
                    if (path)
                        Load(*path, PreferencesConfiguration::Get().campathLoadsAtCamera);
                },
            .keywords = "dolly path nodes import open file another map",
        });
        UI::Commands::Register({
            .id = "campath.selectAll",
            .label = "Select every campath node",
            .category = "Campath",
            .unavailable = WhyNoNodes,
            .run = [this] { SelectAllNodes(); },
            .keywords = "dolly path nodes all move turn",
        });
        UI::Commands::Register({
            .id = "campath.startAtCamera",
            .label = "Start the campath at the camera",
            .category = "Campath",
            .unavailable =
                []() -> std::optional<std::string> {
                if (auto reason = WhyNoNodes())
                    return reason;
                if (!HasPlacementCamera())
                    return "Switch to another camera first";
                return std::nullopt;
            },
            .run =
                [this] {
                    // (the look-at targets go with the path when it has them)
                    StartAtCamera(true);
                },
            .keywords = "dolly path nodes move turn place put here another map",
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
