// Included in LightingLab.inl after FxLights.inl.
// ---------------------------------------------------------------------------------------------------------------------------
// Smoke that shades the light passing through it. The game's smoke, dust and steam are sprites the ray tracer does not know.
// The smoke depth guide (FxLights.inl, one texel per 16 x 16 pixels) already holds, per block of the screen, how much effect
// covers it and how deep it lies; its z and w channels count only the smoke (flames left out: they are lights themselves).
// That map is copied to the CPU a frame late (two staging textures, never waiting on the GPU), smoothed a little over time,
// and handed to the DXR helper with the camera it was drawn with (shared memory "Local\BO2RT_Smoke"). The helper takes every
// block as a slab of smoke around its depth (thickness from the settings) and multiplies the sun, lamp, sky and bounce light
// by exp(-extinction x distance) along the way (Beer-Lambert; extinction from the block's coverage: -ln(1 - coverage) / thickness).
// Only smoke in view can shade (like Frostbite's froxel volume, Hillaire 2015); smoke off screen casts no shadow.
// ---------------------------------------------------------------------------------------------------------------------------
constexpr unsigned RT_SMOKE_MAX_CELLS = 16384;
struct RtSmokeShared {
    std::uint32_t seq, width, height, enabled;   // seq odd while written
    float camera[16];                            // eye.xyz, -; forward.xyz, tan x; left.xyz, tan y; up.xyz, -
    float params[4];                             // density scale, slab thickness (game units), -, -
    float cells[RT_SMOKE_MAX_CELLS * 2];         // per block: depth (forward distance), coverage 0..1
};
HANDLE rtSmokeMap = nullptr;
RtSmokeShared* rtSmoke = nullptr;
struct RtSmokeReadback {
    ID3D11Texture2D* staging[2]{};
    UINT width = 0, height = 0;
    LabConstants camera[2]{};
    bool filled[2]{};
    int slot = 0;
    std::vector<float> smooth;   // the published cells, kept to blend the next ones into
    glm::vec3 lastEye{0.0f}, lastForward{0.0f};
} rtSmokeRead;

void RtSmokeWrite(bool enabled)
{
    if (!rtSmoke) return;
    auto* seq = reinterpret_cast<volatile LONG*>(&rtSmoke->seq);
    InterlockedIncrement(seq);
    rtSmoke->enabled = enabled ? 1u : 0u;
    InterlockedIncrement(seq);
}

// Once a frame, right after the smoke depth guide is drawn (null: no guide this frame).
void RtSmokePublish(ID3D11ShaderResourceView* guide, const LabConstants& c)
{
    if (!rtSmoke) {
        if (!rtSmokeMap) rtSmokeMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(RtSmokeShared), L"Local\\BO2RT_Smoke");
        if (rtSmokeMap) rtSmoke = static_cast<RtSmokeShared*>(MapViewOfFile(rtSmokeMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(RtSmokeShared)));
        if (!rtSmoke) return;
    }
    if (!guide || !rtSettings.smokeOcclusion || rtSettings.smokeDensity <= 0) { RtSmokeWrite(false); return; }
    ID3D11Resource* resource = nullptr; guide->GetResource(&resource);
    ID3D11Texture2D* texture = nullptr; if (resource) { resource->QueryInterface(IID_PPV_ARGS(&texture)); resource->Release(); }
    if (!texture) { RtSmokeWrite(false); return; }
    D3D11_TEXTURE2D_DESC d{}; texture->GetDesc(&d);
    if (d.Width * d.Height > RT_SMOKE_MAX_CELLS || d.Format != DXGI_FORMAT_R16G16B16A16_FLOAT) { texture->Release(); RtSmokeWrite(false); return; }
    auto& r = rtSmokeRead;
    if (r.width != d.Width || r.height != d.Height || !r.staging[0]) {
        for (auto*& s : r.staging) SafeRelease(s);
        D3D11_TEXTURE2D_DESC sd = d; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; sd.MiscFlags = 0;
        bool ok = true;
        for (auto*& s : r.staging) ok = ok && SUCCEEDED(device->CreateTexture2D(&sd, nullptr, &s));
        if (!ok) { for (auto*& s : r.staging) SafeRelease(s); texture->Release(); RtSmokeWrite(false); return; }
        r.width = d.Width; r.height = d.Height; r.filled[0] = r.filled[1] = false; r.smooth.assign(static_cast<std::size_t>(d.Width) * d.Height * 2, 0.0f);
    }
    context->CopyResource(r.staging[r.slot], texture); texture->Release();
    r.camera[r.slot] = c; r.filled[r.slot] = true;
    const int other = 1 - r.slot;
    if (r.filled[other]) {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(context->Map(r.staging[other], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) {
            const auto& cam = r.camera[other];
            // the camera hardly moved: blend with what was published (sprites flicker as they animate); else take it as it is
            const glm::vec3 eye(cam.eye), forward(cam.forward);
            const bool steady = glm::distance(eye, r.lastEye) < 8.0f && glm::dot(forward, r.lastForward) > 0.999f;
            r.lastEye = eye; r.lastForward = forward;
            for (UINT y = 0; y < r.height; ++y) {
                const auto* row = reinterpret_cast<const std::uint16_t*>(static_cast<const char*>(m.pData) + y * m.RowPitch);
                for (UINT x = 0; x < r.width; ++x) {
                    const float depthSum = RtHalf(row[x * 4 + 2]), cover = std::clamp(RtHalf(row[x * 4 + 3]), 0.0f, 1.0f);
                    float* cell = &r.smooth[(static_cast<std::size_t>(y) * r.width + x) * 2];
                    const float depth = cover > 1e-3f ? depthSum / cover : cell[0];
                    if (steady && cell[1] > 0) {
                        cell[1] = cell[1] * 0.5f + cover * 0.5f;
                        cell[0] = cover > 0.02f ? (cell[0] > 0 ? cell[0] * 0.5f + depth * 0.5f : depth) : cell[0];
                    } else { cell[0] = cover > 1e-3f ? depth : 0.0f; cell[1] = cover; }
                }
            }
            context->Unmap(r.staging[other], 0);
            auto* seq = reinterpret_cast<volatile LONG*>(&rtSmoke->seq);
            InterlockedIncrement(seq);
            rtSmoke->width = r.width; rtSmoke->height = r.height; rtSmoke->enabled = 1;
            std::memcpy(rtSmoke->camera, &cam.eye, 16 * sizeof(float));   // eye, forward, left, up follow each other in LabConstants
            rtSmoke->params[0] = rtSettings.smokeDensity; rtSmoke->params[1] = rtSettings.smokeThickness; rtSmoke->params[2] = rtSmoke->params[3] = 0;
            std::memcpy(rtSmoke->cells, r.smooth.data(), r.smooth.size() * sizeof(float));
            InterlockedIncrement(seq);
            r.filled[other] = false;
        }
    }
    r.slot = other;
}

void ReleaseRtSmoke()
{
    for (auto*& s : rtSmokeRead.staging) SafeRelease(s);
    rtSmokeRead.width = rtSmokeRead.height = 0;
    RtSmokeWrite(false);
}
