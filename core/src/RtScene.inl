// Included inside D3D11.cpp's private namespace, after LightingLab.inl.
// CPU-built BVH over the static map triangles (LabGeometry::triangles), uploaded as two typed buffers and traced from the
// lighting lab's final pixel shader. Static geometry only. Debug views first: map alignment, sun visibility.
// RtSettings / rtSettings are declared at the top of LightingLab.inl (the request poller needs them).

#include "RtGBuffer.inl"
#include "RtFilmic.inl"
struct RtNode { glm::vec3 lo; float a; glm::vec3 hi; float b; }; // leaf: a=first tri (bits), b=count (bits); inner: a=left child (bits), b=0
static_assert(sizeof(RtNode) == 32);

struct RtBuilt
{
    std::vector<RtNode> nodes;
    std::vector<glm::vec2> texcoords;
    std::vector<glm::vec4> tris; // 3 entries per triangle: v0, v1, v2 (w unused)
    std::uint32_t triangleCount = 0;
    float buildMs = 0;
};

inline float RtBits(std::uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; }

// Binned SAH, 16 bins, leaf size <= 4.
// The game is 32-bit: on the nightclub (1.6 million triangles) this and RtCompactScene need most of what is free of the address space at
// once, and a first compile of the lighting shader leaves less of it. So the scratch is let go as early as it can be: the bounds before the
// output is made, the texture coordinates (taken by rvalue: emptied here) as soon as they are in the output.
RtBuilt BuildRtBvh(const std::vector<glm::vec3>& soup, const std::vector<float>& triMat, const std::vector<float>& emission, std::vector<glm::vec2>&& uvs)
{
    const auto started = std::chrono::steady_clock::now();
    RtBuilt out;
    const std::uint32_t n = static_cast<std::uint32_t>(soup.size() / 3);
    out.triangleCount = n;
    if (n == 0) return out;

    struct Prim { glm::vec3 lo, hi, c; };
    std::vector<Prim> prims(n);
    for (std::uint32_t i = 0; i < n; ++i) {
        const auto &a = soup[i * 3], &b = soup[i * 3 + 1], &c = soup[i * 3 + 2];
        prims[i].lo = glm::min(a, glm::min(b, c));
        prims[i].hi = glm::max(a, glm::max(b, c));
        prims[i].c = (prims[i].lo + prims[i].hi) * 0.5f;
    }
    std::vector<std::uint32_t> order(n);
    std::iota(order.begin(), order.end(), 0u);
    out.nodes.reserve(static_cast<std::size_t>(n) * 4 / 5 + 16);   // the nightclub needs 0.67 a triangle: no growing (which held the old block and the new one at once)

    struct Job { std::uint32_t node, first, count; };
    std::vector<Job> stack;
    out.nodes.push_back({});
    stack.push_back({0, 0, n});
    constexpr int BINS = 16;
    auto area = [](const glm::vec3& lo, const glm::vec3& hi) {
        const glm::vec3 d = glm::max(hi - lo, glm::vec3(0));
        return d.x * d.y + d.y * d.z + d.z * d.x;
    };
    while (!stack.empty()) {
        const Job job = stack.back(); stack.pop_back();
        glm::vec3 lo(1e30f), hi(-1e30f), clo(1e30f), chi(-1e30f);
        for (std::uint32_t i = job.first; i < job.first + job.count; ++i) {
            const auto& p = prims[order[i]];
            lo = glm::min(lo, p.lo); hi = glm::max(hi, p.hi);
            clo = glm::min(clo, p.c); chi = glm::max(chi, p.c);
        }
        auto makeLeaf = [&] {
            out.nodes[job.node] = {lo, RtBits(job.first), hi, RtBits(job.count)};
        };
        if (job.count <= 4) { makeLeaf(); continue; }
        const glm::vec3 ext = chi - clo;
        int axis = ext.x > ext.y ? (ext.x > ext.z ? 0 : 2) : (ext.y > ext.z ? 1 : 2);
        if (ext[axis] <= 1e-6f) { makeLeaf(); continue; }

        glm::vec3 blo[BINS], bhi[BINS]; std::uint32_t bcount[BINS]{};
        for (int b = 0; b < BINS; ++b) { blo[b] = glm::vec3(1e30f); bhi[b] = glm::vec3(-1e30f); }
        const float scale = BINS / ext[axis];
        auto binOf = [&](const Prim& p) { return std::min(BINS - 1, static_cast<int>((p.c[axis] - clo[axis]) * scale)); };
        for (std::uint32_t i = job.first; i < job.first + job.count; ++i) {
            const auto& p = prims[order[i]]; const int b = binOf(p);
            ++bcount[b]; blo[b] = glm::min(blo[b], p.lo); bhi[b] = glm::max(bhi[b], p.hi);
        }
        float rightArea[BINS]; std::uint32_t rightCount[BINS];
        { glm::vec3 l(1e30f), h(-1e30f); std::uint32_t c = 0;
          for (int b = BINS - 1; b > 0; --b) { l = glm::min(l, blo[b]); h = glm::max(h, bhi[b]); c += bcount[b]; rightArea[b] = area(l, h); rightCount[b] = c; } }
        float best = 1e30f; int split = -1;
        { glm::vec3 l(1e30f), h(-1e30f); std::uint32_t c = 0;
          for (int b = 0; b < BINS - 1; ++b) {
              l = glm::min(l, blo[b]); h = glm::max(h, bhi[b]); c += bcount[b];
              if (c == 0 || rightCount[b + 1] == 0) continue;
              const float cost = area(l, h) * c + rightArea[b + 1] * rightCount[b + 1];
              if (cost < best) { best = cost; split = b; }
          } }
        const float leafCost = area(lo, hi) * job.count;
        if (split < 0 || (job.count <= 8 && best >= leafCost)) { makeLeaf(); continue; }

        const auto middle = std::partition(order.begin() + job.first, order.begin() + job.first + job.count,
            [&](std::uint32_t id) { return binOf(prims[id]) <= split; });
        std::uint32_t leftCount = static_cast<std::uint32_t>(middle - (order.begin() + job.first));
        if (leftCount == 0 || leftCount == job.count) leftCount = job.count / 2; // degenerate: fall back to a median cut
        const std::uint32_t left = static_cast<std::uint32_t>(out.nodes.size());
        out.nodes.push_back({}); out.nodes.push_back({});
        out.nodes[job.node] = {lo, RtBits(left), hi, RtBits(0)};
        stack.push_back({left + 1, job.first + leftCount, job.count - leftCount});
        stack.push_back({left, job.first, leftCount});
    }
    std::vector<Prim>().swap(prims);   // 57 MB of bounds on the nightclub: not read again
    out.texcoords.resize(static_cast<std::size_t>(n) * 3);
    if (uvs.size() == soup.size())
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t src = order[i];
            for (int k = 0; k < 3; ++k) out.texcoords[i * 3 + k] = uvs[src * 3 + k];
        }
    std::vector<glm::vec2>().swap(uvs);   // 38 MB: in the output now
    out.tris.resize(static_cast<std::size_t>(n) * 3);
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::uint32_t src = order[i];
        for (int k = 0; k < 3; ++k) out.tris[static_cast<std::size_t>(i) * 3 + k] = glm::vec4(soup[src * 3 + k], k == 0 ? triMat[src] : (k == 1 ? emission[src] : 0.0f));
    }
    out.buildMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
    return out;
}

ID3D11Buffer* rtNodeBuffer = nullptr;
ID3D11Buffer* rtTriBuffer = nullptr;
ID3D11Buffer* rtUvBuffer = nullptr;
ID3D11ShaderResourceView* rtUvSRV = nullptr;
ID3D11ShaderResourceView* rtNodeSRV = nullptr;
ID3D11ShaderResourceView* rtTriSRV = nullptr;
ID3D11Buffer* rtParamBuffer = nullptr;
ID3D11Buffer* rtMapLightBuffer = nullptr;
ID3D11ShaderResourceView* rtMapLightSRV = nullptr;
std::shared_ptr<const LabGeometry> rtMapLightWorld;
std::map<unsigned,float> rtMapLightOverrides;
std::shared_ptr<const LabGeometry> rtBuiltFrom;
std::shared_ptr<const RtBuilt> rtCpu;
std::future<std::shared_ptr<const RtBuilt>> rtPending;
std::shared_ptr<const LabGeometry> rtPendingFor;
std::string rtStatus = "Off";
std::string rtOffReason;   // why the ray tracing switched itself off (the game ran out of memory): told where the switch is
std::shared_ptr<const LabGeometry> rtBuildFailedFor; std::uint64_t rtBuildFailedGlass = 0;   // a scene build that did not fit in memory is not started again for the same map

#include "RtLedAudio.inl"
#include "RtLedEditor.inl"
#include "RtActorEditor.inl"
#include "RtWorldMaterialEditor.inl"

void ReleaseRtDenoise();
void ReleaseRtScene()
{
    ReleaseRtDenoise();
    ReleaseRtEnvironment();
    ReleaseRtTimeOfDay();
    SafeRelease(rtFilmicView); rtFilmicTried = false;
    SafeRelease(rtMapLightSRV); SafeRelease(rtMapLightBuffer); rtMapLightWorld.reset();
    ReleaseRtLedAudio();
    ReleaseRtGBuffer();
    SafeRelease(rtNodeSRV); SafeRelease(rtTriSRV); SafeRelease(rtNodeBuffer); SafeRelease(rtTriBuffer); SafeRelease(rtUvSRV); SafeRelease(rtUvBuffer); SafeRelease(rtParamBuffer);
    rtBuiltFrom.reset(); rtCpu.reset();
}

bool MakeRtBuffer(const void* data, std::size_t bytes, ID3D11Buffer** buffer, ID3D11ShaderResourceView** view, DXGI_FORMAT format = DXGI_FORMAT_R32G32B32A32_FLOAT)
{
    D3D11_BUFFER_DESC bd{}; bd.ByteWidth = static_cast<UINT>(bytes); bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{data, 0, 0};
    if (FAILED(device->CreateBuffer(&bd, &init, buffer))) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC sr{}; sr.Format = format;
    sr.ViewDimension = D3D11_SRV_DIMENSION_BUFFER; sr.Buffer.FirstElement = 0; sr.Buffer.NumElements = static_cast<UINT>(bytes / (format == DXGI_FORMAT_R32G32_FLOAT ? 8 : 16));
    return SUCCEEDED(device->CreateShaderResourceView(*buffer, &sr, view));
}

// The ray tracing switched on again by the user: what failed before is tried anew.
void RtForgetFailures()
{
    rtBuildFailedFor.reset();
    rtGeomFailedFor.reset(); rtGbFailed = false;
    rtOffReason.clear();
}

std::uint64_t rtSceneGeneration = 0;   // counts finished scene builds (a new map, or surfaces made glass): the helper re-exports on a change
// Called every frame from the lighting lab. Builds on a worker thread when the map changes, uploads when ready.
// Returns true when the BVH buffers are valid for the current map.
bool UpdateRtScene()
{
    if (!rtSettings.enabled || (rtSettings.debugView == 0 && rtSettings.fogSun <= 0)) return false;
    std::shared_ptr<const LabGeometry> mesh; { std::lock_guard lock(labMutex); mesh = labGeometry; }
    if (!mesh || mesh->triangles.size() < 3) { rtStatus = "No map geometry yet"; return false; }
    if (!rtExportSoupPath.empty()) {
        // One-off dump of every captured triangle (world + props) for the external DXR timing test.
        const std::filesystem::path folder = rtExportSoupPath; rtExportSoupPath.clear();
        std::error_code ec; std::filesystem::create_directories(folder, ec);
        std::ofstream vb(folder / "soup-positions.bin", std::ios::binary), ib(folder / "soup-indices.bin", std::ios::binary);
        const auto materialIds = BuildRtMaterialIds(mesh);   // one float per triangle: index into the colour table
        const auto seeThrough = RtSeeThroughRanges(mesh);
        const auto scene = RtCompactScene(mesh, materialIds, {}, seeThrough);   // same triangles the in-game BVH uses (no decals, no surfaces made glass)
        vb.write(reinterpret_cast<const char*>(scene.soup.data()), static_cast<std::streamsize>(scene.soup.size() * sizeof(glm::vec3)));
        std::vector<std::uint32_t> idx(scene.soup.size()); std::iota(idx.begin(), idx.end(), 0u);
        ib.write(reinterpret_cast<const char*>(idx.data()), static_cast<std::streamsize>(idx.size() * 4));
        if (scene.uvs.size() == scene.soup.size()) {   // texture coordinates, for textured ray hits
            std::ofstream ub(folder / "soup-uvs.bin", std::ios::binary);
            ub.write(reinterpret_cast<const char*>(scene.uvs.data()), static_cast<std::streamsize>(scene.uvs.size() * sizeof(glm::vec2)));
        }
        if (!scene.normals.empty()) {   // the helper shades curved surfaces with the same smooth normals as the G-buffer
            std::ofstream nb(folder / "soup-normals.bin", std::ios::binary);
            nb.write(reinterpret_cast<const char*>(scene.normals.data()), static_cast<std::streamsize>(scene.normals.size() * 4));
        }
        {   // glass panes and water, for the helper's reflections from them
            const auto panes = RtMirrorSurfaces(mesh, seeThrough);
            std::ofstream gb(folder / "soup-glass.bin", std::ios::binary);
            gb.write(reinterpret_cast<const char*>(panes.data()), static_cast<std::streamsize>(panes.size() * sizeof(glm::vec3)));
            LOG_INFO("RT soup: {} glass and water triangles", panes.size() / 3);
        }
        std::ofstream mb(folder / "soup-trimat.bin", std::ios::binary);
        mb.write(reinterpret_cast<const char*>(scene.triMat.data()), static_cast<std::streamsize>(scene.triMat.size() * 4));
        rtExportMaterialPath = folder.string();   // the colour table is written once the G-buffer pass has built it
        LOG_INFO("RT soup exported: {} triangles ({} captured, decals left out) to {}", scene.soup.size() / 3, mesh->triangles.size() / 3, folder.string());
    }
    static std::uint64_t builtGlass = 0, pendingGlass = 0;
    // Another map: the sky learned on the last one (the nightclub's night sky) was kept wherever the camera had not looked
    // yet, so shade under open sky came out dark and blue on the next map. Start the new map's sky from nothing.
    static std::string learnedOnWorld;
    if (mesh && mesh->world != learnedOnWorld) {
        if (!learnedOnWorld.empty()) {
            std::fill(rtLearn.begin(), rtLearn.end(), 0.0f);
            rtLearnHasData = false; rtLearnDirty = false;
            rtSkyAutoLevel = 1.0f; rtSkyAutoFlat = false; rtSkyAutoColour = glm::vec3(RT_SKY_COLOUR[0], RT_SKY_COLOUR[1], RT_SKY_COLOUR[2]); rtEnvironmentHistoryReset = true;   // (v731: the sliders are not touched, the learning keeps its own)
            LOG_INFO("RT: new map {}: the learned sky starts again", mesh->world);
        }
        learnedOnWorld = mesh->world; rtLastWorldName = mesh->world;
    }
    if ((rtBuiltFrom != mesh || builtGlass != rtWorldGlassRevision) && !rtPending.valid() &&
        !(rtBuildFailedFor == mesh && rtBuildFailedGlass == rtWorldGlassRevision)) {
        rtPendingFor = mesh; pendingGlass = rtWorldGlassRevision;
        auto seeThrough = RtSeeThroughRanges(mesh);   // read here, on the game's thread: the worker must not touch the looks
        auto triMat = std::make_shared<std::vector<float>>(BuildRtMaterialIds(mesh));
        std::vector<float> emission(mesh->triangles.size()/3);
        for(const auto& range:mesh->materialRanges) {
            const float gain=RtRangeEmission(range);
            if(gain<=0)continue;
            const auto end=std::min<std::size_t>((range.first+range.count)/3,emission.size());
            for(std::size_t i=range.first/3;i<end;++i)emission[i]=gain;
        }
        rtPending = std::async(std::launch::async, [mesh,triMat,emission=std::move(emission),seeThrough=std::move(seeThrough)]() mutable {
            auto scene = RtCompactScene(mesh, *triMat, emission, seeThrough, false);   // decals are overlays, not geometry; no normals: the build reads none
            std::vector<float>().swap(emission); std::vector<float>().swap(*triMat);   // the compact scene holds its own copies of these
            return std::shared_ptr<const RtBuilt>(std::make_shared<RtBuilt>(BuildRtBvh(scene.soup, scene.triMat, scene.emission, std::move(scene.uvs))));
        });
        rtStatus = std::format("Building BVH for {} triangles", mesh->triangles.size() / 3);
    }
    if (rtPending.valid()) {
        if (rtPending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return rtBuiltFrom != nullptr && rtBuiltFrom == mesh;
        std::shared_ptr<const RtBuilt> built;
        try { built = rtPending.get(); }
        catch (const std::exception& e) {   // the build did not fit in memory (the worker's std::bad_alloc comes out here): not started again every frame
            rtBuildFailedFor = rtPendingFor; rtBuildFailedGlass = pendingGlass; rtPendingFor.reset();
            rtStatus = std::format("The map's ray tracing data could not be built: {}", e.what());
            LOG_ERROR("RT scene: {}", rtStatus);
            return false;
        }
        SafeRelease(rtNodeSRV); SafeRelease(rtTriSRV); SafeRelease(rtNodeBuffer); SafeRelease(rtTriBuffer); SafeRelease(rtUvSRV); SafeRelease(rtUvBuffer);
        rtBuiltFrom.reset();
        if (built->nodes.empty() || !MakeRtBuffer(built->nodes.data(), built->nodes.size() * sizeof(RtNode), &rtNodeBuffer, &rtNodeSRV)
            || !MakeRtBuffer(built->tris.data(), built->tris.size() * sizeof(glm::vec4), &rtTriBuffer, &rtTriSRV)
            || !MakeRtBuffer(built->texcoords.data(), built->texcoords.size() * sizeof(glm::vec2), &rtUvBuffer, &rtUvSRV, DXGI_FORMAT_R32G32_FLOAT)) {
            rtStatus = "BVH upload failed"; rtPendingFor.reset(); return false;
        }
        // the video card has the texture coordinates now, and nothing on the CPU reads them: 38 MB of the game's address space on the nightclub
        std::vector<glm::vec2>().swap(const_cast<RtBuilt&>(*built).texcoords);
        const auto nodeCount = built->nodes.size();
        const double megabytes = (built->nodes.size() * sizeof(RtNode) + built->tris.size() * 16) / 1048576.0;
        // The video card has the BVH now. The copy in the game's memory is read by one thing: the LED screens' sound (is a wall
        // between the screen and the camera?). It is 105 MB of the 32-bit game's address space on the nightclub, where the
        // game ran out of memory with it: with the helper doing the lighting it is let go, and that sound is not blocked by walls.
        const bool releaseCopy = rtSettings.helper;
        if (releaseCopy) {
            auto& copy = const_cast<RtBuilt&>(*built);
            std::vector<RtNode>().swap(copy.nodes); std::vector<glm::vec4>().swap(copy.tris);
        }
        rtCpu = built; rtBuiltFrom = rtPendingFor; rtPendingFor.reset(); builtGlass = pendingGlass; ++rtSceneGeneration;
        rtStatus = std::format("BVH ready: {} triangles, {} nodes, built in {:.0f} ms, {:.1f} MB{}", built->triangleCount, nodeCount, built->buildMs, megabytes,
            releaseCopy ? " (on the video card only)" : "");
        LOG_INFO("RT scene: {}; {}", rtStatus, Faults::DescribeMemory());
    }
    return rtBuiltFrom && rtBuiltFrom == mesh && rtNodeSRV && rtTriSRV;
}

std::vector<glm::vec4> rtMapLightData;
unsigned rtMapLightCount = 0;      // lights actually uploaded
bool rtMapLightVisibleOnly = true;
bool rtMapLightEnabled = false;
void UpdateRtMapLights()
{
    if(rtMapLightWorld==rtBuiltFrom && rtMapLightOverrides==rtSettings.mapSourceOverrides &&
        rtMapLightVisibleOnly==rtSettings.mapVisibleOnly && rtMapLightEnabled==rtSettings.useNativeLights)return;
    SafeRelease(rtMapLightSRV);
    SafeRelease(rtMapLightBuffer);
    rtMapLightWorld=rtBuiltFrom;
    rtMapLightOverrides=rtSettings.mapSourceOverrides;
    rtMapLightVisibleOnly=rtSettings.mapVisibleOnly;
    rtMapLightEnabled=rtSettings.useNativeLights;
    rtMapLightCount=0;
    rtMapLightData.clear();
    if(!rtBuiltFrom || rtBuiltFrom->staticLights.empty())return;
    if(!rtMapLightEnabled) {
        LOG_INFO("RT map lights: 0 of {} kept (BO2 light sources disabled)",rtBuiltFrom->staticLights.size());
        return;
    }
    // "Visible" lights only: a map light stays when some glowing surface (lamp, strip, screen) sits at its position. Lights with nothing
    // glowing near them are the map's invisible fill lights and are dropped while ray tracing.
    constexpr float FIXTURE_REACH=48.0f;
    std::vector<glm::vec3> glowing;
    if(rtSettings.mapVisibleOnly) for(const auto& range:rtBuiltFrom->materialRanges) {
        if(RtIsInvisible(range) || !(RtRangeEmission(range)>0 || RtIsGlowOverlay(range))) continue;
        for(std::size_t i=range.first;i+2<static_cast<std::size_t>(range.first)+range.count && i+2<rtBuiltFrom->triangles.size();i+=3)
            glowing.push_back((rtBuiltFrom->triangles[i]+rtBuiltFrom->triangles[i+1]+rtBuiltFrom->triangles[i+2])/3.0f);
    }
    auto& packed=rtMapLightData;
    packed.reserve(rtBuiltFrom->staticLights.size()*4);
    for(const auto& light:rtBuiltFrom->staticLights) {
        if(rtSettings.mapVisibleOnly) {
            const glm::vec3 at(light.positionRadius);
            if(std::none_of(glowing.begin(),glowing.end(),[&](const glm::vec3& g){const glm::vec3 d=g-at;return glm::dot(d,d)<=FIXTURE_REACH*FIXTURE_REACH;}))continue;
        }
        auto overrideRadius=rtMapLightOverrides.find(light.assetIndex);
        const float radius=overrideRadius==rtMapLightOverrides.end()?light.sourceRadius:overrideRadius->second;
        packed.insert(packed.end(),{light.positionRadius,light.directionOuter,light.colorInner,glm::vec4(radius,0,0,0)});
    }
    rtMapLightCount=static_cast<unsigned>(packed.size()/4);
    LOG_INFO("RT map lights: {} of {} kept ({})",rtMapLightCount,rtBuiltFrom->staticLights.size(),rtSettings.mapVisibleOnly?"only lights with a glowing fixture":"all");
    if(packed.empty())return;
    if(!MakeRtBuffer(packed.data(),packed.size()*sizeof(glm::vec4),&rtMapLightBuffer,&rtMapLightSRV)) {
        SafeRelease(rtMapLightSRV);
        SafeRelease(rtMapLightBuffer);
        LOG_ERROR("Could not upload RT map lights");
    }
}
struct RtParams { glm::vec4 sun; glm::vec4 control; glm::vec4 counts; glm::vec4 sky; glm::vec4 fogp; glm::vec4 map; glm::vec4 environment; glm::vec4 environment2; glm::vec4 gradeWhite; glm::vec4 gradeLook; glm::vec4 gradeDetail; glm::vec4 reflectOpt; glm::vec4 occlusion; glm::vec4 cloudA; glm::vec4 cloudB; glm::vec4 envRow0, envRow1, envRow2; }; // cloudA: cover, altitude, 1/size, opacity; cloudB: wind offset xy, on, -; envRow0..2 (v733): the rows of rtEnvMatrix, world direction -> panorama direction. sun.xyz toward-sun dir, w strength; control: debugView, darkness; environment: HDRI on, rotation, exposure scale, fog gain
RtParams rtLastParams{}; // last values uploaded; the external DXR helper receives the same numbers
bool UploadRtParams()
{
    if (!rtParamBuffer) {
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = sizeof(RtParams); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&bd, nullptr, &rtParamBuffer))) return false;
    }
    const float az = glm::radians(rtSettings.sunAzimuth), el = glm::radians(rtSettings.sunElevation);
    UpdateRtMapLights();
    RtParams p{};
    p.sun = glm::vec4(std::cos(el) * std::cos(az), std::cos(el) * std::sin(az), std::sin(el), rtSettings.sunStrength);
    // (v732) The editor's Sun section (Looks tab) and its Global Lighting, as the game has them. The editor sets the game's own sun (its dvars) and the game's
    // exposure, which only the game's own lighting reads: the traced picture ignored both, so the players and buildings in it did not answer to the sun or to
    // Global Lighting at all (a user: "the sun or global lighting doesnt effect the character model or any of the building models"). Following them (the
    // default) the traced sun is the game's sun as the editor has it, and Global Lighting's stops are stops of exposure here: +1 doubles the traced
    // light, as it doubles the game's. What the editor keys (a day turning to night) plays through the same way.
    // (v733) With an HDRI loaded too: the HDRI is the sky and the editor's sun is the sun. (v732 only turned, dimmed and tinted the HDRI's own sun by how far the
    // editor's was from the map's, and an HDRI's own sun is often faint: one in a user's session lit with (0.05, 0.02, 0.01), so the sun did nothing: "the sun doesn't
    // produce any light on the character model still".)
    struct EditorSun {
        bool follows = false, valid = false;
        glm::vec3 toward{0.0f, 0.0f, 1.0f}, colour{1.0f}; float brightness = 0.0f;   // the sun now: the way to it, its colour and strength
        float stops = 0.0f;                                                            // Global Lighting
    } editor;
    if (rtSettings.sunFromMap) {
        editor.follows = true;
        const auto finite3 = [](const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
        const auto sun = Mod::GetGameInterface()->GetSun();
        if (std::isfinite(sun.globalLight)) editor.stops = std::clamp(sun.globalLight, -8.0f, 8.0f);
        glm::vec3 toward = MathUtils::AnglesToAxis(sun.direction)[0];   // the way to the sun, above the horizon, from the game's sun angles: as the editor marks it
        if (toward.z < 0.0f) toward = -toward;
        if (rtSettings.sunMapFlip) { toward.x = -toward.x; toward.y = -toward.y; }
        if (finite3(toward) && finite3(sun.color) && std::isfinite(sun.brightness)) {
            editor.valid = true; editor.toward = toward; editor.colour = glm::max(sun.color, glm::vec3(0.0f)); editor.brightness = std::max(sun.brightness, 0.0f);
        }
    }
    rtGameStops = editor.stops;   // (the sky learning takes them out of what it learns: the traced picture's exposure has them)
    rtEditorSunValid = editor.valid; if (editor.valid) rtEditorSunToward = editor.toward;
    const bool useMeter = rtSettings.adaptiveExposure && rtSettings.debugView == 8 && !rtSettings.pathTrace;
    const float exposure = rtSettings.exposureEV + (useMeter ? rtAdaptedEV : 0.f) + editor.stops;
    p.control = glm::vec4(static_cast<float>(rtSettings.debugView), rtSettings.shadowDarkness, exposure, rtSettings.sunSoftness);
    p.counts = glm::vec4(static_cast<float>(rtCpu ? rtCpu->triangleCount : 0), rtSettings.sunColor[0], rtSettings.sunColor[1], rtSettings.sunColor[2]);
    // (v731) The sun and sky sliders work whatever lights the picture. The sun is the sliders' own, or the map's, or a loaded HDRI's; the sliders
    // are measured from where they start (RT_SUN_*, RT_SKY_*): the starting values leave a sun as it is, anything else turns it (azimuth, elevation),
    // dims it (strength) or tints it (colour). With the sliders' own sun that is simply the sliders. They used to do nothing once an HDRI or the
    // map's sun took over (a user: "Why don't these work").
    glm::vec3 sunTint(1.0f), skyTint(1.0f);
    for (int i = 0; i < 3; ++i) {
        sunTint[i] = std::max(rtSettings.sunColor[i], 0.0f) / RT_SUN_COLOUR[i];
        skyTint[i] = std::max(rtSettings.skyColor[i], 0.0f) / RT_SKY_COLOUR[i];
    }
    const float skyGain = std::max(rtSettings.skyIntensity, 0.0f) / RT_SKY_INTENSITY;
    auto rotateSun = [&](const glm::vec3& towardSun, float turn, float lift) {   // turned about the up axis and lifted, radians
        const float length = glm::length(towardSun);
        if (!(length > 1e-6f) || !std::isfinite(length)) return towardSun;
        const glm::vec3 d = towardSun / length;
        if (turn == 0.0f && lift == 0.0f) return d;
        const float azimuth = std::atan2(d.y, d.x) + turn, elevation0 = std::asin(std::clamp(d.z, -1.0f, 1.0f));
        const float elevation = std::clamp(elevation0 + lift, std::min(elevation0, glm::radians(1.0f)), glm::radians(90.0f));   // stays above the horizon, unless it began below
        return glm::vec3(std::cos(elevation) * std::cos(azimuth), std::cos(elevation) * std::sin(azimuth), std::sin(elevation));
    };
    auto turnSun = [&](const glm::vec3& towardSun) {   // the sliders' azimuth and elevation, as a turn away from where the sun is
        return rotateSun(towardSun, glm::radians(rtSettings.sunAzimuth - RT_SUN_AZIMUTH), glm::radians(rtSettings.sunElevation - RT_SUN_ELEVATION));
    };
    // The editor's sun with no HDRI: the sun itself, in the tracer's units (the map's brightness, 13 or so, counts a tenth), turned, dimmed and tinted by the sliders
    // as for an HDRI's. (Not with the time of day, which has its own sun, below.)
    if (editor.follows && editor.valid && !rtHdriView) {
        p.sun = glm::vec4(turnSun(editor.toward), editor.brightness * rtSettings.sunMapScale * rtSettings.sunStrength);
        p.counts.y = editor.colour.r * sunTint.x; p.counts.z = editor.colour.g * sunTint.y; p.counts.w = editor.colour.b * sunTint.z;
    }
    // The sky: a sky picture (an HDRI, a Sky Replace image, the sky learned from the game's frame) is lit as it is, tinted by Sky colour compared with
    // its start and scaled by Sky intensity. With no picture the flat sky is the sky learned from the frame (once it has one) or the starting colour, adjusted the same way.
    const bool pictureSky = rtEnvironmentView && rtEnvMode != 0;
    glm::vec3 skyBase(RT_SKY_COLOUR[0], RT_SKY_COLOUR[1], RT_SKY_COLOUR[2]); float skyLevel = 1.0f;
    if (pictureSky ? rtEnvMode == 3 : (rtSettings.skyAuto && rtSkyAutoFlat)) { skyBase = rtSkyAutoColour; skyLevel = rtSkyAutoLevel; }   // (the learned panorama is divided by this level: RtEnvironmentUpdate)
    p.sky = glm::vec4(skyBase * skyTint, skyLevel * skyGain);
    p.map = glm::vec4(rtMapLightSRV?static_cast<float>(rtMapLightCount):0.0f, rtSettings.mapGain, rtSettings.mapSoftness, rtSettings.mapShadows?static_cast<float>(rtSettings.mapSamples):0.0f);
    p.fogp = glm::vec4(rtSettings.fogSun, static_cast<float>(rtSettings.giRays), static_cast<float>(rtSettings.sunRays), rtSettings.bounce);
    p.environment = glm::vec4(static_cast<float>(rtEnvironmentView ? rtEnvMode : 0), rtEnvRotation, rtEnvScale, rtSettings.environmentFog);   // mode 1 HDR, 2 LDR, 3 learned
    p.envRow0 = glm::vec4(rtEnvMatrix[0][0], rtEnvMatrix[1][0], rtEnvMatrix[2][0], 0.0f);   // (v733) the panorama's turn and tilt: the rows of the matrix (glm's are columns)
    p.envRow1 = glm::vec4(rtEnvMatrix[0][1], rtEnvMatrix[1][1], rtEnvMatrix[2][1], 0.0f);
    p.envRow2 = glm::vec4(rtEnvMatrix[0][2], rtEnvMatrix[1][2], rtEnvMatrix[2][2], 0.0f);
    p.environment2 = glm::vec4(rtEnvTint * (pictureSky ? skyTint : glm::vec3(1.0f)), rtSettings.autoReflect);   // .w: automatic reflection strength; (v731) .xyz: the sky picture's tint, times the Sky colour sliders' tint
    // Channel gains for a relative warm/cool and green/magenta balance.
    // Normalize the luminance of white so a balance change leaves exposure independent.
    const glm::vec3 white(std::exp2(0.45f * rtSettings.gradeWarmth),
        std::exp2(-0.25f * rtSettings.gradeTint), std::exp2(-0.45f * rtSettings.gradeWarmth));
    p.gradeWhite = glm::vec4(white / glm::dot(white, glm::vec3(0.2126f,0.7152f,0.0722f)), rtSettings.cinematicGrade ? 1.0f : 0.0f);
    p.gradeLook = glm::vec4(rtSettings.gradeContrast, rtSettings.gradeSaturation, rtSettings.gradeGameColor ? 1.0f : 0.0f, rtSettings.gradeSeparation);
    p.gradeDetail = glm::vec4(rtSettings.gradeClarity, rtSettings.emitterGain, rtSettings.matteSheen, 0.0f);   // .y: glowing-surface radiance, shared with the reflections
    p.reflectOpt = glm::vec4(rtSettings.reflectScreen ? 1.0f : 0.0f, rtSettings.reflectPlane ? 1.0f : 0.0f, rtSettings.looseContact ? 1.0f : 0.0f, rtSettings.particleLight);
    p.occlusion=glm::vec4(rtSettings.gtao?0.65f:0.0f,rtSettings.gtso?0.85f:0.0f,32.0f,rtSettings.occlusionPreview?1.0f:0.0f);
    glm::vec4 skySun = p.sun;   // where the picture's own sky has its sun (for the lens flare): the HDRI's or the time of day's, whatever the sun sliders do to the light
    if (rtHdriView) {   // a loaded HDRI replaces the map's sky: its picture and its sky light. The sun is the editor's (following it), or the HDRI's own with shadows
        skySun = glm::vec4(0.0f, 0.0f, 1.0f, 0.0f);
        glm::vec3 where(0.0f, 0.0f, 1.0f);   // where the HDRI shows its own sun in the world (the rotation and tilt taken in)
        if (rtHdriHasSun) {
            const glm::vec3 inPanorama(std::cos(rtHdriSunPitch) * std::cos(rtHdriSunYaw), std::cos(rtHdriSunPitch) * std::sin(rtHdriSunYaw), std::sin(rtHdriSunPitch));
            where = glm::transpose(rtEnvMatrix) * inPanorama;   // (a rotation: its inverse is its transpose)
            skySun = glm::vec4(where, 1.0f);
        }
        if (editor.follows && editor.valid) {
            // (v733) The editor's sun, whatever the HDRI has: its direction, colour and strength (the sliders turn, tint and scale it as with no HDRI), in the HDRI's
            // units so that HDRI exposure scales it with the sky. The HDRI's own sun was painted out of its sky light (RtExtractSun), so it is not counted twice.
            p.sun = glm::vec4(turnSun(editor.toward), editor.brightness * rtSettings.sunMapScale * rtSettings.sunStrength);
            p.counts.y = editor.colour.r * sunTint.x * rtEnvScale; p.counts.z = editor.colour.g * sunTint.y * rtEnvScale; p.counts.w = editor.colour.b * sunTint.z * rtEnvScale;
            if (!rtHdriHasSun) skySun = glm::vec4(glm::vec3(p.sun), 1.0f);   // (the flare goes where the HDRI has its sun, or else where the editor has it)
        } else if (rtHdriHasSun) {
            // (v731) strength 1 is the HDRI's own sun: Sun strength scales it (0 takes the sun, its shadows and its beams in the fog away), azimuth and elevation
            // turn it from where the picture shows it, colour tints it and softness is the shadows' softness (0.6, as before, at its start).
            p.sun = glm::vec4(turnSun(where), rtSettings.sunStrength);
            const glm::vec3 sun = rtHdriSunLight * rtEnvScale / (3.0f * 3.14159265f) * sunTint;   // the light shader adds colour x strength x 3 x cos
            p.counts.y = sun.r; p.counts.z = sun.g; p.counts.w = sun.b;
        } else if (rtSettings.hdriAddSun) {
            // no sun in the picture: the sun of the sliders, as it is with no HDRI, lights it too (in the HDRI's units, so HDRI exposure scales it with the sky)
            p.counts.y *= rtEnvScale; p.counts.z *= rtEnvScale; p.counts.w *= rtEnvScale;
        } else p.sun.w = 0.0f;
        p.sky = glm::vec4(skyTint, skyGain);
        p.gradeDetail.w = 1.0f;   // the composite draws the HDRI where the map's sky was
    }
    if (rtSettings.todEnabled && rtTodReady && rtEnvironmentView == rtTodView) {
        // time of day (RtTimeOfDay.inl): the sun or the moon, coloured and dimmed by the air it crosses, in the HDRI's units
        // (the light shader adds colour x strength x 3 x cos); its sky lights the map, the reflections and the picture's sky
        p.sun = glm::vec4(rtTodState.lightDir, 1.0f);
        const glm::vec3 light = rtTodState.lightColor / (3.0f * 3.14159265f);
        p.counts.y = light.r; p.counts.z = light.g; p.counts.w = light.b;
        p.control.w = 0.5f;   // the sun's and the moon's discs are both about half a degree
        p.sky = glm::vec4(1.0f);
        p.gradeDetail.w = 1.0f;
        skySun = p.sun;
        p.control.z += RtTodExposure();
        if (rtSettings.cloudsEnabled) {
            // a cloud layer at a world height drifting with the wind over the film's own time (seeking and recording match);
            // the same field shades the sky, the reflections, the sun's light on the map and the bounce light
            const float seconds = static_cast<float>(Components::Playback::GetTimelineTick()) / 1000.0f;
            const float size = std::max(rtSettings.cloudSize, 1000.0f), wind = glm::radians(rtSettings.cloudWindDir);
            p.cloudA = glm::vec4(rtSettings.cloudCover, rtSettings.cloudAltitude, 1.0f / size, rtSettings.cloudOpacity);
            p.cloudB = glm::vec4(-std::cos(wind) * rtSettings.cloudWindSpeed * seconds / size, -std::sin(wind) * rtSettings.cloudWindSpeed * seconds / size, 1.0f, 0.0f);
        }
    }
    {   // Faster bounce light while the light changes (Majercik et al. 2021, "Scaling Probe-Based Real-Time Dynamic GI": a fixed
        // history lags a moving sun; cut it for about 10 frames after a big change). How much changed this frame: the sun's
        // angle, its brightness (in stops) and a new sky.
        static glm::vec4 lastSun(0), lastColour(0); static std::uint32_t lastEnv = 0;
        const glm::vec4 colour(p.counts.y, p.counts.z, p.counts.w, p.sun.w);
        const float lumNow = (colour.x * 0.2126f + colour.y * 0.7152f + colour.z * 0.0722f) * colour.w;
        const float lumThen = (lastColour.x * 0.2126f + lastColour.y * 0.7152f + lastColour.z * 0.0722f) * lastColour.w;
        const float angle = glm::degrees(std::acos(std::clamp(glm::dot(glm::normalize(glm::vec3(p.sun)), glm::normalize(glm::vec3(lastSun) + glm::vec3(1e-6f))), -1.0f, 1.0f)));
        const float stops = std::abs(std::log2(std::max(lumNow, 1e-7f) / std::max(lumThen, 1e-7f)));
        // Only while the time of day drives the light: a learned sky re-uploads as it fills in and the map's sun can jitter,
        // and counting those cut the histories every couple of seconds on every map (flickering bounce light, mp_la).
        const bool tod = rtSettings.todEnabled && rtTodReady && rtEnvironmentView == rtTodView;
        // (v732) The editor's sun, moved by hand or keyed (a day turning to night), moves the light as a time of day does: the same shorter history. Only a real move
        // counts (a third of a degree, 6 % of the light): the sun's own numbers shiver a little, and the sky learning is not counted, as before.
        const bool editorMoves = !tod && editor.follows && editor.valid && (angle > 0.3f || stops > 0.08f);
        const float change = tod ? angle / 0.5f + stops * 2.0f + (rtEnvVersion != lastEnv ? 0.25f : 0.0f) : (editorMoves ? angle / 0.5f + stops * 2.0f : 0.0f);
        rtLightChangeBoost = (tod || editor.follows) ? std::max(rtLightChangeBoost * 0.8f, std::clamp(change, 0.0f, 1.0f)) : 0.0f;   // holds about 10 frames
        lastSun = p.sun; lastColour = colour; lastEnv = rtEnvVersion;
        const bool lightMoves = tod || (editor.follows && rtLightChangeBoost > 0.02f);   // (the helper's probes go back to their own history once it has settled)
        rtProbeLightKeep = lightMoves ? 0.93f - 0.53f * rtLightChangeBoost : 0.0f;   // 0.93 at rest (the helper's own), down to 0.4; 0: the helper's default
        p.cloudB.z += lightMoves ? 2.0f : 0.0f;   // flags for the helper: 1 clouds, 2 time of day or a moving sun (its probes follow rtProbeLightKeep only then)
    }
    rtLastParams = p;
    {   // the editor's lens flare goes where the picture's own sky has its sun (gradeDetail.w: the composite draws the HDRI or the time of day's sky)
        const glm::vec3 toSun(skySun);
        const float length = glm::length(toSun);
        if (p.gradeDetail.w > 0.5f && std::isfinite(length) && length > 1e-4f) {
            const glm::vec3 unit = toSun / length;
            rtSkySunState.x.store(unit.x, std::memory_order_relaxed); rtSkySunState.y.store(unit.y, std::memory_order_relaxed); rtSkySunState.z.store(unit.z, std::memory_order_relaxed);
            rtSkySunState.visible.store(skySun.w > 0.0f && unit.z > 0.0f, std::memory_order_relaxed);   // (no sun in the HDRI, or below the horizon: no flare)
            rtSkySunState.at.store(GetTickCount64(), std::memory_order_release);
        } else rtSkySunState.at.store(0, std::memory_order_release);
    }
    D3D11_MAPPED_SUBRESOURCE m{}; if (FAILED(context->Map(rtParamBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
    std::memcpy(m.pData, &p, sizeof(p)); context->Unmap(rtParamBuffer, 0); return true;
}

extern ID3D11ShaderResourceView* rtReflectSRV;
extern bool rtHelperActive;
extern std::string rtHelperProblem;   // RtHelper.inl: why the helper quit, empty while it has not
extern bool rtHelperRestart;
extern float rtHelperGpuMs, rtHelperRate;   // what the helper says of itself: GPU ms for each trace, traces a second
int rtHelperPhase = 0;   // set in RtHelper.inl: 0 not started, 1 exporting the map, 2 starting the helper, 3 connected

// Where switching ray tracing on has got to: a stage name and 0..1 for the bar, or -1 once the picture is ready.
// Each stage fills towards its share with its typical duration (it never claims to be done before it is).
float RtStartupProgress(std::string& stage, double& seconds)
{
    struct Step { const char* name; double typical; };
    static constexpr Step steps[]{{"Compiling the ray-tracing shaders (first time only)", 200}, {"Building the ray-traced scene", 15},
                                  {"Exporting the map for the DXR helper", 16}, {"Starting the DXR helper", 15}, {"Tracing the first frames", 3}};
    const bool helper = rtSettings.helper && rtSettings.helperAutoStart;
    int at = -1;
    if (!labTried && labShaderJob.valid()) at = 0;
    else if (!labPS) at = 0;
    else if (rtPending.valid() || !rtBuiltFrom) at = 1;
    else if (helper && rtHelperPhase == 1) at = 2;
    else if (helper && rtHelperPhase == 2 && !rtHelperActive) at = 3;
    else if (!rtFrameShown) at = 4;
    static int last = -2; static double since = 0;
    const double now = ImGui::GetTime();
    if (at != last) { last = at; since = now; }
    if (at < 0) return -1.0f;
    seconds = now - since;
    stage = steps[at].name;
    // helper stages are skipped without the helper: the bar still runs from start to end
    const int total = helper ? 5 : 3, index = helper ? at : (at == 4 ? 2 : at);
    const float within = static_cast<float>(1.0 - std::exp(-seconds / steps[at].typical)) * 0.95f;
    return std::clamp((index + within) / total, 0.0f, 0.99f);
}

void DrawRtSceneControls()
{
    RtLookAutosave();   // (v732) what changed since it was last written, once no control is held: the whole panel is remembered, not only the controls that asked
    if (!ImGui::CollapsingHeader("Ray Tracing (experimental)")) return;
    bool enabled = labSettings.enabled && rtSettings.enabled;
    if (ImGui::Checkbox("Enable ray tracing", &enabled)) {
        rtSettings.enabled = labSettings.enabled = enabled;
        if (enabled) RtForgetFailures();
        if (enabled && rtSettings.debugView == 0) rtSettings.debugView = 8;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!enabled);
    ImGui::Button("Hold to compare");
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
        rtCompareFrame = ImGui::GetFrameCount();
    ImGui::SetItemTooltip("Hold for the native picture at the same camera. Release to return to ray tracing.");
    ImGui::EndDisabled();

    std::string stage; double stageSeconds = 0;
    const float progress = enabled && Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo && rtSettings.debugView != 0
        ? RtStartupProgress(stage, stageSeconds) : -1.0f;
    if (!enabled) { if (rtOffReason.empty()) ImGui::TextUnformatted("Off"); else ImGui::TextWrapped("Switched off: %s. Tick the box to try again.", rtOffReason.c_str()); }
    else if (rtCompareActive) ImGui::TextUnformatted("Showing native BO2");
    else if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo) ImGui::TextUnformatted("Waiting for a demo");
    else if (labStatus.starts_with("No usable") || labStatus.starts_with("No camera") || (labTried && !labPS))
        ImGui::TextWrapped("%s", labStatus.c_str());
    else if (progress >= 0) {   // switching on: one bar for the whole start, with the step it is on
        const auto overlay = std::format("{:.0f}%", progress * 100);
        ImGui::ProgressBar(progress, ImVec2(-1, 0), overlay.c_str());
        ImGui::TextDisabled("%s · %.0f s", stage.c_str(), stageSeconds);
    }
    else if (rtSettings.debugView == 0) {
        ImGui::TextUnformatted("No preview selected");
        if (ImGui::Button("Show ray-traced lighting")) rtSettings.debugView = 8;
    } else if (!rtFrameShown) ImGui::TextWrapped("%s", rtStatus.c_str());
    else if (!RtLitView(rtSettings.debugView)) ImGui::TextUnformatted("Debug view active");
    else if (rtHelperActive) ImGui::TextUnformatted("Ready · DXR");
    else if (rtSettings.helper) ImGui::TextUnformatted("D3D11 fallback · DXR helper unavailable");
    else ImGui::TextUnformatted("Ready · D3D11");
    if (enabled && rtFrameShown && rtLabLightCount > 0)   // the lights you placed (Add > Light): whose they are for this picture
        ImGui::TextDisabled("Your lights: %d, %s", rtLabLightCount, rtLabLightsTraced ? "lit by ray tracing" : "left to the game, which ray tracing paints over (pick a lit Debug view)");
    if (enabled && rtSettings.helper && !rtHelperProblem.empty()) {   // the helper quit by itself: why, and a way to start it again
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.62f, 0.45f, 1.0f));
        ImGui::TextWrapped("The DXR helper quit: %s", rtHelperProblem.c_str());
        ImGui::PopStyleColor();
        ImGui::TextDisabled("The slower in-game tracer draws the picture until it runs again.");
        if (ImGui::Button("Start the helper again")) rtHelperRestart = true;
    }
    // (v730) A control that another setting or the way the picture is made has overruled stays on the panel, greyed out, with the
    // reason under it, instead of moving without changing anything.
    auto note = [](const char* text) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
    };
    const bool litView = RtLitView(rtSettings.debugView);   // the ray-traced picture itself (not the alignment, sun or reflection debug views)
    const bool viaHelper = rtHelperActive && litView;   // the DXR helper lights it: its own rays count, the in-game tracer's do not

    {   // quality in one click: the preset in use is highlighted
        struct Quality { int gi, sun, shadows; bool lock; };
        static constexpr Quality profiles[]{{2,1,1,false}, {4,2,2,false}, {12,6,6,true}};
        static constexpr const char* labels[]{"60 FPS preview", "30 FPS preview", "Capture quality"};
        static constexpr const char* tips[]{"Fewest rays: smooth playback while you set up a shot.", "More rays, still interactive.",
                                            "Most rays and frame lock: for recording. Slow to move around in."};
        ImGui::TextUnformatted("Quality"); ImGui::SameLine();
        for (unsigned i = 0; i < std::size(profiles); ++i) {
            const auto& q = profiles[i];
            const bool current = rtSettings.giRays == q.gi && rtSettings.sunRays == q.sun && rtSettings.mapSamples == q.shadows && rtSettings.frameLock == q.lock;
            if (current) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if (ImGui::Button(labels[i])) { rtSettings.giRays = q.gi; rtSettings.sunRays = q.sun; rtSettings.mapSamples = q.shadows; rtSettings.frameLock = q.lock; SaveRtLookSettings(); }
            if (current) ImGui::PopStyleColor();
            ImGui::SetItemTooltip("%s", tips[i]);
            if (i + 1 < std::size(profiles)) ImGui::SameLine();
        }
    }
    if (ImGui::TreeNodeEx("Exposure", ImGuiTreeNodeFlags_DefaultOpen)) {    if (ImGui::Checkbox("Adaptive RT exposure", &rtSettings.adaptiveExposure)) {
        rtSettings.exposureLock = false;
        SaveRtLookSettings();
    }
    ImGui::SliderFloat(rtSettings.adaptiveExposure ? "Exposure compensation (stops)" : "Exposure (stops)",
                       &rtSettings.exposureEV, -6.0f, 6.0f);
    if (rtSettings.adaptiveExposure) {
        ImGui::Checkbox("Lock exposure for this take", &rtSettings.exposureLock);
        ImGui::Text("Meter %+.2f EV", rtAdaptedEV);
    }
    if (ImGui::Checkbox("Blender Filmic", &rtSettings.blenderFilmic)) SaveRtLookSettings();
    ImGui::SetItemTooltip("Uses Blender Filmic on ray-traced HDR lighting before display. Exposure compensation still applies, and so do the Filmtweaks of the Looks tab: they are laid over the ray-traced picture afterwards.");
    if (rtSettings.blenderFilmic && rtFilmicTried && !rtFilmicView) ImGui::TextDisabled("Filmic lookup texture is unavailable.");
    ImGui::Checkbox("Cinematic color grade", &rtSettings.cinematicGrade);
    if (rtSettings.cinematicGrade) {
        ImGui::SliderFloat("Warmth", &rtSettings.gradeWarmth, -1.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Tint", &rtSettings.gradeTint, -1.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Midtone contrast", &rtSettings.gradeContrast, 0.8f, 1.4f, "%.2f");
        ImGui::SliderFloat("Color saturation", &rtSettings.gradeSaturation, 0.0f, 1.4f, "%.2f");
        ImGui::SliderFloat("Warm light / cool shadows", &rtSettings.gradeSeparation, 0.0f, 1.0f, "%.2f");
        ImGui::SliderFloat("Clarity", &rtSettings.gradeClarity, 0.0f, 1.0f, "%.2f");
        ImGui::SetItemTooltip("Local midtone contrast with limited response at hard edges.");
        ImGui::Checkbox("Replace BO2 film grade", &rtSettings.replaceNativeFilmGrade);
        ImGui::SetItemTooltip("Leaves BO2's own film grade (the map's and the Looks tab's Filmtweaks) off the game's picture while the cinematic grade is on, and lays the Filmtweaks over the ray-traced picture instead, so nothing is graded twice.");
        ImGui::Checkbox("Match game-rendered colors", &rtSettings.gradeGameColor);
    }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Lighting")) {
    {   // HDRI lighting: a panorama of your own instead of the map's sky and sun. Where they come from: iris\HDRIs, a folder you chose,
        // Documents\HDRIS if there is one, and any file picked with Load file... (listed from then on); HdrLibrary.hpp, RtHdriFolders()
        static std::vector<std::filesystem::path> files; static double listed = -10.0;
        auto name = [](const std::filesystem::path& p) { const auto u = p.filename().u8string(); return std::string(u.begin(), u.end()); };
        // The sky is dropped now and the lab loads the chosen one at the start of the next frame (LightingLab.inl); a file it can't read
        // is dropped there, with the reason in rtHdriMessage
        auto choose = [](const std::filesystem::path& file) { SetRtEnvironment({}); rtSettings.environmentPath = file; };
        // The Windows file dialog, opened where the last panorama was (or in the folder it lists first); true: a panorama was picked
        auto chooseFile = [&]() {
            try {
                std::optional<std::filesystem::path> start; std::error_code ec;
                std::vector<std::filesystem::path> where;
                if (!rtSettings.hdriRecent.empty()) where.push_back(HdrLibrary::FromUtf8(rtSettings.hdriRecent.front()).parent_path());
                for (auto& folder : RtHdriFolders()) where.push_back(std::move(folder));
                for (const auto& folder : where) if (!folder.empty() && std::filesystem::is_directory(folder, ec)) { start = folder; break; }
                const auto file = PathUtils::OpenFileDialogWide(false, OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY,
                    L"HDR panoramas (*.hdr, *.exr)\0*.hdr;*.exr\0All files (*.*)\0*.*\0", L"hdr", start);
                if (!file) return false;
                if (!HdrImage::IsHdr(*file)) { rtHdriMessage = name(*file) + ": expected a .hdr or .exr file"; return false; }
                rtHdriMessage.clear();
                choose(*file);
                listed = -10.0;
                return true;
            } catch (const std::exception& e) {
                rtHdriMessage = std::string("The file dialog failed: ") + e.what();
                return false;
            }
        };
        const std::string current = rtSettings.environmentPath.empty() ? std::string("Off (map sky and sun)") : name(rtSettings.environmentPath);
        if (ImGui::Button("Browse HDRIs")) { listed = -10.0; ImGui::OpenPopup("HDRI browser"); }
        ImGui::SetItemTooltip("The panoramas in the HDRI folder, in a folder you chose, and the ones you loaded lately.");
        ImGui::SameLine();
        if (ImGui::Button("Load file...")) chooseFile();
        ImGui::SetItemTooltip("Pick a .hdr or .exr panorama (2:1, equirectangular) from anywhere on this computer. While one is chosen it is the sky you see, its light and reflections fill the map, and its sun replaces the map's sun.");
        ImGui::TextWrapped("%s", current.c_str());
        if (!rtHdriMessage.empty()) ImGui::TextWrapped("%s", rtHdriMessage.c_str());
        if (ImGui::IsPopupOpen("HDRI browser") && ImGui::GetTime() - listed > 2.0) {
            listed = ImGui::GetTime();
            files = HdrLibrary::Collect(RtHdriFolders(), HdrLibrary::PathsOf(rtSettings.hdriRecent));
        }
        ImGui::SetNextWindowSize(ImVec2(580, 460), ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal("HDRI browser", nullptr, ImGuiWindowFlags_NoSavedSettings)) {
            constexpr UINT previewWidth = 160, previewHeight = 80;
            using Thumbnail = std::vector<std::uint32_t>;
            static std::map<std::filesystem::path, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> previews;
            static std::future<Thumbnail> pending;
            static std::filesystem::path pendingFile;
            if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
                auto& preview = previews[pendingFile];
                try {
                    const auto pixels = pending.get();
                    if (!pixels.empty()) {
                        D3D11_TEXTURE2D_DESC desc{};
                        desc.Width = previewWidth; desc.Height = previewHeight;
                        desc.MipLevels = desc.ArraySize = 1;
                        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                        desc.SampleDesc.Count = 1;
                        desc.Usage = D3D11_USAGE_IMMUTABLE;
                        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                        D3D11_SUBRESOURCE_DATA init{pixels.data(), previewWidth * sizeof(std::uint32_t), 0};
                        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
                        if (SUCCEEDED(device->CreateTexture2D(&desc, &init, &texture)))
                            device->CreateShaderResourceView(texture.Get(), nullptr, &preview);
                    }
                } catch (const std::exception& e) {
                    LOG_WARN("HDRI preview {}: {}", pendingFile.string(), e.what());
                }
            }

            if (ImGui::Button("Use map sky and sun")) {
                rtHdriMessage.clear();
                SetRtEnvironment({});
                rtSettings.environmentPath.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Load file...") && chooseFile()) ImGui::CloseCurrentPopup();
            ImGui::SetItemTooltip("Pick a .hdr or .exr panorama from anywhere on this computer. It is listed here from then on.");
            ImGui::SameLine();
            if (ImGui::Button("Close")) ImGui::CloseCurrentPopup();
            if (ImGui::Button("Open HDRI folder")) {
                const auto folder = RtHdriOwnFolder(); std::error_code ec;
                std::filesystem::create_directories(folder, ec);
                if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                    UI::Toasts::Show("Couldn't open the HDRI folder");
            }
            ImGui::SetItemTooltip("Opens the folder the browser always reads. Put .hdr and .exr panoramas in it.");
            ImGui::SameLine();
            if (ImGui::Button("Choose a folder...")) {
                try {
                    if (const auto folder = PathUtils::OpenFolderBrowseDialog()) {
                        rtSettings.hdriFolder = HdrLibrary::Utf8(*folder); listed = -10.0; SaveRtLookSettings();
                    }
                } catch (const std::exception& e) { rtHdriMessage = std::string("The folder dialog failed: ") + e.what(); }
            }
            ImGui::SetItemTooltip("A folder of panoramas of your own (anywhere): they are listed here too, and it is remembered.");
            if (!rtHdriMessage.empty()) ImGui::TextWrapped("%s", rtHdriMessage.c_str());
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("Looks in: %s", HdrLibrary::Utf8(RtHdriOwnFolder()).c_str());
            if (!rtSettings.hdriFolder.empty()) {
                ImGui::TextDisabled("and in: %s", rtSettings.hdriFolder.c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Stop using it")) { rtSettings.hdriFolder.clear(); listed = -10.0; SaveRtLookSettings(); }
            }
            ImGui::PopTextWrapPos();
            if (files.empty()) ImGui::TextDisabled("Nothing listed yet: use Load file... to pick a .hdr or .exr from anywhere, or put some in the HDRI folder.");
            if (ImGui::BeginChild("Panoramas")) {
                const int columns = std::max(1, static_cast<int>(ImGui::GetContentRegionAvail().x / (previewWidth + 15)));
                if (ImGui::BeginTable("Thumbnails", columns)) {
                    for (const auto& file : files) {
                        ImGui::TableNextColumn();
                        const auto title = name(file);
                        const auto full = HdrLibrary::Utf8(file);   // (the same name can be in two folders: the id is the whole path)
                        ImGui::PushID(full.c_str());
                        const auto found = previews.find(file);
                        if (found == previews.end() && !pending.valid() && ImGui::IsRectVisible(ImVec2(previewWidth, previewHeight))) {
                            pendingFile = file;
                            pending = std::async(std::launch::async, [file] {
                                std::string error;
                                auto image = HdrImage::Load(file, previewWidth * 2, error);
                                if (!image || image->width != image->height * 2) return Thumbnail{};
                                Thumbnail pixels(previewWidth * previewHeight);
                                for (UINT y = 0; y < previewHeight; ++y) for (UINT x = 0; x < previewWidth; ++x) {
                                    const auto offset = 4u * ((y * image->height / previewHeight) * image->width + x * image->width / previewWidth);
                                    std::uint32_t colour = 0xff000000u;
                                    for (unsigned c = 0; c < 3; ++c) {
                                        const float value = std::isfinite(image->rgba[offset + c]) ? std::max(0.f, image->rgba[offset + c]) : 0.f;
                                        colour |= static_cast<std::uint32_t>(255 * std::pow(value / (1 + value), 1.f / 2.2f)) << (8 * c);
                                    }
                                    pixels[y * previewWidth + x] = colour;
                                }
                                return pixels;
                            });
                        }
                        if (file == rtSettings.environmentPath) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                        const bool picked = found != previews.end() && found->second
                            ? ImGui::ImageButton("Preview", (ImTextureID)(intptr_t)found->second.Get(), ImVec2(previewWidth, previewHeight))
                            : ImGui::Button(found == previews.end() ? "Preview loading" : "No preview", ImVec2(previewWidth, previewHeight));
                        if (file == rtSettings.environmentPath) ImGui::PopStyleColor();
                        ImGui::SetItemTooltip("%s", full.c_str());
                        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + previewWidth);
                        ImGui::TextUnformatted(title.c_str());
                        ImGui::PopTextWrapPos();
                        if (picked) {
                            choose(file);
                            ImGui::CloseCurrentPopup();
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::EndChild();
            ImGui::EndPopup();
        }
        if (!rtSettings.environmentPath.empty()) {
            // (v733) The HDRI can be turned any way: X and Y lean it, Z turns it round the up axis (the one rotation it had). A sunset's sun, say, can be raised to where the editor's is.
            ImGui::SliderFloat("HDRI rotation X", &rtSettings.environmentTiltX, -180.0f, 180.0f, "%.0f");
            ImGui::SetItemTooltip("Rotates the HDRI about the map's X axis (tilts it: the horizon leans toward one side and away from the other). Ctrl-click to type a value.");
            ImGui::SliderFloat("HDRI rotation Y", &rtSettings.environmentTiltY, -180.0f, 180.0f, "%.0f");
            ImGui::SetItemTooltip("Rotates the HDRI about the map's Y axis (tilts it the other way). Ctrl-click to type a value.");
            ImGui::SliderFloat("HDRI rotation Z", &rtSettings.environmentRotation, -180.0f, 180.0f, "%.0f");
            ImGui::SetItemTooltip("Turns the HDRI round the up axis: its sun and sky move along the horizon. Ctrl-click to type a value.");
            if ((rtSettings.environmentTiltX != 0.0f || rtSettings.environmentTiltY != 0.0f || rtSettings.environmentRotation != 0.0f) && ImGui::SmallButton("Reset HDRI rotation"))
                rtSettings.environmentTiltX = rtSettings.environmentTiltY = rtSettings.environmentRotation = 0.0f;
            ImGui::SliderFloat("HDRI exposure (stops)", &rtSettings.environmentExposure, -10.0f, 10.0f, "%.2f");
        }
    }
    {   // (v731) What lights the picture. A loaded HDRI brings a sun and a sky of its own, the editor's sun (the map's own until it is changed) a sun, and a sky learned from
        // the game's frame or a Sky Replace image a sky. The sun and sky sliders adjust whichever is in use (UploadRtParams), measured from where they start:
        // the starting values change nothing. (v730 greyed them out instead, which is not what they are for.)
        // (v732) The sun follows the editor's Sun section (Looks tab) and Global Lighting, which the traced picture used to ignore.
        const bool hdriLights = rtHdriView != nullptr;
        const bool follows = rtSettings.sunFromMap;
        const bool mapSunOn = follows && !hdriLights;
        const bool pictureSky = rtEnvironmentView && rtEnvMode != 0;
        const bool adjusts = follows || (hdriLights && rtHdriHasSun);   // the sun sliders turn, dim and tint a sun that comes from elsewhere
        const char* from = follows ? "the editor's Sun section" : "the HDRI";
        ImGui::Checkbox("Follow the editor's Sun and Global Lighting", &rtSettings.sunFromMap);
        ImGui::SetItemTooltip("On: the Sun section of the Looks tab (Color, Temperature, Strength, Elevation, Rotation, Night and Day, and what you key there) and Global Lighting "
                              "light the ray-traced picture too, players and buildings included: the sun's colour, strength and direction, and how many stops of light the world has "
                              "(+1 doubles it). The sun sliders below then adjust that further.\n"
                              "With an HDRI loaded, the HDRI is the sky and the editor's sun is the sun (turn the HDRI to put its own sun where the editor's is).\n"
                              "Off: only the sliders here set the sun (or the HDRI's own sun does), and the editor's Sun and Global Lighting change the game's own picture alone (the sky, and what the game draws itself).");
        if (hdriLights && follows) {
            note("The HDRI is the sky and the editor's Sun section is the sun: its colour, strength and direction light the players and the map. The sun sliders below turn, dim and tint it. Turn the HDRI (rotation X, Y, Z above) to put the sun in it where the editor's sun is.");
            if (rtHdriHasSun) {   // where the HDRI has its sun, in the editor's own terms, to line the two up by
                const auto angles = [](const glm::vec3& toward) { return glm::vec2(glm::degrees(std::asin(std::clamp(toward.z, -1.0f, 1.0f))), std::fmod(glm::degrees(std::atan2(toward.y, toward.x)) + 360.0f, 360.0f)); };
                const glm::vec3 inPanorama(std::cos(rtHdriSunPitch) * std::cos(rtHdriSunYaw), std::cos(rtHdriSunPitch) * std::sin(rtHdriSunYaw), std::sin(rtHdriSunPitch));
                const glm::vec2 hdri = angles(glm::transpose(rtEnvMatrix) * inPanorama), editorSun = angles(rtEditorSunToward);
                const std::string where = rtEditorSunValid ? std::format("The HDRI's sun is at Elevation {:.1f}, Rotation {:.1f}; the editor's sun is at {:.1f}, {:.1f}.", hdri.x, hdri.y, editorSun.x, editorSun.y)
                                                           : std::format("The HDRI's sun is at Elevation {:.1f}, Rotation {:.1f}.", hdri.x, hdri.y);
                note(where.c_str());
            }
        } else if (hdriLights && rtHdriHasSun) note("The HDRI's own sun lights the picture. The sun sliders below turn it away from where the HDRI has it, dim it and tint it; the sky sliders brighten and tint the HDRI's light.");
        else if (hdriLights) {
            ImGui::Checkbox("Add a sun to this HDRI", &rtSettings.hdriAddSun);
            ImGui::SetItemTooltip("This HDRI has no sun in it, so it casts no sun shadows. Tick this to light it with the sun below: its direction, strength, softness and colour.");
            if (!rtSettings.hdriAddSun) note("This HDRI has no sun in it, so there are no sun shadows. Tick the box to add the sun below.");
        } else if (mapSunOn) note("The editor's Sun section lights the picture: the map's own sun, as you have set it there. The sun sliders below turn it away from where it is, dim it and tint it.");
        ImGui::SliderFloat("Sun azimuth", &rtSettings.sunAzimuth, 0.0f, 360.0f);
        if (adjusts) ImGui::SetItemTooltip("Turns the sun round from where %s has it. At %.0f it stays there; move the slider away from that to turn it by the difference.", from, RT_SUN_AZIMUTH);
        ImGui::SliderFloat("Sun elevation", &rtSettings.sunElevation, 1.0f, 90.0f);
        if (adjusts) ImGui::SetItemTooltip("Raises or lowers the sun from where %s has it. At %.0f it stays there; move the slider away from that to raise or lower it by the difference.", from, RT_SUN_ELEVATION);
        ImGui::SliderFloat("Sun strength", &rtSettings.sunStrength, 0.0f, 4.0f);
        if (adjusts) ImGui::SetItemTooltip("How bright the sun is: 1 is as %s has it, 0 takes the sun away (no sun shadows, no sun in the fog).", from);
        ImGui::SliderFloat("Sun softness (degrees)", &rtSettings.sunSoftness, 0.05f, 6.0f);
        ImGui::SetItemTooltip("The size of the sun in degrees: bigger gives softer shadows.");
        ImGui::ColorEdit3("Sun colour", rtSettings.sunColor);
        if (adjusts) ImGui::SetItemTooltip("Tints the sun. The starting colour leaves it as %s has it.", from);
        // The shadows of the lit picture come from the sun's rays and the light left in the shade (Sky intensity, Bounce light):
        // this darkness is only part of the two simple sun debug views.
        if (rtSettings.debugView == 2 || rtSettings.debugView == 3) ImGui::SliderFloat("Shadow darkness", &rtSettings.shadowDarkness, 0.0f, 1.0f);
        ImGui::ColorEdit3("Sky colour", rtSettings.skyColor);
        ImGui::SetItemTooltip(pictureSky ? "Tints the sky's light, the sky itself and what it reflects. The starting colour leaves it as it is." : "The colour of the sky's light and of what it reflects, while there is no HDRI or sky picture.");
        ImGui::SliderFloat("Sky intensity", &rtSettings.skyIntensity, 0.0f, 4.0f);
        ImGui::SetItemTooltip(pictureSky ? "How bright the sky is: the light it gives, the sky itself and what it reflects. 1 leaves it as it is." : "How bright the flat sky is: its light and what it reflects.");
        ImGui::SliderFloat("Emissive light", &rtSettings.emitterGain, 0.0f, 64.0f, "%.2f");
        ImGui::SliderFloat("Bounce light", &rtSettings.bounce, 0.0f, 4.0f);
        ImGui::BeginDisabled(hdriLights);
        ImGui::Checkbox("Learn lighting from the map sky", &rtSettings.skyAuto);
        ImGui::EndDisabled();
        if (hdriLights) note("(The HDRI is the sky, so the sky is not learned from the map.)");
    }
        ImGui::TreePop();
    }
    // A setting that is remembered between sessions: saved once the control is released.
    auto saved = [](bool changed) { static bool unsaved = false; unsaved |= changed; if (unsaved && !ImGui::IsAnyItemActive()) { SaveRtLookSettings(); unsaved = false; } return changed; };
    if (ImGui::TreeNode("Reflections")) {
        ImGui::SliderFloat("Reflection strength", &rtSettings.autoReflect, 0.0f, 2.0f, "%.2f");
        ImGui::SetItemTooltip("How much shiny surfaces mirror the scene. 0 turns ray-traced reflections off.");
        ImGui::SliderFloat("Matte surface sheen", &rtSettings.matteSheen, 0.0f, 1.0f, "%.2f");
        ImGui::SetItemTooltip("How much of the surrounding light very rough surfaces show as a soft sheen.");
        ImGui::SliderFloat("Surface detail", &rtSettings.normalStrength, 0.0f, 3.0f, "%.2f");
        ImGui::SetItemTooltip("Strength of the normal maps: bumps, grooves and grain in the light.");
        if (ImGui::TreeNode("Stability and detail")) {
            saved(ImGui::Checkbox("Stabilize ray-traced reflections", &rtSettings.stableReflections));
            ImGui::SetItemTooltip("Keeps a short history for static reflections. Video and effects keep their current frame.");
            saved(ImGui::Checkbox("Steady reflections over time", &rtSettings.reflectHistory));
            if (rtSettings.reflectHistory) ImGui::SliderFloat("Reflection memory (frames)", &rtSettings.reflectFrames, 2.0f, 32.0f, "%.0f");
            saved(ImGui::Checkbox("Filter subpixel specular highlights", &rtSettings.specularAA));
            ImGui::SetItemTooltip("Softens highlights smaller than a pixel so they do not sparkle.");
            saved(ImGui::Checkbox("GTSO environment reflection occlusion", &rtSettings.gtso));
            ImGui::SetItemTooltip("Darkens reflections in creases and corners that the sky cannot reach.");
            ImGui::Checkbox("Reflections copy what is on screen", &rtSettings.reflectScreen);
            ImGui::Checkbox("No borrowed reflections beside objects", &rtSettings.reflectPlane);
            saved(ImGui::Checkbox("Clean bright rims around objects in water", &rtSettings.outlineClean));
            ImGui::SetItemTooltip("Water right beside a palm, a boat or a beach umbrella that comes out far brighter than the water around it (a glowing outline) is rebuilt from the game's own water and the light of the clean water nearby. Water only; switch it off to compare.");
            saved(ImGui::Checkbox("Measure glowing water beside objects (log only)", &rtSettings.waterProbe));
            ImGui::SetItemTooltip("Every few seconds the log gets the numbers of the brightest water strip next to a palm, boat or umbrella and what each stage of the picture made of it. Changes no picture. Send IWXMVM.log back.");
            if (ImGui::Button("Save pictures for diagnosis")) RtCaptureRequest();
            ImGui::SetItemTooltip("Three seconds after the click, the frame on screen is saved as .bmp files in the T6iris-rt-capture folder next to the game's exe: the game's own picture, the ray-traced picture before ReShade and a few debug views. Put the camera where the trouble is first (the window can be hidden). Changes no picture.");
            if (const long long left = RtCaptureMsLeft(); left >= 0) { ImGui::SameLine(); ImGui::Text("saving in %.0f s", static_cast<double>(left) / 1000.0); }
            ImGui::TreePop();
        }
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Atmosphere")) {
        if (ImGui::TreeNode("Volumetric fog")) {
            bool changed = false;
            auto& r = rtSettings;
            changed |= ImGui::Checkbox("Fog on", &r.fogEnabled);
            auto preset = [&](const char* name, float density, float brightness, float falloff, float noise, float wind, float anisotropy) {
                if (ImGui::Button(name)) { r.fogEnabled = true; r.fogDensity = density; r.fogBrightness = brightness; r.fogFalloff = falloff; r.fogNoise = noise; r.fogWind = wind; r.fogAnisotropy = anisotropy; changed = true; }
            };
            preset("Light haze", 0.00012f, 1.0f, 0.0f, 0.0f, 0.0f, 0.35f); ImGui::SameLine();
            preset("Club smoke", 0.00045f, 1.2f, 0.0f, 0.55f, 18.0f, 0.45f); ImGui::SameLine();
            preset("Thick", 0.0011f, 1.0f, 0.0f, 0.2f, 6.0f, 0.25f); ImGui::SameLine();
            preset("Ground mist", 0.0014f, 1.0f, 0.02f, 0.6f, 12.0f, 0.2f);
            ImGui::BeginDisabled(!r.fogEnabled);
            changed |= ImGui::SliderFloat("Density", &r.fogDensity, 0.0f, 0.004f, "%.5f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_NoRoundToFormat);   // (v726: finer where the fog is thin, and up to the 0.004 a saved file may hold)
            ImGui::SetItemTooltip("How thick the fog is. A light haze is around 0.0001 to 0.0005, so the slider is finer at the thin end. Ctrl-click it to type a number.");
            changed |= ImGui::SliderFloat("Brightness", &r.fogBrightness, 0.0f, 6.0f, "%.2f");
            changed |= ImGui::ColorEdit3("Colour", r.fogColor);
            changed |= ImGui::SliderFloat("Reach (game units)", &r.fogDistance, 300.0f, 10000.0f, "%.0f");
            changed |= ImGui::SliderFloat("Glow towards lights", &r.fogAnisotropy, -0.7f, 0.8f, "%.2f");
            changed |= ImGui::SliderFloat("Lamp and screen light", &r.fogLamps, 0.0f, 6.0f, "%.2f");
            ImGui::SetItemTooltip("How much the map's own lamps and screens light the air.");
            changed |= ImGui::SliderFloat("Glow of your lights", &r.fogLights, 0.0f, RT_FOG_LIGHTS_MAX, "%.2f", ImGuiSliderFlags_Logarithmic);   // (v726: finer at the low end, where the glow reads as a glow and not a white-out; v727: tops out at 2)
            ImGui::SetItemTooltip("How much the lights you place (Add > Light) light the air: a point light's glow, a spot's beam, shadowed by what stands in the way. 0.5 is a soft glow and 2 a strong one; higher would cover the whole picture in the light's colour, so for more raise Brightness above. It needs the Ray Tracing addon of this version (the DXR helper draws it).");
            changed |= ImGui::SliderFloat("Sun light", &r.fogSunAmount, 0.0f, 6.0f, "%.2f");
            changed |= ImGui::SliderFloat("Ambient light", &r.fogAmbient, 0.0f, 4.0f, "%.2f");
            changed |= ImGui::SliderFloat("Fog over the sky", &r.fogSky, 0.0f, 1.0f, "%.2f");
            changed |= ImGui::SliderFloat("Thinning with height", &r.fogFalloff, 0.0f, 0.05f, "%.4f");
            changed |= ImGui::SliderFloat("Height it starts thinning", &r.fogHeight, -600.0f, 600.0f, "%.0f");
            changed |= ImGui::SliderFloat("Patchiness", &r.fogNoise, 0.0f, 1.0f, "%.2f");
            changed |= ImGui::SliderFloat("Patch size", &r.fogNoiseSize, 40.0f, 900.0f, "%.0f");
            changed |= ImGui::SliderFloat("Drift speed", &r.fogWind, 0.0f, 120.0f, "%.0f");
            ImGui::EndDisabled();
            static bool unsaved = false; unsaved |= changed;
            if (unsaved && !ImGui::IsAnyItemActive()) { SaveRtLookSettings(); unsaved = false; }
            ImGui::TreePop();
        }
        ImGui::SliderFloat("Sun shafts in fog", &rtSettings.fogSun, 0.0f, 10.0f, "%.2f");
        ImGui::SetItemTooltip("Adds sun light to the fog so the sun's beams through it show more: it is added to Volumetric fog > Sun light, and 0 leaves the fog as that sets it. The beams need fog (Density above 0), a sun, and a view towards the sun or through gaps in what shades it.");
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Particles and effect light")) {
        bool changed = ImGui::Checkbox("Explosions, muzzle flashes, sparks and fire light the scene", &rtSettings.flashLights);
        ImGui::BeginDisabled(!rtSettings.flashLights);
        changed |= ImGui::SliderFloat("Softness of effect light", &rtSettings.flashSoftness, 0.0f, 1.0f, "%.2f");
        changed |= ImGui::SliderFloat("Flash light strength", &rtSettings.flashStrength, 0.0f, 100.0f, "%.0f");
        changed |= ImGui::SliderFloat("Brightness an effect needs to emit light", &rtSettings.flashThreshold, 0.2f, 0.95f, "%.2f");
        ImGui::EndDisabled();
        changed |= ImGui::SliderFloat("Particles lit by the ray tracer", &rtSettings.particleLight, 0.0f, 1.0f, "%.2f");
        ImGui::SetItemTooltip("Smoke and dust take the traced light around them. 0 keeps the game's own particle lighting.");
        ImGui::Checkbox("Composite native particles", &rtSettings.keepEffects);
        ImGui::SetItemTooltip("Shows the game's smoke, sparks and fire over the ray-traced picture.");
        ImGui::Checkbox("Hide particles while ray tracing", &rtSettings.hideParticles);
        changed |= ImGui::Checkbox("Smoke and dust block light (shadows and darkening)", &rtSettings.smokeOcclusion);
        ImGui::SetItemTooltip("The game's smoke, dust and steam shade the sun, lamps and sky light passing through them, and darken what is inside.\n"
                              "Only smoke in view counts. Needs the DXR helper.");
        ImGui::BeginDisabled(!rtSettings.smokeOcclusion);
        changed |= ImGui::SliderFloat("Smoke darkness", &rtSettings.smokeDensity, 0.0f, 4.0f, "%.2f");
        changed |= ImGui::SliderFloat("Smoke depth (game units)", &rtSettings.smokeThickness, 40.0f, 600.0f, "%.0f");
        ImGui::SetItemTooltip("How deep a cloud is taken to be. Deeper: softer, wider shadows.");
        ImGui::EndDisabled();
        saved(changed);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Players and weapons")) {
        ImGui::Checkbox("Include moving models", &rtSettings.actors);
        ImGui::SetItemTooltip("Players, weapons and moving props cast shadows and appear in reflections.");
        saved(ImGui::Checkbox("Light players and weapons with their own materials", &rtSettings.actorGBuffer));
        saved(ImGui::Checkbox("Skin, cloth, leather, metal and goggle shading on players", &rtSettings.actorMaterials));
        ImGui::SliderFloat("Shine on players and weapons", &rtSettings.actorShine, 0.0f, 2.0f, rtSettings.actorShine <= 0.001f ? "matte" : "%.2f");
        ImGui::SetItemTooltip("How much clothes, gear, skin and guns shine under a bright light. It starts at 2.00, the glossiest, every time the game starts. Lower: duller, more matte. Goggles and eyes keep their glints. Takes effect at once.");
        saved(ImGui::Checkbox("Weapon camos (the game's own colour where it swaps a texture)", &rtSettings.camoFromGame));
        ImGui::SetItemTooltip("A camo is not in the weapon's own textures: the game swaps them as it draws the gun. With this on, the parts of a weapon the game draws with a camo take their colour from the game's picture and are lit by the traced light. Off: the weapon's plain textures, as before. Takes effect on the next frame.");
        saved(ImGui::Checkbox("First-person weapon lighting and reflections", &rtSettings.viewmodel));
        saved(ImGui::Checkbox("Players hold the first-person gun models", &rtSettings.playerViewGuns));
        ImGui::SetItemTooltip("The detailed guns and attachments of the first-person view, on every player. Takes effect when a player's model is built again: seek the film or wait for a weapon change.");
        saved(ImGui::Checkbox("Contact shade around loose objects (leaves faint copies)", &rtSettings.looseContact));
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Performance")) {
        ImGui::Text("Viewport  %.0f FPS", ImGui::GetIO().Framerate);
        ImGui::SetItemTooltip("The quality buttons at the top of this section set the ray counts below.");
        if (rtHelperActive && rtHelperGpuMs > 0) {
            ImGui::Text("DXR helper  %.1f ms of the GPU for each trace, %.0f traces a second", rtHelperGpuMs, rtHelperRate);
            ImGui::SetItemTooltip("The helper shares the video card with the game. Its share is about this many ms times the traces a second.");
        }
        // (v730) With "Lock ray tracing to each frame" the helper traces every frame the game draws, whatever these four say.
        if (rtSettings.frameLock) note("Lock ray tracing to each frame is on (below): the helper traces every frame, so the trace limits and the smoothing of the players' light are not used.");
        ImGui::BeginDisabled(rtSettings.frameLock);
        saved(ImGui::SliderInt("Most helper traces a second", &rtSettings.helperRate, 0, 120, rtSettings.helperRate == 0 ? "every frame" : "%d"));
        ImGui::SetItemTooltip("The helper traces a new picture of the light at most this many times a second (30 unless you change it). That leaves the rest of the video card to the game, which keeps its frames even and the players' light steady; the picture of the light then trails the camera a little more. Every frame (0) traces as fast as the video card allows, which can take most of it. Not used while the frame lock or the path tracer is on.");
        saved(ImGui::SliderInt("Most of the video card the helper may use", &rtSettings.helperShare, 5, 100, rtSettings.helperShare >= 100 ? "no limit" : "%d%%"));
        ImGui::SetItemTooltip("After each trace the helper waits, so that it keeps the video card busy for no more than this share of the time (25% unless you change it). A big scene (a crowd, many lamps) makes every trace long: the helper then traces less often, and the game keeps its frames even and the players' light steady; the picture of the light trails the camera a little more. Lower it if the players' light shimmers, raise it if the light of the room lags behind. 100: no limit. Not used while the frame lock or the path tracer is on.");
        ImGui::EndDisabled();
        saved(ImGui::Checkbox("Helper waits for the game's frames", &rtSettings.helperSync));
        ImGui::SetItemTooltip("The helper writes its light into two textures that the game reads a few frames later. With this on, it waits until the game is through with a texture before it writes it again, so no frame is lit from a newer trace than its camera (a flicker of the whole picture); it then traces fewer pictures a second, and uses less of the video card. Off: it never waits (the earlier behaviour).");
        ImGui::BeginDisabled(rtSettings.frameLock);
        saved(ImGui::Checkbox("Smooth the players' light over time", &rtSettings.actorBlend));
        ImGui::SetItemTooltip("The helper's picture of the players is swapped for its next trace a few times a second (about 8 in a big scene), and the light it finds on a player differs a little from one trace to the next (the camera moved, a lamp flickered). Without this the light on a player changes in a step each time. With it the plugin keeps a smoothed copy of that light and mixes the newest trace into it every frame, following the player from trace to trace: steady light, which follows a change a moment later. Off: the newest trace alone.");
        saved(ImGui::SliderFloat("Smoothing time", &rtSettings.actorSmooth, 0.0f, 1.0f, rtSettings.actorSmooth <= 0.001f ? "off" : "%.2f s"));
        ImGui::SetItemTooltip("About how long the players' light takes to follow a change (0.25 s unless you change it). More: steadier, but the light on a player trails when he walks into or out of a lamp's reach. Less: follows quicker, flickers more. 0: off.");
        ImGui::EndDisabled();
        if (rtFrameShown && rtSettings.debugView == 8 && labDenoiseTimer.averageMs > 0) {
            const double reflections = rtReflectSRV ? labReflectionTimer.averageMs : 0;
            ImGui::Text("Lighting and denoise  %.1f ms", std::max(0.0, labDenoiseTimer.averageMs - reflections));
            if (rtReflectSRV) ImGui::Text("Reflections  %.1f ms", reflections);
            ImGui::Text("G-buffer  %.1f ms", labGbufferTimer.averageMs);
            ImGui::Text(rtSettings.fogEnabled ? "Composite incl. fog  %.1f ms" : "Composite  %.1f ms", labGpuTimer.averageMs);
        }
        ImGui::BeginDisabled(viaHelper);
        ImGui::SliderInt("Light rays per pixel (sky + bounce)", &rtSettings.giRays, 1, 16);
        ImGui::EndDisabled();
        if (viaHelper) note("The DXR helper lights the picture from its own light probes, so this ray count (the in-game tracer's) is not used.");
        ImGui::SliderInt("Sun shadow rays per pixel", &rtSettings.sunRays, 1, 8);
        saved(ImGui::Checkbox("Lock ray tracing to each frame (steady for recording, slower)", &rtSettings.frameLock));
        saved(ImGui::Checkbox("GTAO contact occlusion", &rtSettings.gtao));
        ImGui::SetItemTooltip("Screen-space contact shadows in corners and creases.");
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Map light sources")) {
        // (v732) The map's own sun is the editor's Sun section now, which the traced picture follows unless told not to: that switch is in Lighting, with the sliders it works with.
        saved(ImGui::Checkbox("Use BO2 light sources", &rtSettings.useNativeLights));
        if (rtSettings.useNativeLights) {
            saved(ImGui::Checkbox("Hide invisible map fill lights", &rtSettings.mapVisibleOnly));
            ImGui::SetItemTooltip("Only imports BO2 map lights near a glowing fixture.");
            ImGui::SliderFloat("Map light strength", &rtSettings.mapGain, 0.0f, 8.0f);
            ImGui::Checkbox("Map light shadows", &rtSettings.mapShadows);
            ImGui::SliderFloat("Map light source size", &rtSettings.mapSoftness, 0.0f, 4.0f);
            ImGui::BeginDisabled(viaHelper);
            ImGui::SliderInt("Map shadow rays per light", &rtSettings.mapSamples, 1, 8);
            ImGui::EndDisabled();
            if (viaHelper) note("The DXR helper samples the map's lights itself, so this ray count (the in-game tracer's) is not used.");
        }
        saved(ImGui::Checkbox("Each surface picks its own lights (whole map)", &rtSettings.localLights));
        saved(ImGui::Checkbox("Light from lamps not yet seen", &rtSettings.unseenLights));
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Diagnostics")) {
        ImGui::Checkbox("Use the DXR helper", &rtSettings.helper);
        ImGui::SetItemTooltip("The separate 64-bit ray tracer. Off: the slower, noisier in-game tracer.");
        saved(ImGui::Checkbox("No game HUD, sun flare, glare or bloom", &rtSettings.cleanPicture));
        ImGui::SetItemTooltip("Turns the game's own heads-up display, sun flare, glare and bloom off while the traced picture is shown. The Lens Flare and Lens Dirt of the Camera tab are not part of it: they show with ray tracing on.");
        if (rtSettings.cleanPicture) {
            ImGui::Indent();
            saved(ImGui::Checkbox("Keep the game's own sun flare", &rtSettings.gameFlares));
            ImGui::SetItemTooltip("The game's sun flare and the map's own lens flare effects stay on over the traced picture. They sit where the map's sun is, which is not always where the traced sky's sun is (an HDRI or the time of day). The Camera tab's Lens Flare follows the traced sun.");
            ImGui::Unindent();
        }
        ImGui::Checkbox("Preview ambient occlusion", &rtSettings.occlusionPreview);
        ImGui::TextDisabled("Path-traced picture: left out of this version (it is unfinished)");
        ImGui::Combo("Debug view", &rtSettings.debugView, "Off\0Alignment: camera ray vs depth (green = match, red = off, blue = miss)\0Sun visibility\0Sun lighting + soft shadows\0Ray-traced reflections (selected materials)\0G-buffer albedo\0G-buffer normals\0Ray-traced lighting (static map)\0Ray-traced lighting, denoised\0Relighting coverage (green = shaded, red = depth mismatch, purple = missing)\0Game materials under the traced light\0Static motion vectors (orange = rejected, purple = actors)\0");
        ImGui::TextWrapped("%s", rtStatus.c_str());
        ImGui::TreePop();
    }
    RtLookAutosave();
}
#include "RtDenoise.inl"
