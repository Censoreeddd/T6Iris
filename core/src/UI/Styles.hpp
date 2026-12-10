#pragma once

#include "UI/LayoutMath.hpp"
#include "UI/Palettes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// The editor's looks: Classic, which is the editor as it has always been (its colors, corners, spacing and glass are
// the preferences' own, set under Preferences > Style), and the built-in ones below, each a whole look of its own
// (colors, corners, spacing, glass, where the tab rail, the side panel and the timeline sit, how the tabs and the
// timeline are drawn) that the preferences' own settings leave alone, so choosing one and going back to Classic loses
// nothing. A built-in look's colors can be changed (a Tint, kept per look), and put back. The preference is preferences.uiStyle (UI/Theme.hpp has what it does to the colors,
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

    // How the tab rail's buttons mark the tab shown (PrimaryTabs): a pill in the accent that slides to it (as Classic
    // has), a round button in the accent, a bar at the rail's edge beside a lit square, or only that bar and an
    // accent icon. The pages under the tab's name follow: a sunken track with a pill (the first two), or tabs with an
    // underline (the last two).
    enum class Tabs
    {
        Pill,
        Round,
        Bar,
        Line,
    };

    // The timeline's playhead handle on the ruler: a triangle (as Classic has it), a flag (a square with a point), a
    // dot, or a small square
    enum class Head
    {
        Triangle,
        Flag,
        Dot,
        Square,
    };

    // How the timeline is drawn apart from the corners and colours of every look: the playhead's handle and its line
    // (pixels wide, with a glow round it or not), and the ruler as a sunken strip (Classic) or flat, over a line
    struct TimelineStyle
    {
        Head head;
        float line;
        bool glow;
        bool flatRuler;
    };

    // How the buttons, fields and sliders are drawn, apart from the corners and the colours of every look: buttons a
    // fine outline over nothing until the mouse is over them (outlined) or filled; fields sunk into the panel they
    // are on (sunken) or standing a step up from it; frames taller (a multiplier on their padding above and below the
    // text) and a slider's knob a bar that many ems wide or, at 0, a circle as tall as the frame
    struct Controls
    {
        bool outlined;
        bool sunken;
        float tall;
        float knob;
    };

    // How a panel's section headers (ImGuiEx::CollapsingHeader) are drawn: a plain bar with a small triangle (Bar); a
    // soft bar with a stripe of the accent at its edge (Stripe); a line of text over a thin rule, with a small
    // triangle (Rule); small capitals in the muted colour with a round button at the right end (Caps); or a rounded
    // card with that button (Card). Classic's are ImGui's own.
    enum class Sections
    {
        Bar,
        Stripe,
        Rule,
        Caps,
        Card,
    };

    // How the sliders and drags (ImGuiEx::DragSlider) show their value: a field filled to it, with an edge (Fill); a
    // field with a line under it that runs to it (Line); a thin track with a knob on it (Track); or the number alone,
    // in the accent with a dotted line under it, as a compositor's values are to scrub (Scrub)
    enum class Sliders
    {
        Fill,
        Line,
        Track,
        Scrub,
    };

    // Where the readouts along the bottom of the picture (the output's size and rate, the film's time, REC), which sit
    // just over its bar of shortcuts, are: at its left, in its middle or at its right
    enum class Readouts
    {
        Left,
        Centre,
        Right,
    };

    // Classic's: the layout the editor has always had, its tabs a pill, its playhead a triangle with a line of two
    // pixels, filled buttons, fields a step up, frames as they have always been and a knob of 0.55 ems
    inline constexpr LayoutMath::Placement CLASSIC_PLACEMENT{};
    inline constexpr Tabs CLASSIC_TABS = Tabs::Pill;
    inline constexpr TimelineStyle CLASSIC_TIMELINE{Head::Triangle, 2.0f, false, false};
    inline constexpr Controls CLASSIC_CONTROLS{false, false, 1.0f, 0.55f};
    // (the style of animation Classic goes with: the editor's own, Smooth in UI/Motions.hpp)
    inline constexpr std::string_view CLASSIC_MOTION = "smooth";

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
        LayoutMath::Placement placement;  // where the tab rail, side panel, view and timeline sit
        Tabs tabs;
        TimelineStyle timeline;
        Controls controls;
        Sections sections;
        Sliders sliders;
        Readouts readouts;
        // the style of animation the look goes with (UI/Motions.hpp), which the user can set another in its place
        std::string_view motion = "smooth";
    };

    // The looks: the four of the references the editor's UI was drawn after (flat dark panels with a purple accent:
    // Studio; a black screen of big rounded cards: Cockpit; thin lines on charcoal with a lime accent: Motion; frosted
    // glass over green: Glass), and three in the manner of the editors that artists work in (neutral grey with
    // blue highlights, as a 3D package has it: Workbench; near-black with tabs along the top and cyan values to
    // scrub, as a compositor has them: Composite; and a light one of soft cards: Paper). Their palettes: bg is the
    // side panel's area, the rail and the timeline, surface the card on it, raised the buttons and tabs (fields sit
    // between surface and raised). Besides colours, each has its own corners, spacing, layout, tabs, section
    // headers, sliders, readouts, timeline and way of moving, so they differ in more than their paint.
    inline constexpr std::array<Look, 7> BUILT_IN = {{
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
         {0.25f, 0.35f, 0.35f, 0.4f, 0, false},
         // the rail on the left, the panel on the right, all of it side by side, flat
         {true, false, false, 0.0f, 0.0f, 0.0f},
         Tabs::Bar,
         {Head::Flag, 2.0f, false, true},
         // fields sunk into the panel, a small square knob
         {false, true, 1.0f, 0.4f},
         // headers with a stripe of the accent, fields filled to their value, readouts at the right
         Sections::Stripe,
         Sliders::Fill,
         Readouts::Right, "smooth"},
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
         {0.6f, 1.1f, 0.9f, 1.0f, 1, false},
         // cards: the rail on the left, the panel down the right with the timeline only under the view
         {true, false, true, 0.3f, 0.3f, 0.0f},
         Tabs::Round,
         {Head::Dot, 1.5f, false, false},
         // taller pills, a big round knob
         {false, false, 1.35f, 0.0f},
         // headers in small capitals, thin tracks with a knob, readouts at the left like a flight's
         Sections::Caps,
         Sliders::Track,
         Readouts::Left, "springy"},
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
         {0.15f, 0.2f, 0.25f, 0.2f, 0, true},
         // the rail and the panel both on the left, side by side, thin lines
         {true, true, false, 0.0f, 0.0f, 0.0f},
         Tabs::Line,
         {Head::Square, 1.0f, false, true},
         // buttons as fine outlines, fields sunk and outlined, a thin knob
         {true, true, 1.0f, 0.3f},
         // headers over a rule, a line under a value that runs to it, readouts in the middle
         Sections::Rule,
         Sliders::Line,
         Readouts::Centre, "pulse"},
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
         {0.7f, 1.2f, 1.0f, 1.0f, 2, true},
         // frosted cards floating over the gradient: the rail and the panel on the right, the timeline under them
         {false, false, false, 0.35f, 0.35f, 0.0f},
         Tabs::Pill,
         {Head::Dot, 2.0f, true, false},
         // frosted panes a little taller, a round knob
         {false, false, 1.15f, 0.0f},
         // headers as frosted cards, fields filled round to their value, readouts in the middle like pills
         Sections::Card,
         Sliders::Fill,
         Readouts::Centre, "liquid"},
        {"workbench",
         "Workbench",
         "Neutral grey and compact, with outlines and a blue accent, in the manner of a 3D package",
         {"workbench", "Workbench", {0x232323}, {0x2E2E2E}, {0x474747}, {0x181818}, {0xDADADA}, {0x9C9C9C}, {0x4B7BD1},
          {0xFFFFFF}, {0x6BAF6B}, {0xE8A33D}, {0xD9534F}},
         false,
         {0},
         {0},
         {0},
         {0},
         {0.22f, 0.22f, 0.25f, 0.2f, 0, true},
         // the rail on the left, the panel down the right, the timeline only under the view, all flat
         {true, false, true, 0.0f, 0.0f, 0.0f},
         Tabs::Bar,
         {Head::Triangle, 1.5f, false, true},
         // fields as filled as the buttons, a small knob
         {false, false, 0.9f, 0.4f},
         // headers as ImGui's own bars, fields filled to their value, readouts at the right
         Sections::Bar,
         Sliders::Fill,
         Readouts::Right, "quick"},
        {"composite",
         "Composite",
         "Near-black, with tabs along the top and cyan values to scrub, in the manner of a compositor",
         {"composite", "Composite", {0x1A1A1A}, {0x232323}, {0x383838}, {0x0E0E0E}, {0xCDCDCD}, {0x8C8C8C}, {0x3DB8F5},
          {0x08141C}, {0x5CC28A}, {0xE5B54A}, {0xE5575F}},
         false,
         {0},
         {0},
         {0},
         {0},
         {0.12f, 0.12f, 0.15f, 0.15f, 0, true},
         // the panel at the left with its tabs along its top, the view beside it, the timeline under both
         {false, true, false, 0.0f, 0.0f, 0.0f, true},
         Tabs::Line,
         {Head::Flag, 1.0f, false, true},
         // buttons as fine outlines, fields sunk into the panel
         {true, true, 0.9f, 0.3f},
         // headers over a rule, values as numbers to scrub, readouts at the left
         Sections::Rule,
         Sliders::Scrub,
         Readouts::Left, "quick"},
        {"paper",
         "Paper",
         "Light and airy, with soft rounded cards and a teal accent",
         {"paper", "Paper", {0xDCE0E7}, {0xF7F8FA}, {0xE3E7EE}, {0xC3C9D4}, {0x1B2028}, {0x667085}, {0x0B8A7B},
          {0xFFFFFF}, {0x2E9E5B}, {0xB7791F}, {0xD64545}},
         false,
         {0},
         {0},
         {0},
         {0},
         {0.5f, 0.8f, 0.7f, 0.8f, 1, true},
         // cards: the rail and the panel at the left, the timeline only under the view
         {true, true, true, 0.3f, 0.3f, 0.0f},
         Tabs::Round,
         {Head::Dot, 2.0f, false, false},
         // taller buttons and fields, a round knob
         {false, false, 1.2f, 0.0f},
         // headers as cards, thin tracks with a knob, readouts in the middle
         Sections::Card,
         Sliders::Track,
         Readouts::Centre, "springy"},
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

    // The colors a user changed in a built-in look (0xRRGGBB each), or none for the look's own: the editor's
    // background, text and accent, and for glass the gradient's deep color and its glow
    struct Tint
    {
        std::optional<std::uint32_t> background;
        std::optional<std::uint32_t> text;
        std::optional<std::uint32_t> accent;
        std::optional<std::uint32_t> deep;
        std::optional<std::uint32_t> glow;

        bool Any() const
        {
            return background || text || accent || deep || glow;
        }
        bool operator==(const Tint&) const = default;
    };

    // The look with the user's colors in it. The palette's other colors follow the ones changed, so the look keeps its
    // depth: the surfaces, the raised buttons and the borders lie as far along from the background to the text as they
    // did in the look, and the muted text too (from a new background and text, whichever of them changed); a new accent
    // brings the text on it (black or white, whichever is read best) and the glass's lights that lean toward the
    // accent. The status colors, the corners and where the parts sit are the look's own, whatever the colors.
    inline Look WithTint(Look look, const Tint& tint)
    {
        using Palettes::Color;
        using Palettes::Mix;
        const auto own = look.palette;
        const auto color = [](const std::optional<std::uint32_t>& value, Color fallback) {
            return value ? Color{*value & 0xFFFFFF} : fallback;
        };
        if (tint.background || tint.text)
        {
            const auto bg = color(tint.background, own.bg);
            const auto text = color(tint.text, own.text);
            // A color as far along from the new background to the new text as it lay in the look, each channel by its
            // own measure (so a green-tinted surface stays tinted), a step above or below the background as it was
            const auto shade = [&](Color of) {
                const auto mean = [](Color c) { return (static_cast<float>(c.R()) + c.G() + c.B()) / 3.0f; };
                const auto overall = std::abs(mean(own.text) - mean(own.bg)) < 1.0f
                                         ? 0.5f
                                         : (mean(of) - mean(own.bg)) / (mean(own.text) - mean(own.bg));
                const auto channel = [&](std::uint8_t ownBg, std::uint8_t ownText, std::uint8_t ownOf, std::uint8_t newBg,
                                         std::uint8_t newText) {
                    const auto span = static_cast<float>(ownText) - static_cast<float>(ownBg);
                    const auto along = std::clamp(
                        std::abs(span) < 8.0f ? overall : (static_cast<float>(ownOf) - static_cast<float>(ownBg)) / span,
                        -0.5f, 1.0f);
                    const auto value = static_cast<float>(newBg) + (static_cast<float>(newText) - newBg) * along + 0.5f;
                    return static_cast<std::uint32_t>(std::clamp(value, 0.0f, 255.0f));
                };
                return Color{channel(own.bg.R(), own.text.R(), of.R(), bg.R(), text.R()) << 16 |
                             channel(own.bg.G(), own.text.G(), of.G(), bg.G(), text.G()) << 8 |
                             channel(own.bg.B(), own.text.B(), of.B(), bg.B(), text.B())};
            };
            look.palette.bg = bg;
            look.palette.text = text;
            look.palette.surface = shade(own.surface);
            look.palette.raised = shade(own.raised);
            look.palette.border = shade(own.border);
            look.palette.muted = shade(own.muted);
        }
        if (tint.accent)
        {
            const Color accent{*tint.accent & 0xFFFFFF};
            look.palette.accent = accent;
            look.palette.onAccent =
                accent.R() * 0.299f + accent.G() * 0.587f + accent.B() * 0.114f > 150.0f ? Color{0x111111} : Color{0xFFFFFF};
            // (the glass's light that leans toward the accent: its own color was the accent's)
            if (look.glass && own.accent == look.glassTintA)
                look.glassTintA = accent;
        }
        look.glassDeep = color(tint.deep, look.glassDeep);
        look.glassGlow = color(tint.glow, look.glassGlow);
        return look;
    }
}  // namespace IWXMVM::UI::Styles
