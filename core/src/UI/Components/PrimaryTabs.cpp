#include "StdInclude.hpp"
#include "PrimaryTabs.hpp"

#include "Mod.hpp"
#include "Resources.hpp"
#include "UI/UIManager.hpp"
#include "UI/Layout.hpp"
#include "UI/LookWidgets.hpp"
#include "UI/Theme.hpp"
#include "UI/TimelineSelection.hpp"
#include "UI/Toasts.hpp"
#include "UI/ImGuiEx/ImGuiExtensions.hpp"
#include "UI/ImGuiEx/KeyframeableControls.hpp"
#include "Components/Actors.hpp"
#include "Components/BoneCameraLogic.hpp"
#include "Components/KillstreakLogic.hpp"
#include "Components/CaptureManager.hpp"
#include "Components/KeyframeManager.hpp"
#include "Components/RuntimeProperties.hpp"

namespace IWXMVM::UI
{
    namespace
    {
        struct TabButton
        {
            Tab tab;
            const char* icon;
            const char* label;
            const char* name;  // for the harness
        };
        constexpr std::array<TabButton, static_cast<std::size_t>(Tab::Count)> TABS = {{
            {Tab::Demo, ICON_FA_FILM, "Demo", "demo"},
            {Tab::Camera, ICON_FA_VIDEO, "Camera", "camera"},
            {Tab::Look, ICON_FA_SLIDERS, "Look", "look"},
            {Tab::Scene, ICON_FA_PERSON, "Scene", "scene"},
            {Tab::ReShade, ICON_FA_WAND_MAGIC_SPARKLES, "ReShade", "reshade"},
            {Tab::Record, ICON_FA_CIRCLE, "Record", "record"},
            {Tab::Addons, ICON_FA_PUZZLE_PIECE, "Addons", "addons"},
        }};

        struct PageButton
        {
            Page page;
            const char* label;
            const char* tooltip;
            const char* name;  // for the harness
        };

        bool IsLive()
        {
            return Mod::GetGameInterface()->IsHostingLiveGame();
        }

        // (a game has the Players page when it changes anything of a film's players: BO2's is its Loadout for now)
        bool HasPlayersPage()
        {
            constexpr auto PLAYERS = Types::Features_ChangeAnimations | Types::Features_ChangeLoadouts |
                                     Types::Features_ChangeLooks;
            return (Mod::GetGameInterface()->GetSupportedFeatures() & PLAYERS) != 0;
        }

        // the pages of a tab that has two; the Scene tab's are others in a game you host
        std::span<const PageButton> GetPages(Tab tab)
        {
            static constexpr std::array<PageButton, 2> SCENE = {{
                {Page::Actors, ICON_FA_PERSON "  Actors", "Characters you place and animate", "actors"},
                {Page::Players, ICON_FA_USERS "  Players",
                 "The demo's players: their death animations, loadouts and looks", "players"},
            }};
            static constexpr std::array<PageButton, 2> LIVE_SCENE = {{
                {Page::Actors, ICON_FA_ROBOT "  Bots", "Bots in your game", "bots"},
                {Page::You, ICON_FA_USER "  You", "Guns, killstreaks and your shots", "you"},
            }};
            // (the Demo tab is Browse alone: Moments left out)
            if (tab == Tab::Demo)
                return {};
            if (tab == Tab::Scene)
            {
                if (IsLive())
                    return std::span<const PageButton>(LIVE_SCENE);
                // (Actors alone, without a row of one button)
                return HasPlayersPage() ? std::span<const PageButton>(SCENE) : std::span<const PageButton>();
            }
            return {};
        }

        bool IsInDemo()
        {
            return Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo;
        }

        const Types::KeyframeableProperty& GetCampathProperty()
        {
            return Components::KeyframeManager::Get().GetProperty(Types::KeyframeablePropertyType::CampathCamera);
        }

        bool IsNode(const TimelineSelection::Item& item)
        {
            return item.kind == TimelineSelection::Kind::Key &&
                   item.owner == static_cast<std::uint32_t>(Types::KeyframeablePropertyType::CampathCamera);
        }

        // a key of the bone camera's (shown on the Camera tab, not the Look tab)
        bool IsBoneCameraKey(const TimelineSelection::Item& item)
        {
            return item.kind == TimelineSelection::Kind::Key &&
                   Components::BoneCameraLogic::IsKeyedProperty(
                       static_cast<Types::KeyframeablePropertyType>(item.owner));
        }

        // a key of the depth of field's or the lens flare's (shown in the Camera tab, not the Look tab)
        bool IsLensKey(const TimelineSelection::Item& item)
        {
            return item.kind == TimelineSelection::Kind::Key &&
                   Components::VisualsLogic::IsLensProperty(static_cast<Types::KeyframeablePropertyType>(item.owner));
        }


        // FNV-1a over numbers, for an id of what is picked (0 for nothing)
        void Mix(std::uint64_t& hash, std::uint64_t value)
        {
            for (int i = 0; i < 8; i++)
            {
                hash ^= (value >> (i * 8)) & 0xFF;
                hash *= 1099511628211ull;
            }
        }

        // "Node 3 at 0:41.20", "3 nodes"
        std::string DescribeKeys(std::span<const TimelineSelection::Item> items,
                                 const Types::KeyframeableProperty& property, std::string_view one,
                                 std::string_view many)
        {
            if (items.size() != 1)
                return std::format("{} {}", items.size(), many);
            const auto& keys = Components::KeyframeManager::Get().GetKeyframes(property);
            const auto it = std::ranges::find(keys, static_cast<std::int32_t>(items.front().id), &Types::Keyframe::id);
            if (it == keys.end())
                return std::string(one);
            if (property.type == Types::KeyframeablePropertyType::CampathCamera)
                return std::format("{} {} at {}", one, it - keys.begin() + 1, Toasts::FormatTime(it->tick));
            return std::format("{} at {}", one, Toasts::FormatTime(it->tick));
        }

        // "Bone Camera FOV > Key at 0:25.00", "Look > 3 keys"
        std::string DescribePropertyKeys(std::span<const TimelineSelection::Item> keys, const char* group)
        {
            const bool oneProperty = std::ranges::all_of(
                keys, [&](const TimelineSelection::Item& item) { return item.owner == keys.front().owner; });
            if (!oneProperty)
                return PanelLogic::JoinPath(std::vector<std::string>{group, std::format("{} keys", keys.size())});
            const auto& property = Components::KeyframeManager::Get().GetProperty(
                static_cast<Types::KeyframeablePropertyType>(keys.front().owner));
            const std::vector<std::string> parts = {std::string(property.name),
                                                    DescribeKeys(keys, property, "Key", "keys")};
            return PanelLogic::JoinPath(parts);
        }

        // The path over what a tab shows: the nodes selected on the Camera tab ("Campath > Node 3 at 0:41.20"), its
        // lens's keys ("Focus Distance > Key at 0:12.00"), the keys on the Look tab ("Filmtweak Brightness > Key at
        // 0:12.00"), the actor and what of it is picked on the Scene tab's actors ("Reznov > Clip > ai_walk_f")
        std::string GetPath(Tab tab, Page page)
        {
            using TimelineSelection::Item;
            const auto& selection = TimelineSelection::Get();
            if (tab == Tab::Camera)
            {
                std::vector<Item> nodes;
                std::ranges::copy_if(selection, std::back_inserter(nodes), IsNode);
                if (nodes.empty())
                {
                    std::vector<Item> bone, lens;
                    std::ranges::copy_if(selection, std::back_inserter(bone), IsBoneCameraKey);
                    std::ranges::copy_if(selection, std::back_inserter(lens), IsLensKey);
                    if (lens.empty())
                        return bone.empty() ? std::string() : DescribePropertyKeys(bone, "Bone camera");
                    if (bone.empty())
                        return DescribePropertyKeys(lens, "Lens");
                    bone.insert(bone.end(), lens.begin(), lens.end());
                    return DescribePropertyKeys(bone, "Camera");
                }
                const std::vector<std::string> parts = {"Campath",
                                                        DescribeKeys(nodes, GetCampathProperty(), "Node", "nodes")};
                return PanelLogic::JoinPath(parts);
            }
            if (tab == Tab::Look)
            {
                std::vector<Item> keys;
                std::ranges::copy_if(selection, std::back_inserter(keys), [](const Item& item) {
                    return item.kind == TimelineSelection::Kind::Key && !IsNode(item) && !IsBoneCameraKey(item) &&
                           !IsLensKey(item) &&
                           !Components::RuntimeProperties::IsActorProperty(
                               static_cast<Types::KeyframeablePropertyType>(item.owner));
                });
                if (keys.empty())
                    return {};
                return DescribePropertyKeys(keys, "Look");
            }
            if (tab == Tab::Scene && page == Page::Actors)
            {
                const auto id = Components::Actors::GetSelected();
                const auto actor = id ? Components::Actors::GetActor(*id) : std::nullopt;
                if (!actor)
                    return {};
                std::vector<std::string> parts = {actor->name};
                const auto clip = Components::Actors::GetSelectedClip();
                const auto faceClip = Components::Actors::GetSelectedFaceClip();
                const auto event = Components::Actors::GetSelectedEvent();
                const auto clipIt =
                    clip ? std::ranges::find(actor->clips, *clip, &Types::ActorClip::id) : actor->clips.end();
                const auto faceClipIt = faceClip ? std::ranges::find(actor->faceClips, *faceClip, &Types::ActorClip::id)
                                                 : actor->faceClips.end();
                const auto eventIt =
                    event ? std::ranges::find(actor->events, *event, &Types::ActorEvent::id) : actor->events.end();
                std::size_t keys = 0;
                std::optional<std::int64_t> keyTick;
                for (const auto& item : selection)
                {
                    if (item.kind == TimelineSelection::Kind::ActorKey && item.owner == actor->id)
                    {
                        keys++;
                        keyTick = item.id;
                    }
                }
                // (a walk of the path: its piece shown, by its look)
                const auto pieces = clipIt != actor->clips.end() ? Components::Actors::GetWalkPieces(*actor)
                                                                 : std::vector<ActorLogic::WalkPiece>{};
                const auto point = Components::Actors::GetSelectedWaypoint();
                const ActorLogic::WalkPiece* piece = nullptr;
                for (const auto& each : pieces)
                    if (each.clip == clipIt->id && (!piece || (point && *point >= each.first && *point <= each.last)))
                        piece = &each;
                if (piece)
                    parts.insert(parts.end(), {"Walk", piece->animation});
                else if (clipIt != actor->clips.end())
                    // (a killstreak's motion by its name: Fly, Hover...)
                    parts.insert(parts.end(),
                                 {"Clip", Components::KillstreakLogic::IsMotion(clipIt->animation)
                                              ? std::string(Components::KillstreakLogic::GetMotionLabel(clipIt->animation))
                                              : clipIt->animation});
                else if (faceClipIt != actor->faceClips.end())
                    parts.insert(parts.end(), {"Face", faceClipIt->animation});
                else if (eventIt != actor->events.end())
                    parts.insert(parts.end(), {"Event", std::format("{} at {}", magic_enum::enum_name(eventIt->type),
                                                                    Toasts::FormatTime(eventIt->tick))});
                else if (keys == 1)
                    parts.push_back(std::format("Key at {}", Toasts::FormatTime(static_cast<std::uint32_t>(*keyTick))));
                else if (keys > 1)
                    parts.push_back(std::format("{} keys", keys));
                return PanelLogic::JoinPath(parts);
            }
            return {};
        }
    }  // namespace

    namespace
    {
        // A value eased toward a target, frame-rate independent (about 90% of the way in 0.13 s at 18), at the rate the
        // style of animation in use has (at once when it is Off)
        float Approach(float value, float target, float speed = 18.0f)
        {
            return Motions::Approach(value, target, speed * Theme::CurrentMotion().rate, ImGui::GetIO().DeltaTime, 0.5f);
        }

        // the colour between two, ImGui's way (for the rail's icons as the pill passes them)
        ImU32 Blend(Palettes::Color from, Palettes::Color to, float amount)
        {
            return Theme::U32(Palettes::Mix(from, to, std::clamp(amount, 0.0f, 1.0f)));
        }

        // the card's fade and rise as a tab or page comes in: when it changed, and what was shown
        double shownSince = -10.0;
        int shownKey = -1;
    }  // namespace

    void PrimaryTabs::Initialize()
    {
    }

    void DrawInaccessibleTabWarning()
    {
        auto label = ICON_FA_TRIANGLE_EXCLAMATION "  Not in a demo";
        auto windowWidth = ImGui::GetWindowSize().x;
        auto textWidth = ImGui::CalcTextSize(label).x;
        ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.5f));
        ImGui::SetCursorPosX((windowWidth - textWidth) * 0.5f);
        ImGui::PushFont(UIManager::Get().GetBoldFont());
        ImGui::Text(label);
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 5));
        ImGui::TextWrapped("Play a demo first (Demo > Browse).");
        ImGui::Dummy(ImVec2(0, 5));
        if (ImGui::Button(ICON_FA_FOLDER_OPEN "  Browse demos"))
            UIManager::Get().SelectTab(Tab::Demo, Page::Browse);
        ImGuiEx::Keyframeable::Record("panel.browseDemos");
    }

    void PrimaryTabs::RenderSelectedTab()
    {
        // under the tabs, down to the bottom of the panel
        const auto panel = Layout::GetPanel();
        ImGui::SetNextWindowPos(ImVec2(panel.Min.x, GetPosition().y + GetSize().y + rise));
        ImGui::SetNextWindowSize(
            ImVec2(panel.GetWidth(), std::max(panel.Max.y - GetPosition().y - GetSize().y - rise, 1.0f)));

        const auto tab = UIManager::Get().GetSelectedTab();
        const auto page = PanelLogic::GetShownPage(UIManager::Get().GetPage(tab), IsLive());
        switch (tab)
        {
            case Tab::Demo:
                // (Browse alone: Moments left out)
                UIManager::Get().GetUIComponent(UI::Component::DemoLoader)->Render();
                break;
            case Tab::Camera:
                UIManager::Get().GetUIComponent(UI::Component::CameraMenu)->Render();
                break;
            case Tab::Look:
                UIManager::Get().GetUIComponent(UI::Component::VisualsMenu)->Render();
                break;
            case Tab::Scene:
                // (Bots and You are the Actors window's, see ActorsMenu::Render)
                UIManager::Get()
                    .GetUIComponent(page == Page::Players && HasPlayersPage() ? UI::Component::PlayersMenu
                                                                              : UI::Component::ActorsMenu)
                    ->Render();
                break;
            case Tab::ReShade:
                UIManager::Get().GetUIComponent<VisualsMenu>(UI::Component::VisualsMenu)->RenderReShadeTab();
                break;
            case Tab::Record:
                UIManager::Get().GetUIComponent(UI::Component::CaptureMenu)->Render();
                break;
            case Tab::Addons:
                UIManager::Get().GetUIComponent(UI::Component::AddonsMenu)->Render();
                break;
            default:
                break;
        }
    }

    // The panel follows what is picked to the tab that shows it, once each time it changes: what is selected on the
    // timeline (and nodes in the view), and the actor picked in the view or on the Scene tab
    void PrimaryTabs::FollowPicks()
    {
        // in a demo the Demo tab shows its moments; out of one, the demos, and the other tabs have nothing to show
        const bool inDemo = IsInDemo();
        if (inDemo != wasInDemo)
        {
            wasInDemo = inDemo;
            UIManager::Get().SetPage(inDemo ? Page::Moments : Page::Browse);
            if (!inDemo)
                UIManager::Get().SelectTab(Tab::Demo);
        }
        if (!inDemo)
            return;

        const auto& selection = TimelineSelection::Get();
        std::uint64_t timelineId = 0;
        std::vector<PanelLogic::Kind> kinds;
        if (!selection.empty())
        {
            timelineId = 14695981039346656037ull;
            for (const auto& item : selection)
            {
                Mix(timelineId, static_cast<std::uint64_t>(item.kind));
                Mix(timelineId, item.owner);
                Mix(timelineId, static_cast<std::uint64_t>(item.id));
                kinds.push_back(TimelineSelection::GetPanelKind(item));
            }
        }
        std::optional<PanelLogic::Place> place = timelineFollower.Update(timelineId, PanelLogic::GetPlace(kinds));

        std::uint64_t actorsId = 0;
        if (const auto actor = Components::Actors::GetSelected())
        {
            actorsId = 14695981039346656037ull;
            Mix(actorsId, *actor);
            Mix(actorsId, Components::Actors::GetSelectedClip().value_or(~0u));
            Mix(actorsId, Components::Actors::GetSelectedFaceClip().value_or(~0u));
            Mix(actorsId, Components::Actors::GetSelectedEvent().value_or(~0u));
        }
        if (const auto actorsPlace = actorsFollower.Update(actorsId, PanelLogic::Place{Tab::Scene, Page::Actors}))
        {
            if (!place)
                place = actorsPlace;
        }

        // not while recording, when the tabs can't be changed
        if (place && !Components::CaptureManager::Get().IsCapturing())
        {
            UIManager::Get().SelectTab(place->tab, place->page);
            // (a key: its section opens, and its row shows; the Camera tab's lens keys are the depth of field's and the
            // lens flare's)
            if ((place->tab == Tab::Look || place->tab == Tab::Camera) && !selection.empty())
            {
                const auto row = static_cast<Types::KeyframeablePropertyType>(selection.begin()->owner);
                if (place->tab == Tab::Look || Components::VisualsLogic::IsLensProperty(row))
                {
                    UIManager::Get().GetUIComponent<VisualsMenu>(Component::VisualsMenu)->ShowRow(row);
                    // (a key of ReShade's: its own tab)
                    if (Components::VisualsLogic::GetSection(row) == Components::VisualsLogic::Section::ReShade)
                        UIManager::Get().SelectTab(Tab::ReShade, Page::None);
                }
            }
        }
    }

    // The two pages of the Demo and Scene tabs, as a segmented control: a sunken track, the shown page a raised pill
    // (a round one in a look of round tabs); in a look of bars and lines, as tabs along a line, the shown page's
    // underlined in the accent
    void PrimaryTabs::DrawPages()
    {
        const auto tab = UIManager::Get().GetSelectedTab();
        const auto pages = GetPages(tab);
        if (pages.empty())
            return;

        const auto& style = ImGui::GetStyle();
        const auto& palette = Theme::Current();
        const auto tabs = Theme::CurrentTabs();
        const bool underline = tabs == Styles::Tabs::Bar || tabs == Styles::Tabs::Line;
        const bool round = tabs == Styles::Tabs::Round;
        const auto inset = underline ? 0.0f : std::floor(ImGui::GetFontSize() * 0.2f);
        // (the underline under the buttons: a line of its own, and room for it)
        const auto lineHeight = underline ? std::max(std::floor(ImGui::GetFontSize() * 0.15f), 2.0f) : 0.0f;
        const auto trackMin = ImGui::GetCursorScreenPos();
        const auto trackWidth = ImGui::GetContentRegionAvail().x;
        const auto trackHeight = ImGui::GetFrameHeight() + inset * 2 + lineHeight;
        const auto trackRounding = round ? ImGui::GetFrameHeight() * 0.5f + inset : style.FrameRounding + inset;
        const auto pillRounding = round ? ImGui::GetFrameHeight() * 0.5f : style.FrameRounding;
        auto* draw = ImGui::GetWindowDrawList();
        if (underline)
        {
            // the line the tabs stand on
            const auto y = trackMin.y + trackHeight - 0.5f;
            draw->AddLine(ImVec2(trackMin.x, y), ImVec2(trackMin.x + trackWidth, y),
                          Theme::U32(Palettes::Mix(palette.border, palette.surface, 0.3f)));
        }
        else
        {
            draw->AddRectFilled(trackMin, ImVec2(trackMin.x + trackWidth, trackMin.y + trackHeight),
                                Theme::U32(palette.bg), trackRounding);
        }
        const auto width = (trackWidth - inset * 2) / static_cast<float>(pages.size());
        const auto current = PanelLogic::GetShownPage(UIManager::Get().GetPage(tab), IsLive());
        // the shown page's pill slides to it (at once when the tab changes)
        std::size_t currentIndex = 0;
        for (std::size_t i = 0; i < pages.size(); i++)
        {
            if (pages[i].page == current)
                currentIndex = i;
        }
        // (travelling as the style of animation has it: gliding as it always has, on a spring, stretching, or at once)
        const auto& motion = Theme::CurrentMotion();
        static float pillX = -1.0f, pillSpeed = 0.0f;
        static Motions::Span pillSpan;
        static int pillTab = -1;
        const auto targetX = inset + width * static_cast<float>(currentIndex);
        if (pillTab != static_cast<int>(tab) || pillX < 0.0f)
        {
            pillX = targetX;
            pillSpeed = 0.0f;
            pillSpan = {};
        }
        pillTab = static_cast<int>(tab);
        float pillFrom, pillTo;
        if (motion.mark == Motions::Mark::Stretch)
        {
            Motions::StepSpan(motion, pillSpan, targetX, targetX + std::floor(width), 16.0f, ImGui::GetIO().DeltaTime);
            pillX = pillSpan.a;
            pillFrom = pillSpan.a;
            pillTo = pillSpan.b;
        }
        else
        {
            if (motion.mark == Motions::Mark::Spring && motion.rate > 0.0f)
                Motions::StepSpring(pillX, pillSpeed, targetX, 1.7f * 16.0f * motion.rate, 0.6f, ImGui::GetIO().DeltaTime,
                                    0.5f);
            else if (motion.mark == Motions::Mark::Jump)
                pillX = targetX;
            else
                pillX = Approach(pillX, targetX, 16.0f);
            pillFrom = pillX;
            pillTo = pillX + std::floor(width);
        }
        LookWidgets::DrawBreath(draw, ImVec2(trackMin.x + pillFrom, trackMin.y),
                                ImVec2(trackMin.x + pillTo, trackMin.y + trackHeight));
        if (underline)
            draw->AddRectFilled(ImVec2(trackMin.x + pillFrom, trackMin.y + trackHeight - lineHeight),
                                ImVec2(trackMin.x + pillTo, trackMin.y + trackHeight), Theme::U32(palette.accent));
        else
            draw->AddRectFilled(ImVec2(trackMin.x + pillFrom, trackMin.y + inset),
                                ImVec2(trackMin.x + pillTo, trackMin.y + inset + ImGui::GetFrameHeight()),
                                Theme::U32(palette.raised), pillRounding);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, style.ItemSpacing.y));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, pillRounding);
        for (std::size_t i = 0; i < pages.size(); i++)
        {
            const auto& page = pages[i];
            ImGui::SetCursorScreenPos(ImVec2(trackMin.x + inset + width * static_cast<float>(i), trackMin.y + inset));
            const bool selected = page.page == current;
            // the demo's moments need a demo
            const bool disabled = page.page == Page::Moments && !IsInDemo();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                                  selected ? ImVec4(0, 0, 0, 0) : Theme::Vec4(palette.surface, 0.6f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text, selected ? Theme::Vec4(palette.text) : Theme::Vec4(palette.muted));
            ImGui::BeginDisabled(disabled);
            if (ImGui::Button(page.label, ImVec2(std::floor(width), 0)))
                UIManager::Get().SelectTab(tab, page.page);
            ImGui::EndDisabled();
            ImGui::PopStyleColor(4);
            ImGuiEx::Keyframeable::Record(std::format("page.{}", page.name));
            ImGui::SetItemTooltip("%s", disabled ? "Load a demo first" : page.tooltip);
        }
        ImGui::PopStyleVar(2);
        ImGui::SetCursorScreenPos(ImVec2(trackMin.x, trackMin.y + trackHeight + style.ItemSpacing.y));
        ImGui::Dummy(ImVec2(0, 0));
    }

    // The tabs as a column of icons on the window's edge (the right, or the left in a look that has it there): the
    // shown one marked as the look has it, and one under the mouse softly; each's name is its tooltip. A filled pill in
    // the accent (a round one, in Round's look) slides to the tab clicked, with a little stretch as it moves; a bar at
    // the rail's outer edge slides as well in the looks of bars and lines, with a lit square behind the icon (bars) or
    // none (lines), and the icon in the accent.
    void PrimaryTabs::DrawRail()
    {
        const auto rail = Layout::GetRail();
        if (rail.GetWidth() <= 0 || rail.GetHeight() <= 0)
            return;
        const auto& palette = Theme::Current();
        const auto tabs = Theme::CurrentTabs();
        // (the shown tab is a filled shape the icon's color goes onto, or the accent's color on the rail itself)
        const bool filled = tabs == Styles::Tabs::Pill || tabs == Styles::Tabs::Round;
        const auto fontSize = ImGui::GetFontSize();
        ImGui::SetNextWindowPos(rail.Min);
        ImGui::SetNextWindowSize(rail.GetSize());
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, std::floor(fontSize * 0.45f)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, std::floor(fontSize * 0.35f)));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
                                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse |
                                           ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (ImGui::Begin("PrimaryRail", nullptr, flags))
        {
            ImGui::BeginDisabled(Components::CaptureManager::Get().IsCapturing());
            const auto size = std::floor(rail.GetWidth() - fontSize * 0.7f);
            const auto left = std::floor((rail.GetWidth() - size) * 0.5f);
            const auto rounding = tabs == Styles::Tabs::Round ? size * 0.5f
                                                              : ImGui::GetStyle().FrameRounding + fontSize * 0.1f;
            // the icons spread down the rail, each in an even share of its height (the icon at the share's middle)
            const auto padding = ImGui::GetStyle().WindowPadding.y;
            const auto share =
                std::max((rail.GetHeight() - padding * 2) / static_cast<float>(TABS.size()), size + fontSize * 0.35f);
            const auto top = [&](std::size_t i) {
                return std::floor(padding + share * static_cast<float>(i) + (share - size) * 0.5f);
            };
            // the selected pill slides from the tab it was on to the one clicked, with a little stretch as it moves
            std::size_t selectedIndex = 0;
            for (std::size_t i = 0; i < TABS.size(); i++)
            {
                if (UIManager::Get().GetSelectedTab() == TABS[i].tab)
                    selectedIndex = i;
            }
            static float pillY = -1.0f, pillSpeed = 0.0f;
            static Motions::Span pillSpan;
            static std::array<float, TABS.size()> hovers{};
            static std::array<float, TABS.size()> presses{};
            const auto target = top(selectedIndex);
            if (pillY < 0.0f)
                pillY = target;
            // the pill travels as the style of animation has it: gliding (as it always has, stretched by how far it
            // moves in a frame), on a spring (the same, past its tab and back), with its leading edge ahead of its
            // trailing one, or at once
            const auto& motion = Theme::CurrentMotion();
            const auto lastY = pillY;
            float stretch = 0.0f;
            float pillTop = target, pillBottom = target + size;
            if (motion.mark == Motions::Mark::Stretch)
            {
                Motions::StepSpan(motion, pillSpan, target, target + size, 16.0f, ImGui::GetIO().DeltaTime);
                pillY = pillSpan.a;
                pillTop = pillSpan.a;
                pillBottom = pillSpan.b;
            }
            else if (motion.mark == Motions::Mark::Jump)
            {
                pillY = target;
                pillTop = target;
                pillBottom = target + size;
            }
            else
            {
                if (motion.mark == Motions::Mark::Spring && motion.rate > 0.0f)
                    Motions::StepSpring(pillY, pillSpeed, target, 1.7f * 16.0f * motion.rate, 0.6f,
                                        ImGui::GetIO().DeltaTime, 0.5f);
                else
                    pillY = Approach(pillY, target, 16.0f);
                stretch = std::min(std::abs(pillY - lastY) * 0.6f, size * 0.35f);
                const auto up = pillY > target;  // moving up: stretched below, as if pulled
                pillTop = pillY - (up ? 0.0f : stretch);
                pillBottom = pillY + size + (up ? stretch : 0.0f);
            }
            if (motion.mark != Motions::Mark::Stretch)
                pillSpan = {};
            auto* draw = ImGui::GetWindowDrawList();
            const auto origin = ImGui::GetWindowPos();
            {
                const ImVec2 pillMin(origin.x + left, origin.y + pillTop);
                const ImVec2 pillMax(origin.x + left + size, origin.y + pillBottom);
                LookWidgets::DrawBreath(draw, pillMin, pillMax);
                if (filled)
                {
                    // (glass: the pill glows)
                    if (Theme::IsGlass())
                        Theme::DrawGlow(draw, ImVec2(origin.x + left + size * 0.5f, origin.y + pillY + size * 0.5f),
                                        size * 1.2f, palette.accent, 0.45f);
                    draw->AddRectFilled(pillMin, pillMax, Theme::U32(palette.accent), rounding);
                }
                else
                {
                    // a lit square behind the icon (bars), and the bar at the rail's outer edge, which the icon's
                    // color follows (lines have only that)
                    if (tabs == Styles::Tabs::Bar)
                        draw->AddRectFilled(pillMin, pillMax, Theme::U32(palette.raised), rounding);
                    const auto barWidth = std::max(std::floor(fontSize * 0.18f), 2.0f);
                    const auto x = Layout::GetPlacement().railLeft ? origin.x : origin.x + rail.GetWidth() - barWidth;
                    const auto inset = std::floor(size * 0.12f);
                    draw->AddRectFilled(ImVec2(x, pillMin.y + inset), ImVec2(x + barWidth, pillMax.y - inset),
                                        Theme::U32(palette.accent));
                }
            }
            auto* font = UIManager::Get().GetIconFont();
            for (std::size_t i = 0; i < TABS.size(); i++)
            {
                const auto& button = TABS[i];
                ImGui::SetCursorPos(ImVec2(left, top(i)));
                if (ImGui::InvisibleButton(std::format("##tab.{}", button.name).c_str(), ImVec2(size, size)))
                    UIManager::Get().SelectTab(button.tab);
                ImGuiEx::Keyframeable::Record(std::format("tab.{}", button.name));
                const bool hovered = ImGui::IsItemHovered();
                const bool held = ImGui::IsItemActive();
                ImGui::SetItemTooltip("%s", button.label);

                // a hover fades in a soft pill and lifts the icon's colour; a press shrinks the icon a touch
                hovers[i] = Approach(hovers[i] * 100.0f, hovered ? 100.0f : 0.0f, 20.0f) / 100.0f;
                presses[i] = Approach(presses[i] * 100.0f, held ? 100.0f : 0.0f, 30.0f) / 100.0f;
                const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
                // how much of the sliding pill is over this icon
                const auto cover = std::clamp(1.0f - std::abs(pillY - top(i)) / size, 0.0f, 1.0f);
                // (a look of lines has no soft pill: the icon's color alone says it)
                if (hovers[i] > 0.01f && cover < 0.99f && tabs != Styles::Tabs::Line)
                    draw->AddRectFilled(min, max, Theme::U32(palette.raised, hovers[i] * (1.0f - cover)), rounding);
                const auto rest = Palettes::Mix(palette.muted, palette.text, hovers[i]);
                const auto color = Blend(rest, filled ? palette.onAccent : palette.accent, cover);
                const auto pop = motion.pop;
                const auto iconFont = font->FontSize * (1.0f - presses[i] * (0.12f + pop) +
                                                        hovers[i] * (1.0f - cover) * (0.06f + pop * 0.8f));
                const auto iconSize = font->CalcTextSizeA(iconFont, FLT_MAX, 0.0f, button.icon);
                draw->AddText(font, iconFont,
                              ImVec2(std::floor((min.x + max.x - iconSize.x) * 0.5f),
                                     std::floor((min.y + max.y - iconSize.y) * 0.5f)),
                              color, button.icon);
            }
            ImGui::EndDisabled();
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    }

    // The tabs as a row along the top of the side panel, in the looks that put them there (the placement's railTop) in
    // place of the rail and of the tab's name (LookWidgets::DrawTopTabs draws them): each with its icon and name where
    // they all fit in the panel's width, else the icons alone (and the name as the panel's title again). Returns
    // whether the names are shown.
    bool PrimaryTabs::DrawTopTabs()
    {
        std::array<LookWidgets::TopTab, TABS.size()> row;
        std::size_t selected = 0;
        for (std::size_t i = 0; i < TABS.size(); i++)
        {
            row[i] = {TABS[i].icon, TABS[i].label};
            if (UIManager::Get().GetSelectedTab() == TABS[i].tab)
                selected = i;
        }
        const auto result = LookWidgets::DrawTopTabs(row, selected, UIManager::Get().GetIconFont(), [](std::size_t i) {
            ImGuiEx::Keyframeable::Record(std::format("tab.{}", TABS[i].name));
        });
        if (result.clicked >= 0)
            UIManager::Get().SelectTab(TABS[static_cast<std::size_t>(result.clicked)].tab);
        return result.named;
    }

    // what the tab shows, as a path ("Reznov > Clip > ai_walk_f")
    void PrimaryTabs::DrawPath()
    {
        const auto tab = UIManager::Get().GetSelectedTab();
        const auto path = IsInDemo() ? GetPath(tab, UIManager::Get().GetPage(tab)) : std::string();
        shownPath = path;
        if (path.empty())
            return;
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextUnformatted(ICON_FA_LOCATION_CROSSHAIRS);
        ImGui::PopStyleColor();
        ImGui::SameLine();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(path.c_str());
        ImGui::PopTextWrapPos();
    }

    void PrimaryTabs::Render()
    {
        // a game of the player's own opens on its actors, all that can be done there
        static bool wasLive = false;
        const bool live = IsLive();
        if (live && !wasLive)
            UIManager::Get().SelectTab(Tab::Scene, Page::Actors);
        wasLive = live;

        FollowPicks();

        DrawRail();

        // a new tab or page comes in as the style of animation has it: by default fading in and rising a little into
        // place (a slide comes from the side the tab is on, a later one from the right)
        static float shownDirection = 1.0f;
        {
            const auto tab = UIManager::Get().GetSelectedTab();
            const auto key = static_cast<int>(tab) * 100 + static_cast<int>(UIManager::Get().GetPage(tab));
            if (key != shownKey)
            {
                if (shownKey != -1)
                {
                    shownSince = ImGui::GetTime();
                    shownDirection = key > shownKey ? 1.0f : -1.0f;
                }
                shownKey = key;
            }
        }
        const auto since = static_cast<float>(ImGui::GetTime() - shownSince);
        const auto& motion = Theme::CurrentMotion();
        const auto pose = Motions::Enter(motion.page, since, motion.pageSeconds, shownDirection);
        // (a rise is the window set lower; a slide and a pop move and scale what it drew, once it has drawn it)
        rise = motion.page == Motions::Entrance::Rise ? std::floor(pose.y * ImGui::GetFontSize()) : 0.0f;
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, pose.alpha);

        // at the top of the side panel's card, where the layout puts it, as tall as what it shows (the card itself
        // the background's, so the header and the tab under it read as one)
        const auto panel = Layout::GetPanel();
        SetPosition(panel.Min);
        ImGui::SetNextWindowPos(GetPosition());
        ImGui::SetNextWindowSize(ImVec2(panel.GetWidth(), GetSize().y));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,
                            ImVec2(ImGui::GetFontSize() * 0.7f, ImGui::GetFontSize() * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking |
                                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        // stays behind the tool windows (Preferences, Controls...) when clicked
        flags |= ImGuiWindowFlags_NoBringToFrontOnFocus;
        if (ImGui::Begin("PrimaryTabs", nullptr, flags))
        {
            ImGui::BeginDisabled(Components::CaptureManager::Get().IsCapturing());

            // the shown tab's name as the card's title (the tabs themselves are the rail's, or in some looks a row along
            // the card's top, which names them itself if it has the room)
            const auto& style = ImGui::GetStyle();
            const bool named = Layout::GetPlacement().railTop && DrawTopTabs();
            for (const auto& button : TABS)
            {
                if (named || UIManager::Get().GetSelectedTab() != button.tab)
                    continue;
                ImGui::PushFont(UIManager::Get().GetBoldFont());
                ImGui::TextUnformatted(button.label);
                ImGui::PopFont();
            }
            ImGui::Dummy(ImVec2(0, std::floor(ImGui::GetFontSize() * 0.1f)));

            DrawPages();
            ImGui::EndDisabled();
            DrawPath();

            // as tall as it got, for the tab's window under it
            // (no padding under it: the tab's window has its own above what it shows)
            SetSize(panel.GetWidth(), std::floor(ImGui::GetCursorPosY() - style.ItemSpacing.y));
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();

        // (on the card too: no background of its own)
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
        const auto page = ImGuiEx::BeginPage();
        RenderSelectedTab();
        // (a pop's drop is its y, a slide's its x; a rise's was the window's)
        const auto moves = motion.page == Motions::Entrance::Slide || motion.page == Motions::Entrance::Pop;
        ImGuiEx::EndPage(page,
                         moves ? ImVec2(std::floor(pose.x * ImGui::GetFontSize()), std::floor(pose.y * ImGui::GetFontSize()))
                               : ImVec2(0.0f, 0.0f),
                         motion.page == Motions::Entrance::Pop ? pose.scale : 1.0f);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }

    void PrimaryTabs::Release()
    {
    }
}  // namespace IWXMVM::UI
