#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// The numbers behind the scene list a built-in look puts over the view (UI/SceneList.hpp): which group an actor is
// listed in, the lines of the list (a header for each group, then its actors, none of a closed group's), how big the
// card is for the room the picture leaves it, which lines are in view as it scrolls, and where to scroll to show one.
// Free of ImGui and the game, so the tests run it.
namespace IWXMVM::UI::SceneListMath
{
    // the groups, in the order they are listed (as the Actors page lists them)
    enum class Group : std::uint8_t
    {
        Actors,
        Effects,
        Props,
        Lights,
        Particles,
    };
    inline constexpr std::size_t GROUPS = 5;

    // the group an actor is listed in, by what it is made of; each is in one only
    constexpr Group GroupOf(bool effect, bool light, bool particles, bool prop)
    {
        if (effect)
            return Group::Effects;
        if (light)
            return particles ? Group::Particles : Group::Lights;
        if (prop)
            return Group::Props;
        return Group::Actors;
    }

    constexpr std::string_view GetGroupName(Group group)
    {
        switch (group)
        {
            case Group::Actors:
                return "Actors";
            case Group::Effects:
                return "Effects";
            case Group::Props:
                return "Props";
            case Group::Lights:
                return "Lights";
            case Group::Particles:
                return "Particles";
        }
        return "";
    }

    // which groups are closed: their header is listed, their actors not
    using Closed = std::array<bool, GROUPS>;

    inline std::array<std::size_t, GROUPS> CountByGroup(std::span<const Group> groups)
    {
        std::array<std::size_t, GROUPS> counts{};
        for (const auto group : groups)
            ++counts[static_cast<std::size_t>(group)];
        return counts;
    }

    // One line of the list: a group's header, or an actor of it (by its place among the actors given)
    struct Line
    {
        bool header = false;
        Group group = Group::Actors;
        std::size_t item = 0;
    };

    // how many lines the list has, from how many actors each group has: a header for each group that has some, then
    // them, unless the group is closed
    inline std::size_t CountLines(const std::array<std::size_t, GROUPS>& counts, const Closed& closed)
    {
        std::size_t lines = 0;
        for (std::size_t group = 0; group < GROUPS; ++group)
            if (counts[group] > 0)
                lines += 1 + (closed[group] ? 0 : counts[group]);
        return lines;
    }

    inline std::size_t CountLines(std::span<const Group> groups, const Closed& closed)
    {
        return CountLines(CountByGroup(groups), closed);
    }

    // the lines themselves, group by group, the actors of each in the order given
    inline std::vector<Line> BuildLines(std::span<const Group> groups, const Closed& closed)
    {
        std::vector<Line> lines;
        lines.reserve(CountLines(groups, closed));
        for (std::size_t group = 0; group < GROUPS; ++group)
        {
            bool started = false;
            for (std::size_t item = 0; item < groups.size(); ++item)
            {
                if (static_cast<std::size_t>(groups[item]) != group)
                    continue;
                if (!started)
                {
                    lines.push_back({true, static_cast<Group>(group), 0});
                    started = true;
                }
                if (!closed[group])
                    lines.push_back({false, static_cast<Group>(group), item});
            }
        }
        return lines;
    }

    // sizes, in ems of the UI's font (whole pixels)
    inline float GetRowHeight(float fontSize)
    {
        return std::floor(fontSize * 1.7f);
    }
    inline float GetHeaderHeight(float fontSize)
    {
        return std::floor(fontSize * 2.3f);
    }
    inline float GetPadding(float fontSize)
    {
        return std::floor(fontSize * 0.5f);
    }

    inline constexpr float WIDTH_EMS = 17.0f;
    inline constexpr float MIN_WIDTH_EMS = 11.0f;
    // with no actors the card has room for the note that says so
    inline constexpr std::size_t EMPTY_LINES = 3;

    struct Card
    {
        bool shown = false;
        float width = 0.0f;
        float height = 0.0f;
    };

    // The card's size for the room it has (from its top left to the picture's right and bottom, less a margin): 17 ems
    // wide, or three fifths of the room if that is less, and as tall as its header and lines, or as the room is. It is
    // not shown where it would be narrower than 11 ems or hold less than two lines.
    inline Card FitCard(float fontSize, float roomWidth, float roomHeight, std::size_t lines)
    {
        Card card;
        const auto row = GetRowHeight(fontSize);
        const auto padding = GetPadding(fontSize);
        const auto needed = GetHeaderHeight(fontSize) + static_cast<float>(std::max(lines, EMPTY_LINES)) * row + padding;
        card.width = std::floor(std::min(fontSize * WIDTH_EMS, std::max(roomWidth, 0.0f) * 0.6f));
        card.height = std::floor(std::min(needed, std::max(roomHeight, 0.0f)));
        card.shown = card.width >= fontSize * MIN_WIDTH_EMS && card.height >= GetHeaderHeight(fontSize) + row * 2.0f + padding;
        return card;
    }

    // the lines to draw, first up to last (not included), for a list scrolled by scroll that shows height of it; one
    // more at each end, so a line half in view is drawn
    struct Range
    {
        std::size_t first = 0;
        std::size_t last = 0;
    };

    inline Range GetVisibleLines(std::size_t lines, float rowHeight, float scroll, float height)
    {
        if (lines == 0 || rowHeight <= 0.0f)
            return {};
        const auto first = std::max(0.0f, std::floor(scroll / rowHeight));
        const auto last = std::ceil((std::max(scroll, 0.0f) + std::max(height, 0.0f)) / rowHeight);
        return {std::min(static_cast<std::size_t>(first), lines), std::min(static_cast<std::size_t>(last) + 1, lines)};
    }

    // where to scroll a list to show the line at index: as it is when the line is in view, else the least that brings
    // it in; the list is as tall as its lines
    inline float ScrollToShow(std::size_t index, std::size_t lines, float rowHeight, float scroll, float height)
    {
        const auto content = static_cast<float>(lines) * rowHeight;
        const auto most = std::max(0.0f, content - height);
        const auto top = static_cast<float>(index) * rowHeight;
        auto target = scroll;
        if (top < scroll)
            target = top;
        else if (top + rowHeight > scroll + height)
            target = top + rowHeight - height;
        return std::clamp(target, 0.0f, most);
    }

    // the place of the line an actor is on, among the lines, if it has one (a closed group hides it)
    inline std::optional<std::size_t> FindLine(std::span<const Line> lines, std::size_t item)
    {
        for (std::size_t line = 0; line < lines.size(); ++line)
            if (!lines[line].header && lines[line].item == item)
                return line;
        return std::nullopt;
    }
}  // namespace IWXMVM::UI::SceneListMath
