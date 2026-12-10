#include "StdInclude.hpp"
#include "SceneList.hpp"

#include "IconsFontAwesome6.h"
#include "UI/LookWidgets.hpp"
#include "UI/Theme.hpp"

#include <imgui_internal.h>

namespace IWXMVM::UI::SceneList
{
    namespace
    {
        namespace Math = SceneListMath;
        namespace Look = LookWidgets;

        // the groups the user has closed, which stay so while the editor is open
        Math::Closed closed{};
        // the actor selected when last drawn, so one selected elsewhere (clicked in the view) is brought into view
        std::optional<std::uint32_t> seenSelected;
        bool scrollToSelected = false;

        // the numbers the rows' and buttons' motion is kept by (UI/LookWidgets.hpp): an actor's row and its eye are
        // its id above these, a group's header its place among the groups
        constexpr std::uint32_t ROW_MOTION = 0x70000000;
        constexpr std::uint32_t EYE_MOTION = 0x71000000;
        constexpr std::uint32_t GROUP_MOTION = 0x72000000;
        constexpr std::uint32_t CLOSE_MOTION = 0x73000000;

        std::array<std::size_t, Math::GROUPS> CountGroups(std::span<const Item> items)
        {
            std::array<std::size_t, Math::GROUPS> counts{};
            for (const auto& item : items)
                ++counts[static_cast<std::size_t>(item.group)];
            return counts;
        }

        const char* GetGroupIcon(Math::Group group)
        {
            switch (group)
            {
                case Math::Group::Actors:
                    return ICON_FA_PERSON;
                case Math::Group::Effects:
                    return ICON_FA_WAND_MAGIC_SPARKLES;
                case Math::Group::Props:
                    return ICON_FA_CUBE;
                case Math::Group::Lights:
                    return ICON_FA_LIGHTBULB;
                case Math::Group::Particles:
                    return ICON_FA_FIRE;
            }
            return "";
        }

        // a color with its alpha scaled
        ImU32 Fade(ImU32 color, float alpha)
        {
            const auto faded = std::clamp(static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) * alpha, 0.0f, 255.0f);
            return (color & ~IM_COL32_A_MASK) | (static_cast<ImU32>(faded + 0.5f) << IM_COL32_A_SHIFT);
        }

        // text of a color in a box, with an ellipsis in place of what doesn't fit
        void PutText(ImDrawList* draw, ImVec2 min, ImVec2 max, const char* text, ImU32 color)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::RenderTextEllipsis(draw, min, max, max.x, max.x, text, nullptr, nullptr);
            ImGui::PopStyleColor();
        }

        // the card's top: the list's icon and name, how many are in it, the close button, and a line under them
        void DrawHeader(ImDrawList* draw, ImVec2 min, ImVec2 max, std::size_t count, ImFont* icons, Result& result)
        {
            const auto fontSize = ImGui::GetFontSize();
            const auto height = Math::GetHeaderHeight(fontSize);
            const auto pad = Math::GetPadding(fontSize);
            const auto& palette = Theme::Current();
            const auto text = Theme::U32(palette.text), muted = Theme::U32(palette.muted);

            const auto left = min.x + pad + std::floor(fontSize * 0.6f);
            const auto iconWidth = std::floor(fontSize * 1.4f);
            Look::DrawIcon(draw, icons, ImVec2(left, min.y), ImVec2(left + iconWidth, min.y + height), ICON_FA_LIST,
                           muted, 0.78f);
            const auto line = ImGui::GetTextLineHeight();
            const auto textY = std::floor(min.y + (height - line) * 0.5f);
            const auto titleX = left + iconWidth + std::floor(fontSize * 0.3f);
            draw->AddText(ImVec2(titleX, textY), text, "Scene");
            if (count > 0)
                draw->AddText(ImVec2(titleX + ImGui::CalcTextSize("Scene").x + std::floor(fontSize * 0.6f), textY),
                              muted, std::to_string(count).c_str());

            // (a square the close button's icon lights in)
            const auto side = std::floor(height * 0.7f);
            const ImVec2 buttonMin(max.x - pad - side, min.y + std::floor((height - side) * 0.5f));
            const ImVec2 buttonMax(buttonMin.x + side, buttonMin.y + side);
            ImGui::SetCursorScreenPos(buttonMin);
            if (ImGui::InvisibleButton("##sceneClose", ImVec2(side, side)))
                result = {Result::Act::Close, 0, result.hovered};
            const bool hovered = ImGui::IsItemHovered(), pressed = ImGui::IsItemActive();
            if (hovered)
                ImGui::SetTooltip("Close the scene list (View > Scene list opens it again)");
            Look::DrawIconButton(draw, icons, CLOSE_MOTION, buttonMin, buttonMax, ICON_FA_XMARK, hovered, pressed, muted,
                                 text);

            Look::DrawDivider(draw, ImVec2(min.x + pad, min.y + height), ImVec2(max.x - pad, min.y + height));
        }

        // a group's line: whether it is open, its icon and name, how many it has
        void DrawGroupLine(ImDrawList* draw, ImVec2 min, ImVec2 max, Math::Group group, std::size_t count, ImFont* icons)
        {
            const auto fontSize = ImGui::GetFontSize();
            const auto index = static_cast<std::size_t>(group);
            const auto row = max.y - min.y;
            ImGui::PushID(static_cast<int>(index));
            ImGui::SetCursorScreenPos(min);
            const bool clicked = ImGui::InvisibleButton("##group", ImVec2(max.x - min.x, row));
            const bool hovered = ImGui::IsItemHovered(), pressed = ImGui::IsItemActive();
            if (clicked)
                closed[index] = !closed[index];
            ImGui::SetItemTooltip("%s", closed[index] ? "Open the group" : "Close the group");
            ImGui::PopID();

            const auto colors = Look::DrawRow(draw, GROUP_MOTION + static_cast<std::uint32_t>(index), min, max, hovered,
                                              pressed, false);
            const auto inner = std::floor(fontSize * 0.6f);
            const auto chevron = std::floor(fontSize * 1.0f), iconWidth = std::floor(fontSize * 1.4f);
            auto x = min.x + inner;
            Look::DrawIcon(draw, icons, ImVec2(x, min.y), ImVec2(x + chevron, max.y),
                           closed[index] ? ICON_FA_CHEVRON_RIGHT : ICON_FA_CHEVRON_DOWN, colors.icon, 0.6f);
            x += chevron;
            Look::DrawIcon(draw, icons, ImVec2(x, min.y), ImVec2(x + iconWidth, max.y), GetGroupIcon(group),
                           colors.icon, 0.78f);
            x += iconWidth + std::floor(fontSize * 0.3f);
            const auto line = ImGui::GetTextLineHeight();
            const auto textY = std::floor(min.y + (row - line) * 0.5f);
            draw->AddText(ImVec2(x, textY), colors.icon, std::string(Math::GetGroupName(group)).c_str());
            const auto number = std::to_string(count);
            draw->AddText(ImVec2(max.x - inner - ImGui::CalcTextSize(number.c_str()).x, textY), colors.muted,
                          number.c_str());
        }

        // an actor's line: its icon and name, an eye that hides it; a click selects it, a double-click goes to it, a
        // right-click has its menu
        void DrawItemLine(ImDrawList* draw, ImVec2 min, ImVec2 max, const Item& item, bool selected, ImFont* icons,
                          Result& result)
        {
            const auto fontSize = ImGui::GetFontSize();
            const auto row = max.y - min.y;
            const auto eyeWidth = row;
            ImGui::PushID(static_cast<int>(item.id));

            const auto inner = std::floor(fontSize * 0.6f);
            const bool hasIcon = item.icon[0] != '\0';
            const auto iconWidth = std::floor(fontSize * 1.4f);
            const auto textX = min.x + inner + (hasIcon ? iconWidth + std::floor(fontSize * 0.3f) : 0.0f);
            const auto textRight = max.x - eyeWidth;

            ImGui::SetCursorScreenPos(min);
            const bool clicked = ImGui::InvisibleButton("##row", ImVec2(max.x - min.x - eyeWidth, row));
            const bool rowHovered = ImGui::IsItemHovered(), pressed = ImGui::IsItemActive();
            if (rowHovered && ImGui::CalcTextSize(item.name.c_str()).x > textRight - textX)
                ImGui::SetItemTooltip("%s", item.name.c_str());
            if (rowHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                result = {Result::Act::GoTo, item.id, result.hovered};
            else if (clicked)
                result = {Result::Act::Select, item.id, result.hovered};

            // (the menu of what can be done to it, as the Actors page has it, less renaming)
            if (ImGui::BeginPopupContextItem("##menu"))
            {
                const auto ask = [&](Result::Act act) { result = {act, item.id, result.hovered}; };
                if (ImGui::MenuItem(ICON_FA_LOCATION_CROSSHAIRS " Go to it"))
                    ask(Result::Act::GoTo);
                if (ImGui::MenuItem(ICON_FA_CLONE " Duplicate"))
                    ask(Result::Act::Duplicate);
                if (ImGui::MenuItem(ICON_FA_TRASH " Delete"))
                    ask(Result::Act::Delete);
                ImGui::Separator();
                if (ImGui::MenuItem(item.hidden ? ICON_FA_EYE " Show" : ICON_FA_EYE_SLASH " Hide"))
                    ask(Result::Act::ToggleHidden);
                ImGui::EndPopup();
            }
            const bool menuOpen = ImGui::IsPopupOpen("##menu");

            ImGui::SetCursorScreenPos(ImVec2(max.x - eyeWidth, min.y));
            if (ImGui::InvisibleButton("##eye", ImVec2(eyeWidth, row)))
                result = {Result::Act::ToggleHidden, item.id, result.hovered};
            const bool eyeHovered = ImGui::IsItemHovered(), eyePressed = ImGui::IsItemActive();
            ImGui::SetItemTooltip("%s", item.hidden ? "Show it" : "Hide it");
            ImGui::PopID();

            // (the row is under the mouse over its eye too, and while its menu is open)
            const bool hovered = rowHovered || eyeHovered || menuOpen;
            if (hovered)
                result.hovered = item.id;

            const auto colors = Look::DrawRow(draw, ROW_MOTION + item.id, min, max, hovered, pressed, selected,
                                              item.hidden ? 0.5f : 1.0f);
            if (hasIcon)
                Look::DrawIcon(draw, icons, ImVec2(min.x + inner, min.y), ImVec2(min.x + inner + iconWidth, max.y),
                               item.icon, item.tint != 0 ? Fade(item.tint, item.hidden ? 0.5f : 1.0f) : colors.icon,
                               0.78f);
            const auto line = ImGui::GetTextLineHeight();
            PutText(draw, ImVec2(textX, std::floor(min.y + (row - line) * 0.5f)), ImVec2(textRight, max.y),
                    item.name.c_str(), colors.text);

            // (the eye sits quiet until the row is looked at; shut, it stays in view)
            const auto side = std::floor(row * 0.78f);
            const ImVec2 eyeMin(max.x - eyeWidth + std::floor((eyeWidth - side) * 0.5f),
                                min.y + std::floor((row - side) * 0.5f));
            const bool quiet = !item.hidden && !hovered && !selected;
            Look::DrawIconButton(draw, icons, EYE_MOTION + item.id, eyeMin, ImVec2(eyeMin.x + side, eyeMin.y + side),
                                 item.hidden ? ICON_FA_EYE_SLASH : ICON_FA_EYE, eyeHovered, eyePressed,
                                 quiet ? Fade(colors.muted, 0.55f) : colors.muted,
                                 Fade(colors.text, item.hidden ? 2.0f : 1.0f));
        }
    }  // namespace

    SceneListMath::Card Fit(float fontSize, ImVec2 room, std::span<const Item> items)
    {
        return Math::FitCard(fontSize, room.x, room.y, Math::CountLines(CountGroups(items), closed));
    }

    Result Draw(ImVec2 min, ImVec2 max, std::span<const Item> items, std::optional<std::uint32_t> selected,
                ImFont* icons)
    {
        Result result;
        if (selected != seenSelected)
        {
            seenSelected = selected;
            scrollToSelected = selected.has_value();
        }

        const auto fontSize = ImGui::GetFontSize();
        const auto row = Math::GetRowHeight(fontSize);
        const auto headerHeight = Math::GetHeaderHeight(fontSize);
        const auto pad = Math::GetPadding(fontSize);

        // (a card of its own, with no background: its pane is under it, drawn with the picture)
        ImGui::SetCursorScreenPos(min);
        constexpr ImGuiWindowFlags cardFlags = ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                                               ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings |
                                               ImGuiWindowFlags_NoNav;
        if (ImGui::BeginChild("##sceneCard", ImVec2(max.x - min.x, max.y - min.y), false, cardFlags))
        {
            auto* cardDraw = ImGui::GetWindowDrawList();
            DrawHeader(cardDraw, min, max, items.size(), icons, result);

            // the rows, in a child that scrolls
            const ImVec2 listMin(min.x + pad, min.y + headerHeight), listMax(max.x - pad, max.y - pad);
            ImGui::SetCursorScreenPos(listMin);
            ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, std::floor(fontSize * 0.5f));
            const bool listOpen = ImGui::BeginChild("##sceneRows", ImVec2(listMax.x - listMin.x, listMax.y - listMin.y),
                                                    false,
                                                    ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                                                        ImGuiWindowFlags_NoNav);
            ImGui::PopStyleVar();
            if (listOpen)
            {
                auto* draw = ImGui::GetWindowDrawList();
                const auto width = ImGui::GetContentRegionAvail().x;
                const auto height = listMax.y - listMin.y;
                if (items.empty())
                {
                    // the note that says what to do
                    ImGui::SetCursorPos(ImVec2(std::floor(fontSize * 0.6f), std::floor(fontSize * 0.3f)));
                    ImGui::PushStyleColor(ImGuiCol_Text, Theme::U32(Theme::Current().muted));
                    ImGui::PushTextWrapPos(width - std::floor(fontSize * 0.6f));
                    ImGui::TextUnformatted("Nothing in the scene yet. Right-click the ground to add an actor, an effect, "
                                           "a prop or a light.");
                    ImGui::PopTextWrapPos();
                    ImGui::PopStyleColor();
                }
                else
                {
                    std::vector<Math::Group> groups;
                    groups.reserve(items.size());
                    for (const auto& item : items)
                        groups.push_back(item.group);
                    const auto counts = Math::CountByGroup(groups);
                    const auto lines = Math::BuildLines(groups, closed);

                    // (the content is as tall as its lines; the ones in view are drawn)
                    ImGui::SetCursorPos(ImVec2(0.0f, 0.0f));
                    ImGui::Dummy(ImVec2(width, row * static_cast<float>(lines.size())));
                    if (scrollToSelected && selected)
                    {
                        scrollToSelected = false;
                        for (std::size_t item = 0; item < items.size(); ++item)
                            if (items[item].id == *selected)
                            {
                                if (const auto line = Math::FindLine(lines, item))
                                    ImGui::SetScrollY(Math::ScrollToShow(*line, lines.size(), row, ImGui::GetScrollY(),
                                                                         height));
                                break;
                            }
                    }
                    const auto range = Math::GetVisibleLines(lines.size(), row, ImGui::GetScrollY(), height);
                    for (auto index = range.first; index < range.last; ++index)
                    {
                        const auto& line = lines[index];
                        ImGui::SetCursorPos(ImVec2(0.0f, row * static_cast<float>(index)));
                        const auto lineMin = ImGui::GetCursorScreenPos();
                        const ImVec2 lineMax(lineMin.x + width, lineMin.y + row);
                        if (line.header)
                            DrawGroupLine(draw, lineMin, lineMax, line.group, counts[static_cast<std::size_t>(line.group)],
                                          icons);
                        else
                        {
                            const auto& item = items[line.item];
                            DrawItemLine(draw, lineMin, lineMax, item, selected && *selected == item.id, icons, result);
                        }
                    }
                }
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();
        return result;
    }
}  // namespace IWXMVM::UI::SceneList
