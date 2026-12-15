// Time of day: the sun (or the moon) and the sky that light the map, from the hour, the latitude and the day of the year.
// Included from LightingLab.inl after RtEnvironment.inl. Research: outputs\BO2-Time-Of-Day-Research\RESEARCH.md.
//
// - Sun position: declination (Cooper 1969) d = 23.45 deg sin(2 pi (284 + day) / 365), hour angle 15 deg per hour from
//   solar noon, sin(elevation) = sin(lat) sin(d) + cos(lat) cos(d) cos(h) (about 0.5 deg, fine for film). The moon
//   follows the opposite hour angle and declination, so it is up when the sun is down.
// - Sky: single scattering through a spherical atmosphere with Rayleigh, Mie and ozone (constants of Hillaire 2020,
//   "A Scalable and Production Ready Sky and Atmosphere Rendering Technique"; ozone is what keeps twilight blue), a
//   transmittance table (height x sun angle) as in that paper, and an isotropic multiple-scattering share. Computed on
//   the CPU on a worker thread into a 256 x 128 linear panorama (the same equirect mapping as an HDRI) whenever the hour
//   or a setting moves enough, so a time-lapse does not stall frames.
// - Units: the panorama is radiance for a sun of irradiance todSunIntensity outside the atmosphere; the sun reaching the
//   ground is that times its transmittance. They go to the shaders and the helper exactly like an HDRI with its sun
//   (sun colour = E / 3 pi, see UploadRtParams), so the sun, sky light, bounce light, reflections and the sky drawn in
//   the picture all change together.
// - Exposure: night is about a million times darker than noon. As the eye does (Lagarde and de Rousiers 2014, "Moving
//   Frostbite to PBR": follow the eye, not the camera), the exposure follows the light of the sky but only part way
//   (0.7 of each stop), up to the "night exposure" limit, so nights stay dark and lamps stay the brightest thing.
// - Night: the moon lights the sky and the map like a much weaker sun (real moonlight about 1/400,000 of sunlight, Jensen et
//   al. 2001), slightly blue to read as night (Jensen et al. 2000, scotopic blue shift), plus faint airglow.
#include <future>

struct RtTodState { glm::vec3 sunDir{0, 0, 1}, moonDir{0, 0, -1}, lightDir{0, 0, 1}, lightColor{1}; float sunElevation = 0, moonElevation = 0, skyLevel = 1; bool moon = false; };
struct RtTodKey { float hour, latitude, day, north, haze, intensity, sky, moon = 1.0f / 300.0f; bool operator==(const RtTodKey&) const = default; };
struct RtTodSky { RtTodKey key{}; std::vector<float> rgba; RtTodState state; };

ID3D11Texture2D* rtTodTex = nullptr; ID3D11ShaderResourceView* rtTodView = nullptr;
std::vector<float> rtTodLow(RT_ENV_LOW_W * RT_ENV_LOW_H * 4, 0.0f); std::uint32_t rtTodLowVer = 0;
RtTodState rtTodState; bool rtTodReady = false; RtTodKey rtTodShown{-1};
std::future<std::shared_ptr<RtTodSky>> rtTodJob;
constexpr UINT RT_TOD_W = 256, RT_TOD_H = 128;

float RtTodHour()   // the hour now: the start hour plus the time-lapse over the film's own time (stays put when paused, follows seeks)
{
    const double minutes = static_cast<double>(Components::Playback::GetTimelineTick()) / 60000.0;
    double h = std::fmod(static_cast<double>(rtSettings.todHour) + rtSettings.todRate * minutes, 24.0);
    return static_cast<float>(h < 0 ? h + 24 : h);
}

namespace RtAtmosphere
{
    // km, per km (Hillaire 2020, Table 1 / the UE sky atmosphere defaults)
    constexpr float ground = 6360.0f, top = 6460.0f, rayleighHeight = 8.0f, mieHeight = 1.2f;
    const glm::vec3 rayleighScatter(5.802e-3f, 13.558e-3f, 33.1e-3f), ozoneAbsorb(0.650e-3f, 1.881e-3f, 0.085e-3f);
    constexpr float mieScatter = 3.996e-3f, mieExtinct = 4.40e-3f, mieG = 0.8f;
    struct Medium { glm::vec3 scatterR; float scatterM; glm::vec3 extinction; };
    inline Medium At(float height, float haze)
    {
        const float r = std::exp(-height / rayleighHeight), m = std::exp(-height / mieHeight);
        const float ozone = std::max(0.0f, 1.0f - std::abs(height - 25.0f) / 15.0f);
        Medium s{rayleighScatter * r, mieScatter * haze * m, {}};
        s.extinction = s.scatterR + glm::vec3(mieExtinct * haze * m) + ozoneAbsorb * ozone;
        return s;
    }
    // distance from a point at radius r along direction cosine mu to the top of the atmosphere (or -1 if the ground is hit first)
    inline float ToTop(float r, float mu) { const float d = r * r * (mu * mu - 1) + top * top; return std::max(0.0f, -r * mu + std::sqrt(std::max(d, 0.0f))); }
    inline bool HitsGround(float r, float mu) { return mu < 0 && r * r * (mu * mu - 1) + ground * ground >= 0; }
    constexpr int TH = 64, TMU = 128;   // transmittance table: height (sqrt spacing) x cos(sun zenith)
    struct Table { std::vector<glm::vec3> t; float haze = -1; };
    inline glm::vec3 March(float r, float mu, float haze)
    {
        if (HitsGround(r, mu)) return glm::vec3(0);
        const float length = ToTop(r, mu); const int steps = 40; glm::vec3 depth(0);
        for (int i = 0; i < steps; ++i) {
            const float t = (i + 0.5f) * length / steps;
            const float h = std::sqrt(r * r + t * t + 2 * r * mu * t) - ground;
            depth += At(h, haze).extinction * (length / steps);
        }
        return glm::exp(-depth);
    }
    inline void Build(Table& table, float haze)
    {
        table.t.resize(TH * TMU); table.haze = haze;
        for (int y = 0; y < TH; ++y) for (int x = 0; x < TMU; ++x) {
            const float h = (top - ground) * (y / float(TH - 1)) * (y / float(TH - 1));
            const float mu = -1 + 2 * x / float(TMU - 1);
            table.t[y * TMU + x] = March(ground + h, mu, haze);
        }
    }
    inline glm::vec3 Transmittance(const Table& table, float r, float mu)
    {
        const float hy = std::sqrt(std::clamp((r - ground) / (top - ground), 0.0f, 1.0f)) * (TH - 1);
        const float mx = std::clamp((mu + 1) * 0.5f, 0.0f, 1.0f) * (TMU - 1);
        const int y0 = std::min(static_cast<int>(hy), TH - 2), x0 = std::min(static_cast<int>(mx), TMU - 2);
        const float fy = hy - y0, fx = mx - x0;
        const auto& t = table.t;
        return glm::mix(glm::mix(t[y0 * TMU + x0], t[y0 * TMU + x0 + 1], fx), glm::mix(t[(y0 + 1) * TMU + x0], t[(y0 + 1) * TMU + x0 + 1], fx), fy);
    }
    inline float PhaseR(float c) { return 3.0f / (16.0f * 3.14159265f) * (1 + c * c); }
    inline float PhaseM(float c) { const float g = mieG, k = 3.0f / (8.0f * 3.14159265f) * (1 - g * g) * (1 + c * c) / ((2 + g * g) * std::pow(std::max(1 + g * g - 2 * g * c, 1e-4f), 1.5f)); return k; }
    // radiance seen from the eye (height 0.2 km) along view, lit by lights of irradiance E from the given directions
    inline glm::vec3 Sky(const Table& table, const glm::vec3& view, const glm::vec3* light, const glm::vec3* irradiance, int lights, float haze)
    {
        const float r0 = ground + 0.2f;
        float mu = view.z;
        const bool ground_ = HitsGround(r0, mu);
        if (ground_) mu = std::max(mu, -0.02f);   // below the horizon: the haze at the horizon (the map hides the real ground)
        const float length = std::min(ToTop(r0, mu), 400.0f);
        const int steps = 16;
        glm::vec3 sum(0), depth(0);
        float cosine[2], pr[2], pm[2];
        for (int l = 0; l < lights; ++l) { cosine[l] = glm::dot(view, light[l]); pr[l] = PhaseR(cosine[l]); pm[l] = PhaseM(cosine[l]); }
        float prev = 0;
        for (int i = 0; i < steps; ++i) {
            const float t = length * std::pow((i + 0.5f) / steps, 2.0f);   // denser near the eye, where the air is thick
            const float dt = length * std::pow((i + 1.0f) / steps, 2.0f) - prev; prev += dt;
            const float r = std::sqrt(r0 * r0 + t * t + 2 * r0 * mu * t), h = r - ground;
            const auto medium = At(h, haze);
            const glm::vec3 view_t = glm::exp(-(depth + medium.extinction * dt * 0.5f));
            glm::vec3 in(0);
            for (int l = 0; l < lights; ++l) {
                const float sunMu = (r0 * light[l].z + t * cosine[l]) / r;   // cos of the light's zenith seen from the sample
                const glm::vec3 toLight = Transmittance(table, r, sunMu);
                // single scattering + an isotropic multiple-scattering share (Hillaire 2020 treats it as a second, isotropic
                // order; 0.35 of the total scattering lit by the light's mean transmittance at that height is a close fit for the day sky)
                const glm::vec3 single = (medium.scatterR * pr[l] + glm::vec3(medium.scatterM * pm[l])) * toLight;
                const glm::vec3 multi = (medium.scatterR + glm::vec3(medium.scatterM)) * (0.35f / (4 * 3.14159265f)) *
                                        Transmittance(table, r, std::max(sunMu, 0.0f) * 0.5f + 0.25f) * std::clamp(sunMu * 4.0f + 0.6f, 0.0f, 1.0f);
                in += (single + multi) * irradiance[l];
            }
            sum += view_t * in * dt;
            depth += medium.extinction * dt;
        }
        return sum;
    }
}

RtTodState RtTodSolve(const RtTodKey& k)
{
    RtTodState s;
    const float lat = glm::radians(k.latitude), north = glm::radians(k.north);
    const float decl = glm::radians(23.45f) * std::sin(2 * 3.14159265f * (284 + k.day) / 365.0f);
    auto place = [&](float hourAngle, float d) {
        const float sinEl = std::sin(lat) * std::sin(d) + std::cos(lat) * std::cos(d) * std::cos(hourAngle);
        const float el = std::asin(std::clamp(sinEl, -1.0f, 1.0f));
        // azimuth from north, clockwise (east = +90)
        const float az = std::atan2(std::sin(hourAngle), std::cos(hourAngle) * std::sin(lat) - std::tan(d) * std::cos(lat)) + 3.14159265f;
        const float a = az + north;   // the map's north: +y of the map, turned by the "north" setting
        return glm::vec3(std::sin(a) * std::cos(el), std::cos(a) * std::cos(el), std::sin(el));
    };
    const float h = glm::radians(15.0f * (k.hour - 12.0f));
    s.sunDir = place(h, decl);
    s.moonDir = place(h + 3.14159265f, -decl);
    s.sunElevation = glm::degrees(std::asin(s.sunDir.z)); s.moonElevation = glm::degrees(std::asin(s.moonDir.z));
    return s;
}

std::shared_ptr<RtTodSky> RtTodBuild(RtTodKey key)
{
    thread_local RtAtmosphere::Table table;   // (one per thread: the worker builds skies, the exposure solves its noon reference on the game thread)
    if (table.haze != key.haze) RtAtmosphere::Build(table, key.haze);
    auto out = std::make_shared<RtTodSky>(); out->key = key; out->state = RtTodSolve(key);
    auto& st = out->state;
    const float r0 = RtAtmosphere::ground + 0.2f;
    // the lights outside the atmosphere: the sun, and the moon. A real full moon is about 1/400,000 of the sun (Jensen et al. 2001),
    // about 19 stops: no exposure an eye-like curve allows shows a moonlit map then. As Frostbite does ("follow the eye, not the
    // camera", Lagarde and de Rousiers 2014) the range is compressed: the moon is a setting, 1/300 of the sun by default.
    const glm::vec3 sunE = glm::vec3(key.intensity), moonE = glm::vec3(key.intensity * key.moon) * glm::vec3(0.82f, 0.9f, 1.0f);
    glm::vec3 dirs[2] = {st.sunDir, st.moonDir}, irr[2] = {sunE, moonE};
    // what reaches the ground: the sun while it is up (to civil twilight, -6 deg), else the moon
    const glm::vec3 sunGround = RtAtmosphere::Transmittance(table, r0, st.sunDir.z) * sunE;
    const glm::vec3 moonGround = RtAtmosphere::Transmittance(table, r0, st.moonDir.z) * moonE;
    // the sun disc sinks through the horizon over about half a degree; below it the map is lit by the moon
    const float sunUp = std::clamp((st.sunElevation + 0.5f) / 1.0f, 0.0f, 1.0f), moonUp = std::clamp((st.moonElevation + 0.5f) / 1.0f, 0.0f, 1.0f);
    const float sunLum = glm::dot(sunGround * sunUp, glm::vec3(0.2126f, 0.7152f, 0.0722f)), moonLum = glm::dot(moonGround * moonUp, glm::vec3(0.2126f, 0.7152f, 0.0722f));
    st.moon = moonLum > sunLum;
    st.lightDir = st.moon ? st.moonDir : st.sunDir;
    st.lightColor = st.moon ? moonGround * moonUp : sunGround * sunUp;
    out->rgba.assign(RT_TOD_W * RT_TOD_H * 4, 0.0f);
    double level = 0; int levelN = 0;
    for (UINT y = 0; y < RT_TOD_H; ++y) {
        const float v = (y + 0.5f) / RT_TOD_H, el = (0.5f - v) * 3.14159265f;   // equirect: v = 0.5 - asin(z) / pi
        for (UINT x = 0; x < RT_TOD_W; ++x) {
            const float u = (x + 0.5f) / RT_TOD_W, yaw = (0.5f - u) * 6.283185307f;   // u = frac(0.5 - yaw / 2pi), rotation 0
            const glm::vec3 view(std::cos(el) * std::cos(yaw), std::cos(el) * std::sin(yaw), std::sin(el));
            glm::vec3 c = RtAtmosphere::Sky(table, view, dirs, irr, 2, key.haze) * key.sky;
            // airglow and starlight: the floor of the night sky (about 1e-9 of the sun's radiance scale), faintly green-blue
            c += glm::vec3(0.6f, 0.75f, 1.0f) * (key.intensity * 1.5e-9f) * (0.4f + 0.6f * std::max(view.z, 0.0f));
            if (view.z < 0) c *= std::max(0.15f, 1.0f + view.z * 4.0f);   // under the horizon: darker haze, as the ground's shade
            float* t = &out->rgba[(y * RT_TOD_W + x) * 4];
            t[0] = c.r; t[1] = c.g; t[2] = c.b; t[3] = 1.0f;
            if (view.z > 0) { level += glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f)) * view.z; ++levelN; }
        }
    }
    // how much light the scene gets now (cosine-weighted sky + the light on the ground), for the exposure
    st.skyLevel = static_cast<float>(levelN ? level / levelN * 2 * 3.14159265f : 0) + std::max(sunLum, moonLum) * 0.5f;
    return out;
}

// Once a frame before RtEnvironmentUpdate: start a rebuild when the hour or a setting moved, take a finished one.
void RtTodUpdate()
{
    if (!rtSettings.todEnabled) { rtTodReady = rtTodReady && rtTodView; return; }
    const RtTodKey key{RtTodHour(), rtSettings.todLatitude, rtSettings.todDay, rtSettings.todNorth, rtSettings.todHaze, rtSettings.todSunIntensity, rtSettings.todSkyStrength, rtSettings.todMoon};
    if (rtTodJob.valid() && rtTodJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const auto sky = rtTodJob.get();
        if (sky && !sky->rgba.empty()) {
            std::vector<std::uint16_t> half(sky->rgba.size());
            for (std::size_t i = 0; i < half.size(); ++i) half[i] = HdrImage::ToHalf(sky->rgba[i]);
            if (!rtTodTex) {
                D3D11_TEXTURE2D_DESC td{}; td.Width = RT_TOD_W; td.Height = RT_TOD_H; td.ArraySize = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
                if (FAILED(device->CreateTexture2D(&td, nullptr, &rtTodTex)) || FAILED(device->CreateShaderResourceView(rtTodTex, nullptr, &rtTodView))) { SafeRelease(rtTodView); SafeRelease(rtTodTex); }
            }
            if (rtTodTex) {
                context->UpdateSubresource(rtTodTex, 0, nullptr, half.data(), RT_TOD_W * 8, 0);
                context->GenerateMips(rtTodView);
                RtEnvDownsample(sky->rgba.data(), RT_TOD_W, RT_TOD_H, rtTodLow); ++rtTodLowVer;
                rtTodState = sky->state; rtTodShown = sky->key; rtTodReady = true;
            }
        }
    }
    // a new sky when the hour moved by more than 20 s of day time (about one frame of a fast time-lapse) or a setting changed
    const bool moved = std::abs(key.hour - rtTodShown.hour) > 20.0f / 3600.0f && std::abs(key.hour - rtTodShown.hour) < 23.99f;
    const bool other = key.latitude != rtTodShown.latitude || key.day != rtTodShown.day || key.north != rtTodShown.north ||
                       key.haze != rtTodShown.haze || key.intensity != rtTodShown.intensity || key.sky != rtTodShown.sky || key.moon != rtTodShown.moon;
    if ((moved || other || !rtTodReady) && !rtTodJob.valid()) rtTodJob = std::async(std::launch::async, RtTodBuild, key);
}

// The exposure the time of day adds (stops): follows the scene's light part way, as the eye adapts (0.7 of each stop),
// from noon (0) up to the night limit
float RtTodExposure()
{
    if (!rtSettings.todEnabled || !rtSettings.todAutoExposure || !rtTodReady) return 0.0f;
    static float noonLevel = -1, noonFor = -1;
    if (noonFor != rtSettings.todSunIntensity) {   // the reference: a clear noon at the same settings, solved once
        RtTodKey noon = rtTodShown; noon.hour = 12.5f; noon.latitude = 30; noon.day = 172; noon.haze = 1;
        noonLevel = RtTodBuild(noon)->state.skyLevel; noonFor = rtSettings.todSunIntensity;
    }
    const float stops = std::log2(std::max(noonLevel, 1e-9f) / std::max(rtTodState.skyLevel, 1e-9f));
    return std::clamp(0.7f * stops, 0.0f, rtSettings.todNightExposure);
}

void ReleaseRtTimeOfDay()
{
    if (rtTodJob.valid()) rtTodJob.wait();
    rtTodJob = {};
    SafeRelease(rtTodView); SafeRelease(rtTodTex); rtTodReady = false; rtTodShown = RtTodKey{-1};
}
