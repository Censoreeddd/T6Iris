// Emitter lights for the DXR helper. Included from RtHelper.inl.
// Glowing surfaces (lamps, strips, video walls, glowing table tops) are grouped into small area lights. Their colour is the colour the GAME draws
// them with (sampled from the frame wherever a sample point is visible, so animated screens drive the room), smoothed over time.
// The list goes to the helper through shared memory "Local\BO2RT_Emitters"; the helper lights every surface from it with fixed shadow-ray
// targets, so the direct light has no random noise.
constexpr unsigned RT_MAX_EMITTERS = 768;   // size of the shared-memory list
constexpr unsigned RT_LIT_EMITTERS = 128;   // lights actually published per frame: every pixel loops over them (768 reset the graphics driver)
constexpr unsigned RT_EMITTER_SAMPLES = 8;
constexpr unsigned RT_MAX_EMITTER_GROUPS = 8192;   // all groups of a map are sampled; the RT_MAX_EMITTERS that matter around the camera are published
struct RtEmitter { glm::vec3 position; float radius; glm::vec3 normal; float area; glm::vec3 second; glm::vec3 color; glm::vec3 sample[RT_EMITTER_SAMPLES]; bool seen; const void* material; float coneCosine; bool fixture; bool steady;
    std::string materialName;   // owned: a view into BuildRtEmitters' local cell keys dangled once it returned and crashed the game at random
};
struct RtEmitterShared { std::uint32_t seq, count, pad[2]; float data[RT_MAX_EMITTERS * 16]; };   // per emitter: pos+radius, normal+area, colour, second point
std::vector<RtEmitter> rtEmitters;
std::shared_ptr<const LabGeometry> rtEmitterWorld;
std::uint64_t rtEmitterRevision = 0;
HANDLE rtEmMap = nullptr; RtEmitterShared* rtEm = nullptr;
// every group of the map, for the helper's light grid (lights per surface instead of one list around the camera)
struct RtAllLightsShared { std::uint32_t seq, count, pad[2]; float data[RT_MAX_EMITTER_GROUPS * 16]; };
HANDLE rtAllMap = nullptr; RtAllLightsShared* rtAll = nullptr;
ID3D11Buffer* rtEmPointBuffer = nullptr; ID3D11ShaderResourceView* rtEmPointSRV = nullptr;
ID3D11Texture2D *rtEmTex = nullptr, *rtEmStaging = nullptr; ID3D11RenderTargetView* rtEmRTV = nullptr;
ID3D11PixelShader* rtEmPS = nullptr; ID3D11Buffer* rtEmCb = nullptr;
bool rtEmPending = false;
std::map<const void*, glm::vec3> rtEmTexture;   // each material's average texture colour (linear), read back once per map
const void* rtEmTextureFor = nullptr;

// Lamps the camera has never had on screen need a brightness too. Their material's texture says what colour they are; how
// much brighter or dimmer the game draws glowing surfaces than that is measured on the ones that have been seen.
void RtEmitterTextureColours()
{
    if (rtEmTextureFor == rtEmitterWorld.get() || rtMatTableDirty || !rtMatTex || rtMatSrvs.empty()) return;
    D3D11_TEXTURE2D_DESC td{}; rtMatTex->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &staging))) return;
    context->CopyResource(staging, rtMatTex);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &m))) {
        const auto* h = static_cast<const std::uint16_t*>(m.pData);
        rtEmTexture.clear();
        for (std::size_t i = 0; i < td.Width && i < rtMatSrvs.size(); ++i)
            rtEmTexture[rtMatSrvs[i]] = glm::vec3(RtHalf(h[i * 4]), RtHalf(h[i * 4 + 1]), RtHalf(h[i * 4 + 2]));
        context->Unmap(staging, 0); rtEmTextureFor = rtEmitterWorld.get();
        LOG_INFO("RT emitters: texture colours of {} materials read", rtEmTexture.size());
    }
    staging->Release();
}
constexpr char RT_EMITTER_SHADER[] = R"HLSL(
cbuffer Cam : register(b3) { float4 eye; float4 fwd; float4 left; float4 up; };
Texture2D<float4> image : register(t0);
Texture2D<float4> gNormal : register(t1);   // xyz normal, w forward distance
Buffer<float4> points : register(t2);       // 8 sample points per emitter
SamplerState pointClamp : register(s0);
float4 main(float4 position : SV_POSITION) : SV_Target {
    uint index=(uint)position.x;
    float3 sum=0; float n=0;
    [loop] for(uint s=0;s<8;s++) {
        float3 v=points.Load(index*8+s).xyz-eye.xyz; float z=dot(v,fwd.xyz);
        if(z<=1) continue;
        float2 uv=float2(0.5-0.5*dot(v,left.xyz)/(z*fwd.w), 0.5-0.5*dot(v,up.xyz)/(z*left.w));
        if(any(uv<=0) || any(uv>=1)) continue;
        float d=gNormal.SampleLevel(pointClamp,uv,0).w;
        if(d<=0 || abs(d-z)>max(6,z*0.02)) continue;   // hidden behind something else
        sum+=pow(max(image.SampleLevel(pointClamp,uv,0).rgb,0),2.2); n+=1;
    }
    return n>0 ? float4(sum/n,1) : float4(0,0,0,0);
}
)HLSL";

void ReleaseRtEmitters()
{
    SafeRelease(rtEmPointSRV); SafeRelease(rtEmPointBuffer); SafeRelease(rtEmRTV); SafeRelease(rtEmTex); SafeRelease(rtEmStaging); SafeRelease(rtEmPS); SafeRelease(rtEmCb);
    rtEmitters.clear(); rtEmitterWorld.reset(); rtEmPending = false;
}

// The three reflector bowls of the work light are separate open meshes. The
// boundary ring is the mouth, so it gives the axis even when the prop is rotated.
void AddRtProjectorHeads(const LabGeometry& mesh, const LabGeometry::MaterialRange& range)
{
    using VertexKey = std::tuple<int, int, int>;
    std::map<VertexKey, unsigned> ids;
    std::vector<glm::vec3> vertices;
    std::vector<unsigned> parent;
    std::vector<std::array<unsigned, 3>> triangles;
    auto root = [&](unsigned index) {
        while (parent[index] != index) index = parent[index];
        return index;
    };
    for (std::size_t first = range.first; first + 2 < std::min<std::size_t>(mesh.triangles.size(), range.first + range.count); first += 3) {
        std::array<unsigned, 3> triangle{};
        for (unsigned i = 0; i < triangle.size(); ++i) {
            const auto& p = mesh.triangles[first + i];
            const VertexKey key{static_cast<int>(std::lround(p.x * 100)), static_cast<int>(std::lround(p.y * 100)), static_cast<int>(std::lround(p.z * 100))};
            const auto [it, added] = ids.emplace(key, static_cast<unsigned>(vertices.size()));
            if (added) {
                vertices.push_back(p);
                parent.push_back(it->second);
            }
            triangle[i] = it->second;
        }
        parent[root(triangle[1])] = root(triangle[0]);
        parent[root(triangle[2])] = root(triangle[0]);
        triangles.push_back(triangle);
    }
    struct Bowl {
        glm::vec3 sum{0};
        unsigned count = 0;
        std::map<std::pair<unsigned, unsigned>, unsigned> edges;
        std::vector<glm::vec3> samples;
    };
    std::map<unsigned, Bowl> bowls;
    for (const auto& t : triangles) {
        auto& bowl = bowls[root(t[0])];
        glm::vec3 centre(0);
        for (unsigned i = 0; i < t.size(); ++i) {
            const auto edge = std::minmax(t[i], t[(i + 1) % t.size()]);
            ++bowl.edges[{edge.first, edge.second}];
            centre += vertices[t[i]];
        }
        ++bowl.count;
        bowl.sum += centre;
        bowl.samples.push_back(centre / 3.0f);
    }
    for (const auto& [_, bowl] : bowls) {
        glm::vec3 mouth(0);
        std::vector<unsigned> rim;
        for (const auto& [edge, uses] : bowl.edges) if (uses == 1) {
            rim.push_back(edge.first);
            rim.push_back(edge.second);
            mouth += vertices[edge.first] + vertices[edge.second];
        }
        if (rim.size() < 16) continue;
        mouth /= static_cast<float>(rim.size());
        const glm::vec3 forward = mouth - bowl.sum / (3.0f * bowl.count);
        if (glm::dot(forward, forward) < 1.0f) continue;
        RtEmitter emitter{};
        emitter.position = emitter.second = mouth;
        emitter.normal = glm::normalize(forward);
        for (unsigned i : rim) emitter.radius += glm::distance(vertices[i], mouth);
        emitter.radius /= static_cast<float>(rim.size());
        if (emitter.radius < 3.0f) continue;
        emitter.area = 3.14159265f * emitter.radius * emitter.radius;
        emitter.color = glm::vec3(0.05f);
        emitter.material = range.colorSrv;
        emitter.materialName = range.material;
        emitter.coneCosine = 0.79f;
        emitter.steady = true;
        for (unsigned i = 0; i < RT_EMITTER_SAMPLES; ++i)
            emitter.sample[i] = bowl.samples[i * bowl.samples.size() / RT_EMITTER_SAMPLES];
        rtEmitters.push_back(emitter);
        LOG_INFO("RT projector: mouth ({:.1f}, {:.1f}, {:.1f}), direction ({:.3f}, {:.3f}, {:.3f})",
            mouth.x, mouth.y, mouth.z, emitter.normal.x, emitter.normal.y, emitter.normal.z);
    }
}
// Group the glowing triangles of the map by material and 96-unit cell.
void BuildRtEmitters()
{
    rtEmitterWorld = rtBuiltFrom; rtEmitterRevision = rtWorldEmitterRevision; rtEmitters.clear(); rtEmPending = false; rtEmTextureFor = nullptr;
    SafeRelease(rtEmPointSRV); SafeRelease(rtEmPointBuffer); SafeRelease(rtEmRTV); SafeRelease(rtEmTex); SafeRelease(rtEmStaging);
    if (!rtBuiltFrom) return;
    struct Cell { glm::vec3 weighted{0}, normal{0}; float area = 0; std::vector<glm::vec3> centres; bool fixture = false, steady = false; };
    std::map<std::tuple<const void*, int, int, int, std::string>, Cell> cells;
    for (const auto& range : rtBuiltFrom->materialRanges) {
        if (RtIsPaintedGlow(range)) continue;   // painted light, not a lamp: not even when its emission was set by hand
        const float gain = RtRangeEmission(range);
        const auto keyName = RtWorldLookKey(range, rtBuiltFrom->world);
        const auto* look = FindRtWorldLook(keyName);
        if (!(gain > 0 || RtIsGlowOverlay(range) || (look && look->emission > 0))) continue;
        if (range.material == "mc/mtl_ctl_light_spotlight_generator_on") {
            AddRtProjectorHeads(*rtBuiltFrom, range);
            continue;
        }
        const auto base = RtBaseMaterial(range.material);
        const bool fixture = base.find("fluorescent") != base.npos || base.find("ceiling_light") != base.npos ||
                             base.find("ceiling_lamp") != base.npos;
        const bool steady = base.find("pulse") == base.npos && base.find("flicker") == base.npos &&
                            base.find("blink") == base.npos &&
                            (fixture || base.find("light_strip") != base.npos ||
                             base.find("light_backlit_glass") != base.npos);
        for (std::size_t i = range.first; i + 2 < static_cast<std::size_t>(range.first) + range.count && i + 2 < rtBuiltFrom->triangles.size(); i += 3) {
            const glm::vec3 a = rtBuiltFrom->triangles[i], b = rtBuiltFrom->triangles[i + 1], c = rtBuiltFrom->triangles[i + 2];
            const glm::vec3 cross = glm::cross(b - a, c - a); const float area = 0.5f * glm::length(cross);
            if (!(area > 0.01f)) continue;
            const glm::vec3 centre = (a + b + c) / 3.0f, key = glm::floor(centre / 96.0f);
            auto& cell = cells[{range.colorSrv, static_cast<int>(key.x), static_cast<int>(key.y), static_cast<int>(key.z), keyName}];
            cell.fixture |= fixture;
            cell.steady |= steady;
            cell.weighted += centre * area; cell.normal += cross * 0.5f; cell.area += area; cell.centres.push_back(centre);
        }
    }
    for (auto& [key, cell] : cells) {
        if (cell.area < 4.0f) continue;
        RtEmitter e{}; e.position = cell.weighted / cell.area; e.area = cell.area; e.normal = cell.normal / cell.area; e.radius = std::sqrt(cell.area / 3.14159265f);
        // the emitter point must lie on the surface (a ring of triangles has its average in empty space): take the centre nearest the average
        auto nearest = std::min_element(cell.centres.begin(), cell.centres.end(), [&](const glm::vec3& l, const glm::vec3& r) { return glm::distance(l, e.position) < glm::distance(r, e.position); });
        auto farthest = std::max_element(cell.centres.begin(), cell.centres.end(), [&](const glm::vec3& l, const glm::vec3& r) { return glm::distance(l, *nearest) < glm::distance(r, *nearest); });
        e.position = *nearest; e.second = *farthest; e.color = glm::vec3(0.05f); e.seen = false;
        for (unsigned s = 0; s < RT_EMITTER_SAMPLES; ++s) e.sample[s] = cell.centres[(cell.centres.size() * s) / RT_EMITTER_SAMPLES];
        e.material = std::get<0>(key); e.fixture = cell.fixture; e.steady = cell.steady; e.materialName = std::get<4>(key);
        rtEmitters.push_back(e);
    }
    std::sort(rtEmitters.begin(), rtEmitters.end(), [](const RtEmitter& l, const RtEmitter& r) { return l.area > r.area; });
    const std::size_t total = rtEmitters.size();
    if (rtEmitters.size() > RT_MAX_EMITTER_GROUPS) rtEmitters.resize(RT_MAX_EMITTER_GROUPS);
    LOG_INFO("RT emitters: {} glowing surface groups ({} sampled, up to {} lighting at once)", total, rtEmitters.size(), RT_MAX_EMITTERS);
    if (rtEmitters.empty()) return;
    std::vector<glm::vec4> points; points.reserve(rtEmitters.size() * RT_EMITTER_SAMPLES);
    for (const auto& e : rtEmitters) for (const auto& p : e.sample) points.emplace_back(p, 1.0f);
    D3D11_TEXTURE2D_DESC td{}; td.Width = static_cast<UINT>(rtEmitters.size()); td.Height = 1; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    D3D11_TEXTURE2D_DESC sd = td; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (!MakeRtBuffer(points.data(), points.size() * sizeof(glm::vec4), &rtEmPointBuffer, &rtEmPointSRV) || FAILED(device->CreateTexture2D(&td, nullptr, &rtEmTex))
        || FAILED(device->CreateRenderTargetView(rtEmTex, nullptr, &rtEmRTV)) || FAILED(device->CreateTexture2D(&sd, nullptr, &rtEmStaging))) {
        LOG_ERROR("RT emitters: could not create the colour sampling resources"); SafeRelease(rtEmPointSRV);
    }
}

// Once per frame, inside RunRtDenoise's saved state (full-screen triangle vertex shader bound): refresh the live colours and publish the list.
void RtEmittersUpdate(const LabConstants& c, UINT w, UINT h)
{
    if (rtEmitterWorld != rtBuiltFrom || rtEmitterRevision != rtWorldEmitterRevision) BuildRtEmitters();
    if (rtEmitters.empty() && rtMapLightData.empty() && rtExtraLights.empty()) {
        if (rtAll && rtAll->count) {
            rtAll->seq |= 1u;
            MemoryBarrier();
            rtAll->count = 0;
            MemoryBarrier();
            ++rtAll->seq;
        }
        if (rtEm && rtEm->count) {
            rtEm->seq |= 1u;
            MemoryBarrier();
            rtEm->count = 0;
            MemoryBarrier();
            ++rtEm->seq;
        }
        return;
    }
    if (!rtEmPS && !CompileRtPixel(RT_EMITTER_SHADER, sizeof(RT_EMITTER_SHADER) - 1, "RtEmitters", "main", &rtEmPS)) return;
    if (!rtEmCb) {
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 64; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&bd, nullptr, &rtEmCb))) return;
    }
    // collect the previous pass without stalling the GPU
    if (rtEmPending && rtEmStaging) {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(context->Map(rtEmStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) {
            const auto* texel = static_cast<const std::uint16_t*>(m.pData);
            for (std::size_t i = 0; i < rtEmitters.size(); ++i) {
                if (RtHalf(texel[i * 4 + 3]) <= 0.5f) continue;   // not visible now: keep the last colour
                const glm::vec3 live(RtHalf(texel[i * 4]), RtHalf(texel[i * 4 + 1]), RtHalf(texel[i * 4 + 2]));
                auto& e = rtEmitters[i];
                e.color = e.seen ? glm::mix(e.color, live, 0.35f) : live; e.seen = true;
            }
            context->Unmap(rtEmStaging, 0); rtEmPending = false;
        }
    }
    if (!rtEmPending && rtEmPointSRV && blurFrameView && rtGbNormalSRV) {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(context->Map(rtEmCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { std::memcpy(m.pData, &c.eye, 64); context->Unmap(rtEmCb, 0); }
        D3D11_VIEWPORT small_{0, 0, static_cast<float>(rtEmitters.size()), 1, 0, 1}, full{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1};
        ID3D11ShaderResourceView* views[3] = {blurFrameView, rtGbNormalSRV, rtEmPointSRV}; ID3D11ShaderResourceView* none[3]{};
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->RSSetViewports(1, &small_);
        context->PSSetShaderResources(0, 3, views); context->PSSetSamplers(0, 1, &pointSampler); context->PSSetConstantBuffers(3, 1, &rtEmCb);
        context->OMSetRenderTargets(1, &rtEmRTV, nullptr); context->PSSetShader(rtEmPS, nullptr, 0); context->Draw(3, 0);
        context->OMSetRenderTargets(0, nullptr, nullptr); context->PSSetShaderResources(0, 3, none); context->RSSetViewports(1, &full);
        context->CopyResource(rtEmStaging, rtEmTex); rtEmPending = true;
    }
    if (!rtEm) {
        rtEmMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(RtEmitterShared), L"Local\\BO2RT_Emitters");
        if (!rtEmMap) return;
        rtEm = static_cast<RtEmitterShared*>(MapViewOfFile(rtEmMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(RtEmitterShared)));
        if (!rtEm) { CloseHandle(rtEmMap); rtEmMap = nullptr; return; }
        rtEm->seq = 0; rtEm->count = 0;
    }
    // A group never seen yet borrows the average colour of the seen groups with the same material.
    std::map<const void*, std::pair<glm::vec3, float>> byMaterial; std::size_t seen = 0;
    for (const auto& e : rtEmitters) if (e.seen) { auto& m = byMaterial[e.material]; if (m.second == 0) m.first = glm::vec3(0); m.first += e.color; m.second += 1; ++seen; }
    RtEmitterTextureColours();
    float drawnOverTexture = 1.0f;   // brightness the game draws glowing surfaces at, relative to their texture
    {
        float drawn = 0, texture = 0;
        for (const auto& [material, sum] : byMaterial) {
            const auto it = rtEmTexture.find(material); if (it == rtEmTexture.end()) continue;
            const glm::vec3 average = sum.first / sum.second;
            drawn += (average.r + average.g + average.b) * sum.second; texture += (it->second.r + it->second.g + it->second.b) * sum.second;
        }
        if (texture > 0.01f) drawnOverTexture = std::clamp(drawn / texture, 0.3f, 3.0f);
    }
    auto colorOf = [&](const RtEmitter& e) {
        if (const auto* panel = RtLedEmitter(e.position)) return RtLedEmission(*panel, e.position);
        const auto seenMaterial = byMaterial.find(e.material);
        const auto texture = rtEmTexture.find(e.material);
        glm::vec3 colour = e.color;
        if (!e.seen) {
            if (seenMaterial != byMaterial.end())
                colour = seenMaterial->second.first / seenMaterial->second.second;
            else if (rtSettings.unseenLights && texture != rtEmTexture.end())
                colour = texture->second * drawnOverTexture;
        }
        if (e.steady && (e.seen || rtSettings.unseenLights)) {
            // A steady fixture can project onto its housing or a dark decal in the game image.
            // Use the texture's colour when that readback is too dark to represent a lit fixture.
            const glm::vec3 reference = texture != rtEmTexture.end() ? texture->second * 0.5f : glm::vec3(0.05f);
            constexpr glm::vec3 luma{0.299f, 0.587f, 0.114f};
            if (glm::dot(colour, luma) < glm::dot(reference, luma))
                colour = reference;
        }
        return colour;
    };
    if (!rtAll) {
        if (!rtAllMap) rtAllMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(RtAllLightsShared), L"Local\\BO2RT_AllLights");
        if (rtAllMap) rtAll = static_cast<RtAllLightsShared*>(MapViewOfFile(rtAllMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(RtAllLightsShared)));
    }
    // Same records feed both the world grid and the temporary list around the camera.
    struct PublishedLight { glm::vec4 positionSize, axisArea, colourGain, sampleCone; };
    static_assert(sizeof(PublishedLight) == 64);
    const std::size_t mapCount = rtSh && rtSh->pad == 0x4d41504cu && !rtSettings.pathTrace && rtSettings.mapGain > 0
        ? std::min<std::size_t>(rtMapLightData.size()/4, RT_MAX_EMITTER_GROUPS) : 0;
    const std::size_t meshCount = std::min<std::size_t>(rtEmitters.size(), RT_MAX_EMITTER_GROUPS-mapCount);
    std::vector<PublishedLight> published;
    published.reserve(meshCount+mapCount);
    for (std::size_t i = 0; i < meshCount; ++i) {
        const auto& e = rtEmitters[i];
        bool pairedFixture = false;
        if (e.fixture) for (std::size_t j=0; j<mapCount; ++j) {
            const auto& mapPosition = rtMapLightData[j*4];
            const auto& mapAxis = rtMapLightData[j*4+1];
            const glm::vec3 delta = glm::vec3(mapPosition)-e.position;
            if (glm::dot(delta,delta) > 48.0f*48.0f || mapPosition.w <= 48.0f) continue;
            // Match an omni light or a spot aligned with a face of this fixture.
            if (mapAxis.w <= -0.999f || glm::length(e.normal) < 0.3f ||
                std::abs(glm::dot(glm::normalize(e.normal),glm::vec3(mapAxis))) > 0.6f) {
                pairedFixture = true;
                break;
            }
        }
        const auto* look = FindRtWorldLook(e.materialName);
        const float gain = rtSettings.emitterGain * (look ? look->cast : 1.f);
        const glm::vec3 colour = look && look->emission >= 0 ? RtWorldEmission(*look) : colorOf(e);
        // Grid cells store indices into this array while the helper refreshes its RGB every frame.
        // Keep dark and disabled emitters in their slots, including black frames of LED videos.
        published.push_back({{e.position,e.radius},{e.normal,e.area},
                             {colour*std::max(gain, 0.0f),pairedFixture ? -gain : gain},{e.second,e.coneCosine}});
    }
    for (std::size_t i=0; i<mapCount; ++i) {
        const auto* light=rtMapLightData.data()+i*4;
        const float radius=rtSettings.mapShadows ? light[3].x*rtSettings.mapSoftness : 0.0f;
        // Negative area marks a native light and stores its range. Cone axis follows the map's convention.
        published.push_back({{glm::vec3(light[0]),radius},{glm::vec3(light[1]),-light[0].w},
                             {glm::vec3(light[2])*rtSettings.mapGain,rtSettings.emitterGain},
                             {light[2].w,rtSettings.mapShadows ? 1.0f : 0.0f,0.0f,light[1].w}});
    }
    // Custom lights past the first 8 had no traced path at all (the native lights are off while ray tracing): they were simply dark.
    // Same record as a map light: range, cone, shadows; their colour as the scene lights carry it.
    for (const auto& l : rtExtraLights) {
        if (published.size() >= RT_MAX_EMITTER_GROUPS) break;
        published.push_back({{l.position,0.0f},{l.direction,-l.radius},{l.color,rtSettings.emitterGain},{l.innerCos,1.0f,0.0f,l.outerCos}});
    }
    if (rtAll) {
        rtAll->seq = rtAll->seq | 1u; MemoryBarrier();
        if (!published.empty()) std::memcpy(rtAll->data,published.data(),published.size()*sizeof(PublishedLight));
        rtAll->count = static_cast<std::uint32_t>(published.size());
        MemoryBarrier(); rtAll->seq = rtAll->seq + 1;
    }
    const glm::vec3 eye(c.eye);
    std::vector<std::pair<float, std::size_t>> ranked; ranked.reserve(published.size());
    for (std::size_t i=0; i<published.size(); ++i) {
        const auto& e = published[i];
        const glm::vec3 d = glm::vec3(e.positionSize)-eye, colour(e.colourGain);
        const float distanceSquared = glm::dot(d,d);
        const float energy = glm::dot(colour,glm::vec3(0.299f,0.587f,0.114f));
        if (energy <= 0.0f) continue;   // the camera fallback does not need zero-energy entries
        const float area = e.axisArea.w;
        const float reach = area < 0 ? std::clamp(1.0f-std::sqrt(distanceSquared)/-area,0.0f,1.0f) : 0.0f;
        const float score = area < 0 ? energy*reach*reach/(1.0f+distanceSquared*0.00006f)
                                     : area*(0.02f+energy)/(distanceSquared+area+10000.0f);
        ranked.emplace_back(score,i);
    }
    const std::size_t used = std::min<std::size_t>(ranked.size(), RT_LIT_EMITTERS);
    std::partial_sort(ranked.begin(), ranked.begin() + std::min(used + 1, ranked.size()), ranked.end(), [](const auto& l, const auto& r) { return l.first > r.first; });
    // lights close to the cut-off fade out, so one entering or leaving the list does not pop
    const float cutoff = used < ranked.size() ? ranked[used].first : 0.0f;
    static unsigned logFrame = 0;
    if ((logFrame++ % 600) == 0) {
        glm::vec3 mean(0); for (const auto& e : rtEmitters) if (e.seen) mean += e.color; if (seen) mean /= static_cast<float>(seen);
        std::size_t guessed = 0; for (const auto& e : rtEmitters) if (!e.seen && !byMaterial.count(e.material)) ++guessed;
        LOG_INFO("RT emitters: {} of {} seen so far, mean linear colour ({:.3f},{:.3f},{:.3f}); {} of a material never seen, drawn / texture {:.2f}", seen, rtEmitters.size(), mean.r, mean.g, mean.b, guessed, drawnOverTexture);
    }
    rtEm->seq = rtEm->seq + 1; MemoryBarrier();
    for (std::size_t i = 0; i < used; ++i) {
        auto light = published[ranked[i].second];
        const float fade = cutoff > 0 ? std::clamp(ranked[i].first / cutoff - 1.0f, 0.0f, 1.0f) : 1.0f;
        light.colourGain = glm::vec4(glm::vec3(light.colourGain)*fade,light.colourGain.w);
        std::memcpy(rtEm->data+i*16,&light,sizeof(light));
    }
    rtEm->count = static_cast<std::uint32_t>(used);
    MemoryBarrier(); rtEm->seq = rtEm->seq + 1;
}
