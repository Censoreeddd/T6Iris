#pragma once

#include "UI/LayoutMath.hpp"
#include "UI/Motions.hpp"
#include "UI/Palettes.hpp"
#include "UI/Styles.hpp"

// The editor's colors from the palette of the preferences (preferences.palette, Mono by default), or from the palette
// of the built-in look that preferences.uiStyle chooses (UI/Styles.hpp): ImGui's style, and the editor's own colors
// that were hard-coded (favorites, misfits, notes, problems, the playhead, selections, links, cards). Colors that tell
// kinds apart (gaits, curve channels, kills, the timeline's marker kinds, the view's mode chips) keep their hues,
// which no grey could replace.
namespace IWXMVM::UI::Theme
{
    // The built-in look in use, with the colors the user changed in it; none for Classic. What the look is for the
    // editor: its palette and glass here, and how it places the parts and draws the tabs and the timeline below.
    const Styles::Look* CurrentLook();

    // a built-in look with the colors the user changed in it (the look itself, if none)
    Styles::Look Tinted(const Styles::Look& look);

    // the palette in use: a built-in look's, or Classic's
    const Palettes::Palette& Current();

    // where the tab rail, the side panel and the timeline sit, how the tabs are marked and how the timeline is drawn:
    // the built-in look's, or the layout the editor has always had
    LayoutMath::Placement CurrentPlacement();
    Styles::Tabs CurrentTabs();
    Styles::TimelineStyle CurrentTimeline();

    // how the editor moves: the style of animation the preferences choose (Motions.hpp), or the one the look in use goes
    // with (Classic's is Smooth, what the editor has always done)
    const Motions::Motion& CurrentMotion();

    // Classic's: the glass's from its gradient, the user's own for "custom" (preferences.customBackground and the
    // others), else the shared palette of preferences.palette, the default for one that isn't one. What the editor
    // shows while no built-in look is chosen, and what the picker's Classic tile shows whatever is chosen.
    const Palettes::Palette& Classic();

    ImVec4 Vec4(Palettes::Color color, float alpha = 1.0f);
    ImU32 U32(Palettes::Color color, float alpha = 1.0f);

    // The palette onto ImGui's colors. With Mono's light grey accent, what is selected or held is a lighter grey
    // than what is hovered, so it still stands out: hovers are a step of raised, selections a mix of it with the
    // accent that text stays readable on, and the accent itself goes to check marks, grabs and the playhead.
    void Apply();

    // ImGui's style for a font size: the shape (rounding, spacing, borders: a built-in look's own, or Classic's from
    // the preferences), then the colors of Apply
    void ApplyStyle(float fontSize);

    ImVec4 Favorite();  // a favorite's star
    ImVec4 Misfit();    // what doesn't fit an actor, and the Actors tab's warnings
    ImVec4 Note();      // a note's mark
    ImVec4 Problem();   // a key bound twice, Recording...
    ImVec4 Done();      // a step done
    ImU32 Playhead();
    ImU32 SelectionFill();  // a box dragged to select keys
    ImU32 SelectionEdge();
    ImU32 Card(float alpha = 1.0f);  // a card's or a toast's background
    ImVec4 Link(bool hovered);
    ImVec4 Keys();  // keys as the shortcuts list shows them

    // whether the editor is glass: a built-in look's, or Classic's (preferences.uiGlass)
    bool IsGlass();

    // The glass's liquid gradient (UI::Background): the deep color it glows in, the glow's, and the colors that two of
    // its lights lean toward. Classic's deep color and glow are the preferences' (uiGlassBase and uiGlassColor), a
    // built-in look's its own.
    struct Gradient
    {
        Palettes::Color deep;
        Palettes::Color glow;
        Palettes::Color tintA;
        Palettes::Color tintB;
    };
    Gradient GlassGradient();
    // Classic's, whichever look is in use
    Gradient ClassicGradient();
    // A soft round glow: a colour at a point fading out to nothing at a radius (scaled on y by squash), as a radial
    // gradient (a fan whose rim is clear)
    void DrawGlow(ImDrawList* draw, ImVec2 center, float radius, Palettes::Color color, float alpha,
                  float squash = 1.0f);
}  // namespace IWXMVM::UI::Theme
