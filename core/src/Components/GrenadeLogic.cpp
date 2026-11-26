#include "StdInclude.hpp"
#include "GrenadeLogic.hpp"

namespace IWXMVM::Components::GrenadeLogic
{
    namespace
    {
        constexpr std::array<Kind, 8> KINDS{{
            {"frag", "Frag", "t6_wpn_grenade_frag_world", "t6_wpn_grenade_frag_projectile",
             "explosions/fx_grenadeexp_default", "wpn_grenade_explode"},
            {"semtex", "Semtex", "t6_wpn_grenade_semtex_world", "t6_wpn_grenade_semtex_projectile",
             "explosions/fx_grenadeexp_default", "wpn_grenade_explode", true},
            {"flashbang", "Flashbang", "t6_wpn_grenade_flashbang_world", "t6_wpn_grenade_flashbang_projectile",
             "explosions/fx_flashbang", ""},
            {"concussion", "Concussion", "t6_wpn_grenade_concussion_world", "t6_wpn_grenade_concussion_projectile",
             "explosions/fx_grenade_flash", ""},
            {"smoke", "Smoke", "t6_wpn_grenade_smoke_world", "t6_wpn_grenade_smoke_projectile",
             "weapon/grenade/fx_smoke_willy_pete", ""},
            // (the EMP grenade's own burst: weapon/emp/fx_emp_explosion is the EMP killstreak's, over the whole map)
            {"emp", "EMP", "t6_wpn_grenade_emp_world", "t6_wpn_grenade_emp_world", "weapon/emp/fx_emp_explosion_equip", ""},
            {"c4", "C4", "t6_wpn_c4_world", "t6_wpn_c4_world", "weapon/satchel/fx_explosion_satchel_generic",
             "wpn_grenade_explode", true, Kind::Rest::Flat},
            {"claymore", "Claymore", "t6_wpn_claymore_world", "t6_wpn_claymore_world", "explosions/fx_grenadeexp_default",
             "wpn_grenade_explode", true, Kind::Rest::Stands, true},
        }};
        constexpr float TUMBLE = 900.0f;      // degrees a second it turns at most
        constexpr float RADIUS = 2.5f;        // of a grenade, for how fast it rolls
        constexpr std::uint32_t SETTLE = 180;  // ms it takes to lie as it will
        // how much of its speed into a surface it keeps off it, and of its speed along it; under REST_SPEED on
        // ground flat enough it lies still
        constexpr float BOUNCE = 0.4f, SLIDE = 0.75f, REST_SPEED = 45.0f, FLAT = 0.7f;
        constexpr std::uint32_t LONGEST = 15000;  // ms a flight is worked out for at most
    }  // namespace

    std::span<const Kind> GetKinds()
    {
        return KINDS;
    }

    const Kind& Find(std::string_view key)
    {
        const auto found = std::ranges::find(KINDS, key, &Kind::key);
        return found != KINDS.end() ? *found : KINDS.front();
    }

    glm::vec3 Flight::At(std::uint32_t ms) const
    {
        if (points.empty())
            return glm::vec3(0.0f);
        const auto index = static_cast<std::size_t>(ms / STEP);
        if (index + 1 >= points.size())
            return points.back();
        const auto part = static_cast<float>(ms % STEP) / static_cast<float>(STEP);
        return glm::mix(points[index], points[index + 1], part);
    }

    float Flight::Turned(std::uint32_t ms) const
    {
        if (turned.empty())
            return 0.0f;
        const auto index = static_cast<std::size_t>(ms / STEP);
        if (index + 1 >= turned.size())
            return turned.back();
        const auto part = static_cast<float>(ms % STEP) / static_cast<float>(STEP);
        return glm::mix(turned[index], turned[index + 1], part);
    }

    float Flight::Settled(std::uint32_t ms) const
    {
        if (!stillAt)
            return 0.0f;
        const auto still = static_cast<std::uint32_t>(*stillAt) * STEP;
        if (ms >= still)
            return 1.0f;
        if (still - ms >= SETTLE)
            return 0.0f;
        const auto t = 1.0f - static_cast<float>(still - ms) / static_cast<float>(SETTLE);
        return t * t * (3.0f - 2.0f * t);
    }

    glm::vec3 Flight::End() const
    {
        return points.empty() ? glm::vec3(0.0f) : points.back();
    }

    bool Flight::Moves(std::uint32_t ms) const
    {
        const auto index = static_cast<std::size_t>(ms / STEP);
        return index + 1 < points.size() && glm::distance(points[index], points[index + 1]) > 0.01f;
    }

    glm::vec3 GetThrow(float yaw, float pitch, float speed)
    {
        const auto y = glm::radians(yaw), p = glm::radians(pitch);
        return glm::vec3(std::cos(y) * std::cos(p), std::sin(y) * std::cos(p), std::sin(p)) * speed;
    }

    Flight Simulate(glm::vec3 from, glm::vec3 velocity, const DropLogic::Trace& trace, std::uint32_t fuse, bool sticks)
    {
        Flight flight;
        const auto steps = std::min(fuse, LONGEST) / STEP + 1;
        flight.points.reserve(steps + 1);
        flight.points.push_back(from);
        flight.turned.reserve(steps + 1);
        flight.turned.push_back(0.0f);
        const auto dt = static_cast<float>(STEP) / 1000.0f;
        auto at = from;
        auto turned = 0.0f;
        bool still = false;
        for (std::uint32_t step = 0; step < steps; ++step)
        {
            if (!still)
            {
                velocity.z -= GRAVITY * dt;
                const auto next = at + velocity * dt;
                const auto hit = trace ? trace(at, next) : std::nullopt;
                if (!hit)
                    at = next;
                else
                {
                    const auto normal = glm::length(hit->normal) > 0.001f ? glm::normalize(hit->normal)
                                                                           : glm::vec3(0.0f, 0.0f, 1.0f);
                    at = hit->point + normal * 0.5f;
                    const auto into = glm::dot(velocity, normal);
                    const auto along = velocity - normal * into;
                    velocity = along * SLIDE - normal * (into * BOUNCE);
                    if (sticks || (normal.z > FLAT && glm::length(velocity) < REST_SPEED))
                    {
                        still = true;
                        flight.stillAt = flight.points.size();
                        flight.restNormal = normal;
                    }
                }
                // (as fast as it would roll at its speed, no faster than it tumbles)
                if (!still)
                    turned += std::min(glm::degrees(glm::length(velocity) / RADIUS), TUMBLE) * dt;
            }
            flight.points.push_back(at);
            flight.turned.push_back(turned);
        }
        return flight;
    }
}  // namespace IWXMVM::Components::GrenadeLogic
