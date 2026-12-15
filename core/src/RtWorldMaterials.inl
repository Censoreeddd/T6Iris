// Shared overrides are keyed by the exact engine material name.
struct RtWorldLook {
    float metallic = -1, roughness = -1, ior = -1, emission = -1, cast = 1, opacity = -1;
    glm::vec3 colour{1};
    unsigned slot = 0;
};
constexpr unsigned rtWorldLookLimit = 256;
std::map<std::string, RtWorldLook, std::less<>> rtWorldLooks;
std::uint64_t rtWorldLookRevision = 1, rtWorldLookUploaded = 0, rtWorldEmitterRevision = 1;
std::uint64_t rtWorldGlassRevision = 1;   // changes when a material turns into glass or back: the ray-traced scene is rebuilt without it
ID3D11ShaderResourceView* rtWorldLookSRV = nullptr;
std::uint64_t rtWorldPartRevision = 1;
bool rtWorldHasInstances = false;

void LoadRtWorldLooks()
{
    static bool loaded = false;
    if (loaded) return;
    loaded = true;
    try {
        std::ifstream file(PathUtils::GetModPath() / "rt-map-materials.json");
        if (!file) return;
        const auto json = nlohmann::json::parse(file);
        for (const auto& [name, value] : json.items()) {
            if (name.empty() || !value.is_object() || rtWorldLooks.size() >= rtWorldLookLimit) continue;
            RtWorldLook look;
            auto number = [&](const char* key, float fallback, float lo, float hi) {
                const float n = value.value(key, fallback);
                return std::isfinite(n) ? std::clamp(n, lo, hi) : fallback;
            };
            look.metallic = number("metallic", -1, -1, 1);
            look.roughness = number("roughness", -1, -1, 1);
            look.ior = number("ior", -1, -1, 30);
            look.emission = number("emission", -1, -1, 32);
            look.cast = number("cast", 1, 0, 8);
            look.opacity = number("opacity", -1, -1, 1);
            look.colour = {number("red", 1, 0, 1), number("green", 1, 0, 1), number("blue", 1, 0, 1)};
            rtWorldLooks.emplace(name, look);
            rtWorldHasInstances |= name.find("#instance:") != std::string::npos;
            if (look.opacity >= 0) ++rtWorldGlassRevision;   // saved glass: a scene built before loading must be rebuilt
        }
    } catch (const std::exception& e) {
        LOG_WARN("Map materials: could not read overrides ({})", e.what());
    }
}

bool SaveRtWorldLooks()
{
    const auto path = PathUtils::GetModPath() / "rt-map-materials.json";
    auto temp = path;
    temp += ".tmp";
    try {
        auto json = nlohmann::json::object();
        for (const auto& [name, look] : rtWorldLooks)
            json[name] = {{"metallic", look.metallic}, {"roughness", look.roughness}, {"ior", look.ior},
                {"emission", look.emission}, {"cast", look.cast}, {"opacity", look.opacity}, {"red", look.colour.r}, {"green", look.colour.g}, {"blue", look.colour.b}};
        std::ofstream file(temp, std::ios::trunc);
        file << json.dump(2);
        file.close();
        return file && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    } catch (const std::exception& e) {
        LOG_WARN("Map materials: could not save overrides ({})", e.what());
        return false;
    }
}

const RtWorldLook* FindRtWorldLook(std::string_view name)
{
    const auto it = rtWorldLooks.find(name);
    return it == rtWorldLooks.end() ? nullptr : &it->second;
}

std::string RtWorldInstanceKey(const LabGeometry::MaterialRange& range, std::string_view world)
{
    return std::format("{}#instance:{}:{}", range.material, world, range.first);
}
std::string RtWorldLookKey(const LabGeometry::MaterialRange& range, std::string_view world)
{
    if (rtWorldHasInstances) {
        auto instance = RtWorldInstanceKey(range, world);
        if (rtWorldLooks.contains(instance)) return instance;
    }
    if (!range.part.empty()) {
        auto key = range.material + "#" + range.part;
        if (rtWorldLooks.contains(key)) return key;
    }
    return range.material;
}

glm::vec3 RtWorldEmission(const RtWorldLook& look)
{
    return glm::pow(look.colour, glm::vec3(2.2f)) * std::max(look.emission, 0.f);
}

void UploadRtWorldLooks()
{
    LoadRtWorldLooks();
    if (rtWorldLookUploaded == rtWorldLookRevision) return;
    SafeRelease(rtWorldLookSRV);
    if (rtWorldLooks.empty()) {
        rtWorldLookUploaded = rtWorldLookRevision;
        return;
    }

    std::vector<glm::vec4> data;
    data.reserve(rtWorldLooks.size() * 2);
    for (auto& [_, look] : rtWorldLooks) {
        look.slot = static_cast<unsigned>(data.size() / 2) + 1;
        data.emplace_back(look.metallic, look.roughness, look.ior, look.opacity);
        data.emplace_back(RtWorldEmission(look), look.emission >= 0 ? 1.f : 0.f);
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = 2;
    desc.Height = static_cast<UINT>(rtWorldLooks.size());
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{data.data(), static_cast<UINT>(2 * sizeof(glm::vec4)), 0};
    ID3D11Texture2D* texture = nullptr;
    if (SUCCEEDED(device->CreateTexture2D(&desc, &init, &texture))) {
        if (SUCCEEDED(device->CreateShaderResourceView(texture, nullptr, &rtWorldLookSRV))) rtWorldLookUploaded = rtWorldLookRevision;
        texture->Release();
    }
}

bool SetRtWorldLook(const std::string& material, const RtWorldLook* look)
{
    const auto it = rtWorldLooks.find(material);
    if (it == rtWorldLooks.end() && (!look || rtWorldLooks.size() >= rtWorldLookLimit)) return false;
    const bool wasEmissive = it != rtWorldLooks.end() && it->second.emission > 0;
    if (wasEmissive != (look && look->emission > 0)) ++rtWorldEmitterRevision;
    const bool wasGlass = it != rtWorldLooks.end() && it->second.opacity >= 0;
    if (wasGlass != (look && look->opacity >= 0)) ++rtWorldGlassRevision;   // only on or off: dragging the opacity slider stays instant
    const bool existed = it != rtWorldLooks.end();
    if (material.find('#') != std::string::npos && existed != (look != nullptr)) {
        ++rtWorldPartRevision;
        ++rtWorldEmitterRevision;
    }
    if (look) { rtWorldLooks[material] = *look; rtWorldHasInstances |= material.find("#instance:") != std::string::npos; }
    else rtWorldLooks.erase(it);
    ++rtWorldLookRevision;
    return true;
}

float RtWorldLookSlot(std::string_view material)
{
    const auto* look = FindRtWorldLook(material);
    return rtWorldLookSRV && look ? static_cast<float>(look->slot) : 0.f;
}

struct RtWorldLookBinding {
    ID3D11ShaderResourceView* previous = nullptr;
    RtWorldLookBinding() {
        context->PSGetShaderResources(40, 1, &previous);
        context->PSSetShaderResources(40, 1, &rtWorldLookSRV);
    }
    ~RtWorldLookBinding() {
        context->PSSetShaderResources(40, 1, &previous);
        SafeRelease(previous);
    }
};