#include "StdInclude.hpp"
#include "LensFlare.hpp"

#include "KeyframeManager.hpp"
#include "Tracking.hpp"

namespace IWXMVM::Components::LensFlare
{
    namespace
    {
        std::mutex mutex;
        Settings current;
        std::optional<glm::vec2> sunPosition;
        ID3D11ShaderResourceView* const* depthBuffer = nullptr;
        float depthNear = 4.0f;

        float Keyed(Types::KeyframeablePropertyType type, float value, double tick)
        {
            auto& keyframeManager = KeyframeManager::Get();
            const auto& property = keyframeManager.GetProperty(type);
            const auto keys = keyframeManager.GetKeyframes(property);
            if (keys.empty())
                return value;
            return keyframeManager.Interpolate(property, keys, static_cast<float>(tick)).floatingPoint;
        }

        constexpr std::array<const char*, 6> PRESETS = {"Classic", "Sun Star", "Anamorphic", "Rainbow Halo",
                                                        "Hexagon Ghosts", "Soft Glow"};
    }  // namespace

    Settings GetSettings()
    {
        std::lock_guard lock(mutex);
        return current;
    }

    void SetSettings(const Settings& settings)
    {
        std::lock_guard lock(mutex);
        current = settings;
    }

    std::span<const char* const> GetPresetNames()
    {
        return PRESETS;
    }

    Settings ApplyPreset(Settings settings, std::size_t preset)
    {
        Settings look;
        look.enabled = settings.enabled;
        look.source = settings.source;
        look.pinX = settings.pinX;
        look.pinY = settings.pinY;
        look.track = settings.track;
        look.autoLights = settings.autoLights;
        look.autoThreshold = settings.autoThreshold;
        look.autoSeparation = settings.autoSeparation;
        look.autoSmoothing = settings.autoSmoothing;
        look.hideBehind = settings.hideBehind;
        switch (preset)
        {
            case 0:  // Classic: a warm glow, a few rays and a line of ghosts
                break;
            case 1:  // Sun Star: a bright star of thin rays
                look.color = {1.0f, 0.95f, 0.85f};
                look.glow = 0.8f;
                look.glowSize = 0.08f;
                look.rays = 8;
                look.rayAmount = 1.0f;
                look.rayLength = 0.6f;
                look.raySharpness = 0.85f;
                look.ghosts = 3;
                look.ghostAmount = 0.15f;
                break;
            case 2:  // Anamorphic: a long blue streak across, oval ghosts
                look.color = {0.55f, 0.7f, 1.0f};
                look.glow = 0.5f;
                look.glowSize = 0.08f;
                look.rays = 0;
                look.streak = 1.0f;
                look.streakLength = 1.2f;
                look.ghosts = 5;
                look.ghostAmount = 0.25f;
                look.ghostShape = GhostShape::Round;
                look.ghostRainbow = 0.1f;
                break;
            case 3:  // Rainbow Halo: a soft warm glow and a rainbow ring
                look.color = {1.0f, 0.75f, 0.45f};
                look.glow = 0.9f;
                look.glowSize = 0.2f;
                look.rays = 0;
                look.ghosts = 2;
                look.ghostAmount = 0.2f;
                look.halo = 0.4f;
                look.haloRadius = 0.3f;
                look.haloCenter = 0.6f;
                look.haloRainbow = 1.0f;
                break;
            case 4:  // Hexagon Ghosts: a row of coloured hexagons
                look.color = {0.85f, 0.8f, 1.0f};
                look.glow = 0.5f;
                look.rays = 6;
                look.rayAmount = 0.4f;
                look.ghosts = 8;
                look.ghostAmount = 0.3f;
                look.ghostSize = 0.07f;
                look.ghostSpacing = 0.22f;
                look.ghostShape = GhostShape::Hexagon;
                look.ghostRainbow = 0.9f;
                break;
            default:  // Soft Glow: only a wide glow
                look.glow = 1.0f;
                look.glowSize = 0.3f;
                look.rays = 0;
                look.ghosts = 0;
                break;
        }
        return look;
    }

    void SetSunPosition(std::optional<glm::vec2> position)
    {
        std::lock_guard lock(mutex);
        sunPosition = position;
    }

    void SetDepthBuffer(ID3D11ShaderResourceView* const* depth, float zNear)
    {
        std::lock_guard lock(mutex);
        depthBuffer = depth;
        depthNear = zNear;
    }

    std::pair<ID3D11ShaderResourceView* const*, float> GetDepthBuffer()
    {
        std::lock_guard lock(mutex);
        return {depthBuffer, depthNear};
    }

    std::optional<Frame> GetFrame(double tick)
    {
        Frame frame;
        {
            std::lock_guard lock(mutex);
            frame.settings = current;
            frame.light = current.source == Source::Sun ? sunPosition : std::optional(glm::vec2(current.pinX, current.pinY));
            frame.depth = depthBuffer;
        }
        if (!frame.settings.enabled)
            return std::nullopt;
        using Type = Types::KeyframeablePropertyType;
        frame.settings.intensity = Keyed(Type::LensFlareIntensity, frame.settings.intensity, tick);
        // (a pin is where the user put the light, and what it follows is there: nothing hides them)
        if (frame.settings.source != Source::Sun)
            frame.settings.hideBehind = false;
        // (Auto's lights are found on the picture as it's drawn)
        if (frame.settings.source == Source::Auto)
            frame.light = glm::vec2(0.5f);
        if (frame.settings.source == Source::Tracked)
        {
            // (a spot of the map only: a flare doesn't follow players)
            if (frame.settings.track.kind != Types::TrackKind::Point)
                return std::nullopt;
            const auto projected = Tracking::Project(frame.settings.track);
            if (!projected)
                return std::nullopt;
            frame.light = projected->uv;
        }
        if (frame.settings.source == Source::Pin)
            frame.light = glm::vec2(Keyed(Type::LensFlarePinX, frame.settings.pinX, tick),
                                    Keyed(Type::LensFlarePinY, frame.settings.pinY, tick));
        if (!frame.light || frame.settings.intensity <= 0.0f)
            return std::nullopt;
        return frame;
    }

    void Initialize()
    {
        KeyframeManager::Get().AddUnkeyedValues(
            [](Types::KeyframeablePropertyType type) -> std::optional<Types::KeyframeValue> {
                const auto settings = GetSettings();
                switch (type)
                {
                    case Types::KeyframeablePropertyType::LensFlareIntensity:
                        return Types::KeyframeValue(settings.intensity);
                    case Types::KeyframeablePropertyType::LensFlarePinX:
                        return Types::KeyframeValue(settings.pinX);
                    case Types::KeyframeablePropertyType::LensFlarePinY:
                        return Types::KeyframeValue(settings.pinY);
                    default:
                        return std::nullopt;
                }
            });
    }
}  // namespace IWXMVM::Components::LensFlare
