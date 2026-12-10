#include "StdInclude.hpp"
#include "Layout.hpp"

#include "Mod.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "Components/CaptureManager.hpp"
#include "UI/UIManager.hpp"
#include "UI/Toasts.hpp"
#include "UI/Theme.hpp"
#include "Renderer.hpp"
#include "UI/Components/TimelineGraph.hpp"

namespace IWXMVM::UI::Layout
{
    namespace
    {
        // where the look in use puts the parts this frame (UI::Theme::CurrentPlacement), the room the splitters share
        // out, and the parts' places and cards (see LayoutMath::Place)
        LayoutMath::Placement placement;
        LayoutMath::Room room;
        LayoutMath::Places places;

        ImRect ToRect(const LayoutMath::Box& box)
        {
            return ImRect(box.left, box.top, box.right, box.bottom);
        }

        // a splitter being dragged: the size it had and where the mouse was when the drag started
        struct Drag
        {
            float size = 0.0f;
            float mouse = 0.0f;
        };
        std::optional<Drag> drag;

        std::vector<std::pair<std::string, ImRect>> splitters;

        // the layout's windows, behind every other one (the panel's tabs are windows of their own)
        constexpr std::array<std::string_view, 14> LAYOUT_WINDOWS = {
            "PrimaryRail",
            "##splitter.timeline",
            "##splitter.panel",
            "Timeline",
            "Demos",
            "Kills",
            "Camera",
            "Visuals",
            "Actors",
            "Players",
            "Capture",
            "PrimaryTabs",
            "GameView",
            "Background",
        };

        bool IsTimelineShown()
        {
            return Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo;
        }

        void SetSizes(const LayoutMath::Sizes& sizes)
        {
            auto& preferences = PreferencesConfiguration::Get();
            preferences.layoutPanel = sizes.panel;
            preferences.layoutTimeline = sizes.timeline;
            preferences.layoutTimelineWithGraph = sizes.timelineWithGraph;
        }

        // A splitter on an edge between two of the layout's windows, as a window of its own in front of them (so it
        // gets the mouse rather than them): the drag sets size to what it was plus how far the mouse went along,
        // times direction (-1 for a part on the far side of the edge, which the mouse going on makes smaller), a
        // double-click puts the default back. Returns whether it was let go (or reset), when the sizes are saved.
        bool DrawSplitter(const char* name, ImRect rect, bool vertical, float size, float direction,
                          const std::function<void(float)>& setSize, const std::function<void()>& reset)
        {
            splitters.emplace_back(name + 11, rect);  // (without "##splitter.")
            ImGui::SetNextWindowPos(rect.Min);
            ImGui::SetNextWindowSize(rect.GetSize());
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
            constexpr ImGuiWindowFlags flags =
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus;
            bool released = false;
            if (ImGui::Begin(name, nullptr, flags))
            {
                ImGui::BeginDisabled(Components::CaptureManager::Get().IsCapturing());
                ImGui::InvisibleButton("##drag", rect.GetSize());
                const bool hovered = ImGui::IsItemHovered();
                const bool active = ImGui::IsItemActive();
                const auto mouse = vertical ? ImGui::GetMousePos().x : ImGui::GetMousePos().y;
                if (ImGui::IsItemActivated())
                    drag = Drag{size, mouse};
                if (active && drag)
                    setSize(drag->size + direction * (mouse - drag->mouse));
                if (ImGui::IsItemDeactivated())
                {
                    drag.reset();
                    released = true;
                }
                // (the second click starts a drag too, which would put the size back while it is held)
                if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                {
                    drag.reset();
                    reset();
                    released = true;
                }
                if (hovered || active)
                {
                    ImGui::SetMouseCursor(vertical ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
                    const auto middle = vertical ? std::floor(rect.GetCenter().x) : std::floor(rect.GetCenter().y);
                    const auto from = vertical ? ImVec2(middle, rect.Min.y) : ImVec2(rect.Min.x, middle);
                    const auto to = vertical ? ImVec2(middle, rect.Max.y) : ImVec2(rect.Max.x, middle);
                    ImGui::GetWindowDrawList()->AddLine(
                        from, to, ImGui::GetColorU32(active ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered),
                        2.0f);
                }
                if (!active && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_NoSharedDelay))
                    ImGui::SetTooltip("Drag to resize, double-click for the default size");
                ImGui::EndDisabled();
            }
            ImGui::End();
            ImGui::PopStyleVar(3);
            return released;
        }
    }  // namespace

    LayoutMath::Sizes GetSizes()
    {
        const auto& preferences = PreferencesConfiguration::Get();
        return {preferences.layoutPanel, preferences.layoutTimeline, preferences.layoutTimelineWithGraph};
    }

    void Update()
    {
        const auto display = ImGui::GetIO().DisplaySize;
        const auto top = UIManager::Get().GetUIComponent(Component::MenuBar)->GetSize().y;
        const auto fontSize = ImGui::GetFontSize();
        placement = Theme::CurrentPlacement();
        const auto height = std::max(display.y - top, 0.0f);
        room = LayoutMath::GetRoom(placement, display.x, height, fontSize);
        auto layout = LayoutMath::Fit(room.width, room.height, fontSize, GetSizes(), IsTimelineShown(),
                                      TimelineGraph::IsOpen());
        // In a demo, the view as the game's frame is shaped (its back buffer, else the window): one too wide gives
        // what's over to the panel beside it, so the picture fills it without bars at the sides. One too tall keeps
        // its height, the picture with bars over and under it: the timeline is as high as it is dragged to (it took
        // what was over before, and a picture of a wide shape, 21:9, held it far up the window whatever the drag).
        // (Under the view's bar, GameView::DrawTopBar, which is the combo's height and its margins.)
        if (IsTimelineShown())
        {
            auto aspect = display.y > 0 ? display.x / display.y : 0.0f;
            if (const auto backBuffer = Renderer::GetBackBufferSize(); backBuffer && backBuffer->x > 0 && backBuffer->y > 0)
                aspect = backBuffer->x / backBuffer->y;
            const auto bar = ImGui::GetFrameHeight() + 20.0f;
            layout = LayoutMath::FitPicture(layout, aspect, bar, LayoutMath::Pixels(placement.inset, fontSize));
        }
        places = LayoutMath::Place(placement, display.x, top, height, fontSize, layout);
    }

    ImRect GetView()
    {
        return ToRect(places.view);
    }

    ImRect GetViewArea()
    {
        return ToRect(places.viewArea);
    }

    ImRect GetPanel()
    {
        return ToRect(places.panel);
    }

    ImRect GetPanelArea()
    {
        return ToRect(places.panelArea);
    }

    ImRect GetRail()
    {
        return ToRect(places.rail);
    }

    ImRect GetRailArea()
    {
        return ToRect(places.railArea);
    }

    float GetRailWidth()
    {
        return LayoutMath::RailWidth(ImGui::GetFontSize());
    }

    ImRect GetTimeline()
    {
        return ToRect(places.timeline);
    }

    ImRect GetTimelineArea()
    {
        return ToRect(places.timelineArea);
    }

    const LayoutMath::Placement& GetPlacement()
    {
        return placement;
    }

    void DrawSplitters()
    {
        splitters.clear();
        const auto fontSize = ImGui::GetFontSize();
        const auto half = std::max(std::floor(fontSize * 0.2f), 3.0f);
        const auto save = [] { Configuration::Get().Write(true); };

        // the panel's, on the edge between the view's place and the panel's, as tall as the panel's place: dragging
        // away from the panel makes it wider (toward the view's side, when the panel is on the right; the other way
        // when it is on the left)
        const auto edgeX = placement.panelLeft ? places.viewArea.left : places.viewArea.right;
        if (DrawSplitter(
                "##splitter.panel", ImRect(edgeX - half, places.panelArea.top, edgeX + half, places.panelArea.bottom),
                true, places.panelArea.Width(), placement.panelLeft ? 1.0f : -1.0f,
                [&](float pixels) { SetSizes(LayoutMath::SetPanel(GetSizes(), pixels, room.width, fontSize)); },
                [] {
                    auto sizes = GetSizes();
                    sizes.panel = LayoutMath::DEFAULT_PANEL;
                    SetSizes(sizes);
                }))
            save();

        if (IsTimelineShown())
        {
            const bool graph = TimelineGraph::IsOpen();
            const auto& area = places.timelineArea;
            if (DrawSplitter(
                    "##splitter.timeline", ImRect(area.left, area.top - half, area.right, area.top + half), false,
                    area.Height(), -1.0f,
                    [&](float pixels) {
                        SetSizes(LayoutMath::SetTimeline(GetSizes(), pixels, room.height, fontSize, graph));
                    },
                    [graph] {
                        auto sizes = GetSizes();
                        (graph ? sizes.timelineWithGraph : sizes.timeline) =
                            graph ? LayoutMath::DEFAULT_TIMELINE_WITH_GRAPH : LayoutMath::DEFAULT_TIMELINE;
                        SetSizes(sizes);
                    }))
                save();
        }

        // ImGui puts a window made with ImGuiWindowFlags_NoBringToFrontOnFocus behind all the others, so the
        // background, which covers the screen, would end up in front of those made before it, and the splitters
        // behind the windows they lie on: from the front, the splitters, the layout's windows, then the background
        for (const auto name : LAYOUT_WINDOWS)
        {
            if (const auto window = ImGui::FindWindowByName(name.data()))
                ImGui::BringWindowToDisplayBack(window);
        }
    }

    void Apply(Preset preset)
    {
        LayoutMath::Sizes sizes;
        switch (preset)
        {
            case Preset::Default:
                break;
            case Preset::Editing:
                sizes = {32.0f, 22.0f, 30.0f};
                break;
            case Preset::Watching:
                sizes = {LayoutMath::MIN_PANEL, LayoutMath::MIN_TIMELINE, LayoutMath::DEFAULT_TIMELINE_WITH_GRAPH};
                break;
        }
        Apply(sizes);
    }

    void Apply(const LayoutMath::Sizes& sizes)
    {
        const auto previous = GetSizes();
        SetSizes(sizes);
        if (!Configuration::Get().TryWrite(true))
        {
            SetSizes(previous);
            Toasts::Show("Could not apply the layout. Check write access to iris/config.json.");
        }
    }

    void SetScale(float scale)
    {
        PreferencesConfiguration::Get().uiScale = LayoutMath::ValidScale(scale);
        Configuration::Get().Write(true);
    }

    std::optional<ImRect> GetSplitter(std::string_view name)
    {
        for (const auto& [splitter, rect] : splitters)
        {
            if (splitter == name)
                return rect;
        }
        return std::nullopt;
    }
}  // namespace IWXMVM::UI::Layout
