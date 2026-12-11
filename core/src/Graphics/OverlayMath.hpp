#pragma once

// What the view's gizmos, paths and rings are drawn from, apart from ImGui and the game so it can be tested: a line of
// the world on the screen (cut off at the eye), a stroke of a width and a color at each of its points with smooth joins
// and a soft edge, the head of an arrow, how strong a ring is where it turns away, the turn of a ring and the marks
// along a path. OverlayStyle.cpp draws them.
namespace IWXMVM::GFX::OverlayMath
{
    inline constexpr float PI = 3.14159265358979323846f;

    // --- the screen

    // How the world lands on the picture: the camera's view and projection, and where the picture is on the screen
    struct ScreenMap
    {
        glm::mat4 viewProjection{1.0f};
        glm::vec2 origin{0.0f};
        glm::vec2 size{1.0f, 1.0f};
        // nothing nearer the eye than this (clip w, the depth ahead of it) is drawn
        float nearest = 1.0f;
    };

    inline glm::vec2 ToScreen(const ScreenMap& map, const glm::vec4& clip)
    {
        const auto ndc = glm::vec2(clip.x, clip.y) / clip.w;
        return {map.origin.x + (ndc.x + 1.0f) * 0.5f * map.size.x, map.origin.y + (1.0f - ndc.y) * 0.5f * map.size.y};
    }

    // where a point is on the screen; none where it is nearer the eye than the least, or behind it
    inline std::optional<glm::vec2> Project(const ScreenMap& map, glm::vec3 point)
    {
        const auto clip = map.viewProjection * glm::vec4(point, 1.0f);
        if (clip.w < map.nearest)
            return std::nullopt;
        return ToScreen(map, clip);
    }

    // A point of a line on the screen, and how far along the line it was: the index of the point before it, and how far
    // on to the next, so what is known of the line's points (how it faces) can be had of it
    struct LinePoint
    {
        glm::vec2 at;
        float t = 0.0f;
    };

    struct LineRun
    {
        std::vector<LinePoint> points;
        // a line that comes back to where it began, all of it in view: its ends are one point, not two
        bool closed = false;
    };

    // A line of the world on the screen: what is behind the eye is cut off where the line meets it, which can leave no
    // part, or several of one line.
    inline std::vector<LineRun> ProjectLine(const ScreenMap& map, std::span<const glm::vec3> line)
    {
        std::vector<LineRun> runs;
        if (line.size() < 2)
            return runs;
        std::vector<glm::vec4> clip;
        clip.reserve(line.size());
        for (const auto& point : line)
            clip.push_back(map.viewProjection * glm::vec4(point, 1.0f));

        LineRun current;
        bool cut = false;
        const auto flush = [&] {
            if (current.points.size() >= 2)
                runs.push_back(std::move(current));
            current = {};
        };
        for (std::size_t i = 0; i + 1 < clip.size(); ++i)
        {
            const auto a0 = clip[i], b0 = clip[i + 1];
            const bool aIn = a0.w >= map.nearest, bIn = b0.w >= map.nearest;
            if (!aIn && !bIn)
            {
                flush();
                cut = true;
                continue;
            }
            auto a = a0, b = b0;
            auto ta = static_cast<float>(i), tb = static_cast<float>(i + 1);
            const auto along = (map.nearest - a0.w) / (b0.w - a0.w);
            if (!aIn)
            {
                a = glm::mix(a0, b0, along);
                ta = static_cast<float>(i) + along;
                flush();
                cut = true;
            }
            if (!bIn)
            {
                b = glm::mix(a0, b0, along);
                tb = static_cast<float>(i) + along;
                cut = true;
            }
            if (current.points.empty())
                current.points.push_back({ToScreen(map, a), ta});
            current.points.push_back({ToScreen(map, b), tb});
            if (!bIn)
                flush();
        }
        if (!cut && current.points.size() == line.size() && glm::distance(line.front(), line.back()) < 1e-3f)
        {
            current.closed = true;
            current.points.pop_back();
        }
        flush();
        return runs;
    }

    // --- strokes

    // A point of a line to draw, with the width the line has there and its color (r, g, b, a of 0 to 1)
    struct StrokePoint
    {
        glm::vec2 at{0.0f};
        float width = 2.0f;
        glm::vec4 color{1.0f};
    };

    struct StrokeVertex
    {
        glm::vec2 at{0.0f};
        glm::vec4 color{1.0f};
    };

    // triangles to draw, all of them in the color of their vertices
    struct StrokeMesh
    {
        std::vector<StrokeVertex> vertices;
        std::vector<std::uint32_t> indices;
    };

    struct StrokeOptions
    {
        // joined end to end (the last point is not the first again)
        bool closed = false;
        // the ends of an open line round, not square
        bool roundCaps = true;
        // how far the edge is soft, in pixels, across the line's own width
        float feather = 1.0f;
        // how far past the line's half width a corner's point may reach, as a share of it: a sharper corner is flattened
        float miterLimit = 2.5f;
        // the pieces a round cap is of
        int capSteps = 6;
    };

    // A line as triangles: the width and the color varying from point to point, corners joined at the point their
    // two sides meet, round ends and a soft edge (clear at its outer side) so it is smooth on the screen at any angle.
    inline StrokeMesh BuildStroke(std::span<const StrokePoint> input, const StrokeOptions& options = {})
    {
        StrokeMesh mesh;
        std::vector<StrokePoint> points;
        points.reserve(input.size());
        for (const auto& point : input)
        {
            if (!std::isfinite(point.at.x) || !std::isfinite(point.at.y))
                continue;
            if (!points.empty() && glm::distance(points.back().at, point.at) < 0.05f)
                continue;
            points.push_back(point);
        }
        if (options.closed && points.size() > 1 && glm::distance(points.front().at, points.back().at) < 0.05f)
            points.pop_back();
        const auto count = points.size();
        if (count < 2 || (options.closed && count < 3))
            return mesh;

        const auto segments = options.closed ? count : count - 1;
        std::vector<glm::vec2> direction(segments), normal(segments);
        for (std::size_t s = 0; s < segments; ++s)
        {
            const auto delta = points[(s + 1) % count].at - points[s].at;
            direction[s] = delta / glm::length(delta);
            normal[s] = {-direction[s].y, direction[s].x};
        }

        const float feather = std::max(options.feather, 0.0f);
        const float limit = std::max(options.miterLimit, 1.0f);
        const auto edges = [&](const StrokePoint& point) {
            const float half = std::max(point.width, 0.0f) * 0.5f;
            return std::pair{std::max(half - feather * 0.5f, 0.0f), half + feather * 0.5f};
        };
        const auto coreColor = [&](const StrokePoint& point) {
            auto color = point.color;
            if (feather > 0.0f && point.width < feather)
                color.a *= std::max(point.width, 0.0f) / feather;
            return color;
        };
        const auto clear = [](glm::vec4 color) {
            color.a = 0.0f;
            return color;
        };

        // four vertices at each point, its two sides and a soft edge beyond each
        mesh.vertices.reserve(count * 4);
        for (std::size_t i = 0; i < count; ++i)
        {
            const bool hasPrevious = options.closed || i > 0;
            const bool hasNext = options.closed || i + 1 < count;
            const auto before = hasPrevious ? normal[i == 0 ? segments - 1 : i - 1] : normal[i];
            const auto after = hasNext ? normal[i] : normal[i - 1];
            auto miter = before + after;
            float scale = 1.0f;
            if (const auto length = glm::length(miter); length < 1e-3f)
                miter = after;
            else
            {
                miter /= length;
                scale = 1.0f / std::max(glm::dot(miter, after), 1.0f / limit);
            }
            const auto side = miter * scale;
            const auto [inner, outer] = edges(points[i]);
            const auto core = coreColor(points[i]);
            mesh.vertices.push_back({points[i].at + side * outer, clear(core)});
            mesh.vertices.push_back({points[i].at + side * inner, core});
            mesh.vertices.push_back({points[i].at - side * inner, core});
            mesh.vertices.push_back({points[i].at - side * outer, clear(core)});
        }
        const auto quad = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
            for (const auto index : {a, b, c, a, c, d})
                mesh.indices.push_back(index);
        };
        for (std::size_t s = 0; s < segments; ++s)
        {
            const auto i = static_cast<std::uint32_t>(s) * 4, j = static_cast<std::uint32_t>((s + 1) % count) * 4;
            quad(i, i + 1, j + 1, j);
            quad(i + 1, i + 2, j + 2, j + 1);
            quad(i + 2, i + 3, j + 3, j + 2);
        }

        // round ends: a half disc of the line's width, with its soft edge, at each
        if (!options.closed && options.roundCaps)
        {
            const int steps = std::max(options.capSteps, 2);
            const auto cap = [&](std::size_t i, glm::vec2 outward, glm::vec2 left) {
                const auto [inner, outer] = edges(points[i]);
                const auto core = coreColor(points[i]);
                const auto center = static_cast<std::uint32_t>(mesh.vertices.size());
                mesh.vertices.push_back({points[i].at, core});
                for (int k = 0; k <= steps; ++k)
                {
                    const auto angle = PI * static_cast<float>(k) / static_cast<float>(steps);
                    const auto toward = left * std::cos(angle) + outward * std::sin(angle);
                    mesh.vertices.push_back({points[i].at + toward * inner, core});
                    mesh.vertices.push_back({points[i].at + toward * outer, clear(core)});
                }
                for (int k = 0; k < steps; ++k)
                {
                    const auto in0 = center + 1 + static_cast<std::uint32_t>(k) * 2, out0 = in0 + 1;
                    const auto in1 = in0 + 2, out1 = in0 + 3;
                    for (const auto index : {center, in0, in1})
                        mesh.indices.push_back(index);
                    quad(in0, out0, out1, in1);
                }
            };
            cap(0, -direction.front(), normal.front());
            cap(count - 1, direction.back(), normal.back());
        }
        return mesh;
    }

    // --- along a line on the screen

    // A line cut into dashes `dash` long with `gap` between them, the pattern started `offset` into it; each dash its points
    inline std::vector<std::vector<glm::vec2>> Dashes(std::span<const glm::vec2> line, float dash, float gap,
                                                      float offset = 0.0f)
    {
        std::vector<std::vector<glm::vec2>> dashes;
        const auto period = dash + gap;
        if (line.size() < 2 || dash <= 0.0f || period <= 0.0f)
            return dashes;
        float along = 0.0f;
        std::vector<glm::vec2> open;
        for (std::size_t i = 0; i + 1 < line.size(); ++i)
        {
            const auto a = line[i], b = line[i + 1];
            const auto length = glm::distance(a, b);
            if (length <= 0.0f)
                continue;
            float at = 0.0f;
            while (at < length)
            {
                auto phase = std::fmod(along + at + offset, period);
                if (phase < 0.0f)
                    phase += period;
                const bool drawn = phase < dash;
                const auto room = drawn ? dash - phase : period - phase;
                const auto step = std::min(length - at, std::max(room, 0.01f));
                if (drawn)
                {
                    if (open.empty())
                        open.push_back(a + (b - a) * (at / length));
                    open.push_back(a + (b - a) * ((at + step) / length));
                }
                if (!drawn || step >= room - 1e-4f)
                {
                    if (open.size() >= 2)
                        dashes.push_back(std::move(open));
                    open.clear();
                }
                at += step;
            }
            along += length;
        }
        if (open.size() >= 2)
            dashes.push_back(std::move(open));
        return dashes;
    }

    // a mark on a line: where it is and the way the line goes there (a unit vector)
    struct Mark
    {
        glm::vec2 at{0.0f};
        glm::vec2 direction{1.0f, 0.0f};
    };

    // Marks every `spacing` along a line, the first `offset` in (the pattern may be moved along it by that, so the marks
    // seem to travel), none within `margin` of either end
    inline std::vector<Mark> MarksAlong(std::span<const glm::vec2> line, float spacing, float offset, float margin)
    {
        std::vector<Mark> marks;
        if (line.size() < 2 || spacing <= 0.0f)
            return marks;
        float total = 0.0f;
        for (std::size_t i = 0; i + 1 < line.size(); ++i)
            total += glm::distance(line[i], line[i + 1]);
        offset = std::fmod(offset, spacing);
        if (offset < 0.0f)
            offset += spacing;
        auto wanted = offset;
        while (wanted < margin)
            wanted += spacing;
        float start = 0.0f;
        for (std::size_t i = 0; i + 1 < line.size() && wanted <= total - margin; ++i)
        {
            const auto delta = line[i + 1] - line[i];
            const auto length = glm::length(delta);
            if (length <= 0.0f)
                continue;
            while (wanted <= start + length && wanted <= total - margin)
            {
                const auto direction = delta / length;
                marks.push_back({line[i] + direction * (wanted - start), direction});
                wanted += spacing;
            }
            start += length;
        }
        return marks;
    }

    // --- handles

    // An arrow on the screen: its shaft goes from where it starts to `shaftEnd`, the head is the triangle of its tip and
    // two corners, and `length` is how long it is as a whole
    struct ArrowShape
    {
        glm::vec2 shaftEnd{0.0f};
        glm::vec2 tip{0.0f};
        glm::vec2 left{0.0f};
        glm::vec2 right{0.0f};
        float length = 0.0f;
        // the arrow is long enough for a shaft (not seen nearly end on)
        bool hasShaft = false;
    };

    // How the head of an arrow of a length on the screen is made: the whole of it for a long one, smaller for one seen
    // nearly end on (to half at the shortest), which then has no shaft
    inline ArrowShape MakeArrow(glm::vec2 from, glm::vec2 to, float headLength, float headHalfWidth)
    {
        ArrowShape arrow;
        const auto delta = to - from;
        arrow.length = glm::length(delta);
        arrow.tip = to;
        if (arrow.length < 1e-3f)
        {
            arrow.shaftEnd = from;
            arrow.left = arrow.right = to;
            return arrow;
        }
        const auto direction = delta / arrow.length;
        const auto across = glm::vec2(-direction.y, direction.x);
        const auto fits = std::clamp(arrow.length / (headLength * 2.0f), 0.5f, 1.0f);
        const auto length = headLength * fits, half = headHalfWidth * fits;
        const auto base = to - direction * std::min(length, arrow.length);
        arrow.shaftEnd = to - direction * (std::min(length, arrow.length) * 0.8f);
        arrow.left = base + across * half;
        arrow.right = base - across * half;
        arrow.hasShaft = arrow.length > length + 2.0f;
        return arrow;
    }

    // how strong an arrow of a length on the screen is: fully from 36 px, going down to a third at 10 and under (one
    // seen nearly end on is hard to take hold of, and not to be in the way)
    inline float ArrowStrength(float lengthPixels)
    {
        const auto t = std::clamp((lengthPixels - 10.0f) / 26.0f, 0.0f, 1.0f);
        return 0.33f + 0.67f * t * t * (3.0f - 2.0f * t);
    }

    // --- rings

    // How far in front of the plane through a ring's middle (square to the line of sight) a point of it is: 1 at the
    // nearest point of the ring, -1 at the farthest, 0 at its sides
    inline float RingFacing(glm::vec3 point, glm::vec3 center, glm::vec3 eye, float radius)
    {
        const auto toEye = eye - center;
        const auto length = glm::length(toEye);
        if (length < 1e-4f || radius < 1e-4f)
            return 1.0f;
        return std::clamp(glm::dot(point - center, toEye / length) / radius, -1.0f, 1.0f);
    }

    // how strong a ring is by how it faces: the side towards the eye in full, the far side `behind` of it, with a smooth
    // change between, so the rings read as the three round a ball
    inline float FacingStrength(float facing, float behind = 0.3f)
    {
        const auto t = std::clamp((facing + 0.2f) / 0.4f, 0.0f, 1.0f);
        return behind + (1.0f - behind) * t * t * (3.0f - 2.0f * t);
    }

    // How much of its strength the far side of a ring keeps, by how it is seen: all of it for a ring seen face on (it
    // has no far side then, every part is as near), going down to `faintest` as it is turned edge on, when its far half
    // is behind its near half
    inline float RingBehind(glm::vec3 normal, glm::vec3 toEye, float faintest = 0.28f)
    {
        const auto lengths = glm::length(normal) * glm::length(toEye);
        if (lengths < 1e-6f)
            return 1.0f;
        const auto oblique = 1.0f - std::abs(glm::dot(normal, toEye)) / lengths;
        const auto t = std::clamp((oblique - 0.12f) / 0.48f, 0.0f, 1.0f);
        return 1.0f + (faintest - 1.0f) * t * t * (3.0f - 2.0f * t);
    }

    // The angle in degrees from one direction to another round an axis: positive going counter-clockwise looking down
    // the axis, -180 to 180; the directions are taken as square to the axis. 0 for one that has none.
    inline float SignedAngle(glm::vec3 axis, glm::vec3 from, glm::vec3 to)
    {
        const auto length = glm::length(axis);
        if (length < 1e-6f)
            return 0.0f;
        axis /= length;
        from -= axis * glm::dot(from, axis);
        to -= axis * glm::dot(to, axis);
        if (glm::dot(from, from) < 1e-10f || glm::dot(to, to) < 1e-10f)
            return 0.0f;
        return glm::degrees(std::atan2(glm::dot(axis, glm::cross(from, to)), glm::dot(from, to)));
    }

    // Points on a circle round a middle in the plane square to the axis, from the direction `from` (as it is square to
    // it) through `degrees`, counter-clockwise looking down the axis for a positive turn
    inline std::vector<glm::vec3> ArcPoints(glm::vec3 center, glm::vec3 axis, glm::vec3 from, float degrees,
                                            float radius, int steps)
    {
        std::vector<glm::vec3> points;
        const auto length = glm::length(axis);
        if (length < 1e-6f || steps < 1)
            return points;
        axis /= length;
        from -= axis * glm::dot(from, axis);
        if (glm::dot(from, from) < 1e-10f)
            return points;
        from = glm::normalize(from);
        const auto side = glm::cross(axis, from);
        for (int k = 0; k <= steps; ++k)
        {
            const auto angle = glm::radians(degrees) * static_cast<float>(k) / static_cast<float>(steps);
            points.push_back(center + (from * std::cos(angle) + side * std::sin(angle)) * radius);
        }
        return points;
    }

    // a color made lighter (toward white) or darker (toward black) by an amount of 0 to 1
    inline glm::vec3 Lighter(glm::vec3 color, float amount)
    {
        return glm::mix(color, glm::vec3(1.0f), std::clamp(amount, 0.0f, 1.0f));
    }
    inline glm::vec3 Darker(glm::vec3 color, float amount)
    {
        return glm::mix(color, glm::vec3(0.0f), std::clamp(amount, 0.0f, 1.0f));
    }
}  // namespace IWXMVM::GFX::OverlayMath
