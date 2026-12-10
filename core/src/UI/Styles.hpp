#pragma once

#include "UI/Palettes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>

// The editor's looks: Classic, which is the editor as it has always been (its colors, corners, spacing and glass are
// the preferences' own, set under Preferences > Style), and the built-in ones below, each a whole look of its own
// (colors, corners, spacing, glass) that the preferences' own settings leave alone, so choosing one and going back to
// Classic loses nothing. The preference is preferences.uiStyle (UI/Theme.hpp has what it does to the colors,
// SetImGuiStyle in UIManager.cpp the shape, UI/Components/Background.cpp the glass). Free of ImGui and the game, so
// the tests build it.
namespace IWXMVM::UI::Styles
{
    // what preferences.uiStyle holds for Classic, which no look in BUILT_IN has
    inline constexpr std::string_view CLASSIC_ID = "classic";

    // The shape of a look, with the lengths in ems of the editor's font size, as ImGui's style takes them
    struct Shape
    {
        float frame;      // rounding of buttons, fields, tabs and grabs
        float window;     // of panels and child windows, which the side panel's card follows
        float popup;      // of menus and tooltips
        float scrollbar;  // of the scrollbars
        int spacing;      // 0 compact, 1 normal, 2 roomy
        bool borders;     // fine outlines round fields and buttons
    };

    // Classic's shape from the preferences: the corners' rounding from 0 (square) to 1 (round), the spacing (0 to 2)
    // and the borders, as the editor has always drawn them
    constexpr Shape ClassicShape(float rounding, int spacing, bool borders)
    {
        const float round = 0.3f + 0.7f * std::clamp(rounding, 0.0f, 1.0f);
        return {round * 0.35f, round * 0.45f, round * 0.4f, round, std::clamp(spacing, 0, 2), borders};
    }

    struct Look
    {
        std::string_view id;           // as preferences.uiStyle keeps it
        std::string_view name;         // as the picker shows it
        std::string_view description;  // one line under the picker, and its tooltip
        Palettes::Palette palette;     // the editor's colors in this look (ImGui's onto them: UI/Theme.cpp)
        bool glass;                    // see-through, frosted panels over a gradient (or the user's wallpaper)
        // glass only: the gradient's deep color and its glow (the editor's colors come from the palette), and the two
        // colors that a couple of its lights lean toward
        Palettes::Color glassDeep;
        Palettes::Color glassGlow;
        Palettes::Color glassTintA;
        Palettes::Color glassTintB;
        Shape shape;
    };

    // The four looks of the references the editor's UI was drawn after: flat dark panels with a purple accent
    // (Studio), a black screen of big rounded cards (Cockpit), thin lines on charcoal with a lime accent (Motion) and
    // frosted glass over green (Glass). Their palettes: bg is the side panel's area, the rail and the timeline,
    // surface the card on it, raised the buttons and tabs (fields sit between surface and raised).
    inline constexpr std::array<Look, 4> BUILT_IN = {{
        {"studio",
         "Studio",
         "Flat, dark and compact: a purple accent",
         {"studio", "Studio", {0x121214}, {0x18181A}, {0x272729}, {0x36363B}, {0xE8E8EC}, {0x8E8E98}, {0x8A68EC},
          {0xFFFFFF}, {0x5FBF8F}, {0xE0B84F}, {0xE5575F}},
         false,
         {0},
         {0},
         {0},
         {0},
         {0.25f, 0.35f, 0.35f, 0.4f, 0, false}},
        {"cockpit",
         "Cockpit",
         "Black, with big rounded cards and a yellow accent",
         {"cockpit", "Cockpit", {0x0B0B0C}, {0x1C1C1E}, {0x2C2C2F}, {0x303033}, {0xF2F2F4}, {0x8B8B93}, {0xF2C94C},
          {0x17130A}, {0x5FBF8F}, {0xF2994A}, {0xFF453A}},
         false,
         {0},
         {0},
         {0},
         {0},
         {0.6f, 1.1f, 0.9f, 1.0f, 1, false}},
        {"motion",
         "Motion",
         "Charcoal panels with thin lines and a lime accent",
         {"motion", "Motion", {0x2A2A2A}, {0x242424}, {0x3A3A3A}, {0x4A4A4A}, {0xE6E6E6}, {0x969696}, {0xD2FD69},
          {0x10140A}, {0x2DA077}, {0xE6C229}, {0xE5484D}},
         false,
         {0},
         {0},
         {0},
         {0},
         {0.15f, 0.2f, 0.25f, 0.2f, 0, true}},
        {"glass",
         "Glass",
         "Frosted, see-through panels over green, with lime highlights",
         {"glass", "Glass", {0x0B130E}, {0x16201A}, {0x26352B}, {0x3C5242}, {0xEEF3EA}, {0x93A092}, {0xD1F561},
          {0x10170A}, {0x5FBF8F}, {0xE0B84F}, {0xE5575F}},
         true,
         {0x07100A},
         {0x3E6B35},
         {0xD1F561},
         {0x2F9E8F},
         {0.7f, 1.2f, 1.0f, 1.0f, 2, true}},
    }};

    // the look of an id; none for Classic and for an id that isn't one (which the editor treats as Classic)
    constexpr const Look* Find(std::string_view id)
    {
        for (const auto& look : BUILT_IN)
            if (look.id == id)
                return &look;
        return nullptr;
    }

    // whether an id is one that can be kept: Classic's or a built-in look's
    constexpr bool IsKnown(std::string_view id)
    {
        return id == CLASSIC_ID || Find(id) != nullptr;
    }
}  // namespace IWXMVM::UI::Styles
