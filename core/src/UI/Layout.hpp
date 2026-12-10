#pragma once
#include "UI/LayoutMath.hpp"

#include <imgui_internal.h>

// Where the editor's windows go: by default the view at the top left, the side panel (the tabs) to its right and the
// timeline under both, sized by the splitters between them, which config.json keeps (see LayoutMath); the built-in
// looks (UI/Styles.hpp) put them elsewhere: the tab rail on the left, the panel left of the view, the parts as cards
// with gaps between them, the timeline only under the view
namespace IWXMVM::UI::Layout
{
    // Once a frame, before the layout's windows: where they go this frame, from the window, the font and the
    // splitters
    void Update();

    // Where they go, in the window's coordinates (the timeline's is empty outside demos). Each part has a card, which is
    // what it is drawn on and its window fills, and a place, which its card is set in from (the room the splitters share
    // out, with the cards of a look that floats them a gap between). A look that sets the parts side by side
    // (Classic's) has the card of the view, the rail and the timeline be their place, and the panel's card its place with
    // a margin round it.
    ImRect GetView();
    ImRect GetViewArea();
    // the card the panel's tabs show on (inside the panel's place, with a margin)
    ImRect GetPanel();
    ImRect GetPanelArea();
    // the icon rail of the tabs, at the window's left or right edge as the look has it
    ImRect GetRail();
    ImRect GetRailArea();
    float GetRailWidth();
    ImRect GetTimeline();
    ImRect GetTimelineArea();
    // where the look in use puts them this frame (UI::Theme::CurrentPlacement)
    const LayoutMath::Placement& GetPlacement();

    // After the layout's windows: the splitters on the edges between them (a drag sizes the panel or the timeline, a
    // double-click puts it back), and the layout's windows put behind all the others, which ImGui would otherwise
    // draw in the order they were made (they keep their place when clicked, ImGuiWindowFlags_NoBringToFrontOnFocus)
    void DrawSplitters();

    // the layouts the View menu offers
    enum class Preset
    {
        Default,
        Editing,   // a wide panel and a tall timeline
        Watching,  // the view as big as it gets
    };
    void Apply(Preset preset);
    void Apply(const LayoutMath::Sizes& sizes);

    LayoutMath::Sizes GetSizes();
    // the UI scale (1 for the font sized from the window's width), saved at once
    void SetScale(float scale);

    // for the harness: a splitter ("panel", "timeline") as drawn last
    std::optional<ImRect> GetSplitter(std::string_view name);
}  // namespace IWXMVM::UI::Layout
