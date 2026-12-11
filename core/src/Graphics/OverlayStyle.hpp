#pragma once

// The view's gizmos, paths and rings as the mod draws them over the game's picture, into ImGui's draw list: smooth
// lines with a dark edge and round ends, arrows with a head, rings whose far side is faint, a wedge for how far one is
// turned, a path with arrows along it and points that are named, and the ring at an actor's feet. What there is to draw
// is worked out by the caller (the shapes, which handle is under the mouse or held); the picking and the dragging stay
// where they were. The maths of it is OverlayMath.hpp's.
#include "Graphics/OverlayMath.hpp"

namespace IWXMVM::GFX::OverlayStyle
{
    // What a frame is drawn on and with
    struct Paint
    {
        ImDrawList* draw = nullptr;
        OverlayMath::ScreenMap map;
        // where the camera is, for which side of a ring faces it
        glm::vec3 eye{0.0f};
        // how strong all of it is: the view's strength, less while the camera flies
        float strength = 1.0f;
        // the view's line width, in pixels
        float width = 2.0f;
        // seconds, for what breathes, and how much (the style of animation's pulse, 0 for none)
        float time = 0.0f;
        float pulse = 0.0f;
    };

    // red, green and blue for the x, y and z axes
    glm::vec3 AxisColor(int axis);
    // the color of a path
    inline constexpr glm::vec3 PATH_COLOR{0.30f, 0.85f, 1.0f};

    using Shapes = std::array<std::vector<glm::vec3>, 3>;

    // How the three handles of a gizmo are: how lit each is (0 to 1, eased by the caller as the mouse comes and goes),
    // and which is held, if any (the others are put back)
    struct HandleState
    {
        std::array<float, 3> lit{};
        int held = -1;
    };

    // a line of the world: its dark edge, then its color over it, the ends round and the corners smooth
    void DrawLine(const Paint& paint, std::span<const glm::vec3> line, glm::vec3 color, float width, float alpha = 1.0f);

    // Three arrows, one for each shape: from the shape's first point, the gizmo's middle, to its last. A hub at the middle.
    void DrawMoveHandles(const Paint& paint, const Shapes& shapes, const HandleState& state);

    // Three rings, one for each shape (a closed ring round `center`): the side towards the eye in full, the far side
    // faint, the one under the mouse or held bright with a glow. A shape with no points is left out.
    void DrawTurnHandles(const Paint& paint, const Shapes& shapes, glm::vec3 center, const HandleState& state);

    // While an arrow is held: a dashed line along its axis through where it was taken hold of, the way it has been
    // moved from there, and a ring at the start
    void DrawMoveGuide(const Paint& paint, glm::vec3 axis, glm::vec3 grabbedAt, glm::vec3 center, glm::vec3 color,
                       float reach);

    // While a ring is held: the wedge it has turned through, from the direction it was taken hold of at, and the line
    // to where it is now
    void DrawTurnWedge(const Paint& paint, glm::vec3 center, glm::vec3 axis, glm::vec3 from, float degrees, float radius,
                       glm::vec3 color);

    // a small card with a line of text (how far something has been moved or turned) with the mouse's
    void DrawReadout(const Paint& paint, ImVec2 at, const std::string& text, glm::vec3 accent);

    // How a path is drawn
    struct PathLook
    {
        glm::vec3 color = PATH_COLOR;
        float width = 2.0f;
        float alpha = 1.0f;
        // a soft glow round it (0 for none, 1 for a lit one)
        float glow = 0.0f;
        // arrows along it, and how far they have travelled along it (pixels), so they seem to flow
        bool arrows = true;
        float flow = 0.0f;
        // places of the world with something drawn over the path (its points): no arrow close to one
        std::vector<glm::vec3> keepClear;
    };
    // a path of the world: a glow if it has one, its dark edge, its color, and arrows pointing the way it goes
    void DrawPath(const Paint& paint, std::span<const glm::vec3> line, const PathLook& look);

    // a point of a path
    struct PointLook
    {
        glm::vec3 color = PATH_COLOR;
        bool selected = false;
        bool hovered = false;
        // the one the path starts from
        bool start = false;
        // its name beside it (shown for the selected and the hovered)
        std::string label;
    };
    void DrawPathPoint(const Paint& paint, glm::vec3 at, const PointLook& look);

    // The ring at an actor's feet: a soft disc, a ring, and a notch on it where the actor faces (if that is known); the
    // selected one with a glow
    struct RingLook
    {
        glm::vec3 color{1.0f};
        // 0 for a ring that is only there, 1 for the one selected
        float emphasis = 0.0f;
        std::optional<float> yaw;
        float alpha = 1.0f;
    };
    void DrawGroundRing(const Paint& paint, glm::vec3 feet, float radius, const RingLook& look);
}  // namespace IWXMVM::GFX::OverlayStyle
