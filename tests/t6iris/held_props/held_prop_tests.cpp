#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>
#include <glm/ext.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <nlohmann/json.hpp>
#include "Types/Actor.hpp"
#include "Utilities/GLMExtensions.hpp"
#include <imgui.h>

namespace IWXMVM::MathUtils
{
constexpr int PITCH = 0, YAW = 1, ROLL = 2;
#include "math.inc"
}

namespace IWXMVM::Components::LightLogic { void Normalize(Types::ActorLight&) {} }
namespace IWXMVM::ActorLogic
{
void FitStretches(Types::Actor&) {}
constexpr float MIN_PROP_SCALE = 0.01f, MAX_PROP_SCALE = 100.0f;
constexpr std::uint32_t PROP_LENGTH = 1000;
#include "scene.inc"
}

namespace IWXMVM::Components::Props
{
#include "pose.inc"
;
std::mutex heldMutex;
std::vector<HeldPose> heldPoses;
#include "samples.inc"
std::shared_ptr<const std::set<std::uint32_t>> GetKeyed() { return std::make_shared<std::set<std::uint32_t>>(); }
}

namespace IWXMVM::Components::PropLogic
{
std::uint32_t MakeId(const std::vector<Types::Actor>&, const std::set<std::uint32_t>&) { return 7; }
}

namespace IWXMVM::Components::Actors
{
std::mutex mutex;
std::atomic<std::uint32_t> generation = 1;
std::uint32_t nextId = 50;
std::vector<Types::Actor> actors, undoScene;
std::optional<std::uint32_t> selected;
int recorded = 0;
std::string UniqueName(const std::string& base) { return base + " 1"; }
void Record(const std::string&) { ++recorded; undoScene = actors; }
void Changed() { ++generation; }
std::uint32_t GetGeneration() { return generation; }
void Select(std::optional<std::uint32_t> id) { selected = id; }
#include "release.inc"
}

namespace IWXMVM::T6::Props
{
enum class Drawing { Game, Prop };
Drawing drawing = Drawing::Game;
struct Drawn { bool drawn = true; };
std::map<std::uint64_t, Drawn> drawnModels;
std::optional<std::uint32_t> sceneGeneration = 1;
glm::vec3 origin{20, 40, 60}, boneAngles{0, 90, 0}, lastPosition{}, lastAngles{};
bool haveTag = true;
int draws = 0;
bool GetTag(const Drawn&, const char*, float (&axes)[3][3], float (&point)[3])
{
    if (!haveTag) return false;
    const auto rotation = MathUtils::AnglesToAxis(boneAngles);
    for (int c = 0; c < 3; ++c)
    {
        point[c] = origin[c];
        for (int r = 0; r < 3; ++r) axes[c][r] = rotation[c][r];
    }
    return true;
}
void Draw(std::uint64_t key, const std::vector<std::string>& models, glm::vec3 p, glm::vec3 a, float scale)
{
    assert(models.size() == 1 && models.front() == "p_radio" && scale == 1.0f && drawing == Drawing::Prop);
    lastPosition = p; lastAngles = a;
    drawnModels[key].drawn = true;
    ++draws;
}
#include "draw.inc"
}

namespace IWXMVM::Components::Playback
{
bool paused = true;
std::uint32_t actorTick = 20, timelineTick = 220;
std::uint32_t GetActorTick() { return actorTick; }
std::uint32_t GetTimelineTick() { return timelineTick; }
std::uint32_t ActorToTimelineTick(std::uint32_t t) { return t + 200; }
std::uint32_t TimelineToActorTick(std::uint32_t t) { return t - 200; }
std::uint32_t GetTimelineEnd() { return 400; }
bool IsPaused() { return paused; }
}
namespace IWXMVM::Components
{
struct CaptureManager
{
    bool capturing = false;
    static CaptureManager& Get() { static CaptureManager c; return c; }
    bool IsCapturing() const { return capturing; }
    bool IsRestarting() const { return false; }
};
}
namespace ImGui
{
std::string click;
std::vector<bool> disabled;
void BeginDisabled(bool value) { disabled.push_back(value || (!disabled.empty() && disabled.back())); }
void EndDisabled() { disabled.pop_back(); }
void SameLine(float, float) {}
bool SmallButton(const char* label) { return (disabled.empty() || !disabled.back()) && click == label; }
bool Button(const char* label, const ImVec2&) { return SmallButton(label); }
void TextDisabled(const char*, ...) {}
void SetItemTooltip(const char*, ...) {}
}
namespace IWXMVM::UI
{
void Label(const char*) {}
namespace Toasts { std::string FormatTime(std::uint32_t t) { return std::to_string(t); } }
#include "inspector.inc"
}

using namespace IWXMVM;
using namespace IWXMVM::Components;
namespace Render = T6::Props;
bool near(glm::vec3 a, glm::vec3 b) { return glm::length(a-b) < 0.002f; }

int main()
{
    Types::Actor actor;
    actor.id = 4;
    const auto legacy = nlohmann::json::parse(R"([{"model":"p_radio","tag":"j_wrist_ri","offset":[4,0,0],"angles":[0,15,0]}])");
    actor.props = ActorLogic::PropsFromJson(legacy);
    assert(actor.props.size() == 1 && actor.props[0].IsHeldAt(0) && actor.props[0].IsHeldAt(UINT32_MAX));
    assert(ActorLogic::PropsToJson(actor.props) == legacy);
    ImGui::click = "Start here";
    Playback::actorTick = 10;
    UI::DrawHeldPropTiming(actor, 0);
    ImGui::click = "End here";
    Playback::actorTick = 80;
    UI::DrawHeldPropTiming(actor, 0);
    const auto encoded = ActorLogic::PropsToJson(actor.props);
    assert(ActorLogic::PropsFromJson(nlohmann::json::parse(encoded.dump())) == actor.props);
    assert(actor.props.front().showAt == 10 && actor.props.front().hideAt == 80);
    auto invalid = legacy;
    invalid[0]["hideAt"] = -1;
    invalid[0]["showAt"] = 5000000000ULL;
    assert(ActorLogic::PropsFromJson(invalid) == ActorLogic::PropsFromJson(legacy));

    std::vector<Props::HeldPose> poses;
    const Render::Drawn owner;
    auto drawAt = [&](std::uint32_t tick) {
        poses.clear();
        Render::DrawHeldProps(actor, owner, tick, tick+200, true, poses);
        Props::PublishHeldPoses(poses);
    };
    for (auto t : {5u, 10u, 20u, 79u, 80u, 15u, 8u, 20u})
    {
        const auto before = Render::draws;
        drawAt(t);
        const auto active = 10 <= t && t < 80;
        assert(Render::draws == before + active && poses.size() == static_cast<unsigned>(active));
        assert(Render::drawing == Render::Drawing::Game);
    }
    assert(near(Render::lastPosition, {20,44,60}));
    assert(near(Render::lastAngles, {0,105,0}));
    assert(Render::HeldModelKey(65535,0) != Render::HeldModelKey(65534,0));
    assert(Render::HeldModelKey(12,1) != Render::HeldModelKey(12,0));
    assert(Render::HeldModelKey(1,0) > UINT32_MAX);
    // A tilted bone and a rotated model compose as rotations even at gimbal lock.
    for (auto bone : {glm::vec3(40,70,-25), glm::vec3(90,12,0), glm::vec3(-90,50,18)})
    {
        Render::boneAngles = bone;
        const auto axis = MathUtils::AnglesToAxis(bone);
        actor.props[0].angles = {4,5,6};
        drawAt(20);
        const auto expect = axis * MathUtils::AnglesToAxis(actor.props[0].angles);
        const auto got = MathUtils::AnglesToAxis(Render::lastAngles);
        for (int i=0; i<3; ++i) assert(near(expect[i],got[i]));
        assert(near(Render::lastPosition, Render::origin + axis * actor.props[0].offset));
    }
    Render::haveTag = false;
    drawAt(20);
    assert(poses.empty());
    Render::haveTag = true;
    actor.props[0].model = "~meta";
    drawAt(20);
    assert(poses.empty());
    actor.props[0].model = "p_radio";
    drawAt(20);
    const auto pose = poses.front();
    assert(!Props::GetHeldPose(actor.id,1,1,20,220));
    assert(!Props::GetHeldPose(actor.id,0,2,20,220));
    assert(!Props::GetHeldPose(actor.id,0,1,19,220));
    assert(!Props::GetHeldPose(actor.id,0,1,20,221));
    Actors::actors = {actor};
    auto modified = actor;
    modified.props[0].tag = "j_head";
    assert(!Actors::ReleaseHeldProp(modified, pose, 199));
    Playback::actorTick = 20;
    ImGui::click = "Release into scene here";
    Playback::paused = false;
    UI::DrawHeldPropTiming(actor,0);
    assert(Actors::recorded == 0);
    Playback::paused = true;
    CaptureManager::Get().capturing = true;
    UI::DrawHeldPropTiming(actor,0);
    assert(Actors::recorded == 0);
    CaptureManager::Get().capturing = false;
    UI::DrawHeldPropTiming(actor,0);
    assert(Actors::recorded == 1 && Actors::actors.size() == 2 && Actors::selected == 50);
    const auto& held = Actors::actors[0].props[0];
    const auto& release = Actors::actors[1];
    assert(held.IsHeldAt(19) && !held.IsHeldAt(20) && release.placedProp->start == 20 && release.placedProp->end == 80);
    assert(release.placedProp->id == 7 && release.placedProp->model == "p_radio");
    assert(near(release.position,pose.position));
    assert(near({release.placedProp->pitch,release.yaw,release.placedProp->roll},pose.angles));
    auto reopened = release;
    ActorLogic::Normalize(reopened);
    assert(reopened.placedProp->end == 80);
    reopened.placedProp->end = 0;
    ActorLogic::Normalize(reopened);
    assert(reopened.placedProp->end == reopened.placedProp->start + 100);
    assert(Actors::undoScene.size() == 1 && Actors::undoScene[0].props[0].IsHeldAt(20));
    assert(!Actors::ReleaseHeldProp(actor,pose,199));
    assert(Actors::recorded == 1);
    Types::Actor receiver;
    receiver.name = "Second actor";
    receiver.id = 15;
    actor.props[0].hideAt = 80;
    Actors::actors = {actor, receiver};
    assert(!Actors::HandOffProp(actor, actor, 0, 40, true));
    assert(!Actors::HandOffProp(actor, receiver, 0, 80, true));
    assert(Actors::HandOffProp(actor, receiver, 0, 40, true));
    assert(Actors::undoScene[0] == actor && Actors::undoScene[1] == receiver);
    const auto& received = Actors::actors[1].props[0];
    assert(received.tag == "tag_weapon_right" && received.model == "p_radio");
    for (auto t : {40u, 39u, 79u, 80u, 40u})
    {
        assert(received.IsHeldAt(t) == (40 <= t && t < 80));
        assert(Actors::actors[0].props[0].IsHeldAt(t) == (10 <= t && t < 40));
    }
    assert(!Actors::HandOffProp(actor, receiver, 0, 40, true));
    std::puts("Direct handoff, reverse seek, original end time and undo snapshot passed.");
    std::puts("Held prop serialization, timed drawing, world pose, native inspector and one-step release passed.");
}
