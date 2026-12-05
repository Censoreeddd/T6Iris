#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "Components/FrozenSpans.hpp"
#include "Components/Markers.hpp"
#include "frozen.inc"

#ifdef WITH_IMGUI
#include "imgui_internal.h"
#include "UI/MarkerSearch.hpp"
#endif

using namespace IWXMVM;
static std::uint32_t playhead = 0;
static std::vector<Types::FrozenSpan> spans{{50, 50, false}};
static const std::vector<Components::Markers::Marker> markers{{1, 80, "cut one"}, {2, 130, "Cut ##two"}};

namespace IWXMVM::Types
{
    struct Keyframe { std::uint32_t tick; };
}

namespace IWXMVM::Components
{
    namespace Markers
    {
        const std::vector<Marker>& GetAll() { return markers; }
    }
    namespace Playback
    {
        bool paused = false;
        std::uint32_t GetTimelineTick() { return playhead; }
        void TogglePaused() { paused = !paused; }
        bool IsPaused() { return paused; }
    }
    namespace Rewinding
    {
        bool active = false;
        bool IsRewinding() { return active; }
    }
    struct CaptureManager
    {
        bool capturing = false;
        bool restarting = false;
        static CaptureManager& Get() { static CaptureManager manager; return manager; }
        bool IsCapturing() const { return capturing; }
        bool IsRestarting() const { return restarting; }
    };
    namespace Actors
    {
        struct Clip { std::uint32_t start; };
        struct Actor
        {
            std::vector<Clip> clips{{90}}, faceClips{{100}};
            std::vector<Types::Keyframe> events{{70}}, keys{{30}};
        };
        const std::vector<Actor>& GetActors() { static std::vector<Actor> actors(1); return actors; }
    }
}

namespace IWXMVM::UI
{
    struct KeyframeManager
    {
        static KeyframeManager& Get() { static KeyframeManager keys; return keys; }
        auto GetKeyframes() { return std::map<int, std::vector<Types::Keyframe>>{{1, {{85}}}, {0, {{115}}}}; }
    };
    bool IsShown(int id, const std::vector<Types::Keyframe>&) { return id != 0; }
    std::uint32_t ActorToTimeline(std::uint32_t tick) { return Components::FrozenSpans::ToTimeline(spans, tick, true); }
    void Seek(std::int64_t tick, bool scrubbing) { assert(!scrubbing); playhead = static_cast<std::uint32_t>(tick); }
    void JumpTo(std::uint32_t actorTick) { Seek(ActorToTimeline(actorTick), false); }
    enum { ImGuiKey_LeftBracket = 1, ImGuiKey_RightBracket = 2 };
    namespace Commands
    {
        struct Command {
            std::string id, label, category;
            std::vector<int> defaults;
            bool repeat;
            std::function<void()> unavailable, run;
            std::string keywords;
        };
        std::map<std::string, Command> bindings;
        void Register(Command cmd) { bindings[cmd.id] = std::move(cmd); }
    }
    void RegisterKeyNavigation()
    {
        const auto notInDemo = [] {};
#include "navigation.inc"
    }

#ifdef WITH_IMGUI
    enum class Kind { Marker };
    struct Item { Kind kind; std::uint32_t owner, id; };
    namespace TimelineSelection {
        std::uint32_t selected = 0;
        void Set(std::span<const Item> items) { assert(items.size() == 1); selected = items[0].id; }
    }
    namespace TimelineMath {
        struct View { int start = 0, end = 40; };
        std::string FormatTime(unsigned tick) { return std::to_string(tick); }
        View Pan(View v, double shift, int end) {
            int start = std::clamp(static_cast<int>(v.start + shift), 0, end - (v.end - v.start));
            return {start, start + v.end - v.start};
        }
    }
    struct Timeline {
        TimelineMath::View view;
        auto GetView() const { return view; }
        void SetView(TimelineMath::View v) { view = v; }
    };
    struct TimelineFrame {
        Timeline timeline;
        std::uint32_t currentTick = 0, endTick = 200;
        void DrawMarkerSearch();
    };
    const char* FIND_MARKERS_POPUP = "Find markers##timelineFindMarkers";
    bool openMarkerSearch = false;
#include "popup.inc"
#endif
}

#ifdef WITH_IMGUI
static std::map<std::string, ImVec2> centers;
void ImGuiTestEngineHook_ItemAdd(ImGuiContext*, ImGuiID, const ImRect&, const ImGuiLastItemData*) {}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext* ctx, ImGuiID, const char* label, ImGuiItemStatusFlags)
{
    if (label)
        centers[label] = ctx->LastItemData.Rect.GetCenter();
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return ""; }
#endif

int main()
{
    using namespace IWXMVM::UI;
    RegisterKeyNavigation();
    const auto previous = Commands::bindings.at("timeline.previousKey").run;
    const auto next = Commands::bindings.at("timeline.nextKey").run;

    // Actor clocks stop for 50 ms; camera and marker clocks continue.
    const std::array<unsigned, 7> expected{30, 80, 85, 120, 130, 140, 150};
    for (auto tick : expected) { next(); assert(playhead == tick); }
    next();
    assert(playhead == expected.back());
    for (std::size_t i = expected.size() - 1; i > 0; --i) { previous(); assert(playhead == expected[i - 1]); }
    previous();
    assert(playhead == 30);
    spans.clear();
    playhead = 60;
    next();
    assert(playhead == 70);

#ifdef WITH_IMGUI
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1024, 720);
    io.IniFilename = nullptr;
    unsigned char* pixels;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    ImGui::GetCurrentContext()->TestEngineHookItems = true;
    TimelineFrame frame;
    const auto draw = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(ImVec2(600, 400));
        ImGui::Begin("Timeline");
        frame.currentTick = playhead;
        frame.DrawMarkerSearch();
        ImGui::End();
        ImGui::Render();
    };
    const auto click = [&](const char* button) {
        const auto pos = centers.at(button);
        io.AddMousePosEvent(pos.x, pos.y);
        draw();
        io.AddMouseButtonEvent(0, true);
        draw();
        io.AddMouseButtonEvent(0, false);
        draw();
    };
    playhead = 10;
    io.AddMousePosEvent(110, 110);
    openMarkerSearch = true;
    draw();
    draw();
    click("Next");
    assert(playhead == 80 && TimelineSelection::selected == 1 && Components::Playback::IsPaused());
    assert(frame.timeline.view.start <= 80 && frame.timeline.view.end >= 80);
    click("##markerSearch");
    io.AddInputCharactersUTF8("##two");
    draw();
    click("Next");
    assert(playhead == 130 && TimelineSelection::selected == 2);
    click("Copy CSV");
    assert(std::string(ImGui::GetClipboardText()) == "timeline_ms,name\r\n130,\"Cut ##two\"\r\n");
    playhead = 10;
    Components::CaptureManager::Get().capturing = true;
    draw();
    click("Next");
    assert(playhead == 10);
    ImGui::DestroyContext();
#endif
}
