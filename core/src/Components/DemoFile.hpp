#pragma once

// A demo's actors and keys inside its file too (DemoSceneLogic), for anyone with the mod who plays it: BO2's films only
namespace IWXMVM::Components::DemoFile
{
    // the demo's file, when they can be in it: none without one (as a film starts, before it's found), or in another
    // game
    std::filesystem::path GetFilm();
    // whether this PC puts its own in demos' files (Preferences: Keep each demo's scene and campath inside its file)
    bool IsKeeping();
    // this PC's id, which marks what it puts in a film ("by", see DemoSceneLogic::ReadsCarried): made once, kept in
    // iris\film-id
    const std::string& GetSelf();

    // a part as the film's file carries it; none without
    std::optional<std::string> Read(const std::filesystem::path& film, std::string_view name);

    // Puts a part in the film's file in place of the one it carries (an empty one: taken out), on a thread of its own,
    // unless it's the same: only the latest asked of each part, the parts asked together put in at once, the film as
    // the game wrote it kept once in iris\film-backups first, and as it was before each change (.previous)
    void Write(const std::filesystem::path& film, std::string_view name, std::string json);

    // waits (a few seconds at most) for what's being put in films to be written, before the mod unloads
    void Finish();
}  // namespace IWXMVM::Components::DemoFile
