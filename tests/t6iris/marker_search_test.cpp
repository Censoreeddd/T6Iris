#include "UI/MarkerSearch.hpp"

#include <cassert>
#include <limits>

using namespace IWXMVM::UI::MarkerSearch;

int main()
{
    std::vector<Marker> markers{
        {1, 0, "CUT open"}, {2, 25, "Footstep"}, {3, 25, "Cut to A"}, {4, 80, "ReCUT"},
        {5, 100, "Cut, \"B\"\nline"}, {6, 150, "Cut Montréal"}, {7, UINT32_MAX, "Far cut"}};

    const auto all = Find(markers, "", 25, 150);
    assert(all.rows.size() == 7 && all.previous == &markers[0] && all.next == &markers[3]);
    const auto cut = Find(markers, "cuT", 99, 100);
    assert(cut.rows.size() == 6 && cut.previous == &markers[3] && cut.next == &markers[4]);
    const auto last = Find(markers, "cut", 100, 100);
    assert(last.previous == &markers[3] && !last.next);
    const auto first = Find(markers, "", 0, 0);
    assert(!first.previous && !first.next);
    assert(Find(markers, "to", 0, 150).next == &markers[2]);
    const auto empty = Find(markers, "missing", 20, 100);
    assert(empty.rows.empty() && !empty.previous && !empty.next);
    assert(ToCsv(empty) == "timeline_ms,name\r\n");

    const auto escaped = Find(markers, "B\"", 0, UINT32_MAX);
    assert(ToCsv(escaped) == "timeline_ms,name\r\n100,\"Cut, \"\"B\"\"\nline\"\r\n");
    assert(Find(markers, "Montréal", 0, 150).next == &markers[5]);
    assert(Find(markers, "far", UINT32_MAX, UINT32_MAX).next == nullptr);

    markers[1].name = "Reload";
    assert(Find(markers, "step", 0, 150).rows.empty());
    assert(Find(markers, "load", 0, 150).next == &markers[1]);
    assert(Find({}, "", 0, 0).rows.empty());
}
