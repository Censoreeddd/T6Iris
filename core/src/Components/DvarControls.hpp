#pragma once
#include "StdInclude.hpp"
#include "Types/Fog.hpp"

// What the Look tab's Fog and Dvars sections set: the game's fog, and any dvar the user adds by name. A value set here is held: put into the dvar each frame, so the game's own script or a film's start
// doesn't take it back, and kept with the list (dvars.json beside the mod's configuration) for the next time.
namespace IWXMVM::Components::DvarControls
{
    // The fog set from the Look tab's Fog section, while it is on: put in place of the film's own each frame
    // (GameInterface::SetFog), and kept with the dvars
    struct FogState
    {
        bool on = false;
        Types::Fog fog;
    };
    const FogState& GetFog();
    void SetFog(const FogState& state);

    void Initialize();

    // the dvars added by name, in the order they were
    const std::vector<std::string>& GetAdded();
    // adds one (a name, or a name and its value as the console takes them: cg_fov 90); false (with why) for a
    // name the game doesn't have or a dvar that has no control
    bool Add(std::string name, std::string& why);
    void Remove(std::string_view name);

    // the value held for a dvar, if one is
    std::optional<std::array<float, 4>> GetHeld(std::string_view name);
    // holds a value: set now and each frame from now on
    void Hold(std::string_view name, const std::array<float, 4>& value);
    // lets go of a dvar: its value back to the game's own
    void Release(std::string_view name);
}  // namespace IWXMVM::Components::DvarControls
