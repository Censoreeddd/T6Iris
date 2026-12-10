#include "StdInclude.hpp"
#include "Test.hpp"

#include "UI/SceneListMath.hpp"

using namespace IWXMVM::UI::SceneListMath;

// The numbers behind the scene list a look draws over the view (UI/SceneListMath.hpp)

TEST("an actor is listed in the one group its parts say, as the Actors page groups them")
{
    CHECK(GroupOf(false, false, false, false) == Group::Actors);
    CHECK(GroupOf(true, false, false, false) == Group::Effects);
    CHECK(GroupOf(false, true, false, false) == Group::Lights);
    CHECK(GroupOf(false, true, true, false) == Group::Particles);
    CHECK(GroupOf(false, false, false, true) == Group::Props);
    // (an actor made of more than one is in one only: an effect before a light before a prop)
    CHECK(GroupOf(true, true, true, true) == Group::Effects);
    CHECK(GroupOf(false, true, false, true) == Group::Lights);
    // (particles are a light's, so a flag without a light says nothing)
    CHECK(GroupOf(false, false, true, false) == Group::Actors);
}

TEST("each group has a name, and they are listed in the order of the Actors page")
{
    CHECK(GetGroupName(Group::Actors) == "Actors");
    CHECK(GetGroupName(Group::Effects) == "Effects");
    CHECK(GetGroupName(Group::Props) == "Props");
    CHECK(GetGroupName(Group::Lights) == "Lights");
    CHECK(GetGroupName(Group::Particles) == "Particles");
    CHECK(static_cast<int>(Group::Actors) < static_cast<int>(Group::Effects));
    CHECK(static_cast<int>(Group::Effects) < static_cast<int>(Group::Props));
    CHECK(static_cast<int>(Group::Props) < static_cast<int>(Group::Lights));
    CHECK(static_cast<int>(Group::Lights) < static_cast<int>(Group::Particles));
    CHECK(GROUPS == 5);
}

TEST("the list has a header for each group that has actors, then those in the order they were given")
{
    const std::vector<Group> groups = {Group::Props, Group::Actors, Group::Lights, Group::Actors, Group::Effects};
    const auto lines = BuildLines(groups, Closed{});
    CHECK(lines.size() == 9);
    // Actors: 1 and 3
    CHECK(lines[0].header && lines[0].group == Group::Actors);
    CHECK(!lines[1].header && lines[1].item == 1);
    CHECK(!lines[2].header && lines[2].item == 3);
    // Effects: 4
    CHECK(lines[3].header && lines[3].group == Group::Effects);
    CHECK(!lines[4].header && lines[4].item == 4);
    // Props: 0
    CHECK(lines[5].header && lines[5].group == Group::Props);
    CHECK(!lines[6].header && lines[6].item == 0);
    // Lights: 2 (no Particles header, as it has none)
    CHECK(lines[7].header && lines[7].group == Group::Lights);
    CHECK(!lines[8].header && lines[8].item == 2);
}

TEST("a closed group lists its header and none of its actors")
{
    const std::vector<Group> groups = {Group::Actors, Group::Actors, Group::Effects, Group::Effects, Group::Effects};
    Closed closed{};
    closed[static_cast<std::size_t>(Group::Effects)] = true;
    const auto lines = BuildLines(groups, closed);
    CHECK(lines.size() == 4);
    CHECK(lines[0].header && lines[0].group == Group::Actors);
    CHECK(!lines[1].header && lines[1].item == 0);
    CHECK(!lines[2].header && lines[2].item == 1);
    CHECK(lines[3].header && lines[3].group == Group::Effects);
}

TEST("the lines counted are the lines built, for every way of closing the groups")
{
    const std::vector<Group> groups = {Group::Particles, Group::Actors, Group::Effects, Group::Props, Group::Actors,
                                       Group::Lights,    Group::Props,  Group::Props};
    for (int mask = 0; mask < (1 << GROUPS); ++mask)
    {
        Closed closed{};
        for (std::size_t group = 0; group < GROUPS; ++group)
            closed[group] = (mask >> group) & 1;
        CHECK(CountLines(groups, closed) == BuildLines(groups, closed).size());
        CHECK(CountLines(CountByGroup(groups), closed) == CountLines(groups, closed));
    }
    // (none: no lines at all)
    CHECK(CountLines(std::span<const Group>{}, Closed{}) == 0);
    CHECK(BuildLines(std::span<const Group>{}, Closed{}).empty());
}

TEST("every actor is on a line unless its group is closed")
{
    const std::vector<Group> groups = {Group::Effects, Group::Actors, Group::Effects, Group::Lights};
    Closed closed{};
    auto lines = BuildLines(groups, closed);
    for (std::size_t item = 0; item < groups.size(); ++item)
    {
        const auto line = FindLine(lines, item);
        CHECK(line.has_value());
        CHECK(!lines[*line].header);
        CHECK(lines[*line].item == item);
    }
    closed[static_cast<std::size_t>(Group::Effects)] = true;
    lines = BuildLines(groups, closed);
    CHECK(!FindLine(lines, 0).has_value());
    CHECK(FindLine(lines, 1).has_value());
    CHECK(!FindLine(lines, 2).has_value());
    CHECK(FindLine(lines, 3).has_value());
}

TEST("the card is 17 ems wide and as tall as its lines, less where the room is less")
{
    const float font = 12.0f;
    const auto row = GetRowHeight(font);
    const auto header = GetHeaderHeight(font);
    const auto padding = GetPadding(font);
    // plenty of room
    auto card = FitCard(font, 800.0f, 600.0f, 10);
    CHECK(card.shown);
    CHECK_NEAR(card.width, std::floor(font * 17.0f), 0.01f);
    CHECK_NEAR(card.height, header + 10.0f * row + padding, 0.01f);
    // less room than lines: as tall as the room
    card = FitCard(font, 800.0f, 150.0f, 40);
    CHECK(card.shown);
    CHECK_NEAR(card.height, 150.0f, 0.01f);
    // a narrow picture: three fifths of what it leaves
    card = FitCard(font, 300.0f, 600.0f, 10);
    CHECK(card.shown);
    CHECK_NEAR(card.width, 180.0f, 0.01f);
}

TEST("with no actors the card is tall enough for the note, and it is not shown without room for it")
{
    const float font = 12.0f;
    const auto empty = FitCard(font, 800.0f, 600.0f, 0);
    const auto three = FitCard(font, 800.0f, 600.0f, EMPTY_LINES);
    CHECK(empty.shown);
    CHECK_NEAR(empty.height, three.height, 0.01f);
    // (too narrow, or too short for its header and two lines)
    CHECK(!FitCard(font, 150.0f, 600.0f, 5).shown);
    CHECK(!FitCard(font, 800.0f, GetHeaderHeight(font) + GetRowHeight(font), 5).shown);
    CHECK(!FitCard(font, -50.0f, -50.0f, 5).shown);
    // (just enough is shown)
    CHECK(FitCard(font, 800.0f, GetHeaderHeight(font) + GetRowHeight(font) * 2.0f + GetPadding(font), 5).shown);
}

TEST("the card's sizes follow the font, in whole pixels")
{
    for (float font : {8.0f, 11.5f, 13.0f, 17.0f, 24.0f})
    {
        const auto card = FitCard(font, 2000.0f, 2000.0f, 7);
        CHECK(card.width == std::floor(card.width));
        CHECK(card.height == std::floor(card.height));
        CHECK(GetRowHeight(font) == std::floor(GetRowHeight(font)));
        CHECK(GetHeaderHeight(font) > GetRowHeight(font));
        CHECK(GetPadding(font) > 0.0f);
    }
}

TEST("the lines in view are those the scroll and the height show, and one more at each end")
{
    // 100 lines of 20, 100 high: lines 0 to 4 fit, the one after is half in view as it scrolls
    auto range = GetVisibleLines(100, 20.0f, 0.0f, 100.0f);
    CHECK(range.first == 0);
    CHECK(range.last == 6);
    range = GetVisibleLines(100, 20.0f, 205.0f, 100.0f);
    CHECK(range.first == 10);
    CHECK(range.last == 17);
    // the end of the list
    range = GetVisibleLines(12, 20.0f, 180.0f, 100.0f);
    CHECK(range.first == 9);
    CHECK(range.last == 12);
    // nothing to draw, or nothing sensible to draw by
    range = GetVisibleLines(0, 20.0f, 0.0f, 100.0f);
    CHECK(range.first == 0 && range.last == 0);
    range = GetVisibleLines(10, 0.0f, 0.0f, 100.0f);
    CHECK(range.first == 0 && range.last == 0);
    // (a scroll past the end, as a list that shrank leaves for a frame, draws the lines it has)
    range = GetVisibleLines(5, 20.0f, 1000.0f, 100.0f);
    CHECK(range.first <= range.last);
    CHECK(range.last <= 5);
    // (a negative scroll is none)
    range = GetVisibleLines(100, 20.0f, -50.0f, 100.0f);
    CHECK(range.first == 0);
}

TEST("scrolling to a line moves the list the least that shows it, and never past its ends")
{
    // 50 lines of 20 (1000 high) in a window 100 high
    // in view already: where it is
    CHECK_NEAR(ScrollToShow(7, 50, 20.0f, 100.0f, 100.0f), 100.0f, 1e-4f);
    // above the window: its top at the window's
    CHECK_NEAR(ScrollToShow(2, 50, 20.0f, 100.0f, 100.0f), 40.0f, 1e-4f);
    // below it: its bottom at the window's
    CHECK_NEAR(ScrollToShow(20, 50, 20.0f, 100.0f, 100.0f), 320.0f, 1e-4f);
    // the first and the last
    CHECK_NEAR(ScrollToShow(0, 50, 20.0f, 500.0f, 100.0f), 0.0f, 1e-4f);
    CHECK_NEAR(ScrollToShow(49, 50, 20.0f, 0.0f, 100.0f), 900.0f, 1e-4f);
    // a list that fits does not scroll
    CHECK_NEAR(ScrollToShow(3, 4, 20.0f, 30.0f, 100.0f), 0.0f, 1e-4f);
}
