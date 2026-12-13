#pragma once
#include "StdInclude.hpp"

// The Look tab's Global Lighting: how much light the world has, in stops, before the picture is made. The game sets
// the view's lighting each frame (0x729AA0): an exposure value from the map's exposure volumes, and from it the scale
// the light is shown at (2 ^ -(EV + 2)), which the shaders light the lightmaps, the sun and the sky by. Install puts a
// function of the editor's where the game makes that scale: it takes the stops off the exposure value (a stop is a
// doubling of the light) and gives the lighting the result, so the scale, and everything that reads it after, follows.
// With no stops it does nothing the game doesn't. Unlike the Filmtweaks' Exposure, which is a grade on the finished
// picture (and clips what it brightens), this changes the light itself, with the game's own tone curve after it.
namespace IWXMVM::T6::Exposure
{
    // the most it goes either way
    constexpr float MAX_STOPS = 8.0f;

    // writes the patch (once, as the plugin starts: the game doesn't run this code before a scene is drawn)
    void Install();
    // whether it is in place, so the game can be asked for it
    bool IsInstalled();
    // the stops the light is moved by, now; kept between -MAX_STOPS and MAX_STOPS
    void Set(float stops);
    float Get();
}  // namespace IWXMVM::T6::Exposure
