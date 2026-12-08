#pragma once

// The update check: as the game starts (once the logo is over) the editor asks whether to look on GitHub for a newer
// release of the mod, for the games that have one (Version.hpp: ReleaseRepository). Preferences has what it does at a
// start: ask, look without asking, or leave it. A look is one request, for the repository's latest release, made on a
// thread of its own: nothing is sent before it is allowed, and nothing is downloaded or installed: a newer release is
// only told of, with a button that opens its page.
namespace IWXMVM::UI::UpdateCheck
{
    // each frame, in the ImGui frame after the rest is drawn
    void Draw();

    // looks now, whatever the setting says (Preferences' button); it says how it went
    void CheckNow();

    // whether a look is under way, and what the last one found, as a line of Preferences' (empty before any)
    bool IsLooking();
    std::string GetStatus();
}
