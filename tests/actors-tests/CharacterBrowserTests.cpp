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

TEST("the headings: the map's own, the killstreaks, the campaign's missions as one, and a map's with who fights there")
{
    const auto levels = Levels();
    CHECK(GetHeading(Make("a", "A"), levels, "Plaza (ISA vs SDC)") == "This map: Plaza (ISA vs SDC)");
    CHECK(GetHeading(Make("a", "A"), levels, "") == "This map");
    CHECK(GetHeading(Make("a", "A", "", Kind::Dog), levels, "") == "This map");
    CHECK(GetHeading(Make("a", "A", "", Kind::Killstreak), levels, "Plaza") == "Killstreaks");
    CHECK(GetHeading(Make("a", "A", "mp_plaza"), levels, "x") == "Plaza (ISA vs SDC)");
    // every mission of the campaign is under the one heading
    CHECK(GetHeading(Make("a", "A", "angola"), levels, "x") == "Campaign");
    CHECK(GetHeading(Make("a", "A", "panama"), levels, "x") == "Campaign");
    // (no group, no brackets)
    CHECK(GetHeading(Make("a", "A", "zombies", Kind::Zombie), levels, "x") == "Zombies");
    // a level the catalog doesn't list: its name
    CHECK(GetHeading(Make("a", "A", "mp_unknown"), levels, "x") == "mp_unknown");
}

TEST("the rows' names: the campaign's with their mission, the rest by their own name")
{
    const auto levels = Levels();
    CHECK(GetRowName(Make("a", "Woods", "angola"), levels) == "Woods (Angola)");
    CHECK(GetRowName(Make("a", "Woods (military casual)", "panama"), levels) == "Woods (military casual) (Panama)");
    CHECK(GetRowName(Make("a", "ISA Assault", "mp_plaza"), levels) == "ISA Assault");
    CHECK(GetRowName(Make("a", "ISA Assault"), levels) == "ISA Assault");
    CHECK(GetRowName(Make("a", "Dog", "", Kind::Dog), levels) == "Dog");
    CHECK(GetRowName(Make("a", "Nuketown zombie", "zombies", Kind::Zombie), levels) == "Nuketown zombie");
    CHECK(GetRowName(Make("a", "A", "mp_unknown"), levels) == "A");
}

TEST("the categories: the map's own, killstreaks, campaign, multiplayer maps, and a level without a group by its name")
{
    const auto levels = Levels();
    CHECK(GetCategory(Make("a", "A"), levels) == "This map");
    CHECK(GetCategory(Make("a", "A", "", Kind::Dog), levels) == "This map");
    CHECK(GetCategory(Make("a", "A", "", Kind::Killstreak), levels) == "Killstreaks");
    CHECK(GetCategory(Make("a", "A", "angola"), levels) == "Campaign");
    CHECK(GetCategory(Make("a", "A", "mp_plaza"), levels) == "Multiplayer maps");
    CHECK(GetCategory(Make("a", "A", "mp_cove"), levels) == "Multiplayer maps");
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
    CHECK((names == std::vector<std::string>{"This map", "Killstreaks", "Zombies", "Campaign", "Multiplayer maps"}));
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
    CHECK(count("Multiplayer maps") == 2);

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

TEST("the listing: a category, the favourites, and a heading shown alone")
{
    const auto characters = WithBurnt();
    const auto levels = Levels();
    const auto favorite = [](std::string_view id) { return id == "angola/savimbi" || id == "zombies/transit/miner"; };

    const auto maps = GetListing(characters, levels, "Plaza", {.category = "Multiplayer maps"}, favorite);
    CHECK((Names(maps) == std::vector<std::string>{"SEALs Assault", "ISA Assault"}));
    // the headings the list offers, and the heading each row is under
    CHECK((maps.fromHeadings == std::vector<std::string>{"Cove (SEALs vs PLA)", "Plaza (ISA vs SDC)"}));
    CHECK(maps.shown[0].heading == 0);
    CHECK(maps.shown[1].heading == 1);
    CHECK(maps.favorites == 2);
    CHECK(maps.all == 11);

    const auto plaza = GetListing(characters, levels, "Plaza",
                                  {.category = "Multiplayer maps", .from = "Plaza (ISA vs SDC)"}, favorite);
    CHECK((Names(plaza) == std::vector<std::string>{"ISA Assault"}));
    CHECK(plaza.from == "Plaza (ISA vs SDC)");
    // (the row keeps its heading's number)
    CHECK(plaza.shown[0].heading == 1);

    // a heading of another category is none
    const auto elsewhere = GetListing(characters, levels, "Plaza",
                                      {.category = "Multiplayer maps", .from = "Zombies"}, favorite);
    CHECK(elsewhere.from.empty());
    CHECK(elsewhere.shown.size() == 2);

    const auto favorites = GetListing(characters, levels, "Plaza", {.category = "Favorites"}, favorite);
    // (Zombies' before the campaign's, as the categories go)
    CHECK((Names(favorites) == std::vector<std::string>{"Tranzit miner zombie", "Savimbi"}));
    CHECK((favorites.fromHeadings == std::vector<std::string>{"Zombies", "Campaign"}));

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
    // the headings go with them, in the order they come: the campaign's missions are one
    CHECK((all.fromHeadings == std::vector<std::string>{"This map: Plaza (ISA vs SDC)", "Killstreaks", "Zombies",
                                                        "Campaign", "Cove (SEALs vs PLA)", "Plaza (ISA vs SDC)"}));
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
    CHECK((names == std::vector<std::string>{"This map", "Zombies", "Campaign", "Multiplayer maps"}));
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
