#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/CharacterBrowserLogic.hpp"

using namespace IWXMVM;
using namespace IWXMVM::Components::CharacterBrowserLogic;
using Kind = Types::Character::Kind;

namespace
{
    Types::Character Make(std::string id, std::string name, std::string level = {}, Kind kind = Kind::Human,
                          bool original = false)
    {
        Types::Character character;
        character.id = std::move(id);
        character.name = std::move(name);
        character.level = std::move(level);
        character.kind = kind;
        character.original = original;
        return character;
    }

    // a game's levels as BO2's plugin lists them: the multiplayer maps by who fights there, the campaign's missions
    // by their name, and Zombies without a group
    std::vector<Pack> Levels()
    {
        return {
            {.name = "mp_plaza", .displayName = "Plaza", .group = "ISA vs SDC"},
            {.name = "mp_cove", .displayName = "Cove", .group = "SEALs vs PLA"},
            {.name = "angola", .displayName = "Angola", .group = "Campaign"},
            {.name = "panama", .displayName = "Panama", .group = "Campaign"},
            {.name = "zombies", .displayName = "Zombies", .group = ""},
        };
    }

    // the catalog in the order the plugin gives it: the film's map's own, its dogs and killstreaks, then the others
    std::vector<Types::Character> Catalog()
    {
        return {
            Make("map/isa_assault", "ISA Assault", "", Kind::Human, true),
            Make("map/isa_smg", "ISA SMG", "", Kind::Human, true),
            Make("map/dog", "Dog", "", Kind::Dog, true),
            Make("map/rc_xd", "RC-XD", "", Kind::Killstreak),
            Make("mp_cove/seals_assault", "SEALs Assault", "mp_cove"),
            Make("mp_plaza/isa_assault", "ISA Assault", "mp_plaza"),
            Make("angola/woods", "Woods", "angola"),
            Make("angola/woods_burnt", "Woods", "angola"),
            Make("angola/savimbi", "Savimbi", "angola"),
            Make("panama/mason", "Mason", "panama"),
            Make("zombies/nuked/civilian", "Nuketown civilian zombie", "zombies", Kind::Zombie),
            Make("zombies/transit/miner", "Tranzit miner zombie", "zombies", Kind::Zombie),
        };
    }

    std::vector<Types::Character> WithBurnt()
    {
        auto characters = Catalog();
        characters[7].burntOf = "angola/woods";
        return characters;
    }

    std::vector<std::string> Names(const Listing& listing)
    {
        std::vector<std::string> names;
        for (const auto& row : listing.shown)
            names.push_back(row.character->name);
        return names;
    }

    const auto NO_FAVORITES = [](std::string_view) { return false; };
}  // namespace

TEST("the headings: the map's own, the killstreaks, the campaign's and the multiplayer maps' as one each")
{
    const auto levels = Levels();
    CHECK(GetHeading(Make("a", "A"), levels, "Plaza (ISA vs SDC)") == "This map: Plaza (ISA vs SDC)");
    CHECK(GetHeading(Make("a", "A"), levels, "") == "This map");
    CHECK(GetHeading(Make("a", "A", "", Kind::Dog), levels, "") == "This map");
    CHECK(GetHeading(Make("a", "A", "", Kind::Killstreak), levels, "Plaza") == "Killstreaks");
    // every mission of the campaign is under the one heading
    CHECK(GetHeading(Make("a", "A", "angola"), levels, "x") == "Campaign");
    CHECK(GetHeading(Make("a", "A", "panama"), levels, "x") == "Campaign");
    // and so is every multiplayer map, where all are shown (everything, the favourites, another category)...
    CHECK(GetHeading(Make("a", "A", "mp_plaza"), levels, "x") == "Multiplayer");
    CHECK(GetHeading(Make("a", "A", "mp_cove"), levels, "x", "Favorites") == "Multiplayer");
    CHECK(GetHeading(Make("a", "A", "mp_cove"), levels, "x", "All") == "Multiplayer");
    // ...but in the view of their own category, a heading for each map with who fights there
    CHECK(GetHeading(Make("a", "A", "mp_plaza"), levels, "x", "Multiplayer") == "Plaza (ISA vs SDC)");
    CHECK(GetHeading(Make("a", "A", "mp_cove"), levels, "x", "Multiplayer") == "Cove (SEALs vs PLA)");
    // (the others are the same in every view)
    CHECK(GetHeading(Make("a", "A", "angola"), levels, "x", "Multiplayer") == "Campaign");
    CHECK(GetHeading(Make("a", "A"), levels, "", "Multiplayer") == "This map");
    CHECK(GetHeading(Make("a", "A", "zombies", Kind::Zombie), levels, "x", "Multiplayer") == "Zombies");
    // (no group, no brackets)
    CHECK(GetHeading(Make("a", "A", "zombies", Kind::Zombie), levels, "x") == "Zombies");
    // a level the catalog doesn't list: its name
    CHECK(GetHeading(Make("a", "A", "mp_unknown"), levels, "x") == "mp_unknown");
}

TEST("the rows' names: the campaign's with their mission, the multiplayer maps' with their map where all are shown")
{
    const auto levels = Levels();
    CHECK(GetRowName(Make("a", "Woods", "angola"), levels) == "Woods (Angola)");
    CHECK(GetRowName(Make("a", "Woods", "angola"), levels, "Campaign") == "Woods (Angola)");
    CHECK(GetRowName(Make("a", "Woods (military casual)", "panama"), levels) == "Woods (military casual) (Panama)");
    CHECK(GetRowName(Make("a", "ISA Assault", "mp_plaza"), levels) == "ISA Assault (Plaza)");
    CHECK(GetRowName(Make("a", "ISA Assault", "mp_plaza"), levels, "Favorites") == "ISA Assault (Plaza)");
    // (in the view of their own category each map has its heading)
    CHECK(GetRowName(Make("a", "ISA Assault", "mp_plaza"), levels, "Multiplayer") == "ISA Assault");
    CHECK(GetRowName(Make("a", "ISA Assault"), levels) == "ISA Assault");
    CHECK(GetRowName(Make("a", "Dog", "", Kind::Dog), levels) == "Dog");
    CHECK(GetRowName(Make("a", "Nuketown zombie", "zombies", Kind::Zombie), levels) == "Nuketown zombie");
    CHECK(GetRowName(Make("a", "A", "mp_unknown"), levels) == "A");
}

TEST("the categories: the map's own, killstreaks, campaign, multiplayer, and a level without a group by its name")
{
    const auto levels = Levels();
    CHECK(GetCategory(Make("a", "A"), levels) == "This map");
    CHECK(GetCategory(Make("a", "A", "", Kind::Dog), levels) == "This map");
    CHECK(GetCategory(Make("a", "A", "", Kind::Killstreak), levels) == "Killstreaks");
    CHECK(GetCategory(Make("a", "A", "angola"), levels) == "Campaign");
    CHECK(GetCategory(Make("a", "A", "mp_plaza"), levels) == "Multiplayer");
    CHECK(GetCategory(Make("a", "A", "mp_cove"), levels) == "Multiplayer");
    CHECK(GetCategory(Make("a", "A", "zombies", Kind::Zombie), levels) == "Zombies");
    // a game that groups its Zombies maps as such (Black Ops)
    const std::vector<Pack> blackOps{{.name = "kino", .displayName = "Kino der Toten", .group = "Zombies"}};
    CHECK(GetCategory(Make("a", "A", "kino", Kind::Zombie), blackOps) == "Zombies");
    CHECK(GetCategory(Make("a", "A", "mp_unknown"), levels) == "mp_unknown");
}

TEST("a search: every word, in the name, its level, the model, the heading, what it is and the tag original")
{
    const auto levels = Levels();
    const auto matches = [&](const Types::Character& character, std::string_view filter) {
        return Matches(character, levels, GetHeading(character, levels, "Plaza"), GetWords(filter));
    };
    const auto woods = Make("angola/c_usa_woods_fb", "Woods", "angola");
    CHECK(matches(woods, ""));
    CHECK(matches(woods, "   "));
    CHECK(matches(woods, "woods"));
    CHECK(matches(woods, "WOODS"));
    // (the mission, though the heading is the campaign's)
    CHECK(matches(woods, "angola"));
    CHECK(matches(woods, "campaign"));
    CHECK(matches(woods, "c_usa_woods"));
    CHECK(matches(woods, "woods camp"));
    CHECK(matches(woods, "  camp   woods "));
    CHECK(matches(woods, "angola woods"));
    CHECK(!matches(woods, "woods panama"));
    CHECK(!matches(woods, "mason"));
    CHECK(!matches(woods, "original"));
    CHECK(matches(Make("map/a", "ISA Assault", "", Kind::Human, true), "original"));
    CHECK(matches(Make("map/a", "ISA Assault", "", Kind::Human, true), "plaza"));
    CHECK(matches(Make("z/a", "Miner", "zombies", Kind::Zombie), "zombie"));
    CHECK(matches(Make("map/dog", "Dog", "", Kind::Dog), "dog"));
    CHECK(!matches(woods, "zombie"));
    // (a zombie's heading says Zombies, and what it is says it too)
    CHECK(GetWords("Plaza  ISA").size() == 2);
    CHECK(GetWords("Plaza  ISA")[0] == "plaza");
    CHECK(GetWords("").empty());
}

TEST("the listing: the categories in order with what a search finds in each, and the twins left out")
{
    const auto characters = WithBurnt();
    const auto listing = GetListing(characters, Levels(), "Plaza (ISA vs SDC)", {}, NO_FAVORITES);
    std::vector<std::string> names;
    for (const auto& category : listing.categories)
        names.push_back(category.name);
    CHECK((names == std::vector<std::string>{"This map", "Killstreaks", "Zombies", "Campaign", "Multiplayer"}));
    // (the charred twin of Woods is not listed)
    CHECK(listing.all == 11);
    CHECK(listing.shown.size() == 11);
    const auto count = [&](std::string_view name) {
        const auto it = std::ranges::find(listing.categories, name, &Listing::Category::name);
        return it == listing.categories.end() ? 999 : static_cast<int>(it->count);
    };
    CHECK(count("This map") == 3);
    CHECK(count("Killstreaks") == 1);
    CHECK(count("Zombies") == 2);
    CHECK(count("Campaign") == 3);
    CHECK(count("Multiplayer") == 2);

    // a search counts what it finds in each, and keeps the categories (with none)
    const auto searched = GetListing(characters, Levels(), "Plaza", {.filter = "zombie"}, NO_FAVORITES);
    CHECK(searched.all == 2);
    CHECK(searched.categories.size() == 5);
    CHECK(searched.categories[2].name == "Zombies");
    CHECK(searched.categories[2].count == 2);
    CHECK(searched.categories[3].count == 0);
    CHECK(searched.shown.size() == 2);
}

TEST("the listing: the campaign is one section, its missions found by a search")
{
    const auto characters = WithBurnt();
    const auto levels = Levels();
    const auto campaign = GetListing(characters, levels, "Plaza", {.category = "Campaign"}, NO_FAVORITES);
    CHECK((Names(campaign) == std::vector<std::string>{"Woods", "Savimbi", "Mason"}));
    // one heading for all of them: no heading for each mission
    CHECK((campaign.fromHeadings == std::vector<std::string>{"Campaign"}));
    for (const auto& row : campaign.shown)
        CHECK(row.heading == 0);

    // (a mission by name: the search finds its people, which are under Campaign all the same)
    const auto angola = GetListing(characters, levels, "Plaza", {.filter = "angola"}, NO_FAVORITES);
    CHECK((Names(angola) == std::vector<std::string>{"Woods", "Savimbi"}));
    CHECK((angola.fromHeadings == std::vector<std::string>{"Campaign"}));
    const auto panama = GetListing(characters, levels, "Plaza", {.filter = "panama", .category = "Campaign"},
                                   NO_FAVORITES);
    CHECK((Names(panama) == std::vector<std::string>{"Mason"}));
    // (and a search for "campaign" finds all of its people)
    CHECK(GetListing(characters, levels, "Plaza", {.filter = "campaign"}, NO_FAVORITES).all == 3);
}

TEST("the listing: the multiplayer maps are one section where all are shown, and a section for each in their own")
{
    const auto characters = WithBurnt();
    const auto levels = Levels();
    // everything: one heading for all of the maps, last (the campaign's the one before it)
    const auto all = GetListing(characters, levels, "Plaza", {}, NO_FAVORITES);
    CHECK(all.fromHeadings.back() == "Multiplayer");
    CHECK(all.shown[all.shown.size() - 1].heading == all.fromHeadings.size() - 1);
    CHECK(all.shown[all.shown.size() - 2].heading == all.fromHeadings.size() - 1);
    CHECK(all.shown[all.shown.size() - 3].heading == all.fromHeadings.size() - 2);
    // that one shown alone: both maps' people
    const auto alone = GetListing(characters, levels, "Plaza", {.from = "Multiplayer"}, NO_FAVORITES);
    CHECK((Names(alone) == std::vector<std::string>{"SEALs Assault", "ISA Assault"}));
    CHECK(alone.from == "Multiplayer");

    // their own category: a section for each map, with who fights there
    const auto own = GetListing(characters, levels, "Plaza", {.category = "Multiplayer"}, NO_FAVORITES);
    CHECK((own.fromHeadings == std::vector<std::string>{"Cove (SEALs vs PLA)", "Plaza (ISA vs SDC)"}));
    // (the one of the view of everything is not one of them)
    const auto elsewhere = GetListing(characters, levels, "Plaza", {.category = "Multiplayer", .from = "Multiplayer"},
                                      NO_FAVORITES);
    CHECK(elsewhere.from.empty());
    CHECK(elsewhere.shown.size() == 2);

    // a search is the same in every view, and finds the maps' people by who fights there
    for (const std::string_view category : {"All", "Favorites", "Multiplayer"})
    {
        const auto view = [&](std::string_view filter) {
            return GetListing(characters, levels, "Plaza", {.filter = std::string(filter), .category = std::string(category)},
                              NO_FAVORITES);
        };
        CHECK(view("multiplayer").all == 2);
        CHECK(view("seals vs pla").all == 1);
        CHECK(view("isa vs sdc").all == 1);
        CHECK(view("cove").all == 1);
        // (Plaza: the film's map's own three, and the multiplayer map's one)
        CHECK(view("plaza").all == 4);
        CHECK(view("campaign").all == 3);
        CHECK(view("multiplayer").categories.size() == 5);
    }
}

TEST("the listing: a category, the favourites, and a heading shown alone")
{
    const auto characters = WithBurnt();
    const auto levels = Levels();
    const auto favorite = [](std::string_view id) {
        return id == "angola/savimbi" || id == "zombies/transit/miner" || id == "mp_cove/seals_assault";
    };

    const auto maps = GetListing(characters, levels, "Plaza", {.category = "Multiplayer"}, favorite);
    CHECK((Names(maps) == std::vector<std::string>{"SEALs Assault", "ISA Assault"}));
    // the headings the list offers, and the heading each row is under
    CHECK((maps.fromHeadings == std::vector<std::string>{"Cove (SEALs vs PLA)", "Plaza (ISA vs SDC)"}));
    CHECK(maps.shown[0].heading == 0);
    CHECK(maps.shown[1].heading == 1);
    CHECK(maps.favorites == 3);
    CHECK(maps.all == 11);

    const auto plaza = GetListing(characters, levels, "Plaza",
                                  {.category = "Multiplayer", .from = "Plaza (ISA vs SDC)"}, favorite);
    CHECK((Names(plaza) == std::vector<std::string>{"ISA Assault"}));
    CHECK(plaza.from == "Plaza (ISA vs SDC)");
    // (the row keeps its heading's number)
    CHECK(plaza.shown[0].heading == 1);

    // a heading of another category is none
    const auto elsewhere = GetListing(characters, levels, "Plaza",
                                      {.category = "Multiplayer", .from = "Zombies"}, favorite);
    CHECK(elsewhere.from.empty());
    CHECK(elsewhere.shown.size() == 2);

    const auto favorites = GetListing(characters, levels, "Plaza", {.category = "Favorites"}, favorite);
    // (Zombies' before the campaign's, and the multiplayer maps' last, as the categories go; their map's heading is
    // the one of the view of everything: Multiplayer)
    CHECK((Names(favorites) == std::vector<std::string>{"Tranzit miner zombie", "Savimbi", "SEALs Assault"}));
    CHECK((favorites.fromHeadings == std::vector<std::string>{"Zombies", "Campaign", "Multiplayer"}));

    // a search within the favourites
    const auto found = GetListing(characters, levels, "Plaza", {.filter = "sav", .category = "Favorites"}, favorite);
    CHECK((Names(found) == std::vector<std::string>{"Savimbi"}));
    CHECK(found.favorites == 1);

    // the map's own: its heading says the map
    const auto own = GetListing(characters, levels, "Plaza (ISA vs SDC)", {.category = "This map"}, favorite);
    CHECK(own.shown.size() == 3);
    CHECK((own.fromHeadings == std::vector<std::string>{"This map: Plaza (ISA vs SDC)"}));
}

TEST("the listing: All goes by the categories' order, each one's characters in the catalog's")
{
    const auto characters = WithBurnt();
    const auto all = GetListing(characters, Levels(), "Plaza (ISA vs SDC)", {}, NO_FAVORITES);
    CHECK((Names(all) == std::vector<std::string>{"ISA Assault", "ISA SMG", "Dog", "RC-XD", "Nuketown civilian zombie",
                                                  "Tranzit miner zombie", "Woods", "Savimbi", "Mason",
                                                  "SEALs Assault", "ISA Assault"}));
    // the headings go with them, in the order they come: the campaign's missions are one, and so are the maps
    CHECK((all.fromHeadings == std::vector<std::string>{"This map: Plaza (ISA vs SDC)", "Killstreaks", "Zombies",
                                                        "Campaign", "Multiplayer"}));
    for (std::size_t i = 1; i < all.shown.size(); ++i)
        CHECK(all.shown[i].heading >= all.shown[i - 1].heading);
}

TEST("the listing: for the Players tab, only people")
{
    const auto characters = WithBurnt();
    const auto listing = GetListing(characters, Levels(), "Plaza", {.peopleOnly = true}, NO_FAVORITES);
    CHECK(listing.all == 9);
    for (const auto& row : listing.shown)
        CHECK(row.character->kind != Kind::Dog && row.character->kind != Kind::Killstreak);
    std::vector<std::string> names;
    for (const auto& category : listing.categories)
        names.push_back(category.name);
    // (no killstreaks category)
    CHECK((names == std::vector<std::string>{"This map", "Zombies", "Campaign", "Multiplayer"}));
}

TEST("the listing: an empty catalog, and a catalog whose levels aren't listed")
{
    const auto none = GetListing({}, {}, "", {}, NO_FAVORITES);
    CHECK(none.all == 0);
    CHECK(none.shown.empty());
    CHECK(none.categories.empty());
    // a character of a level the game doesn't list is under the level's name
    const std::vector<Types::Character> unlisted{Make("x/a", "A", "mp_nowhere")};
    const auto listing = GetListing(unlisted, {}, "", {}, nullptr);
    CHECK(listing.shown.size() == 1);
    CHECK(listing.categories.size() == 1);
    CHECK(listing.categories[0].name == "mp_nowhere");
    CHECK(listing.favorites == 0);
}

TEST("the listing: the campaign's civilians are a category of their own, after the zombies and before the campaign")
{
    // BO2's plugin lists the civilians as a level without a group, as it does the zombies: "civilians/<place>/<model>"
    auto levels = Levels();
    levels.push_back({.name = "civilians", .displayName = "Civilians", .group = ""});
    // (the order the plugin gives: the map's own, the campaign's missions, the zombies, the civilians, the maps)
    const std::vector<Types::Character> characters{
        Make("map/isa_assault", "ISA Assault", "", Kind::Human, true),
        Make("campaign/angola/savimbi", "Savimbi", "angola"),
        Make("zombies/transit/miner", "Tranzit miner zombie", "zombies", Kind::Zombie),
        Make("civilians/panama/c_pan_civ_male_body1_1_h1_fb", "Panama man 1", "civilians"),
        Make("civilians/karma/c_mul_civ_club_long_dress1_1_h1_fb", "Karma club woman 1", "civilians"),
        Make("mp_cove/seals_assault", "SEALs Assault", "mp_cove"),
    };
    CHECK(GetCategory(characters[3], levels) == "Civilians");
    CHECK(GetHeading(characters[3], levels, "Plaza") == "Civilians");
    CHECK(GetRowName(characters[3], levels) == "Panama man 1");
    const auto all = GetListing(characters, levels, "Plaza", {}, NO_FAVORITES);
    std::vector<std::string> categories;
    for (const auto& category : all.categories)
        categories.push_back(category.name);
    CHECK((categories == std::vector<std::string>{"This map", "Zombies", "Civilians", "Campaign", "Multiplayer"}));
    CHECK((Names(all) == std::vector<std::string>{"ISA Assault", "Tranzit miner zombie", "Panama man 1",
                                                  "Karma club woman 1", "Savimbi", "SEALs Assault"}));
    // one heading for them all, whatever the place
    const auto civilians = GetListing(characters, levels, "Plaza", {.category = "Civilians"}, NO_FAVORITES);
    CHECK((Names(civilians) == std::vector<std::string>{"Panama man 1", "Karma club woman 1"}));
    CHECK((civilians.fromHeadings == std::vector<std::string>{"Civilians"}));
    // a search finds them by the heading, the place in the name or the model's name
    CHECK(GetListing(characters, levels, "Plaza", {.filter = "civilians"}, NO_FAVORITES).all == 2);
    CHECK(GetListing(characters, levels, "Plaza", {.filter = "karma"}, NO_FAVORITES).all == 1);
    CHECK(GetListing(characters, levels, "Plaza", {.filter = "long_dress"}, NO_FAVORITES).all == 1);
}

TEST("the pointed-at character is held across the gaps between rows, and let go a moment after the mouse leaves the list")
{
    Pointing pointing;
    // nothing pointed at yet, over the list or off it
    CHECK(GetPointed(pointing, "", false, false, 10.0).empty());
    CHECK(GetPointed(pointing, "", true, false, 10.0625).empty());
    // a row
    CHECK(GetPointed(pointing, "a", true, false, 11.0) == "a");
    // the mouse crosses the gap to the next row (a frame or two, or a slow few seconds): the first one is still the one
    CHECK(GetPointed(pointing, "", true, false, 11.0625) == "a");
    CHECK(GetPointed(pointing, "", true, false, 15.0) == "a");
    // the next row takes over at once
    CHECK(GetPointed(pointing, "b", true, false, 15.0625) == "b");
    // off the list: held for a moment, then let go
    CHECK(GetPointed(pointing, "", false, false, 15.125) == "b");
    CHECK(GetPointed(pointing, "", false, false, 15.0625 + 0.0625) == "b");
    CHECK(GetPointed(pointing, "", false, false, 15.0625 + POINTING_HOLD_SECONDS + 0.0625).empty());
    // (and it stays let go until a row is pointed at)
    CHECK(GetPointed(pointing, "", false, false, 16.0).empty());
    CHECK(GetPointed(pointing, "", true, false, 17.0).empty());
    CHECK(GetPointed(pointing, "c", true, false, 17.0625) == "c");
}

TEST("the pointed-at character: the row that chooses none lets go, and a window opened again holds nothing")
{
    Pointing pointing;
    CHECK(GetPointed(pointing, "a", true, false, 1.0) == "a");
    CHECK(GetPointed(pointing, "", true, true, 1.0625).empty());
    CHECK(GetPointed(pointing, "", true, true, 1.125).empty());
    // (the gap after it holds nothing: the one before the keep row was let go)
    CHECK(GetPointed(pointing, "", true, false, 1.1875).empty());
    CHECK(GetPointed(pointing, "b", true, false, 2.0) == "b");
    pointing = {};
    CHECK(GetPointed(pointing, "", true, false, 3.0).empty());
}
