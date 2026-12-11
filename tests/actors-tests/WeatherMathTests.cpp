#include "StdInclude.hpp"
#include "Test.hpp"

#include <cstring>
#include <string>

#include "Graphics/WeatherMath.hpp"
#include "Graphics/WeatherPresets.hpp"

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

TEST("the glass is dry unless there is rain on the lens")
{
    Weather weather;
    CHECK(!LensRainActive(weather));
    // (the rest of the weather doesn't wet the lens: it is a setting of its own)
    weather.amount = 3.0f;
    weather.mist = 1.0f;
    weather.wetness = 1.0f;
    CHECK(!LensRainActive(weather));
    weather.lensRain = 0.3f;
    CHECK(LensRainActive(weather));
    // (and it needs none of the rest)
    CHECK(LensRainActive([] {
        Weather onlyThat;
        onlyThat.lensRain = 0.01f;
        return onlyThat;
    }()));
}

TEST("the lens rain's constants carry the picture's shape, the film's time and the settings")
{
    Weather weather;
    weather.lensRain = 0.6f;
    weather.lensSize = 1.5f;
    weather.lensSpeed = 2.0f;
    const auto constants = BuildLensRain(weather, 1600.0f, 900.0f, 12.5, true);
    CHECK_NEAR(constants.pixel[0], 1.0f / 1600.0f, 0.0000001f);
    CHECK_NEAR(constants.pixel[1], 1.0f / 900.0f, 0.0000001f);
    CHECK_NEAR(constants.aspect, 1600.0f / 900.0f, 0.00001f);
    CHECK_NEAR(constants.time, 12.5f, 0.0f);
    CHECK_NEAR(constants.amount, 0.6f, 0.0f);
    CHECK_NEAR(constants.size, 1.5f, 0.0f);
    CHECK_NEAR(constants.speed, 2.0f, 0.0f);
    CHECK(constants.hasMips == 1.0f);
    CHECK(BuildLensRain(weather, 1600.0f, 900.0f, 12.5, false).hasMips == 0.0f);
    // (the same moment of the film gives the same drops)
    const auto again = BuildLensRain(weather, 1600.0f, 900.0f, 12.5, true);
    CHECK(std::memcmp(&constants, &again, sizeof(constants)) == 0);
}

TEST("the lens rain's settings are kept to what the shader can draw")
{
    Weather weather;
    weather.lensRain = 7.0f;
    weather.lensSize = 0.0f;
    weather.lensSpeed = -3.0f;
    auto constants = BuildLensRain(weather, 1920.0f, 1080.0f, 1.0, true);
    CHECK_NEAR(constants.amount, 1.0f, 0.0f);
    CHECK(constants.size >= 0.25f);
    CHECK(constants.speed >= 0.0f);
    weather.lensSize = 100.0f;
    weather.lensSpeed = 100.0f;
    constants = BuildLensRain(weather, 1920.0f, 1080.0f, 1.0, true);
    CHECK(constants.size <= 4.0f);
    CHECK(constants.speed <= 4.0f);
    // (a size of nothing at all, as a frame of none, makes no division by nothing)
    constants = BuildLensRain(weather, 0.0f, 0.0f, 1.0, true);
    CHECK(std::isfinite(constants.pixel[0]) && std::isfinite(constants.pixel[1]) && std::isfinite(constants.aspect));
}

TEST("the film's time starts the drops at nothing and never runs them backwards or off the end of a float")
{
    Weather weather;
    weather.lensRain = 0.5f;
    CHECK(BuildLensRain(weather, 1920.0f, 1080.0f, -5.0, true).time == 0.0f);
    const auto late = BuildLensRain(weather, 1920.0f, 1080.0f, 1.0e9, true);
    CHECK(late.time >= 0.0f && late.time < 86400.0f);
}

TEST("the lens rain's constants are the shader's constant buffer's size: three registers")
{
    CHECK(sizeof(LensRainConstants) == 48);
}

TEST("rain and storms start with some rain on the lens, the other kinds of weather with a dry one")
{
    int wet = 0;
    for (const auto& preset : Presets::All())
    {
        const std::string name = preset.name;
        if (name == "Rain" || name == "Storm")
        {
            CHECK(LensRainActive(preset.values));
            CHECK(preset.values.lensRain <= 1.0f);
            ++wet;
        }
        else
            CHECK(!LensRainActive(preset.values));
        // (the size and the speed are never left at nothing: that would take the drops away or stop the big ones)
        CHECK(preset.values.lensSize > 0.0f);
        CHECK(preset.values.lensSpeed > 0.0f);
    }
    CHECK(wet == 2);
}

TEST("the people are handed to the shader, with whether the view is a first-person one")
{
    Weather weather;
    weather.cover = 0.6f;
    const std::vector<glm::vec3> people = {{100.0f, 200.0f, 36.0f}, {-40.0f, 5.0f, 30.0f}};
    Frame frame;
    // (not a first-person view unless it is said to be: the ground's cover goes right up to what is filmed close)
    CHECK(!frame.viewmodel);
    auto constants = Build(weather, LookingAlongX(), frame, people);
    CHECK(constants.peopleInfo[0] == 2.0f);
    CHECK(constants.peopleInfo[1] == 0.0f);
    CHECK(constants.people[0][0] == 100.0f && constants.people[0][1] == 200.0f && constants.people[0][2] == 36.0f);
    CHECK(constants.people[1][0] == -40.0f);
    frame.viewmodel = true;
    constants = Build(weather, LookingAlongX(), frame, people);
    CHECK(constants.peopleInfo[1] == 1.0f);
    // (none given: none, and the view's kind is still told)
    constants = Build(weather, LookingAlongX(), frame, {});
    CHECK(constants.peopleInfo[0] == 0.0f);
    CHECK(constants.peopleInfo[1] == 1.0f);
}

TEST("no more people than the shader has room for are handed to it, and of a crowd the nearest ones")
{
    Weather weather;
    weather.cover = 0.6f;
    // (the camera is at 10, 20, 30; the crowd goes from near it to far, the farthest first)
    std::vector<glm::vec3> crowd;
    for (int i = 0; i < 40; ++i)
        crowd.emplace_back(10.0f + static_cast<float>(40 - i) * 5.0f, 20.0f, 30.0f);
    const auto constants = Build(weather, LookingAlongX(), Frame{}, crowd);
    CHECK(constants.peopleInfo[0] == static_cast<float>(MAX_PEOPLE));
    // the 16 nearest are 5 to 80 units off in x: none of the farther ones (past 80) are in it
    float farthest = 0.0f;
    for (std::size_t i = 0; i < MAX_PEOPLE; ++i)
        farthest = std::max(farthest, constants.people[i][0] - 10.0f);
    CHECK_NEAR(farthest, 80.0f, 0.001f);
    // (and a smaller crowd goes as it is)
    crowd.resize(3);
    const auto few = Build(weather, LookingAlongX(), Frame{}, crowd);
    CHECK(few.peopleInfo[0] == 3.0f);
}
