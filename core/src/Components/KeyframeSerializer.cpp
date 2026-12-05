#include "StdInclude.hpp"
#include "KeyframeSerializer.hpp"
#include "LensFlare.hpp"
#include "Tracking.hpp"
#include "ProjectEffects.hpp"

#include "nlohmann/json.hpp"

#include "Utilities/PathUtils.hpp"
#include "KeyframeManager.hpp"
#include "Mod.hpp"
#include "Playback.hpp"
#include "Markers.hpp"
#include "CameraManager.hpp"
#include "RuntimeProperties.hpp"
#include "DemoFile.hpp"
#include "DemoSceneLogic.hpp"
#include "UI/Commands.hpp"
#include "UI/Toasts.hpp"

namespace IWXMVM::Components
{
    constexpr std::string_view NODE_GAME_NAME = "game";
    constexpr std::string_view NODE_DEMO_NAME = "demo";
    constexpr std::string_view NODE_FROZEN_TICK = "frozenTick";
    constexpr std::string_view NODE_PROPERTIES = "properties";
    constexpr std::string_view NODE_PROPERTY = "property";
    constexpr std::string_view NODE_TICK = "tick";
    constexpr std::string_view NODE_TYPE = "type";
    constexpr std::string_view NODE_VALUES = "values";
    constexpr std::string_view NODE_VALUE = "value";
    constexpr std::string_view NODE_KEYFRAMES = "keyframes";
    constexpr std::string_view NODE_MARKERS = "markers";
    constexpr std::string_view NODE_NAME = "name";
    // added with interpolation per key (older builds skip them): a key's, when it isn't "Auto" (which is what keys
    // without one are), its eases when it has them, and the campath's constant speed when it is on
    constexpr std::string_view NODE_INTERPOLATION = "interpolation";
    constexpr std::string_view NODE_EASE_IN = "easeIn";
    constexpr std::string_view NODE_EASE_OUT = "easeOut";
    // a node's eases that follow Auto Ease, when they do (older builds ignore them)
    constexpr std::string_view NODE_AUTO_EASE_IN = "autoEaseIn";
    constexpr std::string_view NODE_AUTO_EASE_OUT = "autoEaseOut";
    constexpr std::string_view NODE_AIM_MUTED = "aimMuted";
    constexpr std::string_view NODE_CONSTANT_SPEED = "constantSpeed";
    // the campath's angles are kept as they are set (a node a whole turn on turns the camera that turn): a file
    // without it is from when each node's were taken the short way round from the node's before, and is read so
    constexpr std::string_view NODE_ANGLES_KEPT = "anglesKept";
    // a key's Bezier handles (the graph's; older builds skip them)
    constexpr std::string_view NODE_HANDLE_IN = "handleIn";
    constexpr std::string_view NODE_HANDLE_OUT = "handleOut";
    // the numbered cameras after the first (camera 1 is the campath property, as it was before there were more): each
    // its keys and constant speed, which one is edited and, when it is off, that the cuts aren't followed (older builds
    // skip them)
    constexpr std::string_view NODE_CAMERAS = "cameras";
    constexpr std::string_view NODE_EDITED_CAMERA = "editedCamera";
    constexpr std::string_view NODE_FOLLOW_CUTS = "followCuts";
    // the cameras' names, in order, camera 1's first (an empty one is the default; only when there is one)
    constexpr std::string_view NODE_CAMERA_NAMES = "cameraNames";
    // the bone camera's settings (older builds skip them)
    constexpr std::string_view NODE_BONE_CAMERA = "boneCamera";
    // what the lens's Track focus and the lens flare follow (Types::ScreenTrack), and the flare's light
    constexpr std::string_view NODE_TRACKING = "tracking";
    // the effects' settings (Components::ProjectEffects; older builds skip them)
    constexpr std::string_view NODE_EFFECTS = "effects";
    // the effects as last written or read, so a change of them is saved too (WriteRecentIfChanged)
    std::string lastEffects;
    std::mutex effectsMutex;
    // the bullet time spans (older builds skip them, and play what is keyed after a span
    // that much early)
    constexpr std::string_view NODE_FROZEN_SPANS = "frozenSpans";
    // A property made at run time (ReShade's values) is "ReShade", with its id and what
    // it needs to be made again while ReShade doesn't have it (RuntimeProperties::Write), so its keys stay in the file
    // (older builds skip it)
    constexpr std::string_view NODE_RUNTIME_PROPERTY = "ReShade";
    // whose keys they are, and the last of another PC's this one read for the demo (see DemoSceneLogic::ReadsCarried;
    // older builds skip them)
    constexpr std::string_view NODE_BY = "by";
    constexpr std::string_view NODE_CARRIED_READ = "carriedRead";

    BoneCamera& GetBoneCamera()
    {
        return static_cast<BoneCamera&>(*CameraManager::Get().GetCamera(Camera::Mode::Bone));
    }

    nlohmann::json WriteBoneCamera(const Types::BoneCameraSettings& settings)
    {
        return {
            {"target", settings.target.kind == Types::BoneCameraTargetKind::Actor ? "actor" : "player"},
            {"id", settings.target.id},
            {"bone", settings.bone},
            {"offset", {settings.positionOffset.x, settings.positionOffset.y, settings.positionOffset.z}},
            {"rotation", {settings.rotationOffset.x, settings.rotationOffset.y, settings.rotationOffset.z}},
            {"fov", settings.fov},
            {"steady", settings.steady},
            {"turn", magic_enum::enum_name(settings.turn)},
            {"showBone", settings.showBone},
        };
    }

    Types::BoneCameraSettings ReadBoneCamera(const nlohmann::json& node)
    {
        Types::BoneCameraSettings settings;
        settings.target.kind = node.value("target", std::string()) == "actor" ? Types::BoneCameraTargetKind::Actor
                                                                             : Types::BoneCameraTargetKind::Player;
        settings.target.id = node.value("id", 0);
        settings.bone = node.value("bone", settings.bone);
        const auto vector = [&](const char* name) {
            const auto values = node.value(name, std::vector<float>{});
            return values.size() == 3 ? glm::vec3(values[0], values[1], values[2]) : glm::vec3(0.0f);
        };
        settings.positionOffset = vector("offset");
        settings.rotationOffset = vector("rotation");
        settings.fov = std::clamp(node.value("fov", settings.fov), 1.0f, 160.0f);
        settings.steady = std::clamp(node.value("steady", 0.0f), 0.0f, 0.5f);
        settings.turn = magic_enum::enum_cast<Types::BoneCameraTurn>(node.value("turn", std::string()))
                            .value_or(Types::BoneCameraTurn::Bone);
        settings.showBone = node.value("showBone", true);
        return settings;
    }

    // a property's keys as a file has them
    static nlohmann::json WriteKeys(const Types::KeyframeableProperty& p, const std::vector<Types::Keyframe>& ks)
    {
        nlohmann::json keyframeList = nlohmann::json::array();
        for (const auto& k : ks)
        {
            nlohmann::json keyframeObject;
            keyframeObject[NODE_TICK] = k.tick;

            nlohmann::json keyframeValueObject;
            keyframeValueObject[NODE_TYPE] = magic_enum::enum_name(p.valueType);

            nlohmann::json keyframeValuesArray;
            keyframeValuesArray = nlohmann::json::array();
            for (int i = 0; i < p.GetValueCount(); i++)
            {
                keyframeValuesArray.push_back(k.value.GetByIndex(i));
            }
            keyframeValueObject[NODE_VALUES] = keyframeValuesArray;

            keyframeObject[NODE_VALUE] = keyframeValueObject;
            if (k.interpolation != Types::KeyInterpolation::Auto)
                keyframeObject[NODE_INTERPOLATION] = magic_enum::enum_name(k.interpolation);
            if (k.easeIn > 0.0f)
                keyframeObject[NODE_EASE_IN] = k.easeIn;
            if (k.easeOut > 0.0f)
                keyframeObject[NODE_EASE_OUT] = k.easeOut;
            if (k.autoEaseIn)
                keyframeObject[NODE_AUTO_EASE_IN] = true;
            if (k.autoEaseOut)
                keyframeObject[NODE_AUTO_EASE_OUT] = true;
            // its Bezier handles, when it has them: how far along (influence) and each value's slope
            const auto writeHandle = [&](std::string_view node, const Types::Keyframe::Handle& handle) {
                if (!handle.set)
                    return;
                keyframeObject[node] = {{"influence", handle.influence},
                                        {"slope", std::vector<float>(handle.slope.begin(),
                                                                     handle.slope.begin() + std::clamp(p.GetValueCount(), 1, 7))}};
            };
            writeHandle(NODE_HANDLE_IN, k.handleIn);
            writeHandle(NODE_HANDLE_OUT, k.handleOut);
            keyframeList.push_back(keyframeObject);
        }

        return keyframeList;
    }

    // the keys as a file has them
    static nlohmann::json ToJson()
    {
        using json = nlohmann::json;

        json rootNode;
        rootNode[NODE_GAME_NAME] = magic_enum::enum_name(Mod::GetGameInterface()->GetGame());
        rootNode[NODE_DEMO_NAME] = Mod::GetGameInterface()->GetDemoInfo().name;
        if (Components::Playback::IsGameFrozen())
        {
            rootNode[NODE_FROZEN_TICK] = Components::Playback::GetFrozenTick().value();
        }
        
        rootNode[NODE_ANGLES_KEPT] = true;
        json properties = json::array();

        for (auto& [p, ks] : KeyframeManager::Get().GetKeyframes())
        {
            // Properties without keys are left out, but the campath, which says whether it goes at constant speed:
            // older builds stop reading at a property they don't know, and a file without keys of the properties
            // added since stays readable for them
            if (ks.empty() && p.type != Types::KeyframeablePropertyType::CampathCamera)
                continue;

            json propertyObject;
            if (const auto runtime = RuntimeProperties::Find(p.type))
            {
                RuntimeProperties::Write(*runtime, propertyObject);
                propertyObject[NODE_PROPERTY] = NODE_RUNTIME_PROPERTY;
            }
            else
            {
                propertyObject[NODE_PROPERTY] = magic_enum::enum_name(p.type);
            }
            // (camera 1's: the file's campath, which older builds read as the only one)
            if (p.type == Types::KeyframeablePropertyType::CampathCamera && KeyframeManager::Get().IsCameraConstantSpeed(0))
                propertyObject[NODE_CONSTANT_SPEED] = true;

            if (p.type == Types::KeyframeablePropertyType::DollyAimTarget && KeyframeManager::Get().IsDollyAimMuted())
                propertyObject[NODE_AIM_MUTED] = true;

            const auto& written = p.type == Types::KeyframeablePropertyType::CampathCamera
                                      ? KeyframeManager::Get().GetCameraNodes(0)
                                      : ks;
            const auto keyframeList = WriteKeys(p, written);
            propertyObject[NODE_KEYFRAMES] = keyframeList;
            properties.push_back(propertyObject);
        }

        rootNode[NODE_PROPERTIES] = properties;

        // the cameras after the first (a file with one has none of this: it is as it was before there were more)
        {
            const auto& manager = KeyframeManager::Get();
            const auto count = manager.GetCameraCount();
            if (count > 1)
            {
                const auto& campath = manager.GetProperty(Types::KeyframeablePropertyType::CampathCamera);
                json cameras = json::array();
                for (int i = 1; i < count; ++i)
                {
                    json camera;
                    if (manager.IsCameraConstantSpeed(i))
                        camera[NODE_CONSTANT_SPEED] = true;
                    camera[NODE_KEYFRAMES] = WriteKeys(campath, manager.GetCameraNodes(i));
                    cameras.push_back(camera);
                }
                rootNode[NODE_CAMERAS] = cameras;
                rootNode[NODE_EDITED_CAMERA] = manager.GetEditedCamera();
            }
            if (!manager.AreCutsFollowed())
                rootNode[NODE_FOLLOW_CUTS] = false;
            if (manager.HasCustomCameraNames())
            {
                json names = json::array();
                for (int i = 0; i < count; ++i)
                    names.push_back(manager.GetCustomCameraName(i));
                rootNode[NODE_CAMERA_NAMES] = names;
            }
        }

        // the timeline's markers (older builds read the file without them)
        json markers = json::array();
        for (const auto& marker : Markers::GetAll())
            markers.push_back({{NODE_TICK, marker.tick}, {NODE_NAME, marker.name}});
        rootNode[NODE_MARKERS] = markers;

        rootNode[NODE_BONE_CAMERA] = WriteBoneCamera(GetBoneCamera().GetSettings());
        {
            const auto flare = LensFlare::GetSettings();
            rootNode[NODE_TRACKING] = {{"focus", Tracking::ToJson(Tracking::GetFocusTrack())},
                                       {"focus2", Tracking::ToJson(Tracking::GetFocusTrack2())},
                                       {"flare", Tracking::ToJson(flare.track)},
                                       {"flareLight", magic_enum::enum_name(flare.source)}};
        }

        {
            const auto effects = ProjectEffects::Write();
            rootNode[NODE_EFFECTS] = effects;
            std::lock_guard lock(effectsMutex);
            lastEffects = effects.dump();
        }

        json spans = json::array();
        for (const auto& span : *Components::Playback::GetFrozenSpans())
            spans.push_back({{NODE_TICK, span.worldTick}, {"length", span.length}, {"actorsMove", span.actorsMove}});
        if (!spans.empty())
            rootNode[NODE_FROZEN_SPANS] = spans;
        return rootNode;
    }

    static void WriteTo(const std::filesystem::path& path, const nlohmann::json& rootNode)
    {
        if (!std::filesystem::exists(path.parent_path()))
        {
            std::filesystem::create_directories(path.parent_path());
        }

        // written next to it first, so a crash while writing doesn't leave half a file
        auto temporary = path;
        temporary += ".tmp";
        {
            std::ofstream keyframeFile(temporary);
            keyframeFile << rootNode.dump(4);
            if (!keyframeFile)
            {
                LOG_ERROR("Failed to write keyframes to {}", temporary.string());
                return;
            }
        }
        std::error_code error;
        std::filesystem::rename(temporary, path, error);
        if (error)
            LOG_ERROR("Failed to write keyframes to {}: {}", path.string(), error.message());
    }

    void KeyframeSerializer::Write(std::filesystem::path path)
    {
        WriteTo(path, ToJson());
    }

    Types::KeyframeValue ReadValueOfType(const Types::KeyframeValueType valueType, const nlohmann::json& values)
    {
        switch (valueType)
        {
            case Types::KeyframeValueType::FloatingPoint:
                return Types::KeyframeValue(values[0].get<float>());
            case Types::KeyframeValueType::Vector3:
                return Types::KeyframeValue(
                    glm::vec3(
                        values[0].get<float>(),
                        values[1].get<float>(), 
                        values[2].get<float>()
                    )
                );
            case Types::KeyframeValueType::CameraData:
                auto cameraData = Types::CameraData();
                cameraData.position = glm::vec3(values[0].get<float>(), values[1].get<float>(), values[2].get<float>());
                cameraData.rotation = glm::vec3(values[3].get<float>(), values[4].get<float>(), values[5].get<float>());
                cameraData.fov = values[6].get<float>();
                return Types::KeyframeValue(cameraData);
            default:
                LOG_ERROR("Value type {} is unhandled", magic_enum::enum_name(valueType));
                throw std::runtime_error("Encountered unhandled value type");
        }
    }

    // A run-time property as the file has it: the one of its id if ReShade has it now, else made from what the file
    // says, so that its keys are kept (and show as of an effect that isn't loaded)
    std::optional<Types::KeyframeablePropertyType> ReadRuntimeProperty(const nlohmann::json& node)
    {
        const auto description = RuntimeProperties::Read(node);
        if (!description)
            return std::nullopt;
        const auto type = RuntimeProperties::Register(*description);
        KeyframeManager::Get().AddProperty(type);
        return type;
    }

    // A property's keys read from a file's list of them, added to keyframes
    static void ReadKeys(const Types::KeyframeableProperty& property, const nlohmann::json& list,
                         std::vector<Types::Keyframe>& keyframes)
    {
        for (auto keyframe = list.begin(); keyframe != list.end(); ++keyframe)
        {
            auto tick = keyframe->at(NODE_TICK).get<uint32_t>();
            auto valueNode = keyframe->at(NODE_VALUE);
            auto valueTypeName = valueNode[NODE_TYPE].get<std::string>();
            auto valueType = magic_enum::enum_cast<Types::KeyframeValueType>(valueTypeName);
            if (!valueType.has_value())
            {
                LOG_ERROR("Unknown value type \"{0}\"", valueTypeName);
                throw std::runtime_error("Unknown value type encountered");
            }
            // (a ReShade value whose effect has another type of value now)
            if (valueType.value() != property.valueType)
                continue;
            Types::KeyframeValue value = ReadValueOfType(valueType.value(), valueNode[NODE_VALUES]);

            Types::Keyframe read(property, tick, Types::KeyframeValue(value));
            // (one a later build adds is read as Auto)
            read.interpolation =
                magic_enum::enum_cast<Types::KeyInterpolation>(keyframe->value(NODE_INTERPOLATION, "Auto"))
                    .value_or(Types::KeyInterpolation::Auto);
            read.easeIn = std::clamp(keyframe->value(NODE_EASE_IN, 0.0f), 0.0f, 1.0f);
            read.easeOut = std::clamp(keyframe->value(NODE_EASE_OUT, 0.0f), 0.0f, 1.0f);
            read.autoEaseIn = keyframe->value(NODE_AUTO_EASE_IN, false);
            read.autoEaseOut = keyframe->value(NODE_AUTO_EASE_OUT, false);
            const auto readHandle = [&](std::string_view node, Types::Keyframe::Handle& handle) {
                if (!keyframe->contains(node) || !(*keyframe)[node].is_object())
                    return;
                const auto& h = (*keyframe)[node];
                handle.set = true;
                handle.influence = std::clamp(h.value("influence", 1.0f / 3.0f), 0.01f, 1.0f);
                if (h.contains("slope") && h["slope"].is_array())
                    for (std::size_t i = 0; i < h["slope"].size() && i < handle.slope.size(); ++i)
                        handle.slope[i] = h["slope"][i].is_number() ? h["slope"][i].get<float>() : 0.0f;
            };
            readHandle(NODE_HANDLE_IN, read.handleIn);
            readHandle(NODE_HANDLE_OUT, read.handleOut);
            keyframes.push_back(KeyframeLogic::Normalize(read, property.type));
        }
    }

    // keys as a file has them, read into the demo's (with requireDemoMatch, only a file of this demo's name)
    static void ReadRoot(nlohmann::json rootNode, bool requireDemoMatch)
    {
        using json = nlohmann::json;

        try
        {
            auto gameName = rootNode[NODE_GAME_NAME].get<std::string>();
            auto currentGameName = magic_enum::enum_name(Mod::GetGameInterface()->GetGame());
            if (gameName.compare(currentGameName) != 0)
            {
                LOG_WARN("Game of loaded keyframes file doesnt match current game!");
                LOG_WARN("Expected: {0}", gameName);
                LOG_WARN("Actual: {0}", currentGameName);
            }

            auto demoName = rootNode[NODE_DEMO_NAME].get<std::string>();
            auto currentDemoName = Mod::GetGameInterface()->GetDemoInfo().name;
            if (demoName.compare(currentDemoName) != 0)
            {
                if (requireDemoMatch)
                {
                    LOG_INFO("Not loading keyframes since this demo is not the previous demo");
                    return;
                }

                LOG_WARN("Demo names dont match {0} vs {1}", demoName, currentDemoName);
                LOG_WARN("Expected: {0}", demoName);
                LOG_WARN("Actual: {0}", currentDemoName);
            }

            // (before the frozen tick, which is on the timeline they make)
            if (rootNode.contains(NODE_FROZEN_SPANS))
            {
                std::vector<Types::FrozenSpan> spans;
                for (const auto& span : rootNode[NODE_FROZEN_SPANS])
                {
                    const Types::FrozenSpan read{.worldTick = span.value(NODE_TICK, 0u),
                                                 .length = span.value("length", 0u),
                                                 .actorsMove = span.value("actorsMove", false)};
                    // (sorted, one at a tick, none empty)
                    if (read.length == 0 ||
                        std::ranges::find(spans, read.worldTick, &Types::FrozenSpan::worldTick) != spans.end())
                        continue;
                    spans.push_back(read);
                }
                std::ranges::sort(spans, {}, &Types::FrozenSpan::worldTick);
                Components::Playback::SetFrozenSpans(std::move(spans));
            }

            auto optFrozenTick = rootNode[NODE_FROZEN_TICK];
            Components::Playback::HandleImportedFrozenTickLogic(
                !optFrozenTick.is_null() ? std::optional{optFrozenTick.get<std::uint32_t>()} : std::nullopt);

            auto properties = rootNode[NODE_PROPERTIES];
            for (json::iterator propertyObject = properties.begin(); propertyObject != properties.end();
                 ++propertyObject)
            {
                auto propertyName = (*propertyObject)[NODE_PROPERTY].get<std::string>();

                auto propertyType = propertyName == NODE_RUNTIME_PROPERTY
                                        ? ReadRuntimeProperty(*propertyObject)
                                        : magic_enum::enum_cast<Types::KeyframeablePropertyType>(propertyName);
                if (!propertyType.has_value())
                {
                    // (one a later build animates: the others are read)
                    LOG_WARN("Skipping the keys of an unknown property \"{0}\"", propertyName);
                    continue;
                }
                // (the manager's own: each key read keeps a reference to it, KeyframeLogic::IsPath reads it)
                const auto& property = Components::KeyframeManager::Get().GetProperty(propertyType.value());
                if (property.type == Types::KeyframeablePropertyType::CampathCamera)
                    Components::KeyframeManager::Get().LoadCameraConstantSpeed(
                        0, propertyObject->value(NODE_CONSTANT_SPEED, false));

                // (camera 1's nodes, the file's campath, are the first camera's wherever the edited camera is)
                auto& keyframes = property.type == Types::KeyframeablePropertyType::CampathCamera
                                      ? Components::KeyframeManager::Get().GetCameraNodes(0)
                                      : Components::KeyframeManager::Get().GetKeyframes(property);
                ReadKeys(property, propertyObject->at(NODE_KEYFRAMES), keyframes);
                if (property.type == Types::KeyframeablePropertyType::DollyAimTarget)
                    KeyframeManager::Get().LoadDollyAimMuted(propertyObject->value(NODE_AIM_MUTED, false));
                if (property.valueType == Types::KeyframeValueType::CameraData &&
                    !rootNode.value(NODE_ANGLES_KEPT, false))
                {
                    std::ranges::stable_sort(keyframes, {}, &Types::Keyframe::tick);
                    KeyframeLogic::KeepShortTurns(keyframes);
                }
            }

            // the cameras after the first, added to those there are (as a file's keys are to the demo's)
            if (rootNode.contains(NODE_CAMERAS) && rootNode[NODE_CAMERAS].is_array())
            {
                auto& manager = Components::KeyframeManager::Get();
                const auto& campath = manager.GetProperty(Types::KeyframeablePropertyType::CampathCamera);
                const auto& cameras = rootNode[NODE_CAMERAS];
                manager.EnsureCameras(static_cast<int>(cameras.size()) + 1);
                for (std::size_t i = 0; i < cameras.size() && i + 1 < static_cast<std::size_t>(KeyframeLogic::MAX_CAMERAS);
                     ++i)
                {
                    const auto& camera = cameras[i];
                    if (!camera.is_object())
                        continue;
                    const auto index = static_cast<int>(i) + 1;
                    if (camera.value(NODE_CONSTANT_SPEED, false))
                        manager.LoadCameraConstantSpeed(index, true);
                    if (camera.contains(NODE_KEYFRAMES) && camera[NODE_KEYFRAMES].is_array())
                    {
                        auto& nodes = manager.GetCameraNodes(index);
                        ReadKeys(campath, camera[NODE_KEYFRAMES], nodes);
                        std::ranges::stable_sort(nodes, {}, &Types::Keyframe::tick);
                    }
                }
                manager.LoadEditedCamera(rootNode.value(NODE_EDITED_CAMERA, 0));
            }
            if (rootNode.contains(NODE_CAMERA_NAMES) && rootNode[NODE_CAMERA_NAMES].is_array())
            {
                const auto& names = rootNode[NODE_CAMERA_NAMES];
                auto& manager = Components::KeyframeManager::Get();
                for (std::size_t i = 0; i < names.size() && i < static_cast<std::size_t>(KeyframeLogic::MAX_CAMERAS); ++i)
                {
                    if (names[i].is_string())
                        manager.LoadCameraName(static_cast<int>(i), names[i].get<std::string>());
                }
            }
            if (rootNode.contains(NODE_FOLLOW_CUTS))
                Components::KeyframeManager::Get().LoadCutsFollowed(rootNode.value(NODE_FOLLOW_CUTS, true));

            if (rootNode.contains(NODE_MARKERS))
            {
                std::vector<Markers::Marker> markers;
                for (const auto& marker : rootNode[NODE_MARKERS])
                    markers.push_back({.tick = marker.at(NODE_TICK).get<std::uint32_t>(),
                                       .name = marker.value(NODE_NAME, std::string())});
                Markers::Append(std::move(markers));
            }

            // (a demo's own file without them leaves the defaults a demo starts with, see BoneCamera::Initialize)
            if (rootNode.contains(NODE_BONE_CAMERA))
                GetBoneCamera().SetSettings(ReadBoneCamera(rootNode[NODE_BONE_CAMERA]));
            // the effects' settings (a file from before leaves them as they are)
            if (rootNode.contains(NODE_EFFECTS))
            {
                ProjectEffects::Read(rootNode[NODE_EFFECTS]);
                std::lock_guard lock(effectsMutex);
                lastEffects = rootNode[NODE_EFFECTS].dump();
            }
            // what's followed: the file's, or nothing for one from before (the flare's light kept then)
            {
                const auto tracking = rootNode.value(NODE_TRACKING, nlohmann::json::object());
                Tracking::SetFocusTrack(Tracking::FromJson(tracking.value("focus", nlohmann::json())));
                Tracking::SetFocusTrack2(Tracking::FromJson(tracking.value("focus2", nlohmann::json())));
                auto flare = LensFlare::GetSettings();
                flare.track = Tracking::FromJson(tracking.value("flare", nlohmann::json()));
                // (a spot of the map only)
                if (flare.track.kind != Types::TrackKind::Point)
                    flare.track = {};
                if (const auto light =
                        magic_enum::enum_cast<LensFlare::Source>(tracking.value("flareLight", std::string())))
                    flare.source = *light;
                LensFlare::SetSettings(flare);
            }
        }
        catch (const std::exception& e)
        {
            LOG_ERROR("Failed to parse keyframe file ({})", e.what());
        }
    }

    // a keys file, as it reads; none without one, or for one that doesn't read
    static std::optional<nlohmann::json> ParseFile(const std::filesystem::path& path)
    {
        std::ifstream file(path);
        if (!file.is_open())
            return std::nullopt;
        try
        {
            auto rootNode = nlohmann::json::parse(file);
            if (rootNode.is_object())
                return rootNode;
            LOG_ERROR("Failed to parse keyframe file ({} isn't one)", path.string());
        }
        catch (const std::exception& e)
        {
            LOG_ERROR("Failed to parse keyframe file ({})", e.what());
        }
        return std::nullopt;
    }

    void KeyframeSerializer::Read(std::filesystem::path path, bool requireDemoMatch)
    {
        if (!std::filesystem::exists(path))
        {
            LOG_ERROR("Failed to read keyframe file at {}", path.string());
            return;
        }
        if (auto rootNode = ParseFile(path))
            ReadRoot(std::move(*rootNode), requireDemoMatch);
    }

    std::filesystem::path GetRecentKeyframesPath()
    {
        return PathUtils::GetModPath() / "keyframes";
    }

    auto GetDemoNameHash()
    {
        auto demoName = Mod::GetGameInterface()->GetDemoInfo().name;
        return std::hash<std::string>{}(demoName);
    }

    static std::filesystem::path GetRecentKeyframesFile()
    {
        return GetRecentKeyframesPath() / std::format("{:X}.json", GetDemoNameHash());
    }

    namespace
    {
        // The keys inside the demo's file too (DemoFile): what it carries looked at once the file is known, and this
        // PC's put in it only then (so that what it carries is never replaced before it's read). With this PC's own,
        // the hash of the last keys of another PC's it read for the demo (see DemoSceneLogic::ReadsCarried)
        std::filesystem::path filmLookedAt;
        std::string carriedRead;
        // the demo's keys were read before its file was known (in BO2, found after the film started): it's looked at
        // once it is (LookAtFilm), while the demo plays
        bool readWithoutFilm = false;

        // whether keys as a file has them are any: a key, a marker or a span of bullet time (without, they don't go in
        // a demo's file, and don't keep out those it carries)
        bool HasKeys(const nlohmann::json& rootNode)
        {
            const auto nonEmpty = [](const nlohmann::json& node, std::string_view name) {
                const auto found = node.find(name);
                return found != node.end() && found->is_array() && !found->empty();
            };
            if (const auto properties = rootNode.find(NODE_PROPERTIES);
                properties != rootNode.end() && properties->is_array())
                for (const auto& property : *properties)
                    if (property.is_object() && nonEmpty(property, NODE_KEYFRAMES))
                        return true;
            if (const auto cameras = rootNode.find(NODE_CAMERAS); cameras != rootNode.end() && cameras->is_array())
                for (const auto& camera : *cameras)
                    if (camera.is_object() && nonEmpty(camera, NODE_KEYFRAMES))
                        return true;
            return nonEmpty(rootNode, NODE_MARKERS) || nonEmpty(rootNode, NODE_FROZEN_SPANS);
        }

        // the same of the demo's keys as they are
        bool HasKeys()
        {
            for (const auto& [property, keys] : KeyframeManager::Get().GetKeyframes())
                if (!keys.empty())
                    return true;
            // (the cameras the campath property doesn't hold: it holds the edited one's)
            for (int i = 0; i < KeyframeManager::Get().GetCameraCount(); ++i)
                if (!KeyframeManager::Get().GetCameraNodes(i).empty())
                    return true;
            return !Markers::GetAll().empty() || !Components::Playback::GetFrozenSpans()->empty();
        }

        void PutInFilm(const std::filesystem::path& film, nlohmann::json rootNode)
        {
            rootNode[NODE_BY] = DemoFile::GetSelf();
            DemoFile::Write(film, DemoSceneLogic::KEYFRAMES,
                            HasKeys(rootNode)
                                ? rootNode.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace)
                                : std::string());
        }

        // The demo's keys once its file is known: those it carries where this PC has no keys file of its own for the
        // demo, or one without any (unless this PC put them there itself), or where another PC put them there and this
        // one hasn't read them before (a later campath of theirs, as a demo shared again is: this PC's kept aside);
        // else this PC's, put in the file then, as keys from before they went in demos' files only go in as they
        // change
        void ReadWithFilm(const std::filesystem::path& path, const std::filesystem::path& film)
        {
            filmLookedAt = film;
            auto local = ParseFile(path);
            std::optional<nlohmann::json> carried;
            DemoSceneLogic::Carried whose;
            if (const auto json = DemoFile::Read(film, DemoSceneLogic::KEYFRAMES))
            {
                try
                {
                    carried = nlohmann::json::parse(*json);
                    if (!carried->is_object())
                        throw std::runtime_error("they aren't keys");
                    whose = {.content = HasKeys(*carried),
                             .by = carried->value(NODE_BY, std::string()),
                             .hash = DemoSceneLogic::Hash(*json)};
                }
                catch (const std::exception& e)
                {
                    LOG_ERROR("The keys {} carries don't read: {}", film.filename().string(), e.what());
                    carried.reset();
                }
            }
            const DemoSceneLogic::Own own{
                .exists = local.has_value(),
                .content = local && HasKeys(*local),
                .carriedRead = local ? local->value(NODE_CARRIED_READ, std::string()) : std::string()};

            if (carried && DemoSceneLogic::ReadsCarried(own, whose, DemoFile::GetSelf()))
            {
                if (own.content)
                {
                    // (as the next change writes the file's over them)
                    auto kept = path;
                    kept += ".replaced";
                    std::error_code error;
                    std::filesystem::copy_file(path, kept, std::filesystem::copy_options::overwrite_existing, error);
                    LOG_INFO("{} carries keys another PC put in it since this one read them, so those are read in "
                             "place of this PC's (kept as {})",
                             film.filename().string(), kept.string());
                }
                else
                    LOG_INFO("The keys {} carries (its camera path among them): read, as whoever shared it made them",
                             film.filename().string());
                ReadRoot(std::move(*carried), false);
                carriedRead = whose.hash;

                // (said, with what plays its campath)
                auto& manager = KeyframeManager::Get();
                const auto nodes =
                    manager.GetKeyframes(manager.GetProperty(Types::KeyframeablePropertyType::CampathCamera)).size();
                if (nodes > 0)
                    UI::Toasts::Show(std::format("This demo carries a campath of {} nodes", nodes), "Play",
                                     [] { UI::Commands::Run("campath.play"); });
                else
                    UI::Toasts::Show("This demo carries the keys of whoever shared it");
                return;
            }

            if (local)
            {
                LOG_INFO("Reading last sessions keyframes for this demo...");
                carriedRead = own.carriedRead;
                // (this PC's as its file has them; and with none, any it put in the demo's file before taken out)
                if (DemoFile::IsKeeping() && (own.content || (whose.content && whose.by == DemoFile::GetSelf())))
                    PutInFilm(film, *local);
                ReadRoot(std::move(*local), true);
            }
        }
    }  // namespace

    void KeyframeSerializer::WriteRecent()
    {
        auto rootNode = ToJson();
        // whose they are, and the last keys of another PC's read for the demo
        rootNode[NODE_BY] = DemoFile::GetSelf();
        if (!carriedRead.empty())
            rootNode[NODE_CARRIED_READ] = carriedRead;
        WriteTo(GetRecentKeyframesFile(), rootNode);
        // and inside the demo's file, once what it carries was looked at (without keys, none there)
        if (const auto film = DemoFile::GetFilm(); !film.empty() && film == filmLookedAt && DemoFile::IsKeeping())
            PutInFilm(film, std::move(rootNode));
    }

    // when the keyframes last changed without being saved since
    std::mutex recentMutex;
    std::optional<std::chrono::steady_clock::time_point> recentChangedAt;

    void KeyframeSerializer::WriteRecentSoon()
    {
        std::lock_guard lock(recentMutex);
        recentChangedAt = std::chrono::steady_clock::now();
    }

    void KeyframeSerializer::WriteRecentIfChanged(bool now)
    {
        // the effects changed since they were last written or read (looked at each second): saved as keys are
        if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
        {
            static auto lookedAt = std::chrono::steady_clock::now();
            if (now || std::chrono::steady_clock::now() - lookedAt >= std::chrono::seconds(1))
            {
                lookedAt = std::chrono::steady_clock::now();
                const auto effects = ProjectEffects::Write().dump();
                bool changed = false;
                {
                    std::lock_guard lock(effectsMutex);
                    if (lastEffects.empty())
                        lastEffects = effects;  // (what a demo starts with isn't a change)
                    else
                        changed = effects != lastEffects;
                }
                if (changed)
                    WriteRecentSoon();
            }
        }
        {
            std::lock_guard lock(recentMutex);
            if (!recentChangedAt ||
                (!now && std::chrono::steady_clock::now() - *recentChangedAt < std::chrono::milliseconds(500)))
                return;
            recentChangedAt.reset();
        }
        // (the demo's name says where they go)
        if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
            WriteRecent();
    }

    void KeyframeSerializer::ReadRecent()
    {
        {
            std::lock_guard lock(effectsMutex);
            lastEffects.clear();
        }
        filmLookedAt.clear();
        carriedRead.clear();
        const auto path = GetRecentKeyframesFile();
        // (with those the demo's file carries, once it's known: see LookAtFilm)
        if (const auto film = DemoFile::GetFilm(); !film.empty())
        {
            readWithoutFilm = false;
            ReadWithFilm(path, film);
            return;
        }
        readWithoutFilm = true;
        if (auto rootNode = ParseFile(path))
        {
            LOG_INFO("Reading last sessions keyframes for this demo...");
            carriedRead = rootNode->value(NODE_CARRIED_READ, std::string());
            ReadRoot(std::move(*rootNode), true);
        }
    }

    bool KeyframeSerializer::LookAtFilm()
    {
        // (a demo stopped: the next is read as it's told of, as a film plays some frames before)
        if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
            readWithoutFilm = false;
        if (!readWithoutFilm)
            return false;
        const auto film = DemoFile::GetFilm();
        if (film.empty())
            return false;
        readWithoutFilm = false;
        // keys made meanwhile go in it
        if (HasKeys())
        {
            filmLookedAt = film;
            WriteRecent();
            return false;
        }
        // (else its own file too, as the demo's name is its file's now)
        ReadWithFilm(GetRecentKeyframesFile(), film);
        return true;
    }
}