#include "StdInclude.hpp"
#include "Test.hpp"

#include "UI/Styles.hpp"

#include <set>

using namespace IWXMVM::UI;

// The editor's looks: Classic and the built-in ones (UI/Styles.hpp)

namespace
{
    // WCAG's relative luminance and contrast ratio of two colors
    double Luminance(Palettes::Color color)
    {
        const auto channel = [](std::uint8_t value) {
            const double v = value / 255.0;
            return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel(color.R()) + 0.7152 * channel(color.G()) + 0.0722 * channel(color.B());
    }

    double Contrast(Palettes::Color a, Palettes::Color b)
    {
        const double la = Luminance(a), lb = Luminance(b);
        return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
    }
}  // namespace

TEST("four built-in looks, each with a name, a description and an id of its own, and none of them Classic's")
{
    CHECK(Styles::BUILT_IN.size() == 4);
    CHECK(Styles::CLASSIC_ID == "classic");
    std::set<std::string_view> ids, names;
    for (const auto& look : Styles::BUILT_IN)
    {
        ids.insert(look.id);
        names.insert(look.name);
        CHECK(!look.id.empty() && !look.name.empty() && !look.description.empty());
        CHECK(look.id != Styles::CLASSIC_ID);
        // (the palette is named for the look, as the pickers and ImGui's colors show it)
        CHECK(look.palette.id == look.id);
        CHECK(look.palette.name == look.name);
    }
    CHECK(ids.size() == Styles::BUILT_IN.size());
    CHECK(names.size() == Styles::BUILT_IN.size());
    CHECK(Styles::Find("studio") && Styles::Find("studio")->name == "Studio");
    CHECK(Styles::Find("cockpit") && Styles::Find("motion") && Styles::Find("glass"));
}

TEST("Classic and an id that isn't a look's find no look, which the editor shows as Classic")
{
    CHECK(Styles::Find("classic") == nullptr);
    CHECK(Styles::Find("") == nullptr);
    CHECK(Styles::Find("Studio") == nullptr);
    CHECK(Styles::Find("neon") == nullptr);
    CHECK(Styles::IsKnown("classic"));
    CHECK(Styles::IsKnown("studio") && Styles::IsKnown("cockpit") && Styles::IsKnown("motion") &&
          Styles::IsKnown("glass"));
    CHECK(!Styles::IsKnown(""));
    CHECK(!Styles::IsKnown("neon"));
    // (a palette's id isn't a look's: the two settings don't mix)
    CHECK(!Styles::IsKnown("mono"));
}

TEST("Classic's shape is the one the editor has always drawn, from the preferences' corners, spacing and borders")
{
    // (rounding 1, the default: frames .35 em, windows .45, popups .4, scrollbars 1)
    const auto round = Styles::ClassicShape(1.0f, 2, true);
    CHECK_NEAR(round.frame, 0.35f, 1e-6f);
    CHECK_NEAR(round.window, 0.45f, 1e-6f);
    CHECK_NEAR(round.popup, 0.40f, 1e-6f);
    CHECK_NEAR(round.scrollbar, 1.0f, 1e-6f);
    CHECK(round.spacing == 2 && round.borders);
    // square corners are still softly rounded, at .3 of the round ones' size
    const auto square = Styles::ClassicShape(0.0f, 0, false);
    CHECK_NEAR(square.frame, 0.105f, 1e-6f);
    CHECK_NEAR(square.window, 0.135f, 1e-6f);
    CHECK_NEAR(square.popup, 0.12f, 1e-6f);
    CHECK_NEAR(square.scrollbar, 0.3f, 1e-6f);
    CHECK(square.spacing == 0 && !square.borders);
    // values out of range are held to it, as the preferences hold them
    const auto beyond = Styles::ClassicShape(7.0f, 9, true);
    CHECK_NEAR(beyond.frame, round.frame, 1e-6f);
    CHECK(beyond.spacing == 2);
    const auto below = Styles::ClassicShape(-3.0f, -4, true);
    CHECK_NEAR(below.window, square.window, 1e-6f);
    CHECK(below.spacing == 0);
}

TEST("each look's shape is sane, and its cards are at least as round as its buttons")
{
    for (const auto& look : Styles::BUILT_IN)
    {
        const auto& shape = look.shape;
        CHECK(shape.frame > 0.0f && shape.frame <= 1.0f);
        CHECK(shape.window >= shape.frame && shape.window <= 1.5f);
        CHECK(shape.popup > 0.0f && shape.popup <= 1.5f);
        CHECK(shape.scrollbar > 0.0f && shape.scrollbar <= 1.0f);
        CHECK(shape.spacing >= 0 && shape.spacing <= 2);
    }
    // the four are told apart by their corners and spacing, as the pictures they follow are
    const auto& studio = Styles::Find("studio")->shape;
    const auto& cockpit = Styles::Find("cockpit")->shape;
    const auto& motion = Styles::Find("motion")->shape;
    const auto& glass = Styles::Find("glass")->shape;
    CHECK(cockpit.window > studio.window && cockpit.window > motion.window);
    CHECK(glass.window > cockpit.window);
    CHECK(motion.frame < studio.frame);
    CHECK(studio.spacing == 0 && motion.spacing == 0 && glass.spacing == 2);
    CHECK(motion.borders && glass.borders && !studio.borders && !cockpit.borders);
}

TEST("the looks' colors are told apart, and text, hints and the accent's own text stay readable on them")
{
    std::set<std::uint32_t> accents, backgrounds;
    for (const auto& look : Styles::BUILT_IN)
    {
        const auto& p = look.palette;
        accents.insert(p.accent.rgb);
        backgrounds.insert(p.bg.rgb);
        // text on the panels and the buttons, and the dimmer hints
        CHECK(Contrast(p.text, p.bg) >= 7.0);
        CHECK(Contrast(p.text, p.surface) >= 7.0);
        CHECK(Contrast(p.text, p.raised) >= 4.5);
        CHECK(Contrast(p.muted, p.surface) >= 3.5);
        CHECK(Contrast(p.muted, p.raised) >= 3.0);
        // the accent shows on the panel it sits on, and what is written on the accent shows on it
        CHECK(Contrast(p.accent, p.surface) >= 3.0);
        CHECK(Contrast(p.onAccent, p.accent) >= 3.5);
        // what is selected (a step toward the accent from the buttons' color, as UI/Theme.cpp draws it) keeps the text
        // readable, in the flat looks (the glass's are see-through washes of the accent)
        if (!look.glass)
            CHECK(Contrast(p.text, Palettes::Mix(p.raised, p.accent, 0.22f)) >= 4.5);
        // (the border isn't the panel's own color, so it shows)
        CHECK(p.border != p.surface);
    }
    CHECK(accents.size() == Styles::BUILT_IN.size());
    CHECK(backgrounds.size() == Styles::BUILT_IN.size());
}

TEST("the glass look has a gradient to glow in, and the flat ones have none")
{
    for (const auto& look : Styles::BUILT_IN)
    {
        if (look.glass)
        {
            CHECK(look.glassDeep.rgb != 0 && look.glassGlow.rgb != 0);
            CHECK(look.glassDeep != look.glassGlow);
            // the lights it leans toward are neither its own glow nor black
            CHECK(look.glassTintA != look.glassGlow && look.glassTintB != look.glassGlow);
            CHECK(look.glassTintA.rgb != 0 && look.glassTintB.rgb != 0);
            // the lightest the backdrop gets under the panels still takes the text
            CHECK(Contrast(look.palette.text, Palettes::Mix(look.glassDeep, look.glassGlow, 0.6f)) >= 7.0);
        }
        else
        {
            CHECK(look.glassDeep.rgb == 0 && look.glassGlow.rgb == 0);
            CHECK(look.glassTintA.rgb == 0 && look.glassTintB.rgb == 0);
        }
    }
    // (Glass is the only one that is)
    CHECK(Styles::Find("glass")->glass);
    CHECK(!Styles::Find("studio")->glass && !Styles::Find("cockpit")->glass && !Styles::Find("motion")->glass);
}
