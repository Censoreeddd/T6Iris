// Media, placement and timeline state for the map's video screens.
constexpr float rtLedX = -19192.5f, rtLedMinY = 893, rtLedMaxY = 1025;
constexpr float rtLedMinZ = -156, rtLedMaxZ = -100;
constexpr UINT rtLedWidth = 480, rtLedHeight = 204;
constexpr unsigned rtLedFps = 24, rtLedSampleRate = 48000;
constexpr std::size_t rtLedFrameSize = rtLedWidth * rtLedHeight * 4;

struct RtLedPanel {
    std::string key, material;
    glm::vec4 u, v;
    glm::vec3 center, normal;
    float aspect;
    bool original;
    std::vector<glm::vec3> curve; // top edge in XY, with the authored U as the third component
    float top = 0, bottom = 0;
    bool remapCurve = false;
    bool translucent = false;

    glm::vec2 Uv(glm::vec3 p, float* distance = nullptr) const {
        if (!curve.empty()) {
            const glm::vec2 xy(p);
            float best = FLT_MAX, uAt = 0;
            for (std::size_t i = 1; i < curve.size(); ++i) {
                const glm::vec2 a(curve[i-1]), b(curve[i]), edge = b - a;
                const float t = std::clamp(glm::dot(xy-a, edge) / glm::dot(edge, edge), 0.0f, 1.0f);
                const float d = glm::length(xy - (a + edge*t));
                if (d < best) {
                    best = d;
                    uAt = std::lerp(curve[i-1].z, curve[i].z, t);
                }
            }
            if (distance) *distance = best;
            return {uAt, (top-p.z)/(top-bottom)};
        }
        if (distance) *distance = std::abs(glm::dot(p-center, normal));
        const glm::vec4 at(p, 1);
        return {glm::dot(u, at), glm::dot(v, at)};
    }
};

struct RtLedManualScreen {
    std::string demo;
    glm::vec3 topLeft, topRight, bottomLeft;
};

std::map<std::string, RtLedManualScreen> rtLedManualScreens;

// The Talent displays are separate from the captured static mesh. These corners sit on the native display depth plane.
const std::map<std::string, RtLedManualScreen> rtLedTalentScreens = {
    {"mp_nightclub/talent-left", {"mp_nightclub", {-17472.65f,-251.15f,-41.6f}, {-17538.06f,-251.15f,-41.6f}, {-17472.65f,-254.40f,-82.25f}}},
    {"mp_nightclub/talent-right", {"mp_nightclub", {-17578.32f,-251.15f,-41.6f}, {-17644.09f,-251.15f,-41.6f}, {-17578.32f,-254.40f,-82.25f}}}
};

bool RtLedAreaMatches(const RtLedManualScreen& area, std::string_view demo, bool builtin)
{
    return builtin ? demo.find(area.demo) != std::string_view::npos : demo == area.demo;
}

RtLedPanel RtLedManualPanel(const std::string& key, const RtLedManualScreen& screen)
{
    const auto dx = screen.topRight - screen.topLeft, dy = screen.bottomLeft - screen.topLeft;
    const auto u = dx / glm::dot(dx,dx), v = dy / glm::dot(dy,dy);
    return {key, key.starts_with("mp_nightclub/talent") ? "Talent display" : "Marked screen area", glm::vec4(u, -glm::dot(u,screen.topLeft)),
            glm::vec4(v, -glm::dot(v,screen.topLeft)), screen.topLeft+(dx+dy)*0.5f,
            glm::normalize(glm::cross(dy,dx)), glm::length(dx)/glm::length(dy),
            false, {}, 0, 0, false, true};
}

struct RtLedBinding {
    std::string asset, label;
    float volume = 0.65f;
    bool sound = true;
    bool enabled = true;
};

struct RtLedPlayer {
    RtLedPanel panel;
    RtLedBinding binding;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    std::ifstream video;
    std::vector<std::uint8_t> pixels;
    std::vector<std::int16_t> pcm;
    IXAudio2SourceVoice* voice = nullptr;
    std::uint64_t frameCount = 0, lastFrame = UINT64_MAX;
    std::uint64_t audioStart = 0;
    bool checked = false, active = false, audioChecked = false;
    bool occluded = false, mixReady = false;
    float pan = 0, gain = 0, filter = 1;
};

std::map<std::string, RtLedBinding> rtLedBindings;
std::map<std::size_t, RtLedPlayer> rtLedPlayers;
Microsoft::WRL::ComPtr<ID3D11Buffer> rtLedShaderBuffer;   // where the screens are, for the reflection shaders
std::optional<RtLedPanel> rtLedSelected;
std::size_t rtLedRevision = 0, rtLedGeometryRevision = 0;
bool rtLedLoaded = false, rtLedPicking = false;
std::string rtLedMessage;

std::filesystem::path RtLedCachePath(std::string_view asset, const char* suffix)
{
    auto folder = PathUtils::GetModPath();
    if (asset != "nightclub-led-pages") folder /= "led-media";
    return folder / (std::string(asset) + suffix);
}

RtLedBinding RtLedGetBinding(const RtLedPanel& p)
{
    const auto it = rtLedBindings.find(p.key);
    if (it != rtLedBindings.end()) return it->second;
    if (p.original) return {"nightclub-led-pages", "Pages by Delineate [8K Remaster].mp4"};
    return {};
}

bool RtIsHologramScreen(const LabGeometry::MaterialRange& r)
{
    return r.material.starts_with("mc/karma_depth_holo_shop_") && r.region == 1 && r.count == 288;
}

int RtNightclubCurve(const LabGeometry& mesh, const LabGeometry::MaterialRange& range)
{
    const bool solar = range.material == "wpc/light_karma_ad_05_mp" && (range.count == 12 || range.count == 48);
    const bool orange = range.material == "wpc/light_karma_ad_04" &&
        (range.count == 6 || range.count == 126 || range.count == 147);
    if ((!solar && !orange) || mesh.uvs.size() != mesh.triangles.size() ||
        std::size_t(range.first) + range.count > mesh.triangles.size()) return 0;
    const glm::vec3 lo = solar ? glm::vec3(-17458,220,-98.1f) : glm::vec3(-16115,1787,-98.1f);
    const glm::vec3 hi = solar ? glm::vec3(-17290,615,-6.9f) : glm::vec3(-15723,1955,-6.9f);
    for (std::size_t i = range.first; i < std::size_t(range.first) + range.count; ++i) {
        const auto p = mesh.triangles[i];
        if (glm::any(glm::lessThan(p,lo)) || glm::any(glm::greaterThan(p,hi))) return 0;
    }
    return solar ? 1 : 2;
}

std::optional<RtLedPanel> RtLedDescribe(const LabGeometry& mesh, const LabGeometry::MaterialRange& range)
{
    if (const int kind = RtNightclubCurve(mesh, range)) {
        const bool solar = kind == 1;
        RtLedPanel panel{solar ? "mp_nightclub/solar-alcove-led" : "mp_nightclub/orange-alcove-led",
                         range.material, {}, {}, {}, solar ? glm::vec3(-1,0,0) : glm::vec3(0,1,0), 1, false};
        panel.remapCurve = !solar;
        panel.top = -7;
        panel.bottom = -98;
        std::map<float, glm::vec2> topEdge;
        for (const auto& section : mesh.materialRanges) {
            if (RtNightclubCurve(mesh, section) != kind) continue;
            for (std::size_t i = section.first; i < std::size_t(section.first) + section.count; ++i) {
                const auto at = mesh.triangles[i];
                if (std::abs(at.z - panel.top) < 0.1f) topEdge.emplace(solar ? mesh.uvs[i].x : -at.x, glm::vec2(at));
            }
        }
        if (topEdge.size() < 3 || (solar && (topEdge.begin()->first > 0.01f || topEdge.rbegin()->first < 0.99f))) return {};
        float length = 0;
        for (const auto& [u, p] : topEdge) {
            if (!panel.curve.empty() && glm::length(p-glm::vec2(panel.curve.back())) < 0.01f) continue;
            if (!panel.curve.empty()) length += glm::length(p-glm::vec2(panel.curve.back()));
            panel.curve.emplace_back(p, solar ? u : length);
        }
        if (panel.curve.size() < 3 || length < 1) return {};
        if (!solar) for (auto& vertex : panel.curve) vertex.z /= length;
        const auto center = std::lower_bound(panel.curve.begin(), panel.curve.end(), 0.5f,
            [](const glm::vec3& vertex, float u) { return vertex.z < u; });
        panel.center = glm::vec3(glm::vec2(*center), (panel.top+panel.bottom)*0.5f);
        panel.aspect = length / (panel.top - panel.bottom);
        return panel;
    }
    const bool hologram = RtIsHologramScreen(range);
    if (range.count < 6 || range.count > 360 || RtIsInvisible(range) || RtIsDecal(range) ||
        (!hologram && RtIsGlass(range)) || RtIsWater(range) || range.cutout > 0) return {};
    const auto end = std::size_t(range.first) + range.count;
    if (end > mesh.triangles.size()) return {};

    glm::vec3 lo(FLT_MAX), hi(-FLT_MAX), normal(0), plane(0);
    float largest = 0;
    for (std::size_t i = range.first; i + 2 < end; i += 3) {
        const auto a = mesh.triangles[i], b = mesh.triangles[i + 1], c = mesh.triangles[i + 2];
        lo = glm::min(lo, glm::min(a, glm::min(b, c)));
        hi = glm::max(hi, glm::max(a, glm::max(b, c)));
        const auto cross = glm::cross(b - a, c - a);
        const float area = glm::dot(cross, cross);
        if (area > largest) {
            largest = area;
            normal = cross;
            plane = a;
        }
    }
    if (largest < 1 || glm::dot(hi - lo, hi - lo) > 2000.0f * 2000.0f) return {};
    normal = glm::normalize(normal);
    if (std::abs(normal.z) > 0.97f) return {};
    if (hologram) normal = glm::vec3(0, 1, 0);  // the three hallway signs face toward negative Y
    const auto right = glm::normalize(glm::cross(normal, glm::vec3(0, 0, 1)));
    const auto down = glm::cross(normal, right);
    glm::vec2 uvLo(FLT_MAX), uvHi(-FLT_MAX);
    for (std::size_t i = range.first; i < end; ++i) {
        const auto v = mesh.triangles[i] - plane;
        if (!hologram && std::abs(glm::dot(v, normal)) > 4) return {};
        const glm::vec2 q(glm::dot(v, right), glm::dot(v, down));
        uvLo = glm::min(uvLo, q);
        uvHi = glm::max(uvHi, q);
    }
    const auto size = uvHi - uvLo;
    if (size.x < 5 || size.y < 5) return {};
    const auto center = plane + right * (0.5f * (uvLo.x + uvHi.x)) + down * (0.5f * (uvLo.y + uvHi.y));
    const bool original = range.material == "wpc/light_karma_ad_05_mp" &&
        glm::distance(center, glm::vec3(rtLedX, 959, -128)) < 1;
    const auto key = std::format("{}@{:.1f},{:.1f},{:.1f}/{:.1f}x{:.1f}", range.material,
                                 center.x, center.y, center.z, size.x, size.y);
    return RtLedPanel{key, range.material,
        glm::vec4(right / size.x, 0.5f - glm::dot(right, center) / size.x),
        glm::vec4(down / size.y, 0.5f - glm::dot(down, center) / size.y),
        hologram ? (lo+hi)*0.5f : center, normal, size.x / size.y, original, {}, 0, 0, false, hologram};
}

void LoadRtLedBindings()
{
    if (std::exchange(rtLedLoaded, true)) return;
    std::ifstream areas(PathUtils::GetModPath() / "led-screen-areas.json");
    if (areas) try {
        const auto saved = nlohmann::json::parse(areas);
        auto xyz = [](const auto& values) { return glm::vec3(values.at(0).template get<float>(),
            values.at(1).template get<float>(), values.at(2).template get<float>()); };
        for (const auto& [key, row] : saved.items()) {
            RtLedManualScreen screen{row.at("demo").get<std::string>(), xyz(row.at("topLeft")),
                xyz(row.at("topRight")), xyz(row.at("bottomLeft"))};
            if (glm::length(screen.topRight-screen.topLeft) >= 4 && glm::length(screen.bottomLeft-screen.topLeft) >= 4)
                rtLedManualScreens.emplace(key, std::move(screen));
        }
    } catch (const std::exception& e) {
        LOG_WARN("LED Screens: could not read marked areas ({})", e.what());
    }
    std::ifstream file(PathUtils::GetModPath() / "led-screens.json");
    if (!file) return;
    try {
        const auto saved = nlohmann::json::parse(file);
        for (const auto& [key, value] : saved.items()) {
            RtLedBinding binding{value.value("asset", std::string{}), value.value("label", std::string{}),
                                 std::clamp(value.value("volume", 0.65f), 0.0f, 1.0f), value.value("sound", true), value.value("enabled", true)};
            if (binding.asset.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string::npos)
                rtLedBindings.emplace(key, std::move(binding));
        }
    } catch (const std::exception& e) {
        LOG_WARN("LED Screens: could not read placements ({})", e.what());
    }
}

bool SaveRtLedArea(const std::string& key, const RtLedManualScreen& screen)
{
    auto areas = rtLedManualScreens;
    areas[key] = screen;
    auto json = nlohmann::json::object();
    auto xyz = [](glm::vec3 p) { return nlohmann::json::array({p.x,p.y,p.z}); };
    for (const auto& [id, a] : areas)
        json[id] = {{"demo",a.demo},{"topLeft",xyz(a.topLeft)},{"topRight",xyz(a.topRight)},{"bottomLeft",xyz(a.bottomLeft)}};
    const auto path = PathUtils::GetModPath() / "led-screen-areas.json";
    auto staging = path;
    staging += L".tmp";
    {
        std::ofstream file(staging, std::ios::trunc);
        if (!(file << json.dump(2) << '\n')) return false;
        file.close();
        if (!file) return false;
    }
    if (!MoveFileExW(staging.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
    rtLedManualScreens = std::move(areas);
    return true;
}

bool SaveRtLedBindings(const std::map<std::string, RtLedBinding>& updates)
{
    auto changed = rtLedBindings;
    for (const auto& [key, binding] : updates) changed[key] = binding;
    auto saved = nlohmann::json::object();
    for (const auto& [id, b] : changed)
        saved[id] = {{"asset", b.asset}, {"label", b.label}, {"volume", b.volume}, {"sound", b.sound}, {"enabled", b.enabled}};
    const auto path = PathUtils::GetModPath() / "led-screens.json";
    auto staging = path;
    staging += L".tmp";
    {
        std::ofstream file(staging, std::ios::trunc);
        if (!(file << saved.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << '\n')) return false;
        file.close();
        if (!file) return false;
    }
    if (!MoveFileExW(staging.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
    rtLedBindings = std::move(changed);
    bool rebuild = false;
    for (const auto& [key, binding] : updates) {
        auto player = std::find_if(rtLedPlayers.begin(), rtLedPlayers.end(),
            [&](const auto& item) { return item.second.panel.key == key; });
        if (player != rtLedPlayers.end() && player->second.binding.asset == binding.asset)
            player->second.binding = binding;
        else rebuild = true;
    }
    if (rebuild) ++rtLedRevision;
    return true;
}

bool SaveRtLedBinding(const std::string& key, const RtLedBinding& binding)
{
    return SaveRtLedBindings({{key, binding}});
}

void StopRtLedVoice(RtLedPlayer& p)
{
    if (!p.voice) return;
    p.voice->Stop();
    p.voice->DestroyVoice();
    p.voice = nullptr;
}

void ReleaseRtLedVideo()
{
    for (auto& [_, p] : rtLedPlayers) StopRtLedVoice(p);
    rtLedPlayers.clear();
    rtLedShaderBuffer.Reset();
}

void UpdateRtLedVideo(RtLedPlayer& p, std::uint64_t tick)
{
    p.active = false;
    if (!rtSettings.ledVideo || !p.binding.enabled) return;
    if (!p.checked) {
        p.checked = true;
        p.video.open(RtLedCachePath(p.binding.asset, ".bgra"), std::ios::binary | std::ios::ate);
        if (!p.video) return;
        const auto size = static_cast<std::int64_t>(p.video.tellg());
        if (size <= 0 || size % rtLedFrameSize != 0) return;
        p.frameCount = size / rtLedFrameSize;
        p.pixels.resize(rtLedFrameSize);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = rtLedWidth; td.Height = rtLedHeight; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &p.texture)) ||
            FAILED(device->CreateShaderResourceView(p.texture.Get(), nullptr, &p.view))) {
            LOG_WARN("LED Screens: could not allocate texture for {}", p.binding.label);
            return;
        }
        LOG_INFO("LED Screens: {} on {} ({} frames at {} fps)", p.binding.label, p.panel.key, p.frameCount, rtLedFps);
    }
    if (!p.view) return;
    const auto frame = (rtSettings.ledFrame >= 0 ? std::uint64_t(rtSettings.ledFrame) : tick * rtLedFps / 1000) % p.frameCount;
    if (frame != p.lastFrame) {
        p.video.clear();
        p.video.seekg(static_cast<std::streamoff>(frame * rtLedFrameSize));
        if (!p.video.read(reinterpret_cast<char*>(p.pixels.data()), rtLedFrameSize)) {
            p.lastFrame = UINT64_MAX;
            return;
        }
        context->UpdateSubresource(p.texture.Get(), 0, nullptr, p.pixels.data(), rtLedWidth * 4, 0);
        p.lastFrame = frame;
    }
    p.active = true;
}

ID3D11ShaderResourceView* RtOriginalLedView()
{
    for (auto& [_, p] : rtLedPlayers)
        if (p.active && p.panel.original) return p.view.Get();
    return nullptr;
}

// The video screens for the reflection shaders (constant buffer b6, pictures t30..t35): where each one is and its live
// frame, so a reflection shows a screen that is off camera or hidden behind someone. Bound for one draw, then put back.
constexpr UINT rtLedShaderPanels = 6, rtLedShaderPoints = 192;
struct RtLedShaderData {
    glm::vec4 count;
    glm::vec4 u[rtLedShaderPanels], v[rtLedShaderPanels], centre[rtLedShaderPanels], normal[rtLedShaderPanels], span[rtLedShaderPanels];
    glm::vec4 curve[rtLedShaderPoints];
};
class RtLedShaderBinding {
    ID3D11Buffer* oldBuffer = nullptr; ID3D11SamplerState* oldSampler = nullptr;
    ID3D11ShaderResourceView* oldViews[rtLedShaderPanels]{};
public:
    explicit RtLedShaderBinding(ID3D11SamplerState* sampler) {
        context->PSGetConstantBuffers(6, 1, &oldBuffer); context->PSGetShaderResources(30, rtLedShaderPanels, oldViews); context->PSGetSamplers(2, 1, &oldSampler);
        RtLedShaderData data{}; ID3D11ShaderResourceView* views[rtLedShaderPanels]{};
        UINT panels = 0, points = 0;
        for (const auto& [_, p] : rtLedPlayers) {
            if (!p.active || !p.view || panels == rtLedShaderPanels) continue;
            const auto& panel = p.panel;
            if (points + panel.curve.size() > rtLedShaderPoints) continue;
            const UINT first = points;
            for (const auto& point : panel.curve) data.curve[points++] = glm::vec4(point, 0);
            data.u[panels] = panel.u; data.v[panels] = panel.v;
            data.centre[panels] = glm::vec4(panel.center, 0); data.normal[panels] = glm::vec4(panel.normal, 0);
            data.span[panels] = glm::vec4(panel.top, panel.bottom, static_cast<float>(first), static_cast<float>(points - first));
            views[panels++] = p.view.Get();
        }
        data.count.x = static_cast<float>(panels);
        static UINT logged = UINT_MAX;
        if (panels != logged) { logged = panels; LOG_INFO("LED Screens: {} screens ({} curve points) given to the reflections", panels, points); }
        if (!rtLedShaderBuffer) {
            D3D11_BUFFER_DESC bd{}; bd.ByteWidth = sizeof(data); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            device->CreateBuffer(&bd, nullptr, &rtLedShaderBuffer);
        }
        D3D11_MAPPED_SUBRESOURCE map{};
        if (rtLedShaderBuffer && SUCCEEDED(context->Map(rtLedShaderBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) {
            std::memcpy(map.pData, &data, sizeof(data)); context->Unmap(rtLedShaderBuffer.Get(), 0);
        }
        context->PSSetConstantBuffers(6, 1, rtLedShaderBuffer.GetAddressOf()); context->PSSetShaderResources(30, rtLedShaderPanels, views);
        if (sampler) context->PSSetSamplers(2, 1, &sampler);
    }
    ~RtLedShaderBinding() {
        context->PSSetConstantBuffers(6, 1, &oldBuffer); context->PSSetShaderResources(30, rtLedShaderPanels, oldViews); context->PSSetSamplers(2, 1, &oldSampler);
        SafeRelease(oldBuffer); SafeRelease(oldSampler);
        for (auto*& view : oldViews) SafeRelease(view);
    }
    RtLedShaderBinding(const RtLedShaderBinding&) = delete;
    RtLedShaderBinding& operator=(const RtLedShaderBinding&) = delete;
};

const RtLedPlayer* RtLedEmitter(glm::vec3 at)
{
    for (const auto& [_, p] : rtLedPlayers) {
        if (!p.active) continue;
        float distance = 0;
        const auto uv = p.panel.Uv(at, &distance);
        if (distance > (p.panel.translucent ? 7.0f : 4.0f)) continue;
        if (uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1) return &p;
    }
    return nullptr;
}

glm::vec3 RtLedEmission(const RtLedPlayer& p, glm::vec3 at)
{
    const auto uv = p.panel.Uv(at);
    glm::vec3 sum(0);
    for (int y = -3; y <= 3; ++y) for (int x = -5; x <= 5; ++x) {
        const auto q = glm::clamp(uv + glm::vec2(x * 0.057f, y * 0.14f), glm::vec2(0), glm::vec2(0.9999f));
        const auto index = 4 * (UINT(q.y * rtLedHeight) * rtLedWidth + UINT(q.x * rtLedWidth));
        const glm::vec3 s = glm::vec3(p.pixels[index+2], p.pixels[index+1], p.pixels[index]) / 255.0f;
        sum += glm::mix(s / 12.92f, glm::pow((s + 0.055f) / 1.055f, glm::vec3(2.4f)), glm::greaterThan(s, glm::vec3(0.04045f)));
    }
    return sum * (1.2f / 77.0f);
}

struct RtLedImportResult {
    std::string key;
    RtLedBinding binding;
    std::string error;
};
std::future<RtLedImportResult> rtLedImport;

bool RunRtLedFfmpeg(const std::filesystem::path& exe, std::wstring args)
{
    // Windows file names cannot contain a quote. Pass native paths directly to FFmpeg without a shell.
    auto command = L"\"" + exe.wstring() + L"\" " + args;
    STARTUPINFOW startup{}; startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &startup, &process)) return false;
    CloseHandle(process.hThread);
    DWORD result = 1;
    if (WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0)
        GetExitCodeProcess(process.hProcess, &result);
    CloseHandle(process.hProcess);
    return result == 0;
}

bool BeginRtLedImport(const RtLedPanel& panel, const std::filesystem::path& file)
{
    if (rtLedImport.valid()) return false;
    const auto exe = Components::GetFFmpegPath();
    rtLedMessage = "Importing video...";
    const auto previous = RtLedGetBinding(panel);
    rtLedImport = std::async(std::launch::async, [panel, file, exe, previous]() {
        RtLedImportResult result{panel.key, previous};
        result.binding.enabled = true;
        try {
            result.binding.asset = std::format("clip-{}", std::chrono::system_clock::now().time_since_epoch().count());
            const auto label = file.filename().u8string();
            result.binding.label.assign(label.begin(), label.end());
            const auto video = RtLedCachePath(result.binding.asset, ".bgra");
            const auto audio = RtLedCachePath(result.binding.asset, ".pcm");
            std::filesystem::create_directories(video.parent_path());
            const auto input = L"-nostdin -v error -n -protocol_whitelist file,pipe -i \"" + file.wstring() + L"\" ";
            const auto ar = std::clamp(panel.aspect, 0.35f, 6.0f);
            const auto filter = std::format(L"fps=24,crop='min(iw,ih*{0:.5f})':'min(ih,iw/{0:.5f})',scale=480:204:flags=lanczos", ar);
            if (!RunRtLedFfmpeg(exe, input + L"-map 0:v:0 -an -vf \"" + filter +
                               L"\" -c:v rawvideo -pix_fmt bgra -f rawvideo \"" + video.wstring() + L"\"")) {
                std::filesystem::remove(video);
                result.error = "FFmpeg could not import the video. Check the file and available disk space.";
                return result;
            }
            const auto samples = std::filesystem::file_size(video) / rtLedFrameSize * (rtLedSampleRate / rtLedFps);
            const auto af = std::format(L"aresample=48000:async=1:first_pts=0,apad,atrim=end_sample={}", samples);
            if (!RunRtLedFfmpeg(exe, input + L"-map 0:a:0 -af \"" + af + L"\" -ac 1 -c:a pcm_s16le -f s16le \"" + audio.wstring() + L"\""))
                std::filesystem::remove(audio); // Silent videos are valid.
        } catch (const std::exception& e) {
            result.error = e.what();
        }
        return result;
    });
    return true;
}

void EnableRtLedPlayback()
{
    labSettings.enabled = true;
    rtSettings.enabled = true;
    rtSettings.ledVideo = true;
    if (rtSettings.debugView < 7 || rtSettings.debugView > 8) rtSettings.debugView = 8;
}

void FinishRtLedImport()
{
    if (!rtLedImport.valid() || rtLedImport.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    const auto result = rtLedImport.get();
    if (!result.error.empty()) { rtLedMessage = result.error; LOG_WARN("LED Screens: {}", rtLedMessage); return; }
    const bool saved = SaveRtLedBinding(result.key, result.binding);
    if (saved) EnableRtLedPlayback();
    rtLedMessage = saved ? "Video assigned." : "Could not save the screen assignment.";
    LOG_INFO("LED Screens: {} {}", rtLedMessage, result.binding.label);
}
