#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "Types/Particles.hpp"

namespace IWXMVM::Components::GoreLogic
{
    // Campaign gore: the game's multiplayer blood is thin (a puff and a few specks), so where the game plays a blood
    // effect (a bullet's flesh hit, a fatal wound's exit, a head shot) the mod puts a burst of its own particles: a
    // spray of droplets that fall, a red mist and, for a death, heavier gobs, thrown the way the game's effect points.
    // The game's own blood stays beside them or is left out. A burst is a few emitters (Layer) started at a tick; what
    // each one draws is worked out from the film's time alone (like every emitter), so a rewind and a capture see the
    // same blood.

    struct Settings
    {
        bool enabled = false;
        // the game's own blood plays too (off: the burst is the only blood)
        bool keepGameBlood = false;
        // how much of it (the number of droplets) and how big (times the droplets', mist's and gobs' sizes)
        float amount = 1.0f;
        float size = 1.0f;

        bool operator==(const Settings&) const = default;
    };
    inline constexpr float MIN_AMOUNT = 0.1f;
    inline constexpr float MAX_AMOUNT = 4.0f;
    inline constexpr float MIN_SIZE = 0.3f;
    inline constexpr float MAX_SIZE = 3.0f;

    // Keeps a setting's numbers in their ranges
    Settings Normalized(Settings settings);
    // The settings in use: set by the editor's Preferences (or a film's settings), read by the game's thread each
    // time a blood effect plays. Any thread.
    Settings Get();
    void Set(const Settings& settings);
    // Whether it is on, without taking the lock (asked for every effect the game spawns). Any thread.
    bool IsEnabled();

    // What a blood effect does to the body: a wound that stays (a bullet's hit), a death's (the fatal exit, a knife),
    // or a head's
    enum class Kind : std::uint8_t
    {
        Hit,
        Fatal,
        Head,
    };
    // Which kind of burst a game effect asks for by its name ("impacts/fx_flesh_hit_head_fatal"), none for an effect
    // that isn't blood (and a "noblood" one, which the game made for none)
    std::optional<Kind> Classify(std::string_view effect);

    // One emitter of a burst, as the scene's emitters are (its colour, how bright, how big its place is and how widely
    // it spreads are what a light's are), played for emitSeconds from the burst's start
    struct Layer
    {
        Types::ParticleEmitter emitter;
        glm::vec3 color{0.5f, 0.02f, 0.02f};  // gamma, 0 to 1
        float brightness = 1.0f;
        float radius = 1.0f;   // units: how big the place they start from is
        float spread = 40.0f;  // degrees across
        double emitSeconds = 0.1;
        // how long its last particle lives: from the start of the burst, the burst is over after this
        double ends = 1.0;
    };
    // The emitters of a burst of a kind, for a setting's amount and size; seed makes one burst's droplets differ from
    // the next's. At most MAX_LAYERS.
    inline constexpr std::size_t MAX_LAYERS = 4;
    std::vector<Layer> MakeLayers(Kind kind, const Settings& settings, std::uint32_t seed);

    // A burst the game's blood asked for: where, the way it points (unit), and the actor's tick it began
    struct Burst
    {
        glm::vec3 origin{0.0f};
        glm::vec3 direction{0.0f, 0.0f, 1.0f};
        Kind kind = Kind::Hit;
        std::uint32_t tick = 0;
        std::uint32_t seed = 1;
        float scale = 1.0f;  // the effect's own size (an actor's Hit event's Size), times the setting's
    };
    // The most bursts kept (the oldest go first), and how long one is drawn at the most (ms)
    inline constexpr std::size_t MAX_BURSTS = 24;
    inline constexpr std::uint32_t BURST_LIFE_MS = 4000;

    // The way a game effect's axes point, turned up a little (blood is thrown and then falls): the effect fires along
    // its first axis (axis[0]); a way that isn't a direction gives straight up
    glm::vec3 GetDirection(const float (&axis)[3][3]);

    // The bursts kept, shared between the game's thread (which adds them as the game plays its effects) and the one
    // that draws. Any thread.
    void Add(glm::vec3 origin, glm::vec3 direction, Kind kind, std::uint32_t tick, float scale = 1.0f);
    // Those still alive at a tick, oldest first. Those that began after it are forgotten (the film went back) and
    // those over are dropped.
    std::vector<Burst> GetActive(std::uint32_t tick);
    void Clear();
}  // namespace IWXMVM::Components::GoreLogic
