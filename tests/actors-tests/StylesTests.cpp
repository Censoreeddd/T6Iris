#include "StdInclude.hpp"
#include "Test.hpp"

#include "UI/Motions.hpp"
#include "UI/Styles.hpp"
#include "UI/StylesJson.hpp"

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

    // How far along from the palette's background to its text a color is, by luminance: 0 at the background and 1 at the
    // text, whichever of them is the lighter (below 0 on the other side of the background, as Motion's surface is, and
    // the outlines of Workbench and Composite)
    double Along(const Palettes::Palette& p, Palettes::Color c)
    {
        const double span = Luminance(p.text) - Luminance(p.bg);
        return std::abs(span) < 1e-6 ? 0.0 : (Luminance(c) - Luminance(p.bg)) / span;
    }

    // a border that lies below the buttons (an outline), not above them as the other looks' do
    bool HasOutline(const Palettes::Palette& p)
    {
        return Along(p, p.border) < Along(p, p.raised);
    }
}  // namespace

TEST("seven built-in looks, each with a name, a description and an id of its own, and none of them Classic's")
{
    CHECK(Styles::BUILT_IN.size() == 7);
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
    CHECK(Styles::Find("workbench") && Styles::Find("workbench")->name == "Workbench");
    CHECK(Styles::Find("composite") && Styles::Find("composite")->name == "Composite");
    CHECK(Styles::Find("paper") && Styles::Find("paper")->name == "Paper");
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
    CHECK(Styles::IsKnown("workbench") && Styles::IsKnown("composite") && Styles::IsKnown("paper"));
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
    // the first four are told apart by their corners and spacing, as the pictures they follow are
    const auto& studio = Styles::Find("studio")->shape;
    const auto& cockpit = Styles::Find("cockpit")->shape;
    const auto& motion = Styles::Find("motion")->shape;
    const auto& glass = Styles::Find("glass")->shape;
    CHECK(cockpit.window > studio.window && cockpit.window > motion.window);
    CHECK(glass.window > cockpit.window);
    CHECK(motion.frame < studio.frame);
    CHECK(studio.spacing == 0 && motion.spacing == 0 && glass.spacing == 2);
    CHECK(motion.borders && glass.borders && !studio.borders && !cockpit.borders);
    // and the three after them: a 3D package's neutral and square-ish, a compositor's squarer still, and paper's
    // rounded, all outlined (a light look has fields nothing else would show)
    const auto& workbench = Styles::Find("workbench")->shape;
    const auto& composite = Styles::Find("composite")->shape;
    const auto& paper = Styles::Find("paper")->shape;
    CHECK(composite.frame <= workbench.frame && workbench.frame <= studio.frame);
    CHECK(paper.window > studio.window && paper.popup > studio.popup);
    CHECK(workbench.borders && composite.borders && paper.borders);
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
    CHECK(!Styles::Find("workbench")->glass && !Styles::Find("composite")->glass && !Styles::Find("paper")->glass);
}

TEST("each look places the parts its own way, which Classic's layout is none of")
{
    CHECK(Styles::CLASSIC_PLACEMENT == LayoutMath::Placement{});
    CHECK(!Styles::CLASSIC_PLACEMENT.railTop);
    // what Classic has always had: the panel's card 0.45 ems in, the rest side by side, the rail on the right
    CHECK(!Styles::CLASSIC_PLACEMENT.railLeft && !Styles::CLASSIC_PLACEMENT.panelLeft &&
          !Styles::CLASSIC_PLACEMENT.timelineBeside);
    CHECK_NEAR(Styles::CLASSIC_PLACEMENT.edge, 0.0f, 0.0f);
    CHECK_NEAR(Styles::CLASSIC_PLACEMENT.inset, 0.0f, 0.0f);
    CHECK_NEAR(Styles::CLASSIC_PLACEMENT.panelMargin, 0.45f, 0.0f);
    for (std::size_t i = 0; i < Styles::BUILT_IN.size(); ++i)
    {
        const auto& look = Styles::BUILT_IN[i];
        CHECK(!(look.placement == Styles::CLASSIC_PLACEMENT));
        for (std::size_t j = i + 1; j < Styles::BUILT_IN.size(); ++j)
            CHECK(!(look.placement == Styles::BUILT_IN[j].placement));
        // (cards need both a gap and a margin; side by side parts neither)
        CHECK(look.placement.edge >= 0.0f && look.placement.inset >= 0.0f && look.placement.panelMargin >= 0.0f);
        CHECK(look.placement.edge <= 1.0f && look.placement.inset <= 1.0f && look.placement.panelMargin <= 1.0f);
        const bool cards = look.placement.inset > 0.0f;
        if (cards)
            CHECK(look.placement.edge > 0.0f);
        else
            CHECK_NEAR(look.placement.edge, 0.0f, 0.0f);
        // (a look of cards has the cards' own inset; the panel's own margin is Classic's)
        if (cards)
            CHECK_NEAR(look.placement.panelMargin, 0.0f, 0.0f);
    }
    // the glass is of floating cards, and the rest differ in which side the parts are on
    CHECK(Styles::Find("glass")->placement.inset > 0.0f);
    CHECK(Styles::Find("cockpit")->placement.timelineBeside);
    CHECK(Styles::Find("motion")->placement.panelLeft);
    CHECK(Styles::Find("studio")->placement.railLeft && !Styles::Find("studio")->placement.panelLeft);
    // Composite alone has its tabs as a row along the panel's top (and so no rail), Paper has cards like Glass's
    for (const auto& look : Styles::BUILT_IN)
        CHECK(look.placement.railTop == (look.id == "composite"));
    CHECK(Styles::Find("paper")->placement.inset > 0.0f);
}

TEST("each look's tabs and timeline are drawn their own way, and the glass's playhead glows")
{
    CHECK(Styles::CLASSIC_TABS == Styles::Tabs::Pill);
    CHECK(Styles::CLASSIC_TIMELINE.head == Styles::Head::Triangle);
    CHECK_NEAR(Styles::CLASSIC_TIMELINE.line, 2.0f, 0.0f);
    CHECK(!Styles::CLASSIC_TIMELINE.glow && !Styles::CLASSIC_TIMELINE.flatRuler);
    std::set<int> tabs, heads;
    for (const auto& look : Styles::BUILT_IN)
    {
        tabs.insert(static_cast<int>(look.tabs));
        heads.insert(static_cast<int>(look.timeline.head));
        CHECK(look.timeline.line >= 1.0f && look.timeline.line <= 3.0f);
        // (a glow is for glass)
        CHECK(!look.timeline.glow || look.glass);
    }
    // every tab style is some look's (Glass keeps the pill, which glows there), and a handle of three kinds at least
    CHECK(tabs.size() == 4);
    CHECK(heads.size() >= 3);
    CHECK(Styles::Find("glass")->timeline.glow);
}

TEST("each look draws its section headers, sliders and readouts in a style, and every style is some look's")
{
    std::set<int> sections, sliders, readouts;
    for (const auto& look : Styles::BUILT_IN)
    {
        sections.insert(static_cast<int>(look.sections));
        sliders.insert(static_cast<int>(look.sliders));
        readouts.insert(static_cast<int>(look.readouts));
    }
    // (five ways to draw a header, four a slider, three places for the readouts at the bottom of the view)
    CHECK(sections.size() == 5);
    CHECK(sliders.size() == 4);
    CHECK(readouts.size() == 3);
    // no two looks have the same three: that is half of what tells them apart (the rest are the corners, the placement,
    // the tabs, the timeline and the colors)
    for (std::size_t a = 0; a < Styles::BUILT_IN.size(); ++a)
        for (std::size_t b = a + 1; b < Styles::BUILT_IN.size(); ++b)
        {
            const auto& x = Styles::BUILT_IN[a];
            const auto& y = Styles::BUILT_IN[b];
            CHECK(x.sections != y.sections || x.sliders != y.sliders || x.readouts != y.readouts);
        }
    // a tint, which only changes colors, leaves them as they are
    Styles::Tint tint;
    tint.accent = 0xFF3B30;
    for (const auto& look : Styles::BUILT_IN)
    {
        const auto tinted = Styles::WithTint(look, tint);
        CHECK(tinted.sections == look.sections && tinted.sliders == look.sliders && tinted.readouts == look.readouts);
        CHECK(tinted.motion == look.motion);
    }
    // Composite's values are numbers to scrub, Cockpit's and Paper's sliders have tracks, which have no field to outline
    CHECK(Styles::Find("composite")->sliders == Styles::Sliders::Scrub);
    CHECK(Styles::Find("cockpit")->sliders == Styles::Sliders::Track);
    CHECK(Styles::Find("paper")->sliders == Styles::Sliders::Track);
}

TEST("Classic's controls are the ones the editor has always had, and each look draws its own")
{
    // filled buttons, fields a step up, frames at their usual height and a knob of 0.55 ems
    CHECK(!Styles::CLASSIC_CONTROLS.outlined && !Styles::CLASSIC_CONTROLS.sunken);
    CHECK_NEAR(Styles::CLASSIC_CONTROLS.tall, 1.0f, 0.0f);
    CHECK_NEAR(Styles::CLASSIC_CONTROLS.knob, 0.55f, 0.0f);

    for (const auto& look : Styles::BUILT_IN)
    {
        const auto& controls = look.controls;
        // frames a touch shorter than usual (the compact looks') or taller, and not twice as tall
        CHECK(controls.tall >= 0.85f && controls.tall <= 1.6f);
        // a knob of 0 is a circle, else a bar of 0.2 to 0.8 ems
        CHECK(controls.knob == 0.0f || (controls.knob >= 0.2f && controls.knob <= 0.8f));
        // an outline is what a button has when frames are bordered: without borders it would have nothing
        CHECK(!controls.outlined || look.shape.borders);
    }
    // no two looks draw their controls alike
    for (std::size_t a = 0; a < Styles::BUILT_IN.size(); ++a)
        for (std::size_t b = a + 1; b < Styles::BUILT_IN.size(); ++b)
        {
            const auto& x = Styles::BUILT_IN[a].controls;
            const auto& y = Styles::BUILT_IN[b].controls;
            CHECK(x.outlined != y.outlined || x.sunken != y.sunken || x.tall != y.tall || x.knob != y.knob);
        }
    // Motion's buttons are outlines and its fields and Studio's sunk, Cockpit's and Glass's knobs circles
    CHECK(Styles::Find("motion")->controls.outlined);
    CHECK(Styles::Find("motion")->controls.sunken && Styles::Find("studio")->controls.sunken);
    CHECK(Styles::Find("cockpit")->controls.knob == 0.0f && Styles::Find("glass")->controls.knob == 0.0f);
    // a tint changes colors and leaves how the controls are drawn alone
    Styles::Tint tint;
    tint.accent = 0xFF3B30;
    const auto tinted = Styles::WithTint(*Styles::Find("motion"), tint);
    CHECK(tinted.controls.outlined == Styles::Find("motion")->controls.outlined);
    CHECK_NEAR(tinted.controls.knob, Styles::Find("motion")->controls.knob, 0.0f);
}

namespace
{
    bool SameColors(const Palettes::Palette& a, const Palettes::Palette& b, int tolerance = 0)
    {
        const auto close = [&](Palettes::Color x, Palettes::Color y) {
            return std::abs(static_cast<int>(x.R()) - y.R()) <= tolerance &&
                   std::abs(static_cast<int>(x.G()) - y.G()) <= tolerance &&
                   std::abs(static_cast<int>(x.B()) - y.B()) <= tolerance;
        };
        return close(a.bg, b.bg) && close(a.surface, b.surface) && close(a.raised, b.raised) && close(a.border, b.border) &&
               close(a.text, b.text) && close(a.muted, b.muted) && close(a.accent, b.accent) &&
               close(a.onAccent, b.onAccent) && close(a.ok, b.ok) && close(a.warn, b.warn) && close(a.bad, b.bad);
    }
}  // namespace

TEST("a look without a tint is as it was, and a tint says whether it has any")
{
    CHECK(!Styles::Tint{}.Any());
    Styles::Tint tint;
    tint.deep = 0x102030;
    CHECK(tint.Any());
    for (const auto& look : Styles::BUILT_IN)
    {
        const auto same = Styles::WithTint(look, {});
        CHECK(SameColors(same.palette, look.palette));
        CHECK(same.glassDeep == look.glassDeep && same.glassGlow == look.glassGlow &&
              same.glassTintA == look.glassTintA && same.glassTintB == look.glassTintB);
        CHECK(same.id == look.id && same.glass == look.glass);
    }
}

TEST("a new accent changes the accent and the text on it and nothing else of the palette")
{
    for (const auto& look : Styles::BUILT_IN)
    {
        Styles::Tint tint;
        tint.accent = 0xFF3B30;  // a red that white text reads best on
        const auto tinted = Styles::WithTint(look, tint);
        CHECK(tinted.palette.accent == Palettes::Color{0xFF3B30});
        CHECK(tinted.palette.onAccent == Palettes::Color{0xFFFFFF});
        CHECK(Contrast(tinted.palette.onAccent, tinted.palette.accent) >= 3.0);
        auto restored = tinted.palette;
        restored.accent = look.palette.accent;
        restored.onAccent = look.palette.onAccent;
        CHECK(SameColors(restored, look.palette));
        // the corners, placement and tab style are the look's
        CHECK(tinted.shape.frame == look.shape.frame && tinted.placement == look.placement &&
              tinted.tabs == look.tabs);
    }
    // a light accent has dark text on it
    Styles::Tint light;
    light.accent = 0xF0F0A0;
    CHECK(Styles::WithTint(*Styles::Find("studio"), light).palette.onAccent == Palettes::Color{0x111111});
    // the glass's light that leaned toward its accent follows it, and the other doesn't
    const auto* glass = Styles::Find("glass");
    const auto glassTinted = Styles::WithTint(*glass, light);
    CHECK(glassTinted.glassTintA == Palettes::Color{0xF0F0A0});
    CHECK(glassTinted.glassTintB == glass->glassTintB);
}

TEST("a new background or text brings the surfaces, buttons, borders and muted text with it")
{
    for (const auto& look : Styles::BUILT_IN)
    {
        // the look's own colors give the look back
        Styles::Tint own;
        own.background = look.palette.bg.rgb;
        own.text = look.palette.text.rgb;
        CHECK(SameColors(Styles::WithTint(look, own).palette, look.palette));

        // a purple background (with light text, for a look whose own is dark: that is a look of the other kind): the
        // surfaces lie on the side of it that the look's did (Motion's are a step under its background), the buttons
        // above them, the borders above those (but for an outline, which lies below the buttons), and the text and the
        // muted text stay readable
        Styles::Tint purple;
        purple.background = 0x1A0A2E;
        if (Luminance(look.palette.text) < Luminance(look.palette.bg))
            purple.text = 0xECE6F5;
        const auto p = Styles::WithTint(look, purple).palette;
        CHECK(p.bg == Palettes::Color{0x1A0A2E});
        CHECK((Along(p, p.surface) >= 0.0) == (Along(look.palette, look.palette.surface) >= 0.0));
        CHECK(Along(p, p.raised) >= Along(p, p.surface));
        if (!HasOutline(look.palette))
            CHECK(Along(p, p.border) >= Along(p, p.raised) - 0.01);
        CHECK(Along(p, p.muted) > 0.0 && Along(p, p.muted) < 1.0);
        CHECK(Contrast(p.text, p.surface) >= 7.0);
        CHECK(Contrast(p.muted, p.surface) >= 3.0);
        // the accent and the status colors are as they were
        CHECK(p.accent == look.palette.accent && p.ok == look.palette.ok && p.bad == look.palette.bad);
    }
}

TEST("a light background with dark text makes a light look whose surfaces step toward the text")
{
    Styles::Tint light;
    light.background = 0xF2F2F4;
    light.text = 0x1C1C20;
    for (const auto& look : Styles::BUILT_IN)
    {
        const auto p = Styles::WithTint(look, light).palette;
        // each step goes from the background toward the text, so the buttons are a little darker, the borders darker still
        // (and the surface too, but for Motion's, which is a step under its background, so over a light one, and for
        // Paper's, which stands over its background)
        CHECK((Along(p, p.surface) >= 0.0) == (Along(look.palette, look.palette.surface) >= 0.0));
        CHECK(Along(p, p.raised) >= Along(p, p.surface));
        if (!HasOutline(look.palette))
            CHECK(Along(p, p.border) >= Along(p, p.raised) - 0.01);
        CHECK(Luminance(p.muted) < Luminance(p.bg) && Luminance(p.muted) > Luminance(p.text));
        CHECK(Contrast(p.text, p.surface) >= 7.0);
    }
}

TEST("the glass's gradient takes a deep color and a glow of the user's, and a flat look's is left alone")
{
    Styles::Tint tint;
    tint.deep = 0x101040;
    tint.glow = 0x4060FF;
    const auto glass = Styles::WithTint(*Styles::Find("glass"), tint);
    CHECK(glass.glassDeep == Palettes::Color{0x101040});
    CHECK(glass.glassGlow == Palettes::Color{0x4060FF});
    // (the editor's colors are the palette's, which a gradient's colors don't change)
    CHECK(SameColors(glass.palette, Styles::Find("glass")->palette));
    // a flat look holds the colors but doesn't use them
    const auto studio = Styles::WithTint(*Styles::Find("studio"), tint);
    CHECK(!studio.glass);
}

TEST("the colors a user changed are kept as numbers per look and come back the same")
{
    Styles::Tints tints;
    tints["studio"].accent = 0xFF3B30;
    tints["studio"].background = 0x000000;  // a color that is black is a color
    tints["glass"].deep = 0x101040;
    tints["glass"].glow = 0x4060FF;
    tints["motion"];  // a look without a change keeps nothing
    const auto json = Styles::TintsToJson(tints);
    CHECK(json.is_object());
    CHECK(json.size() == 2);
    CHECK(json["studio"]["accent"].get<std::uint32_t>() == 0xFF3B30);
    CHECK(json["studio"]["background"].get<std::uint32_t>() == 0);
    CHECK(!json["studio"].contains("text"));
    CHECK(!json.contains("motion"));

    // through the file's text and back
    const auto read = Styles::TintsFromJson(nlohmann::json::parse(json.dump()));
    CHECK(read.size() == 2);
    CHECK(read.at("studio") == tints.at("studio"));
    CHECK(read.at("glass") == tints.at("glass"));
    CHECK(!read.contains("motion"));
}

TEST("a file with colors that make no sense gives the looks' own, not a crash")
{
    // not an object, an id this version doesn't have, a look that isn't an object, a color that isn't a number
    CHECK(Styles::TintsFromJson(nlohmann::json::parse("[1,2]")).empty());
    CHECK(Styles::TintsFromJson(nlohmann::json::parse("null")).empty());
    CHECK(Styles::TintsFromJson(nlohmann::json::parse(R"({"hologram":{"accent":255}})")).empty());
    CHECK(Styles::TintsFromJson(nlohmann::json::parse(R"({"studio":5})")).empty());
    const auto odd = Styles::TintsFromJson(
        nlohmann::json::parse(R"({"studio":{"accent":"red","text":1.5,"background":null,"deep":16711935}})"));
    CHECK(odd.size() == 1);
    CHECK(!odd.at("studio").accent && !odd.at("studio").text && !odd.at("studio").background);
    CHECK(odd.at("studio").deep == 0xFF00FFu);
    // more than 24 bits, or a negative number, are cut to a color
    const auto wide = Styles::TintsFromJson(nlohmann::json::parse(R"({"glass":{"glow":4294967295,"deep":-1}})"));
    CHECK(wide.at("glass").glow == 0xFFFFFFu);
    CHECK(wide.at("glass").deep == 0xFFFFFFu);
}

TEST("each look goes with a style of animation that exists, and Classic with the editor's own")
{
    std::set<std::string_view> used;
    for (const auto& look : Styles::BUILT_IN)
    {
        CHECK(Motions::Find(look.motion) != nullptr);
        used.insert(look.motion);
    }
    // (Classic has always had Smooth)
    CHECK(Styles::CLASSIC_MOTION == Motions::SMOOTH_ID);
    CHECK(Motions::Find(Styles::CLASSIC_MOTION) != nullptr);
    // the looks don't all move alike: at least four of the six styles are some look's, and the glass is the liquid one
    CHECK(used.size() >= 4);
    CHECK(Styles::Find("glass")->motion == "liquid");
    CHECK(Styles::Find("studio")->motion == Motions::SMOOTH_ID);
    // and Off is nobody's: it is for the user to choose
    CHECK(!used.contains("off"));
}
