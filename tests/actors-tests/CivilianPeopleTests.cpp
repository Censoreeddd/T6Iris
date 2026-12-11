#include "StdInclude.hpp"
#include "Test.hpp"

#include <set>

#include "../../t6/src/MapCharacters.hpp"

using namespace IWXMVM::T6;

namespace
{
    // what the plugin's Classify (Props.cpp) calls a model by its name: gear and heads aren't full bodies
    bool IsFullBodyName(std::string_view name)
    {
        constexpr std::array GEAR{"headgear", "headwear", "hat",    "helmet", "beret", "cap",  "gasmask",
                                  "goggle",   "hood",     "bandana", "glasses", "gear", "mask", "beanie"};
        if (std::ranges::any_of(GEAR, [&](const char* part) { return name.find(part) != std::string_view::npos; }))
            return false;
        if (name.find("head") != std::string_view::npos)
            return false;
        return name.ends_with("_fb");
    }

    // what its IsCharacterModel leaves out
    bool IsCharacterName(std::string_view name)
    {
        constexpr std::array SKIP{"_g_", "gib", "viewmodel", "viewhands", "_vm_", "_arms", "_viewarms"};
        return name.starts_with("c_") && std::ranges::none_of(SKIP, [&](const char* part) {
                   return name.find(part) != std::string_view::npos;
               });
    }
}  // namespace

TEST("civilians: every model is a full body the character list takes, listed once, in a place of the table")
{
    std::set<std::string_view> seen, names;
    for (const auto& person : CivilianPeople::PEOPLE)
    {
        CHECK(IsCharacterName(person.model));
        CHECK(IsFullBodyName(person.model));
        CHECK(seen.insert(person.model).second);
        CHECK(names.insert(person.name).second);
        CHECK(CivilianPeople::FindPlace(person.place) != nullptr);
        CHECK(!person.look.empty());
        // not a model another table has, nor a multiplayer faction's
        CHECK(CampaignPeople::Find(person.model) == nullptr);
        CHECK(ZombiePeople::Find(person.model) == nullptr);
        CHECK(!MapCharacters::Parse(person.model).has_value());
        CHECK(CivilianPeople::Find(person.model) == &person);
    }
    CHECK(CivilianPeople::Find("c_usa_mp_seal6_smg_fb") == nullptr);
    CHECK(CivilianPeople::PEOPLE.size() == 142);
    // each place has people, and a place's people are together, in the places' order
    std::size_t at = 0;
    for (const auto& place : CivilianPeople::PLACES)
    {
        std::size_t count = 0;
        while (at < CivilianPeople::PEOPLE.size() && CivilianPeople::PEOPLE[at].place == place.ref)
            ++at, ++count;
        CHECK(count > 0);
    }
    CHECK(at == CivilianPeople::PEOPLE.size());
}

TEST("civilians: the arrangement lists those the packs built under one level, by place, and no others")
{
    // the film is on a map; the models the game has are its own, and some of the packs are built
    const auto firstOf = [](std::string_view place) -> const CivilianPeople::Person& {
        return *std::ranges::find(CivilianPeople::PEOPLE, place, &CivilianPeople::Person::place);
    };
    const auto& nicaragua = CivilianPeople::PEOPLE.front();
    const auto& panama = firstOf("panama");
    const auto& karma = firstOf("karma");
    const auto& monsoon = CivilianPeople::PEOPLE.back();
    CHECK(nicaragua.place == "nicaragua");
    CHECK(monsoon.place == "monsoon");
    const std::vector<std::string> bodies{
        "c_usa_mp_seal6_smg_fb",
        std::string(monsoon.model),  // (the last place's first, to see the table's order win)
        std::string(karma.model),
        std::string(nicaragua.model),
        std::string(panama.model),
        "c_pan_civ_male_body9_9_fb",  // (not in the table: loose on the film's map)
    };
    const auto arranged = MapCharacters::Arrange(
        bodies, [](std::string_view model) { return model == "c_usa_mp_seal6_smg_fb"; }, "mp_dockside");
    std::vector<const MapCharacters::Entry*> civilians;
    std::vector<std::string> loose;
    for (const auto& entry : arranged.entries)
    {
        if (entry.civilian)
            civilians.push_back(&entry);
        else if (entry.level.empty() && entry.model.starts_with("c_pan_civ"))
            loose.push_back(entry.model);
    }
    CHECK(civilians.size() == 4);
    CHECK(loose.size() == 1);
    // the table's order: Nicaragua's first (the place order), Monsoon's last
    CHECK(civilians[0]->model == nicaragua.model);
    CHECK(civilians[1]->model == panama.model);
    CHECK(civilians[2]->model == karma.model);
    CHECK(civilians[3]->model == monsoon.model);
    for (const auto* entry : civilians)
    {
        CHECK(entry->level == "civilians");
        CHECK(!entry->original);
        CHECK(!entry->campaign && !entry->zombie);
        CHECK(entry->id.starts_with("civilians/"));
        CHECK(entry->id.ends_with("/" + entry->model));
        CHECK(!entry->name.empty());
        CHECK(!entry->look.empty());
        CHECK(!entry->civilianPlace.empty());
    }
    CHECK(civilians[2]->id == "civilians/karma/" + civilians[2]->model);
    CHECK(civilians[2]->civilianPlace == "Karma");
    CHECK(civilians[3]->id == "civilians/monsoon/" + civilians[3]->model);
    CHECK(civilians[3]->civilianPlace == "Monsoon");
    // one heading for all of them, listed once
    const auto heading = std::ranges::count_if(arranged.maps, [](const auto& map) { return map.ref == "civilians"; });
    CHECK(heading == 1);
    for (const auto& map : arranged.maps)
        if (map.ref == "civilians")
        {
            CHECK(map.name == "Civilians");
            CHECK(map.sides.empty());
        }

    // none of them built: no heading
    const auto none = MapCharacters::Arrange({"c_usa_mp_seal6_smg_fb"}, [](std::string_view) { return false; }, "mp_dockside");
    CHECK(std::ranges::none_of(none.maps, [](const auto& map) { return map.ref == "civilians"; }));
}
