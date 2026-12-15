// Included in D3D11.cpp's private namespace, before LightingLab.inl.
// ---------------------------------------------------------------------------------------------------------------------------
// Effects the game draws over the map after it (smoke, sparks, dust, bullet marks, blood) blend, write no depth and come from
// dynamic vertex buffers. The ray-traced final pass replaces map pixels, which would erase them. Each such draw is therefore
// repeated, with the game's own shaders and blend state, into a copy of the picture that starts black and one that starts
// white. What lands on black is the effect's own colour, the difference between the two is how much of the background shows
// through: result = traced * (white - black) + black, exact for alpha, additive and multiply blending alike.
// A third copy keeps only the light the additive draws (fire, sparks, glows) give off, dimmed by the draws laid over them,
// so the final pass can light the smoke's body and keep the glows as light. While the traced picture is shown these draws
// go ONLY into the copies: the game's picture stays free of them, and the final pass lays them in once, in every path.
// ---------------------------------------------------------------------------------------------------------------------------
struct FxLayer {   // 0: over black, 1: over white, 2: additive light only
    ID3D11Texture2D* texture[3]{};
    ID3D11RenderTargetView* target[3]{};
    ID3D11Texture2D* resolved[3]{};
    ID3D11ShaderResourceView* view[3]{};
    UINT width = 0, height = 0, samples = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN, sceneFormat = DXGI_FORMAT_UNKNOWN;
    ID3D11Texture2D* depthTexture[2]{};             // nearest effect depth, so fog can be layered in front of and behind effects
    ID3D11DepthStencilView* depthTarget[2]{};
    ID3D11ShaderResourceView* depthView[2]{};
} fxLayer;
std::map<D3D11_COMPARISON_FUNC, ID3D11DepthStencilState*> fxDepthStates;   // one per comparison the game uses, writing depth
std::atomic<bool> fxWanted{false};   // set while the ray-traced composite runs
std::atomic<bool> fxHide{false};     // set while ray tracing runs with particles hidden
std::atomic<bool> fxOnlyLayer{false};   // set while the traced picture composites the effects itself
std::map<ID3D11BlendState*, ID3D11BlendState*> fxDimStates;   // per game blend: how it dims the additive light under it
ID3D11ShaderResourceView* fxGlowView = nullptr;   // this frame's additive light (null: none)
ID3D11ShaderResourceView* fxFrameViews[3]{};      // this frame's layer: over black, over white, depth (for the reflections)
ID3D11BlendState* fxAlphaDepthBlend = nullptr;
struct SmokeDepthGuide {
    Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    UINT width = 0, height = 0;
} fxSmokeGuide;
bool fxLegacyDepth = false;   // diagnostic switch for matched comparisons
int fxDebugLayer = 0;
bool fxInside = false, fxCleared = false, fxHooked = false;
unsigned fxHidden = 0;
unsigned fxDraws = 0, fxOtherSize = 0;
UINT fxFrameW = 0, fxFrameH = 0;

// ---------------------------------------------------------------------------------------------------------------------------
// Heat haze (explosions, fire): these effects sample a copy of the game's picture at shifted places. While the traced picture
// is shown, that copy holds the game's own (dark) map, so they painted black smears. They are drawn instead into two targets
// of their own, with the copy replaced by a picture whose pixels hold their own position (x, y relative to the centre, 1).
// Over 0 the result is the shifted position times the cover (the blue channel gives the cover and cancels a tint), over 1 it
// also gives how much shows through. The final pass then moves the traced picture by those shifts (ApplyFxDistortion).
// ---------------------------------------------------------------------------------------------------------------------------
struct FxDistort {
    ID3D11Texture2D* texture[2]{}; ID3D11RenderTargetView* target[2]{};
    ID3D11Texture2D* resolved[2]{}; ID3D11ShaderResourceView* view[2]{};
    ID3D11Texture2D* where = nullptr; ID3D11ShaderResourceView* whereView = nullptr;   // each pixel's own position
    UINT width = 0, height = 0, samples = 0;
    bool cleared = false; unsigned draws = 0;
} fxDistort;
ID3D11ShaderResourceView* fxDistortViews[2]{};   // this frame's resolved haze targets (null: none)
ID3D11PixelShader* fxDistortPS = nullptr; bool fxDistortTried = false;
unsigned fxDistortLogged = 0;

void ReleaseFxDistort()
{
    for (int i = 0; i < 2; ++i) { SafeRelease(fxDistort.view[i]); SafeRelease(fxDistort.resolved[i]); SafeRelease(fxDistort.target[i]); SafeRelease(fxDistort.texture[i]); }
    SafeRelease(fxDistort.whereView); SafeRelease(fxDistort.where);
    fxDistort.width = fxDistort.height = fxDistort.samples = 0; fxDistort.cleared = false; fxDistort.draws = 0;
    fxDistortViews[0] = fxDistortViews[1] = nullptr;
}

bool EnsureFxDistort(const D3D11_TEXTURE2D_DESC& scene)
{
    if (fxDistort.texture[0] && fxDistort.width == scene.Width && fxDistort.height == scene.Height && fxDistort.samples == scene.SampleDesc.Count) return true;
    ReleaseFxDistort();
    D3D11_TEXTURE2D_DESC td{}; td.Width = scene.Width; td.Height = scene.Height; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc = scene.SampleDesc; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    D3D11_TEXTURE2D_DESC rd = td; rd.SampleDesc = {1, 0}; rd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bool ok = true;
    for (int i = 0; i < 2 && ok; ++i)
        ok = SUCCEEDED(device->CreateTexture2D(&td, nullptr, &fxDistort.texture[i])) && SUCCEEDED(device->CreateRenderTargetView(fxDistort.texture[i], nullptr, &fxDistort.target[i]))
            && SUCCEEDED(device->CreateTexture2D(&rd, nullptr, &fxDistort.resolved[i])) && SUCCEEDED(device->CreateShaderResourceView(fxDistort.resolved[i], nullptr, &fxDistort.view[i]));
    if (ok) {
        std::vector<float> pixels(static_cast<std::size_t>(scene.Width) * scene.Height * 4);
        for (UINT y = 0; y < scene.Height; ++y)
            for (UINT x = 0; x < scene.Width; ++x) {
                float* p = &pixels[(static_cast<std::size_t>(y) * scene.Width + x) * 4];
                p[0] = (x + 0.5f) / scene.Width - 0.5f; p[1] = (y + 0.5f) / scene.Height - 0.5f; p[2] = 1.0f; p[3] = 1.0f;
            }
        D3D11_TEXTURE2D_DESC wd = rd; wd.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; wd.Usage = D3D11_USAGE_IMMUTABLE;
        D3D11_SUBRESOURCE_DATA data{pixels.data(), scene.Width * 16, 0};
        ok = SUCCEEDED(device->CreateTexture2D(&wd, &data, &fxDistort.where)) && SUCCEEDED(device->CreateShaderResourceView(fxDistort.where, nullptr, &fxDistort.whereView));
    }
    if (!ok) { ReleaseFxDistort(); LOG_ERROR("Heat haze: targets failed ({} x {}, samples {})", scene.Width, scene.Height, scene.SampleDesc.Count); return false; }
    fxDistort.width = scene.Width; fxDistort.height = scene.Height; fxDistort.samples = scene.SampleDesc.Count;
    LOG_INFO("Heat haze: {} x {}, samples {}", scene.Width, scene.Height, scene.SampleDesc.Count);
    return true;
}

// The pixel shader slot holding a full-size copy of the picture (not depth), or -1. Particle textures are never frame sized.
int FxSceneCopySlot(ID3D11DeviceContext* ctx, DXGI_FORMAT* format = nullptr)
{
    if (!fxFrameW || !fxFrameH) return -1;
    ID3D11ShaderResourceView* views[16]{}; ctx->PSGetShaderResources(0, 16, views);
    int slot = -1;
    for (int i = 0; i < 16; ++i) {
        if (!views[i]) continue;
        if (slot < 0) {
            D3D11_SHADER_RESOURCE_VIEW_DESC vd{}; views[i]->GetDesc(&vd);
            if (vd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D) {
                const auto f = vd.Format;
                const bool colour = f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM ||
                    f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8X8_UNORM || f == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                    f == DXGI_FORMAT_R11G11B10_FLOAT || f == DXGI_FORMAT_R10G10B10A2_UNORM;
                ID3D11Resource* resource = nullptr; views[i]->GetResource(&resource);
                ID3D11Texture2D* texture = nullptr; if (resource) { resource->QueryInterface(IID_PPV_ARGS(&texture)); resource->Release(); }
                if (texture) {
                    D3D11_TEXTURE2D_DESC d{}; texture->GetDesc(&d); texture->Release();
                    if (colour && d.Width == fxFrameW && d.Height == fxFrameH && d.SampleDesc.Count == 1) { slot = i; if (format) *format = f; }
                }
            }
        }
        views[i]->Release();
    }
    return slot;
}

// Moves the finished picture (t0) by the haze targets (t1 over 0, t2 over 1). Shifts beyond 8 % of the screen are
// taken as something that is not a haze shader and ignored.
constexpr char FX_DISTORT_SHADER[] = R"HLSL(
Texture2D<float4> frame : register(t0);
Texture2D<float4> overZero : register(t1);
Texture2D<float4> overOne : register(t2);
SamplerState smooth : register(s0);
float4 distortPS(float4 position : SV_POSITION) : SV_Target {
    int3 p=int3(position.xy,0);
    float4 own=frame.Load(p), a=overZero.Load(p), b=overOne.Load(p);
    float cover=saturate(1-(b.b-a.b));
    if(cover<0.002 || a.b<1e-4) return own;
    uint W,H; frame.GetDimensions(W,H);
    float2 here=(position.xy)/float2(W,H), at=a.rg/a.b+0.5;
    if(any(abs(at-here)>0.08)) return own;
    float3 moved=frame.SampleLevel(smooth,at,0).rgb;
    return float4(lerp(own.rgb,moved,cover),own.a);
}
)HLSL";

// Draws a haze effect into the two haze targets, its picture copy swapped for the positions. True when it was drawn there.
template <class Draw>
bool CaptureDistortionDraw(ID3D11DeviceContext* ctx, Draw draw, int slot, const D3D11_TEXTURE2D_DESC& scene, ID3D11RenderTargetView* const (&targets)[8], ID3D11DepthStencilView* depthView)
{
    if (!EnsureFxDistort(scene)) return false;
    if (!fxDistort.cleared) {
        const float zero[4]{0, 0, 0, 0}, one[4]{1, 1, 1, 1};
        ctx->ClearRenderTargetView(fxDistort.target[0], zero); ctx->ClearRenderTargetView(fxDistort.target[1], one); fxDistort.cleared = true;
    }
    ID3D11ShaderResourceView* theirs = nullptr; ctx->PSGetShaderResources(slot, 1, &theirs);
    ctx->PSSetShaderResources(slot, 1, &fxDistort.whereView);
    for (int i = 0; i < 2; ++i) { ctx->OMSetRenderTargets(1, &fxDistort.target[i], depthView); draw(); }
    ctx->PSSetShaderResources(slot, 1, &theirs); SafeRelease(theirs);
    ctx->OMSetRenderTargets(8, targets, depthView);
    ++fxDistort.draws;
    return true;
}

void ReleaseFxLayer()
{
    for (int i = 0; i < 3; ++i) { SafeRelease(fxLayer.view[i]); SafeRelease(fxLayer.resolved[i]); SafeRelease(fxLayer.target[i]); SafeRelease(fxLayer.texture[i]); }
    for (auto& [blend, state] : fxDimStates) { SafeRelease(state); if (blend) blend->Release(); }
    fxDimStates.clear(); fxGlowView = nullptr; fxFrameViews[0] = fxFrameViews[1] = fxFrameViews[2] = nullptr;
    for (int i = 0; i < 2; ++i) {
        SafeRelease(fxLayer.depthView[i]); SafeRelease(fxLayer.depthTarget[i]); SafeRelease(fxLayer.depthTexture[i]);
    }
    SafeRelease(fxAlphaDepthBlend);
    fxSmokeGuide = {};
    for (auto& [func, state] : fxDepthStates) SafeRelease(state);
    fxDepthStates.clear();
    fxLayer.width = fxLayer.height = fxLayer.samples = 0; fxLayer.format = fxLayer.sceneFormat = DXGI_FORMAT_UNKNOWN; fxCleared = false;
    ReleaseFxDistort();
}

bool EnsureFxLayer(const D3D11_TEXTURE2D_DESC& scene, DXGI_FORMAT sceneFormat)
{
    if (fxLayer.texture[0] && fxLayer.width == scene.Width && fxLayer.height == scene.Height && fxLayer.samples == scene.SampleDesc.Count && fxLayer.sceneFormat == sceneFormat) return true;
    ReleaseFxLayer();
    DXGI_FORMAT format = sceneFormat;
    if (sceneFormat == DXGI_FORMAT_R8G8B8A8_UNORM || sceneFormat == DXGI_FORMAT_B8G8R8A8_UNORM) {
        UINT quality = 0;
        const auto floating = DXGI_FORMAT_R16G16B16A16_FLOAT;
        if (SUCCEEDED(device->CheckMultisampleQualityLevels(floating, scene.SampleDesc.Count, &quality)) &&
            (scene.SampleDesc.Quality < quality || scene.SampleDesc.Quality == D3D11_STANDARD_MULTISAMPLE_PATTERN))
            format = floating;   // preserve additive energy above white when deriving the effect's transmission
    }
    D3D11_TEXTURE2D_DESC td{}; td.Width = scene.Width; td.Height = scene.Height; td.MipLevels = 1; td.ArraySize = 1; td.Format = format;
    td.SampleDesc = scene.SampleDesc; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    D3D11_TEXTURE2D_DESC rd = td; rd.SampleDesc = {1, 0}; rd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bool ok = true;
    for (int i = 0; i < 3 && ok; ++i)
        ok = SUCCEEDED(device->CreateTexture2D(&td, nullptr, &fxLayer.texture[i])) && SUCCEEDED(device->CreateRenderTargetView(fxLayer.texture[i], nullptr, &fxLayer.target[i]))
            && SUCCEEDED(device->CreateTexture2D(&rd, nullptr, &fxLayer.resolved[i])) && SUCCEEDED(device->CreateShaderResourceView(fxLayer.resolved[i], nullptr, &fxLayer.view[i]));
    if (ok && scene.SampleDesc.Count > 1) {   // optional: without it effects are fogged as if they lay on the surface
        D3D11_TEXTURE2D_DESC zd = td; zd.Format = DXGI_FORMAT_R32_TYPELESS; zd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{}; dv.Format = DXGI_FORMAT_D32_FLOAT; dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{}; sv.Format = DXGI_FORMAT_R32_FLOAT; sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
        for (int i = 0; i < 2; ++i) {
            if (FAILED(device->CreateTexture2D(&zd, nullptr, &fxLayer.depthTexture[i])) ||
                FAILED(device->CreateDepthStencilView(fxLayer.depthTexture[i], &dv, &fxLayer.depthTarget[i])) ||
                FAILED(device->CreateShaderResourceView(fxLayer.depthTexture[i], &sv, &fxLayer.depthView[i]))) {
                SafeRelease(fxLayer.depthView[i]); SafeRelease(fxLayer.depthTarget[i]); SafeRelease(fxLayer.depthTexture[i]);
            }
        }
        D3D11_BLEND_DESC alphaDepth{};
        alphaDepth.AlphaToCoverageEnable = TRUE;
        device->CreateBlendState(&alphaDepth, &fxAlphaDepthBlend);
    }
    if (!ok) { ReleaseFxLayer(); LOG_ERROR("Effect layer: targets failed ({} x {}, format {}, samples {})", scene.Width, scene.Height, static_cast<int>(format), scene.SampleDesc.Count); return false; }
    fxLayer.width = scene.Width; fxLayer.height = scene.Height; fxLayer.samples = scene.SampleDesc.Count; fxLayer.format = format; fxLayer.sceneFormat = sceneFormat;
    LOG_INFO("Effect layer: {} x {}, format {}, samples {}", scene.Width, scene.Height, static_cast<int>(format), scene.SampleDesc.Count);
    return true;
}

// A particle draw (blended, depth tested without writing, dynamic vertices, into the scene) that is to be left out of the
// frame. Draws with a depth bias stay: those are bullet marks and other decals lying on surfaces.
bool HideEffectDraw(ID3D11DeviceContext* ctx)
{
    if (!fxHide.load(std::memory_order_relaxed) || ctx != context || fxInside) return false;
    ID3D11BlendState* blend = nullptr; float factor[4]; UINT mask = 0; ctx->OMGetBlendState(&blend, factor, &mask);
    if (!blend) return false;
    D3D11_BLEND_DESC bd{}; blend->GetDesc(&bd); blend->Release();
    const auto& colour = bd.RenderTarget[0];
    if (!colour.BlendEnable || (colour.RenderTargetWriteMask & (D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE)) == 0) return false;
    ID3D11DepthStencilState* depthState = nullptr; UINT stencil = 0; ctx->OMGetDepthStencilState(&depthState, &stencil);
    if (!depthState) return false;
    D3D11_DEPTH_STENCIL_DESC dd{}; depthState->GetDesc(&dd); depthState->Release();
    if (!dd.DepthEnable || dd.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ZERO) return false;
    ID3D11Buffer* vertices = nullptr; UINT stride = 0, offset = 0; ctx->IAGetVertexBuffers(0, 1, &vertices, &stride, &offset);
    if (!vertices) return false;
    D3D11_BUFFER_DESC vd{}; vertices->GetDesc(&vd); vertices->Release();
    if (vd.Usage != D3D11_USAGE_DYNAMIC) return false;
    ID3D11RasterizerState* raster = nullptr; ctx->RSGetState(&raster);
    if (raster) {
        D3D11_RASTERIZER_DESC rs{}; raster->GetDesc(&rs); raster->Release();
        if (rs.DepthBias != 0 || rs.SlopeScaledDepthBias != 0.0f) return false;
    }
    ID3D11RenderTargetView* target = nullptr; ctx->OMGetRenderTargets(1, &target, nullptr);
    if (!target) return false;
    ID3D11Resource* resource = nullptr; target->GetResource(&resource); target->Release();
    ID3D11Texture2D* texture = nullptr; if (resource) { resource->QueryInterface(IID_PPV_ARGS(&texture)); resource->Release(); }
    if (!texture) return false;
    D3D11_TEXTURE2D_DESC scene{}; texture->GetDesc(&scene); texture->Release();
    if (scene.Width != fxFrameW || scene.Height != fxFrameH) return false;
    ++fxHidden;
    return true;
}

// Called after the game's own draw. 'draw' issues the same draw again.
// True when the draw is an effect and now lies in the layer.
template <class Draw>
bool CaptureEffectDraw(ID3D11DeviceContext* ctx, Draw draw)
{
    if (!fxWanted.load(std::memory_order_relaxed) || ctx != context || fxInside) return false;
    ID3D11BlendState* blend = nullptr; float factor[4]; UINT mask = 0; ctx->OMGetBlendState(&blend, factor, &mask);
    if (!blend) return false;
    D3D11_BLEND_DESC bd{}; blend->GetDesc(&bd); blend->Release();
    const auto& colour = bd.RenderTarget[0];
    DXGI_FORMAT copyFormat = DXGI_FORMAT_UNKNOWN;
    const int sceneSlot = FxSceneCopySlot(ctx, &copyFormat);
    if (sceneSlot >= 0 && fxDistortLogged < 12) {   // which draws read the picture copy, to tell what is caught and what is not
        static std::set<std::uint64_t> seen;
        const std::uint64_t key = (static_cast<std::uint64_t>(colour.BlendEnable) << 40) | (static_cast<std::uint64_t>(colour.SrcBlend) << 32) |
            (static_cast<std::uint64_t>(colour.DestBlend) << 24) | (static_cast<std::uint64_t>(colour.BlendOp) << 16) | (static_cast<std::uint64_t>(sceneSlot) << 8) | static_cast<std::uint64_t>(copyFormat);
        if (seen.insert(key).second) {
            ++fxDistortLogged;
            LOG_INFO("Heat haze: draw reading the picture copy at slot {} (format {}), blend {} src {} dest {} op {}, tick {}", sceneSlot, static_cast<int>(copyFormat),
                colour.BlendEnable ? 1 : 0, static_cast<int>(colour.SrcBlend), static_cast<int>(colour.DestBlend), static_cast<int>(colour.BlendOp), Components::Playback::GetTimelineTick());
        }
    }
    if (!colour.BlendEnable || colour.BlendOp != D3D11_BLEND_OP_ADD ||
        (colour.RenderTargetWriteMask & (D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE)) == 0) return false;
    // Source-over smoke and additive glow can be replayed independently of the scene.
    // Modulation, projected shadows and destination-dependent passes stay in the native render.
    const bool spriteSource = colour.SrcBlend == D3D11_BLEND_ONE || colour.SrcBlend == D3D11_BLEND_SRC_ALPHA;
    const bool additive = spriteSource && colour.DestBlend == D3D11_BLEND_ONE;
    const bool alphaBody = spriteSource && colour.DestBlend == D3D11_BLEND_INV_SRC_ALPHA;
    // Darkening effects that multiply what is behind them (dark smoke and soot puffs): result = background x source (x2), linear in
    // the background, so the over-black / over-white pair reproduces them exactly too. They were left in the game's own picture,
    // which the traced picture replaces, and so went missing (and did not block light).
    const auto src = colour.SrcBlend, dst = colour.DestBlend;
    // "Screen" brightening (source x (1 - background) + background) is linear in the background as well.
    const bool multiply = (src == D3D11_BLEND_DEST_COLOR && (dst == D3D11_BLEND_ZERO || dst == D3D11_BLEND_SRC_COLOR)) ||
                          (src == D3D11_BLEND_ZERO && dst == D3D11_BLEND_SRC_COLOR) ||
                          (src == D3D11_BLEND_INV_DEST_COLOR && dst == D3D11_BLEND_ONE);
    if (!additive && !alphaBody && !multiply) {
        static std::set<int> seenBlends; static unsigned logged = 0;   // which other blends effects use (diagnostic, once each)
        if (logged < 16 && seenBlends.insert(static_cast<int>(src) | static_cast<int>(dst) << 8).second) {
            ++logged;
            LOG_INFO("Effect layer: blended draw left to the game (src {} dest {}), tick {}", static_cast<int>(src), static_cast<int>(dst), Components::Playback::GetTimelineTick());
        }
        return false;
    }

    ID3D11RasterizerState* raster = nullptr;
    ctx->RSGetState(&raster);
    if (raster) {
        D3D11_RASTERIZER_DESC rs{};
        raster->GetDesc(&rs);
        raster->Release();
        if (rs.DepthBias != 0 || rs.SlopeScaledDepthBias != 0.0f || rs.FillMode != D3D11_FILL_SOLID) return false;
    }
    ID3D11DepthStencilState* depthState = nullptr; UINT stencil = 0; ctx->OMGetDepthStencilState(&depthState, &stencil);
    if (!depthState) return false;   // the default state writes depth
    D3D11_DEPTH_STENCIL_DESC dd{}; depthState->GetDesc(&dd); depthState->Release();
    if (!dd.DepthEnable || dd.DepthWriteMask != D3D11_DEPTH_WRITE_MASK_ZERO) return false;
    auto keepsStencil = [](const D3D11_DEPTH_STENCILOP_DESC& face) {
        return face.StencilFailOp == D3D11_STENCIL_OP_KEEP &&
               face.StencilDepthFailOp == D3D11_STENCIL_OP_KEEP && face.StencilPassOp == D3D11_STENCIL_OP_KEEP;
    };
    if (dd.StencilEnable && (!keepsStencil(dd.FrontFace) || !keepsStencil(dd.BackFace))) return false;
    ID3D11Buffer* vertices = nullptr; UINT stride = 0, offset = 0; ctx->IAGetVertexBuffers(0, 1, &vertices, &stride, &offset);
    if (!vertices) return false;
    D3D11_BUFFER_DESC vd{}; vertices->GetDesc(&vd); vertices->Release();
    // Static geometry (map decals, glass panes) is drawn by the ray-traced pass itself. Glowing parts of models are not:
    // a laser sight's beam, additive and from the weapon model's own small vertex buffer, was painted over by the traced
    // picture. Additive draws from small static buffers (models; the map's buffers are far larger) go into the layer.
    constexpr UINT FX_MODEL_BUFFER = 8u << 20;
    const bool modelGlow = vd.Usage != D3D11_USAGE_DYNAMIC && additive && vd.ByteWidth <= FX_MODEL_BUFFER;
    if (vd.Usage != D3D11_USAGE_DYNAMIC && additive) {
        static std::set<UINT> seenSizes; static unsigned logged = 0;
        if (logged < 24 && seenSizes.insert(vd.ByteWidth).second) {
            ++logged;
            LOG_INFO("Effect layer: additive draw from a static buffer of {} bytes (stride {}), {}, tick {}", vd.ByteWidth, stride,
                modelGlow ? "taken as a model's glow" : "left to the map", Components::Playback::GetTimelineTick());
        }
    }
    if (vd.Usage != D3D11_USAGE_DYNAMIC && !modelGlow) return false;
    ID3D11RenderTargetView* targets[8]{}; ID3D11DepthStencilView* depthView = nullptr; ctx->OMGetRenderTargets(8, targets, &depthView);
    bool captured = false;
    const bool singleTarget = std::none_of(targets + 1, targets + 8, [](const auto* target) { return target != nullptr; });
    if (singleTarget && targets[0] && depthView) {
        ID3D11Resource* resource = nullptr; targets[0]->GetResource(&resource);
        ID3D11Texture2D* texture = nullptr; if (resource) { resource->QueryInterface(IID_PPV_ARGS(&texture)); resource->Release(); }
        if (texture) {
            D3D11_TEXTURE2D_DESC scene{}; texture->GetDesc(&scene); texture->Release();
            D3D11_RENDER_TARGET_VIEW_DESC view{}; targets[0]->GetDesc(&view);
            if (scene.Width != fxFrameW || scene.Height != fxFrameH) ++fxOtherSize;
            else if (sceneSlot >= 0) {   // heat haze: shifts of the picture, not colour (additive ones would add the dark copy: left out)
                fxInside = true;
                captured = additive || CaptureDistortionDraw(ctx, draw, sceneSlot, scene, targets, depthView);
                fxInside = false;
            }
            else if (EnsureFxLayer(scene, view.Format)) {
                fxInside = true;
                if (!fxCleared) {
                    const float black[4]{0, 0, 0, 1}, white[4]{1, 1, 1, 1};
                    ctx->ClearRenderTargetView(fxLayer.target[0], black); ctx->ClearRenderTargetView(fxLayer.target[1], white); ctx->ClearRenderTargetView(fxLayer.target[2], black); fxCleared = true;
                    const bool reversed = dd.DepthFunc == D3D11_COMPARISON_GREATER || dd.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL;
                    for (auto* target : fxLayer.depthTarget)
                        if (target) ctx->ClearDepthStencilView(target, D3D11_CLEAR_DEPTH, reversed ? 0.0f : 1.0f, 0);
                }
                for (int i = 0; i < 2; ++i) { ctx->OMSetRenderTargets(1, &fxLayer.target[i], depthView); draw(); }
                {   // Alpha-over smoke attenuates the additive light behind it.
                    ID3D11BlendState* theirs = nullptr; float theirFactor[4]; UINT theirMask = 0; ctx->OMGetBlendState(&theirs, theirFactor, &theirMask);
                    if (alphaBody && theirs) {   // (a multiplying effect dims the light under it with its own blend)
                        auto found = fxDimStates.find(theirs);
                        if (found == fxDimStates.end()) {
                            D3D11_BLEND_DESC dim = bd; dim.RenderTarget[0].SrcBlend = D3D11_BLEND_ZERO; dim.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
                            ID3D11BlendState* made = nullptr; device->CreateBlendState(&dim, &made);
                            theirs->AddRef(); found = fxDimStates.emplace(theirs, made).first;
                        }
                        if (found->second) ctx->OMSetBlendState(found->second, theirFactor, theirMask);
                    }
                    ctx->OMSetRenderTargets(1, &fxLayer.target[2], depthView); draw();
                    ctx->OMSetBlendState(theirs, theirFactor, theirMask); SafeRelease(theirs);
                }
                // Additive sprites cannot replace smoke depth. Smoke with an explicit source-alpha
                // transmission uses its native shader's alpha to cover depth samples, while its
                // colour and transmission still use the original continuous blend.
                const int layer = !fxLegacyDepth && additive ? 1 : 0;
                auto* depthTarget = fxLayer.depthTarget[layer];
                if (depthTarget && (fxLegacyDepth || additive || (alphaBody && fxAlphaDepthBlend))) {
                    auto& writing = fxDepthStates[dd.DepthFunc];
                    if (!writing) { D3D11_DEPTH_STENCIL_DESC wd = dd; wd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; wd.StencilEnable = FALSE; device->CreateDepthStencilState(&wd, &writing); }
                    if (writing) {
                        ID3D11DepthStencilState* theirs = nullptr; UINT reference = 0; ctx->OMGetDepthStencilState(&theirs, &reference);
                        ID3D11BlendState* oldBlend = nullptr;
                        ctx->OMGetBlendState(&oldBlend, factor, &mask);
                        const bool useCoverage = !fxLegacyDepth && fxAlphaDepthBlend &&
                            (alphaBody || colour.SrcBlend == D3D11_BLEND_SRC_ALPHA);
                        if (useCoverage) {
                            ctx->OMSetBlendState(fxAlphaDepthBlend, factor, mask);
                            ctx->OMSetRenderTargets(1, &fxLayer.target[0], depthTarget);
                        } else {
                            ctx->OMSetRenderTargets(0, nullptr, depthTarget);
                        }
                        ctx->OMSetDepthStencilState(writing, 0);
                        draw();
                        ctx->OMSetBlendState(oldBlend, factor, mask);
                        SafeRelease(oldBlend);
                        ctx->OMSetDepthStencilState(theirs, reference); SafeRelease(theirs);
                    }
                }
                ctx->OMSetRenderTargets(8, targets, depthView);
                fxInside = false; ++fxDraws; captured = true;
            }
        }
    }
    for (auto*& t : targets) SafeRelease(t);
    SafeRelease(depthView);
    return captured;
}
// The game's draw, and its copy in the layer: while the layer is composited by us the effect is drawn there only.
template <class Draw>
void RunEffectDraw(ID3D11DeviceContext* ctx, Draw draw)
{
    if (rtViewmodelSource) {
        draw();
        CaptureRtViewmodelDraw(ctx, draw);
        return;
    }
    if (HideEffectDraw(ctx)) return;
    if (fxOnlyLayer.load(std::memory_order_relaxed) && CaptureEffectDraw(ctx, draw)) return;
    draw();
    if (!fxOnlyLayer.load(std::memory_order_relaxed)) CaptureEffectDraw(ctx, draw);
}

// The final pass calls this once a frame: hooks on first use, then the two resolved pictures (false: nothing was drawn).
bool TakeEffectLayer(UINT width, UINT height, ID3D11ShaderResourceView* (&views)[3])
{
    views[0] = views[1] = views[2] = nullptr;
    fxFrameW = width; fxFrameH = height;
    if (!fxHooked) {
        fxHooked = true;
        InstallRtViewmodelHook();
        LOG_INFO("Effect layer: using the shared draw hooks");
        return false;
    }
    static unsigned frame = 0;
    if ((frame++ % 600) == 0) LOG_INFO("Effect layer: {} effect draws this frame ({} blended draws into other sizes so far), {} particle draws hidden since the last report", fxDraws, fxOtherSize, fxHidden), fxHidden = 0;
    const bool any = fxCleared && fxDraws > 0;
    fxGlowView = any ? fxLayer.view[2] : nullptr;
    if (any)
        for (int i = 0; i < 3; ++i) {
            if (fxLayer.samples > 1) context->ResolveSubresource(fxLayer.resolved[i], 0, fxLayer.texture[i], 0, fxLayer.format);
            else context->CopyResource(fxLayer.resolved[i], fxLayer.texture[i]);
            if (i < 2) views[i] = fxLayer.view[i];
        }
    if (any) views[2] = fxLayer.depthView[0];
    for (int i = 0; i < 3; ++i) fxFrameViews[i] = views[i];
    fxDistortViews[0] = fxDistortViews[1] = nullptr;
    if (fxDistort.cleared && fxDistort.draws > 0) {
        for (int i = 0; i < 2; ++i) {
            if (fxDistort.samples > 1) context->ResolveSubresource(fxDistort.resolved[i], 0, fxDistort.texture[i], 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
            else context->CopyResource(fxDistort.resolved[i], fxDistort.texture[i]);
            fxDistortViews[i] = fxDistort.view[i];
        }
    }
    fxDistort.cleared = false; fxDistort.draws = 0;
    fxCleared = false; fxDraws = 0;
    return any;
}
