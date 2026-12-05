#pragma once

#include "Components/FrozenSpans.hpp"
#include "Types/Actor.hpp"
#include <magic_enum/magic_enum.hpp>
#include <nlohmann/json.hpp>
#include <filesystem>
#include "Utilities/AtomicJsonFile.hpp"
#include <limits>
#include <stdexcept>

namespace IWXMVM::Components::ActorCueSheet
{
    // Authored events use actor time. Capture In/Out and the timing seen on the ruler use editor time.
    inline nlohmann::json Build(std::string_view film, const std::vector<Types::Actor>& actors,
                                FrozenSpans::Spans spans, std::uint32_t first, std::uint32_t last)
    {
        if (first > last)
            throw std::invalid_argument("The end of the range must follow its start.");
        const auto actorFirst = FrozenSpans::ToWorld(spans, first, true);
        const auto actorLast = FrozenSpans::ToWorld(spans, last, true);
        nlohmann::json cues = nlohmann::json::array();
        for (const auto& actor : actors)
        {
            for (const auto& event : actor.events)
            {
                if (event.tick > actorLast)
                    continue;
                const bool fire = event.type == Types::ActorEventType::Fire;
                const auto count = fire ? std::max(event.shots, 1u) : 1u;
                const auto interval = std::max(event.interval, 1u);
                const auto elapsed = actorFirst > event.tick ? actorFirst - event.tick : 0u;
                const std::uint64_t begin = (std::uint64_t(elapsed) + interval - 1) / interval;
                const std::uint64_t end = std::min<std::uint64_t>(count, std::uint64_t(actorLast - event.tick) / interval + 1);
                for (auto shot = begin; shot < end; ++shot)
                {
                    const auto at = static_cast<std::uint32_t>(event.tick + shot * interval);
                    const auto tick = FrozenSpans::ToTimeline(spans, at, true);
                    if (tick < first || tick > last)
                        continue;
                    // A hand-edited scene can describe billions of shots. Keep the 32-bit editor responsive.
                    if (cues.size() >= 50000)
                        throw std::length_error("This range contains over 50,000 cues. Choose a shorter range.");
                    nlohmann::json cue = {{"actor_id", actor.id}, {"actor", actor.name}, {"event_id", event.id},
                                          {"event", magic_enum::enum_name(event.type)}, {"actor_tick", at},
                                          {"timeline_tick", tick}, {"offset_ms", tick - first}};
                    if (fire)
                    {
                        cue["shot"] = shot + 1;
                        cue["weapon"] = actor.weapon;
                        cue["tracer_requested"] = event.tracers;
                        cue["impact_requested"] = event.hits;
                        cue["rocket_requested"] = event.rockets;
                    }
                    if (!event.tag.empty())
                        cue["bone"] = event.tag;
                    if (!event.effect.empty())
                        cue["effect"] = event.effect;
                    cues.push_back(std::move(cue));
                }
            }
        }
        // Simultaneous events retain the scene's actor/event order.
        std::stable_sort(cues.begin(), cues.end(), [](const auto& left, const auto& right) {
            return left.at("timeline_tick") < right.at("timeline_tick");
        });
        return {{"format", "T6Iris.actor-cues"}, {"version", 1}, {"film", film},
                {"clock", "iris_timeline_ms"}, {"range_start", first}, {"range_end", last},
                {"cues", std::move(cues)}};
    }

    using AtomicJsonFile::Write;
}
