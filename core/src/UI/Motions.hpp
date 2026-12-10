#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string_view>

// How the editor moves: a few named styles of animation, each a set of choices for what eases and how. A page comes in
// (or a toast) one way, a section's contents another when its header opens, the mark that shows the chosen tab travels
// to it its own way, and a button under the mouse swells or not; some styles let what is lit breathe, and set how fast
// the glass backdrop's lights drift. Every look has a style it goes with, and the user can choose another for any
// look (Preferences). Smooth is what the editor has always done, and what Classic has.
//
// Free of the game and of ImGui (the maths take their time step as an argument), so the tests and the preview of the
// looks build it.
namespace IWXMVM::UI::Motions
{
    // How a page (or a toast) arrives: not at all, fading in, fading in and rising a little into place (as the editor's
    // always has), sliding in from the side, or popping in from a touch smaller than it ends
    enum class Entrance
    {
        None,
        Fade,
        Rise,
        Slide,
        Pop,
    };

    // How a section's contents arrive when its header opens: not at all, fading in, a wipe down from the header with a
    // lift and a fade (as it has always been), or dropping into place with a bounce
    enum class Reveal
    {
        None,
        Fade,
        Wipe,
        Drop,
    };

    // How the mark that shows which tab is chosen (a pill, an underline) travels to the tab clicked: at once, gliding,
    // with its leading edge ahead of its trailing one (so it stretches as it goes), or on a spring that overshoots and
    // settles. A springy mark also makes hovers, presses and a header's turn overshoot.
    enum class Mark
    {
        Jump,
        Glide,
        Stretch,
        Spring,
    };

    struct Motion
    {
        std::string_view id;
        std::string_view name;
        std::string_view description;
        // how fast hovers, presses and a header's turn ease, against the editor's own (1); at 0 they happen at once
        float rate;
        Entrance page;
        float pageSeconds;
        Reveal reveal;
        float revealSeconds;
        Mark mark;
        // how much a button under the mouse swells and one pressed shrinks, as a share of its size
        float pop;
        Entrance toast;
        // how strongly what is lit breathes (the shown tab's glow, the playhead's, REC's ring), 0 for none
        float pulse;
        // how fast the glass backdrop's lights drift, against its own (1); 0 holds them still
        float drift;
    };

    // The choice that follows the look: the style the look itself goes with
    inline constexpr std::string_view AUTO_ID = "auto";
    inline constexpr std::string_view SMOOTH_ID = "smooth";

    inline constexpr std::array<Motion, 6> ALL = {{
        {"off", "Off", "Nothing moves: a tab, a section or a button changes at once, and the glass backdrop is still",
         0.0f, Entrance::None, 0.0f, Reveal::None, 0.0f, Mark::Jump, 0.0f, Entrance::None, 0.0f, 0.0f},
        {"quick", "Quick", "Short and crisp: everything eases twice as fast, and pages and sections fade in at once",
         2.0f, Entrance::Fade, 0.10f, Reveal::Fade, 0.10f, Mark::Glide, 0.0f, Entrance::None, 0.0f, 1.0f},
        {"smooth", "Smooth",
         "The editor's own: pages fade in and rise, sections wipe open and the mark glides to the tab", 1.0f,
         Entrance::Rise, 0.22f, Reveal::Wipe, 0.28f, Mark::Glide, 0.0f, Entrance::None, 0.0f, 1.0f},
        {"springy", "Springy",
         "Lively: marks, headers and buttons overshoot and settle, pages pop in and sections drop open", 1.3f,
         Entrance::Pop, 0.32f, Reveal::Drop, 0.42f, Mark::Spring, 0.10f, Entrance::Pop, 0.0f, 1.0f},
        {"liquid", "Liquid",
         "Slow and soft: pages slide in, the mark stretches as it travels, and the glass's lights drift faster", 0.7f,
         Entrance::Slide, 0.40f, Reveal::Fade, 0.45f, Mark::Stretch, 0.03f, Entrance::Rise, 0.0f, 1.8f},
        {"pulse", "Pulse",
         "What is lit breathes: the shown tab's glow, the playhead and REC, and buttons swell under the mouse", 1.0f,
         Entrance::Fade, 0.25f, Reveal::Wipe, 0.28f, Mark::Glide, 0.05f, Entrance::Fade, 1.0f, 1.3f},
    }};

    constexpr const Motion* Find(std::string_view id)
    {
        for (const auto& motion : ALL)
            if (motion.id == id)
                return &motion;
        return nullptr;
    }

    // whether an id is one that can be kept: the one that follows the look, or a style's
    constexpr bool IsKnown(std::string_view id)
    {
        return id == AUTO_ID || Find(id) != nullptr;
    }

    // Smooth, the editor's own
    constexpr const Motion& Smooth()
    {
        return *Find(SMOOTH_ID);
    }

    // -- the maths ----------------------------------------------------------------------------------------------

    inline float Clamp01(float value)
    {
        return std::clamp(value, 0.0f, 1.0f);
    }

    // 0 to 1 starting fast and slowing (a cubic), and one that passes 1 on the way to it and settles
    inline float EaseOut(float t)
    {
        const auto u = 1.0f - Clamp01(t);
        return 1.0f - u * u * u;
    }

    inline float EaseOutBack(float t, float overshoot = 1.70158f)
    {
        const auto u = Clamp01(t) - 1.0f;
        return 1.0f + (overshoot + 1.0f) * u * u * u + overshoot * u * u;
    }

    // A value eased toward its target, at a rate per second whatever the frame rate: about 90% of the way in 2.3 / rate
    // seconds. The target at once for a rate of 0, and when it is within snap of it.
    inline float Approach(float value, float target, float rate, float seconds, float snap = 0.005f)
    {
        if (rate <= 0.0f || std::abs(target - value) < snap)
            return target;
        return value + (target - value) * (1.0f - std::exp(-seconds * rate));
    }

    // A value on a spring toward its target: omega is the spring's own frequency (rad/s) and damping 1 for one that
    // settles without overshooting (less overshoots, a share of the way the less it is). Stepped in pieces small enough
    // to hold at any frame rate, and a stalled frame counts for no more than a twentieth of a second. At rest, the
    // target, once it is within snap of it and almost still.
    inline void StepSpring(float& value, float& velocity, float target, float omega, float damping, float seconds,
                           float snap = 0.005f)
    {
        if (omega <= 0.0f)
        {
            value = target;
            velocity = 0.0f;
            return;
        }
        seconds = std::clamp(seconds, 0.0f, 0.05f);
        const auto steps = std::max(1, static_cast<int>(std::ceil(seconds * omega / 0.35f)));
        const auto step = seconds / static_cast<float>(steps);
        for (int i = 0; i < steps; ++i)
        {
            const auto acceleration = omega * omega * (target - value) - 2.0f * damping * omega * velocity;
            velocity += acceleration * step;
            value += velocity * step;
        }
        if (std::abs(target - value) < snap && std::abs(velocity) < snap * 8.0f)
        {
            value = target;
            velocity = 0.0f;
        }
    }

    // How a hover, a press or a header's turn eases in a style: at the style's rate times the speed the widget has, or
    // on a spring (overshooting, settling) in a springy one, at once in Off
    inline void Ease(const Motion& motion, float& value, float& velocity, float target, float speed, float seconds,
                     float snap = 0.005f)
    {
        if (motion.rate <= 0.0f)
        {
            value = target;
            velocity = 0.0f;
        }
        else if (motion.mark == Mark::Spring)
            StepSpring(value, velocity, target, 1.7f * speed * motion.rate, 0.55f, seconds, snap);
        else
        {
            value = Approach(value, target, speed * motion.rate, seconds, snap);
            velocity = 0.0f;
        }
    }

    // The two edges of the mark that shows which tab is chosen (along the row or the column they stand in), and how
    // fast each is going
    struct Span
    {
        float a = 0.0f;
        float b = 0.0f;
        float velocityA = 0.0f;
        float velocityB = 0.0f;
        bool placed = false;
    };

    // The mark's edges moved toward a tab's (targetA, targetB) for a frame, at a speed the widget has: gliding moves
    // both at one speed, stretching the edge it moves toward at 1.6 times and the other at a half, a springy one on
    // springs, jumping at once; a mark not placed yet goes straight there
    inline void StepSpan(const Motion& motion, Span& span, float targetA, float targetB, float speed, float seconds,
                         float snap = 0.5f)
    {
        if (!span.placed || motion.rate <= 0.0f || motion.mark == Mark::Jump)
        {
            span = {targetA, targetB, 0.0f, 0.0f, true};
            return;
        }
        const auto rate = speed * motion.rate;
        switch (motion.mark)
        {
            case Mark::Stretch:
            {
                const bool forward = targetA + targetB >= span.a + span.b;
                span.b = Approach(span.b, targetB, rate * (forward ? 1.6f : 0.55f), seconds, snap);
                span.a = Approach(span.a, targetA, rate * (forward ? 0.55f : 1.6f), seconds, snap);
                break;
            }
            case Mark::Spring:
                StepSpring(span.a, span.velocityA, targetA, 1.7f * rate, 0.6f, seconds, snap);
                StepSpring(span.b, span.velocityB, targetB, 1.7f * rate, 0.6f, seconds, snap);
                break;
            default:
                span.a = Approach(span.a, targetA, rate, seconds, snap);
                span.b = Approach(span.b, targetB, rate, seconds, snap);
                break;
        }
    }

    // What a page (or a toast) looks like part of the way in: its opacity, how far it is from its place (in ems along
    // x and y: a slide, a rise, the drop of a pop) and its scale
    struct Pose
    {
        float alpha = 1.0f;
        float x = 0.0f;
        float y = 0.0f;
        float scale = 1.0f;
    };

    // since seconds into an entrance of seconds; direction is the side a slide comes from (1 the right, -1 the left)
    inline Pose Enter(Entrance kind, float since, float seconds, float direction = 1.0f)
    {
        if (kind == Entrance::None || seconds <= 0.0f || since >= seconds)
            return {};
        const auto t = Clamp01(since / seconds);
        const auto eased = EaseOut(t);
        switch (kind)
        {
            case Entrance::Fade:
                return {0.15f + 0.85f * eased, 0.0f, 0.0f, 1.0f};
            case Entrance::Rise:
                return {0.25f + 0.75f * eased, 0.0f, (1.0f - eased) * 0.8f, 1.0f};
            case Entrance::Slide:
                return {0.25f + 0.75f * eased, (1.0f - eased) * 2.2f * direction, 0.0f, 1.0f};
            case Entrance::Pop:
            {
                const auto back = EaseOutBack(t);
                return {0.25f + 0.75f * eased, 0.0f, (1.0f - back) * 0.5f, 0.94f + 0.06f * back};
            }
            default:
                return {};
        }
    }

    // What a section's contents look like part of the way open: how far the wipe down from the header has got (a
    // share of the way, 1 for none), their opacity, and how far they are lifted from their place (ems along y)
    struct RevealPose
    {
        float wipe = 1.0f;
        float alpha = 1.0f;
        float lift = 0.0f;
    };

    inline RevealPose Revealed(Reveal kind, float since, float seconds)
    {
        if (kind == Reveal::None || seconds <= 0.0f || since >= seconds)
            return {};
        const auto t = Clamp01(since / seconds);
        const auto eased = EaseOut(t);
        switch (kind)
        {
            case Reveal::Fade:
                return {1.0f, eased, 0.0f};
            case Reveal::Wipe:
                return {eased, 0.3f + 0.7f * eased, -(1.0f - eased) * 0.4f};
            case Reveal::Drop:
                // (falling from above, and past its place a little, which is the bounce)
                return {1.0f, Clamp01(eased * 1.4f), -(1.0f - EaseOutBack(t)) * 1.1f};
            default:
                return {};
        }
    }
}  // namespace IWXMVM::UI::Motions
