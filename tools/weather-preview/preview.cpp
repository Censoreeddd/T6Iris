// Runs the weather shader's pixel function on the CPU over a made-up scene and writes the picture, so the look of the weather
// can be seen without the game. The shader's text comes from core/src/Graphics/WeatherShader.hpp (translate.py makes C++ of
// it), its constants from WeatherMath::Build, as in the game; the scene is scene.hpp's.
//
//   preview --preset Rain --out rain.ppm [--seconds 12.5] [--sun 28] [--night] [--lamps] [--size 960x540]
//           [--set mist=0.5 ...] [--look yaw,pitch] [--cam x,y,z] [--cloud-test]
// The rain on the lens (lensrain.hlsl, the game's second pass) is drawn over the picture when lensRain is set:
//           preview --none --set lensRain=0.6 [--set lensSize=1] [--set lensSpeed=1]
// A person (boxes) can stand in the scene: --person x,y puts its feet there; the weather is told where its pelvis is (as the
// game tells it) unless --no-people; --viewmodel says the view is a first-person one (a gun and hands in front of it).
#include "StdInclude.hpp"

#include "Graphics/Weather.hpp"
#include "Graphics/WeatherMath.hpp"
#include "Graphics/WeatherPresets.hpp"

#include "hlsl_emu.hpp"
#include "scene.hpp"

#include "shader_gen.inc"
#include "lensrain_gen.inc"

using namespace IWXMVM::D3D11;

namespace
{
#define WEATHER_FIELDS(X)                                                                                              \
    X(amount) X(speed) X(wind) X(windYaw) X(size) X(streak) X(sway) X(opacity) X(glow) X(dim) X(lift) X(mist)         \
    X(overcast) X(shelter) X(lightning) X(lightningEvery) X(boltYaw) X(boltSpread) X(wetness) X(puddles) X(splashes) \
    X(cover) X(clouds) X(cloudDark) X(turbulence) X(reflections) X(lensRain) X(lensSize) X(lensSpeed)    \
    WEATHER_EXTRA_FIELDS(X)
#ifndef WEATHER_EXTRA_FIELDS
#define WEATHER_EXTRA_FIELDS(X)
#endif

    bool SetField(Weather& w, const std::string& name, float value)
    {
#define X(f)                                                                                                           \
    if (name == #f)                                                                                                    \
    {                                                                                                                  \
        w.f = value;                                                                                                   \
        return true;                                                                                                   \
    }
        WEATHER_FIELDS(X)
#undef X
        if (name == "colorR") { w.color.x = value; return true; }
        if (name == "colorG") { w.color.y = value; return true; }
        if (name == "colorB") { w.color.z = value; return true; }
        if (name == "mistR") { w.mistColor.x = value; return true; }
        if (name == "mistG") { w.mistColor.y = value; return true; }
        if (name == "mistB") { w.mistColor.z = value; return true; }
        if (name == "coverR") { w.coverColor.x = value; return true; }
        if (name == "coverG") { w.coverColor.y = value; return true; }
        if (name == "coverB") { w.coverColor.z = value; return true; }
        if (name == "round") { w.round = value != 0.0f; return true; }
        return false;
    }
}  // namespace

int main(int argc, char** argv)
{
    static_assert(sizeof(WeatherMath::Constants) == size_t(hs::CBUFFER_BYTES),
                  "the shader's constant buffer and WeatherMath::Constants differ in size");
    static_assert(sizeof(WeatherMath::LensRainConstants) == size_t(lr::CBUFFER_BYTES),
                  "the lens rain's constant buffer and WeatherMath::LensRainConstants differ in size");
    std::string presetName = "Rain", out = "preview.ppm";
    double seconds = 12.5;
    float sun = 28.0f;
    bool night = false, lamps = false;
    int sceneKind = 1;
    int W = 960, H = 540;
    float yaw = 0.0f, pitch = -4.0f;
    glm::vec3 camPos{0.0f, 0.0f, 64.0f};
    std::vector<std::pair<std::string, float>> sets;
    float fov = 75.0f;
    bool noWeather = false, scanFlash = false;
    bool person = false, tellPeople = true, viewmodel = false;
    glm::vec2 personAt{0.0f};
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--preset") presetName = next();
        else if (a == "--out") out = next();
        else if (a == "--seconds") seconds = std::stod(next());
        else if (a == "--sun") sun = std::stof(next());
        else if (a == "--night") night = true;
        else if (a == "--lamps") lamps = true;
        else if (a == "--scene") sceneKind = next() == "street" ? 0 : 1;
        else if (a == "--none") noWeather = true;
        else if (a == "--scan-flash") scanFlash = true;
        else if (a == "--person") { person = true; std::sscanf(next().c_str(), "%f,%f", &personAt.x, &personAt.y); }
        else if (a == "--no-people") tellPeople = false;
        else if (a == "--viewmodel") viewmodel = true;
        else if (a == "--fov") fov = std::stof(next());
        else if (a == "--size") std::sscanf(next().c_str(), "%dx%d", &W, &H);
        else if (a == "--look") std::sscanf(next().c_str(), "%f,%f", &yaw, &pitch);
        else if (a == "--cam") std::sscanf(next().c_str(), "%f,%f,%f", &camPos.x, &camPos.y, &camPos.z);
        else if (a == "--set")
        {
            const std::string kv = next();
            const auto eq = kv.find('=');
            if (eq != std::string::npos)
                sets.emplace_back(kv.substr(0, eq), std::stof(kv.substr(eq + 1)));
        }
    }

    Weather weather;
    bool found = false;
    for (const auto& p : Presets::All())
        if (presetName == p.name)
        {
            weather = p.values;
            found = true;
        }
    if (!found && presetName != "None")
    {
        std::fprintf(stderr, "no such preset: %s\n", presetName.c_str());
        return 1;
    }
    for (const auto& [name, value] : sets)
        if (!SetField(weather, name, value))
            std::fprintf(stderr, "no such setting: %s\n", name.c_str());
    if (noWeather)
        weather = Weather{};

    if (scanFlash)
    {
        // when the lightning is brightest (the strikes of the first minute)
        double last = -10.0;
        for (double t = 0.0; t < 60.0; t += 0.02)
        {
            const auto n = WeatherMath::LightningAt(t, weather.lightningEvery, weather.boltYaw, weather.boltSpread);
            if (n.flash > 0.55f && t - last > 0.4)
            {
                std::printf("t=%.2f flash=%.2f bolt=%.2f azimuth=%.2f seed=%.2f\n", t, n.flash, n.bolt, n.azimuth, n.seed);
                last = t;
            }
        }
        return 0;
    }
    // the camera
    const float yawR = yaw * 3.14159265f / 180.0f, pitchR = pitch * 3.14159265f / 180.0f;
    const glm::vec3 fwd(std::cos(pitchR) * std::cos(yawR), std::cos(pitchR) * std::sin(yawR), std::sin(pitchR));
    const glm::vec3 lft = glm::normalize(glm::cross(glm::vec3(0, 0, 1), fwd));
    const glm::vec3 upv = glm::cross(fwd, lft);
    const float tanX = std::tan(fov * 0.5f * 3.14159265f / 180.0f);
    const float tanY = tanX * float(H) / float(W);
    SceneCamera cam;
    cam.pos = float3(camPos.x, camPos.y, camPos.z);
    cam.forward = float3(fwd.x, fwd.y, fwd.z);
    cam.left = float3(lft.x, lft.y, lft.z);
    cam.up = float3(upv.x, upv.y, upv.z);
    cam.tanX = tanX;
    cam.tanY = tanY;

    // the light of the scene: day, an overcast day (the weather's overcast dims and greys it already) or night
    SceneLook look;
    look.sunElevation = night ? -20.0f : sun;
    if (night)
    {
        look.skyHorizon = float3(0.05f, 0.06f, 0.1f);
        look.skyZenith = float3(0.01f, 0.015f, 0.04f);
        look.ambient = 0.07f;
        look.lamps = true;
        look.windowsLit = true;
    }
    else if (weather.overcast > 0.0f || weather.mist > 0.3f)
    {
        // the game under an overcast sky lights the world flatter and greyer; the scene stands in for that
        const float o = std::min(1.0f, std::max(weather.overcast, weather.mist * 0.5f));
        look.skyHorizon = float3(0.78f, 0.84f, 0.92f) * (1.0f - o) + float3(0.64f, 0.67f, 0.71f) * o;
        look.skyZenith = float3(0.28f, 0.50f, 0.86f) * (1.0f - o) + float3(0.5f, 0.54f, 0.6f) * o;
        look.sunLight = 1.0f - 0.75f * o;
        look.ambient = 0.42f + 0.05f * o;
    }
    look.lamps = lamps || night;
    look.kind = sceneKind;
    look.person = person;
    look.personAt = float3(personAt.x, personAt.y, 0.0f);
    const Scene scene = RenderScene(cam, look, W, H);

    // the constants as the game's pass builds them
    WeatherMath::Camera wcam;
    wcam.position = camPos;
    wcam.axis = glm::mat3(fwd, lft, upv);
    wcam.tanHalfFovX = tanX;
    wcam.tanHalfFovY = tanY;
    WeatherMath::Frame frame;
    frame.width = float(W);
    frame.height = float(H);
    frame.zNear = 4.0f;
    frame.depthMode = 2;
    frame.seconds = seconds;
    frame.viewmodel = viewmodel;
    std::vector<glm::vec3> people;
    if (person && tellPeople)
        people.push_back(glm::vec3(personAt.x, personAt.y, 36.0f));
    const auto constants = WeatherMath::Build(weather, wcam, frame, people);
    hs::load_constants(&constants);
    hs::frame.rgba = scene.frame.data();
    hs::frame.w = W;
    hs::frame.h = H;
    hs::depthBuffer.r = scene.depth.data();
    hs::depthBuffer.w = W;
    hs::depthBuffer.h = H;

    // the weather's picture in floats, so the lens rain can be drawn over it as it is in the game (after the weather)
    std::vector<float> shown(size_t(W) * H * 4);
#pragma omp parallel for schedule(dynamic, 4)
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
        {
            hs::VS_OUTPUT in;
            in.uv = float2((x + 0.5f) / W, (y + 0.5f) / H);
            const size_t k = (size_t(y) * W + x) * 4;
            const float4 c = WeatherMath::Active(weather)
                                 ? hs::weather(in)
                                 : float4(scene.frame[k + 0], scene.frame[k + 1], scene.frame[k + 2], 1.0f);
            shown[k + 0] = std::min(1.0f, std::max(0.0f, c.x));
            shown[k + 1] = std::min(1.0f, std::max(0.0f, c.y));
            shown[k + 2] = std::min(1.0f, std::max(0.0f, c.z));
            shown[k + 3] = 1.0f;
        }
    if (WeatherMath::LensRainActive(weather))
    {
        const auto lens = WeatherMath::BuildLensRain(weather, float(W), float(H), seconds, true);
        lr::load_constants(&lens);
        std::vector<float> lensed(shown.size());
        lr::frame.rgba = shown.data();
        lr::frame.w = W;
        lr::frame.h = H;
        lr::soft.rgba = shown.data();
        lr::soft.w = W;
        lr::soft.h = H;
        lr::soft.buildMips();
#pragma omp parallel for schedule(dynamic, 4)
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
            {
                lr::VS_OUTPUT in;
                in.uv = float2((x + 0.5f) / W, (y + 0.5f) / H);
                const float4 c = lr::lensRain(in);
                const size_t k = (size_t(y) * W + x) * 4;
                lensed[k + 0] = c.x;
                lensed[k + 1] = c.y;
                lensed[k + 2] = c.z;
                lensed[k + 3] = 1.0f;
            }
        shown = lensed;
    }
    std::vector<unsigned char> image(size_t(W) * H * 3);
    for (size_t i = 0; i < size_t(W) * H; ++i)
        for (int c = 0; c < 3; ++c)
            image[i * 3 + c] = (unsigned char)(std::min(1.0f, std::max(0.0f, shown[i * 4 + c])) * 255.0f + 0.5f);
    FILE* f = std::fopen(out.c_str(), "wb");
    std::fprintf(f, "P6\n%d %d\n255\n", W, H);
    std::fwrite(image.data(), 1, image.size(), f);
    std::fclose(f);
    return 0;
}
