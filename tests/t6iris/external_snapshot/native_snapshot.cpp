#include "StdInclude.hpp"
#include "Components/ExternalPropSnapshot.hpp"
#include "Components/PropLogic.hpp"
#include "Utilities/AtomicJsonFile.hpp"
#include <cassert>
#include <iostream>

namespace IWXMVM::MathUtils { glm::mat3x3 AnglesToAxis(glm::vec3 angles); }

int main(int argc, char** argv)
{
    using namespace IWXMVM;
    using namespace Components;
    assert(argc == 3);
    const auto asset = std::filesystem::absolute(argv[1]);
    const auto destination = std::filesystem::absolute(argv[2]);
    const auto film = destination.parent_path() / "films" / "example.demo";
    assert(std::filesystem::is_regular_file(asset));

    Types::Actor first;
    first.name = "Slate A";
    first.id = 818; // The persistent prop ID differs from the actor's volatile scene ID.
    first.position = {90.0f, 50.0f, 10.0f};
    first.yaw = 90.0f;
    auto& prop = first.placedProp.emplace();
    prop.id = 17;
    prop.start = 229;
    prop.end = 231;
    prop.scale = 2.0f;
    prop.externalObj = ExternalPropPath::Store(film, asset);

    auto second = first;
    second.name = "Slate B";
    second.id = 819;
    second.yaw = 0.0f;
    second.position = {-10.0f, 0.0f, 3.0f};
    second.placedProp->id = 24;
    second.placedProp->scale = 1.0f;
    second.placedProp->start = 230;

    auto hidden = first;
    hidden.hidden = true;
    auto ended = first;
    ended.placedProp->end = 230;
    auto future = first;
    future.placedProp->start = 231;
    auto gameModel = first;
    gameModel.placedProp->externalObj.clear();
    std::vector<Types::Actor> actors{first, second, hidden, ended, future, gameModel, {}};

    const Types::KeyframeableProperty position(Types::KeyframeablePropertyType::SurfaceDepth, "position",
                                                Types::KeyframeValueType::Vector3, -8192.0f, 8192.0f);
    PropLogic::Keys keys;
    keys[0].emplace_back(position, 400, Types::KeyframeValue(first.position));
    keys[0].emplace_back(position, 440, Types::KeyframeValue(glm::vec3(110.0f, 50.0f, 10.0f)));
    keys[0][0].interpolation = Types::KeyInterpolation::Linear;
    unsigned evaluated = 0;
    const auto evaluate = [&](Types::Actor actor, std::uint32_t tick) {
        assert(tick == 420);
        ++evaluated;
        return actor.id == 818 ? PropLogic::ApplyKeys(actor, keys, tick) : actor;
    };
    const auto placements = ExternalPropSnapshot::Collect(actors, film, 230, 420, evaluate, MathUtils::AnglesToAxis);
    assert(evaluated == 2 && placements.size() == 2);
    assert(first.position.x == 90.0f && placements[0].id == 17 && placements[1].id == 24);
    const auto world = placements[0].transform * glm::vec4(0.18f, -6.0f, 0.0f, 1.0f);
    assert(glm::length(glm::vec3(world) - glm::vec3(112.0f, 50.36f, 10.0f)) < 1e-4f);
    const auto data = ExternalPropSnapshot::Serialize("example", 230, 420, placements, destination);
    assert(data.at("instances").size() == 2 && data.at("actor_tick") == 230 && data.at("timeline_tick") == 420);
    const auto stored = data.at("instances").at(0).at("obj").get<std::string>();
    assert(ExternalPropPath::Resolve(destination, stored) == asset.lexically_normal());
    assert(data["instances"][0]["world_matrix"][0][3] == 100.0f);
    AtomicJsonFile::Write(destination, data);

    actors[0].placedProp->pitch = std::numeric_limits<float>::quiet_NaN();
    try
    {
        (void)ExternalPropSnapshot::Collect(actors, film, 230, 420, evaluate, MathUtils::AnglesToAxis);
        return 2;
    }
    catch (const std::runtime_error&) {}
    std::cout << "PASS native snapshot: inclusive start, exclusive end, visibility, two clocks, keyed pose, "
                 "prop IDs, native matrix/scale, rebased asset path and rejected non-finite transform\n";
}
