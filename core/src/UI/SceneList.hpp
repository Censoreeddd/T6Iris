#pragma once

#include "UI/SceneListMath.hpp"

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>

// The scene list a built-in look can put over the view (UI/Styles.hpp has the looks): a card down the picture's left,
// beside the tool strip, with the scene's actors in groups (people, effects, props, lights, particles), each a row
// with its icon, its name and an eye to hide it; a click selects one, a double-click flies the camera to it, a
// right-click has more, and the actor under the mouse lights up in the view. The card is a child window of the
// view's, so it scrolls and takes its own clicks; its pane is drawn under it (LookWidgets::DrawCard) in the picture's
// draw list. Free of the game (it is given the actors and says what was asked of them), so the preview of the looks
// builds it.
namespace IWXMVM::UI::SceneList
{
    using SceneListMath::Group;

    // an actor of the scene, as the list shows it
    struct Item
    {
        std::uint32_t id = 0;
        std::string name;
        Group group = Group::Actors;
        const char* icon = "";  // in front of its name, from the icon font ("" for none)
        ImU32 tint = 0;         // the icon's own color (a light's), else the look's
        bool hidden = false;    // out of the view: its eye is shut and its row dimmed
    };

    // what the user asked for this frame, at most one thing; id is the actor it is for
    struct Result
    {
        enum class Act
        {
            None,
            Select,
            GoTo,
            Duplicate,
            Delete,
            ToggleHidden,
            Close,
        };
        Act act = Act::None;
        std::uint32_t id = 0;
        // the actor whose row the mouse is over, which the view lights up
        std::optional<std::uint32_t> hovered;
    };

    // The card's size for the room it is given, from its top left to the picture's right and bottom (less a margin):
    // as tall as its lines, as wide as the list wants, less if the room is, and not shown if it is too little.
    SceneListMath::Card Fit(float fontSize, ImVec2 room, std::span<const Item> items);

    // Draws the card's header, its close button and its rows, in a child window at min..max, over the pane
    // LookWidgets::DrawCard has drawn there. icons is the font of the icons (the strip's). selected is the actor the
    // editor has selected: its row is marked, and brought into view when it changes.
    Result Draw(ImVec2 min, ImVec2 max, std::span<const Item> items, std::optional<std::uint32_t> selected,
                ImFont* icons);
}  // namespace IWXMVM::UI::SceneList
