#pragma once
#include "Types/Actor.hpp"
#include "Types/Character.hpp"

namespace IWXMVM::Components::CharacterBrowserLogic
{
    // What the character browser (ActorsMenu's CharacterBrowser: a window of the characters, as the animation browser is
    // one of the animations) does with a catalog's characters: where each is from (its heading), which category of the
    // list on its left it is in, what a search finds, and what each category and each heading holds. No game state;
    // tested in tests/actors-tests.

    using Character = Types::Character;
    using Pack = Types::ActorCatalog::Pack;

    // the list's first two entries, which hold characters of any category
    inline constexpr std::string_view ALL = "All";
    inline constexpr std::string_view FAVORITES = "Favorites";
    // the categories (a level that is none of the campaign's or a multiplayer map's, Zombies', is one of its own)
    inline constexpr std::string_view THIS_MAP = "This map";
    inline constexpr std::string_view KILLSTREAKS = "Killstreaks";
    inline constexpr std::string_view CAMPAIGN = "Campaign";
    inline constexpr std::string_view MAPS = "Multiplayer";

    // The heading a character is listed under, in a view of category (ALL, FAVORITES or one of the categories):
    // "Killstreaks"; the map's own under "This map", with the map's name where the game says it; the people of every
    // mission of the campaign (a level whose group is "Campaign") together under "Campaign"; the multiplayer maps'
    // people together under "Multiplayer", except in the view of that category itself, which has a heading for each
    // map with the sides that fight there ("Plaza (ISA vs SDC)"); any other level's under its name (Zombies'). Where
    // a heading holds the people of several missions or maps, GetRowName names each by its own.
    std::string GetHeading(const Character& character, const std::vector<Pack>& levels, std::string_view mapName,
                           std::string_view category = ALL);

    // What a character's row is named, in a view of category: its name, and with the mission or map it is of where
    // the heading holds those of several ("Woods (Angola)", "SEALs SMG (Cargo)": CharacterLogic::Describe)
    std::string GetRowName(const Character& character, const std::vector<Pack>& levels,
                           std::string_view category = ALL);

    // The category of the browser's list a character is in: "Killstreaks", "This map" (the map's own people and dogs),
    // the level's group where it is the campaign's or Zombies', "Multiplayer" for the maps (a group that says who
    // fights there), else the level's name (T6's Zombies, which has no group). The campaign's is one category with one
    // heading, the same name; the multiplayer maps' too, but for its own view's heading for each map.
    std::string GetCategory(const Character& character, const std::vector<Pack>& levels);

    // the words of a search, in lower case
    std::vector<std::string> GetWords(std::string_view filter);

    // Whether a search finds a character: each of its words is in the character's name with its level's (see
    // CharacterLogic::Describe), its id (the model's name), its heading, what it is (zombie, dog, killstreak, human)
    // or the tag "original". No words find all.
    bool Matches(const Character& character, const std::vector<Pack>& levels, std::string_view heading,
                 const std::vector<std::string>& words);

    struct Query
    {
        std::string filter;
        std::string category{ALL};  // ALL, FAVORITES or a category
        std::string from;           // a heading to show alone; empty for every one
        bool peopleOnly = false;    // without dogs and killstreaks (the Players tab's)
    };

    struct Listing
    {
        struct Category
        {
            std::string name;
            std::size_t count = 0;  // the characters in it that the search finds
        };
        struct Row
        {
            const Character* character = nullptr;
            std::size_t heading = 0;  // into fromHeadings
        };

        // The categories the catalog has characters in, in order: This map, Killstreaks, the levels of their own
        // (Zombies), Campaign, Multiplayer maps
        std::vector<Category> categories;
        std::size_t all = 0;        // the characters the search finds
        std::size_t favorites = 0;  // of those, the favourites
        // the headings of the selected category's characters the search finds, in the list's order (the list's From)
        std::vector<std::string> fromHeadings;
        // the heading shown alone: Query::from, or none when the category has no such heading (it was of another)
        std::string from;
        // what the list shows: by the order of the categories, each one's characters in the catalog's order
        std::vector<Row> shown;
    };

    // The listing of a catalog's characters for a query: the charred twins are left out (they are a character's Burnt
    // look), and with peopleOnly the dogs and killstreaks. isFavorite says which characters are favourites by id. The
    // headings are the query's category's view of them (GetHeading), though a search finds a multiplayer map's people
    // by their map's heading ("Plaza (ISA vs SDC)": its sides, its snow) in every view.
    Listing GetListing(const std::vector<Character>& characters, const std::vector<Pack>& levels,
                       std::string_view mapName, const Query& query,
                       const std::function<bool(std::string_view)>& isFavorite);
}  // namespace IWXMVM::Components::CharacterBrowserLogic
