#pragma once
#include "StdInclude.hpp"
#include "Structures.hpp"

namespace IWXMVM::T6::Functions
{
    // the game's dvar of that name (case doesn't matter), null when there's none. Any thread.
    Structures::dvar_t* FindDvar(std::string_view name);

    // runs a console command on the next frame (a newline is added)
    void Cbuf_AddText(std::string command);

    std::int32_t GetKeyCatchers();
}  // namespace IWXMVM::T6::Functions
