// Compiled by run_prop_tests.py with the production function bodies and upstream keyframe types.
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace glm {
    struct vec3 {
        float x{}, y{}, z{};
        vec3() = default;
        explicit vec3(float v) : x(v), y(v), z(v) {}
        vec3(float a, float b, float c) : x(a), y(b), z(c) {}
        vec3& operator+=(vec3 b) { x += b.x; y += b.y; z += b.z; return *this; }
        vec3 operator*(float s) const { return {x*s, y*s, z*s}; }
    };
    float radians(float degrees) { return degrees * 0.01745329251994329577f; }
}
#include "Keyframe.hpp"
using namespace IWXMVM;
bool Near(glm::vec3 a, glm::vec3 b) {
    return std::abs(a.x-b.x)<0.001f && std::abs(a.y-b.y)<0.001f && std::abs(a.z-b.z)<0.001f;
}
namespace IWXMVM::Components::PropLogic {
    enum class Channel {Position, Turn};
    #include "copy_key.inc"
}
using namespace IWXMVM::Components;
#define CHECK assert
#define TEST(label) void TestCopiedKeys()
#include "test_key.inc"

namespace IWXMVM::Types {
    enum class ActorMovement {Idle, Path};
    struct Prop { unsigned id; std::string model; float pitch, roll, scale; unsigned start, end; };
    struct Actor {
        unsigned id; std::string name; std::optional<Prop> placedProp; glm::vec3 position; float yaw;
        ActorMovement movement{}; std::vector<int> path{};
    };
}
namespace IWXMVM::Components::Playback { unsigned GetTimelineTick() {return 120;} }
namespace IWXMVM::Components::Props {
    // The game-facing boundary supplies an animated pose distinctly different from the base transform.
    Types::Actor WithKeyedPlacementNow(Types::Actor actor, unsigned tick) {
        assert(tick == 120 && actor.placedProp);
        actor.position = {31,42,53}; actor.yaw = 90; actor.placedProp->pitch = 23; actor.placedProp->roll = -5;
        return actor;
    }
}
namespace IWXMVM::Components::Actors {
    Types::Actor source{5, "Chair 1", Types::Prop{11,"chair",0,0,2.25f,40,820}, {0,0,0}, 0};
    std::optional<Types::Actor> added;
    glm::vec3 shift;
    unsigned selected = 0;
    std::optional<Types::Actor> GetActor(unsigned id) {return id == source.id ? std::optional{source} : std::nullopt;}
    std::string MakeName(const std::string& name) { assert(name == source.name); return "Chair 2"; }
    unsigned Add(Types::Actor actor) {
        assert(actor.placedProp && actor.placedProp->id == 0);
        actor.id = 6; actor.placedProp->id = 12; added = std::move(actor); return 6;
    }
    unsigned DuplicateAtOffset(unsigned id, glm::vec3 offset) { assert(id == source.id); shift = offset; return 8; }
    void Select(unsigned id) { selected = id; }
    // Ordinary path actors use existing game-facing methods outside the prop feature.
    struct Timing { std::optional<unsigned> arrival; };
    Timing GetPathTiming(const Types::Actor&) { throw std::logic_error("unexpected actor path"); }
    Types::Actor MakeBeside(Types::Actor, float) { throw std::logic_error("unexpected actor path"); }
    void FitOnlyWalk(Types::Actor&) {}
    void ArriveAt(Types::Actor&, unsigned) {}
    void Update(const Types::Actor&, bool) {}
}
namespace IWXMVM::UI::ActorActions {
    constexpr float BESIDE = 48.0f;
    #include "pose.inc"
    #include "beside.inc"
}
int main() {
    TestCopiedKeys();
    using namespace IWXMVM::UI::ActorActions;
    DuplicatePropPose(0);
    assert(!Actors::added && Actors::selected == 0);
    DuplicatePropPose(Actors::source.id);
    const auto& pose = Actors::added.value();
    assert(Actors::selected == pose.id && pose.id != Actors::source.id && pose.name == "Chair 2");
    assert(pose.placedProp->id != Actors::source.placedProp->id && pose.placedProp->model == "chair");
    assert(Near(pose.position,{31,42,53}) && pose.yaw == 90 && pose.placedProp->pitch == 23 && pose.placedProp->roll == -5);
    assert(pose.placedProp->scale == 2.25f && pose.placedProp->start == 40 && pose.placedProp->end == 820);
    assert(Near(Actors::source.position,{0,0,0}) && Actors::source.yaw == 0 && Actors::source.placedProp->id == 11);
    DuplicateBeside(Actors::source.id, true);
    assert(Actors::selected == 8 && Near(Actors::shift,{-48,0,0}));
    DuplicateBeside(Actors::source.id, false);
    assert(Actors::selected == 8 && Near(Actors::shift,{48,0,0}));
    Actors::source.placedProp.reset();
    Actors::selected = 0;
    DuplicatePropPose(Actors::source.id);
    assert(Actors::selected == 0);
}
