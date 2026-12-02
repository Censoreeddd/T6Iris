#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/GoreLogic.hpp"
#include "Components/LightLogic.hpp"

using namespace IWXMVM;
using namespace IWXMVM::Components;

// Campaign gore: which effects are blood, what a burst is made of, and the bursts kept as the game plays blood

namespace
{
    bool Near(float a, float b, float tolerance = 0.001f)
    {
        return std::abs(a - b) <= tolerance;
    }
}  // namespace

TEST("Gore: the game's flesh effects are blood, by kind, and others are not")
{
    using GoreLogic::Kind;
    CHECK(GoreLogic::Classify("impacts/fx_flesh_hit") == Kind::Hit);
    CHECK(GoreLogic::Classify("impacts/fx_flesh_hit_body_fatal_exit") == Kind::Fatal);
    CHECK(GoreLogic::Classify("impacts/fx_flesh_hit_body_fatal_exit_mp") == Kind::Fatal);
    CHECK(GoreLogic::Classify("impacts/fx_flesh_hit_head_fatal") == Kind::Head);
    CHECK(GoreLogic::Classify("impacts/fx_flesh_hit_neck_fatal_exit") == Kind::Head);
    // (a head's wound that isn't a death is a hit)
    CHECK(GoreLogic::Classify("impacts/fx_flesh_hit_head") == Kind::Hit);
    CHECK(GoreLogic::Classify("Impacts/FX_Flesh_Hit") == Kind::Hit);
    CHECK(GoreLogic::Classify("impacts/fx_concrete_hit") == std::nullopt);
    CHECK(GoreLogic::Classify("explosions/fx_grenadeexp_default") == std::nullopt);
    CHECK(GoreLogic::Classify("impacts/fx_flesh_hit_noblood") == std::nullopt);
    CHECK(GoreLogic::Classify("") == std::nullopt);
}

TEST("Gore: a burst's layers are what each kind throws, in their ranges")
{
    for (const auto kind : {GoreLogic::Kind::Hit, GoreLogic::Kind::Fatal, GoreLogic::Kind::Head})
    {
        const auto layers = GoreLogic::MakeLayers(kind, GoreLogic::Settings{.enabled = true}, 7);
        CHECK(layers.size() >= 2);
        CHECK(layers.size() <= GoreLogic::MAX_LAYERS);
        for (const auto& layer : layers)
        {
            CHECK(layer.emitter.rate > 0.0f);
            CHECK(layer.emitter.rate <= LightLogic::MAX_PARTICLE_RATE);
            CHECK(layer.emitSeconds > 0.0);
            // (it ends after it stops putting out and its last particle's life)
            CHECK(layer.ends > layer.emitSeconds);
            // (laid over the picture, in red: no glow)
            CHECK(layer.emitter.blend == Types::ParticleBlend::Normal);
            CHECK(layer.color.r > layer.color.g);
            CHECK(layer.color.r > layer.color.b);
        }
    }
    // (a death throws gobs besides, and more than a hit)
    CHECK(GoreLogic::MakeLayers(GoreLogic::Kind::Fatal, {}, 1).size() >
          GoreLogic::MakeLayers(GoreLogic::Kind::Hit, {}, 1).size());
}

TEST("Gore: amount makes more droplets, size bigger ones, and a burst's seed its own")
{
    const auto count = [](const GoreLogic::Layer& layer) {
        return static_cast<double>(layer.emitter.rate) * layer.emitSeconds;
    };
    const auto usual = GoreLogic::MakeLayers(GoreLogic::Kind::Hit, GoreLogic::Settings{.amount = 1.0f}, 1);
    const auto more = GoreLogic::MakeLayers(GoreLogic::Kind::Hit, GoreLogic::Settings{.amount = 2.0f}, 1);
    CHECK(count(more[0]) > count(usual[0]) * 1.9);
    // (past the most rate it emits for longer: the count still grows)
    const auto most = GoreLogic::MakeLayers(GoreLogic::Kind::Fatal, GoreLogic::Settings{.amount = 4.0f}, 1);
    const auto fewer = GoreLogic::MakeLayers(GoreLogic::Kind::Fatal, GoreLogic::Settings{.amount = 1.0f}, 1);
    CHECK(most[0].emitter.rate <= LightLogic::MAX_PARTICLE_RATE);
    CHECK(count(most[0]) > count(fewer[0]) * 3.5);

    const auto big = GoreLogic::MakeLayers(GoreLogic::Kind::Hit, GoreLogic::Settings{.size = 2.0f}, 1);
    CHECK(Near(big[0].emitter.size, usual[0].emitter.size * 2.0f, 0.01f));

    const auto other = GoreLogic::MakeLayers(GoreLogic::Kind::Hit, GoreLogic::Settings{}, 2);
    CHECK(other[0].emitter.seed != usual[0].emitter.seed);
    CHECK(other[0].emitter.seed != other[1].emitter.seed);

    // (numbers out of their range, or not numbers, are brought back)
    const auto wild = GoreLogic::Normalized({.amount = 100.0f, .size = -3.0f});
    CHECK(Near(wild.amount, GoreLogic::MAX_AMOUNT));
    CHECK(Near(wild.size, GoreLogic::MIN_SIZE));
    CHECK(Near(GoreLogic::Normalized({.amount = std::nanf("")}).amount, 1.0f));
}

TEST("Gore: the way a blood effect points, turned up a little")
{
    const float along[3][3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
    const auto direction = GoreLogic::GetDirection(along);
    CHECK(Near(glm::length(direction), 1.0f));
    CHECK(direction.x > 0.9f);
    CHECK(direction.z > 0.1f);
    const float none[3][3] = {};
    CHECK(Near(GoreLogic::GetDirection(none).z, 1.0f));
    const float broken[3][3] = {{std::nanf(""), 0.0f, 0.0f}, {}, {}};
    CHECK(Near(GoreLogic::GetDirection(broken).z, 1.0f));
}

TEST("Gore: bursts are kept for their life, forgotten when the film goes back, and the oldest go first")
{
    GoreLogic::Clear();
    GoreLogic::Add({1, 2, 3}, {0, 0, 1}, GoreLogic::Kind::Hit, 5000);
    // (the same wound twice in one frame is one burst)
    GoreLogic::Add({1, 2, 3.5f}, {0, 0, 1}, GoreLogic::Kind::Hit, 5000);
    CHECK(GoreLogic::GetActive(5000).size() == 1);
    GoreLogic::Add({10, 2, 3}, {1, 0, 0}, GoreLogic::Kind::Fatal, 5100);
    auto active = GoreLogic::GetActive(5200);
    CHECK(active.size() == 2);
    CHECK(active[0].seed != active[1].seed);
    CHECK(active[1].kind == GoreLogic::Kind::Fatal);
    CHECK(Near(glm::length(active[1].direction), 1.0f));

    // (the film went back before both: they are forgotten)
    CHECK(GoreLogic::GetActive(4000).empty());
    GoreLogic::Clear();
    GoreLogic::Add({0, 0, 0}, {0, 0, 1}, GoreLogic::Kind::Hit, 5000);
    GoreLogic::Add({50, 0, 0}, {0, 0, 1}, GoreLogic::Kind::Hit, 5600);
    // (back to between them: the second is forgotten, the first stays)
    CHECK(GoreLogic::GetActive(5300).size() == 1);

    // (long over)
    GoreLogic::Clear();
    GoreLogic::Add({0, 0, 0}, {0, 0, 1}, GoreLogic::Kind::Hit, 1000);
    CHECK(GoreLogic::GetActive(1000 + GoreLogic::BURST_LIFE_MS - 1).size() == 1);
    CHECK(GoreLogic::GetActive(1000 + GoreLogic::BURST_LIFE_MS + 1).size() == 0);

    // (the most kept: the newest)
    GoreLogic::Clear();
    for (std::uint32_t i = 0; i < GoreLogic::MAX_BURSTS + 5; ++i)
        GoreLogic::Add({static_cast<float>(i) * 10.0f, 0, 0}, {0, 0, 1}, GoreLogic::Kind::Hit, 2000 + i);
    active = GoreLogic::GetActive(2100);
    CHECK(active.size() == GoreLogic::MAX_BURSTS);
    CHECK(Near(active.back().origin.x, static_cast<float>(GoreLogic::MAX_BURSTS + 4) * 10.0f));

    // (an effect's own size is the burst's, kept in a range)
    GoreLogic::Clear();
    GoreLogic::Add({0, 0, 0}, {0, 0, 1}, GoreLogic::Kind::Hit, 1000, 2.0f);
    GoreLogic::Add({40, 0, 0}, {0, 0, 1}, GoreLogic::Kind::Hit, 1000, 100.0f);
    active = GoreLogic::GetActive(1000);
    CHECK(active.size() == 2);
    CHECK(Near(active[0].scale, 2.0f));
    CHECK(Near(active[1].scale, 6.0f));

    // (a point that isn't one is no burst)
    GoreLogic::Clear();
    GoreLogic::Add({std::nanf(""), 0, 0}, {0, 0, 1}, GoreLogic::Kind::Hit, 1000);
    CHECK(GoreLogic::GetActive(1000).empty());
    GoreLogic::Clear();
}

TEST("Gore: turning it off throws the bursts away")
{
    GoreLogic::Set({.enabled = true, .keepGameBlood = true, .amount = 2.0f, .size = 1.5f});
    CHECK(GoreLogic::Get().enabled);
    CHECK(GoreLogic::IsEnabled());
    CHECK(GoreLogic::Get().keepGameBlood);
    CHECK(Near(GoreLogic::Get().amount, 2.0f));
    GoreLogic::Add({0, 0, 0}, {0, 0, 1}, GoreLogic::Kind::Hit, 1000);
    CHECK(GoreLogic::GetActive(1000).size() == 1);
    GoreLogic::Set({.enabled = false});
    CHECK(!GoreLogic::Get().enabled);
    CHECK(!GoreLogic::IsEnabled());
    CHECK(GoreLogic::GetActive(1000).empty());
}
