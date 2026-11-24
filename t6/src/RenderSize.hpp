#pragma once
#include "StdInclude.hpp"

// A capture's render size, whatever the screen (hotsampling). The renderer takes its size from R_GetWindowSettings
// (0x736BB0) as it starts, and vid_restart starts it again; the size asked for is put in what that function hands
// back, windowed, so the game makes its swap chain and render targets that size, and its back buffers keep it
// (D3D11::SetBufferSizeOverride) as Windows keeps the window to the screen: the window shows the picture scaled.
namespace IWXMVM::T6::RenderSize
{
    void Install();
    // Renders at the size from the next restart of the renderer (which it asks for); none goes back to the game's own,
    // r_fullscreen as it was (a fullscreen game is windowed while it renders at another size). Any thread.
    bool Set(std::optional<std::pair<std::int32_t, std::int32_t>> size);
}  // namespace IWXMVM::T6::RenderSize
