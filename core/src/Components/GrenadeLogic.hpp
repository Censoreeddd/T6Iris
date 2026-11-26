#pragma once
#include "Types/Actor.hpp"
#include "Components/DropLogic.hpp"

namespace IWXMVM::Components::GrenadeLogic
{
    // An actor's Grenade event (Black Ops 2): a grenade in its hand from the event's tick, on the bone the game has for
    // it (tag_inhand), thrown after the event's hold the way the actor faces, flying and bouncing off the map until
    // its fuse is out, when it bursts. All of it comes from the event and where the hand is as it lets go, so a rewind
    // gets it again; the game is only asked what is in the way. No game state.

    struct Kind
    {
        std::string_view key;     // as events have it
        std::string_view name;
        std::string_view held;    // its model in the hand
        std::string_view flying;  // and in the air
        std::string_view burst;   // the effect it goes off with
        std::string_view sound;   // and its sound, if any
        bool sticks = false;      // stays on what it first hits (Semtex, C4)
        // how it lies once it's still: on its side (a grenade), flat on what it's on (C4), or standing on it, facing the
        // way it was thrown (a claymore)
        enum class Rest : std::uint8_t { Lies, Flat, Stands } rest = Rest::Lies;
        bool placed = false;      // not thrown: put on the ground in front of the actor (a claymore)
    };
    std::span<const Kind> GetKinds();
    // the kind an event has (the first, the frag, for one unknown)
    const Kind& Find(std::string_view key);

    inline constexpr float GRAVITY = 800.0f;        // the game's, units a second squared
    inline constexpr std::uint32_t STEP = 10;       // ms between the flight's points
    inline constexpr std::uint32_t BURST_LIFE = 6000;  // ms its burst goes on being seen for

    // Where it is from when it's let go: a point each STEP until the fuse is out (or it lies still, the last point
    // from then on)
    struct Flight
    {
        std::vector<glm::vec3> points;
        // how far it has turned by each point, degrees: tumbling in the air, rolling as fast as it goes on the ground
        std::vector<float> turned;
        // the first point it's still at (none: it moves to the end), and what it lies on there (out of it)
        std::optional<std::size_t> stillAt;
        glm::vec3 restNormal{0.0f, 0.0f, 1.0f};
        glm::vec3 At(std::uint32_t ms) const;
        float Turned(std::uint32_t ms) const;
        // how much of the way it has settled to lying still, 0 to 1, over its last moments of moving
        float Settled(std::uint32_t ms) const;
        glm::vec3 End() const;
        // whether it's still moving then (it tumbles while it does)
        bool Moves(std::uint32_t ms) const;
    };
    // thrown from a point at a velocity (units a second): falling, bouncing off what the trace meets (less each time,
    // sliding to a stop on the ground), for as long as the fuse (ms)
    Flight Simulate(glm::vec3 from, glm::vec3 velocity, const DropLogic::Trace& trace, std::uint32_t fuse, bool sticks);
    // the velocity of a throw the way the actor faces (yaw, degrees), so many degrees up
    glm::vec3 GetThrow(float yaw, float pitch, float speed);
}  // namespace IWXMVM::Components::GrenadeLogic
