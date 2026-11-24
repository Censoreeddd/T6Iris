#pragma once
#include "StdInclude.hpp"

// A capture's render size, whatever the screen (hotsampling). The renderer takes its size from R_GetWindowSettings
// (0x736BB0); the size asked for is put in what that function hands back, and the game is told its size changed (as
// the graphics options do), so it resizes its swap chain's buffers and render targets to it in place (no vid_restart,
// which BO2's theater ignores), its back buffers keeping it (D3D11::SetBufferSizeOverride). The window stays as it is
// and shows the picture scaled. Not in exclusive fullscreen (r_fullscreen 1), whose buffers are the screen's mode.
namespace IWXMVM::T6::RenderSize
{
    void Install();
    // Renders at the size from the game's next screen update; none goes back to the game's own. False (and nothing
    // changed) in exclusive fullscreen. Any thread.
    bool Set(std::optional<std::pair<std::int32_t, std::int32_t>> size);
}  // namespace IWXMVM::T6::RenderSize
