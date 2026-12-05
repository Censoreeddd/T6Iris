// The runner includes the two production functions verbatim. The stand-ins observe
// only their inputs and outputs. Test button clicks obey nested ImGui disabled scopes.
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

#ifdef USE_IMGUI_HEADER
#include "imgui.h"
#else
namespace ImGui
{
    void SameLine(float = 0, float = -1);
}
#endif

namespace Fixture
{
    std::string_view click;
    std::vector<bool> disabled;
    bool inDemo = true, capturing = false, restarting = false, paused = false, frozen = false;
    std::uint32_t last = 10000, span = 0;
    std::optional<std::uint32_t> sought, posed;
    unsigned toggles = 0, rows = 0;
}

namespace ImGui
{
    void BeginDisabled(bool disabled)
    {
        Fixture::disabled.push_back(disabled || (!Fixture::disabled.empty() && Fixture::disabled.back()));
    }
    void EndDisabled() { Fixture::disabled.pop_back(); }
    bool SmallButton(const char* id)
    {
        return !Fixture::disabled.back() && Fixture::click == std::string_view(id).substr(0, std::string_view(id).find('#'));
    }
    void SameLine(float, float) {}
    void SetItemTooltip(const char*, ...) {}
}

namespace IWXMVM
{
    namespace Types
    {
        enum class GameState { Menu, InDemo };
        struct ActorClip
        {
            std::uint32_t start = 0, length = 1000, blendIn = 250;
            float offset = 0, speed = 1;
        };
        struct Actor { std::vector<ActorClip> clips; };
        struct ActorAnimationSample { const ActorClip* clip; float time, weight; };
    }
    namespace Mod
    {
        struct Game
        {
            Types::GameState GetGameState() const
            {
                return Fixture::inDemo ? Types::GameState::InDemo : Types::GameState::Menu;
            }
        };
        Game* GetGameInterface() { static Game game; return &game; }
    }
    namespace Components
    {
        struct CaptureManager
        {
            static CaptureManager& Get() { static CaptureManager instance; return instance; }
            bool IsCapturing() const { return Fixture::capturing; }
            bool IsRestarting() const { return Fixture::restarting; }
        };
        namespace Playback
        {
            std::uint32_t GetTimelineEnd() { return Fixture::last; }
            std::uint32_t TimelineToActorTick(std::uint32_t tick) { return tick - Fixture::span; }
            std::uint32_t ActorToTimelineTick(std::uint32_t tick) { return tick + Fixture::span; }
            bool IsPaused() { return Fixture::paused; }
            void TogglePaused() { Fixture::paused = !Fixture::paused; ++Fixture::toggles; }
            bool IsGameFrozen() { return Fixture::frozen; }
            void MoveFrozenTick(std::uint32_t tick) { Fixture::posed = tick; }
            void SeekTimeline(std::int64_t tick, bool = true) { Fixture::sought = static_cast<std::uint32_t>(tick); }
        }
    }
    namespace UI { void Label(const char*) { ++Fixture::rows; } }
}

#include "ActorFunctions.inc"

namespace
{
    using namespace IWXMVM;
    bool near(float a, float b) { return std::fabs(a - b) < 0.00001f; }

    void checkSamples()
    {
        std::array<Types::ActorAnimationSample, 2> out{};
        Types::Actor actor;
        assert(ActorLogic::Sample(actor, 50, out) == 0);
        actor.clips = {{.start=100, .length=1000, .offset=.2f, .speed=2.f},
                       {.start=2000, .length=750, .blendIn=250, .offset=.4f}};
        assert(ActorLogic::Sample(actor, 50, out) == 1 && near(out[0].time, .2f));
        assert(ActorLogic::Sample(actor, 1999, out) == 1 && near(out[0].time, 2.2f));
        for (const unsigned elapsed : {0u, 1u, 125u, 249u})
        {
            assert(ActorLogic::Sample(actor, 2000 + elapsed, out) == 2);
            assert(out[0].clip == &actor.clips[1] && out[1].clip == &actor.clips[0]);
            assert(near(out[1].time, 2.2f));
            assert(near(out[0].time, .4f + elapsed / 1000.f));
            assert(near(out[0].weight, elapsed / 250.f) && near(out[0].weight + out[1].weight, 1.f));
        }
        assert(ActorLogic::Sample(actor, 2250, out) == 1 && near(out[0].weight, 1.f));
        actor.clips[1].start = 1100; // Adjacent clips retain outgoing motion through the blend.
        assert(ActorLogic::Sample(actor, 1225, out) == 2 && near(out[1].time, 2.45f));
        actor.clips[1].start = 850; // Overlap.
        assert(ActorLogic::Sample(actor, 975, out) == 2 && near(out[1].time, 1.95f));
        actor.clips[1].blendIn = 0; // Hard cut.
        assert(ActorLogic::Sample(actor, 850, out) == 1 && near(out[0].time, .4f));
        actor.clips[1].start = 1101; // A one-tick gap holds through the entire blend too.
        actor.clips[1].blendIn = 250;
        assert(ActorLogic::Sample(actor, 1226, out) == 2 && near(out[1].time, 2.2f));
        actor.clips[0].length = std::numeric_limits<std::uint32_t>::max() - 1;
        assert(ActorLogic::Sample(actor, 1226, out) == 2 && near(out[1].time, 2.452f));
    }

    void checkReview()
    {
        using namespace Fixture;
        Types::ActorClip clip{.start=2000, .blendIn=250};
        auto run = [&](const char* part, std::optional<std::uint32_t> next = {}) {
            click = part; sought.reset(); posed.reset();
            UI::DrawBlendReview(clip, next);
            assert(disabled.empty());
        };

        span = 75;
        run("Before"); assert(sought == 2074 && paused && toggles == 1);
        run("Middle"); assert(sought == 2200 && toggles == 1);
        run("After"); assert(sought == 2325);
        frozen = true; run("Middle"); assert(posed == 2200 && !sought); frozen = false;
        run("After", 2250); assert(!sought); // A subsequent clip owns its exact start tick.
        run("Middle", 2180); assert(sought == 2200);
        run("Middle", 2125); assert(!sought);
        run("Before", 2000); assert(!sought); // Another clip fully supersedes this selection.
        clip.blendIn = 0; run("Middle"); assert(!sought);
        run("After"); assert(sought == 2075);
        clip.blendIn = 1; run("Middle"); assert(!sought);
        clip.start = 0; run("Before"); assert(!sought);
        clip.start = 2000; clip.blendIn = 250;
        last = 2200; run("Middle"); assert(sought == last);
        run("After"); assert(!sought);
        last = std::numeric_limits<std::uint32_t>::max(); span = 0;
        clip.start = last - 50; run("After"); assert(!sought);
        clip.start = 2000; paused = false;
        capturing = true; run("After"); assert(!sought && !paused); capturing = false;
        restarting = true; run("Before"); assert(!sought && !paused); restarting = false;
        inDemo = false; const auto previousRows = rows;
        run("Before"); assert(!sought && rows == previousRows && !paused);
    }
}

int main()
{
    checkSamples();
    checkReview();
    std::cout << "Actor transition sampler and native inspector checks passed.\n";
}
