#pragma once
#include "StdInclude.hpp"
#include "Types/ScreenTrack.hpp"

// A lens flare of the editor's (Features_LensFlare): drawn over the game's frame from a light, the sun (the game says
// where it is on the picture each frame), a spot of the map picked on the picture or the brightest lights found, made of a glow, rays (a starburst), an
// anamorphic streak, ghosts along the line through the picture's centre and a halo, each its own size, amount and
// colour. Intensity is keyed on the timeline. Hidden behind what's in front of the sun (the depth
// buffer).
namespace IWXMVM::Components::LensFlare
{
    enum class Source
    {
        Sun,
        Tracked,  // a spot of the map picked on the picture (Types::ScreenTrack's point)
        Auto,     // the brightest lights of each frame, found on the picture (as many as autoLights)
    };

    enum class GhostShape
    {
        Round,
        Hexagon,
        Octagon,
    };

    struct Settings
    {
        bool enabled = false;
        Source source = Source::Sun;
        Types::ScreenTrack track;
        // Auto: how many lights at most, how bright a light is (0 to 1), how far apart two are (the picture's height)
        std::int32_t autoLights = 3;
        float autoThreshold = 0.85f;
        float autoSeparation = 0.12f;
        float intensity = 1.0f;
        glm::vec3 color{1.0f, 0.85f, 0.65f};

        float glow = 0.6f;       // amount
        float glowSize = 0.12f;  // as a part of the picture's height

        std::int32_t rays = 8;  // 0 none
        float rayAmount = 0.6f;
        float rayLength = 0.35f;
        float rayRotation = 0.0f;  // degrees
        float raySharpness = 0.6f;  // 0 to 1: thin

        float streak = 0.0f;  // the anamorphic streak, across
        float streakLength = 0.6f;
        glm::vec3 streakColor{0.45f, 0.65f, 1.0f};

        std::int32_t ghosts = 6;  // 0 none
        float ghostAmount = 0.35f;
        float ghostSize = 0.06f;
        float ghostSpacing = 0.3f;
        GhostShape ghostShape = GhostShape::Hexagon;
        float ghostRainbow = 0.5f;  // 0 the flare's colour, 1 each its own hue

        float ghostRing = 0.0f;  // 0 a ghost filled, 1 only its rim (a ring)

        // arcs: crescents of big rings beyond the picture's centre (as an old lens's)
        std::int32_t arcs = 0;
        float arcAmount = 0.4f;
        float arcSize = 0.35f;

        float rayRainbow = 0.0f;  // 0 to 1: each ray its own hue

        // the whole flare turned about its light (degrees), and turning on as the film plays (degrees a second)
        float rotation = 0.0f;
        float spin = 0.0f;
        // a flicker: how much (0 to 1) and how fast (Hz), by the film's time (each auto light its own)
        float flicker = 0.0f;
        float flickerSpeed = 8.0f;

        float halo = 0.0f;
        float haloRadius = 0.35f;
        float haloCenter = 0.5f;  // where its centre is: 0 the light, 1 the picture's centre
        float haloRainbow = 0.7f;

        bool hideBehind = true;  // hidden behind what's in front of the light (the sun)

        // by the light's distance (the depth buffer; the sun and the sky far): lights beyond maxDistance fade out (0:
        // none do), and farther lights' flares are smaller as much as sizeByDistance says (0 to 1)
        float maxDistance = 0.0f;
        float sizeByDistance = 0.0f;
        // drawn before the depth of field, so it blurs the flare as it does what's around the light
        bool blurredByDepthOfField = false;

        // A flare loaded from an Optical Flares preset (.ofp): its lens objects, each ObjectFloats numbers as the
        // shader reads them (see OpticalFlaresPreset.hpp). While there are any, they are the flare (the glow, rays,
        // streak, ghosts, arcs and halo above are not drawn); `color` is the colour of the objects that use the
        // flare's.
        std::vector<float> objects;
        std::string objectsName;
        // The preset's colours, changed: 0 as the preset has them, 1 turned about the colour wheel by hueShift
        // (degrees), 2 tinted (multiplied by recolor), 3 all one colour (recolor, at each part's brightness)
        std::int32_t recolorMode = 0;
        float hueShift = 0.0f;
        glm::vec3 recolor{1.0f, 0.35f, 0.2f};
    };
    constexpr std::size_t ObjectFloats = 24;
    constexpr std::size_t MaxObjects = 384;
    Settings GetSettings();
    void SetSettings(const Settings& settings);
    // the settings of a look ("Anamorphic", ...), keeping whether it's on, its source and what it follows
    std::span<const char* const> GetPresetNames();
    Settings ApplyPreset(Settings settings, std::size_t preset);

    // From the game, each frame as it writes the view: where the sun is on the picture (0 to 1 across and down), none
    // while it's behind the camera; and the depth buffer's view (for what's in front of the sun)
    void SetSunPosition(std::optional<glm::vec2> position);
    void SetDepthBuffer(ID3D11ShaderResourceView* const* depth, float zNear);
    // the depth buffer's view and the near plane, for a pick's depth (D3D11::RequestDepthAt)
    std::pair<ID3D11ShaderResourceView* const*, float> GetDepthBuffer();
    // where the sun was last put on the picture (none while it's behind the camera), as the editor's sun mark and
    // the log set it beside the editor's own
    std::optional<glm::vec2> GetSunPosition();
    // The game's own sun (Black Ops 2 draws a flare and a glare of its own for the map's sun, whatever this flare is
    // set to): where it is on the picture (0 to 1 across and down, from the game each frame as it writes the view; none
    // while it's behind the camera or the map has no sun), and how much of it is in the open (not behind anything) by
    // the depth buffer a few frames ago, 0 to 1, as D3D11's look at the depth around it reads it back (none until it
    // has, or while the sun isn't on the picture)
    void SetGameSunPosition(std::optional<glm::vec2> position);
    std::optional<glm::vec2> GetGameSunPosition();
    void SetGameSunInTheOpen(std::optional<float> fraction);
    std::optional<float> GameSunInTheOpen();
    // Whether the flare can tell what's in front of its light: the frame's drawing says (no readable depth buffer:
    // it can't, and shows over anything), for the Camera tab to say so beside Hide behind things
    void SetHideBehindWorks(bool works);
    bool HideBehindWorks();
    // How much of the light the flare's own shader found in the open (not behind anything) a moment ago, 0 to 1, as
    // the frame's check read it back (every 2 seconds); none while it hasn't, or isn't asked to hide behind things
    void SetLightInTheOpen(std::optional<float> fraction);
    std::optional<float> LightInTheOpen();

    // What the frame draws: the settings with their keys at the tick, where the light is (none: no flare) and the
    // depth buffer's view
    struct Frame
    {
        Settings settings;
        std::optional<glm::vec2> light;
        float lightDepth = 1000000.0f;  // the light's distance: a spot's, the sun's far
        ID3D11ShaderResourceView* const* depth = nullptr;
    };
    std::optional<Frame> GetFrame(double tick);

    void Initialize();
}  // namespace IWXMVM::Components::LensFlare
