#include "StdInclude.hpp"
#include "Test.hpp"

#include "Graphics/WeatherMath.hpp"

using namespace IWXMVM::D3D11;
using namespace IWXMVM::D3D11::WeatherMath;

// What the weather's pass is fed (Graphics/WeatherMath.hpp): the lightning's strikes and bolt, and the constants

namespace
{
    Weather StormWeather()
    {
        Weather weather;
        weather.amount = 3.0f;
        weather.speed = 600.0f;
        weather.lightning = 0.8f;
        weather.lightningEvery = 7.0f;
        weather.clouds = 1.0f;
        return weather;
    }

    Camera LookingAlongX()
    {
        Camera camera;
        camera.position = {10.0f, 20.0f, 30.0f};
        camera.axis = glm::mat3(glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1));
        camera.tanHalfFovX = 1.0f;
        camera.tanHalfFovY = 0.5625f;
        return camera;
    }
}  // namespace

TEST("a bolt is the same for the same seed and different for another")
{
    const auto a = MakeBolt(0.37f);
    const auto b = MakeBolt(0.37f);
    const auto c = MakeBolt(0.38f);
    bool same = true;
    bool differs = false;
    for (int i = 0; i < BOLT_SEGMENTS; ++i)
        for (int k = 0; k < 4; ++k)
        {
            same = same && a[i][k] == b[i][k];
            differs = differs || a[i][k] != c[i][k];
        }
    CHECK(same);
    CHECK(differs);
}

TEST("a bolt's main channel is joined end to end and runs from the cloud down to the ground")
{
    for (float seed = 0.0f; seed < 1.0f; seed += 0.07f)
    {
        const auto bolt = MakeBolt(seed);
        for (int i = 0; i + 1 < BOLT_MAIN; ++i)
        {
            CHECK_NEAR(bolt[i][2], bolt[i + 1][0], 0.00001f);
            CHECK_NEAR(bolt[i][3], bolt[i + 1][1], 0.00001f);
            CHECK(bolt[i][3] < bolt[i][1]);
        }
        CHECK(bolt[0][1] > 0.3f && bolt[0][1] < 0.6f);
        CHECK(bolt[BOLT_MAIN - 1][3] < 0.0f);
        // (it stays within a hand's width of the view's middle: a bolt that wandered off would leave the sky)
        for (int i = 0; i < BOLT_MAIN; ++i)
            CHECK(std::fabs(bolt[i][0]) < 0.45f);
    }
}

TEST("a branch leaves a vertex of the main channel, goes down and is joined end to end")
{
    for (float seed = 0.0f; seed < 1.0f; seed += 0.11f)
    {
        const auto bolt = MakeBolt(seed);
        for (int b = 0; b < BOLT_BRANCHES; ++b)
        {
            const auto& first = bolt[BOLT_MAIN + b * BOLT_BRANCH_STEPS];
            bool onMain = false;
            for (int i = 0; i < BOLT_MAIN; ++i)
                onMain = onMain || (std::fabs(bolt[i][0] - first[0]) < 0.00001f && std::fabs(bolt[i][1] - first[1]) < 0.00001f);
            CHECK(onMain);
            for (int k = 0; k + 1 < BOLT_BRANCH_STEPS; ++k)
            {
                const auto& now = bolt[BOLT_MAIN + b * BOLT_BRANCH_STEPS + k];
                const auto& next = bolt[BOLT_MAIN + b * BOLT_BRANCH_STEPS + k + 1];
                CHECK_NEAR(now[2], next[0], 0.00001f);
                CHECK_NEAR(now[3], next[1], 0.00001f);
                CHECK(now[3] < now[1]);
            }
        }
    }
}

TEST("lightning comes in strikes with quiet between, brightest at the first flicker")
{
    int lit = 0;
    int dark = 0;
    float brightest = 0.0f;
    for (double t = 0.0; t < 120.0; t += 0.004)
    {
        const auto now = LightningAt(t, 8.0f, 0.0f, 70.0f);
        CHECK(now.flash >= 0.0f && now.flash <= 1.0f);
        CHECK(now.bolt <= now.flash + 0.00001f);
        (now.flash > 0.01f ? lit : dark)++;
        brightest = std::max(brightest, now.flash);
    }
    CHECK(lit > 0);
    CHECK(dark > lit * 5);
    CHECK(brightest > 0.8f && brightest <= 1.0f);
}

TEST("lightning is of the film's time: the same moment is the same strike")
{
    for (double t = 0.0; t < 60.0; t += 0.37)
    {
        const auto a = LightningAt(t, 7.0f, 90.0f, 40.0f);
        const auto b = LightningAt(t, 7.0f, 90.0f, 40.0f);
        CHECK(a.flash == b.flash && a.bolt == b.bolt && a.azimuth == b.azimuth && a.seed == b.seed);
    }
}

TEST("a strike's bolt is in the arc it was given")
{
    for (double t = 0.0; t < 300.0; t += 0.02)
    {
        const auto now = LightningAt(t, 6.0f, 100.0f, 40.0f);
        if (now.flash > 0.0f)
        {
            const float degrees = glm::degrees(now.azimuth);
            CHECK(degrees >= 100.0f - 20.0f - 0.01f && degrees <= 100.0f + 20.0f + 0.01f);
        }
    }
}

TEST("only streaks of rain are rain; the weather is active when anything is on")
{
    Weather weather;
    CHECK(!Active(weather));
    CHECK(!IsRain(weather));
    weather.amount = 2.0f;
    weather.speed = 500.0f;
    CHECK(Active(weather) && IsRain(weather));
    weather.round = true;
    CHECK(!IsRain(weather));
    weather = Weather{};
    weather.clouds = 0.5f;
    CHECK(Active(weather));
    weather = Weather{};
    weather.mist = 1.0f;
    CHECK(Active(weather));
    weather = Weather{};
    weather.puddles = 0.5f;
    CHECK(Active(weather));
}

TEST("the constants carry the sky, the billows and the strike")
{
    auto weather = StormWeather();
    weather.cloudDark = 0.4f;
    weather.turbulence = 0.6f;
    weather.wind = 200.0f;
    weather.windYaw = 0.0f;
    Frame frame;
    frame.seconds = 12.0;
    // a time when it strikes: find one
    double strikeAt = -1.0;
    for (double t = 0.0; t < 100.0 && strikeAt < 0.0; t += 0.01)
        if (LightningAt(t, weather.lightningEvery, weather.boltYaw, weather.boltSpread).bolt > 0.5f)
            strikeAt = t;
    CHECK(strikeAt >= 0.0);
    frame.seconds = strikeAt;
    const auto constants = Build(weather, LookingAlongX(), frame, {});
    CHECK_NEAR(constants.clouds[0], 1.0f, 0.00001f);
    CHECK_NEAR(constants.clouds[1], 0.4f, 0.00001f);
    CHECK_NEAR(constants.dust[0], 0.6f, 0.00001f);
    // (the wind blows along +x, so what it carries has moved to -x in the pattern's own coordinates)
    CHECK(constants.clouds[2] < 0.0f && constants.dust[1] < 0.0f);
    CHECK(constants.flash[0] > 0.3f);
    CHECK(constants.bolt[2] > 0.3f);
    // the light comes from the bolt's side and a way up, a unit vector
    const float length = std::sqrt(constants.flashDir[0] * constants.flashDir[0] + constants.flashDir[1] * constants.flashDir[1] +
                                   constants.flashDir[2] * constants.flashDir[2]);
    CHECK_NEAR(length, 1.0f, 0.0001f);
    CHECK(constants.flashDir[2] > 0.0f);
    CHECK_NEAR(constants.boltPlane[0] * constants.boltPlane[0] + constants.boltPlane[1] * constants.boltPlane[1], 1.0f, 0.0001f);
    // the bolt's lines were filled
    float reach = 0.0f;
    for (int i = 0; i < BOLT_SEGMENTS; ++i)
        reach = std::max(reach, std::fabs(constants.boltSeg[i][1]));
    CHECK(reach > 0.3f);
}

TEST("with no strike the bolt and the light are off")
{
    auto weather = StormWeather();
    weather.lightning = 0.0f;
    Frame frame;
    const auto constants = Build(weather, LookingAlongX(), frame, {});
    CHECK(constants.flash[0] == 0.0f);
    CHECK(constants.bolt[2] == 0.0f);
}

TEST("lightning goes with rain only")
{
    auto weather = StormWeather();
    weather.round = true;
    double strikeAt = 0.0;
    for (double t = 0.0; t < 100.0; t += 0.01)
        if (LightningAt(t, weather.lightningEvery, weather.boltYaw, weather.boltSpread).flash > 0.5f)
        {
            strikeAt = t;
            break;
        }
    Frame frame;
    frame.seconds = strikeAt;
    const auto constants = Build(weather, LookingAlongX(), frame, {});
    CHECK(constants.flash[0] == 0.0f);
}

TEST("the camera's axes and the picture's size land in the constants")
{
    Frame frame;
    frame.width = 1600.0f;
    frame.height = 900.0f;
    frame.zNear = 4.0f;
    frame.depthMode = 2;
    const auto constants = Build(StormWeather(), LookingAlongX(), frame, {});
    CHECK_NEAR(constants.forward[0], 1.0f, 0.00001f);
    CHECK_NEAR(constants.left[1], 1.0f, 0.00001f);
    CHECK_NEAR(constants.up[2], 1.0f, 0.00001f);
    CHECK_NEAR(constants.pixel[0], 1.0f / 1600.0f, 0.0000001f);
    CHECK_NEAR(constants.pixel[1], 1.0f / 900.0f, 0.0000001f);
    CHECK_NEAR(constants.depthMode, 2.0f, 0.0f);
    CHECK_NEAR(constants.camPos[2], 30.0f, 0.0f);
}

TEST("the constants are as big as the shader's constant buffer wants: a whole number of registers")
{
    CHECK(sizeof(Constants) % 16 == 0);
    // (the shader's cbuffer, counted in 16-byte registers: see weather.hlsl; tools/weather-preview checks it exactly)
    CHECK(sizeof(Constants) / 16 == 109);
}
