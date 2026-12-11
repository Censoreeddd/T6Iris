#include "StdInclude.hpp"
#include "OverlayStyle.hpp"

#include "Graphics/ViewLines.hpp"

#include "imgui_internal.h"

namespace IWXMVM::GFX::OverlayStyle
{
    using namespace OverlayMath;

    namespace
    {
        constexpr glm::vec3 BLACK{0.0f};
        constexpr glm::vec3 WHITE{1.0f};

        ImU32 ToU32(glm::vec4 color)
        {
            const auto channel = [](float value) {
                return static_cast<ImU32>(std::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
            };
            return IM_COL32(channel(color.r), channel(color.g), channel(color.b), channel(color.a));
        }

        ImVec2 ToIm(glm::vec2 point)
        {
            return ImVec2(point.x, point.y);
        }

        // a mesh into the draw list
        void Emit(ImDrawList* draw, const StrokeMesh& mesh)
        {
            if (mesh.indices.empty() || mesh.vertices.empty())
                return;
            const auto uv = draw->_Data->TexUvWhitePixel;
            draw->PrimReserve(static_cast<int>(mesh.indices.size()), static_cast<int>(mesh.vertices.size()));
            const auto base = draw->_VtxCurrentIdx;
            for (const auto& vertex : mesh.vertices)
                draw->PrimWriteVtx(ToIm(vertex.at), uv, ToU32(vertex.color));
            for (const auto index : mesh.indices)
                draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + index));
        }

        void StrokePoints(ImDrawList* draw, std::span<const StrokePoint> points, bool closed = false,
                          bool roundCaps = true)
        {
            StrokeOptions options;
            options.closed = closed;
            options.roundCaps = roundCaps;
            Emit(draw, BuildStroke(points, options));
        }

        // every run of a projected line stroked, its width and color from how far along the line each point is
        template <typename WidthAt, typename ColorAt>
        void StrokeRuns(ImDrawList* draw, std::span<const LineRun> runs, WidthAt widthAt, ColorAt colorAt)
        {
            std::vector<StrokePoint> points;
            for (const auto& run : runs)
            {
                points.clear();
                for (const auto& point : run.points)
                    points.push_back({point.at, widthAt(point.t), colorAt(point.t)});
                StrokePoints(draw, points, run.closed);
            }
        }

        std::vector<glm::vec2> ScreenPoints(const LineRun& run)
        {
            std::vector<glm::vec2> points;
            points.reserve(run.points.size());
            for (const auto& point : run.points)
                points.push_back(point.at);
            return points;
        }

        // the three axes, the lit ones last (over the others)
        std::array<int, 3> LitLast(const HandleState& state)
        {
            std::array<int, 3> order{0, 1, 2};
            std::ranges::stable_sort(order, [&](int a, int b) { return state.lit[a] < state.lit[b]; });
            return order;
        }

        // a point on a shape, at a place along it as ProjectLine gives it
        glm::vec3 PointAt(const std::vector<glm::vec3>& shape, float t)
        {
            const auto last = shape.size() - 1;
            const auto index = std::min(static_cast<std::size_t>(std::max(t, 0.0f)), last - 1);
            const auto along = std::clamp(t - static_cast<float>(index), 0.0f, 1.0f);
            return glm::mix(shape[index], shape[index + 1], along);
        }
    }  // namespace

    glm::vec3 AxisColor(int axis)
    {
        constexpr std::array<glm::vec3, 3> COLORS{glm::vec3(0.95f, 0.29f, 0.36f), glm::vec3(0.46f, 0.82f, 0.25f),
                                                  glm::vec3(0.26f, 0.56f, 1.0f)};
        return COLORS[static_cast<std::size_t>(std::clamp(axis, 0, 2))];
    }

    void DrawLine(const Paint& paint, std::span<const glm::vec3> line, glm::vec3 color, float width, float alpha)
    {
        if (!paint.draw)
            return;
        const auto runs = ProjectLine(paint.map, line);
        const auto strength = paint.strength * alpha;
        StrokeRuns(
            paint.draw, runs, [&](float) { return width + ViewLines::EDGE_PIXELS; },
            [&](float) { return glm::vec4(BLACK, strength * ViewLines::EDGE_ALPHA); });
        StrokeRuns(
            paint.draw, runs, [&](float) { return width; }, [&](float) { return glm::vec4(color, strength); });
    }

    void DrawMoveHandles(const Paint& paint, const Shapes& shapes, const HandleState& state)
    {
        if (!paint.draw)
            return;
        auto* draw = paint.draw;
        std::optional<glm::vec2> hub;
        for (const auto& shape : shapes)
            if (!hub && !shape.empty())
                hub = Project(paint.map, shape.front());

        for (const auto i : LitLast(state))
        {
            const auto& shape = shapes[static_cast<std::size_t>(i)];
            if (shape.size() < 2)
                continue;
            const auto from = Project(paint.map, shape.front()), to = Project(paint.map, shape.back());
            if (!from || !to)
                continue;

            const float lit = state.lit[static_cast<std::size_t>(i)];
            const bool receded = state.held >= 0 && state.held != i;
            const float length = glm::distance(*from, *to);
            const float strength = paint.strength * ArrowStrength(length) * (receded ? 0.45f : 1.0f);
            const auto base = AxisColor(i);
            const auto color = Lighter(base, 0.3f * lit);
            const float shaft = paint.width + 1.2f + 0.8f * lit;
            const float grow = 1.0f + 0.12f * lit;
            const float extra = paint.width - 2.0f;
            const auto arrow = MakeArrow(*from, *to, (13.5f + 1.5f * extra) * grow, (6.0f + 0.8f * extra) * grow);

            // the glow of one that is lit, round the shaft and the head
            if (lit > 0.01f)
            {
                const auto glow = glm::vec4(base, 0.22f * lit * strength);
                const StrokePoint line[] = {{*from, shaft + 9.0f, glow}, {arrow.shaftEnd, shaft + 9.0f, glow}};
                StrokePoints(draw, line);
                draw->AddCircleFilled(ToIm(arrow.tip), 10.0f * grow, ToU32(glm::vec4(base, 0.14f * lit * strength)), 28);
            }
            // the shaft, darker where it leaves the middle
            if (arrow.hasShaft)
            {
                const auto edge = glm::vec4(BLACK, 0.5f * strength);
                const StrokePoint outline[] = {{*from, shaft + 2.4f, edge}, {arrow.shaftEnd, shaft + 2.4f, edge}};
                StrokePoints(draw, outline);
                const StrokePoint core[] = {{*from, shaft, glm::vec4(Darker(color, 0.3f), strength)},
                                            {arrow.shaftEnd, shaft, glm::vec4(color, strength)}};
                StrokePoints(draw, core);
            }
            // the head: a dark edge, then two tones, the side to the light the lighter, so it reads as a cone
            const auto edge = glm::vec4(BLACK, 0.5f * strength);
            const StrokePoint outline[] = {{arrow.tip, 3.2f, edge}, {arrow.left, 3.2f, edge}, {arrow.right, 3.2f, edge}};
            StrokePoints(draw, outline, true);
            const auto middle = (arrow.left + arrow.right) * 0.5f;
            const bool leftLighter = arrow.left.x + arrow.left.y < arrow.right.x + arrow.right.y;
            const auto light = ToU32(glm::vec4(Lighter(color, 0.2f), strength));
            const auto dark = ToU32(glm::vec4(Darker(color, 0.22f), strength));
            draw->AddTriangleFilled(ToIm(arrow.tip), ToIm(arrow.left), ToIm(middle), leftLighter ? light : dark);
            draw->AddTriangleFilled(ToIm(arrow.tip), ToIm(middle), ToIm(arrow.right), leftLighter ? dark : light);
        }

        if (hub)
        {
            draw->AddCircleFilled(ToIm(*hub), 5.2f, ToU32(glm::vec4(BLACK, 0.5f * paint.strength)), 20);
            draw->AddCircleFilled(ToIm(*hub), 3.5f, ToU32(glm::vec4(WHITE, 0.95f * paint.strength)), 20);
        }
    }

    void DrawTurnHandles(const Paint& paint, const Shapes& shapes, glm::vec3 center, const HandleState& state)
    {
        if (!paint.draw)
            return;
        for (const auto i : LitLast(state))
        {
            const auto& shape = shapes[static_cast<std::size_t>(i)];
            if (shape.size() < 3)
                continue;
            const auto runs = ProjectLine(paint.map, shape);
            if (runs.empty())
                continue;

            const float lit = state.lit[static_cast<std::size_t>(i)];
            const bool receded = state.held >= 0 && state.held != i;
            const auto radius = glm::distance(shape.front(), center);
            const auto base = AxisColor(i);
            const auto color = Lighter(base, 0.3f * lit);
            const float width = paint.width + 1.0f + 1.4f * lit;
            // (the ring's own axis, a quarter of the way round from its start; how faint its far side is by how it is seen)
            const auto quarter = (shape.size() - 1) / 4;
            const auto normal = glm::cross(shape[0] - center, shape[quarter] - center);
            const auto behind = RingBehind(normal, paint.eye - center, 0.28f);
            const auto facingAt = [&](float t) { return RingFacing(PointAt(shape, t), center, paint.eye, radius); };
            // the far side faint, the near side thicker, and all of it back when another is held
            const auto strengthAt = [&](float t) {
                return paint.strength * FacingStrength(facingAt(t), behind) * (receded ? 0.5f : 1.0f);
            };
            const auto widthAt = [&](float t) { return width * (0.82f + 0.26f * (facingAt(t) + 1.0f) * 0.5f); };

            if (lit > 0.01f)
                StrokeRuns(
                    paint.draw, runs, [&](float t) { return widthAt(t) + 9.0f; },
                    [&](float t) { return glm::vec4(base, 0.2f * lit * strengthAt(t)); });
            StrokeRuns(
                paint.draw, runs, [&](float t) { return widthAt(t) + 2.4f; },
                [&](float t) { return glm::vec4(BLACK, 0.45f * strengthAt(t)); });
            StrokeRuns(
                paint.draw, runs, [&](float t) { return widthAt(t); },
                [&](float t) { return glm::vec4(color, strengthAt(t)); });
        }
    }

    void DrawMoveGuide(const Paint& paint, glm::vec3 axis, glm::vec3 grabbedAt, glm::vec3 center, glm::vec3 color,
                       float reach)
    {
        if (!paint.draw)
            return;
        // the line it moves along, in dashes, both ways
        const std::array<glm::vec3, 2> ends{grabbedAt - axis * reach, grabbedAt + axis * reach};
        for (const auto& run : ProjectLine(paint.map, ends))
            for (const auto& dash : Dashes(ScreenPoints(run), 8.0f, 6.0f))
            {
                std::vector<StrokePoint> points;
                for (const auto& point : dash)
                    points.push_back({point, 1.7f, glm::vec4(color, 0.6f * paint.strength)});
                StrokePoints(paint.draw, points);
            }
        // how far it has been moved from where it was
        if (glm::distance(grabbedAt, center) > 0.01f)
        {
            const std::array<glm::vec3, 2> moved{grabbedAt, center};
            DrawLine(paint, moved, color, paint.width + 1.0f, 0.9f);
        }
        if (const auto start = Project(paint.map, grabbedAt))
        {
            paint.draw->AddCircle(ToIm(*start), 6.5f, ToU32(glm::vec4(BLACK, 0.5f * paint.strength)), 24, 3.6f);
            paint.draw->AddCircle(ToIm(*start), 6.5f, ToU32(glm::vec4(WHITE, 0.9f * paint.strength)), 24, 1.6f);
        }
    }

    void DrawTurnWedge(const Paint& paint, glm::vec3 center, glm::vec3 axis, glm::vec3 from, float degrees, float radius,
                       glm::vec3 color)
    {
        if (!paint.draw || std::abs(degrees) < 0.25f)
            return;
        const int steps = std::clamp(static_cast<int>(std::abs(degrees) / 5.0f) + 2, 4, 144);
        const auto arc = ArcPoints(center, axis, from, degrees, radius, steps);
        if (arc.size() < 2)
            return;

        // the wedge: clear at the middle and stronger at the rim, one fan so there are no seams
        const auto middle = Project(paint.map, center);
        StrokeMesh fan;
        bool inView = middle.has_value();
        if (inView)
        {
            fan.vertices.push_back({*middle, glm::vec4(color, 0.04f * paint.strength)});
            for (const auto& point : arc)
            {
                const auto at = Project(paint.map, point);
                if (!at)
                {
                    inView = false;
                    break;
                }
                fan.vertices.push_back({*at, glm::vec4(color, 0.30f * paint.strength)});
            }
        }
        if (inView)
        {
            for (std::uint32_t k = 1; k + 1 < fan.vertices.size(); ++k)
                for (const auto index : {0u, k, k + 1})
                    fan.indices.push_back(index);
            Emit(paint.draw, fan);
        }
        // where it was taken hold of, where it is now, and the rim between
        const std::array<glm::vec3, 2> start{center, arc.front()}, now{center, arc.back()};
        DrawLine(paint, start, WHITE, std::max(paint.width - 0.5f, 1.0f), 0.55f);
        DrawLine(paint, now, color, paint.width + 0.5f, 0.95f);
        DrawLine(paint, arc, color, paint.width + 1.5f, 0.95f);
    }

    void DrawReadout(const Paint& paint, ImVec2 at, const std::string& text, glm::vec3 accent)
    {
        if (!paint.draw)
            return;
        const auto size = ImGui::CalcTextSize(text.c_str());
        const float pad = std::floor(ImGui::GetFontSize() * 0.45f), bar = 4.0f;
        const auto width = size.x + pad * 2.0f + bar, height = size.y + pad;
        // inside the picture
        const auto left = paint.map.origin.x, top = paint.map.origin.y;
        const auto right = paint.map.origin.x + paint.map.size.x, bottom = paint.map.origin.y + paint.map.size.y;
        at.x = std::clamp(at.x, left + 2.0f, std::max(left + 2.0f, right - width - 2.0f));
        at.y = std::clamp(at.y, top + 2.0f, std::max(top + 2.0f, bottom - height - 2.0f));
        const ImVec2 max(at.x + width, at.y + height);
        const auto rounding = std::floor(height * 0.3f);
        paint.draw->AddRectFilled(at, max, IM_COL32(14, 14, 18, 222), rounding);
        paint.draw->AddRectFilled(ImVec2(at.x + 3.0f, at.y + 4.0f), ImVec2(at.x + 3.0f + bar - 1.0f, max.y - 4.0f),
                                  ToU32(glm::vec4(accent, 1.0f)), 2.0f);
        paint.draw->AddRect(at, max, ToU32(glm::vec4(accent, 0.45f)), rounding, 0, 1.0f);
        paint.draw->AddText(ImVec2(at.x + pad + bar, at.y + pad * 0.5f), IM_COL32(245, 245, 248, 255), text.c_str());
    }

    void DrawPath(const Paint& paint, std::span<const glm::vec3> line, const PathLook& look)
    {
        if (!paint.draw)
            return;
        const auto runs = ProjectLine(paint.map, line);
        const auto strength = paint.strength * look.alpha;
        if (look.glow > 0.0f)
            StrokeRuns(
                paint.draw, runs, [&](float) { return look.width + 9.0f; },
                [&](float) { return glm::vec4(look.color, 0.15f * look.glow * strength); });
        StrokeRuns(
            paint.draw, runs, [&](float) { return look.width + ViewLines::EDGE_PIXELS + 0.5f; },
            [&](float) { return glm::vec4(BLACK, ViewLines::EDGE_ALPHA * strength); });
        StrokeRuns(
            paint.draw, runs, [&](float) { return look.width; },
            [&](float) { return glm::vec4(look.color, strength); });
        if (!look.arrows)
            return;

        // arrows along it, pointing the way it goes, each a chevron with a dark edge (not on a point of the path)
        constexpr float SPACING = 84.0f;
        constexpr float CLEAR_PIXELS = 17.0f;
        std::vector<glm::vec2> clear;
        for (const auto& place : look.keepClear)
            if (const auto at = Project(paint.map, place))
                clear.push_back(*at);
        const auto light = glm::vec4(Lighter(look.color, 0.6f), strength);
        const auto edge = glm::vec4(BLACK, 0.5f * strength);
        for (const auto& run : runs)
        {
            for (const auto& mark : MarksAlong(ScreenPoints(run), SPACING, look.flow, 20.0f))
            {
                if (std::ranges::any_of(clear, [&](glm::vec2 at) { return glm::distance(at, mark.at) < CLEAR_PIXELS; }))
                    continue;
                const glm::vec2 across(-mark.direction.y, mark.direction.x);
                const auto tip = mark.at + mark.direction * 4.5f;
                const auto back = mark.at - mark.direction * 3.0f;
                const auto first = back + across * 4.8f, second = back - across * 4.8f;
                const StrokePoint outline[] = {{first, 4.8f, edge}, {tip, 4.8f, edge}, {second, 4.8f, edge}};
                const StrokePoint chevron[] = {{first, 2.3f, light}, {tip, 2.3f, light}, {second, 2.3f, light}};
                StrokePoints(paint.draw, outline);
                StrokePoints(paint.draw, chevron);
            }
        }
    }

    void DrawPathPoint(const Paint& paint, glm::vec3 world, const PointLook& look)
    {
        if (!paint.draw)
            return;
        const auto projected = Project(paint.map, world);
        if (!projected)
            return;
        auto* draw = paint.draw;
        const auto at = ToIm(*projected);
        const float strength = paint.strength;
        const float radius = look.selected ? 6.5f : look.hovered ? 6.0f : 4.8f;

        if (look.selected || look.hovered)
        {
            const float breathe = 1.0f + 0.25f * paint.pulse * std::sin(paint.time * 3.0f);
            draw->AddCircleFilled(at, radius + 10.0f, ToU32(glm::vec4(look.color, 0.10f * strength * breathe)), 32);
            draw->AddCircleFilled(at, radius + 5.5f, ToU32(glm::vec4(look.color, 0.16f * strength * breathe)), 32);
        }
        draw->AddCircleFilled(at, radius + 1.8f, ToU32(glm::vec4(BLACK, 0.55f * strength)), 28);
        draw->AddCircleFilled(at, radius, ToU32(glm::vec4(look.selected ? WHITE : look.color, strength)), 28);
        if (look.selected)
            draw->AddCircle(at, radius + 3.2f, ToU32(glm::vec4(look.color, 0.95f * strength)), 32, 1.8f);
        else
            draw->AddCircleFilled(ImVec2(at.x - radius * 0.22f, at.y - radius * 0.25f), radius * 0.42f,
                                  ToU32(glm::vec4(WHITE, 0.35f * strength)), 16);
        if (look.hovered && !look.selected)
            draw->AddCircle(at, radius + 3.0f, ToU32(glm::vec4(WHITE, 0.95f * strength)), 28, 1.6f);
        // the one the path starts from: a second ring
        if (look.start && !look.selected && !look.hovered)
            draw->AddCircle(at, radius + 3.4f, ToU32(glm::vec4(look.color, 0.8f * strength)), 28, 1.3f);
        if (!look.label.empty())
            DrawReadout(paint, ImVec2(at.x + radius + 8.0f, at.y - radius - 26.0f), look.label, look.color);
    }

    void DrawGroundRing(const Paint& paint, glm::vec3 feet, float radius, const RingLook& look)
    {
        if (!paint.draw)
            return;
        constexpr int POINTS = 48;
        std::vector<glm::vec3> ring;
        ring.reserve(POINTS + 1);
        for (int k = 0; k <= POINTS; ++k)
        {
            const auto angle = 2.0f * PI * static_cast<float>(k) / static_cast<float>(POINTS);
            ring.push_back(feet + glm::vec3(std::cos(angle), std::sin(angle), 0.0f) * radius);
        }
        const auto runs = ProjectLine(paint.map, ring);
        const auto strength = paint.strength * look.alpha;
        const float emphasis = look.emphasis;

        // a soft disc inside it
        for (const auto& run : runs)
        {
            if (!run.closed)
                continue;
            StrokeMesh disc;
            const auto middle = Project(paint.map, feet);
            if (!middle)
                continue;
            disc.vertices.push_back({*middle, glm::vec4(look.color, (0.05f + 0.07f * emphasis) * strength)});
            for (const auto& point : run.points)
                disc.vertices.push_back({point.at, glm::vec4(look.color, (0.14f + 0.10f * emphasis) * strength)});
            const auto count = static_cast<std::uint32_t>(run.points.size());
            for (std::uint32_t k = 0; k < count; ++k)
                for (const auto index : {0u, 1 + k, 1 + (k + 1) % count})
                    disc.indices.push_back(index);
            Emit(paint.draw, disc);
        }
        const float width = paint.width + 0.3f + 0.6f * emphasis;
        if (emphasis > 0.0f)
            StrokeRuns(
                paint.draw, runs, [&](float) { return width + 9.0f; },
                [&](float) { return glm::vec4(look.color, 0.14f * emphasis * strength); });
        StrokeRuns(
            paint.draw, runs, [&](float) { return width + 2.2f; },
            [&](float) { return glm::vec4(BLACK, 0.45f * strength); });
        StrokeRuns(
            paint.draw, runs, [&](float) { return width; }, [&](float) { return glm::vec4(look.color, strength); });

        // where it faces: a notch on the ring, pointing out
        if (look.yaw)
        {
            const auto at = [&](float degrees, float scale) {
                const auto angle = glm::radians(degrees);
                return feet + glm::vec3(std::cos(angle), std::sin(angle), 0.0f) * radius * scale;
            };
            const auto tip = Project(paint.map, at(*look.yaw, 1.5f));
            const auto first = Project(paint.map, at(*look.yaw - 17.0f, 1.04f));
            const auto second = Project(paint.map, at(*look.yaw + 17.0f, 1.04f));
            if (tip && first && second)
            {
                const auto edge = glm::vec4(BLACK, 0.5f * strength);
                const StrokePoint outline[] = {{*tip, 3.0f, edge}, {*first, 3.0f, edge}, {*second, 3.0f, edge}};
                StrokePoints(paint.draw, outline, true);
                paint.draw->AddTriangleFilled(ToIm(*tip), ToIm(*first), ToIm(*second),
                                              ToU32(glm::vec4(look.color, strength)));
            }
        }
    }
}  // namespace IWXMVM::GFX::OverlayStyle
