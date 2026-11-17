#pragma once
#include "StdInclude.hpp"

// The editor's cameras in T6, as t5/src/Hooks/Camera.cpp does it for T5: after CG_CalcViewValues has built the view,
// the editor's camera replaces it when the editor flies it (free, orbit), and takes the game's view when the game has
// it (first person), so switching to a free camera starts where the view was.
//
// Not yet: the dolly camera's evaluation, the bone camera, third person and anything else the game writes into the
// refdef after CG_CalcViewValues (T5 hooks CG_ApplyScriptedCamera and CG_SetViewFromViewAngles for that).
namespace IWXMVM::T6::Camera
{
    void Install();
}  // namespace IWXMVM::T6::Camera
