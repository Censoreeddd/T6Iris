// Included from LightingLab.inl after RtWaterProbe.inl (inside D3D11.cpp's private namespace).
// v707: "Save pictures for diagnosis". One click and, three seconds later (time to hide the window and put the camera where the trouble is),
// the pictures of ONE frame are written as .bmp files into <the game's folder>\T6iris-rt-capture:
//   NN-game.bmp          the game's own picture, as the composite received it (before any ray-traced lighting)
//   NN-after.bmp         what the composite drew, before the passes that follow it (outline repair, edges, clarity)
//   NN-final.bmp         everything the lighting draws, before the menus and before ReShade
//   NN-view5/6/7/9/10    the composite drawn again as debug views 5 (G-buffer albedo), 6 (normals), 7 (raw light),
//                        9 (relighting coverage) and 10 (motion)
// It changes no picture: it copies, draws the extra views into a texture of its own and writes files. The frame is chosen at the start of the
// composite; the views are drawn right after the composite's own draw (in its bindings), the last picture at the end of the lighting's passes.
constexpr unsigned long long RT_CAPTURE_DELAY_MS = 3000;
constexpr int RT_CAPTURE_VIEWS[] = {5, 6, 7, 9, 10};

unsigned long long rtCaptureAt = 0;     // GetTickCount64() of the frame to save, 0 = nothing asked
bool rtCaptureRunning = false;          // the frame is chosen: pictures are being collected
struct RtCaptureShot { ID3D11Texture2D* staging = nullptr; std::string name; };
std::vector<RtCaptureShot> rtCaptureShots;

void RtCaptureRequest()
{
    rtCaptureAt = GetTickCount64() + RT_CAPTURE_DELAY_MS;
    LOG_INFO("Diagnostic pictures: they are saved in {} s", RT_CAPTURE_DELAY_MS / 1000);
}
long long RtCaptureMsLeft()
{
    if (!rtCaptureAt) return -1;
    const auto now = GetTickCount64();
    return rtCaptureAt > now ? static_cast<long long>(rtCaptureAt - now) : 0;
}
bool RtCaptureDue() { return rtCaptureAt && GetTickCount64() >= rtCaptureAt; }

void RtCaptureDrop()
{
    for (auto& shot : rtCaptureShots) SafeRelease(shot.staging);
    rtCaptureShots.clear();
    rtCaptureAt = 0;
    rtCaptureRunning = false;
}
void ReleaseRtCapture() { RtCaptureDrop(); }

// A copy of 'source' that the CPU can read, queued now; it is read when the frame is over.
bool RtCaptureAddShot(const char* name, ID3D11Texture2D* source)
{
    if (!source) return false;
    D3D11_TEXTURE2D_DESC d{}; source->GetDesc(&d);
    if (d.SampleDesc.Count != 1) return false;
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &staging))) return false;
    context->CopyResource(staging, source);
    rtCaptureShots.push_back({staging, name});
    return true;
}

// 24-bit, top-down. Formats with 8 bits a channel (RGBA or BGRA) and R10G10B10A2.
bool RtCaptureWriteBmp(const std::filesystem::path& path, ID3D11Texture2D* staging)
{
    D3D11_TEXTURE2D_DESC d{}; staging->GetDesc(&d);
    int kind = 0;   // 1: bytes R G B A   2: bytes B G R A   3: R, G, B in 10 bits each of a 32-bit word
    switch (d.Format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS: kind = 1; break;
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8X8_UNORM: case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: kind = 2; break;
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS: kind = 3; break;
    default: break;
    }
    if (!kind) { LOG_WARN("Diagnostic pictures: the picture format {} cannot be written", static_cast<int>(d.Format)); return false; }
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &m))) return false;
    const UINT w = d.Width, h = d.Height, rowBytes = (w * 3 + 3) & ~3u;
    bool ok = false;
    {
        BITMAPFILEHEADER header{}; BITMAPINFOHEADER info{};
        header.bfType = 0x4d42; header.bfOffBits = sizeof(header) + sizeof(info); header.bfSize = header.bfOffBits + rowBytes * h;
        info.biSize = sizeof(info); info.biWidth = static_cast<LONG>(w); info.biHeight = -static_cast<LONG>(h);
        info.biPlanes = 1; info.biBitCount = 24; info.biCompression = BI_RGB; info.biSizeImage = rowBytes * h;
        std::ofstream out(path, std::ios::binary);
        if (out) {
            out.write(reinterpret_cast<const char*>(&header), sizeof(header));
            out.write(reinterpret_cast<const char*>(&info), sizeof(info));
            std::vector<std::uint8_t> row(rowBytes, 0);
            for (UINT y = 0; y < h; ++y) {
                const auto* source = static_cast<const std::uint8_t*>(m.pData) + static_cast<std::size_t>(y) * m.RowPitch;
                for (UINT x = 0; x < w; ++x) {
                    std::uint8_t r = 0, g = 0, b = 0;
                    if (kind == 1) { r = source[x * 4]; g = source[x * 4 + 1]; b = source[x * 4 + 2]; }
                    else if (kind == 2) { b = source[x * 4]; g = source[x * 4 + 1]; r = source[x * 4 + 2]; }
                    else {
                        std::uint32_t v = 0; std::memcpy(&v, source + x * 4, 4);
                        r = static_cast<std::uint8_t>((v & 1023u) >> 2); g = static_cast<std::uint8_t>(((v >> 10) & 1023u) >> 2); b = static_cast<std::uint8_t>(((v >> 20) & 1023u) >> 2);
                    }
                    row[x * 3] = b; row[x * 3 + 1] = g; row[x * 3 + 2] = r;
                }
                out.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
            }
            ok = static_cast<bool>(out);
        }
    }
    context->Unmap(staging, 0);
    return ok;
}

// The composite drawn again for each debug view into a texture of its own (same format as the screen's), one copy each. The composite's
// parameter buffer is filled again for each view and, at the end, for the view that was shown, so what follows is as it would have been.
void RtCaptureViews(ID3D11RenderTargetView* target, ID3D11Texture2D* frame)
{
    D3D11_TEXTURE2D_DESC d{}; frame->GetDesc(&d);
    D3D11_RENDER_TARGET_VIEW_DESC rd{}; target->GetDesc(&rd);
    d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET; d.CPUAccessFlags = 0; d.MiscFlags = 0;
    d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1; d.SampleDesc.Quality = 0;
    if (rd.Format != DXGI_FORMAT_UNKNOWN) d.Format = rd.Format;
    ID3D11Texture2D* scratch = nullptr; ID3D11RenderTargetView* scratchRTV = nullptr;
    if (FAILED(device->CreateTexture2D(&d, nullptr, &scratch)) || FAILED(device->CreateRenderTargetView(scratch, nullptr, &scratchRTV))) {
        SafeRelease(scratchRTV); SafeRelease(scratch);
        LOG_WARN("Diagnostic pictures: the texture for the debug views could not be made, they are left out");
        return;
    }
    const int shown = rtSettings.debugView;
    for (const int view : RT_CAPTURE_VIEWS) {
        rtSettings.debugView = view;
        UploadRtParams();
        context->OMSetRenderTargets(1, &scratchRTV, nullptr);
        context->Draw(3, 0);
        RtCaptureAddShot(std::format("view{}", view).c_str(), scratch);
    }
    rtSettings.debugView = shown;
    UploadRtParams();
    context->OMSetRenderTargets(1, &target, nullptr);
    SafeRelease(scratchRTV); SafeRelease(scratch);
}

// Right after the composite's draw, still in its bindings: the game's picture, the composite's, and the extra views.
void RtCaptureAfterComposite(IDXGISwapChain* swapChain, ID3D11RenderTargetView* target, bool gBufferReady)
{
    RtCaptureDrop();
    ID3D11Texture2D* frame = nullptr;
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&frame)))) { LOG_WARN("Diagnostic pictures: the screen's picture could not be reached"); return; }
    D3D11_TEXTURE2D_DESC drawn{}; frame->GetDesc(&drawn);
    if (drawn.SampleDesc.Count != 1) {
        SafeRelease(frame);
        LOG_WARN("Diagnostic pictures: the screen's picture is multisampled, it cannot be saved this way");
        return;
    }
    rtCaptureRunning = true;
    const bool game = RtCaptureAddShot("game", blurFrame);
    const bool after = RtCaptureAddShot("after", frame);
    if (!game || !after) LOG_WARN("Diagnostic pictures: copying failed (game {}, composite {})", game, after);
    if (gBufferReady) RtCaptureViews(target, frame);
    SafeRelease(frame);
}

// At the end of the lighting's passes: the last picture, then everything is written (the folder is made if it is not there).
void RtCaptureFinish(IDXGISwapChain* swapChain)
{
    if (!rtCaptureRunning) { RtCaptureDrop(); return; }
    ID3D11Texture2D* frame = nullptr;
    if (SUCCEEDED(swapChain->GetBuffer(0, IID_PPV_ARGS(&frame)))) { RtCaptureAddShot("final", frame); SafeRelease(frame); }
    const auto folder = std::filesystem::path(PathUtils::GetCurrentGameDirectory()) / "T6iris-rt-capture";
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    unsigned number = 1;
    while (number < 99 && std::filesystem::exists(folder / std::format("{:02}-game.bmp", number), error)) ++number;
    unsigned written = 0;
    for (auto& shot : rtCaptureShots) {
        if (RtCaptureWriteBmp(folder / std::format("{:02}-{}.bmp", number, shot.name), shot.staging)) ++written;
        else LOG_WARN("Diagnostic pictures: {} could not be written", shot.name);
    }
    LOG_INFO("Diagnostic pictures {:02}: {} of {} files written to {}", number, written, rtCaptureShots.size(), folder.string());
    LOG_INFO("Diagnostic pictures {:02}: debug view while saving {}, RT {}", number, rtSettings.debugView, rtSettings.enabled ? "on" : "off");
    if (const auto view = Components::Tracking::GetView())
        LOG_INFO("Diagnostic pictures {:02}: camera eye {:.1f} {:.1f} {:.1f}, forward {:.3f} {:.3f} {:.3f}", number,
            view->position.x, view->position.y, view->position.z, view->axis[0].x, view->axis[0].y, view->axis[0].z);
    RtCaptureDrop();
}
