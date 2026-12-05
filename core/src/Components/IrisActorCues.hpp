#pragma once
#include "Components/KillstreakLogic.hpp"
#include "Components/SceneExport.hpp"
#include <nlohmann/json.hpp>

namespace IWXMVM::Components
{
    inline workbench::capture::ActorCues CaptureActorCues(
        const std::vector<Types::Actor>& actors, const SceneExportSettings& settings)
    {
        using Json = nlohmann::json;
        using Event = Types::ActorEventType;
        workbench::capture::ActorCues cues;
        for (const auto& actor : actors)
        {
            if (actor.placedProp || actor.light || actor.effect) continue;
            const bool streak = KillstreakLogic::FindByModels(actor.models).has_value();
            if (!settings.objects[static_cast<size_t>(streak ? SceneObject::Killstreaks : SceneObject::Actors)])
                continue;
            const std::uint8_t category = streak ? 2 : 0;
            const auto entity = workbench::capture::IrisEntityId(actor.id);
            Json clips = Json::array(), events = Json::array();
            auto addClips = [&](const auto& lane, const char* name) {
                for (const auto& clip : lane)
                {
                    if (!clip.length || clip.animation.empty()) continue;
                    clips.push_back({{"id",clip.id}, {"name",clip.animation}, {"lane",name},
                                     {"start",clip.start}, {"end",std::uint64_t(clip.start) + clip.length},
                                     {"loop",clip.loop}, {"speed",clip.speed}, {"offset",clip.offset},
                                     {"blend_in",clip.blendIn}});
                }
            };
            addClips(actor.clips, "body");
            addClips(actor.faceClips, "face");
            for (const auto& event : actor.events)
            {
                const char* name = nullptr;
                switch (event.type)
                {
                    case Event::Fire: name = "Fire"; break;
                    case Event::Hit: name = "Hit"; break;
                    case Event::Effect: name = "Effect"; break;
                    case Event::Show: name = "Show"; break;
                    case Event::Hide: name = "Hide"; break;
                    case Event::Look: name = "Look"; break;
                }
                if (!name) continue;
                Json record = {{"id",event.id}, {"name",name}, {"tick",event.tick}};
                if (event.type == Event::Fire)
                {
                    record["shots"] = event.shots;
                    record["interval"] = event.interval;
                }
                if (!event.effect.empty()) record["effect"] = event.effect;
                if (!event.tag.empty()) record["bone"] = event.tag;
                events.push_back(std::move(record));
            }
            Json record = {{"id",actor.id}, {"name",actor.name.empty() ? std::format("Actor {}", actor.id) : actor.name},
                           {"category",category}, {"entity",entity}, {"clips",std::move(clips)},
                           {"events",std::move(events)}};
            if (!cues.emplace(workbench::capture::EntityKey{category,entity},
                              record.dump(-1, ' ', false, Json::error_handler_t::replace)).second)
                throw std::runtime_error("Two Iris actors share a T6GR entity ID.");
        }
        return cues;
    }
}
