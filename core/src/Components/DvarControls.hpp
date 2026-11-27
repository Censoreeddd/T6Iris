#pragma once
#include "StdInclude.hpp"

// The game's dvars set from the Look tab: the fog's (its Fog section) and any the user adds by name (its Dvars
// section). A value set here is held: put into the dvar each frame, so the game's own script or a film's start
// doesn't take it back, and kept with the list (dvars.json beside the mod's configuration) for the next time.
namespace IWXMVM::Components::DvarControls
{
    struct FogRow
    {
        std::string_view dvar;
        const char* label;
        const char* tooltip;
    };
    // the switch that makes the game take its fog from the dvars, and those dvars in the order they are shown
    inline constexpr std::string_view FOG_SWITCH = "r_fogTweak";
    inline constexpr std::array<FogRow, 12> FOG_ROWS{{
        {"r_fogBaseDist", "Start", "How far from the camera the fog begins"},
        {"r_fogHalfDist", "Half Distance", "How far past its start the fog hides half of what is behind it"},
        {"r_fogBaseHeight", "Height", "The height the fog lies at"},
        {"r_fogHalfHeight", "Height Falloff", "How far above its height the fog is half as thick"},
        {"r_fogColor", "Color", "The fog's color"},
        {"r_fogOpacity", "Opacity", "How much the fog hides at its thickest"},
        {"r_fogSunColor", "Sun Color", "The fog's color towards the sun"},
        {"r_fogSunOpacity", "Sun Opacity", "How much the fog hides towards the sun"},
        {"r_fogSunInner", "Sun Inner Angle", "Within this angle of the sun the fog is all the sun's color"},
        {"r_fogSunOuter", "Sun Outer Angle", "Past this angle of the sun the fog is all its own color"},
        {"r_fogSunPitch", "Sun Pitch", "The fog's sun: how high it is"},
        {"r_fogSunYaw", "Sun Yaw", "The fog's sun: which way it is"},
    }};

    void Initialize();

    // the dvars added by name, in the order they were
    const std::vector<std::string>& GetAdded();
    // adds one; false (with why) for a name the game doesn't have or a dvar that has no control
    bool Add(std::string name, std::string& why);
    void Remove(std::string_view name);

    // the value held for a dvar, if one is
    std::optional<std::array<float, 4>> GetHeld(std::string_view name);
    // holds a value: set now and each frame from now on
    void Hold(std::string_view name, const std::array<float, 4>& value);
    // lets go of a dvar: its value back to the game's own
    void Release(std::string_view name);
    // the fog's dvars all let go, the switch too
    void ReleaseFog();
}  // namespace IWXMVM::Components::DvarControls
