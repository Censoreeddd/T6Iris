// Lighting environment: the distant radiance that rays leaving the map see (diffuse sky light, reflections of the sky, fog scattering).
// Source, in this order of priority:
//   1. an HDRI loaded for the lighting (request rt_hdri)                              -> mode 1 (linear HDR)
//   2. the editor's Sky Replace image, while it is on (same rotation / exposure / tint as the sky that is drawn) -> mode 1 (HDR) or 2 (LDR, display-encoded)
//   3. a panorama LEARNED from the sky pixels of the game's own frame (any map's real skybox, filled in as the camera looks around) -> mode 3 (linear)
//   otherwise nothing: the flat sky colour.
// All modes use Sky Replace's equirect mapping: u = frac(0.5 - (atan2(y,x) + rotation) / 2pi), v = 0.5 - asin(z) / pi. (v733: an HDRI can also be tilted, rtEnvMatrix.)
// A small linear copy (64 x 32) of the active environment is kept for the DXR helper (rtEnvLow, rtEnvVersion).
constexpr UINT RT_ENV_LOW_W = 64, RT_ENV_LOW_H = 32;
ID3D11ShaderResourceView* rtEnvironmentView = nullptr;   // the ACTIVE environment texture bound at t14 (not owned); null = none
ID3D11SamplerState* rtEnvironmentSampler = nullptr;
ID3D11ShaderResourceView* rtHdriView = nullptr; std::filesystem::path rtEnvironmentLoaded;   // owned: the lighting HDRI
ID3D11Texture2D* rtLearnTex = nullptr; ID3D11ShaderResourceView* rtLearnView = nullptr;       // owned: the learned sky panorama
bool rtEnvironmentHistoryReset = false;
int rtEnvMode = 0;                       // 0 none, 1 linear HDR texture, 2 LDR display-encoded texture, 3 learned (linear)
float rtEnvRotation = 0.0f;              // radians
glm::vec3 rtEnvTint{1.0f}; float rtEnvScale = 1.0f;   // exposure * brightness, and the tint
std::vector<float> rtEnvLow(RT_ENV_LOW_W * RT_ENV_LOW_H * 4, 0.0f), rtHdriLow(RT_ENV_LOW_W * RT_ENV_LOW_H * 4, 0.0f), rtSkyLow(RT_ENV_LOW_W * RT_ENV_LOW_H * 4, 0.0f), rtLearnLow(RT_ENV_LOW_W * RT_ENV_LOW_H * 4, 0.0f);   // linear RGBA copies for the helper
std::uint32_t rtHdriLowVer = 0, rtSkyLowVer = 0, rtLearnLowVer = 0, rtEnvLowVerSeen = 0; const std::vector<float>* rtEnvLowSeen = nullptr;
std::uint32_t rtEnvVersion = 0; std::string rtSkyLowFor;   // rtSkyLowFor: the Sky Replace image the low copy was built from
extern ID3D11ShaderResourceView* rtTodView; extern bool rtTodReady; extern std::vector<float> rtTodLow; extern std::uint32_t rtTodLowVer;   // (RtTimeOfDay.inl)

float EnvHalf(std::uint16_t h)
{
    const std::uint32_t sign = (h & 0x8000u) << 16, exp = (h >> 10) & 0x1f, mant = h & 0x3ff; std::uint32_t bits;
    if (exp == 0) bits = sign; else if (exp == 31) bits = sign | 0x7f800000u | (mant << 13); else bits = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    float f; std::memcpy(&f, &bits, 4); return exp == 0 ? 0.0f : f;
}

void EnsureEnvironmentSampler()
{
    if (rtEnvironmentSampler) return;
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    device->CreateSamplerState(&sd, &rtEnvironmentSampler);
}

void ReleaseRtEnvironment()
{
    SafeRelease(rtHdriView); SafeRelease(rtLearnView); SafeRelease(rtLearnTex); SafeRelease(rtEnvironmentSampler);
    rtEnvironmentView = nullptr; rtEnvironmentLoaded.clear(); rtEnvMode = 0; rtSkyLowFor.clear();
}

// Box-averages an equirect image of linear RGBA floats (width x height) into the 64 x 32 helper copy.
void RtEnvDownsample(const float* rgba, UINT width, UINT height, std::vector<float>& low)
{
    std::fill(low.begin(), low.end(), 0.0f);
    for (UINT y = 0; y < RT_ENV_LOW_H; ++y)
        for (UINT x = 0; x < RT_ENV_LOW_W; ++x) {
            const UINT x0 = x * width / RT_ENV_LOW_W, x1 = std::max(x0 + 1, (x + 1) * width / RT_ENV_LOW_W);
            const UINT y0 = y * height / RT_ENV_LOW_H, y1 = std::max(y0 + 1, (y + 1) * height / RT_ENV_LOW_H);
            double sum[3]{}; unsigned n = 0;
            const UINT sx = 1, sy = 1;   // every texel of the block (a true average: sparse taps missed or caught small bright lamps and stars)
            for (UINT yy = y0; yy < y1; yy += sy) for (UINT xx = x0; xx < x1; xx += sx) {
                const float* p = rgba + (static_cast<std::size_t>(yy) * width + xx) * 4;
                for (int k = 0; k < 3; ++k) sum[k] += std::min(p[k], 64.0f);   // clamp the sun disc: one hot texel must not light the whole map
                ++n;
            }
            float* o = &low[(static_cast<std::size_t>(y) * RT_ENV_LOW_W + x) * 4];
            for (int k = 0; k < 3; ++k) o[k] = n ? static_cast<float>(sum[k] / n) : 0.0f;
            o[3] = 1.0f;
        }
}

// (v733) The panorama can be turned any way. Its turn about the up axis is the HDRI rotation it has always had (applied first); then a rotation about Y and one about X.
// RtEnvTilt is those last two: the matrix that takes a direction, already turned about the up axis, to where the panorama is looked up. rtEnvMatrix is all three: world
// direction to panorama direction, the rows the lab shader uses (RtParams envRow0..2; HDRIs only have the tilt).
glm::mat3 RtEnvTilt(float xDegrees, float yDegrees)
{
    const float x = glm::radians(xDegrees), y = glm::radians(yDegrees);
    const float cx = std::cos(x), sx = std::sin(x), cy = std::cos(y), sy = std::sin(y);
    const glm::mat3 aboutX(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, cx, sx), glm::vec3(0.0f, -sx, cx));
    const glm::mat3 aboutY(glm::vec3(cy, 0.0f, -sy), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(sy, 0.0f, cy));
    return aboutX * aboutY;
}
glm::mat3 rtEnvMatrix{1.0f};
// The helper's 64 x 32 copy with the tilt in it: what the shader finds in the panorama at tilt * direction is put at that direction (bilinear). The helper still turns
// it about the up axis itself. The panorama's direction convention: yaw = (0.5 - u) * 2 pi, pitch = (0.5 - v) * pi.
std::vector<float> RtEnvTilted(const std::vector<float>& low, const glm::mat3& tilt)
{
    constexpr float PI = 3.14159265f;
    const int width = static_cast<int>(RT_ENV_LOW_W), height = static_cast<int>(RT_ENV_LOW_H);
    std::vector<float> out(low.size(), 0.0f);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const float yaw = (0.5f - (x + 0.5f) / width) * 2.0f * PI, pitch = (0.5f - (y + 0.5f) / height) * PI;
            const glm::vec3 look = tilt * glm::vec3(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch));
            const float u = 0.5f - std::atan2(look.y, look.x) / (2.0f * PI), v = 0.5f - std::asin(std::clamp(look.z, -1.0f, 1.0f)) / PI;
            const float fx = u * width - 0.5f, fy = v * height - 0.5f;
            const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
            const float tx = fx - static_cast<float>(x0), ty = fy - static_cast<float>(y0);
            float* o = &out[(static_cast<std::size_t>(y) * width + x) * 4];
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i) {
                    const int sx = ((x0 + i) % width + width) % width;   // round the panorama
                    const int sy = std::clamp(y0 + j, 0, height - 1);
                    const float weight = (i ? tx : 1.0f - tx) * (j ? ty : 1.0f - ty);
                    const float* c = &low[(static_cast<std::size_t>(sy) * width + sx) * 4];
                    for (int k = 0; k < 4; ++k) o[k] += c[k] * weight;
                }
        }
    return out;
}

// The sun of a loaded HDRI, taken out of it so that it can light the map as a direct light with sharp shadows.
bool rtHdriHasSun = false;
float rtHdriSunYaw = 0.0f, rtHdriSunPitch = 0.0f;   // direction in the panorama (rotation 0), radians
glm::vec3 rtHdriSunLight{0.0f};                      // radiance integrated over the sun's solid angle, linear
std::vector<std::size_t> rtHdriSunCore;               // the texels the sun was painted out of (SetRtEnvironment keeps them in the sharpest level only)

// The folders the HDRI browser in the panel lists: its own (iris\HDRIs, made when it is first wanted), the one the user chose with
// "Choose a folder...", and Documents\HDRIS where there is one (the only place it looked before v720). A panorama can also be loaded
// from wherever it is ("Load file..."), and the ones loaded lately are listed too (rtSettings.hdriRecent). Which files count and how
// they are put in order: Utilities/HdrLibrary.hpp.
std::filesystem::path RtHdriOwnFolder() { return PathUtils::GetModPath() / L"HDRIs"; }
std::filesystem::path RtHdriDocumentsFolder()
{
    wchar_t* profile = nullptr; std::size_t length = 0;
    std::filesystem::path folder;
    if (_wdupenv_s(&profile, &length, L"USERPROFILE") == 0 && profile) folder = std::filesystem::path(profile) / L"Documents" / L"HDRIS";
    std::free(profile);
    return folder;
}
std::vector<std::filesystem::path> RtHdriFolders()
{
    std::vector<std::filesystem::path> folders{RtHdriOwnFolder()};
    if (!rtSettings.hdriFolder.empty()) folders.push_back(HdrLibrary::FromUtf8(rtSettings.hdriFolder));
    auto documents = RtHdriDocumentsFolder(); std::error_code ec;
    if (!documents.empty() && std::filesystem::is_directory(documents, ec)) folders.push_back(std::move(documents));
    return folders;
}

// Finds a sun (a small spot far brighter than the rest), measures its light above the sky around it, and paints it out of
// the pixels (which then only serve the sky light).
void RtExtractSun(std::vector<float>& rgba, int width, int height)
{
    rtHdriHasSun = false; rtHdriSunLight = glm::vec3(0.0f); rtHdriSunCore.clear();
    constexpr float PI = 3.14159265f;
    auto luminance = [&](std::size_t i) { return 0.2126f * rgba[i * 4] + 0.7152f * rgba[i * 4 + 1] + 0.0722f * rgba[i * 4 + 2]; };
    auto direction = [&](int x, int y) {
        const float yaw = (0.5f - (x + 0.5f) / width) * 2.0f * PI, pitch = (0.5f - (y + 0.5f) / height) * PI;
        return glm::vec3(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch));
    };
    double mean = 0, area = 0; float peak = 0; int px = 0, py = 0;
    for (int y = 0; y < height; ++y) {
        const float weight = std::cos((0.5f - (y + 0.5f) / height) * PI);
        for (int x = 0; x < width; ++x) {
            const float l = luminance(static_cast<std::size_t>(y) * width + x);
            mean += l * weight; area += weight;
            if (l > peak) { peak = l; px = x; py = y; }
        }
    }
    mean = area > 0 ? mean / area : 0;
    if (!(peak > 20.0f * static_cast<float>(mean))) { LOG_INFO("HDRI sun: none (peak {:.2f}, mean {:.3f})", peak, mean); return; }
    const glm::vec3 centre = direction(px, py);
    const float inner = std::cos(glm::radians(3.0f)), outer = std::cos(glm::radians(6.0f));
    const int rows = static_cast<int>(height * 6.5f / 180.0f) + 2;
    std::vector<std::size_t> core; glm::dvec3 ring(0.0); double ringCount = 0;
    for (int y = std::max(0, py - rows); y < std::min(height, py + rows + 1); ++y)
        for (int x = 0; x < width; ++x) {
            const float c = glm::dot(direction(x, y), centre);
            if (c < outer) continue;
            const std::size_t i = static_cast<std::size_t>(y) * width + x;
            if (c >= inner) core.push_back(i);
            else { ring += glm::dvec3(rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2]); ringCount += 1; }
        }
    const glm::vec3 around = ringCount > 0 ? glm::vec3(ring / ringCount) : glm::vec3(0.0f);
    glm::vec3 light(0.0f), weighted(0.0f);
    for (const std::size_t i : core) {
        const int x = static_cast<int>(i % width), y = static_cast<int>(i / width);
        const float solid = (2.0f * PI / width) * (PI / height) * std::cos((0.5f - (y + 0.5f) / height) * PI);
        const glm::vec3 above = glm::max(glm::vec3(rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2]) - around, glm::vec3(0.0f));
        light += above * solid; weighted += direction(x, y) * (above.r + above.g + above.b) * solid;
    }
    const float strength = 0.2126f * light.r + 0.7152f * light.g + 0.0722f * light.b;
    if (!(strength > 0.05f * PI * static_cast<float>(mean)) || glm::length(weighted) <= 0) { LOG_INFO("HDRI sun: too weak to matter ({:.3f})", strength); return; }
    const glm::vec3 d = glm::normalize(weighted);
    rtHdriHasSun = true; rtHdriSunLight = light; rtHdriSunYaw = std::atan2(d.y, d.x); rtHdriSunPitch = std::asin(std::clamp(d.z, -1.0f, 1.0f));
    for (const std::size_t i : core) for (int k = 0; k < 3; ++k) rgba[i * 4 + k] = std::min(rgba[i * 4 + k], around[k]);
    rtHdriSunCore = std::move(core);
    LOG_INFO("HDRI sun: elevation {:.1f} degrees, light ({:.2f},{:.2f},{:.2f})", glm::degrees(rtHdriSunPitch), light.r, light.g, light.b);
}

std::string rtHdriMessage;   // why the last picked panorama isn't shown, for the menu (empty: nothing wrong)
bool SetRtEnvironment(const std::filesystem::path& path)
{
    if (path.empty()) {
        SafeRelease(rtHdriView); rtEnvironmentLoaded.clear();
        return true;
    }
    if (path == rtEnvironmentLoaded && rtHdriView) return true;
    auto fail = [&](const std::string& error) {
        LOG_ERROR("HDRI {}: {}", HdrLibrary::Utf8(path), error);
        const auto file = path.filename().u8string();
        rtHdriMessage = std::string(file.begin(), file.end()) + ": " + error;
        return false;   // the caller drops the selection, so it isn't tried again every frame
    };
    if (!HdrImage::IsHdr(path)) return fail("expected a .hdr or .exr file");
    try {
    std::string error;
    auto image = HdrImage::Load(path, 4096, error);   // (at most 4096 across: the game is a 32 bit program)
    if (!image) return fail(error);
    if (image->width != 2 * image->height || image->height < 2)
        return fail("expected a 2:1 equirectangular panorama");

    HdrImage::ShrinkTo(*image, 4096);
    std::vector<std::uint16_t> pixels(image->rgba.size());
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        const float value = std::isfinite(image->rgba[i]) ? std::clamp(image->rgba[i], 0.0f, 65504.0f) : 0.0f;
        image->rgba[i] = value;   // cleaned in place: a second float copy of a 4K panorama is too much for a 32-bit game
        pixels[i] = HdrImage::ToHalf(value);
    }
    D3D11_TEXTURE2D_DESC td{};
    td.Width = image->width; td.Height = image->height; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* view = nullptr;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &texture)) ||
        FAILED(device->CreateShaderResourceView(texture, nullptr, &view))) {
        SafeRelease(texture);
        return fail("couldn't allocate the GPU texture");
    }
    EnsureEnvironmentSampler();
    // The blurred levels (rough reflections) are made without the sun: the sun's own light already gives the glossy
    // highlight, and a box-filtered sun smeared into a bright square on every rough floor. The sharpest level keeps it (mirrors).
    RtExtractSun(image->rgba, static_cast<int>(image->width), static_cast<int>(image->height));   // the texture keeps the sun, the sky light does not
    std::vector<std::uint16_t> sunTexels; sunTexels.reserve(rtHdriSunCore.size() * 3);
    for (const std::size_t i : rtHdriSunCore) for (int k = 0; k < 3; ++k) { sunTexels.push_back(pixels[i * 4 + k]); pixels[i * 4 + k] = HdrImage::ToHalf(image->rgba[i * 4 + k]); }
    context->UpdateSubresource(texture, 0, nullptr, pixels.data(), image->width * 8, 0);
    context->GenerateMips(view);
    if (!rtHdriSunCore.empty()) {
        std::size_t j = 0;
        for (const std::size_t i : rtHdriSunCore) for (int k = 0; k < 3; ++k) pixels[i * 4 + k] = sunTexels[j++];
        context->UpdateSubresource(texture, 0, nullptr, pixels.data(), image->width * 8, 0);
    }
    SafeRelease(texture);
    SafeRelease(rtHdriView);
    rtHdriView = view;
    rtEnvironmentLoaded = path;
    RtEnvDownsample(image->rgba.data(), image->width, image->height, rtHdriLow); ++rtHdriLowVer;
    LOG_INFO("Loaded lighting HDRI {} ({}x{})", HdrLibrary::Utf8(path), image->width, image->height);
    rtHdriMessage.clear();
    HdrLibrary::Remember(rtSettings.hdriRecent, HdrLibrary::Utf8(path)); SaveRtLookSettings();   // (it is listed in the browser from now on, wherever it is)
    return true;
    } catch (const std::bad_alloc&) {   // the copies made from the picture: as short of memory as reading it can be
        SafeRelease(rtHdriView); rtEnvironmentLoaded.clear();
        return fail("not enough free memory in the game; use a smaller panorama (2K) or restart the game");
    }
}

// Builds the helper copy of the Sky Replace image (read back from the GPU texture once per image) and says whether it worked.
bool RtEnvFromSkyImage(ID3D11Texture2D* image, UINT width, UINT height, bool hdr)
{
    if (!image) return false;
    D3D11_TEXTURE2D_DESC d{}; image->GetDesc(&d);
    const bool half = d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    const bool rgba8 = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    if (!half && !rgba8) return false;
    D3D11_TEXTURE2D_DESC sd = d; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; sd.MiscFlags = 0; sd.MipLevels = 1;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(device->CreateTexture2D(&sd, nullptr, &staging))) return false;
    context->CopySubresourceRegion(staging, 0, 0, 0, 0, image, 0, nullptr);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &m))) { staging->Release(); return false; }
    // a coarse copy is enough for the helper: at most 256 x 128 samples
    const UINT w = std::min<UINT>(d.Width, 256), h = std::min<UINT>(d.Height, 128);
    std::vector<float> rgba(static_cast<std::size_t>(w) * h * 4);
    const bool bgra = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    const bool srgbView = d.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    for (UINT y = 0; y < h; ++y) for (UINT x = 0; x < w; ++x) {
        const UINT sx = x * d.Width / w, sy = y * d.Height / h;
        float c[3];
        if (half) { const auto* p = reinterpret_cast<const std::uint16_t*>(static_cast<const char*>(m.pData) + sy * m.RowPitch) + sx * 4; for (int k = 0; k < 3; ++k) c[k] = EnvHalf(p[k]); }
        else { const auto* p = static_cast<const std::uint8_t*>(m.pData) + sy * m.RowPitch + sx * 4; for (int k = 0; k < 3; ++k) c[k] = p[bgra ? 2 - k : k] / 255.0f;
               if (!hdr) for (int k = 0; k < 3; ++k) c[k] = std::pow(c[k], 2.2f); (void)srgbView; }   // display-encoded image -> linear
        float* o = &rgba[(static_cast<std::size_t>(y) * w + x) * 4]; o[0] = c[0]; o[1] = c[1]; o[2] = c[2]; o[3] = 1.0f;
    }
    context->Unmap(staging, 0); staging->Release();
    RtEnvDownsample(rgba.data(), w, h, rtSkyLow); ++rtSkyLowVer;
    return true;
}

// Learned sky: a 64 x 32 equirect panorama filled from the sky pixels the camera sees, kept as a small texture. The shader samples it like any environment.
std::vector<float> rtLearn(RT_ENV_LOW_W * RT_ENV_LOW_H * 4, 0.0f);   // rgb + weight (how much has been seen)
bool rtLearnDirty = false, rtLearnHasData = false;
float rtSkyAutoLevel = 1.0f;   // the sky level the sky learning measured: the flat fallback sky's brightness, and what the learned panorama is divided by (LightingLab.inl)
glm::vec3 rtSkyAutoColour{RT_SKY_COLOUR[0], RT_SKY_COLOUR[1], RT_SKY_COLOUR[2]}; bool rtSkyAutoFlat = false;   // (v731) the colour it measured, and whether it has measured one on this map.
glm::vec3 rtEditorSunToward{0.0f, 0.0f, 1.0f}; bool rtEditorSunValid = false;   // (v733) the way to the editor's sun as UploadRtParams last read it (for the panel: where the HDRI's sun is, next to it)
float rtGameStops = 0.0f;   // (v732) Global Lighting's stops while the picture follows them (UploadRtParams): the game's own sky is that much brighter or darker than the map's, and the traced picture's exposure takes the same stops, so what is learned from the sky takes them out again (LightingLab.inl)
// They used to be written into the Sky colour and Sky intensity sliders, which then showed the learning's leftovers (207 228 255, 0.774) and could not be told from the user's own.
void RtLearnAddSample(const glm::vec3& direction, const glm::vec3& linearColor)
{
    const float yaw = std::atan2(direction.y, direction.x), pitch = std::asin(std::clamp(direction.z, -1.0f, 1.0f));
    const float u = 0.5f - yaw / 6.2831853f; const float v = 0.5f - pitch / 3.14159265f;
    const int x = static_cast<int>(std::floor((u - std::floor(u)) * RT_ENV_LOW_W)) % static_cast<int>(RT_ENV_LOW_W);
    const int y = std::clamp(static_cast<int>(v * RT_ENV_LOW_H), 0, static_cast<int>(RT_ENV_LOW_H) - 1);
    float* t = &rtLearn[(static_cast<std::size_t>(y) * RT_ENV_LOW_W + x) * 4];
    const float blend = t[3] > 0 ? 0.35f : 1.0f;   // new texels take the sample, seen ones move towards it
    for (int k = 0; k < 3; ++k) t[k] = t[k] * (1 - blend) + std::min(linearColor[k], 64.0f) * blend;
    t[3] = 1.0f; rtLearnDirty = true; rtLearnHasData = true;
}

// Fills the unseen texels (rows are filled from the seen ones in the same row, then from the nearest rows) and uploads the texture + the helper copy.
void RtLearnUpload()
{
    if (!rtLearnDirty || !rtLearnHasData) return;
    rtLearnDirty = false;
    std::vector<float> filled = rtLearn;
    for (UINT y = 0; y < RT_ENV_LOW_H; ++y) {
        double sum[3]{}; unsigned n = 0;
        for (UINT x = 0; x < RT_ENV_LOW_W; ++x) { const float* t = &rtLearn[(y * RT_ENV_LOW_W + x) * 4]; if (t[3] > 0) { for (int k = 0; k < 3; ++k) sum[k] += t[k]; ++n; } }
        if (!n) continue;
        for (UINT x = 0; x < RT_ENV_LOW_W; ++x) { float* t = &filled[(y * RT_ENV_LOW_W + x) * 4]; if (t[3] <= 0) { for (int k = 0; k < 3; ++k) t[k] = static_cast<float>(sum[k] / n); t[3] = 0.5f; } }
    }
    for (int pass = 0; pass < 2; ++pass)   // rows with nothing seen copy the nearest filled row above, then below
        for (int yy = pass ? static_cast<int>(RT_ENV_LOW_H) - 2 : 1; pass ? yy >= 0 : yy < static_cast<int>(RT_ENV_LOW_H); yy += pass ? -1 : 1) {
            const int from = yy + (pass ? 1 : -1);
            if (filled[(static_cast<std::size_t>(yy) * RT_ENV_LOW_W) * 4 + 3] > 0) continue;
            if (filled[(static_cast<std::size_t>(from) * RT_ENV_LOW_W) * 4 + 3] <= 0) continue;
            for (UINT x = 0; x < RT_ENV_LOW_W; ++x) { for (int k = 0; k < 4; ++k) filled[(static_cast<std::size_t>(yy) * RT_ENV_LOW_W + x) * 4 + k] = filled[(static_cast<std::size_t>(from) * RT_ENV_LOW_W + x) * 4 + k]; filled[(static_cast<std::size_t>(yy) * RT_ENV_LOW_W + x) * 4 + 3] = 0.25f; }
        }
    std::vector<std::uint16_t> half(filled.size());
    for (std::size_t i = 0; i < filled.size(); ++i) half[i] = HdrImage::ToHalf(i % 4 == 3 ? 1.0f : filled[i]);
    if (!rtLearnTex) {
        D3D11_TEXTURE2D_DESC td{}; td.Width = RT_ENV_LOW_W; td.Height = RT_ENV_LOW_H; td.ArraySize = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET; td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &rtLearnTex)) || FAILED(device->CreateShaderResourceView(rtLearnTex, nullptr, &rtLearnView))) { SafeRelease(rtLearnView); SafeRelease(rtLearnTex); return; }
    }
    context->UpdateSubresource(rtLearnTex, 0, nullptr, half.data(), RT_ENV_LOW_W * 8, 0);
    context->GenerateMips(rtLearnView);
    rtLearnLow = filled; ++rtLearnLowVer;
}

// Once per frame, before UploadRtParams: picks the environment source and sets rtEnvironmentView / rtEnvMode / rotation / scale / tint.
void RtEnvironmentUpdate()
{
    const auto sky = Components::SkyReplace::GetSettings();
    ID3D11ShaderResourceView* previous = rtEnvironmentView; const int previousMode = rtEnvMode;
    rtEnvironmentView = nullptr; rtEnvMode = 0; rtEnvTint = glm::vec3(1.0f); rtEnvScale = 1.0f; rtEnvRotation = 0.0f;
    if (rtSettings.todEnabled && rtTodReady && rtTodView) {   // time of day: its sky is already in the final units, rotation baked in
        rtEnvironmentView = rtTodView; rtEnvMode = 1;
    } else if (rtHdriView) {
        rtEnvironmentView = rtHdriView; rtEnvMode = 1;
        rtEnvRotation = glm::radians(rtSettings.environmentRotation); rtEnvScale = std::exp2(rtSettings.environmentExposure);
    } else if (sky.enabled && sky.kind == Components::SkyReplace::Kind::Image && skyImageView && skyImageWidth) {
        rtEnvironmentView = skyImageView; rtEnvMode = skyImageHdr ? 1 : 2;
        const float seconds = static_cast<float>(Components::Playback::GetTimelineTick()) / 1000.0f;
        rtEnvRotation = glm::radians(sky.rotation + sky.drift * seconds);
        rtEnvScale = (skyImageHdr ? std::exp2(sky.exposure) : 1.0f) * std::max(sky.brightness, 0.0f);
        rtEnvTint = glm::vec3(sky.tint[0], sky.tint[1], sky.tint[2]);
        if (rtSkyLowFor != skyImagePath) { rtSkyLowFor = skyImagePath; if (!RtEnvFromSkyImage(skyImage, skyImageWidth, skyImageHeight, skyImageHdr)) LOG_WARN("Lighting environment: could not read back the Sky Replace image (format not supported); the helper keeps the flat sky"); }
    } else if (rtSettings.skyAuto && rtLearnView && rtLearnHasData) {
        rtEnvironmentView = rtLearnView; rtEnvMode = 3;
        // The panorama already holds the sky's own brightness, and the shaders multiply it by the sky intensity, which the
        // learning set from the first sky it saw for the flat fallback colour: take that out, or the sky counts twice (rooms
        // went nearly black, how dark depending on where the camera first looked). Moving the slider still scales it.
        rtEnvScale = 1.0f / std::max(rtSkyAutoLevel, 0.001f);
    }
    if (rtEnvironmentView) EnsureEnvironmentSampler();
    {   // the helper's copy follows the active source (and its rebuilds)
        const std::vector<float>* source = nullptr; std::uint32_t version = 0;
        if (rtEnvironmentView && rtEnvironmentView == rtTodView) { source = &rtTodLow; version = rtTodLowVer; }
        else if (rtEnvMode == 3) { source = &rtLearnLow; version = rtLearnLowVer; }
        else if (rtHdriView) { source = &rtHdriLow; version = rtHdriLowVer; }
        else if (rtEnvMode == 1 || rtEnvMode == 2) { source = &rtSkyLow; version = rtSkyLowVer; }
        // (v733) the HDRI's X and Y rotation are in the helper's copy (the lab shader has the matrix, below)
        static float tiltSeenX = 0.0f, tiltSeenY = 0.0f;
        const bool tilts = source == &rtHdriLow && (rtSettings.environmentTiltX != 0.0f || rtSettings.environmentTiltY != 0.0f);
        const float tiltX = tilts ? rtSettings.environmentTiltX : 0.0f, tiltY = tilts ? rtSettings.environmentTiltY : 0.0f;
        if (source && (source != rtEnvLowSeen || version != rtEnvLowVerSeen || tiltX != tiltSeenX || tiltY != tiltSeenY)) {
            rtEnvLow = tilts ? RtEnvTilted(*source, RtEnvTilt(tiltX, tiltY)) : *source;
            rtEnvLowSeen = source; rtEnvLowVerSeen = version; tiltSeenX = tiltX; tiltSeenY = tiltY; ++rtEnvVersion;
        }
    }
    {   // world direction -> panorama direction: the turn about the up axis (Sky Replace and the HDRI), then the HDRI's tilt
        const float c = std::cos(rtEnvRotation), s = std::sin(rtEnvRotation);
        const glm::mat3 turn(glm::vec3(c, s, 0.0f), glm::vec3(-s, c, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
        rtEnvMatrix = (rtHdriView && rtEnvironmentView == rtHdriView ? RtEnvTilt(rtSettings.environmentTiltX, rtSettings.environmentTiltY) : glm::mat3(1.0f)) * turn;
    }
    if (rtEnvironmentView != previous || rtEnvMode != previousMode) {
        rtEnvironmentHistoryReset = true;
        if (rtEnvMode) LOG_INFO("Lighting environment: {}", rtEnvMode == 3 ? "learned from the game's sky" : (rtHdriView ? "lighting HDRI" : "Sky Replace image"));
    }
}
