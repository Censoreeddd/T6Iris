#include "StdInclude.hpp"
#include "LayoutMath.hpp"

namespace IWXMVM::UI::LayoutMath
{
    namespace
    {
        // One part of a total wanted at a size, the rest going to the other: each at least its least while the total
        // has room for both, else shared in the proportion of their least
        float Split(float wanted, float least, float otherLeast, float total)
        {
            if (total <= 0.0f)
                return 0.0f;
            if (least + otherLeast > total)
                return std::round(total * least / (least + otherLeast));
            return std::round(std::clamp(wanted, least, total - otherLeast));
        }

        float SplitPanel(float pixels, float width, float fontSize)
        {
            return Split(pixels, MIN_PANEL * fontSize, MIN_VIEW_WIDTH * fontSize, width);
        }

        float SplitTimeline(float pixels, float height, float fontSize)
        {
            return Split(pixels, MIN_TIMELINE * fontSize, MIN_VIEW_HEIGHT * fontSize, height);
        }
    }  // namespace

    Layout Fit(float width, float height, float fontSize, const Sizes& sizes, bool timeline, bool graph)
    {
        Layout layout;
        layout.panelWidth = SplitPanel(sizes.panel * fontSize, width, fontSize);
        layout.viewWidth = std::max(width - layout.panelWidth, 0.0f);
        if (timeline)
            layout.timelineHeight =
                SplitTimeline((graph ? sizes.timelineWithGraph : sizes.timeline) * fontSize, height, fontSize);
        layout.viewHeight = std::max(height - layout.timelineHeight, 0.0f);
        return layout;
    }

    namespace
    {
        // a box set in from its four sides; one too small for that is a line along its middle
        Box SetIn(Box box, float left, float top, float right, float bottom)
        {
            const auto fit = [](float& low, float& high, float lowIn, float highIn) {
                if (high - highIn < low + lowIn)
                    low = high = (low + high) * 0.5f;
                else
                {
                    low += lowIn;
                    high -= highIn;
                }
            };
            fit(box.left, box.right, left, right);
            fit(box.top, box.bottom, top, bottom);
            return box;
        }
    }  // namespace

    float Pixels(float ems, float fontSize)
    {
        return std::floor(std::max(ems, 0.0f) * fontSize);
    }

    float RailWidth(float fontSize)
    {
        return std::floor(fontSize * RAIL);
    }

    Room GetRoom(const Placement& placement, float width, float height, float fontSize)
    {
        const auto edge = Pixels(placement.edge, fontSize);
        const auto rail = placement.railTop ? 0.0f : RailWidth(fontSize) + Pixels(placement.inset, fontSize) * 2.0f;
        return {std::max(width - edge * 2.0f - rail, 0.0f), std::max(height - edge * 2.0f, 0.0f)};
    }

    Layout FitPicture(Layout layout, float aspect, float bar, float margin)
    {
        const auto pictureHeight = layout.viewHeight - margin * 2.0f - bar;
        if (aspect > 0.0f && layout.viewWidth > 0.0f && pictureHeight > 0.0f &&
            (layout.viewWidth - margin * 2.0f) / pictureHeight >= aspect)
        {
            const auto width = std::floor(pictureHeight * aspect) + margin * 2.0f;
            layout.panelWidth += layout.viewWidth - width;
            layout.viewWidth = width;
        }
        return layout;
    }

    Places Place(const Placement& placement, float width, float top, float height, float fontSize,
                 const Layout& layout)
    {
        const auto edge = Pixels(placement.edge, fontSize);
        const auto inset = Pixels(placement.inset, fontSize);
        // (no room for a rail whose tabs are along the panel's top)
        const auto railWidth = placement.railTop ? 0.0f : RailWidth(fontSize) + inset * 2.0f;
        const auto left = edge;
        const auto upper = top + edge;
        const auto lower = std::max(top + height - edge, upper);
        const auto viewBottom = std::min(upper + layout.viewHeight, lower);
        // (the panel and the rail as tall as the view, or as the window if the timeline is only under the view)
        const auto columnsBottom = placement.timelineBeside ? lower : viewBottom;

        Places places;
        // across the window: the rail if it is on the left, the panel and the view (the panel first if it is on the
        // left), and the rail if it is not
        auto x = left;
        const auto column = [&](float columnWidth, float bottom) {
            const Box box{x, upper, x + columnWidth, bottom};
            x += columnWidth;
            return box;
        };
        if (placement.railLeft)
            places.railArea = column(railWidth, columnsBottom);
        if (placement.panelLeft)
        {
            places.panelArea = column(layout.panelWidth, columnsBottom);
            places.viewArea = column(layout.viewWidth, viewBottom);
        }
        else
        {
            places.viewArea = column(layout.viewWidth, viewBottom);
            places.panelArea = column(layout.panelWidth, columnsBottom);
        }
        if (!placement.railLeft)
            places.railArea = column(railWidth, columnsBottom);
        // under the view, and under the panel and the rail too unless it is only under the view
        const auto timelineBottom = viewBottom + layout.timelineHeight;
        places.timelineArea = placement.timelineBeside
                                  ? Box{places.viewArea.left, viewBottom, places.viewArea.right, timelineBottom}
                                  : Box{left, viewBottom, std::max(width - edge, left), timelineBottom};

        // the cards
        places.view = SetIn(places.viewArea, inset, inset, inset, inset);
        places.rail = SetIn(places.railArea, inset, inset, inset, inset);
        places.timeline = SetIn(places.timelineArea, inset, inset, inset, inset);
        // (the panel's card is also set in by its margin, half of it on the side of the rail if that is next to it)
        const auto margin = Pixels(placement.panelMargin, fontSize);
        const auto railSide = std::floor(margin * 0.5f);
        const bool railBeside = !placement.railTop && placement.railLeft == placement.panelLeft;
        places.panel = SetIn(places.panelArea, inset + (railBeside && placement.railLeft ? railSide : margin),
                             inset + margin, inset + (railBeside && !placement.railLeft ? railSide : margin),
                             inset + margin);
        places.panel.bottom = std::max(places.panel.bottom, places.panel.top + 1.0f);
        return places;
    }

    Sizes SetPanel(Sizes sizes, float pixels, float width, float fontSize)
    {
        if (fontSize > 0.0f)
            sizes.panel = SplitPanel(pixels, width, fontSize) / fontSize;
        return sizes;
    }

    Sizes SetTimeline(Sizes sizes, float pixels, float height, float fontSize, bool graph)
    {
        if (fontSize > 0.0f)
            (graph ? sizes.timelineWithGraph : sizes.timeline) = SplitTimeline(pixels, height, fontSize) / fontSize;
        return sizes;
    }

    std::pair<float, float> PlaceReadout(const Rect& picture, float textWidth, float textHeight, float fontSize,
                                         bool right)
    {
        // (each in its half of the picture, so the two don't run together in a small one)
        const auto half = picture.width / 2.0f - textWidth - fontSize / 2.0f;
        const auto in = std::max(std::min(fontSize * READOUT_IN, half), 0.0f);
        const auto x = right ? picture.x + picture.width - in - textWidth : picture.x + in;
        const auto y = picture.y + picture.height - fontSize * READOUT_UP - textHeight;
        return {std::max(std::min(x, picture.x + picture.width - textWidth), picture.x),
                std::max(std::min(y, picture.y + picture.height - textHeight), picture.y)};
    }

    float GetFontSize(float windowWidth, float scale)
    {
        return std::max(std::floor(windowWidth / 106.0f * ValidScale(scale)), 8.0f);
    }

    float StepScale(float scale, int steps)
    {
        scale = ValidScale(scale);
        // the offered scale nearest to it, then steps from there
        const auto nearest =
            std::ranges::min_element(SCALES, {}, [&](float offered) { return std::abs(offered - scale); });
        const auto index =
            std::clamp(static_cast<int>(nearest - SCALES.begin()) + steps, 0, static_cast<int>(SCALES.size()) - 1);
        return SCALES[static_cast<std::size_t>(index)];
    }

    float ValidScale(float scale)
    {
        if (!std::isfinite(scale))
            return 1.0f;
        return std::clamp(scale, SCALES.front(), SCALES.back());
    }
}  // namespace IWXMVM::UI::LayoutMath
