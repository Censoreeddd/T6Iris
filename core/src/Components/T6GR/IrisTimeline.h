#pragma once
#include "AnimationFrame.h"
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

namespace workbench::capture
{
    inline std::int32_t IrisEntityId(std::uint32_t actorId)
    {
        return static_cast<std::int32_t>(0x40000000u | (actorId & 0x3fffffffu));
    }

    using EntityKey = std::pair<std::uint8_t, std::int32_t>;
    // Values are JSON actor records serialized by Iris at capture start.
    using ActorCues = std::map<EntityKey, std::string>;

    class IrisTimeline
    {
    public:
        static constexpr size_t MaxBytes = 32u * 1024 * 1024;

        void Open(ActorCues cues)
        {
            authors = std::move(cues);
            seen.clear();
            ticks.clear();
            demoTicks.clear();
            povClients.clear();
            shots.clear();
            engineEvents.clear();
            bytesUsed = std::string_view(R"({"schema":1,"frame_ticks":[],"demo_ticks":[],"pov_clients":[],"actors":[],"shots":[],"engine_events":[]})").size();
        }

        void Prepare(const AnimationFrame& frame)
        {
            // Duplicate and slowed ticks matter for recovering authored cue times.
            // If a frame write fails, Finish uses only the committed prefix.
            auto account = [&](size_t bytes) {
                if (bytes > MaxBytes - bytesUsed)
                    throw std::length_error("Iris timeline exceeds the T6GR metadata limit.");
                bytesUsed += bytes;
            };
            account(std::to_string(frame.actorTick).size() + !ticks.empty());
            account(std::to_string(frame.demoTick).size() + !ticks.empty());
            account(std::to_string(frame.povClient).size() + !ticks.empty());
            for (const auto& entity : frame.entities)
            {
                const EntityKey key{entity.category, entity.id};
                if (auto actor = authors.find(key); actor != authors.end() && !seen.contains(key))
                {
                    account(actor->second.size() + !seen.empty());
                    seen.emplace(key, ticks.size());
                }
            }
            const auto record = [&](auto& stream, const auto& entries, std::string_view label) {
                const auto prefix = "{\"frame\":" + std::to_string(ticks.size()) + ",\"" + std::string(label) + "\":";
                for (const auto& value : entries)
                {
                    auto entry = prefix + value + "}";
                    account(entry.size() + !stream.empty());
                    stream.emplace_back(ticks.size(), std::move(entry));
                }
            };
            record(shots, frame.shotRecords, "shot");
            record(engineEvents, frame.engineRecords, "event");
            ticks.push_back(frame.actorTick);
            demoTicks.push_back(frame.demoTick);
            povClients.push_back(frame.povClient);
        }

        std::string Encode(size_t frames) const
        {
            if (frames > ticks.size())
                throw std::logic_error("Missing Iris sample times.");
            std::string result;
            result.reserve(bytesUsed);
            auto append = [&](std::string_view part) {
                if (part.size() > MaxBytes - result.size())
                    throw std::length_error("Iris timeline exceeds the T6GR metadata limit.");
                result.append(part);
            };
            append("{\"schema\":1,\"frame_ticks\":[");
            for (size_t i = 0; i < frames; ++i)
            {
                if (i) append(",");
                append(std::to_string(ticks[i]));
            }
            const auto appendClock = [&](const auto& values) {
                for (size_t i = 0; i < frames; ++i)
                {
                    if (i) append(",");
                    append(std::to_string(values[i]));
                }
            };
            append("],\"demo_ticks\":[");
            appendClock(demoTicks);
            append("],\"pov_clients\":[");
            appendClock(povClients);
            append("],\"actors\":[");
            bool first = true;
            for (const auto& [key, firstFrame] : seen)
            {
                if (firstFrame >= frames) continue;
                if (!first) append(",");
                append(authors.at(key));
                first = false;
            }
            append("],\"shots\":[");
            const auto appendEvents = [&](const auto& events) {
                bool firstEvent = true;
                for (const auto& [frame, entry] : events)
                {
                    if (frame >= frames) break;
                    if (!firstEvent) append(",");
                    append(entry);
                    firstEvent = false;
                }
            };
            appendEvents(shots);
            append("],\"engine_events\":[");
            appendEvents(engineEvents);
            append("]}");
            return result;
        }

    private:
        ActorCues authors;
        size_t bytesUsed = 0;
        std::map<EntityKey, size_t> seen;
        std::vector<std::uint32_t> ticks;
        std::vector<std::uint32_t> demoTicks;
        std::vector<std::int32_t> povClients;
        std::vector<std::pair<size_t, std::string>> shots;
        std::vector<std::pair<size_t, std::string>> engineEvents;
    };
}
