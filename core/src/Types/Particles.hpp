#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace IWXMVM::Types
{
    // Where the particles of an emitter start from, around its place (its Radius is how big that is)
    enum class ParticleShape
    {
        Point,
        Sphere,  // anywhere in a ball
        Disc,    // on a flat disc across its aim
        Line,    // along a line across its aim
    };

    // What each particle looks like
    enum class ParticleSprite
    {
        Soft,   // a soft round dot
        Spark,  // a bright core in a halo
        Smoke,  // a cloud, its edge broken up by noise
        Glint,  // a four pointed star
        Image,    // a picture of the user's own (ParticleEmitter::image)
        Drawing,  // one drawn by hand (ParticleEmitter::drawing)
    };

    // The drawing is a square of this many cells each way, each cell how much of the sprite is there (0 to 255)
    inline constexpr int PARTICLE_DRAWING_SIZE = 64;

    // How they are laid over the picture: added to it (glowing things), or over it (smoke and dust)
    enum class ParticleBlend
    {
        Glow,
        Normal,
    };

    // The particles an emitter puts out (Types::ActorLight::particles). Its colour (the one the particle starts as),
    // intensity (how bright), radius (how big where they start) and cone (how widely they spread) are the light's own,
    // so they have keys as a light's do; its aim is the light's pitch and the actor's yaw (pitch -90: straight up).
    // Every particle is worked out from the film's time alone (no state is kept), so a rewind, a scrub and a capture
    // see what a playthrough did.
    struct ParticleEmitter
    {
        ParticleShape shape = ParticleShape::Point;
        bool allDirections = false;  // out every way: the spread is ignored
        float rate = 40.0f;          // a second
        float lifetime = 2.0f;       // seconds
        float lifetimeVariation = 0.3f;  // 0 to 1: how far one's life may differ
        float speed = 150.0f;            // units a second at the start
        float speedVariation = 0.4f;
        float size = 2.5f;           // units across at the start
        float sizeVariation = 0.4f;
        float sizeEnd = 0.3f;        // times its size, at the end of its life

        // forces: gravity pulls down (negative: up, as smoke rises), drag slows them to the wind's speed, turbulence
        // is how far (units) they wander on their way, over a scale of that many units
        float gravity = 250.0f;
        float drag = 0.6f;
        glm::vec3 wind{0.0f};
        float turbulence = 0.0f;
        float turbulenceScale = 200.0f;

        // the look
        ParticleSprite sprite = ParticleSprite::Spark;
        ParticleBlend blend = ParticleBlend::Glow;
        glm::vec3 endColor{1.0f, 0.25f, 0.05f};  // gamma, 0 to 1: what the colour has become at the end of its life
        float opacity = 1.0f;
        float fadeIn = 0.05f;   // the share of its life it takes to appear
        float fadeOut = 0.5f;   // and to go
        float stretch = 0.0f;   // seconds of its motion drawn behind it, as a streak
        float twinkle = 0.0f;   // 0 to 1: how much each flickers
        float softness = 12.0f; // units: how far from a surface it is before it is all there (soft against what it meets)

        // a picture or a drawing as the sprite: the file's path, whether its black is clear (a picture on black with
        // no see-through parts), whether it keeps its own colours (else it is a shape in the particle's colour), and
        // how fast each turns (turns a second, each at its own angle; 0: upright)
        std::string image;
        bool imageBlackIsClear = false;
        bool imageColors = true;
        float spin = 0.0f;
        // the drawing, row by row from the top; empty until one is drawn
        std::vector<std::uint8_t> drawing;

        // a trail: a ribbon behind each, of this many pieces over this many seconds
        int trailSegments = 0;
        float trailLength = 0.4f;
        float trailFade = 1.0f;   // 0: the whole length stays, 1: it fades to nothing at the end
        float trailWidth = 0.7f;  // times the particle's own width

        // the map: a floor they bounce off, found by looking straight down from the emitter (or this far below it when
        // that finds nothing, or Fixed floor is on)
        bool bounce = false;
        float bounciness = 0.5f;
        float friction = 0.3f;
        bool fixedFloor = false;
        float floorDrop = 8.0f;

        std::uint32_t seed = 1;

        bool operator==(const ParticleEmitter&) const = default;
    };

    inline constexpr int MAX_PARTICLE_TRAIL_SEGMENTS = 16;
}  // namespace IWXMVM::Types
