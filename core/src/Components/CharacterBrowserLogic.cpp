#include "StdInclude.hpp"
#include "CharacterBrowserLogic.hpp"

#include "CharacterLogic.hpp"

namespace IWXMVM::Components::CharacterBrowserLogic
{
    namespace
    {
        constexpr std::string_view ZOMBIES = "Zombies";

        std::string Lower(std::string_view text)
        {
            std::string lower(text);
            std::ranges::transform(lower, lower.begin(), [](char c) {
                return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            });
            return lower;
        }

        const Pack* FindLevel(const std::vector<Pack>& levels, const Character& character)
        {
            const auto level = std::ranges::find(levels, character.level, &Pack::name);
            return level != levels.end() ? &*level : nullptr;
        }

        const char* GetKindWords(Character::Kind kind)
        {
            switch (kind)
            {
                case Character::Kind::Dog:
                    return "dog";
                case Character::Kind::Zombie:
                    return "zombie";
                case Character::Kind::Killstreak:
                    return "killstreak";
                default:
                    return "human";
            }
        }

        // whether a character is listed under one heading with the people of its category, named for its mission or
        // map: the campaign's (every mission), and the multiplayer maps' in the views of everything else (the view of
        // their own category has a heading for each map)
        bool IsUnderOneHeading(const Character& character, const std::vector<Pack>& levels, std::string_view category)
        {
            const auto of = GetCategory(character, levels);
            return of == CAMPAIGN || (of == MAPS && category != MAPS);
        }

        // where a category is in the list: the map's own first, then the killstreaks, the levels of their own
        // (Zombies), the campaign and last the multiplayer maps (the many of them)
        int GetRank(std::string_view category)
        {
            if (category == THIS_MAP)
                return 0;
            if (category == KILLSTREAKS)
                return 1;
            if (category == CAMPAIGN)
                return 3;
            if (category == MAPS)
                return 4;
            return 2;
        }
    }  // namespace

    std::string GetHeading(const Character& character, const std::vector<Pack>& levels, std::string_view mapName,
                           std::string_view category)
    {
        if (character.kind == Character::Kind::Killstreak)
            return std::string(KILLSTREAKS);
        if (character.level.empty())
            return mapName.empty() ? std::string(THIS_MAP) : std::format("{}: {}", THIS_MAP, mapName);
        const auto level = FindLevel(levels, character);
        if (!level)
            return character.level;
        // (the missions of the campaign, and the multiplayer maps where all are shown: one section, not a heading for
        // each)
        if (IsUnderOneHeading(character, levels, category))
            return GetCategory(character, levels);
        return level->group.empty() ? level->displayName : std::format("{} ({})", level->displayName, level->group);
    }

    std::string GetRowName(const Character& character, const std::vector<Pack>& levels, std::string_view category)
    {
        return IsUnderOneHeading(character, levels, category) ? CharacterLogic::Describe(character, levels)
                                                              : character.name;
    }

    std::string GetCategory(const Character& character, const std::vector<Pack>& levels)
    {
        if (character.kind == Character::Kind::Killstreak)
            return std::string(KILLSTREAKS);
        if (character.level.empty())
            return std::string(THIS_MAP);
        const auto level = FindLevel(levels, character);
        if (!level)
            return character.level;
        if (level->group == CAMPAIGN || level->group == ZOMBIES)
            return level->group;
        return level->group.empty() ? level->displayName : std::string(MAPS);
    }

    std::vector<std::string> GetWords(std::string_view filter)
    {
        std::vector<std::string> words;
        std::string word;
        for (const auto c : std::string(filter) + " ")
        {
            if (c != ' ')
                word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            else if (!word.empty())
                words.push_back(std::exchange(word, {}));
        }
        return words;
    }

    bool Matches(const Character& character, const std::vector<Pack>& levels, std::string_view heading,
                 const std::vector<std::string>& words)
    {
        if (words.empty())
            return true;
        const auto text = Lower(std::format("{}\n{}\n{}\n{}{}", CharacterLogic::Describe(character, levels), character.id,
                                            heading, GetKindWords(character.kind), character.original ? " original" : ""));
        return std::ranges::all_of(words, [&](const std::string& word) { return text.find(word) != std::string::npos; });
    }

    Listing GetListing(const std::vector<Character>& characters, const std::vector<Pack>& levels,
                       std::string_view mapName, const Query& query,
                       const std::function<bool(std::string_view)>& isFavorite)
    {
        Listing listing;
        const auto words = GetWords(query.filter);
        struct Found
        {
            const Character* character;
            std::string heading;
            std::string category;
        };
        std::vector<Found> inCategory;
        for (const auto& character : characters)
        {
            if (!character.burntOf.empty())
                continue;
            if (query.peopleOnly &&
                (character.kind == Character::Kind::Dog || character.kind == Character::Kind::Killstreak))
                continue;
            const auto category = GetCategory(character, levels);
            auto listed = std::ranges::find(listing.categories, category, &Listing::Category::name);
            if (listed == listing.categories.end())
            {
                listing.categories.push_back(Listing::Category{category, 0});
                listed = std::prev(listing.categories.end());
            }
            const auto heading = GetHeading(character, levels, mapName, query.category);
            // (What a search is made of doesn't depend on the view, so the categories' counts hold when one is
            // chosen: the heading of the views of everything, and a multiplayer map's own, which says who fights there
            // and in what weather.)
            const auto ofAll = GetHeading(character, levels, mapName);
            const auto ofMap = GetHeading(character, levels, mapName, MAPS);
            if (!Matches(character, levels, ofAll == ofMap ? ofAll : ofAll + "\n" + ofMap, words))
                continue;
            ++listed->count;
            ++listing.all;
            const bool favorite = isFavorite && isFavorite(character.id);
            listing.favorites += favorite ? 1 : 0;
            if (query.category == ALL || (query.category == FAVORITES && favorite) || query.category == category)
                inCategory.push_back({&character, heading, category});
        }
        std::ranges::stable_sort(listing.categories, {}, [](const Listing::Category& category) {
            return GetRank(category.name);
        });
        // (the list goes by the categories' order, as the catalog has each one's characters together)
        std::ranges::stable_sort(inCategory, {}, [&](const Found& found) {
            return std::ranges::find(listing.categories, found.category, &Listing::Category::name) -
                   listing.categories.begin();
        });

        for (const auto& found : inCategory)
            if (std::ranges::find(listing.fromHeadings, found.heading) == listing.fromHeadings.end())
                listing.fromHeadings.push_back(found.heading);
        // (a heading of another category, or one the search leaves nothing of, is none)
        if (std::ranges::find(listing.fromHeadings, query.from) != listing.fromHeadings.end())
            listing.from = query.from;
        for (const auto& found : inCategory)
        {
            if (!listing.from.empty() && found.heading != listing.from)
                continue;
            listing.shown.push_back(
                {found.character, static_cast<std::size_t>(std::ranges::find(listing.fromHeadings, found.heading) -
                                                            listing.fromHeadings.begin())});
        }
        return listing;
    }

    std::string GetPointed(Pointing& pointing, std::string_view hovered, bool overList, bool overKeep, double now)
    {
        if (!hovered.empty())
            pointing.held = hovered;
        if (!hovered.empty() || overList)
            pointing.heldAt = now;
        if (overKeep || (hovered.empty() && now - pointing.heldAt >= POINTING_HOLD_SECONDS))
            pointing.held.clear();
        return pointing.held;
    }
}  // namespace IWXMVM::Components::CharacterBrowserLogic
