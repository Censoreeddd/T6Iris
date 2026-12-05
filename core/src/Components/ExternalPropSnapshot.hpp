#pragma once

#include "Components/ExternalPropPath.hpp"
#include "Types/Actor.hpp"
#include <filesystem>
#include <nlohmann/json.hpp>

namespace IWXMVM::Components::ExternalPropSnapshot
{
    struct Instance
    {
        std::uint32_t id;
        std::string name;
        std::filesystem::path asset;
        glm::mat4 transform;
        decltype(Types::ActorPlacedProp::materialTints) materialTints;
        decltype(Types::ActorPlacedProp::materialTextures) materialTextures;
        std::filesystem::path film;
    };

    // Both the T6 drawing path and this snapshot use the actor clock for the bar and the timeline clock for keys.
    template <typename Evaluate, typename AnglesToAxis>
    std::vector<Instance> Collect(const std::vector<Types::Actor>& actors, const std::filesystem::path& film,
                                  std::uint32_t actorTick, std::uint32_t timelineTick,
                                  Evaluate evaluate, AnglesToAxis anglesToAxis)
    {
        std::vector<Instance> instances;
        for (const auto& actor : actors)
        {
            const auto& original = actor.placedProp;
            if (!original || !ExternalPropPath::IsObj(original->externalObj) || actor.hidden ||
                actorTick < original->start || actorTick >= original->end)
                continue;
            const auto keyed = evaluate(actor, timelineTick);
            const auto& prop = *keyed.placedProp;
            const auto axis = anglesToAxis(glm::vec3(prop.pitch, keyed.yaw, prop.roll));
            glm::mat4 transform(axis * prop.scale);
            transform[3] = glm::vec4(keyed.position, 1.0f);
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 4; ++row)
                    if (!std::isfinite(transform[column][row]))
                        throw std::runtime_error("An external prop has a non-finite transform: " + actor.name);
            instances.push_back({prop.id, actor.name, ExternalPropPath::Resolve(film, prop.externalObj), transform, prop.materialTints, prop.materialTextures, film});
        }
        return instances;
    }

    inline nlohmann::json Serialize(std::string_view film, std::uint32_t actorTick, std::uint32_t timelineTick,
                                    const std::vector<Instance>& instances, const std::filesystem::path& destination)
    {
        nlohmann::json rows = nlohmann::json::array();
        for (const auto& instance : instances)
        {
            nlohmann::json matrix = nlohmann::json::array();
            // JSON gives its mathematical rows. GLM indexes its matrices by column first.
            for (int row = 0; row < 4; ++row)
                matrix.push_back({instance.transform[0][row], instance.transform[1][row],
                                  instance.transform[2][row], instance.transform[3][row]});
            rows.push_back({{"id", instance.id}, {"name", instance.name},
                            {"obj", ExternalPropPath::Store(destination, instance.asset)},
                            {"material_textures", ExternalPropPath::RebaseTextures(instance.materialTextures, instance.film, destination)},
                            {"material_tints", instance.materialTints}, {"world_matrix", std::move(matrix)}});
        }
        return {{"format", "T6Iris.external-prop-snapshot"}, {"version", 1}, {"film", film},
                {"timeline_tick", timelineTick}, {"actor_tick", actorTick}, {"instances", std::move(rows)}};
    }
}
