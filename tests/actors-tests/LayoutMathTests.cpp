#include "StdInclude.hpp"
#include "Test.hpp"

#include "UI/LayoutMath.hpp"

using namespace IWXMVM::UI;

namespace
{
    // a 1600x900 window under a menu bar of 19 px, its font 15 px
    constexpr float WIDTH = 1600.0f;
    constexpr float HEIGHT = 900.0f - 19.0f;
    constexpr float FONT = 15.0f;
}  // namespace

TEST("the default layout gives the panel 26 ems and the timeline 14, the view the rest")
{
    const auto layout = LayoutMath::Fit(WIDTH, HEIGHT, FONT, {}, true, false);
    CHECK_NEAR(layout.panelWidth, 390.0f, 0.0f);
    CHECK_NEAR(layout.viewWidth, 1210.0f, 0.0f);
    CHECK_NEAR(layout.timelineHeight, 210.0f, 0.0f);
    CHECK_NEAR(layout.viewHeight, 671.0f, 0.0f);
    // the parts fill the window
    CHECK_NEAR(layout.viewWidth + layout.panelWidth, WIDTH, 0.0f);
    CHECK_NEAR(layout.viewHeight + layout.timelineHeight, HEIGHT, 0.0f);
}

TEST("outside demos there is no timeline and the view and panel are as tall as the window")
{
    const auto layout = LayoutMath::Fit(WIDTH, HEIGHT, FONT, {}, false, false);
    CHECK_NEAR(layout.timelineHeight, 0.0f, 0.0f);
    CHECK_NEAR(layout.viewHeight, HEIGHT, 0.0f);
    CHECK_NEAR(layout.panelWidth, 390.0f, 0.0f);
}

TEST("the panel is held at 24 ems at least, and leaves the view 20")
{
    // dragged narrower than 360 px
    auto sizes = LayoutMath::SetPanel({}, 200.0f, WIDTH, FONT);
    CHECK_NEAR(sizes.panel, LayoutMath::MIN_PANEL, 1e-4f);
    CHECK_NEAR(LayoutMath::Fit(WIDTH, HEIGHT, FONT, sizes, true, false).panelWidth, 360.0f, 0.0f);
    // and wider than the view allows
    sizes = LayoutMath::SetPanel({}, 1500.0f, WIDTH, FONT);
    const auto layout = LayoutMath::Fit(WIDTH, HEIGHT, FONT, sizes, true, false);
    CHECK_NEAR(layout.viewWidth, 300.0f, 0.0f);
    CHECK_NEAR(layout.panelWidth, 1300.0f, 0.0f);
    // a size in between is kept, to the pixel
    sizes = LayoutMath::SetPanel({}, 512.0f, WIDTH, FONT);
    CHECK_NEAR(LayoutMath::Fit(WIDTH, HEIGHT, FONT, sizes, true, false).panelWidth, 512.0f, 0.0f);
}

TEST("a size kept in the file beyond the limits is held when it is laid out")
{
    LayoutMath::Sizes sizes;
    sizes.panel = 2.0f;
    sizes.timeline = 500.0f;
    const auto layout = LayoutMath::Fit(WIDTH, HEIGHT, FONT, sizes, true, false);
    CHECK_NEAR(layout.panelWidth, 360.0f, 0.0f);
    CHECK_NEAR(layout.viewHeight, 150.0f, 0.0f);
    CHECK_NEAR(layout.timelineHeight, HEIGHT - 150.0f, 0.0f);
}

TEST("the timeline has its own height with the graph open, each kept as it was set")
{
    auto sizes = LayoutMath::SetTimeline({}, 300.0f, HEIGHT, FONT, false);
    sizes = LayoutMath::SetTimeline(sizes, 450.0f, HEIGHT, FONT, true);
    CHECK_NEAR(LayoutMath::Fit(WIDTH, HEIGHT, FONT, sizes, true, false).timelineHeight, 300.0f, 0.0f);
    CHECK_NEAR(LayoutMath::Fit(WIDTH, HEIGHT, FONT, sizes, true, true).timelineHeight, 450.0f, 0.0f);
    // the graph's default is taller than the timeline's
    const auto defaults = LayoutMath::Fit(WIDTH, HEIGHT, FONT, {}, true, true);
    CHECK_NEAR(defaults.timelineHeight, 375.0f, 0.0f);
    // and dragging the timeline down to nothing leaves it 8 ems
    sizes = LayoutMath::SetTimeline({}, 10.0f, HEIGHT, FONT, false);
    CHECK_NEAR(sizes.timeline, LayoutMath::MIN_TIMELINE, 1e-4f);
}

TEST("ems keep what the panel shows at another font size")
{
    const auto sizes = LayoutMath::SetPanel({}, 450.0f, WIDTH, FONT);
    // 30 ems: 540 px at 18 px a font
    CHECK_NEAR(LayoutMath::Fit(1920.0f, 1080.0f - 22.0f, 18.0f, sizes, true, false).panelWidth, 540.0f, 0.0f);
}

TEST("a window too small for every part's least splits it in their proportion")
{
    // 24 + 20 ems wanted across, 30 ems there
    const auto layout = LayoutMath::Fit(450.0f, 200.0f, FONT, {}, true, false);
    CHECK_NEAR(layout.panelWidth, std::round(450.0f * 24.0f / 44.0f), 0.0f);
    CHECK_NEAR(layout.viewWidth + layout.panelWidth, 450.0f, 0.0f);
    CHECK_NEAR(layout.timelineHeight, std::round(200.0f * 8.0f / 18.0f), 0.0f);
    CHECK_NEAR(layout.viewHeight + layout.timelineHeight, 200.0f, 0.0f);
    // and nothing for no window
    CHECK(LayoutMath::Fit(0.0f, 0.0f, FONT, {}, true, false) == LayoutMath::Layout{});
}

TEST("the font is a 106th of the window's width at a scale of 1, as it always was")
{
    CHECK_NEAR(LayoutMath::GetFontSize(1600.0f, 1.0f), 15.0f, 0.0f);
    CHECK_NEAR(LayoutMath::GetFontSize(1920.0f, 1.0f), 18.0f, 0.0f);
    CHECK_NEAR(LayoutMath::GetFontSize(1600.0f, 1.25f), 18.0f, 0.0f);
    CHECK_NEAR(LayoutMath::GetFontSize(1600.0f, 2.0f), 30.0f, 0.0f);
    CHECK_NEAR(LayoutMath::GetFontSize(1600.0f, 0.75f), 11.0f, 0.0f);
    // never under 8 px
    CHECK_NEAR(LayoutMath::GetFontSize(320.0f, 0.75f), 8.0f, 0.0f);
}

TEST("UI scales step through the ones offered and stop at the ends")
{
    CHECK_NEAR(LayoutMath::StepScale(1.0f, 1), 1.1f, 1e-6f);
    CHECK_NEAR(LayoutMath::StepScale(1.0f, -1), 0.85f, 1e-6f);
    CHECK_NEAR(LayoutMath::StepScale(1.0f, 3), 1.5f, 1e-6f);
    CHECK_NEAR(LayoutMath::StepScale(2.0f, 1), 2.0f, 1e-6f);
    CHECK_NEAR(LayoutMath::StepScale(0.75f, -1), 0.75f, 1e-6f);
    // from one that isn't offered, from the nearest
    CHECK_NEAR(LayoutMath::StepScale(1.3f, 1), 1.5f, 1e-6f);
    // read from a file
    CHECK_NEAR(LayoutMath::ValidScale(5.0f), 2.0f, 1e-6f);
    CHECK_NEAR(LayoutMath::ValidScale(0.1f), 0.75f, 1e-6f);
    CHECK_NEAR(LayoutMath::ValidScale(std::nanf("")), 1.0f, 1e-6f);
    CHECK_NEAR(LayoutMath::ValidScale(1.3f), 1.3f, 1e-6f);
}

TEST("a readout sits 5 ems in and 4 up from a bottom corner of the picture, not of the window around it")
{
    // the picture of the Editing layout at 75%: 96 px of black on its left, where the tilt readout used to go
    const LayoutMath::Rect picture{96.0f, 64.0f, 1056.0f, 594.0f};
    const auto [leftX, leftY] = LayoutMath::PlaceReadout(picture, 18.0f, 11.0f, 11.0f, false);
    CHECK_NEAR(leftX, 96.0f + 55.0f, 0.0f);
    CHECK_NEAR(leftY, 64.0f + 594.0f - 44.0f - 11.0f, 0.0f);
    const auto [rightX, rightY] = LayoutMath::PlaceReadout(picture, 24.0f, 11.0f, 11.0f, true);
    CHECK_NEAR(rightX, 96.0f + 1056.0f - 55.0f - 24.0f, 0.0f);
    CHECK_NEAR(rightY, leftY, 0.0f);
}

TEST("a readout stays inside the picture at every UI scale, however small the picture")
{
    for (const auto windowWidth : {1280.0f, 1600.0f, 1920.0f, 2560.0f, 3840.0f})
    {
        for (const auto scale : LayoutMath::SCALES)
        {
            const auto font = LayoutMath::GetFontSize(windowWidth, scale);
            const auto text = font * 2.5f;
            for (const auto width : {2000.0f, 1056.0f, 397.0f, 120.0f, 40.0f, 10.0f})
            {
                const LayoutMath::Rect picture{211.0f, 122.0f, width, width * 9.0f / 16.0f};
                for (const bool right : {false, true})
                {
                    const auto [x, y] = LayoutMath::PlaceReadout(picture, text, font, font, right);
                    CHECK(x >= picture.x && y >= picture.y);
                    // (a picture smaller than the text has it from its top left)
                    if (text <= picture.width)
                        CHECK(x + text <= picture.x + picture.width);
                    if (font <= picture.height)
                        CHECK(y + font <= picture.y + picture.height);
                }
            }
        }
    }
}

TEST("two readouts don't run together in a small picture, and sit where they did in a large one")
{
    // the 200% picture of a timeline dragged tall: 13 ems wide
    const LayoutMath::Rect small{211.0f, 122.0f, 397.0f, 223.0f};
    const auto tilt = LayoutMath::PlaceReadout(small, 49.0f, 30.0f, 30.0f, false);
    const auto fov = LayoutMath::PlaceReadout(small, 67.0f, 30.0f, 30.0f, true);
    CHECK(tilt.first + 49.0f < fov.first);
    CHECK(tilt.first + 49.0f <= small.x + small.width / 2.0f);
    CHECK(fov.first >= small.x + small.width / 2.0f);
    // the 200% picture of the default layout: 5 ems in
    const LayoutMath::Rect large{92.0f, 122.0f, 635.0f, 357.0f};
    CHECK_NEAR(LayoutMath::PlaceReadout(large, 49.0f, 30.0f, 30.0f, false).first, 92.0f + 150.0f, 0.0f);
}

namespace
{
    using LayoutMath::Box;

    // (a function, since a macro takes the commas of a Box{...} for more arguments)
    bool Same(const Box& a, const Box& b)
    {
        return a == b;
    }

    float AreaOf(const Box& box)
    {
        return box.Width() * box.Height();
    }

    // how much of two boxes lies in both
    float Shared(const Box& a, const Box& b)
    {
        const auto width = std::min(a.right, b.right) - std::max(a.left, b.left);
        const auto height = std::min(a.bottom, b.bottom) - std::max(a.top, b.top);
        return width > 0.0f && height > 0.0f ? width * height : 0.0f;
    }

    bool Inside(const Box& inner, const Box& outer)
    {
        return inner.left >= outer.left && inner.top >= outer.top && inner.right <= outer.right &&
               inner.bottom <= outer.bottom;
    }

    // every placement the layout can be given: the rail and the panel on either side, the timeline wide or beside, the
    // tabs as a rail or along the panel's top
    std::vector<LayoutMath::Placement> AllPlacements()
    {
        std::vector<LayoutMath::Placement> placements;
        for (const bool railLeft : {false, true})
            for (const bool panelLeft : {false, true})
                for (const bool beside : {false, true})
                    for (const bool railTop : {false, true})
                        for (const auto [edge, inset, margin] :
                             {std::array{0.0f, 0.0f, 0.45f}, std::array{0.0f, 0.0f, 0.0f},
                              std::array{0.3f, 0.3f, 0.0f}, std::array{0.5f, 0.2f, 0.0f}})
                            placements.push_back({railLeft, panelLeft, beside, edge, inset, margin, railTop});
        return placements;
    }
}  // namespace

TEST("Classic's placement puts the parts where the layout always put them")
{
    constexpr float top = 19.0f;
    for (const auto [width, windowHeight, font] :
         {std::array{1600.0f, 900.0f, 15.0f}, std::array{1280.0f, 720.0f, 12.0f}, std::array{1920.0f, 1080.0f, 18.0f},
          std::array{2560.0f, 1440.0f, 24.0f}, std::array{800.0f, 600.0f, 8.0f}})
    {
        const auto height = windowHeight - top;
        for (const bool timeline : {false, true})
            for (const bool graph : {false, true})
                for (const auto& sizes : {LayoutMath::Sizes{}, LayoutMath::Sizes{32.0f, 22.0f, 30.0f},
                                          LayoutMath::Sizes{24.0f, 8.0f, 25.0f}, LayoutMath::Sizes{60.0f, 40.0f, 40.0f}})
                {
                    // the layout as it was made: the width less the rail, the height less the menu bar
                    const auto railWidth = std::floor(font * 3.0f);
                    const auto room = LayoutMath::GetRoom({}, width, height, font);
                    CHECK_NEAR(room.width, width - railWidth, 0.0f);
                    CHECK_NEAR(room.height, height, 0.0f);
                    const auto layout = LayoutMath::Fit(room.width, room.height, font, sizes, timeline, graph);
                    const auto places = LayoutMath::Place({}, width, top, height, font, layout);

                    const auto gap = std::floor(font * 0.45f);
                    CHECK(Same(places.view, Box{0.0f, top, layout.viewWidth, top + layout.viewHeight}));
                    CHECK(Same(places.viewArea, places.view));
                    CHECK(Same(places.panelArea, Box{layout.viewWidth, top, width - railWidth, top + layout.viewHeight}));
                    CHECK(Same(places.rail, Box{width - railWidth, top, width, top + layout.viewHeight}));
                    CHECK(Same(places.railArea, places.rail));
                    CHECK(Same(places.panel,
                               Box{places.panelArea.left + gap, places.panelArea.top + gap,
                                   places.panelArea.right - std::floor(gap * 0.5f),
                                   std::max(places.panelArea.bottom - gap, places.panelArea.top + gap + 1.0f)}));
                    CHECK(Same(places.timeline,
                               Box{0.0f, places.view.bottom, width, places.view.bottom + layout.timelineHeight}));
                    CHECK(places.timelineArea == places.timeline);
                }
    }
}

TEST("the picture fits as it did when the card is the view's whole place")
{
    // what Layout::Update did: a view too wide gives its excess to the panel, a taller one keeps its height
    for (const float aspect : {0.0f, 1.0f, 4.0f / 3.0f, 16.0f / 9.0f, 21.0f / 9.0f})
        for (const float viewWidth : {120.0f, 640.0f, 1210.0f})
            for (const float viewHeight : {200.0f, 500.0f, 671.0f})
            {
                const LayoutMath::Layout layout{viewWidth, viewHeight, 390.0f, 210.0f};
                const auto bar = 40.0f;
                auto expected = layout;
                const auto pictureHeight = layout.viewHeight - bar;
                if (aspect > 0 && layout.viewWidth > 0 && pictureHeight > 0 &&
                    layout.viewWidth / pictureHeight >= aspect)
                {
                    const auto width = std::floor(pictureHeight * aspect);
                    expected.panelWidth += layout.viewWidth - width;
                    expected.viewWidth = width;
                }
                CHECK(LayoutMath::FitPicture(layout, aspect, bar, 0.0f) == expected);
            }
}

TEST("with cards, the picture fills the view's card to the pixel, and the panel gets what is over")
{
    const LayoutMath::Layout layout{1210.0f, 671.0f, 390.0f, 210.0f};
    const auto margin = 5.0f, bar = 40.0f;
    const auto fitted = LayoutMath::FitPicture(layout, 16.0f / 9.0f, bar, margin);
    // the picture is 16:9 in the card, under the bar
    const auto cardWidth = fitted.viewWidth - margin * 2.0f;
    const auto pictureHeight = fitted.viewHeight - margin * 2.0f - bar;
    CHECK(std::abs(cardWidth / pictureHeight - 16.0f / 9.0f) < 0.01f);
    CHECK_NEAR(fitted.viewWidth + fitted.panelWidth, layout.viewWidth + layout.panelWidth, 0.0f);
    CHECK_NEAR(fitted.viewHeight, layout.viewHeight, 0.0f);
    // a view too tall for the picture's shape keeps all it has
    const LayoutMath::Layout narrow{500.0f, 900.0f, 390.0f, 210.0f};
    CHECK(LayoutMath::FitPicture(narrow, 16.0f / 9.0f, bar, margin) == narrow);
    // one with no room for a picture is left alone
    const LayoutMath::Layout flat{500.0f, 30.0f, 390.0f, 210.0f};
    CHECK(LayoutMath::FitPicture(flat, 16.0f / 9.0f, bar, margin) == flat);
}

TEST("the places fill the window less its edge, and don't overlap, whichever side the parts are on")
{
    constexpr float top = 19.0f;
    for (const auto& placement : AllPlacements())
        for (const bool timeline : {false, true})
        {
            const auto font = 15.0f;
            const auto height = 900.0f - top;
            const auto room = LayoutMath::GetRoom(placement, 1600.0f, height, font);
            const auto layout = LayoutMath::Fit(room.width, room.height, font, {}, timeline, false);
            const auto places = LayoutMath::Place(placement, 1600.0f, top, height, font, layout);

            const auto edge = std::floor(placement.edge * font);
            const Box window{edge, top + edge, 1600.0f - edge, 900.0f - edge};
            const std::array areas = {places.viewArea, places.panelArea, places.railArea, places.timelineArea};
            float total = 0.0f;
            for (std::size_t i = 0; i < areas.size(); ++i)
            {
                CHECK(Inside(areas[i], window));
                total += AreaOf(areas[i]);
                for (std::size_t j = i + 1; j < areas.size(); ++j)
                    CHECK_NEAR(Shared(areas[i], areas[j]), 0.0f, 0.0f);
            }
            CHECK_NEAR(total, AreaOf(window), 0.0f);

            // each card inside its place
            CHECK(Inside(places.view, places.viewArea));
            CHECK(Inside(places.panel, places.panelArea));
            CHECK(Inside(places.rail, places.railArea));
            CHECK(Inside(places.timeline, places.timelineArea));
        }
}

TEST("the rail, panel and timeline sit on the sides the placement says")
{
    constexpr float top = 19.0f;
    const auto font = 15.0f;
    const auto height = 900.0f - top;
    for (const auto& placement : AllPlacements())
    {
        const auto room = LayoutMath::GetRoom(placement, 1600.0f, height, font);
        const auto layout = LayoutMath::Fit(room.width, room.height, font, {}, true, false);
        const auto places = LayoutMath::Place(placement, 1600.0f, top, height, font, layout);
        const auto edge = std::floor(placement.edge * font);

        // the rail is at the window's edge, on its side
        if (placement.railLeft)
            CHECK_NEAR(places.railArea.left, edge, 0.0f);
        else
            CHECK_NEAR(places.railArea.right, 1600.0f - edge, 0.0f);
        // the panel and the view are side by side, each way round, and next to the rail as the placement has it
        if (placement.panelLeft)
            CHECK_NEAR(places.panelArea.right, places.viewArea.left, 0.0f);
        else
            CHECK_NEAR(places.viewArea.right, places.panelArea.left, 0.0f);
        // the timeline is under the view; as wide as the window, or only as wide as the view
        CHECK_NEAR(places.timelineArea.top, places.viewArea.bottom, 0.0f);
        if (placement.timelineBeside)
        {
            CHECK_NEAR(places.timelineArea.left, places.viewArea.left, 0.0f);
            CHECK_NEAR(places.timelineArea.right, places.viewArea.right, 0.0f);
            // and the panel and the rail go down beside it, to the window's foot
            CHECK_NEAR(places.panelArea.bottom, places.timelineArea.bottom, 0.0f);
            CHECK_NEAR(places.railArea.bottom, places.timelineArea.bottom, 0.0f);
        }
        else
        {
            CHECK_NEAR(places.timelineArea.left, edge, 0.0f);
            CHECK_NEAR(places.timelineArea.right, 1600.0f - edge, 0.0f);
            CHECK_NEAR(places.panelArea.bottom, places.viewArea.bottom, 0.0f);
            CHECK_NEAR(places.railArea.bottom, places.viewArea.bottom, 0.0f);
        }
        // the panel keeps the width the splitter gave it, the view its own
        CHECK_NEAR(places.panelArea.Width(), layout.panelWidth, 0.0f);
        CHECK_NEAR(places.viewArea.Width(), layout.viewWidth, 0.0f);
    }
}

TEST("cards have twice the inset between them, and the margin from the window's edge is edge plus inset")
{
    LayoutMath::Placement placement;
    placement.edge = 0.3f;
    placement.inset = 0.3f;
    placement.panelMargin = 0.0f;
    placement.railLeft = true;
    const auto font = 20.0f;
    const auto top = 20.0f;
    const auto room = LayoutMath::GetRoom(placement, 1600.0f, 880.0f, font);
    const auto layout = LayoutMath::Fit(room.width, room.height, font, {}, true, false);
    const auto places = LayoutMath::Place(placement, 1600.0f, top, 880.0f, font, layout);
    // 0.3 ems of 20 px is 6 px: 12 between two cards, 12 from the window's edge
    CHECK_NEAR(places.rail.left, 12.0f, 0.0f);
    CHECK_NEAR(places.view.left - places.rail.right, 12.0f, 0.0f);
    CHECK_NEAR(places.panel.left - places.view.right, 12.0f, 0.0f);
    CHECK_NEAR(places.timeline.top - places.view.bottom, 12.0f, 0.0f);
    CHECK_NEAR(places.panel.right, 1600.0f - 12.0f, 0.0f);
    CHECK_NEAR(places.view.top, top + 12.0f, 0.0f);
    CHECK_NEAR(places.timeline.bottom, top + 880.0f - 12.0f, 0.0f);
    // the rail's card keeps its 3 ems
    CHECK_NEAR(places.rail.Width(), 60.0f, 0.0f);
}

TEST("tabs along the panel's top leave the rail no room, and the panel and the view all of it")
{
    constexpr float top = 19.0f;
    const auto font = 15.0f;
    const auto height = 900.0f - top;
    for (const bool panelLeft : {false, true})
        for (const auto [edge, inset] : {std::array{0.0f, 0.0f}, std::array{0.3f, 0.3f}})
        {
            LayoutMath::Placement placement;
            placement.railTop = true;
            placement.panelLeft = panelLeft;
            placement.edge = edge;
            placement.inset = inset;
            const auto fixed = std::floor(edge * font);
            const auto room = LayoutMath::GetRoom(placement, 1600.0f, height, font);
            // (no column taken from the width)
            CHECK_NEAR(room.width, 1600.0f - fixed * 2.0f, 0.0f);
            const auto layout = LayoutMath::Fit(room.width, room.height, font, {}, true, false);
            const auto places = LayoutMath::Place(placement, 1600.0f, top, height, font, layout);
            CHECK_NEAR(places.railArea.Width(), 0.0f, 0.0f);
            CHECK_NEAR(places.rail.Width(), 0.0f, 0.0f);
            CHECK_NEAR(places.panelArea.Width() + places.viewArea.Width(), 1600.0f - fixed * 2.0f, 0.0f);
            // the panel's margin is the same on both its sides (no rail beside it)
            const auto margin = std::floor(placement.panelMargin * font);
            CHECK_NEAR(places.panel.left - places.panelArea.left, std::floor(inset * font) + margin, 0.0f);
            CHECK_NEAR(places.panelArea.right - places.panel.right, std::floor(inset * font) + margin, 0.0f);
        }
}

TEST("no placement gives a part a negative size, in a tiny window or none")
{
    for (const auto& placement : AllPlacements())
        for (const float size : {0.0f, 1.0f, 40.0f, 150.0f, 300.0f})
            for (const bool timeline : {false, true})
            {
                const auto room = LayoutMath::GetRoom(placement, size, size, 15.0f);
                CHECK(room.width >= 0.0f && room.height >= 0.0f);
                const auto layout = LayoutMath::Fit(room.width, room.height, 15.0f, {}, timeline, true);
                const auto places = LayoutMath::Place(placement, size, 19.0f, size, 15.0f, layout);
                for (const auto& box : {places.view, places.panel, places.rail, places.timeline, places.viewArea,
                                        places.panelArea, places.railArea, places.timelineArea})
                {
                    CHECK(box.Width() >= 0.0f);
                    CHECK(box.Height() >= 0.0f);
                    CHECK(std::isfinite(box.left) && std::isfinite(box.top) && std::isfinite(box.right) &&
                          std::isfinite(box.bottom));
                }
            }
}
