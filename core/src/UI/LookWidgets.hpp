#pragma once

#include "UI/Palettes.hpp"
#include "UI/Styles.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The widgets a built-in look draws over the editor's view (UI/Styles.hpp has the looks): a strip of round or square
// tool buttons down the picture's left edge, chips and a compass card with what the camera and the recording are
// doing. Each is drawn in the look's own style: the strip as its tabs are marked (a bar, a round button, a line or a
// pill), the chips and cards with its corners, a frosted pane in the glass look. They take ImGui's draw list and the
// mouse by hand, since the picture's window takes no mouse input (GameView), and keep nothing but their motion
// (hovers and presses that ease in and out). Free of the game, so the preview of the looks builds them.
namespace IWXMVM::UI::LookWidgets
{
    // where the mouse is for what is drawn over the view
    struct Pointer
    {
        ImVec2 position{-1.0e6f, -1.0e6f};
        bool hovering = false;  // the mouse may act on them (the view is hovered, and nothing else has it)
        bool clicked = false;   // the left button went down this frame
        bool down = false;      // it is held
        bool rightClicked = false;  // the right one went down this frame
    };

    struct StripButton
    {
        std::uint32_t id = 0;  // its own number, for its motion
        const char* icon = "";
        std::string tooltip;
        bool selected = false;  // the mode it stands for is the one in use
        bool enabled = true;
        bool primary = false;   // in the accent whatever the mode (Add)
        bool separatorAfter = false;  // a little room (and in a panel a fine line) before the next one
    };

    struct StripResult
    {
        ImVec2 min, max;                 // the strip as a whole, round the buttons
        std::vector<ImVec2> buttonMin;   // each button's corners (the hit area is the whole button)
        std::vector<ImVec2> buttonMax;
        int hovered = -1;                // the index of the button under the mouse, or -1
        int clicked = -1;                // the index of the one pressed this frame, or -1
        int rightClicked = -1;           // and of the one pressed with the right button
    };

    // A column of tool buttons with its top left at origin, drawn as the look in use marks its tabs: Studio's (bars) in
    // a rounded panel with a bar at the selected one, Cockpit's (round) as separate circles, Motion's (lines) in a
    // thin panel with its bar and an accent icon, Glass's (pills) in a frosted capsule of circles. icons is the font
    // the buttons' icons are in, one size up from the text.
    StripResult DrawStrip(ImDrawList* draw, ImFont* icons, ImVec2 origin, std::span<const StripButton> buttons,
                          const Pointer& pointer);

    // what a chip shows: an icon, then a label in the muted color and a value in the text's, and a mark
    struct Chip
    {
        std::uint32_t id = 0;
        const char* icon = "";
        std::string label;
        std::string value;
        // a dot in front, in the color of Theme::Problem (REC), pulsing
        bool recording = false;
    };

    // A chip with its top right corner at anchor, as wide as what it shows; returns its corners. (Its look: Studio's a
    // small rounded rectangle with a fine outline, Cockpit's a pill, Motion's a thin outlined one, Glass's a frosted
    // pill.)
    std::pair<ImVec2, ImVec2> DrawChip(ImDrawList* draw, ImVec2 anchor, const Chip& chip);

    // A card with the camera's heading as a compass dial (north up; the needle where the camera looks) beside two
    // lines of text, with its top right corner at anchor; returns its corners
    std::pair<ImVec2, ImVec2> DrawCompassCard(ImDrawList* draw, ImVec2 anchor, float headingDegrees,
                                              const std::string& first, const std::string& second);
}  // namespace IWXMVM::UI::LookWidgets
