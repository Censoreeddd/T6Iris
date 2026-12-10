#pragma once

#include "UI/Palettes.hpp"
#include "UI/Styles.hpp"

#include <cstdint>
#include <optional>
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

    // What a list over the view (the scene list) is made of. The card it sits on: a shadow, then the pane as the look
    // draws one (rounded as its cards are, a fine outline in the flat looks, frosted in glass), with min and max its
    // own corners; the shadow spreads outside them. And the radius of its corners, for what is drawn in it.
    void DrawCard(ImDrawList* draw, ImVec2 min, ImVec2 max);
    float GetCardRounding();
    // a fine line across a card, between its parts, in the look's color for one
    void DrawDivider(ImDrawList* draw, ImVec2 from, ImVec2 to);

    // the colors a row's contents are drawn in on its background (DrawRow)
    struct RowColors
    {
        ImU32 text = 0;
        ImU32 muted = 0;
        ImU32 icon = 0;  // the icon in front, which the look may light
    };

    // A row of a list: its background as the look marks its tabs: Studio's a raised row with a bar at its edge when
    // selected, Cockpit's an accent pill, Motion's a washed row with a line at its edge, Glass's a frosted pill with
    // its edge lit; each lifts under the mouse and darkens as it is pressed (its motion is kept by id). Returns the
    // colors to draw its icon and text in, which strength (0 to 1, less for a row that is out of play) fades.
    RowColors DrawRow(ImDrawList* draw, std::uint32_t id, ImVec2 min, ImVec2 max, bool hovered, bool pressed,
                      bool selected, float strength = 1.0f);

    // a small icon button in a square (the eye of a row, the close of a card): rest in the icon's color, lit under the
    // mouse, over the look's lift (a circle in the round looks, a rounded square in the others)
    void DrawIconButton(ImDrawList* draw, ImFont* icons, std::uint32_t id, ImVec2 min, ImVec2 max, const char* icon,
                        bool hovered, bool pressed, ImU32 rest, ImU32 lit);

    // an icon of the font the strip's are in, centred in a box and scaled ("+" is drawn by hand: see the strip)
    void DrawIcon(ImDrawList* draw, ImFont* font, ImVec2 min, ImVec2 max, const char* icon, ImU32 color,
                  float scale);

    // What the timeline's rows and clips are drawn with. Both give nothing back (false, no value) in Classic, where
    // the timeline draws as it always has, its sunken strips and its buttons' colors.
    //
    // The back of a row: a lane (the strip a track's clips and keys are on), the plate behind the track's name, or a
    // heading (the bar of a group, solid, as rows scroll by behind it). Studio's are flat, a step up from the panel,
    // Cockpit's pills, Motion's no fill but a fine line under the row, Glass's frosted panes with a lit edge.
    enum class Back
    {
        Lane,
        Name,
        Heading,
    };
    bool DrawRowBack(ImDrawList* draw, ImVec2 min, ImVec2 max, Back back);

    // The plate behind a track's name (Back::Name), and over it the track selected, in the accent as the look marks its
    // tabs (a bar at its edge, an accent pill, a wash with a line, a frosted pane lit), or lifted under the mouse
    // (its motion kept by id). Returns the color to draw the name in, which the pill makes dark; none in Classic.
    std::optional<ImU32> DrawNameCell(ImDrawList* draw, std::uint32_t id, ImVec2 min, ImVec2 max, bool hovered,
                                      bool selected);

    enum class ClipState
    {
        Rest,
        Hover,
        Selected,
    };

    // what a clip's caller needs of the clip it was drawn as: the color of its name and the corners' radius
    struct ClipLook
    {
        ImU32 text = 0;
        float rounding = 0.0f;
    };

    // A clip, as the look draws one: Studio's a block tinted with the accent and a bar of it at its start, Cockpit's a
    // rounded pill, Motion's a fine outline over a wash of the accent, Glass's a frosted pane; the one selected is lit
    // (solid in the accent, or its outline thicker, or glowing), and one a transition put in (chained) paler.
    std::optional<ClipLook> DrawClip(ImDrawList* draw, ImVec2 min, ImVec2 max, ClipState state, bool chained);
}  // namespace IWXMVM::UI::LookWidgets
