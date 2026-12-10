#include "StdInclude.hpp"
#include "Test.hpp"

#include "UI/Motions.hpp"

#include <set>

using namespace IWXMVM::UI;

// How the editor moves: the styles of animation and the maths they are made of (UI/Motions.hpp)

TEST("six styles of animation, each with an id, a name and a description of its own, and Smooth the editor's own")
{
    CHECK(Motions::ALL.size() == 6);
    std::set<std::string_view> ids, names;
    for (const auto& motion : Motions::ALL)
    {
        ids.insert(motion.id);
        names.insert(motion.name);
        CHECK(!motion.id.empty() && !motion.name.empty() && !motion.description.empty());
        // (the id that follows the look isn't a style's)
        CHECK(motion.id != Motions::AUTO_ID);
        CHECK(Motions::Find(motion.id) == &motion);
        CHECK(Motions::IsKnown(motion.id));
    }
    CHECK(ids.size() == Motions::ALL.size() && names.size() == Motions::ALL.size());
    CHECK(Motions::Find("") == nullptr && Motions::Find("auto") == nullptr && Motions::Find("Smooth") == nullptr);
    CHECK(Motions::IsKnown("auto") && !Motions::IsKnown("") && !Motions::IsKnown("bouncy"));

    // Smooth is what the editor did before there were styles: a page fading in and rising over 0.22 s, a section's
    // contents wiping open over 0.28 s, the mark gliding, and nothing else (no pop, no pulse, no toast's entrance)
    const auto& smooth = Motions::Smooth();
    CHECK(smooth.id == "smooth");
    CHECK_NEAR(smooth.rate, 1.0f, 0.0f);
    CHECK(smooth.page == Motions::Entrance::Rise);
    CHECK_NEAR(smooth.pageSeconds, 0.22f, 0.0f);
    CHECK(smooth.reveal == Motions::Reveal::Wipe);
    CHECK_NEAR(smooth.revealSeconds, 0.28f, 0.0f);
    CHECK(smooth.mark == Motions::Mark::Glide);
    CHECK_NEAR(smooth.pop, 0.0f, 0.0f);
    CHECK(smooth.toast == Motions::Entrance::None);
    CHECK_NEAR(smooth.pulse, 0.0f, 0.0f);
    CHECK_NEAR(smooth.drift, 1.0f, 0.0f);
}

TEST("each style's numbers are sane, and Off holds everything still")
{
    for (const auto& motion : Motions::ALL)
    {
        CHECK(motion.rate >= 0.0f && motion.rate <= 3.0f);
        CHECK(motion.pageSeconds >= 0.0f && motion.pageSeconds <= 1.0f);
        CHECK(motion.revealSeconds >= 0.0f && motion.revealSeconds <= 1.0f);
        CHECK(motion.pop >= 0.0f && motion.pop <= 0.2f);
        CHECK(motion.pulse >= 0.0f && motion.pulse <= 1.0f);
        CHECK(motion.drift >= 0.0f && motion.drift <= 3.0f);
        // an entrance has the time it takes, and one that takes time is an entrance
        CHECK((motion.page != Motions::Entrance::None) == (motion.pageSeconds > 0.0f));
        CHECK((motion.reveal != Motions::Reveal::None) == (motion.revealSeconds > 0.0f));
    }
    const auto& off = *Motions::Find("off");
    CHECK_NEAR(off.rate, 0.0f, 0.0f);
    CHECK(off.page == Motions::Entrance::None && off.reveal == Motions::Reveal::None && off.mark == Motions::Mark::Jump);
    CHECK(off.toast == Motions::Entrance::None);
    CHECK_NEAR(off.pop, 0.0f, 0.0f);
    CHECK_NEAR(off.pulse, 0.0f, 0.0f);
    CHECK_NEAR(off.drift, 0.0f, 0.0f);
}

TEST("the styles differ, and every way of entering, revealing and marking is some style's")
{
    std::set<int> pages, reveals, marks;
    for (std::size_t a = 0; a < Motions::ALL.size(); ++a)
    {
        const auto& x = Motions::ALL[a];
        pages.insert(static_cast<int>(x.page));
        reveals.insert(static_cast<int>(x.reveal));
        marks.insert(static_cast<int>(x.mark));
        for (std::size_t b = a + 1; b < Motions::ALL.size(); ++b)
        {
            const auto& y = Motions::ALL[b];
            CHECK(x.rate != y.rate || x.page != y.page || x.pageSeconds != y.pageSeconds || x.reveal != y.reveal ||
                  x.mark != y.mark || x.pop != y.pop || x.toast != y.toast || x.pulse != y.pulse || x.drift != y.drift);
        }
    }
    CHECK(pages.size() == 5);
    CHECK(reveals.size() == 4);
    CHECK(marks.size() == 4);
    // what only one has: Springy's springs, Liquid's stretch and slide, Pulse's breathing, and the glass drifting faster
    CHECK(Motions::Find("springy")->mark == Motions::Mark::Spring);
    CHECK(Motions::Find("liquid")->mark == Motions::Mark::Stretch && Motions::Find("liquid")->page == Motions::Entrance::Slide);
    CHECK(Motions::Find("pulse")->pulse > 0.0f);
    CHECK(Motions::Find("liquid")->drift > 1.0f);
    // and Quick is quicker than Smooth in everything it does
    CHECK(Motions::Find("quick")->rate > 1.0f);
    CHECK(Motions::Find("quick")->pageSeconds < Motions::Smooth().pageSeconds);
    CHECK(Motions::Find("quick")->revealSeconds < Motions::Smooth().revealSeconds);
}

TEST("the easings run from 0 to 1, the first fast and slowing, the second past 1 and back")
{
    CHECK_NEAR(Motions::EaseOut(0.0f), 0.0f, 1e-6f);
    CHECK_NEAR(Motions::EaseOut(1.0f), 1.0f, 1e-6f);
    CHECK_NEAR(Motions::EaseOut(-3.0f), 0.0f, 1e-6f);
    CHECK_NEAR(Motions::EaseOut(7.0f), 1.0f, 1e-6f);
    // (a cubic: the editor's own 1 - (1 - t)^3)
    CHECK_NEAR(Motions::EaseOut(0.5f), 0.875f, 1e-6f);
    float last = 0.0f;
    for (int i = 1; i <= 100; ++i)
    {
        const auto value = Motions::EaseOut(static_cast<float>(i) / 100.0f);
        CHECK(value >= last);
        last = value;
    }
    CHECK_NEAR(Motions::EaseOutBack(0.0f), 0.0f, 1e-5f);
    CHECK_NEAR(Motions::EaseOutBack(1.0f), 1.0f, 1e-5f);
    float peak = 0.0f;
    for (int i = 0; i <= 100; ++i)
        peak = std::max(peak, Motions::EaseOutBack(static_cast<float>(i) / 100.0f));
    // (about a tenth over, before it settles)
    CHECK(peak > 1.05f && peak < 1.2f);
}

TEST("a value eases to its target at a rate, whatever the frame rate, and at once at a rate of 0")
{
    // 90% of the way in 2.3 / rate seconds
    float value = 0.0f;
    for (int i = 0; i < 115; ++i)
        value = Motions::Approach(value, 1.0f, 20.0f, 0.001f, 0.0f);
    CHECK_NEAR(value, 0.9f, 0.01f);
    // the same time in frames of different lengths gets to the same place
    float slow = 0.0f, fast = 0.0f;
    for (int i = 0; i < 12; ++i)
        slow = Motions::Approach(slow, 1.0f, 18.0f, 1.0f / 30.0f, 0.0f);
    for (int i = 0; i < 58; ++i)
        fast = Motions::Approach(fast, 1.0f, 18.0f, 1.0f / 145.0f, 0.0f);
    CHECK_NEAR(slow, fast, 0.01f);
    // at a rate of 0, at once; and within the snap, the target itself
    CHECK_NEAR(Motions::Approach(0.0f, 5.0f, 0.0f, 0.016f), 5.0f, 0.0f);
    CHECK_NEAR(Motions::Approach(4.7f, 5.0f, 10.0f, 0.016f, 0.5f), 5.0f, 0.0f);
    // it never overshoots
    float v = 0.0f;
    for (int i = 0; i < 400; ++i)
    {
        v = Motions::Approach(v, 1.0f, 30.0f, 0.1f, 0.0f);
        CHECK(v <= 1.0f);
    }
}

TEST("a spring overshoots and settles unless it is critically damped, and holds at any frame rate")
{
    const auto run = [](float damping, float seconds, float step) {
        float value = 0.0f, velocity = 0.0f, peak = 0.0f;
        for (float t = 0.0f; t < seconds; t += step)
        {
            Motions::StepSpring(value, velocity, 1.0f, 27.0f, damping, step);
            peak = std::max(peak, value);
        }
        return std::pair{value, peak};
    };
    // under-damped: past the target (by about 13% at a damping of 0.55) and then at it
    const auto [end, peak] = run(0.55f, 1.5f, 1.0f / 60.0f);
    CHECK_NEAR(end, 1.0f, 1e-6f);
    CHECK(peak > 1.08f && peak < 1.2f);
    // critically damped: no overshoot
    const auto [criticalEnd, criticalPeak] = run(1.0f, 1.5f, 1.0f / 60.0f);
    CHECK_NEAR(criticalEnd, 1.0f, 1e-6f);
    CHECK(criticalPeak <= 1.0005f);
    // at 30 and 240 frames a second it is much the same spring
    const auto [slowEnd, slowPeak] = run(0.55f, 1.5f, 1.0f / 30.0f);
    const auto [fastEnd, fastPeak] = run(0.55f, 1.5f, 1.0f / 240.0f);
    CHECK_NEAR(slowEnd, 1.0f, 1e-6f);
    CHECK_NEAR(fastEnd, 1.0f, 1e-6f);
    CHECK_NEAR(slowPeak, fastPeak, 0.03f);
    // a stalled frame (a whole second) doesn't throw it far
    float value = 0.0f, velocity = 0.0f;
    Motions::StepSpring(value, velocity, 1.0f, 27.0f, 0.55f, 1.0f);
    CHECK(value > -0.5f && value < 1.5f);
    // a frequency of 0 is at once
    float v = 0.0f, w = 3.0f;
    Motions::StepSpring(v, w, 1.0f, 0.0f, 0.55f, 0.016f);
    CHECK_NEAR(v, 1.0f, 0.0f);
    CHECK_NEAR(w, 0.0f, 0.0f);
}

TEST("hovers, presses and turns ease as the style says: at once, at its rate, or on a spring")
{
    const auto& off = *Motions::Find("off");
    const auto& smooth = Motions::Smooth();
    const auto& quick = *Motions::Find("quick");
    const auto& springy = *Motions::Find("springy");
    float value = 0.0f, velocity = 5.0f;
    Motions::Ease(off, value, velocity, 1.0f, 20.0f, 0.016f);
    CHECK_NEAR(value, 1.0f, 0.0f);
    CHECK_NEAR(velocity, 0.0f, 0.0f);
    // Smooth is the editor's own easing at the widget's speed
    float a = 0.0f, va = 0.0f;
    Motions::Ease(smooth, a, va, 1.0f, 20.0f, 0.016f);
    CHECK_NEAR(a, Motions::Approach(0.0f, 1.0f, 20.0f, 0.016f), 1e-7f);
    // and Quick's twice as fast
    float q = 0.0f, vq = 0.0f;
    Motions::Ease(quick, q, vq, 1.0f, 20.0f, 0.016f);
    CHECK_NEAR(q, Motions::Approach(0.0f, 1.0f, 40.0f, 0.016f), 1e-7f);
    CHECK(q > a);
    // Springy's overshoots before it settles
    float s = 0.0f, vs = 0.0f, peak = 0.0f;
    for (int i = 0; i < 90; ++i)
    {
        Motions::Ease(springy, s, vs, 1.0f, 20.0f, 1.0f / 60.0f);
        peak = std::max(peak, s);
    }
    CHECK(peak > 1.05f);
    CHECK_NEAR(s, 1.0f, 1e-6f);
}

TEST("a mark moves to its tab by the style: at once, gliding, stretching or on a spring")
{
    const auto& off = *Motions::Find("off");
    const auto& smooth = Motions::Smooth();
    const auto& liquid = *Motions::Find("liquid");
    const auto& springy = *Motions::Find("springy");

    // not placed yet: straight to its tab, in every style
    for (const auto& motion : Motions::ALL)
    {
        Motions::Span span;
        Motions::StepSpan(motion, span, 100.0f, 140.0f, 16.0f, 0.016f);
        CHECK(span.placed);
        CHECK_NEAR(span.a, 100.0f, 0.0f);
        CHECK_NEAR(span.b, 140.0f, 0.0f);
    }
    // Off jumps
    Motions::Span jump{0.0f, 40.0f, 0.0f, 0.0f, true};
    Motions::StepSpan(off, jump, 100.0f, 140.0f, 16.0f, 0.016f);
    CHECK_NEAR(jump.a, 100.0f, 0.0f);
    CHECK_NEAR(jump.b, 140.0f, 0.0f);

    // gliding keeps the mark's length as it goes between tabs of one size, and gets there
    Motions::Span glide{0.0f, 40.0f, 0.0f, 0.0f, true};
    for (int i = 0; i < 20; ++i)
    {
        Motions::StepSpan(smooth, glide, 100.0f, 140.0f, 16.0f, 1.0f / 60.0f);
        CHECK_NEAR(glide.b - glide.a, 40.0f, 0.01f);
    }
    for (int i = 0; i < 300; ++i)
        Motions::StepSpan(smooth, glide, 100.0f, 140.0f, 16.0f, 1.0f / 60.0f);
    CHECK_NEAR(glide.a, 100.0f, 0.0f);
    CHECK_NEAR(glide.b, 140.0f, 0.0f);

    // stretching: the edge it moves toward gets ahead (so the mark is longer on its way), forward or back
    Motions::Span forward{0.0f, 40.0f, 0.0f, 0.0f, true};
    Motions::StepSpan(liquid, forward, 100.0f, 140.0f, 16.0f, 1.0f / 60.0f);
    CHECK(140.0f - forward.b < 100.0f - forward.a);
    CHECK(forward.b - forward.a > 40.0f);
    Motions::Span back{100.0f, 140.0f, 0.0f, 0.0f, true};
    Motions::StepSpan(liquid, back, 0.0f, 40.0f, 16.0f, 1.0f / 60.0f);
    CHECK(back.a - 0.0f < back.b - 40.0f);
    CHECK(back.b - back.a > 40.0f);
    for (int i = 0; i < 600; ++i)
        Motions::StepSpan(liquid, forward, 100.0f, 140.0f, 16.0f, 1.0f / 60.0f);
    CHECK_NEAR(forward.a, 100.0f, 0.0f);
    CHECK_NEAR(forward.b, 140.0f, 0.0f);

    // a spring goes past the tab's far edge and comes back
    Motions::Span spring{0.0f, 40.0f, 0.0f, 0.0f, true};
    float peak = 0.0f;
    for (int i = 0; i < 300; ++i)
    {
        Motions::StepSpan(springy, spring, 100.0f, 140.0f, 16.0f, 1.0f / 60.0f);
        peak = std::max(peak, spring.b);
    }
    CHECK(peak > 140.0f + 1.0f);
    CHECK_NEAR(spring.a, 100.0f, 0.0f);
    CHECK_NEAR(spring.b, 140.0f, 0.0f);
}

TEST("a page comes in as the style says, and the rise is the one the editor has always had")
{
    CHECK(Motions::Enter(Motions::Entrance::None, 0.0f, 0.22f).alpha == 1.0f);
    // after its time, nothing is left of any
    for (const auto kind : {Motions::Entrance::Fade, Motions::Entrance::Rise, Motions::Entrance::Slide, Motions::Entrance::Pop})
    {
        const auto done = Motions::Enter(kind, 0.5f, 0.4f);
        CHECK_NEAR(done.alpha, 1.0f, 0.0f);
        CHECK_NEAR(done.x, 0.0f, 0.0f);
        CHECK_NEAR(done.y, 0.0f, 0.0f);
        CHECK_NEAR(done.scale, 1.0f, 0.0f);
        // (and a time of 0 is no entrance)
        CHECK_NEAR(Motions::Enter(kind, 0.0f, 0.0f).alpha, 1.0f, 0.0f);
    }
    // the rise: 0.25 to 1 in opacity and 0.8 em of lift, by 1 - (1 - t)^3, as the page did before there were styles
    for (const float t : {0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.99f})
    {
        const auto appear = 1.0f - std::pow(1.0f - t, 3.0f);
        const auto pose = Motions::Enter(Motions::Entrance::Rise, t * 0.22f, 0.22f);
        CHECK_NEAR(pose.alpha, 0.25f + 0.75f * appear, 1e-5f);
        CHECK_NEAR(pose.y, (1.0f - appear) * 0.8f, 1e-5f);
        CHECK_NEAR(pose.x, 0.0f, 0.0f);
        CHECK_NEAR(pose.scale, 1.0f, 0.0f);
    }
    // a fade has no offset, a slide comes from the side it is told (and goes the other way for the other), a pop is a
    // touch smaller to begin with
    const auto fade = Motions::Enter(Motions::Entrance::Fade, 0.0f, 0.3f);
    CHECK(fade.alpha < 0.3f && fade.alpha > 0.0f);
    CHECK_NEAR(fade.x, 0.0f, 0.0f);
    CHECK_NEAR(fade.y, 0.0f, 0.0f);
    const auto right = Motions::Enter(Motions::Entrance::Slide, 0.0f, 0.4f, 1.0f);
    const auto left = Motions::Enter(Motions::Entrance::Slide, 0.0f, 0.4f, -1.0f);
    CHECK(right.x > 0.5f && left.x < -0.5f);
    CHECK_NEAR(right.x, -left.x, 1e-6f);
    CHECK_NEAR(right.y, 0.0f, 0.0f);
    const auto pop = Motions::Enter(Motions::Entrance::Pop, 0.0f, 0.32f);
    CHECK_NEAR(pop.scale, 0.94f, 1e-5f);
    // fading in gets no fainter as it goes
    float last = 0.0f;
    for (int i = 0; i <= 20; ++i)
    {
        const auto alpha = Motions::Enter(Motions::Entrance::Slide, static_cast<float>(i) * 0.02f, 0.4f).alpha;
        CHECK(alpha >= last);
        last = alpha;
    }
}

TEST("a section's contents arrive as the style says, and the wipe is the one the editor has always had")
{
    CHECK_NEAR(Motions::Revealed(Motions::Reveal::None, 0.0f, 0.28f).alpha, 1.0f, 0.0f);
    for (const auto kind : {Motions::Reveal::Fade, Motions::Reveal::Wipe, Motions::Reveal::Drop})
    {
        const auto done = Motions::Revealed(kind, 1.0f, 0.4f);
        CHECK_NEAR(done.wipe, 1.0f, 0.0f);
        CHECK_NEAR(done.alpha, 1.0f, 0.0f);
        CHECK_NEAR(done.lift, 0.0f, 0.0f);
    }
    // the wipe: how far down it has got, the opacity 0.3 to 1, and a lift of 0.4 em that settles, all by the ease-out
    for (const float t : {0.0f, 0.2f, 0.5f, 0.9f})
    {
        const auto eased = 1.0f - std::pow(1.0f - t, 3.0f);
        const auto pose = Motions::Revealed(Motions::Reveal::Wipe, t * 0.28f, 0.28f);
        CHECK_NEAR(pose.wipe, eased, 1e-5f);
        CHECK_NEAR(pose.alpha, 0.3f + 0.7f * eased, 1e-5f);
        CHECK_NEAR(pose.lift, -(1.0f - eased) * 0.4f, 1e-5f);
    }
    // a fade shows all of it, fainter; a drop comes from above and goes past its place before it settles
    const auto fade = Motions::Revealed(Motions::Reveal::Fade, 0.1f, 0.4f);
    CHECK_NEAR(fade.wipe, 1.0f, 0.0f);
    CHECK_NEAR(fade.lift, 0.0f, 0.0f);
    CHECK(fade.alpha > 0.0f && fade.alpha < 1.0f);
    CHECK(Motions::Revealed(Motions::Reveal::Drop, 0.0f, 0.4f).lift < -0.5f);
    bool past = false;
    for (int i = 0; i < 100; ++i)
        past |= Motions::Revealed(Motions::Reveal::Drop, static_cast<float>(i) * 0.004f, 0.4f).lift > 0.01f;
    CHECK(past);
}
