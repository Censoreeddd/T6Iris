#include "StdInclude.hpp"
#include "Preferences.hpp"

#include "IconsFontAwesome6.h"
#include "UI/Theme.hpp"
#include "UI/Styles.hpp"
#include "UI/Motions.hpp"
#include "UI/LookWidgets.hpp"
#include "UI/Fonts.hpp"
#include "Utilities/PathUtils.hpp"

#include "Configuration/PreferencesConfiguration.hpp"
#include "UI/UIManager.hpp"
#include "UI/Layout.hpp"
#include "UI/Components/UpdateCheck.hpp"
#include "Mod.hpp"
#include "Version.hpp"

#include <format>

namespace IWXMVM::UI
{
    namespace
    {
        // whether a control changed a preference this frame, to save them once (not every frame of a drag)
        bool changed = false;

        // the picker's tiles (in ems): as wide as 6.4 at the least, with a gap between
        constexpr float TILE_WIDTH = 6.4f;
        constexpr float TILE_GAP = 0.5f;

        // How the tiles of a picker go in the room the page has: as many to a row as fit (two to four), each as wide as
        // makes them fill it
        struct Grid
        {
            int perRow;
            float width;
            float gap;
        };
        Grid TileGrid()
        {
            const float fontSize = ImGui::GetFontSize();
            const float gap = std::floor(fontSize * TILE_GAP);
            const float room = ImGui::GetContentRegionAvail().x;
            const int perRow = std::clamp(static_cast<int>((room + gap) / (fontSize * TILE_WIDTH + gap)), 2, 4);
            return {perRow, std::floor((room - gap * static_cast<float>(perRow - 1)) / static_cast<float>(perRow)), gap};
        }

        // a hint under a picker, in the muted color, wrapped at the window's edge
        void Hint(const std::string& text)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(text.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }

        // One choice of the UI picker: Classic, or a built-in look, with what its little picture shows
        struct LookChoice
        {
            std::string_view id;
            std::string_view name;
            std::string_view description;
            Palettes::Palette palette;
            Styles::Shape shape;
            bool glass;
            Theme::Gradient gradient;
            LayoutMath::Placement placement;
            Styles::Tabs tabs;
            Styles::TimelineStyle timeline;
            Styles::Sections sections;
            Styles::Sliders sliders;
        };

        // The editor in miniature in a look's colors, corners and layout: the view, the side panel with a section's
        // header and three sliders as the look draws them, the icon rail with its tabs marked as the look marks them
        // (or the tabs along the panel's top), and the timeline with two tracks and its playhead, each where the look
        // puts it (LayoutMath::Place on a window of 1600 by 900)
        void DrawLookPicture(ImDrawList* draw, ImVec2 min, ImVec2 max, const LookChoice& look, float fontSize)
        {
            using Palettes::Mix;
            const auto& p = look.palette;
            const float width = max.x - min.x, height = max.y - min.y;
            constexpr float WINDOW_WIDTH = 1600.0f, WINDOW_HEIGHT = 900.0f, WINDOW_FONT = 15.0f;
            const auto room = LayoutMath::GetRoom(look.placement, WINDOW_WIDTH, WINDOW_HEIGHT, WINDOW_FONT);
            const auto layout = LayoutMath::Fit(room.width, room.height, WINDOW_FONT, {}, true, false);
            const auto places = LayoutMath::Place(look.placement, WINDOW_WIDTH, 0.0f, WINDOW_HEIGHT, WINDOW_FONT, layout);
            const auto at = [&](float x, float y) {
                return ImVec2(min.x + width * x / WINDOW_WIDTH, min.y + height * y / WINDOW_HEIGHT);
            };
            // (a part's card in the tile: its corners, and a corner's two sides)
            struct Part
            {
                ImVec2 min, max;
            };
            const auto part = [&](const LayoutMath::Box& box) { return Part{at(box.left, box.top), at(box.right, box.bottom)}; };
            // the corners as the look rounds them, scaled down to the picture, and its borders
            const float card = std::clamp(look.shape.window * fontSize * 0.5f, 1.0f, height * 0.16f);
            const float barRound = std::clamp(look.shape.frame * fontSize * 0.4f, 1.0f, height * 0.05f);
            const auto outline = Theme::U32(Mix(p.surface, p.text, 0.14f));
            // cards float with gaps between them; flat panels side by side have none (and no corners)
            const bool cards = look.placement.inset > 0.0f;
            const bool flat = !cards && look.placement.panelMargin <= 0.0f;
            const float cardRound = flat ? 0.0f : card;

            draw->PushClipRect(min, max, true);
            // the ground: the palette's background, or the glass's gradient with its light pooled in it
            if (look.glass)
            {
                const auto& g = look.gradient;
                const auto top = Theme::U32(Mix(g.deep, g.glow, 0.10f));
                const auto bottom = Theme::U32(Mix(g.deep, {0x000000}, 0.35f));
                draw->AddRectFilledMultiColor(min, max, top, top, bottom, bottom);
                Theme::DrawGlow(draw, at(320, 135), width * 0.6f, g.glow, 0.55f, 0.8f);
                Theme::DrawGlow(draw, at(1440, 810), width * 0.5f, Mix(g.glow, g.tintA, 0.35f), 0.45f, 0.8f);
            }
            else
            {
                draw->AddRectFilled(min, max, Theme::U32(p.bg));
            }
            // the flat looks' rail, panel and timeline fill their places
            if (flat)
            {
                for (const auto& [box, color] : {std::pair{places.railArea, p.bg}, std::pair{places.panelArea, p.surface},
                                                 std::pair{places.timelineArea, p.surface}})
                {
                    const auto [from, to] = part(box);
                    draw->AddRectFilled(from, to, Theme::U32(color));
                    draw->AddRect(from, to, outline);
                }
            }
            // the view, the game, which the glass shows full-bleed (here as a darkening)
            {
                const auto [from, to] = part(places.view);
                draw->AddRectFilled(from, to,
                                    look.glass ? Theme::U32({0x000000}, 0.30f) : Theme::U32(Mix(p.bg, {0x000000}, 0.55f)),
                                    cards ? 0.0f : (flat ? 0.0f : card * 0.6f));
            }
            // the side panel's card, and its rows
            const auto [cardMin, cardMax] = part(places.panel);
            if (!flat)
            {
                if (look.glass)
                {
                    draw->AddRectFilled(cardMin, cardMax, Theme::U32(p.bg, 0.55f), cardRound);
                    draw->AddRect(cardMin, cardMax, Theme::U32({0xFFFFFF}, 0.18f), cardRound);
                }
                else
                {
                    draw->AddRectFilled(cardMin, cardMax, Theme::U32(p.surface), cardRound);
                    if (look.shape.borders)
                        draw->AddRect(cardMin, cardMax, outline, cardRound);
                }
            }
            // the tabs along the panel's top, where the look has them there: marks for five names, the first lit as the
            // look lights a tab (a pill, or a line under it)
            float rowsTop = cardMin.y + height * 0.06f;
            if (look.placement.railTop)
            {
                const float stripTop = cardMin.y + height * 0.02f, stripHeight = height * 0.085f;
                const float stripLeft = cardMin.x + width * 0.02f, step = (cardMax.x - cardMin.x - width * 0.04f) / 5.0f;
                const float stripBottom = stripTop + stripHeight, middle = stripTop + stripHeight * 0.5f;
                const bool pill = look.tabs == Styles::Tabs::Pill || look.tabs == Styles::Tabs::Round;
                draw->AddLine(ImVec2(cardMin.x, stripBottom), ImVec2(cardMax.x, stripBottom), outline);
                for (int i = 0; i < 5; ++i)
                {
                    const float left = stripLeft + step * static_cast<float>(i), right = left + step;
                    if (i == 0 && pill)
                        draw->AddRectFilled(ImVec2(left + 1.0f, stripTop), ImVec2(right - 1.0f, stripBottom),
                                            Theme::U32(p.accent, look.tabs == Styles::Tabs::Round ? 1.0f : 0.35f),
                                            stripHeight * 0.5f);
                    else if (i == 0)
                        draw->AddRectFilled(ImVec2(left, stripBottom - 2.0f), ImVec2(right, stripBottom), Theme::U32(p.accent));
                    draw->AddRectFilled(ImVec2(left + step * 0.22f, middle - 1.5f), ImVec2(right - step * 0.22f, middle + 1.5f),
                                        i == 0 ? Theme::U32(look.tabs == Styles::Tabs::Round ? p.onAccent : p.text, 0.9f)
                                               : Theme::U32(p.muted, 0.7f),
                                        1.0f);
                }
                rowsTop = stripBottom + height * 0.04f;
            }
            // a section's header and three sliders, each as the look draws them
            const float rowHeight = height * 0.07f, rowStep = height * 0.112f;
            const float fractions[3] = {0.62f, 0.34f, 0.8f};
            const auto field = look.glass ? Theme::U32({0xFFFFFF}, 0.14f) : Theme::U32(p.raised);
            const auto rule = Theme::U32(Mix(p.border, p.bg, 0.3f));
            for (int i = 0; i < 4; ++i)
            {
                const float top = rowsTop + rowStep * static_cast<float>(i);
                const ImVec2 rowMin(cardMin.x + width * 0.025f, top);
                const ImVec2 rowMax(cardMax.x - width * 0.025f, top + rowHeight);
                const float middle = top + rowHeight * 0.5f, rowWidth = rowMax.x - rowMin.x;
                if (i == 0)
                {
                    switch (look.sections)
                    {
                        case Styles::Sections::Bar:
                            draw->AddRectFilled(rowMin, rowMax, field, barRound);
                            draw->AddTriangleFilled(ImVec2(rowMin.x + rowHeight * 0.3f, middle - rowHeight * 0.18f),
                                                    ImVec2(rowMin.x + rowHeight * 0.3f, middle + rowHeight * 0.18f),
                                                    ImVec2(rowMin.x + rowHeight * 0.52f, middle), Theme::U32(p.muted));
                            break;
                        case Styles::Sections::Stripe:
                            draw->AddRectFilled(rowMin, rowMax, Theme::U32(Mix(p.surface, p.raised, 0.45f)), barRound);
                            draw->AddRectFilled(rowMin, ImVec2(rowMin.x + 2.0f, rowMax.y), Theme::U32(p.accent), 1.0f);
                            draw->AddRectFilled(ImVec2(rowMin.x + rowWidth * 0.12f, middle - 1.5f),
                                                ImVec2(rowMin.x + rowWidth * 0.45f, middle + 1.5f), Theme::U32(p.text, 0.9f), 1.0f);
                            break;
                        case Styles::Sections::Rule:
                            draw->AddRectFilled(ImVec2(rowMin.x + rowWidth * 0.1f, middle - 1.5f),
                                                ImVec2(rowMin.x + rowWidth * 0.45f, middle + 1.5f), Theme::U32(p.text, 0.9f), 1.0f);
                            draw->AddLine(ImVec2(rowMin.x, rowMax.y), ImVec2(rowMax.x, rowMax.y), rule);
                            draw->AddLine(ImVec2(rowMin.x, rowMax.y), ImVec2(rowMin.x + rowWidth * 0.5f, rowMax.y),
                                          Theme::U32(p.accent), 2.0f);
                            break;
                        case Styles::Sections::Caps:
                            draw->AddRectFilled(ImVec2(rowMin.x, middle - 1.0f), ImVec2(rowMin.x + rowWidth * 0.32f, middle + 1.0f),
                                                Theme::U32(p.muted, 0.9f), 1.0f);
                            draw->AddCircleFilled(ImVec2(rowMax.x - rowHeight * 0.4f, middle), rowHeight * 0.38f, field, 12);
                            break;
                        case Styles::Sections::Card:
                            draw->AddRectFilled(rowMin, rowMax, field, rowHeight * 0.5f);
                            draw->AddCircleFilled(ImVec2(rowMax.x - rowHeight * 0.5f, middle), rowHeight * 0.3f,
                                                  Theme::U32(p.accent), 12);
                            break;
                    }
                    continue;
                }
                const float fraction = fractions[i - 1];
                switch (look.sliders)
                {
                    case Styles::Sliders::Fill:
                        draw->AddRectFilled(rowMin, rowMax, field, barRound);
                        draw->AddRectFilled(rowMin, ImVec2(rowMin.x + rowWidth * fraction, rowMax.y),
                                            Theme::U32(p.accent, look.glass ? 0.7f : 0.55f), barRound);
                        break;
                    case Styles::Sliders::Line:
                        draw->AddRectFilled(rowMin, rowMax, field, barRound);
                        draw->AddLine(ImVec2(rowMin.x, rowMax.y - 1.0f), ImVec2(rowMax.x, rowMax.y - 1.0f), rule);
                        draw->AddLine(ImVec2(rowMin.x, rowMax.y - 1.0f), ImVec2(rowMin.x + rowWidth * fraction, rowMax.y - 1.0f),
                                      Theme::U32(p.accent), 2.0f);
                        break;
                    case Styles::Sliders::Track:
                        draw->AddRectFilled(ImVec2(rowMin.x, middle - 1.0f), ImVec2(rowMax.x, middle + 1.0f),
                                            Theme::U32(Mix(p.surface, p.raised, 0.9f)), 1.0f);
                        draw->AddRectFilled(ImVec2(rowMin.x, middle - 1.0f), ImVec2(rowMin.x + rowWidth * fraction, middle + 1.0f),
                                            Theme::U32(p.accent), 1.0f);
                        draw->AddCircleFilled(ImVec2(rowMin.x + rowWidth * fraction, middle), rowHeight * 0.36f,
                                              Theme::U32(p.accent), 12);
                        break;
                    case Styles::Sliders::Scrub:
                        draw->AddRectFilled(ImVec2(rowMax.x - rowWidth * 0.34f, middle - 1.5f),
                                            ImVec2(rowMax.x - rowWidth * 0.08f, middle + 1.5f), Theme::U32(p.accent), 1.0f);
                        for (float x = rowMax.x - rowWidth * 0.34f; x < rowMax.x - rowWidth * 0.08f; x += 3.0f)
                            draw->AddLine(ImVec2(x, middle + 3.0f), ImVec2(x + 1.5f, middle + 3.0f), Theme::U32(p.accent, 0.7f));
                        draw->AddRectFilled(ImVec2(rowMin.x, middle - 1.0f), ImVec2(rowMin.x + rowWidth * 0.38f, middle + 1.0f),
                                            Theme::U32(p.muted, 0.6f), 1.0f);
                        break;
                }
            }
            // the icon rail (a card of its own where the look has cards), the first tab marked as the look marks it
            const auto [railMin, railMax] = part(places.rail);
            // (none where the tabs are along the panel's top)
            const bool hasRail = !look.placement.railTop;
            if (hasRail && (cards || look.glass))
            {
                draw->AddRectFilled(railMin, railMax, look.glass ? Theme::U32(p.surface, 0.5f) : Theme::U32(p.surface),
                                    card * 0.7f);
                if (cards && !look.glass)
                    draw->AddRect(railMin, railMax, outline, card * 0.7f);
            }
            const float iconX = (railMin.x + railMax.x) * 0.5f, iconRadius = width * 0.02f;
            const float railTop = at(0, places.view.top).y, railSpan = at(0, places.view.bottom).y - railTop;
            for (int i = 0; hasRail && i < 4; ++i)
            {
                const ImVec2 center(iconX, railTop + railSpan * (0.14f + 0.2f * static_cast<float>(i)));
                if (i != 0)
                {
                    draw->AddCircleFilled(center, iconRadius, Theme::U32(p.muted, 0.75f), 12);
                    continue;
                }
                switch (look.tabs)
                {
                    case Styles::Tabs::Pill:
                        draw->AddRectFilled(ImVec2(center.x - iconRadius * 1.5f, center.y - iconRadius * 1.5f),
                                            ImVec2(center.x + iconRadius * 1.5f, center.y + iconRadius * 1.5f),
                                            Theme::U32(p.accent), iconRadius * 0.7f);
                        break;
                    case Styles::Tabs::Round:
                        draw->AddCircleFilled(center, iconRadius * 1.6f, Theme::U32(p.accent), 16);
                        break;
                    case Styles::Tabs::Bar:
                    case Styles::Tabs::Line:
                    {
                        if (look.tabs == Styles::Tabs::Bar)
                            draw->AddRectFilled(ImVec2(center.x - iconRadius * 1.5f, center.y - iconRadius * 1.5f),
                                                ImVec2(center.x + iconRadius * 1.5f, center.y + iconRadius * 1.5f),
                                                Theme::U32(p.raised));
                        const float edge = look.placement.railLeft ? railMin.x : railMax.x - 2.0f;
                        draw->AddRectFilled(ImVec2(edge, center.y - iconRadius * 1.4f),
                                            ImVec2(edge + 2.0f, center.y + iconRadius * 1.4f), Theme::U32(p.accent));
                        draw->AddCircleFilled(center, iconRadius, Theme::U32(p.accent), 12);
                        break;
                    }
                }
            }
            // the timeline: two tracks, and the playhead as the look draws it
            const auto [timelineMin, timelineMax] = part(places.timeline);
            if (look.glass)
            {
                draw->AddRectFilled(timelineMin, timelineMax, Theme::U32({0xFFFFFF}, 0.08f), card * 0.7f);
                draw->AddRect(timelineMin, timelineMax, Theme::U32({0xFFFFFF}, 0.16f), card * 0.7f);
            }
            else if (!flat)
            {
                draw->AddRectFilled(timelineMin, timelineMax, Theme::U32(p.surface), card * 0.7f);
                if (look.shape.borders || cards)
                    draw->AddRect(timelineMin, timelineMax, outline, card * 0.7f);
            }
            const float timelineWidth = timelineMax.x - timelineMin.x, timelineHeight = timelineMax.y - timelineMin.y;
            const auto on = [&](float x, float y) {
                return ImVec2(timelineMin.x + timelineWidth * x, timelineMin.y + timelineHeight * y);
            };
            draw->AddRectFilled(on(0.04f, 0.2f), on(0.42f, 0.42f), Theme::U32(p.accent), barRound);
            draw->AddRectFilled(on(0.30f, 0.58f), on(0.66f, 0.8f), Theme::U32(p.ok), barRound);
            const float lineX = std::floor(on(0.52f, 0).x);
            draw->AddLine(ImVec2(lineX, timelineMin.y + timelineHeight * 0.12f),
                          ImVec2(lineX, timelineMin.y + timelineHeight * 0.92f), Theme::U32(p.text, 0.9f),
                          look.timeline.line > 1.2f ? 1.5f : 1.0f);
            const float headY = timelineMin.y + timelineHeight * 0.12f, head = std::max(width * 0.014f, 1.5f);
            switch (look.timeline.head)
            {
                case Styles::Head::Triangle:
                    draw->AddTriangleFilled(ImVec2(lineX - head, headY - head * 0.8f), ImVec2(lineX + head, headY - head * 0.8f),
                                            ImVec2(lineX, headY + head * 0.6f), Theme::U32(p.text, 0.9f));
                    break;
                case Styles::Head::Flag:
                    draw->AddRectFilled(ImVec2(lineX - head, headY - head), ImVec2(lineX + head, headY + head * 0.4f),
                                        Theme::U32(p.text, 0.9f));
                    break;
                case Styles::Head::Dot:
                    draw->AddCircleFilled(ImVec2(lineX, headY), head, Theme::U32(p.text, 0.9f), 10);
                    break;
                case Styles::Head::Square:
                    draw->AddRectFilled(ImVec2(lineX - head * 0.8f, headY - head), ImVec2(lineX + head * 0.8f, headY + head * 0.6f),
                                        Theme::U32(p.text, 0.9f), 1.0f);
                    break;
            }
            draw->AddRect(min, max, look.glass ? Theme::U32({0xFFFFFF}, 0.14f) : Theme::U32(p.border));
            draw->PopClipRect();
        }

        // The editor's look: Classic, or a built-in one, each a little picture of itself, the one in use ringed
        void DrawLookPicker(PreferencesConfiguration& preferences)
        {
            std::vector<LookChoice> choices;
            const auto classicShape =
                Styles::ClassicShape(preferences.uiRounding, preferences.uiSpacing, preferences.uiBorders);
            choices.push_back({Styles::CLASSIC_ID, "Classic",
                               "The editor as it has been, in the colors, corners and glass you set below",
                               Theme::Classic(), classicShape, preferences.uiGlass, Theme::ClassicGradient(),
                               Styles::CLASSIC_PLACEMENT, Styles::CLASSIC_TABS, Styles::CLASSIC_TIMELINE,
                               Styles::Sections::Bar, Styles::Sliders::Fill});
            for (const auto& builtIn : Styles::BUILT_IN)
            {
                // (in the colors the user gave it, if any)
                const auto look = Theme::Tinted(builtIn);
                choices.push_back({look.id, look.name, look.description, look.palette, look.shape, look.glass,
                                   {look.glassDeep, look.glassGlow, look.glassTintA, look.glassTintB}, look.placement,
                                   look.tabs, look.timeline, look.sections, look.sliders});
            }

            const float fontSize = ImGui::GetFontSize();
            const auto grid = TileGrid();
            const float gap = grid.gap, tileWidth = grid.width, tileHeight = std::floor(tileWidth * 0.62f);
            const auto& current = Theme::Current();
            auto* draw = ImGui::GetWindowDrawList();
            for (std::size_t i = 0; i < choices.size(); ++i)
            {
                const auto& choice = choices[i];
                const std::string name(choice.name);
                if (i % static_cast<std::size_t>(grid.perRow) != 0)
                    ImGui::SameLine(0.0f, gap);
                ImGui::BeginGroup();
                ImGui::PushID(name.c_str());
                const bool active = preferences.uiStyle == choice.id;
                if (ImGui::InvisibleButton("##look", ImVec2(tileWidth, tileHeight)) && !active)
                {
                    preferences.uiStyle = choice.id;
                    UIManager::Get().ApplyPalette();
                    changed = true;
                }
                const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
                DrawLookPicture(draw, min, max, choice, fontSize);
                if (active)
                    draw->AddRect(min - ImVec2(2, 2), max + ImVec2(2, 2), Theme::U32(current.text), 3.0f, 0, 2.0f);
                else if (ImGui::IsItemHovered())
                    draw->AddRect(min - ImVec2(1, 1), max + ImVec2(1, 1), Theme::U32(current.muted), 3.0f, 0, 1.5f);
                ImGui::SetItemTooltip("%s", std::string(choice.description).c_str());
                // its name under it, centered
                const float nameWidth = ImGui::CalcTextSize(name.c_str()).x;
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (tileWidth - nameWidth) * 0.5f));
                ImGui::TextUnformatted(name.c_str());
                ImGui::PopID();
                ImGui::EndGroup();
            }
            // what the one in use is
            for (const auto& choice : choices)
                if (preferences.uiStyle == choice.id)
                    Hint(std::string(choice.description));
        }

        // What each tile of the animation picker keeps from one frame to the next: its demo's mark (the pill's two
        // edges) and the turn of its header's chevron
        struct MotionDemo
        {
            Motions::Span mark;
            float turn = 0.0f;
            float turnVelocity = 0.0f;
        };

        // A style of animation in miniature, playing over and over in the editor's own colors: the rail's pill travels
        // to the next tab, that tab's page (a card) comes in, its section's contents open under the header (the
        // chevron turning), and what is lit breathes (the dot's ring), each as the style does it. Positions are in the
        // tile, so the picture does not care where the window has scrolled.
        void DrawMotionPicture(ImDrawList* draw, ImVec2 min, ImVec2 max, const Motions::Motion& motion, MotionDemo& demo,
                               float fontSize)
        {
            using Palettes::Mix;
            const auto& p = Theme::Current();
            const float width = max.x - min.x, height = max.y - min.y;
            const float seconds = ImGui::GetIO().DeltaTime;
            constexpr float PERIOD = 3.0f, OPENS_AT = 1.0f, SHUT_AT = 2.3f;
            const float time = static_cast<float>(ImGui::GetTime());
            const int cycle = static_cast<int>(time / PERIOD);
            const float t = time - static_cast<float>(cycle) * PERIOD;
            const int shown = cycle % 4;
            const float reach = fontSize * 0.7f;  // (a slide's or a rise's em, as far as the little card goes)

            draw->PushClipRect(min, max, true);
            draw->AddRectFilled(min, max, Theme::U32(p.bg));

            // the rail with its pill, which goes to the next tab as each cycle begins
            const float railWidth = std::floor(width * 0.22f);
            draw->AddRectFilled(min, ImVec2(min.x + railWidth, max.y), Theme::U32(p.surface));
            const float slot = (height - 6.0f) / 4.0f;
            const auto slotTop = [&](int i) { return 3.0f + slot * static_cast<float>(i); };
            Motions::StepSpan(motion, demo.mark, slotTop(shown) + 1.0f, slotTop(shown) + slot - 1.0f, 16.0f, seconds,
                              0.3f);
            const ImVec2 pillMin(min.x + 3.0f, min.y + demo.mark.a), pillMax(min.x + railWidth - 3.0f, min.y + demo.mark.b);
            LookWidgets::DrawBreath(draw, pillMin, pillMax, motion);
            draw->AddRectFilled(pillMin, pillMax, Theme::U32(p.accent), 3.0f);
            for (int i = 0; i < 4; ++i)
            {
                // (an icon takes the pill's text color as the pill covers it)
                const float cover =
                    std::clamp((std::min(demo.mark.b, slotTop(i) + slot) - std::max(demo.mark.a, slotTop(i))) / slot, 0.0f, 1.0f);
                draw->AddCircleFilled(ImVec2(min.x + railWidth * 0.5f, min.y + slotTop(i) + slot * 0.5f),
                                      std::max(slot * 0.2f, 1.5f), Theme::U32(Mix(p.muted, p.onAccent, cover)), 10);
            }

            // the page: a card, which arrives as the style has pages arrive (moved and scaled about its top middle)
            const float left = min.x + railWidth + 5.0f, right = max.x - 5.0f, top = min.y + 5.0f, bottom = max.y - 5.0f;
            const auto pose = Motions::Enter(motion.page, t, motion.pageSeconds, 1.0f);
            const ImVec2 pivot((left + right) * 0.5f, top), shift(pose.x * reach, pose.y * reach);
            const auto place = [&](float x, float y) {
                return ImVec2(pivot.x + (x - pivot.x) * pose.scale + shift.x, pivot.y + (y - pivot.y) * pose.scale + shift.y);
            };
            const float round = 4.0f * pose.scale;
            draw->AddRectFilled(place(left, top), place(right, bottom), Theme::U32(p.raised, pose.alpha), round);
            draw->AddRect(place(left, top), place(right, bottom), Theme::U32(p.border, pose.alpha), round);

            // its section's header: the dot that breathes, a title, and the chevron, which turns as the section opens and
            // shuts
            const float header = (bottom - top) * 0.3f;
            const auto dot = place(left + 8.0f, top + header * 0.5f);
            if (motion.pulse > 0.0f)
            {
                const float phase = std::fmod(time, 1.2f) / 1.2f;
                draw->AddCircle(dot, 2.2f + 5.0f * phase, Theme::U32(p.accent, 0.55f * motion.pulse * (1.0f - phase) * pose.alpha),
                                14, 1.2f);
            }
            draw->AddCircleFilled(dot, 2.2f, Theme::U32(p.accent, pose.alpha), 10);
            draw->AddRectFilled(place(left + 14.0f, top + header * 0.5f - 1.0f),
                                place(left + 14.0f + (right - left) * 0.34f, top + header * 0.5f + 1.0f),
                                Theme::U32(p.muted, pose.alpha), 1.0f);
            const bool open = t >= OPENS_AT && t < SHUT_AT;
            Motions::Ease(motion, demo.turn, demo.turnVelocity, open ? 1.0f : 0.0f, 14.0f, seconds);
            {
                const float angle = std::clamp(demo.turn, -0.3f, 1.3f) * 1.5708f, c = std::cos(angle), s = std::sin(angle);
                const float cx = right - 8.0f, cy = top + header * 0.5f;
                const std::array<ImVec2, 3> corners = {{ImVec2(3.2f, 0.0f), ImVec2(-2.2f, -2.8f), ImVec2(-2.2f, 2.8f)}};
                std::array<ImVec2, 3> turned{};
                for (std::size_t i = 0; i < corners.size(); ++i)
                    turned[i] = place(cx + corners[i].x * c - corners[i].y * s, cy + corners[i].x * s + corners[i].y * c);
                draw->AddConvexPolyFilled(turned.data(), 3, Theme::U32(p.muted, pose.alpha));
            }

            // its contents, once open: two sliders, arriving as the style has a section's contents arrive (a wipe down,
            // a fade, a drop)
            if (open)
            {
                const auto reveal = Motions::Revealed(motion.reveal, t - OPENS_AT, motion.revealSeconds);
                const float contentTop = top + header + 3.0f, rowHeight = (bottom - contentTop - 5.0f) * 0.5f;
                const float lift = reveal.lift * reach;
                const float cut = contentTop + (bottom - contentTop) * reveal.wipe;
                draw->PushClipRect(ImVec2(min.x, min.y), ImVec2(max.x, std::min(max.y, place(left, cut).y)), true);
                const float fill[2] = {0.62f, 0.30f};
                for (int row = 0; row < 2; ++row)
                {
                    const float y = contentTop + rowHeight * static_cast<float>(row) + lift;
                    const auto trackMin = place(left + 6.0f, y + 1.0f), trackMax = place(right - 6.0f, y + rowHeight - 2.0f);
                    const float a = pose.alpha * reveal.alpha;
                    draw->AddRectFilled(trackMin, trackMax, Theme::U32(p.border, a), 2.0f);
                    draw->AddRectFilled(trackMin, ImVec2(trackMin.x + (trackMax.x - trackMin.x) * fill[row], trackMax.y),
                                        Theme::U32(p.accent, a), 2.0f);
                }
                draw->PopClipRect();
            }
            draw->AddRect(min, max, Theme::U32(p.border));
            draw->PopClipRect();
        }

        // How the editor moves: a style of animation, or the one that follows the look (the default), each a little
        // demo of itself playing, the one in use ringed
        void DrawMotionPicker(PreferencesConfiguration& preferences)
        {
            const auto* look = Styles::Find(preferences.uiStyle);
            const auto* followed = Motions::Find(look ? look->motion : Styles::CLASSIC_MOTION);
            const auto& following = followed ? *followed : Motions::Smooth();
            struct Choice
            {
                std::string_view id;
                std::string name;
                std::string description;
                const Motions::Motion* motion;
            };
            std::vector<Choice> choices;
            choices.push_back({Motions::AUTO_ID, "Auto",
                               std::format("Follows the look: {} goes with {}. {}", look ? look->name : "Classic",
                                           following.name, following.description),
                               &following});
            for (const auto& motion : Motions::ALL)
                choices.push_back({motion.id, std::string(motion.name), std::string(motion.description), &motion});

            static std::array<MotionDemo, Motions::ALL.size() + 1> demos;
            const float fontSize = ImGui::GetFontSize();
            const auto grid = TileGrid();
            const float gap = grid.gap, tileWidth = grid.width, tileHeight = std::floor(tileWidth * 0.62f);
            const auto& current = Theme::Current();
            auto* draw = ImGui::GetWindowDrawList();
            for (std::size_t i = 0; i < choices.size(); ++i)
            {
                const auto& choice = choices[i];
                if (i % static_cast<std::size_t>(grid.perRow) != 0)
                    ImGui::SameLine(0.0f, gap);
                ImGui::BeginGroup();
                ImGui::PushID(choice.name.c_str());
                const bool active = preferences.uiMotion == choice.id;
                if (ImGui::InvisibleButton("##motion", ImVec2(tileWidth, tileHeight)) && !active)
                {
                    preferences.uiMotion = std::string(choice.id);
                    changed = true;
                }
                const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
                DrawMotionPicture(draw, min, max, *choice.motion, demos[i], fontSize);
                if (active)
                    draw->AddRect(min - ImVec2(2, 2), max + ImVec2(2, 2), Theme::U32(current.text), 3.0f, 0, 2.0f);
                else if (ImGui::IsItemHovered())
                    draw->AddRect(min - ImVec2(1, 1), max + ImVec2(1, 1), Theme::U32(current.muted), 3.0f, 0, 1.5f);
                ImGui::SetItemTooltip("%s", choice.description.c_str());
                const float nameWidth = ImGui::CalcTextSize(choice.name.c_str()).x;
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (tileWidth - nameWidth) * 0.5f));
                ImGui::TextUnformatted(choice.name.c_str());
                ImGui::PopID();
                ImGui::EndGroup();
            }
            for (const auto& choice : choices)
                if (preferences.uiMotion == choice.id)
                    Hint(choice.description);
        }
    }  // namespace

    void Preferences::Initialize()
    {
    }

    // a color of the preferences (0xRRGGBB) with ImGui's picker; whether it changed
    bool EditColor(const char* label, std::uint32_t& rgb)
    {
        float color[3] = {static_cast<float>((rgb >> 16) & 0xFF) / 255.0f, static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                          static_cast<float>(rgb & 0xFF) / 255.0f};
        const bool picked = ImGui::ColorEdit3(label, color, ImGuiColorEditFlags_NoInputs);
        // (a fine outline round the swatch, which is the window's own color when it's the background's)
        const auto swatch = ImGui::GetItemRectMin();
        const float side = ImGui::GetFrameHeight();
        ImGui::GetWindowDrawList()->AddRect(swatch, swatch + ImVec2(side, side), Theme::U32(Theme::Current().muted, 0.45f),
                                            ImGui::GetStyle().FrameRounding);
        if (!picked)
            return false;
        const auto channel = [](float value) {
            return static_cast<std::uint32_t>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
        };
        rgb = channel(color[0]) << 16 | channel(color[1]) << 8 | channel(color[2]);
        return true;
    }

    // The colors of a built-in look, which the user can change: the editor's background, text and accent, and for glass
    // the gradient's glow and deep color, each a picker that shows the color the look has now; and a button that puts the
    // look's own back. (What the user changed is kept for the look, so going to another look and back keeps it.)
    void DrawLookColors(PreferencesConfiguration& preferences, const Styles::Look& own)
    {
        const auto* now = Theme::CurrentLook();
        if (!now)
            return;
        const std::string id(own.id);
        auto& tint = preferences.uiTints[id];
        bool edited = false;
        // a picker: the color the look has now, and a change that makes it the user's
        const auto pick = [&](const char* label, std::optional<std::uint32_t>& value, Palettes::Color shown) {
            auto rgb = value.value_or(shown.rgb);
            if (EditColor(label, rgb))
            {
                value = rgb;
                edited = true;
            }
        };
        pick("Background##lookBackground", tint.background, now->palette.bg);
        ImGui::SameLine();
        pick("Text##lookText", tint.text, now->palette.text);
        ImGui::SameLine();
        pick("Accent##lookAccent", tint.accent, now->palette.accent);
        if (own.glass)
        {
            pick("Glow##lookGlow", tint.glow, now->glassGlow);
            ImGui::SameLine();
            pick("Deep##lookDeep", tint.deep, now->glassDeep);
            ImGui::SetItemTooltip("The glass's gradient: the deep color it glows in, and its glow");
        }
        if (tint.Any())
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset##lookColors"))
            {
                tint = {};
                edited = true;
            }
            ImGui::SetItemTooltip("Put the look's own colors back");
        }
        // (nothing kept for a look whose colors are its own)
        if (!tint.Any())
            preferences.uiTints.erase(id);
        if (edited)
        {
            UIManager::Get().ApplyPalette();
            changed = true;
        }
    }

    namespace
    {
        // The window's pages, one tab each
        enum Page
        {
            PageLook,
            PageAnimation,
            PagePicture,
            PagePeople,
            PageGeneral,
        };
        // the one shown (kept while the game runs)
        int shownPage = PageLook;

        // what the tabs keep their motion by, apart from the side panel's
        constexpr std::uint32_t TABS_ID = 0x50524546;

        // whether a section has been begun on this page (the first has no room above it)
        bool sectionBegun = false;

        // A row of a page: its label at the left, then the field, which is as wide as it says (in ems) or what is left
        constexpr float LABEL_WIDTH = 8.5f;
        constexpr float FIELD_WIDTH = 16.0f;
        void Row(const char* label, float fieldWidth = FIELD_WIDTH)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::SameLine(ImGui::GetFontSize() * LABEL_WIDTH);
            ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * fieldWidth));
        }

        // A section of a page: its title in the muted color with a fine line after it across the page
        void Section(const char* title)
        {
            const float fontSize = ImGui::GetFontSize();
            if (sectionBegun)
                ImGui::Dummy(ImVec2(0.0f, std::floor(fontSize * 0.8f)));
            sectionBegun = true;
            const auto& palette = Theme::Current();
            auto* draw = ImGui::GetWindowDrawList();
            const auto at = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x;
            const auto size = ImGui::CalcTextSize(title);
            draw->AddText(at, Theme::U32(palette.muted), title);
            const float y = std::floor(at.y + size.y * 0.55f);
            draw->AddLine(ImVec2(at.x + size.x + std::floor(fontSize * 0.6f), y), ImVec2(at.x + width, y),
                          Theme::U32(palette.border, 0.8f));
            ImGui::Dummy(ImVec2(width, size.y + std::floor(fontSize * 0.2f)));
        }

        // What a setting does, in the muted color under it, in line with its label (wrapped at the window's edge)
        void Describe(const char* text)
        {
            const auto& style = ImGui::GetStyle();
            const float indent = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x;
            // (closer to its box than the next item is)
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() - std::floor(style.ItemSpacing.y * 0.5f));
            ImGui::Indent(indent);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(text);
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            ImGui::Unindent(indent);
        }

        // A box with what it does under it, and the whole of it as its tooltip if that says more
        bool Toggle(const char* label, bool& value, const char* description, const char* tooltip = nullptr)
        {
            const bool pressed = ImGui::Checkbox(label, &value);
            if (tooltip)
                ImGui::SetItemTooltip("%s", tooltip);
            Describe(description);
            ImGui::Dummy(ImVec2(0.0f, std::floor(ImGui::GetFontSize() * 0.25f)));
            return pressed;
        }
    }  // namespace

    // What a built-in look puts over the view, each of which can be left off (Classic has neither)
    void DrawLookWidgets(PreferencesConfiguration& preferences)
    {
        changed |= Toggle("Tool strip", preferences.uiToolStrip,
                          "Buttons down the picture's left edge: add, scene list, camera, gizmo.",
                          "Buttons down the picture's left edge: Add, the scene list, the camera (it switches "
                          "between the free and the dolly camera) and the gizmo's modes. Off, the gizmo's "
                          "row is at its top left, as in Classic.");
        changed |= Toggle("Readouts", preferences.uiReadouts,
                          "Chips along the bottom edge: recording time, size, rate and film time.",
                          "Chips along the picture's bottom edge: how long a recording has run, its size and rate, "
                          "and the film's time.");
        // (it sits beside the strip)
        ImGui::BeginDisabled(!preferences.uiToolStrip);
        changed |= Toggle("Scene list", preferences.uiSceneList,
                          "A card beside the strip listing the scene's actors, effects, props and lights.",
                          "A card beside the strip with the scene's actors, effects, props and lights: click one to "
                          "select it, double-click to fly the camera to it, and the eye hides it. It is also in the "
                          "View menu. It needs the tool strip.");
        ImGui::EndDisabled();
    }

    namespace
    {
        // the palette, shared with the launcher (Classic's colors): a dot of each one's accent (and the user's own
        // last), the one in use ringed, seven a row, and the user's own three colors
        void DrawPaletteColors(PreferencesConfiguration& preferences)
        {
            const auto& current = Theme::Current();
            const float dot = ImGui::GetFrameHeight() * 1.1f;
            auto* drawList = ImGui::GetWindowDrawList();
            const auto custom = Palettes::MakeCustom({preferences.customBackground}, {preferences.customText},
                                                     {preferences.customAccent});
            std::vector<const Palettes::Palette*> palettes;
            for (const auto& palette : Palettes::ALL)
                palettes.push_back(&palette);
            palettes.push_back(&custom);
            for (std::size_t i = 0; i < palettes.size(); ++i)
            {
                const auto& palette = *palettes[i];
                ImGui::PushID(palette.id.data());
                if (i % 7 != 0)
                    ImGui::SameLine(0.0f, dot * 0.35f);
                if (ImGui::InvisibleButton("##palette", ImVec2(dot, dot)))
                {
                    preferences.palette = palette.id;
                    UIManager::Get().ApplyPalette();
                    changed = true;
                }
                const auto center = (ImGui::GetItemRectMin() + ImGui::GetItemRectMax()) * 0.5f;
                if (palette.id == current.id)
                    drawList->AddCircle(center, dot * 0.5f - 1.0f, Theme::U32(current.text), 24, 2.0f);
                else if (ImGui::IsItemHovered())
                    drawList->AddCircle(center, dot * 0.5f - 1.0f, Theme::U32(current.muted), 24, 1.5f);
                // (the background's half and the accent's)
                drawList->AddCircleFilled(center, dot * 0.5f - 4.0f, Theme::U32(palette.bg), 24);
                drawList->PathArcTo(center, dot * 0.5f - 4.0f, -1.5708f, 1.5708f, 16);
                drawList->PathFillConvex(Theme::U32(palette.accent));
                drawList->AddCircle(center, dot * 0.5f - 4.0f, Theme::U32(palette.raised), 24, 1.0f);
                ImGui::SetItemTooltip("%s", std::string(palette.name).c_str());
                ImGui::PopID();
            }
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s", std::string(current.name).c_str());
            ImGui::SetItemTooltip("The editor's colors (and the launcher's, but for Custom)");

            // the user's own: its three colors
            if (preferences.palette == Palettes::CUSTOM_ID)
            {
                bool edited = EditColor("Background##customBackground", preferences.customBackground);
                ImGui::SameLine();
                edited |= EditColor("Text##customText", preferences.customText);
                ImGui::SameLine();
                edited |= EditColor("Accent##customAccent", preferences.customAccent);
                if (edited)
                {
                    UIManager::Get().ApplyPalette();
                    changed = true;
                }
            }
        }

        // The shape: corners, spacing, borders and glass (Classic's own: a built-in look has its own of these, so only
        // a glass one has a wallpaper to choose)
        void DrawStyle(PreferencesConfiguration& preferences, const Styles::Look* look)
        {
            // (a built-in look's shape is its own: only a glass one has something to set)
            if (look && !look->glass)
                return;
            Section(look ? "Glass" : "Style");
            const auto glassOn = [&] { return look ? look->glass : preferences.uiGlass; };
            bool styled = false;
            if (!look)
            {
                Row("Corners");
                styled |= ImGui::SliderFloat("##uiRounding", &preferences.uiRounding, 0.0f, 1.0f,
                                             preferences.uiRounding < 0.01f ? "Square" : "%.2f",
                                             ImGuiSliderFlags_AlwaysClamp);
                ImGui::SetItemTooltip("Square to round corners on buttons, fields, panels and tabs");
                Row("Spacing");
                constexpr std::array SPACINGS = {"Compact", "Normal", "Roomy"};
                styled |= ImGui::Combo("##uiSpacing", &preferences.uiSpacing, SPACINGS.data(),
                                       static_cast<int>(SPACINGS.size()));
                ImGui::Dummy(ImVec2(0.0f, 2.0f));
                styled |= ImGui::Checkbox("Borders round fields and buttons", &preferences.uiBorders);
                styled |= ImGui::Checkbox("Glass panels", &preferences.uiGlass);
                ImGui::SetItemTooltip("See-through, frosted panels over a wallpaper");
            }
            if (glassOn())
            {
                Row("Wallpaper");
                const std::string own = look ? "The look's own" : "The palette's own";
                const std::string wallpaper = preferences.uiWallpaper.empty()
                                                  ? own
                                                  : PathUtils::ToUtf8(PathUtils::FromUtf8(preferences.uiWallpaper).filename());
                if (ImGui::BeginCombo("##uiWallpaper", wallpaper.c_str()))
                {
                    if (ImGui::Selectable(own.c_str(), preferences.uiWallpaper.empty()))
                    {
                        preferences.uiWallpaper.clear();
                        changed = true;
                    }
                    if (ImGui::Selectable("An image file..."))
                    {
                        if (const auto path = PathUtils::OpenFileDialog(
                                false, OFN_EXPLORER | OFN_FILEMUSTEXIST,
                                "Images\0*.png;*.jpg;*.jpeg;*.bmp;*.dds\0All Files\0*.*\0", "png"))
                        {
                            preferences.uiWallpaper = PathUtils::ToUtf8(*path);
                            changed = true;
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::SetItemTooltip("The picture behind the glass panels (PNG, JPG, BMP or DDS)");
                // the liquid gradient's colours, which the editor's own colours come from while it's glass
                if (!look)
                {
                    Row("Gradient");
                    bool tinted = EditColor("Glow##uiGlassColor", preferences.uiGlassColor);
                    ImGui::SameLine();
                    tinted |= EditColor("Deep##uiGlassBase", preferences.uiGlassBase);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Reset##uiGlassReset"))
                    {
                        preferences.uiGlassColor = 0x000000;
                        preferences.uiGlassBase = 0x000000;
                        tinted = true;
                    }
                    if (tinted)
                    {
                        UIManager::Get().ApplyPalette();
                        changed = true;
                    }
                }
            }
            if (styled)
            {
                UIManager::Get().ApplyPalette();
                changed = true;
            }
        }

        // the font: Rubik, a Windows one, or a file
        void DrawFont(PreferencesConfiguration& preferences)
        {
            Section("Text");
            Row("Font");
            const std::string shown = preferences.uiFont.empty() ? "Alte Haas Grotesk (T6Iris)"
                                      : PathUtils::FromUtf8(preferences.uiFont).has_extension()
                                          ? PathUtils::ToUtf8(PathUtils::FromUtf8(preferences.uiFont).filename())
                                          : preferences.uiFont;
            bool fontChanged = false;
            if (ImGui::BeginCombo("##uiFont", shown.c_str()))
            {
                if (ImGui::Selectable("Alte Haas Grotesk (T6Iris)", preferences.uiFont.empty()))
                {
                    preferences.uiFont.clear();
                    fontChanged = true;
                }
                for (const auto& font : Fonts::ALL)
                {
                    const std::string name(font.name);
                    if (ImGui::Selectable(name.c_str(), preferences.uiFont == name))
                    {
                        preferences.uiFont = name;
                        fontChanged = true;
                    }
                }
                if (ImGui::Selectable("A font file..."))
                {
                    if (const auto path = PathUtils::OpenFileDialog(false, OFN_EXPLORER | OFN_FILEMUSTEXIST,
                                                                    "Fonts\0*.ttf;*.otf\0All Files\0*.*\0", "ttf"))
                    {
                        preferences.uiFont = PathUtils::ToUtf8(*path);
                        fontChanged = true;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip("The editor's font. Its size is the UI scale's (View menu)");
            if (fontChanged)
            {
                UIManager::Get().ReloadFonts();
                changed = true;
            }
        }

        // Look: the editor's look (Classic, or a built-in one) with its colors, what it puts over the view, its shape
        // and wallpaper, and the font
        void DrawLookPage(PreferencesConfiguration& preferences)
        {
            const auto* look = Styles::Find(preferences.uiStyle);
            DrawLookPicker(preferences);
            // (where Classic's corners and spacing are)
            if (look)
                Hint(std::format("{} sets its own corners and spacing. Choose Classic to set yours.", look->name));
            // (the picker and its hints are the page's first part: the next section has room above it)
            sectionBegun = true;

            Section("Colors");
            if (look)
                DrawLookColors(preferences, *look);
            else
                DrawPaletteColors(preferences);
            // the timeline's playhead: a colour of its own, or the palette's accent
            ImGui::Dummy(ImVec2(0.0f, 2.0f));
            changed |= ImGui::Checkbox("Timeline marker in its own color", &preferences.playheadOwnColor);
            ImGui::SetItemTooltip("The line that shows where you are on the timeline; off, it takes the accent color");
            if (preferences.playheadOwnColor)
            {
                ImGui::SameLine();
                changed |= EditColor("##playheadColor", preferences.playheadColor);
            }

            if (look)
            {
                Section("Over the view");
                DrawLookWidgets(preferences);
            }
            DrawStyle(preferences, look);
            DrawFont(preferences);
        }

        // Animation: how the editor moves
        void DrawAnimationPage(PreferencesConfiguration& preferences)
        {
            DrawMotionPicker(preferences);
            sectionBegun = true;
        }

        // Picture: what is drawn over the game's picture, and the camera
        void DrawPicturePage(PreferencesConfiguration& preferences, bool t6)
        {
            Section("ReShade");
            changed |= Toggle("Blur and lens effects after ReShade's effects", preferences.effectsAfterReShade,
                              "Depth of field, blur, flares and lens dirt draw over ReShade's effects.",
                              "Depth of field, blur, flares, lens dirt and the shutter are drawn over ReShade's effects, "
                              "not under them. For ReShade effects that read the depth, like MXAO, which shade a "
                              "blurred picture with sharp shadows otherwise. ReShade's grain or sharpening gets blurred "
                              "with it then");
            if (!t6)
                return;
            changed |= Toggle("ReShade depth with anti-aliasing", preferences.reshadeAntiAliasedDepth,
                              "Lets depth effects (MXAO, depth of field, fog) work with anti-aliasing on.",
                              "ReShade can't read the game's depth with its anti-aliasing (MSAA) on, so effects that "
                              "use the depth, like MXAO, depth of field or fog, see none. This gives them the depth "
                              "with its samples resolved to one, the one the lens blur reads, as ReShade's depth "
                              "texture. Its depth settings (reversed, upside down) are as without anti-aliasing. With "
                              "anti-aliasing off it does nothing");

            Section("Game");
            changed |= Toggle("Hide the game's sun flare behind things", preferences.hideGameSunFlare,
                              "Fades the game's own sun flare while something is in front of the sun.",
                              "The game draws a flare, a glare and a whiteout of its own for the map's sun, and in the "
                              "editor's cameras its own check of what hides the sun didn't (the flare showed through "
                              "walls and props). With this on the editor looks at the depth buffer (and the map's "
                              "walls) round the sun and fades them out while it's behind something. Off, they're "
                              "the game's own. Not the Lens flare of the Camera tab, which has its own Hide behind "
                              "things");
            changed |= Toggle("Best model detail in demos", preferences.bestModelDetail,
                              "Guns, characters and map models stay fully detailed at any distance.",
                              "Guns, characters and the map's models are drawn at their most detailed however far they "
                              "are. Off, the game simplifies them with distance, and some guns turn to boxes");

            Section("Camera");
            Row("Near clip", 6.0f);
            ImGui::DragFloat("##nearClip", &preferences.nearClip, 0.02f, 0.1f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            changed |= ImGui::IsItemDeactivatedAfterEdit();
            ImGui::SetItemTooltip("How close the camera can get to something before cutting into it. Lower for close-ups "
                                  "of a face; the game's own is 4. Right-click for 1");
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            {
                preferences.nearClip = 1.0f;
                changed = true;
            }
            Hint("How close the camera can get before cutting into something. Right-click for 1.");
        }

        // People (Black Ops II): the characters the editor builds besides the map's own, and their faces
        void DrawPeoplePage(PreferencesConfiguration& preferences)
        {
            Section("Characters");
            changed |= Toggle("More multiplayer characters", preferences.extraCharacters,
                              "PLA, PMC, SEALs, FBI, ISA and Cordis outfits: up to 68 beside the map's own.",
                              "The other factions' characters (PLA, PMC, SEALs, FBI, ISA and Cordis, with their snow, "
                              "wet and sand looks) join the character browser, up to 68 beside the map's "
                              "own. They are built a few seconds into a film from T6iris-mp-characters.bin, in "
                              "Plugins\\T6iris\\packs. Switched off, none are built; the ones already built stay until "
                              "the game closes");
            changed |= Toggle("Campaign characters", preferences.campaignCharacters,
                              "Woods, Hudson, Menendez and the other named people: 26 outfits.",
                              "The campaign's named people (Woods, Hudson, Menendez, Harper, Salazar, Briggs, Savimbi "
                              "and others, 26 outfits) join the character browser's Campaign section, each named for "
                              "its mission. They are built a little after the multiplayer ones from "
                              "T6iris-campaign-models.bin, in Plugins\\T6iris\\packs. Switched off, none are built; "
                              "the ones already built stay until the game closes");
            changed |= Toggle("Zombie characters", preferences.zombieCharacters,
                              "The zombies maps' zombies, with heads, hats and glowing eyes: 50 models.",
                              "The zombies maps' zombies join the character browser under Zombies "
                              "(Tranzit, Nuketown, Die Rise, Mob of the Dead, Buried and Origins): the regular "
                              "zombies with their heads and hats and glowing eyes, 50 models. They are built a "
                              "little after the campaign's from T6iris-zombie-models.bin, in Plugins\\T6iris\\packs. "
                              "Switched off, none are built; the ones already built stay until the game closes");
            changed |= Toggle("Civilian characters", preferences.civilianCharacters,
                              "The campaign's civilians: villagers, club guests and staff, scientists. 142 people.",
                              "The campaign's civilians join the character browser under Civilians: Panama's and "
                              "Pakistan's villagers and townspeople, Nicaragua's coke workers and Josefina, the women "
                              "and the guests of Karma's club, its staff (bouncers, a dancer, the hotel's workers, "
                              "pilots), Monsoon's scientists and the Red Cross's doctors and nurse, 142 people, each "
                              "with the head and clothes the game gives them and a face that moves. They are built a "
                              "little after the zombies' from T6iris-civilian-models.bin and "
                              "T6iris-civilian-models-2.bin, in Plugins\\T6iris\\packs; their textures take roughly "
                              "150 MB of video memory. Switched off, none are built; the ones already built stay until "
                              "the game closes");
            Hint("Built a few seconds into a film. Switched off, none are built.");

            Section("Faces");
            changed |= Toggle("Moving faces", preferences.movingFaces,
                              "Faces idle, aim, wince and die as the game's players' do.",
                              "Actors' faces move with the game's face animations, as its players' faces do: "
                              "idling, alert while they aim or shoot, wincing when hit, dying (the Actors tab's Look "
                              "page, Face: Auto, and the Face row under an actor's clips). Off, faces stay still but "
                              "for the eyes and the lids' blink");
        }

        // General: the start, updates, demos and developer tools
        void DrawGeneralPage(PreferencesConfiguration& preferences, bool releases)
        {
            Section("Start");
            changed |= Toggle("Logo animation at start", preferences.showIntroLogo,
                              "The logo plays once as the game starts (a click or a key skips it).");

            if (releases)
            {
                Section("Updates");
                constexpr std::array MODES = {"Ask me", "Check without asking", "Never"};
                Row("At start");
                changed |= ImGui::Combo("##updateCheck", &preferences.updateCheck, MODES.data(),
                                        static_cast<int>(MODES.size()));
                ImGui::SetItemTooltip("As the game starts, the editor can look on GitHub for a newer release: one request "
                                      "to github.com, with nothing downloaded or installed (a newer version is only told "
                                      "of, with a link to its page). Ask me: it asks first, and nothing is sent unless "
                                      "you say yes. Check without asking: it looks at every start. Never: it doesn't");
                ImGui::Dummy(ImVec2(0.0f, 2.0f));
                ImGui::BeginDisabled(UpdateCheck::IsLooking());
                if (ImGui::Button("Check for updates now"))
                    UpdateCheck::CheckNow();
                ImGui::EndDisabled();
                if (const auto status = UpdateCheck::GetStatus(); !status.empty())
                {
                    ImGui::SameLine();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("%s", status.c_str());
                }
            }

            Section("Demos");
            changed |= Toggle("Keep each demo's scene and campath inside its file", preferences.sceneInFilm,
                              "Anyone with T6Iris who plays a demo you share sees its scene and campath.",
                              "Anyone with T6Iris who plays a demo you share sees its actors, animations, campath, keys "
                              "and effects. The demo still plays as before for everyone; its original is kept in "
                              "iris\\film-backups");

            Section("Advanced");
            changed |= Toggle("Developer tools", preferences.developerTools,
                              "The ImGui demo and the debug panel, in the Help menu.");
        }

        // The tabs, and the page of the one shown in a pane that scrolls when it doesn't fit
        void DrawWindow()
        {
            auto& preferences = PreferencesConfiguration::Get();
            const auto game = Mod::GetGameInterface()->GetGame();
            const bool t6 = game == Types::Game::T6;

            struct Tab
            {
                int page;
                LookWidgets::TopTab tab;
            };
            std::vector<Tab> tabs = {{PageLook, {ICON_FA_PALETTE, "Look"}},
                                     {PageAnimation, {ICON_FA_WAND_MAGIC_SPARKLES, "Animation"}},
                                     {PagePicture, {ICON_FA_IMAGE, "Picture"}}};
            if (t6)
                tabs.push_back({PagePeople, {ICON_FA_USERS, "People"}});
            tabs.push_back({PageGeneral, {ICON_FA_GEAR, "General"}});
            // (a page that isn't there for this game: the first)
            if (std::ranges::none_of(tabs, [](const Tab& tab) { return tab.page == shownPage; }))
                shownPage = tabs.front().page;

            std::vector<LookWidgets::TopTab> row;
            std::size_t selected = 0;
            for (std::size_t i = 0; i < tabs.size(); ++i)
            {
                row.push_back(tabs[i].tab);
                if (tabs[i].page == shownPage)
                    selected = i;
            }
            const auto result = LookWidgets::DrawTopTabs(row, selected, UIManager::Get().GetIconFont(), {}, TABS_ID);
            if (result.clicked >= 0)
                shownPage = tabs[static_cast<std::size_t>(result.clicked)].page;

            const float fontSize = ImGui::GetFontSize();
            ImGui::Dummy(ImVec2(0.0f, std::floor(fontSize * 0.2f)));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(std::floor(fontSize * 0.2f), std::floor(fontSize * 0.3f)));
            // (each page keeps where it was scrolled to)
            if (ImGui::BeginChild(std::format("##preferencesPage{}", shownPage).c_str(), ImVec2(0.0f, 0.0f), false,
                                  ImGuiWindowFlags_AlwaysUseWindowPadding))
            {
                sectionBegun = false;
                switch (shownPage)
                {
                    case PageLook:
                        DrawLookPage(preferences);
                        break;
                    case PageAnimation:
                        DrawAnimationPage(preferences);
                        break;
                    case PagePicture:
                        DrawPicturePage(preferences, t6);
                        break;
                    case PagePeople:
                        DrawPeoplePage(preferences);
                        break;
                    default:
                        DrawGeneralPage(preferences, ReleaseRepository(game) != nullptr);
                        break;
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
        }
    }  // namespace

    void Preferences::ShowPage(int page)
    {
        shownPage = page;
        visible = true;
    }

    void Preferences::Render()
    {
        if (!visible)
            return;

        changed = false;

        // A window of a size that fits the screen, which its pages scroll in (not one that grows with them)
        const float fontSize = ImGui::GetFontSize();
        const auto display = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(std::min(fontSize * 38.0f, display.x * 0.92f),
                                        std::min(fontSize * 46.0f, display.y * 0.86f)),
                                 ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(fontSize * 26.0f, display.x), std::min(fontSize * 20.0f, display.y)),
                                            ImVec2(display.x, display.y));
        // the panels' color (the fields are a step off it), and solid enough that the timeline and the strip behind it
        // don't show through a glass look's see-through windows
        const auto& palette = Theme::Current();
        ImGui::PushStyleColor(ImGuiCol_WindowBg, Theme::Vec4(palette.surface, std::max(ImGui::GetStyleColorVec4(ImGuiCol_WindowBg).w, 0.97f)));
        if (ImGui::Begin("Preferences", &visible, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking))
        {
            DrawWindow();
        }
        ImGui::End();
        ImGui::PopStyleColor();

        // once an edit is done (a drag let go, a box ticked), rather than every second while the window is open
        if (changed)
            Configuration::Get().Write(true);
    }

    void Preferences::Release()
    {
    }
}  // namespace IWXMVM::UI
