#include "StdInclude.hpp"
#include "Graphics/WeatherMath.hpp"

namespace IWXMVM::D3D11::WeatherMath
{
    namespace
    {
        std::uint64_t MixBits(std::uint64_t x)
        {
            x += 0x9E3779B97F4A7C15ull;
            x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
            x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
            return x ^ (x >> 31);
        }
    }  // namespace

    LightningNow LightningAt(double seconds, float every, float yawDegrees, float spreadDegrees)
    {
        LightningNow now;
        every = std::clamp(every, 1.5f, 120.0f);
        const auto slot = static_cast<std::int64_t>(std::floor(seconds / every));
        // each flicker: when it starts after the strike, how bright, how fast it dies
        constexpr double PULSES[5][3] = {{0.00, 1.00, 0.09}, {0.10, 0.55, 0.05}, {0.19, 0.90, 0.07},
                                         {0.40, 0.40, 0.06}, {0.52, 0.25, 0.08}};
        for (std::int64_t k = slot; k >= slot - 1; --k)
        {
            const auto bits = MixBits(static_cast<std::uint64_t>(k) * 2654435761ull + 12345ull);
            const double r1 = static_cast<double>(bits & 0xFFFF) / 65536.0;
            const double r2 = static_cast<double>((bits >> 16) & 0xFFFF) / 65536.0;
            const double r3 = static_cast<double>((bits >> 32) & 0xFFFF) / 65536.0;
            const double r4 = static_cast<double>((bits >> 48) & 0xFFFF) / 65536.0;
            if (r1 > 0.85)
                continue;
            const double since = seconds - (static_cast<double>(k) * every + r2 * every * 0.8);
            if (since < 0.0 || since > 1.2)
                continue;
            float flash = 0.0f;
            float bolt = 0.0f;
            for (int p = 0; p < 5; ++p)
            {
                const double age = since - PULSES[p][0];
                if (age < 0.0)
                    continue;
                const double rise = std::clamp(age / 0.012, 0.0, 1.0);
                const auto level = static_cast<float>(PULSES[p][1] * std::exp(-age / PULSES[p][2]) * rise);
                flash = std::max(flash, level);
                if (p < 3)
                    bolt = std::max(bolt, level);
            }
            if (flash > now.flash)
            {
                now.flash = flash;
                now.bolt = bolt;
                const double yaw = glm::radians(static_cast<double>(yawDegrees));
                now.azimuth = static_cast<float>(yaw + (r3 - 0.5) * glm::radians(static_cast<double>(spreadDegrees)));
                now.seed = static_cast<float>(r4);
            }
        }
        return now;
    }

    bool IsRain(const Weather& weather)
    {
        return weather.amount > 0.0f && !weather.round && weather.speed > 0.0f;
    }

    namespace
    {
        bool OnGround(const Weather& weather)
        {
            return weather.wetness > 0.0f || weather.puddles > 0.0f || weather.cover > 0.0f ||
                   (weather.splashes > 0.0f && (weather.wetness > 0.0f || weather.puddles > 0.0f));
        }
    }  // namespace

    bool Active(const Weather& weather)
    {
        return weather.amount > 0.0f || weather.mist > 0.0f || weather.overcast > 0.0f || OnGround(weather);
    }

    Constants Build(const Weather& weather, const Camera& camera, const Frame& frame, std::span<const glm::vec3> people)
    {
        // (lightning goes with rain: drops that fall as streaks, not flakes, grains or embers)
        const bool rain = IsRain(weather);
        const float lightningStrength = rain ? std::clamp(weather.lightning, 0.0f, 1.0f) : 0.0f;
        const double seconds = frame.seconds;

        // the air's motion: the particles stand still in a frame that moves with it
        const double yaw = glm::radians(static_cast<double>(weather.windYaw));
        const glm::dvec3 velocity(std::cos(yaw) * weather.wind, std::sin(yaw) * weather.wind, -weather.speed);
        const double speed = glm::length(velocity);
        const glm::dvec3 heading = speed > 0.001 ? velocity / speed : glm::dvec3(0.0, 0.0, -1.0);
        const glm::dvec3 origin = glm::dvec3(camera.position) - velocity * seconds;
        const float streakLength = static_cast<float>(speed) * std::max(weather.streak, 0.0f) / 24.0f;

        Constants constants{};
        for (int i = 0; i < 3; ++i)
        {
            constants.forward[i] = camera.axis[0][i];
            constants.left[i] = camera.axis[1][i];
            constants.up[i] = camera.axis[2][i];
        }
        constants.tanX = camera.tanHalfFovX;
        constants.tanY = camera.tanHalfFovY;
        constants.zNear = std::max(frame.zNear, 0.001f);
        constants.pixel[0] = 1.0f / frame.width;
        constants.pixel[1] = 1.0f / std::max(frame.height, 1.0f);
        constants.depthMode = frame.depthMode == 2 ? 2.0f : 1.0f;
        constants.time = static_cast<float>(std::fmod(seconds, 7200.0));
        // the three sizes of cell: each from where the one before fades out, the bigger the cell the bigger its
        // particles (they keep a size on the picture, as the layers of a game's rain do) and the further it looks
        constexpr float CELLS[3] = {40.0f, 95.0f, 250.0f};
        constexpr float EDGES[4] = {0.0f, 300.0f, 800.0f, 2400.0f};
        constexpr float BLEND = 0.2f;
        const float amount = std::clamp(weather.amount, 0.0f, 4.0f);
        for (int k = 0; k < 3; ++k)
        {
            const float cell = CELLS[k];
            const double scaled[3] = {origin.x / cell, origin.y / cell, origin.z / cell};
            for (int i = 0; i < 3; ++i)
            {
                const double whole = std::floor(scaled[i]);
                constants.bandOrigin[k][i] = static_cast<float>(scaled[i] - whole);
                constants.bandBase[k][i] = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(static_cast<std::uint64_t>(static_cast<std::int64_t>(whole))));
            }
            const float inStart = EDGES[k] * (1.0f - BLEND);
            const float inEnd = EDGES[k] * (1.0f + BLEND);
            const float outStart = k < 2 ? EDGES[k + 1] * (1.0f - BLEND) : EDGES[3] - 300.0f;
            const float outEnd = k < 2 ? EDGES[k + 1] * (1.0f + BLEND) : EDGES[3];
            constants.bandInfo[k][0] = cell;
            constants.bandInfo[k][1] = k == 0 ? 0.0f : inStart;
            constants.bandInfo[k][2] = outEnd;
            constants.bandInfo[k][3] = std::min(amount * 0.5f, 1.0f);
            constants.bandFade[k][0] = k == 0 ? -1.0f : inStart;
            constants.bandFade[k][1] = k == 0 ? 0.0f : inEnd;
            constants.bandFade[k][2] = outStart;
            constants.bandFade[k][3] = outEnd;
            constants.bandShape[k][0] = std::max(weather.size, 0.01f) * std::pow(cell / CELLS[0], 0.65f);
            constants.bandShape[k][1] = std::min(streakLength, cell * 0.7f);
        }
        constants.particle[2] = std::max(weather.sway, 0.0f);
        constants.particle[3] = std::clamp(weather.opacity, 0.0f, 1.0f);
        for (int i = 0; i < 3; ++i)
        {
            constants.motion[i] = static_cast<float>(heading[i]);
            constants.tint[i] = std::max(weather.color[i], 0.0f);
            constants.mist[i] = std::max(weather.mistColor[i], 0.0f);
        }
        constants.motion[3] = static_cast<float>(speed);
        constants.tint[3] = std::clamp(weather.glow, 0.0f, 1.0f);
        constants.mist[3] = std::clamp(weather.mist, 0.0f, 5.0f);
        constants.grade[0] = std::clamp(weather.overcast, 0.0f, 1.0f);
        constants.grade[1] = std::clamp(weather.shelter, 0.0f, 1.0f);
        constants.grade[2] = weather.round ? 0.0f : 1.0f;
        constants.grade[3] = std::clamp(weather.dim, 0.0f, 1.0f);
        constants.cover[0] = 150.0f;
        constants.cover[1] = std::clamp(weather.lift, 0.0f, 1.0f);
        for (int i = 0; i < 3; ++i)
            constants.camPos[i] = camera.position[i];
        // lightning
        if (lightningStrength > 0.0f)
        {
            const auto strike = LightningAt(seconds, weather.lightningEvery, weather.boltYaw, weather.boltSpread);
            constants.flash[0] = strike.flash * lightningStrength;
            constants.bolt[0] = strike.azimuth;
            constants.bolt[1] = strike.seed;
            constants.bolt[2] = strike.bolt * lightningStrength;
        }
        constants.flashColor[0] = 0.8f;
        constants.flashColor[1] = 0.88f;
        constants.flashColor[2] = 1.0f;
        // the ground: the rings and puddles are of wet ground; the rings only where rain falls
        constants.ground[0] = std::clamp(weather.wetness, 0.0f, 1.0f);
        constants.ground[1] = std::clamp(weather.puddles, 0.0f, 1.0f);
        constants.ground[2] = rain ? std::clamp(weather.splashes, 0.0f, 1.0f) * std::min(amount * 0.5f, 1.0f) : 0.0f;
        constants.ground[3] = std::clamp(weather.cover, 0.0f, 1.0f);
        for (int i = 0; i < 3; ++i)
            constants.coverColor[i] = std::max(weather.coverColor[i], 0.0f);
        // what wet ground shows: the sky, as the mist has it when there is mist, else a rainy sky's grey
        const glm::vec3 grey(0.6f, 0.66f, 0.74f);
        const auto sky = glm::mix(grey, weather.mistColor, std::clamp(weather.mist, 0.0f, 1.0f));
        for (int i = 0; i < 3; ++i)
            constants.wetTint[i] = sky[i];
        const auto count = std::min<std::size_t>(people.size(), MAX_PEOPLE);
        constants.peopleInfo[0] = static_cast<float>(count);
        for (std::size_t i = 0; i < count; ++i)
            for (int k = 0; k < 3; ++k)
                constants.people[i][k] = people[i][k];
        return constants;
    }
}  // namespace IWXMVM::D3D11::WeatherMath
