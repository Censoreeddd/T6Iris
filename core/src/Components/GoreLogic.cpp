#include "StdInclude.hpp"
#include "GoreLogic.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <mutex>
#include <string>

#include "LightLogic.hpp"

namespace IWXMVM::Components::GoreLogic
{
    namespace
    {
        std::mutex settingsMutex;
        Settings current;
        std::atomic<bool> enabledNow = false;

        std::mutex burstsMutex;
        std::vector<Burst> bursts;
        std::uint32_t burstCount = 0;

        // a film that went back this far (ms) forgets the bursts that began after it; less is the frames of a tick
        // that a thread read a moment before another
        constexpr std::uint32_t REWIND_TOLERANCE_MS = 250;

        bool Has(const std::string& text, const char* word)
        {
            return text.find(word) != std::string::npos;
        }

        // an emitter's number of droplets is its rate over its seconds, and a rate is only so high: past that, it
        // emits for longer
        void SetCount(Layer& layer, float rate, double seconds, float amount)
        {
            const float wanted = rate * amount;
            layer.emitter.rate = std::min(wanted, LightLogic::MAX_PARTICLE_RATE);
            layer.emitSeconds = seconds * std::max(1.0f, wanted / LightLogic::MAX_PARTICLE_RATE);
        }

        // when its last particle is gone, from the burst's start
        void Finish(Layer& layer)
        {
            LightLogic::Normalize(layer.emitter);
            layer.ends = layer.emitSeconds + static_cast<double>(layer.emitter.lifetime) *
                                                 (1.0 + static_cast<double>(layer.emitter.lifetimeVariation)) +
                         0.05;
        }

        // what the droplets are: round, laid over the picture, dark red that goes darker, streaked a little by their
        // speed, settling where they land
        Layer MakeSpray(float rate, double seconds, float lifetime, float speed, float size, float spread,
                        float gravity, const Settings& s)
        {
            Layer layer;
            auto& e = layer.emitter;
            e.sprite = Types::ParticleSprite::Soft;
            e.blend = Types::ParticleBlend::Normal;
            e.lifetime = lifetime;
            e.lifetimeVariation = 0.5f;
            e.speed = speed * std::sqrt(s.size);
            e.speedVariation = 0.6f;
            e.size = size * s.size;
            e.sizeVariation = 0.6f;
            e.sizeEnd = 0.7f;
            e.gravity = gravity;
            e.drag = 0.6f;
            e.endColor = {0.2f, 0.0f, 0.0f};
            e.opacity = 0.95f;
            e.fadeIn = 0.0f;
            e.fadeOut = 0.2f;
            e.stretch = 0.02f;
            e.bounce = true;
            e.bounciness = 0.08f;
            e.friction = 0.85f;
            e.softness = 0.0f;
            layer.color = {0.5f, 0.02f, 0.02f};
            layer.radius = 1.5f * s.size;
            layer.spread = spread;
            SetCount(layer, rate, seconds, s.amount);
            return layer;
        }

        // the red cloud that hangs where the blood was thrown: soft, big, thin, drifting up a little as it spreads
        Layer MakeMist(float rate, double seconds, float lifetime, float speed, float size, float opacity,
                       float spread, const Settings& s)
        {
            Layer layer;
            auto& e = layer.emitter;
            e.sprite = Types::ParticleSprite::Smoke;
            e.blend = Types::ParticleBlend::Normal;
            e.lifetime = lifetime;
            e.lifetimeVariation = 0.4f;
            e.speed = speed * std::sqrt(s.size);
            e.speedVariation = 0.5f;
            e.size = size * s.size;
            e.sizeVariation = 0.5f;
            e.sizeEnd = 2.6f;
            e.gravity = -15.0f;
            e.drag = 2.5f;
            e.endColor = {0.2f, 0.01f, 0.01f};
            e.opacity = opacity;
            e.fadeIn = 0.12f;
            e.fadeOut = 0.65f;
            e.softness = 4.0f;
            layer.color = {0.42f, 0.02f, 0.02f};
            layer.radius = 2.0f * s.size;
            layer.spread = spread;
            SetCount(layer, rate, seconds, s.amount);
            return layer;
        }

        // the heavy gobs a death throws: few, big, fast, falling hard
        Layer MakeGobs(float rate, double seconds, float speed, float size, float spread, const Settings& s)
        {
            Layer layer;
            auto& e = layer.emitter;
            e.sprite = Types::ParticleSprite::Soft;
            e.blend = Types::ParticleBlend::Normal;
            e.lifetime = 1.5f;
            e.lifetimeVariation = 0.4f;
            e.speed = speed * std::sqrt(s.size);
            e.speedVariation = 0.7f;
            e.size = size * s.size;
            e.sizeVariation = 0.6f;
            e.sizeEnd = 0.8f;
            e.gravity = 900.0f;
            e.drag = 0.15f;
            e.endColor = {0.15f, 0.0f, 0.0f};
            e.opacity = 1.0f;
            e.fadeIn = 0.0f;
            e.fadeOut = 0.15f;
            e.stretch = 0.015f;
            e.bounce = true;
            e.bounciness = 0.12f;
            e.friction = 0.9f;
            e.softness = 0.0f;
            layer.color = {0.32f, 0.0f, 0.0f};
            layer.radius = 2.0f * s.size;
            layer.spread = spread;
            SetCount(layer, rate, seconds, s.amount);
            return layer;
        }
    }  // namespace

    Settings Normalized(Settings settings)
    {
        const auto finite = [](float value, float fallback) { return std::isfinite(value) ? value : fallback; };
        settings.amount = std::clamp(finite(settings.amount, 1.0f), MIN_AMOUNT, MAX_AMOUNT);
        settings.size = std::clamp(finite(settings.size, 1.0f), MIN_SIZE, MAX_SIZE);
        return settings;
    }

    Settings Get()
    {
        std::lock_guard lock(settingsMutex);
        return current;
    }

    bool IsEnabled()
    {
        return enabledNow.load(std::memory_order_relaxed);
    }

    void Set(const Settings& settings)
    {
        const auto normalized = Normalized(settings);
        {
            std::lock_guard lock(settingsMutex);
            if (current == normalized)
                return;
            current = normalized;
            enabledNow = normalized.enabled;
        }
        // (off: what was thrown stops with it)
        if (!normalized.enabled)
            Clear();
    }

    std::optional<Kind> Classify(std::string_view effect)
    {
        std::string name(effect);
        std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (Has(name, "noblood"))
            return std::nullopt;
        if (!Has(name, "flesh") && !Has(name, "blood"))
            return std::nullopt;
        const bool fatal = Has(name, "fatal") || Has(name, "exit") || Has(name, "death");
        const bool head = Has(name, "head") || Has(name, "neck");
        if (fatal && head)
            return Kind::Head;
        return fatal ? Kind::Fatal : Kind::Hit;
    }

    std::vector<Layer> MakeLayers(Kind kind, const Settings& given, std::uint32_t seed)
    {
        const auto s = Normalized(given);
        std::vector<Layer> layers;
        switch (kind)
        {
            case Kind::Hit:
                layers.push_back(MakeSpray(300.0f, 0.07, 0.8f, 240.0f, 1.0f, 36.0f, 700.0f, s));
                layers.push_back(MakeMist(160.0f, 0.09, 0.6f, 60.0f, 7.0f, 0.38f, 55.0f, s));
                break;
            case Kind::Fatal:
                layers.push_back(MakeSpray(480.0f, 0.2, 1.3f, 330.0f, 1.3f, 48.0f, 720.0f, s));
                layers.push_back(MakeMist(220.0f, 0.2, 1.0f, 90.0f, 12.0f, 0.45f, 70.0f, s));
                layers.push_back(MakeGobs(70.0f, 0.12, 230.0f, 3.0f, 55.0f, s));
                break;
            case Kind::Head:
                layers.push_back(MakeSpray(520.0f, 0.22, 1.4f, 410.0f, 1.4f, 60.0f, 720.0f, s));
                layers.push_back(MakeMist(240.0f, 0.22, 1.1f, 110.0f, 14.0f, 0.5f, 80.0f, s));
                layers.push_back(MakeGobs(90.0f, 0.14, 280.0f, 3.4f, 65.0f, s));
                break;
        }
        // (each emitter's droplets its own: the seed of a burst and of the layer in it)
        std::uint32_t index = 0;
        for (auto& layer : layers)
        {
            layer.emitter.seed = (seed * 2654435761u) ^ (++index * 40503u + 1u);
            Finish(layer);
        }
        return layers;
    }

    glm::vec3 GetDirection(const float (&axis)[3][3])
    {
        glm::vec3 direction(axis[0][0], axis[0][1], axis[0][2]);
        if (!std::isfinite(direction.x) || !std::isfinite(direction.y) || !std::isfinite(direction.z) ||
            glm::length(direction) < 0.001f)
            return {0.0f, 0.0f, 1.0f};
        direction = glm::normalize(direction);
        // (thrown out and up a little: it falls from there)
        direction.z += 0.25f;
        return glm::normalize(direction);
    }

    void Add(glm::vec3 origin, glm::vec3 direction, Kind kind, std::uint32_t tick, float scale)
    {
        if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z))
            return;
        if (!std::isfinite(direction.x) || !std::isfinite(direction.y) || !std::isfinite(direction.z) ||
            glm::length(direction) < 0.001f)
            direction = {0.0f, 0.0f, 1.0f};
        std::lock_guard lock(burstsMutex);
        // (the game plays a wound's effect twice in one frame at times: one burst)
        for (const auto& burst : bursts)
            if (burst.tick == tick && burst.kind == kind && glm::distance(burst.origin, origin) < 1.0f)
                return;
        Burst burst;
        burst.origin = origin;
        burst.direction = glm::normalize(direction);
        burst.kind = kind;
        burst.tick = tick;
        burst.scale = std::isfinite(scale) ? std::clamp(scale, 0.1f, 6.0f) : 1.0f;
        burst.seed = ++burstCount;
        bursts.push_back(burst);
        if (bursts.size() > MAX_BURSTS)
            bursts.erase(bursts.begin(), bursts.begin() + static_cast<std::ptrdiff_t>(bursts.size() - MAX_BURSTS));
    }

    std::vector<Burst> GetActive(std::uint32_t tick)
    {
        std::lock_guard lock(burstsMutex);
        std::erase_if(bursts, [&](const Burst& burst) {
            // (the film went back past it, or it is long over)
            return burst.tick > tick + REWIND_TOLERANCE_MS || tick > burst.tick + BURST_LIFE_MS;
        });
        return bursts;
    }

    void Clear()
    {
        std::lock_guard lock(burstsMutex);
        bursts.clear();
    }
}  // namespace IWXMVM::Components::GoreLogic
