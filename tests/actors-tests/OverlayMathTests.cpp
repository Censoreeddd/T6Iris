#include "StdInclude.hpp"
#include "Test.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include "Graphics/OverlayMath.hpp"

using namespace IWXMVM::GFX::OverlayMath;

// What the view's gizmos, paths and rings are drawn from (Graphics/OverlayMath.hpp)

namespace
{
    // a camera at the origin looking along +x, up +z, FOV 90 across a 1,600 x 900 picture at the screen's (0, 0)
    ScreenMap MakeMap()
    {
        const auto view = glm::lookAt(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
        // (90 across means a tangent of 1 for half of it, and of 9 / 16 for half the height)
        const auto fovY = 2.0f * std::atan(900.0f / 1600.0f);
        const auto projection = glm::perspective(fovY, 1600.0f / 900.0f, 1.0f, 100000.0f);
        ScreenMap map;
        map.viewProjection = projection * view;
        map.origin = {0.0f, 0.0f};
        map.size = {1600.0f, 900.0f};
        map.nearest = 1.0f;
        return map;
    }

    bool AllFinite(const StrokeMesh& mesh)
    {
        for (const auto& vertex : mesh.vertices)
            if (!std::isfinite(vertex.at.x) || !std::isfinite(vertex.at.y) || !std::isfinite(vertex.color.a))
                return false;
        return true;
    }

    bool IndicesInRange(const StrokeMesh& mesh)
    {
        for (const auto index : mesh.indices)
            if (index >= mesh.vertices.size())
                return false;
        return mesh.indices.size() % 3 == 0;
    }

    std::vector<StrokePoint> Straight(glm::vec2 a, glm::vec2 b, float width, glm::vec4 color = glm::vec4(1.0f))
    {
        return {{a, width, color}, {b, width, color}};
    }
}  // namespace

TEST("a point ahead lands on the picture, one behind the eye or nearer than the least does not")
{
    const auto map = MakeMap();
    const auto middle = Project(map, glm::vec3(100.0f, 0.0f, 0.0f));
    CHECK(middle.has_value());
    CHECK_NEAR(middle->x, 800.0f, 0.01f);
    CHECK_NEAR(middle->y, 450.0f, 0.01f);
    // (+y is to the left of a camera looking along +x with +z up: the screen's left)
    const auto left = Project(map, glm::vec3(100.0f, 10.0f, 0.0f));
    CHECK(left.has_value() && left->x < 800.0f);
    const auto above = Project(map, glm::vec3(100.0f, 0.0f, 10.0f));
    CHECK(above.has_value() && above->y < 450.0f);
    CHECK(!Project(map, glm::vec3(-100.0f, 0.0f, 0.0f)).has_value());
    CHECK(!Project(map, glm::vec3(0.5f, 0.0f, 0.0f)).has_value());
    CHECK(Project(map, glm::vec3(1.5f, 0.0f, 0.0f)).has_value());
}

TEST("a line ahead is one run of points that know how far along the line they are")
{
    const auto map = MakeMap();
    const std::vector<glm::vec3> line{{100.0f, -50.0f, 0.0f}, {100.0f, 0.0f, 0.0f}, {100.0f, 50.0f, 0.0f}};
    const auto runs = ProjectLine(map, line);
    CHECK(runs.size() == 1);
    CHECK(!runs[0].closed);
    CHECK(runs[0].points.size() == 3);
    CHECK_NEAR(runs[0].points[0].t, 0.0f, 1e-6f);
    CHECK_NEAR(runs[0].points[1].t, 1.0f, 1e-6f);
    CHECK_NEAR(runs[0].points[2].t, 2.0f, 1e-6f);
    // (left to right: +y is on the left)
    CHECK(runs[0].points[0].at.x > runs[0].points[2].at.x);
}

TEST("a line that goes behind the eye is cut off where it meets it, and one wholly behind is gone")
{
    const auto map = MakeMap();
    // from 100 ahead to 100 behind: the part ahead of the nearest distance stays, to a point between the two
    const std::vector<glm::vec3> through{{100.0f, 5.0f, 0.0f}, {-100.0f, 5.0f, 0.0f}};
    const auto runs = ProjectLine(map, through);
    CHECK(runs.size() == 1 && runs[0].points.size() == 2);
    CHECK(runs[0].points[1].t > 0.0f && runs[0].points[1].t < 1.0f);
    // (it ends where it is 1 unit ahead: the t of that is (100 - 1) / 200)
    CHECK_NEAR(runs[0].points[1].t, 99.0f / 200.0f, 1e-4f);
    CHECK(std::isfinite(runs[0].points[1].at.x) && std::isfinite(runs[0].points[1].at.y));

    const std::vector<glm::vec3> behind{{-10.0f, 0.0f, 0.0f}, {-20.0f, 0.0f, 0.0f}};
    CHECK(ProjectLine(map, behind).empty());

    // a line that comes back in front: two runs
    const std::vector<glm::vec3> twice{{50.0f, 0.0f, 0.0f}, {-50.0f, 0.0f, 0.0f}, {-60.0f, 0.0f, 0.0f}, {50.0f, 20.0f, 0.0f}};
    const auto both = ProjectLine(map, twice);
    CHECK(both.size() == 2);
    CHECK(ProjectLine(map, std::span<const glm::vec3>{}).empty());
    const std::vector<glm::vec3> one{{50.0f, 0.0f, 0.0f}};
    CHECK(ProjectLine(map, one).empty());
}

TEST("a ring in view is one closed run without its repeated end, and one cut by the eye is open")
{
    const auto map = MakeMap();
    std::vector<glm::vec3> ring;
    for (int k = 0; k <= 24; ++k)
    {
        const auto angle = 2.0f * PI * static_cast<float>(k) / 24.0f;
        ring.push_back(glm::vec3(100.0f, std::cos(angle) * 10.0f, std::sin(angle) * 10.0f));
    }
    const auto runs = ProjectLine(map, ring);
    CHECK(runs.size() == 1);
    CHECK(runs[0].closed);
    CHECK(runs[0].points.size() == 24);

    // the same ring half behind the eye
    std::vector<glm::vec3> cut;
    for (int k = 0; k <= 24; ++k)
    {
        const auto angle = 2.0f * PI * static_cast<float>(k) / 24.0f;
        cut.push_back(glm::vec3(std::cos(angle) * 50.0f, std::sin(angle) * 50.0f, 0.0f));
    }
    for (const auto& run : ProjectLine(map, cut))
        CHECK(!run.closed);
}

TEST("a stroke is triangles whose indices are all in range and whose corners are all numbers")
{
    const auto mesh = BuildStroke(Straight({10.0f, 10.0f}, {110.0f, 10.0f}, 4.0f));
    CHECK(!mesh.vertices.empty() && !mesh.indices.empty());
    CHECK(AllFinite(mesh));
    CHECK(IndicesInRange(mesh));
}

TEST("a straight stroke is as wide as asked, its soft edge half a pixel beyond each side and clear there")
{
    StrokeOptions options;
    options.roundCaps = false;
    const auto mesh = BuildStroke(Straight({10.0f, 10.0f}, {110.0f, 10.0f}, 4.0f, {1.0f, 0.5f, 0.25f, 0.8f}), options);
    // four vertices at each end: the soft edge's 2.5 px out (clear), the line's 1.5 px in from its edge (the color)
    CHECK(mesh.vertices.size() == 8);
    float outer = 0.0f, inner = 0.0f;
    for (const auto& vertex : mesh.vertices)
    {
        const auto offset = std::abs(vertex.at.y - 10.0f);
        if (vertex.color.a == 0.0f)
            outer = std::max(outer, offset);
        else
        {
            inner = std::max(inner, offset);
            CHECK_NEAR(vertex.color.a, 0.8f, 1e-6f);
            CHECK_NEAR(vertex.color.r, 1.0f, 1e-6f);
        }
    }
    CHECK_NEAR(outer, 2.5f, 1e-4f);
    CHECK_NEAR(inner, 1.5f, 1e-4f);
    // (a butt end: the line stops at its points)
    for (const auto& vertex : mesh.vertices)
        CHECK(vertex.at.x >= 10.0f - 1e-4f && vertex.at.x <= 110.0f + 1e-4f);
}

TEST("a stroke thinner than its soft edge is as faint as it is thin")
{
    const auto mesh = BuildStroke(Straight({0.0f, 0.0f}, {50.0f, 0.0f}, 0.5f));
    float strongest = 0.0f;
    for (const auto& vertex : mesh.vertices)
        strongest = std::max(strongest, vertex.color.a);
    CHECK_NEAR(strongest, 0.5f, 1e-5f);
    CHECK(AllFinite(mesh) && IndicesInRange(mesh));
}

TEST("round ends reach half a width past the first and last point, with a soft edge beyond")
{
    const auto mesh = BuildStroke(Straight({10.0f, 10.0f}, {110.0f, 10.0f}, 6.0f));
    float left = 1e9f, right = -1e9f;
    for (const auto& vertex : mesh.vertices)
    {
        left = std::min(left, vertex.at.x);
        right = std::max(right, vertex.at.x);
    }
    CHECK_NEAR(left, 10.0f - 3.5f, 1e-3f);
    CHECK_NEAR(right, 110.0f + 3.5f, 1e-3f);
    CHECK(AllFinite(mesh) && IndicesInRange(mesh));

    StrokeOptions square;
    square.roundCaps = false;
    const auto without = BuildStroke(Straight({10.0f, 10.0f}, {110.0f, 10.0f}, 6.0f), square);
    CHECK(without.vertices.size() < mesh.vertices.size());
}

TEST("each point's width and color are its own, and what is between changes smoothly")
{
    StrokeOptions options;
    options.roundCaps = false;
    const std::vector<StrokePoint> points{{{0.0f, 0.0f}, 2.0f, {1.0f, 0.0f, 0.0f, 1.0f}},
                                          {{50.0f, 0.0f}, 8.0f, {0.0f, 1.0f, 0.0f, 0.5f}}};
    const auto mesh = BuildStroke(points, options);
    CHECK(mesh.vertices.size() == 8);
    // the first point's four vertices are red, the next's green with half the strength
    CHECK_NEAR(mesh.vertices[1].color.r, 1.0f, 1e-6f);
    CHECK_NEAR(mesh.vertices[5].color.g, 1.0f, 1e-6f);
    CHECK_NEAR(mesh.vertices[5].color.a, 0.5f, 1e-6f);
    CHECK_NEAR(std::abs(mesh.vertices[0].at.y), 1.5f, 1e-4f);
    CHECK_NEAR(std::abs(mesh.vertices[4].at.y), 4.5f, 1e-4f);
}

TEST("a closed stroke is joined all round, with no ends")
{
    StrokeOptions options;
    options.closed = true;
    const std::vector<StrokePoint> square{{{0.0f, 0.0f}, 2.0f}, {{20.0f, 0.0f}, 2.0f}, {{20.0f, 20.0f}, 2.0f}, {{0.0f, 20.0f}, 2.0f}};
    const auto mesh = BuildStroke(square, options);
    CHECK(mesh.vertices.size() == 16);
    CHECK(mesh.indices.size() == 4 * 18);
    CHECK(AllFinite(mesh) && IndicesInRange(mesh));
    // a corner's two sides meet at the point where the line's edges cross: half a width out along the diagonal
    // (the first vertex is the corner's soft edge: 1.5 px out at each of its two edges, so 1.5 * sqrt(2) from it)
    CHECK_NEAR(glm::distance(mesh.vertices[0].at, glm::vec2(0.0f, 0.0f)), 1.5f * std::sqrt(2.0f), 1e-3f);

    // (the line's last point being its first again is the same)
    auto again = square;
    again.push_back(square.front());
    CHECK(BuildStroke(again, options).vertices.size() == 16);
    // (too few points for a closed line)
    CHECK(BuildStroke(std::span<const StrokePoint>(square.data(), 2), options).vertices.empty());
}

TEST("a sharp corner is flattened to the miter limit, not sent far off")
{
    StrokeOptions options;
    options.roundCaps = false;
    options.miterLimit = 2.0f;
    // back on itself, a hair's breadth apart
    const std::vector<StrokePoint> hairpin{{{0.0f, 0.0f}, 4.0f}, {{100.0f, 0.0f}, 4.0f}, {{0.0f, 1.0f}, 4.0f}};
    const auto mesh = BuildStroke(hairpin, options);
    CHECK(AllFinite(mesh) && IndicesInRange(mesh));
    // the corner's vertices (index 4 to 7) are no more than the limit times the line's half width and its edge out
    for (std::size_t i = 4; i < 8; ++i)
        CHECK(glm::distance(mesh.vertices[i].at, glm::vec2(100.0f, 0.0f)) <= 2.5f * 2.0f + 1e-3f);

    // one that goes straight back
    const std::vector<StrokePoint> reverse{{{0.0f, 0.0f}, 4.0f}, {{100.0f, 0.0f}, 4.0f}, {{50.0f, 0.0f}, 4.0f}};
    const auto back = BuildStroke(reverse, options);
    CHECK(AllFinite(back) && IndicesInRange(back));
}

TEST("points on top of each other, and ones that are not numbers, are left out, and too few make nothing")
{
    const std::vector<StrokePoint> doubled{{{0.0f, 0.0f}}, {{0.0f, 0.0f}}, {{0.01f, 0.0f}}, {{30.0f, 0.0f}}};
    const auto mesh = BuildStroke(doubled);
    CHECK(!mesh.vertices.empty() && AllFinite(mesh) && IndicesInRange(mesh));

    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const std::vector<StrokePoint> broken{{{0.0f, 0.0f}}, {{nan, 3.0f}}, {{30.0f, 0.0f}}, {{60.0f, std::numeric_limits<float>::infinity()}}};
    const auto repaired = BuildStroke(broken);
    CHECK(!repaired.vertices.empty() && AllFinite(repaired) && IndicesInRange(repaired));

    CHECK(BuildStroke(std::span<const StrokePoint>{}).vertices.empty());
    const std::vector<StrokePoint> one{{{5.0f, 5.0f}}};
    CHECK(BuildStroke(one).vertices.empty());
    const std::vector<StrokePoint> same{{{5.0f, 5.0f}}, {{5.0f, 5.0f}}};
    CHECK(BuildStroke(same).vertices.empty());
}

TEST("a long smooth curve strokes without a gap, every vertex a number")
{
    std::vector<StrokePoint> curve;
    for (int k = 0; k < 400; ++k)
    {
        const auto t = static_cast<float>(k) * 0.05f;
        curve.push_back({{t * 30.0f, 200.0f + std::sin(t) * 80.0f}, 3.0f + std::sin(t * 3.0f), {1.0f, 1.0f, 1.0f, 0.5f + 0.5f * std::cos(t)}});
    }
    const auto mesh = BuildStroke(curve);
    CHECK(AllFinite(mesh) && IndicesInRange(mesh));
    CHECK(mesh.vertices.size() > 400 * 4);
}

TEST("dashes are as long as asked with the gaps between, and the pattern can be moved along")
{
    const std::vector<glm::vec2> line{{0.0f, 0.0f}, {100.0f, 0.0f}};
    const auto dashes = Dashes(line, 10.0f, 10.0f);
    CHECK(dashes.size() == 5);
    for (std::size_t i = 0; i < dashes.size(); ++i)
    {
        CHECK_NEAR(dashes[i].front().x, static_cast<float>(i) * 20.0f, 1e-3f);
        CHECK_NEAR(dashes[i].back().x, static_cast<float>(i) * 20.0f + 10.0f, 1e-3f);
    }
    // moved 5 along: the first dash is half gone, and a dash begins 15 in
    const auto moved = Dashes(line, 10.0f, 10.0f, 5.0f);
    CHECK(!moved.empty());
    CHECK_NEAR(moved.front().front().x, 0.0f, 1e-3f);
    CHECK_NEAR(moved.front().back().x, 5.0f, 1e-3f);
    CHECK_NEAR(moved[1].front().x, 15.0f, 1e-3f);

    // a dash that goes round a corner keeps both its parts
    const std::vector<glm::vec2> bent{{0.0f, 0.0f}, {15.0f, 0.0f}, {15.0f, 30.0f}};
    const auto round = Dashes(bent, 10.0f, 10.0f, 10.0f);
    // (the pattern starts 10 in: a gap to 20, a dash from 20 to 30, along the 15 and then 5 up)
    bool corner = false;
    for (const auto& dash : round)
        corner |= dash.size() == 3;
    CHECK(corner);

    CHECK(Dashes(line, 0.0f, 10.0f).empty());
    CHECK(Dashes(std::span<const glm::vec2>{}, 10.0f, 10.0f).empty());
}

TEST("marks are spaced along a line, the first moved by the offset, none within the margin of an end")
{
    const std::vector<glm::vec2> line{{0.0f, 0.0f}, {100.0f, 0.0f}};
    const auto marks = MarksAlong(line, 25.0f, 0.0f, 10.0f);
    CHECK(marks.size() == 3);
    CHECK_NEAR(marks[0].at.x, 25.0f, 1e-3f);
    CHECK_NEAR(marks[2].at.x, 75.0f, 1e-3f);
    CHECK_NEAR(marks[1].direction.x, 1.0f, 1e-6f);

    const auto moved = MarksAlong(line, 25.0f, 10.0f, 10.0f);
    CHECK(moved.size() == 4);
    CHECK_NEAR(moved[0].at.x, 10.0f, 1e-3f);
    CHECK_NEAR(moved[3].at.x, 85.0f, 1e-3f);
    // (an offset of a whole turn or a negative one is the same as it wraps)
    const auto wrapped = MarksAlong(line, 25.0f, -15.0f, 10.0f);
    CHECK(wrapped.size() == 4 && std::abs(wrapped[0].at.x - 10.0f) < 1e-3f);

    // they point the way the line goes, round a corner too
    const std::vector<glm::vec2> bent{{0.0f, 0.0f}, {50.0f, 0.0f}, {50.0f, 50.0f}};
    const auto round = MarksAlong(bent, 40.0f, 0.0f, 5.0f);
    CHECK(round.size() == 2);
    CHECK_NEAR(round[0].direction.x, 1.0f, 1e-6f);
    CHECK_NEAR(round[1].direction.y, 1.0f, 1e-6f);

    CHECK(MarksAlong(line, 25.0f, 0.0f, 60.0f).empty());
    CHECK(MarksAlong(line, 0.0f, 0.0f, 0.0f).empty());
    CHECK(MarksAlong(std::span<const glm::vec2>{}, 25.0f, 0.0f, 0.0f).empty());
}

TEST("an arrow's head is at its tip, square to its way and the same either side")
{
    const auto arrow = MakeArrow({0.0f, 0.0f}, {100.0f, 0.0f}, 12.0f, 6.0f);
    CHECK_NEAR(arrow.length, 100.0f, 1e-4f);
    CHECK(arrow.hasShaft);
    CHECK_NEAR(arrow.tip.x, 100.0f, 1e-6f);
    CHECK_NEAR(arrow.left.x, 88.0f, 1e-4f);
    CHECK_NEAR(arrow.right.x, 88.0f, 1e-4f);
    CHECK_NEAR(arrow.left.y, -arrow.right.y, 1e-4f);
    CHECK_NEAR(std::abs(arrow.left.y), 6.0f, 1e-4f);
    // (the shaft goes a little into the head, so there's no gap at its edges)
    CHECK(arrow.shaftEnd.x > 88.0f && arrow.shaftEnd.x < 100.0f);

    // seen nearly end on, a head half the size and no shaft; one of no length is not a number problem
    const auto short_ = MakeArrow({0.0f, 0.0f}, {0.0f, 5.0f}, 12.0f, 6.0f);
    CHECK(!short_.hasShaft);
    CHECK_NEAR(std::abs(short_.left.x), 3.0f, 1e-4f);
    const auto none = MakeArrow({4.0f, 4.0f}, {4.0f, 4.0f}, 12.0f, 6.0f);
    CHECK(std::isfinite(none.left.x) && std::isfinite(none.shaftEnd.y) && !none.hasShaft);

    // a diagonal one: the corners are the same distance from the tip
    const auto diagonal = MakeArrow({0.0f, 0.0f}, {60.0f, 80.0f}, 12.0f, 6.0f);
    CHECK_NEAR(glm::distance(diagonal.tip, diagonal.left), glm::distance(diagonal.tip, diagonal.right), 1e-3f);
}

TEST("an arrow seen end on is faint, and one in full view strong")
{
    CHECK_NEAR(ArrowStrength(100.0f), 1.0f, 1e-6f);
    CHECK_NEAR(ArrowStrength(36.0f), 1.0f, 1e-6f);
    CHECK_NEAR(ArrowStrength(0.0f), 0.33f, 1e-6f);
    CHECK_NEAR(ArrowStrength(10.0f), 0.33f, 1e-6f);
    float last = 0.0f;
    for (float length = 0.0f; length <= 50.0f; length += 1.0f)
    {
        CHECK(ArrowStrength(length) >= last - 1e-6f);
        last = ArrowStrength(length);
    }
}

TEST("a ring faces the eye on its near side, away on its far side and edge on between")
{
    const glm::vec3 center(0.0f), eye(100.0f, 0.0f, 0.0f);
    CHECK_NEAR(RingFacing({10.0f, 0.0f, 0.0f}, center, eye, 10.0f), 1.0f, 1e-5f);
    CHECK_NEAR(RingFacing({-10.0f, 0.0f, 0.0f}, center, eye, 10.0f), -1.0f, 1e-5f);
    CHECK_NEAR(RingFacing({0.0f, 10.0f, 0.0f}, center, eye, 10.0f), 0.0f, 1e-5f);
    CHECK_NEAR(RingFacing({0.0f, 0.0f, -10.0f}, center, eye, 10.0f), 0.0f, 1e-5f);
    // (beyond the ring's radius it is held to 1)
    CHECK_NEAR(RingFacing({50.0f, 0.0f, 0.0f}, center, eye, 10.0f), 1.0f, 1e-5f);
    // (an eye on the middle, or a ring of no size, is the front)
    CHECK_NEAR(RingFacing({10.0f, 0.0f, 0.0f}, center, center, 10.0f), 1.0f, 1e-5f);
    CHECK_NEAR(RingFacing({10.0f, 0.0f, 0.0f}, center, eye, 0.0f), 1.0f, 1e-5f);
}

TEST("the far side of a ring is faint, the near side full, and the change smooth")
{
    CHECK_NEAR(FacingStrength(1.0f), 1.0f, 1e-6f);
    CHECK_NEAR(FacingStrength(-1.0f), 0.3f, 1e-6f);
    CHECK_NEAR(FacingStrength(-1.0f, 0.5f), 0.5f, 1e-6f);
    const auto edge = FacingStrength(0.0f);
    CHECK(edge > 0.3f && edge < 1.0f);
    float last = 0.0f;
    for (float facing = -1.0f; facing <= 1.0f; facing += 0.05f)
    {
        CHECK(FacingStrength(facing) >= last - 1e-6f);
        last = FacingStrength(facing);
    }
}

TEST("a ring seen face on keeps all of its far side, and one seen edge on has it faint")
{
    const glm::vec3 toEye(1.0f, 0.0f, 0.0f);
    CHECK_NEAR(RingBehind({1.0f, 0.0f, 0.0f}, toEye), 1.0f, 1e-6f);
    CHECK_NEAR(RingBehind({-1.0f, 0.0f, 0.0f}, toEye), 1.0f, 1e-6f);
    CHECK_NEAR(RingBehind({0.0f, 0.0f, 1.0f}, toEye), 0.28f, 1e-6f);
    CHECK_NEAR(RingBehind({0.0f, 1.0f, 0.0f}, toEye, 0.5f), 0.5f, 1e-6f);
    // (tipped 30 degrees it is still near enough to face on to be whole; 60 degrees and it is half faded)
    CHECK(RingBehind({std::cos(glm::radians(30.0f)), std::sin(glm::radians(30.0f)), 0.0f}, toEye) > 0.95f);
    const auto sixty = RingBehind({std::cos(glm::radians(60.0f)), std::sin(glm::radians(60.0f)), 0.0f}, toEye);
    CHECK(sixty > 0.28f && sixty < 0.8f);
    // the tipping of it brings it down smoothly
    float last = 1.0f;
    for (float degrees = 0.0f; degrees <= 90.0f; degrees += 3.0f)
    {
        const auto now = RingBehind({std::cos(glm::radians(degrees)), std::sin(glm::radians(degrees)), 0.0f}, toEye);
        CHECK(now <= last + 1e-6f);
        last = now;
    }
    // (no direction to the eye, or no ring, leaves it whole)
    CHECK_NEAR(RingBehind({1.0f, 0.0f, 0.0f}, glm::vec3(0.0f)), 1.0f, 1e-6f);
    CHECK_NEAR(RingBehind(glm::vec3(0.0f), toEye), 1.0f, 1e-6f);
}

TEST("the angle from one direction to another is signed by which way round the axis it goes")
{
    const glm::vec3 up(0.0f, 0.0f, 1.0f), x(1.0f, 0.0f, 0.0f), y(0.0f, 1.0f, 0.0f);
    CHECK_NEAR(SignedAngle(up, x, y), 90.0f, 1e-3f);
    CHECK_NEAR(SignedAngle(up, y, x), -90.0f, 1e-3f);
    CHECK_NEAR(SignedAngle(-up, x, y), -90.0f, 1e-3f);
    CHECK_NEAR(SignedAngle(up, x, x), 0.0f, 1e-3f);
    CHECK_NEAR(std::abs(SignedAngle(up, x, -x)), 180.0f, 1e-3f);
    // the directions needn't be square to the axis, nor the axis a unit one
    CHECK_NEAR(SignedAngle(up * 5.0f, glm::vec3(1.0f, 0.0f, 3.0f), glm::vec3(0.0f, 2.0f, -1.0f)), 90.0f, 1e-3f);
    // nothing to measure
    CHECK_NEAR(SignedAngle(up, up, x), 0.0f, 1e-6f);
    CHECK_NEAR(SignedAngle(glm::vec3(0.0f), x, y), 0.0f, 1e-6f);
}

TEST("an arc runs from a direction round an axis through the angle, on the ring's circle")
{
    const glm::vec3 center(10.0f, 20.0f, 30.0f), up(0.0f, 0.0f, 1.0f), x(1.0f, 0.0f, 0.0f);
    const auto arc = ArcPoints(center, up, x, 90.0f, 5.0f, 9);
    CHECK(arc.size() == 10);
    CHECK_NEAR(glm::distance(arc.front(), center + x * 5.0f), 0.0f, 1e-4f);
    CHECK_NEAR(glm::distance(arc.back(), center + glm::vec3(0.0f, 5.0f, 0.0f)), 0.0f, 1e-4f);
    for (const auto& point : arc)
    {
        CHECK_NEAR(glm::distance(point, center), 5.0f, 1e-4f);
        CHECK_NEAR(point.z, 30.0f, 1e-4f);
    }
    // a negative turn goes the other way, and it agrees with the angle measured
    const auto back = ArcPoints(center, up, x, -90.0f, 5.0f, 4);
    CHECK_NEAR(glm::distance(back.back(), center + glm::vec3(0.0f, -5.0f, 0.0f)), 0.0f, 1e-4f);
    CHECK_NEAR(SignedAngle(up, arc.front() - center, arc.back() - center), 90.0f, 1e-3f);
    // (a start that isn't square to the axis is made so)
    const auto tilted = ArcPoints(center, up, glm::vec3(1.0f, 0.0f, 4.0f), 45.0f, 2.0f, 3);
    CHECK_NEAR(tilted.front().z, 30.0f, 1e-4f);
    CHECK(ArcPoints(center, glm::vec3(0.0f), x, 90.0f, 5.0f, 4).empty());
    CHECK(ArcPoints(center, up, up, 90.0f, 5.0f, 4).empty());
    CHECK(ArcPoints(center, up, x, 90.0f, 5.0f, 0).empty());
}

TEST("a color goes toward white or black by an amount, held between 0 and 1")
{
    const glm::vec3 red(1.0f, 0.0f, 0.0f);
    CHECK_NEAR(Lighter(red, 0.0f).g, 0.0f, 1e-6f);
    CHECK_NEAR(Lighter(red, 0.5f).g, 0.5f, 1e-6f);
    CHECK_NEAR(Lighter(red, 3.0f).g, 1.0f, 1e-6f);
    CHECK_NEAR(Darker(red, 0.5f).r, 0.5f, 1e-6f);
    CHECK_NEAR(Darker(red, -1.0f).r, 1.0f, 1e-6f);
}
