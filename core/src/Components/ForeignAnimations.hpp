#pragma once

// Call of Duty 4's, Modern Warfare 2's and 3's and Black Ops' people's animations for BO2's actors: their skeleton is
// BO2's, so whoever has one of those games picks its folder and its campaign's animations are written from its zones
// to an animation pack in BO2's folder (by iwxanimpack, t6/tools/animations, which the plugin carries and writes to
// iris\tools), which T6iris reads with the next demo opened (their names after "cod4_", "mw2_", "mw3_" or "bo1_").
// The games' files aren't shared: each builds the pack from their own.
namespace IWXMVM::Components::ForeignAnimations
{
    enum class Game
    {
        CoD4,
        MW2,
        MW3,
        BO1,
    };
    constexpr std::array GAMES{Game::CoD4, Game::MW2, Game::MW3, Game::BO1};

    const char* GetName(Game game);  // "Call of Duty 4"
    // what it is called in the animation browser's search and the animations' names: "cod4", "mw2", "mw3", "bo1"
    const char* GetKey(Game game);
    // the game as its folder is told of: "Call of Duty 4: Modern Warfare (2007)"
    const char* GetFullName(Game game);
    // the pack's file, in BO2's folder
    std::filesystem::path GetPackFile(Game game);

    struct Status
    {
        bool built = false;         // the pack is there
        std::uintmax_t size = 0;    // its size
        bool building = false;
        std::string progress;       // what it's reading, while it builds
        std::string result;         // how the last build ended, an error among them
        bool failed = false;
    };
    Status GetStatus(Game game);

    // whether packs can be built here: in BO2
    bool IsAvailable();
    // The game's zones' folder under a folder picked (the game's own, its zone folder or the language's): none where
    // there's no common.ff
    std::optional<std::filesystem::path> FindZones(const std::filesystem::path& folder);
    // builds the game's pack from its folder, on a thread of its own: see GetStatus
    void Build(Game game, const std::filesystem::path& folder);
    // takes the game's pack away
    void Remove(Game game);
}  // namespace IWXMVM::Components::ForeignAnimations
