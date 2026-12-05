#include "StdInclude.hpp"
#include "Components/ActorCueSheet.hpp"
#include <cassert>
#include <iostream>

using namespace IWXMVM;
using namespace IWXMVM::Components;

int main(int argc, char** argv)
{
    assert(argc == 2);
    const std::filesystem::path output = std::filesystem::path(argv[1]) / "Cue sheet.json";
    Types::Actor actor;
    actor.id = 9;
    actor.name = "Actor \"B\"";
    actor.weapon = "example_weapon";
    Types::ActorEvent fire;
    fire.tick = 90;
    fire.id = 8;
    fire.shots = 4;
    fire.interval = 10;
    fire.tracers = false;
    actor.events.push_back(fire);
    Types::Actor other;
    other.id = 10;
    Types::ActorEvent fx;
    fx.tick = 105;
    fx.id = 4;
    fx.type = Types::ActorEventType::Effect;
    fx.tag = "j_spine4";
    fx.effect = "fx/example";
    other.events.push_back(fx);
    // A 20 ms frozen span holds actors at actor tick 100, so an event at 105 is at timeline tick 125.
    std::vector<Types::FrozenSpan> spans(1);
    spans[0].worldTick = 100;
    spans[0].length = 20;
    spans[0].actorsMove = false;
    auto sheet = ActorCueSheet::Build("sample", {actor, other}, spans, 100, 130);
    const auto& cues = sheet.at("cues");
    assert(cues.size() == 3 && cues.at(0).at("shot") == 2 && cues.at(2).at("shot") == 3);
    assert(cues.at(0).at("offset_ms") == 0 && cues.at(2).at("offset_ms") == 30);
    assert(cues.at(0).at("tracer_requested") == false && cues.at(2).at("actor_tick") == 110);
    assert(cues.at(1).at("event") == "Effect" && cues.at(1).at("offset_ms") == 25);
    assert(cues.at(1).at("bone") == fx.tag && cues.at(1).at("effect") == fx.effect);
    assert(!cues.at(1).contains("shot"));
    assert(ActorCueSheet::Build("sample", {actor}, spans, 101, 119).at("cues").empty());
    assert(ActorCueSheet::Build("sample", {}, {}, 100, 130).at("cues").empty());
    spans[0].actorsMove = true;
    assert(ActorCueSheet::Build("sample", {other}, spans, 100, 110)["cues"][0]["timeline_tick"] == 105);
    actor.events[0].shots = UINT32_MAX;
    actor.events[0].interval = UINT32_MAX;
    assert(ActorCueSheet::Build("long interval", {actor}, {}, 0, UINT32_MAX)["cues"].size() == 1);
    actor.events[0].interval = 1;
    assert(ActorCueSheet::Build("late range", {actor}, {}, UINT32_MAX, UINT32_MAX)["cues"][0]["timeline_tick"] == UINT32_MAX);
    ActorCueSheet::Write(output, sheet);
    std::ifstream file(output);
    assert(nlohmann::json::parse(file) == sheet);
    file.close();
    ActorCueSheet::Write(output, {{"updated", true}});
    std::ifstream replacement(output);
    assert(nlohmann::json::parse(replacement).at("updated") == true);
    replacement.close();
    const auto occupied = output.parent_path() / "directory";
    std::filesystem::create_directory(occupied);
    bool failed = false;
    try { ActorCueSheet::Write(occupied, sheet); }
    catch (const std::filesystem::filesystem_error&) { failed = true; }
    assert(failed && std::filesystem::is_directory(occupied));
    assert(!std::filesystem::exists(output.parent_path() / ".iris-cue-write-0"));
    std::cout << "Actor cues passed native timing, burst, serialization and file replacement checks.\n";
}
