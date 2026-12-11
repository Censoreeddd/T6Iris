#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "CampaignPeople.hpp"
#include "CivilianPeople.hpp"
#include "ZombiePeople.hpp"

// The multiplayer game's characters by the maps they are on.
//
// A multiplayer map puts two factions in its match (the game's mp/mapsTable.csv: columns 1 and 2 of the map's row, the
// ones its faction_%s_mp loader reads: the columns further on name the pictures of the map's menu, which for six maps
// are not the factions that fight there), each of five classes, in the look the map's environment gives (snow, sand,
// wet: its column 16). The models' names say all of that: c_<region>_mp_<faction>_<class>[_<look>]_fb. So every model
// has the maps it is a character of, and the character picker can list each map's own, its two factions' ten.
//
// Nothing here knows the game: it is a table, a parser of names and the grouping the picker shows, so a test can run it.
namespace IWXMVM::T6::MapCharacters
{
    struct Faction
    {
        std::string_view table;  // what the game's tables call it
        std::string_view model;  // what its models' names call it
        std::string_view name;   // what the game's menus call it
    };
    // in the game's order (mp/factiontable.csv)
    inline constexpr std::array<Faction, 6> FACTIONS{{
        {"seals", "seal6", "SEALs"},
        {"pla", "pla", "PLA"},
        {"fbi", "fbi", "FBI"},
        {"pmc", "pmc", "SDC"},
        {"isa", "isa", "ISA"},
        {"cd", "cordis", "Cordis Die"},
    }};

    struct WeaponClass
    {
        std::string_view model;
        std::string_view name;
    };
    inline constexpr std::array<WeaponClass, 5> CLASSES{{
        {"assault", "Assault"},
        {"smg", "SMG"},
        {"lmg", "LMG"},
        {"shotgun", "Shotgun"},
        {"sniper", "Sniper"},
    }};

    // What a map's surroundings put its people in: none (the ordinary look), sand (Cove), snow (Downhill and Frost) and
    // wet (Uplink)
    struct Environment
    {
        std::string_view table;  // the map table's name for it, empty for the ordinary
        std::string_view model;  // what ends its models' names ("snw"), empty for the ordinary
    };
    inline constexpr std::array<Environment, 4> ENVIRONMENTS{{
        {"", ""},
        {"sand", "ca"},
        {"snow", "snw"},
        {"wet", "w"},
    }};

    struct Map
    {
        std::string_view ref;   // the name the game gives it ("mp_dockside")
        std::string_view name;  // what its menus call it ("Cargo")
        std::string_view sideA, sideB;  // its factions, by the game's tables' names (allies, axis)
        std::string_view environment;   // by the map table's name
    };
    // in the game's order (mp/mapsTable.csv of the game's patch)
    inline constexpr std::array<Map, 31> MAPS{{
        {"mp_la", "Aftermath", "fbi", "pmc", ""},
        {"mp_dockside", "Cargo", "seals", "pla", ""},
        {"mp_carrier", "Carrier", "seals", "pla", ""},
        {"mp_drone", "Drone", "seals", "pla", ""},
        {"mp_express", "Express", "fbi", "pmc", ""},
        {"mp_hijacked", "Hijacked", "seals", "pmc", ""},
        {"mp_meltdown", "Meltdown", "isa", "cd", ""},
        {"mp_overflow", "Overflow", "isa", "cd", ""},
        {"mp_nightclub", "Plaza", "isa", "pmc", ""},
        {"mp_raid", "Raid", "fbi", "pmc", ""},
        {"mp_slums", "Slums", "isa", "pmc", ""},
        {"mp_village", "Standoff", "seals", "pmc", ""},
        {"mp_turbine", "Turbine", "seals", "cd", ""},
        {"mp_socotra", "Yemen", "isa", "cd", ""},
        {"mp_nuketown_2020", "Nuketown 2025", "seals", "pmc", ""},
        {"mp_downhill", "Downhill", "seals", "pmc", "snow"},
        {"mp_mirage", "Mirage", "seals", "pla", ""},
        {"mp_hydro", "Hydro", "isa", "cd", ""},
        {"mp_skate", "Grind", "fbi", "pmc", ""},
        {"mp_concert", "Encore", "seals", "pmc", ""},
        {"mp_magma", "Magma", "seals", "pla", ""},
        {"mp_vertigo", "Vertigo", "isa", "cd", ""},
        {"mp_studio", "Studio", "fbi", "pmc", ""},
        {"mp_uplink", "Uplink", "seals", "pla", "wet"},
        {"mp_bridge", "Detour", "fbi", "pmc", ""},
        {"mp_castaway", "Cove", "isa", "cd", "sand"},
        {"mp_paintball", "Rush", "fbi", "pmc", ""},
        {"mp_dig", "Dig", "isa", "cd", ""},
        {"mp_frostbite", "Frost", "seals", "pmc", "snow"},
        {"mp_pod", "Pod", "seals", "pla", ""},
        {"mp_takeoff", "Takeoff", "fbi", "pmc", ""},
    }};

    // What a model is: indices into FACTIONS, CLASSES and ENVIRONMENTS
    struct Parsed
    {
        int faction = 0;
        int weaponClass = 0;
        int environment = 0;
        auto operator<=>(const Parsed&) const = default;
    };

    inline int FactionOfTable(std::string_view table)
    {
        for (std::size_t i = 0; i < FACTIONS.size(); ++i)
            if (FACTIONS[i].table == table)
                return static_cast<int>(i);
        return -1;
    }

    inline int EnvironmentOfTable(std::string_view table)
    {
        for (std::size_t i = 0; i < ENVIRONMENTS.size(); ++i)
            if (ENVIRONMENTS[i].table == table)
                return static_cast<int>(i);
        return -1;
    }

    // A multiplayer faction's body: c_usa_mp_seal6_smg_snw_fb is the SEALs' SMG in the snow; none for any other model
    inline std::optional<Parsed> Parse(std::string_view model)
    {
        if (!model.starts_with("c_") || !model.ends_with("_fb") || model.size() < 6)
            return std::nullopt;
        const auto inner = model.substr(2, model.size() - 5);
        std::vector<std::string_view> parts;
        for (std::size_t start = 0; start <= inner.size();)
        {
            const auto end = std::min(inner.find('_', start), inner.size());
            parts.push_back(inner.substr(start, end - start));
            start = end + 1;
        }
        // region, mp, faction, class and perhaps the look
        if ((parts.size() != 4 && parts.size() != 5) || parts[1] != "mp")
            return std::nullopt;
        Parsed parsed;
        const auto faction = std::ranges::find(FACTIONS, parts[2], &Faction::model);
        const auto weaponClass = std::ranges::find(CLASSES, parts[3], &WeaponClass::model);
        if (faction == FACTIONS.end() || weaponClass == CLASSES.end())
            return std::nullopt;
        parsed.faction = static_cast<int>(faction - FACTIONS.begin());
        parsed.weaponClass = static_cast<int>(weaponClass - CLASSES.begin());
        if (parts.size() == 5)
        {
            const auto environment = std::ranges::find(ENVIRONMENTS, parts[4], &Environment::model);
            if (parts[4].empty() || environment == ENVIRONMENTS.end())
                return std::nullopt;
            parsed.environment = static_cast<int>(environment - ENVIRONMENTS.begin());
        }
        return parsed;
    }

    inline const Map* FindMap(std::string_view ref)
    {
        const auto found = std::ranges::find(MAPS, ref, &Map::ref);
        return found != MAPS.end() ? &*found : nullptr;
    }

    // The map a text names, such as an asset's name ("maps/mp/mp_nuketown_2020.d3dbsp"): the one whose name it holds
    // (the longest of them where it holds several); none for a text of none
    inline const Map* FindMapIn(std::string_view text)
    {
        std::string lower(text);
        std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const Map* best = nullptr;
        for (const auto& map : MAPS)
            if (lower.find(map.ref) != std::string::npos && (!best || map.ref.size() > best->ref.size()))
                best = &map;
        return best;
    }

    // who fights on a map and what it is like: "SEALs vs SDC", "SEALs vs SDC, snow"
    inline std::string DescribeSides(const Map& map)
    {
        const auto a = FactionOfTable(map.sideA), b = FactionOfTable(map.sideB);
        auto text = std::format("{} vs {}", a >= 0 ? FACTIONS[a].name : map.sideA, b >= 0 ? FACTIONS[b].name : map.sideB);
        if (!map.environment.empty())
            text += std::format(", {}", map.environment);
        return text;
    }

    struct Entry
    {
        // "map/mp_dockside/c_usa_mp_seal6_smg_fb": the same whichever map the film is on, so a favourite or an actor's
        // character stays what it was ("map/<model>" where the film's map isn't known, which is what the film's own
        // characters were called before)
        std::string id;
        std::string name;   // "SEALs SMG"
        std::string level;  // the map it is on, empty on the film's own
        std::string model;
        bool original = false;    // the game has loaded it itself
        bool multiTeam = false;   // a faction that isn't one of the map's two, which only a multi-team match brings
        bool campaign = false;    // one of the campaign's named people (CampaignPeople), of its mission's level
        bool zombie = false;      // one of the zombies maps' zombies (ZombiePeople), listed under "Zombies"
        bool civilian = false;    // one of the campaign's civilians (CivilianPeople), listed under "Civilians"
        std::string also;         // a campaign person's other mission that has the model too
        std::string look;         // what a zombie or a civilian is made of (its body and what is joined on it)
        std::string zombieMap;    // the map a zombie is of ("Buried")
        std::string civilianPlace;  // where a civilian is from ("Karma")
    };

    struct MapGroup
    {
        std::string ref;
        std::string name;
        std::string sides;
    };

    struct Arrangement
    {
        // the film's map's first (empty level), then the other maps' by their names
        std::vector<Entry> entries;
        // the other maps that have any, in that order
        std::vector<MapGroup> maps;
        // "Hijacked (SEALs vs SDC)", empty when the film's map isn't known
        std::string mapName;
        const Map* current = nullptr;
    };

    // The characters of bodies (every model of the game that can be a character's body, the ones it has loaded and the
    // ones built from the pack) by their maps. current is the film's map (its name, "mp_hijacked"; empty or not one of
    // the maps for none): its own come first as "this map's", with the game's own models among them tagged original and
    // the rest of the game's own after them; where the map isn't known, "this map's" are just the game's own. Every
    // other map follows with its two factions' models, by the maps' names, those with none left out. The campaign's named
    // people (CampaignPeople) that are there come between: each of its mission's map, then the zombies maps' zombies
    // (ZombiePeople), all under one heading, "Zombies", and then the campaign's civilians (CivilianPeople) under
    // "Civilians". A model that isn't one of those or of a multiplayer faction's is listed on the film's map (as
    // before).
    inline Arrangement Arrange(const std::vector<std::string>& bodies,
                               const std::function<bool(std::string_view)>& isOriginal, std::string_view current)
    {
        Arrangement result;
        result.current = FindMap(current);

        std::map<Parsed, std::string> models;
        std::vector<std::string> loose;
        // (the campaign's named people that are there: listed with their missions, not loose on the film's map)
        std::set<std::string, std::less<>> campaignBodies, zombieBodies, civilianBodies;
        for (const auto& body : bodies)
        {
            if (const auto parsed = Parse(body))
                models.emplace(*parsed, body);
            else if (CampaignPeople::Find(body))
                campaignBodies.insert(body);
            else if (ZombiePeople::Find(body))
                zombieBodies.insert(body);
            else if (CivilianPeople::Find(body))
                civilianBodies.insert(body);
            else
                loose.push_back(body);
        }

        const auto ownOf = [](const Map& map) {
            std::vector<Parsed> own;
            const int environment = EnvironmentOfTable(map.environment);
            if (environment < 0)
                return own;
            for (const auto side : {map.sideA, map.sideB})
            {
                const int faction = FactionOfTable(side);
                if (faction < 0)
                    continue;
                for (std::size_t weaponClass = 0; weaponClass < CLASSES.size(); ++weaponClass)
                    own.push_back({faction, static_cast<int>(weaponClass), environment});
            }
            return own;
        };
        // what no map has as its own: the other factions' models of the multi-team zones of snow and wet maps
        std::set<Parsed> ownOfAny;
        for (const auto& map : MAPS)
            for (const auto& key : ownOf(map))
                ownOfAny.insert(key);

        // (map is the map it is listed under, empty on the film's own, whose id carries the film's map all the same)
        const auto entry = [&](const Parsed& key, const std::string& model, std::string_view map, bool multiTeam) {
            Entry made;
            made.model = model;
            const std::string_view idMap = map.empty() && result.current ? result.current->ref : map;
            made.id = idMap.empty() ? "map/" + model : std::format("map/{}/{}", idMap, model);
            made.name = std::format("{} {}{}", FACTIONS[key.faction].name, CLASSES[key.weaponClass].name,
                                    multiTeam ? " (multi-team)" : "");
            made.level = std::string(map);
            made.original = isOriginal(model);
            made.multiTeam = multiTeam;
            return made;
        };
        const auto looseEntry = [&](const std::string& model) {
            Entry made;
            made.model = model;
            made.id = "map/" + model;
            made.name = model;
            made.original = isOriginal(model);
            return made;
        };

        if (const auto* map = result.current)
        {
            const int environment = EnvironmentOfTable(map->environment);
            std::set<Parsed> shown;
            for (const auto& key : ownOf(*map))
                if (const auto found = models.find(key); found != models.end())
                {
                    result.entries.push_back(entry(key, found->second, "", false));
                    shown.insert(key);
                }
            // (what the game loaded for the map besides its two factions', and this environment's other factions' that
            // the pack has)
            for (const auto& [key, model] : models)
                if (!shown.contains(key) &&
                    (isOriginal(model) || (!ownOfAny.contains(key) && key.environment == environment)))
                    result.entries.push_back(entry(key, model, "", true));
            for (const auto& model : loose)
                result.entries.push_back(looseEntry(model));
            result.mapName = std::format("{} ({})", map->name, DescribeSides(*map));
        }
        else
        {
            // (no map known: the game's own models, whatever map they are of)
            for (const auto& [key, model] : models)
                if (isOriginal(model))
                    result.entries.push_back(entry(key, model, "", false));
            for (const auto& model : loose)
                result.entries.push_back(looseEntry(model));
        }

        // The campaign's named people by their missions, the 1980s' first, right after the film's own map: a mission
        // that has none of its people there is left out. A mission is a map of its own ("Angola", whose sides are
        // "Campaign"); the character browser lists them all under one "Campaign" heading, naming each for its mission.
        for (const auto& mission : CampaignPeople::MISSIONS)
        {
            std::vector<Entry> list;
            for (const auto& person : CampaignPeople::PEOPLE)
            {
                if (person.mission != mission.ref || !campaignBodies.contains(person.model))
                    continue;
                Entry made;
                made.model = std::string(person.model);
                made.id = std::format("campaign/{}/{}", mission.ref, person.model);
                made.name = std::string(person.name);
                made.level = std::format("campaign/{}", mission.ref);
                made.original = isOriginal(person.model);
                made.campaign = true;
                made.also = std::string(person.also);
                list.push_back(std::move(made));
            }
            if (list.empty())
                continue;
            result.maps.push_back({std::format("campaign/{}", mission.ref), std::string(mission.name), "Campaign"});
            for (auto& each : list)
                result.entries.push_back(std::move(each));
        }

        // The zombies of the zombies maps under one heading, "Zombies", in the order the maps came out in (a zombie's
        // name says its map): none of them there leaves the heading out. Its id keeps the map: "zombies/buried/<model>".
        {
            std::vector<Entry> list;
            for (const auto& zombieMap : ZombiePeople::MAPS)
                for (const auto& person : ZombiePeople::PEOPLE)
                {
                    if (person.map != zombieMap.ref || !zombieBodies.contains(person.model))
                        continue;
                    Entry made;
                    made.model = std::string(person.model);
                    made.id = std::format("zombies/{}/{}", zombieMap.ref, person.model);
                    made.name = std::string(person.name);
                    made.level = "zombies";
                    made.original = isOriginal(person.model);
                    made.zombie = true;
                    made.look = std::string(person.look);
                    made.zombieMap = std::string(zombieMap.name);
                    list.push_back(std::move(made));
                }
            if (!list.empty())
            {
                result.maps.push_back({"zombies", "Zombies", ""});
                for (auto& each : list)
                    result.entries.push_back(std::move(each));
            }
        }

        // The campaign's civilians under one heading, "Civilians", by the places they are from (the order of the table's
        // places, each place's people in the table's order); none of them there leaves the heading out. Its id keeps the
        // place: "civilians/karma/<model>".
        {
            std::vector<Entry> list;
            for (const auto& place : CivilianPeople::PLACES)
                for (const auto& person : CivilianPeople::PEOPLE)
                {
                    if (person.place != place.ref || !civilianBodies.contains(person.model))
                        continue;
                    Entry made;
                    made.model = std::string(person.model);
                    made.id = std::format("civilians/{}/{}", place.ref, person.model);
                    made.name = std::string(person.name);
                    made.level = "civilians";
                    made.original = isOriginal(person.model);
                    made.civilian = true;
                    made.look = std::string(person.look);
                    made.civilianPlace = std::string(place.name);
                    list.push_back(std::move(made));
                }
            if (!list.empty())
            {
                result.maps.push_back({"civilians", "Civilians", ""});
                for (auto& each : list)
                    result.entries.push_back(std::move(each));
            }
        }

        std::vector<const Map*> others;
        for (const auto& map : MAPS)
            if (&map != result.current)
                others.push_back(&map);
        std::ranges::sort(others, {}, [](const Map* map) { return map->name; });
        for (const auto* map : others)
        {
            const int environment = EnvironmentOfTable(map->environment);
            std::vector<Entry> list;
            std::set<Parsed> shown;
            for (const auto& key : ownOf(*map))
                if (const auto found = models.find(key); found != models.end())
                {
                    list.push_back(entry(key, found->second, map->ref, false));
                    shown.insert(key);
                }
            for (const auto& [key, model] : models)
                if (!shown.contains(key) && !ownOfAny.contains(key) && key.environment == environment)
                    list.push_back(entry(key, model, map->ref, true));
            if (list.empty())
                continue;
            result.maps.push_back({std::string(map->ref), std::string(map->name), DescribeSides(*map)});
            for (auto& each : list)
                result.entries.push_back(std::move(each));
        }
        return result;
    }
}  // namespace IWXMVM::T6::MapCharacters
