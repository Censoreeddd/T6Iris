#pragma once

#include "Types/Game.hpp"

namespace IWXMVM
{
    constexpr const char* IWXMVM_VERSION = "1.4.2";

    // The GitHub repository ("owner/name") whose latest release the update check looks at, for the games whose mod is
    // released there; null for the others, which have no update check (see UI::UpdateCheck)
    constexpr const char* ReleaseRepository(Types::Game game)
    {
        switch (game)
        {
            case Types::Game::T6:
                return "Censoreeddd/T6Iris";
            default:
                return nullptr;
        }
    }

    // The mod's name in each game, as the menu bar, About and the message boxes have it: the game's codename, then
    // "iris" (2026-10-28). The launcher that sets them up is Iris Studio.
    constexpr const char* ModName(Types::Game game)
    {
        switch (game)
        {
            case Types::Game::IW3:
                return "IW3iris";
            case Types::Game::IW5:
                return "IW5iris";
            case Types::Game::T5:
                return "T5iris";
            case Types::Game::T6:
                return "T6Iris";
            default:
                return "Iris";
        }
    }
}  // namespace IWXMVM
