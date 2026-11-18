#pragma once
#include "StdInclude.hpp"

// A capture's passes as Black Ops II draws them itself, with its own debug views and draw switches (dvars), one pass
// after another (GameInterface::RecordsPassesInTurn):
// - Depth: r_zbufferDebug (the depth buffer drawn as grey), Normal: r_debugShader normal
// - WorldAndPlayers: no first person gun (cg_drawGun 0); OnlyWorld: no models of entities either
//   (r_sceneents_model 0); OnlyPlayers: no world (r_add_bsp, r_add_staticmodel 0), effects (fx_draw 0) or gun, on
//   r_clearColor's green. OnlyGun isn't drawn.
// The dvars' values from before the first pass are put back when the passes end.
namespace IWXMVM::T6::Passes
{
    // type and elements as Components::PassType and VisibleElements; none: the game's own look. Returns why the
    // pass can't be drawn, empty when it is.
    std::string Set(std::optional<std::pair<std::int32_t, std::int32_t>> pass);
}  // namespace IWXMVM::T6::Passes
