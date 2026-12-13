// T6's DEPTH_HACK draw list contains the camera weapon and hands. Replay its
// opaque draws into a private depth target with the original skinning and clip tests.
using T6SurfaceListFn = void(__cdecl*)(const void*, const std::uint8_t*, const void*);
T6SurfaceListFn rtViewmodelDrawList = nullptr;
thread_local const std::uint8_t* rtViewmodelSource = nullptr;
std::atomic<bool> rtViewmodelWanted{false};
struct RtViewmodelConstants
{
    glm::mat4 inverseProjection{}, inverseView{};
    glm::vec4 origin{}, viewport{}, depth{};
};
struct RtViewmodelCapture
{
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> target;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> states[2];
    D3D11_TEXTURE2D_DESC desc{};
    RtViewmodelConstants camera{};
    bool captured = false;
} rtViewmodel;

constexpr std::uintptr_t T6_SURFACE_LIST = 0x743700;
constexpr std::uintptr_t T6_VIEWMODEL_DRAW_RETURN = 0x770943;

void __cdecl RtViewmodelDrawListHook(const void* list, const std::uint8_t* source, const void* commands)
{
    const auto previous = rtViewmodelSource;
    if (rtViewmodelWanted.load(std::memory_order_relaxed) &&
        reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == T6_VIEWMODEL_DRAW_RETURN)
        rtViewmodelSource = source;
    rtViewmodelDrawList(list, source, commands);
    rtViewmodelSource = previous;
}

void InstallRtViewmodelHook()
{
    if (Mod::GetGameInterface()->GetGame() != Types::Game::T6) return;
    constexpr std::uint8_t expectedList[] = {0x8b, 0x54, 0x24, 0x08, 0x83, 0xec, 0x30};
    constexpr std::uint8_t expectedCall[] = {0xe8, 0xbd, 0x2d, 0xfd, 0xff};
    const auto* list = reinterpret_cast<const void*>(T6_SURFACE_LIST);
    const auto* call = reinterpret_cast<const void*>(T6_VIEWMODEL_DRAW_RETURN - sizeof(expectedCall));
    if (IsBadReadPtr(list, sizeof(expectedList)) || IsBadReadPtr(call, sizeof(expectedCall)) ||
        std::memcmp(list, expectedList, sizeof(expectedList)) || std::memcmp(call, expectedCall, sizeof(expectedCall)))
        return;
    try {
        HookManager::CreateHook(T6_SURFACE_LIST, reinterpret_cast<std::uintptr_t>(&RtViewmodelDrawListHook),
            reinterpret_cast<std::uintptr_t*>(&rtViewmodelDrawList));
    } catch (const std::exception& error) {
        LOG_WARN("First-person RT hook unavailable: {}", error.what());
    }
}

bool EnsureRtViewmodelDepth(const D3D11_TEXTURE2D_DESC& desc)
{
    if (rtViewmodel.target && rtViewmodel.desc.Width == desc.Width && rtViewmodel.desc.Height == desc.Height &&
        rtViewmodel.desc.SampleDesc.Count == desc.SampleDesc.Count && rtViewmodel.desc.SampleDesc.Quality == desc.SampleDesc.Quality)
        return true;
    rtViewmodel.view.Reset();
    rtViewmodel.target.Reset();
    rtViewmodel.texture.Reset();
    D3D11_TEXTURE2D_DESC td{};
    td.Width = desc.Width;
    td.Height = desc.Height;
    td.ArraySize = td.MipLevels = 1;
    td.SampleDesc = desc.SampleDesc;
    td.Format = DXGI_FORMAT_R32_TYPELESS;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
    dv.Format = DXGI_FORMAT_D32_FLOAT;
    dv.ViewDimension = td.SampleDesc.Count > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_R32_FLOAT;
    sv.ViewDimension = td.SampleDesc.Count > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
    sv.Texture2D.MipLevels = 1;
    if (FAILED(device->CreateTexture2D(&td, nullptr, rtViewmodel.texture.GetAddressOf())) ||
        FAILED(device->CreateShaderResourceView(rtViewmodel.texture.Get(), &sv, rtViewmodel.view.GetAddressOf())) ||
        FAILED(device->CreateDepthStencilView(rtViewmodel.texture.Get(), &dv, rtViewmodel.target.GetAddressOf())))
        return false;
    rtViewmodel.desc = td;
    LOG_INFO("First-person RT depth capture: {} x {}, {} samples", td.Width, td.Height, td.SampleDesc.Count);
    return true;
}

template <class Draw>
void CaptureRtViewmodelDraw(ID3D11DeviceContext* ctx, Draw draw)
{
    using Microsoft::WRL::ComPtr;
    if (!rtViewmodelSource || ctx != context) return;
    ComPtr<ID3D11BlendState> blend;
    float blendFactor[4]{};
    UINT sampleMask = 0;
    ctx->OMGetBlendState(blend.GetAddressOf(), blendFactor, &sampleMask);
    if (blend) {
        D3D11_BLEND_DESC bd{};
        blend->GetDesc(&bd);
        if (bd.RenderTarget[0].BlendEnable) return;
    }
    ComPtr<ID3D11DepthStencilState> oldDepth;
    UINT stencil = 0;
    ctx->OMGetDepthStencilState(oldDepth.GetAddressOf(), &stencil);
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE;
    dd.DepthFunc = D3D11_COMPARISON_LESS;
    if (oldDepth) oldDepth->GetDesc(&dd);
    if (!dd.DepthEnable || dd.DepthFunc == D3D11_COMPARISON_NEVER || dd.DepthFunc == D3D11_COMPARISON_ALWAYS) return;
    UINT viewportCount = 1;
    D3D11_VIEWPORT vp{};
    ctx->RSGetViewports(&viewportCount, &vp);
    if (viewportCount != 1 || vp.Width < 1 || vp.Height < 1 || vp.MaxDepth - vp.MinDepth < 1e-4f) return;

    ComPtr<ID3D11DepthStencilView> dsv;
    ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ctx->OMGetRenderTargets(static_cast<UINT>(std::size(targets)), targets, dsv.GetAddressOf());
    struct ReleaseTargets {
        ID3D11RenderTargetView* (&views)[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
        ~ReleaseTargets() { for (auto*& view : views) SafeRelease(view); }
    } release{targets};
    if (!dsv) return;
    const glm::vec4 viewport(vp.TopLeftX, vp.TopLeftY, vp.Width, vp.Height);
    if (rtViewmodel.captured) {
        if (rtViewmodel.camera.viewport != viewport || rtViewmodel.camera.depth.x != vp.MinDepth ||
            rtViewmodel.camera.depth.y != vp.MaxDepth) return;
    } else {
        ComPtr<ID3D11Resource> resource;
        ComPtr<ID3D11Texture2D> texture;
        dsv->GetResource(resource.GetAddressOf());
        if (!resource || FAILED(resource.As(&texture))) return;
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);

        // R_BeginView copies the active GfxViewParms into the command source at +0x1650.
        // Its view, projection and origin were established by R_SetupViewParms.
        glm::mat4 view, projection;
        glm::vec3 origin;
        std::memcpy(&view[0][0], rtViewmodelSource + 0x1650, sizeof(view));
        std::memcpy(&projection[0][0], rtViewmodelSource + 0x1690, sizeof(projection));
        std::memcpy(&origin[0], rtViewmodelSource + 0x1750, 3 * sizeof(float));
        const float viewDet = glm::determinant(view), projDet = glm::determinant(projection);
        if (!std::isfinite(viewDet) || std::abs(viewDet) < 0.01f ||
            !std::isfinite(projDet) || std::abs(projDet) < 1e-4f ||
            !std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z) ||
            !EnsureRtViewmodelDepth(desc)) return;
        const bool reverse = dd.DepthFunc == D3D11_COMPARISON_GREATER || dd.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL ||
            (dd.DepthFunc == D3D11_COMPARISON_EQUAL && projection[2][2] <= 0.0f);
        rtViewmodel.camera = {glm::inverse(projection), glm::inverse(view), glm::vec4(origin, 0), viewport,
            glm::vec4(vp.MinDepth, vp.MaxDepth, reverse ? 0.0f : 1.0f, 0)};
    }
    const bool reverse = rtViewmodel.camera.depth.z == 0;
    auto& state = rtViewmodel.states[reverse];
    if (!state) {
        D3D11_DEPTH_STENCIL_DESC privateDepth{};
        privateDepth.DepthEnable = TRUE;
        privateDepth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        privateDepth.DepthFunc = reverse ? D3D11_COMPARISON_GREATER_EQUAL : D3D11_COMPARISON_LESS_EQUAL;
        if (FAILED(device->CreateDepthStencilState(&privateDepth, state.GetAddressOf()))) return;
    }
    if (!rtViewmodel.captured)
        ctx->ClearDepthStencilView(rtViewmodel.target.Get(), D3D11_CLEAR_DEPTH, rtViewmodel.camera.depth.z, 0);
    ctx->OMSetRenderTargets(0, nullptr, rtViewmodel.target.Get());
    ctx->OMSetDepthStencilState(state.Get(), 0);
    draw();
    ctx->OMSetDepthStencilState(oldDepth.Get(), stencil);
    ctx->OMSetRenderTargets(static_cast<UINT>(std::size(targets)), targets, dsv.Get());
    rtViewmodel.captured = true;
}
