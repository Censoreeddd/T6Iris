// Repeatable camera pan for before / after tests (request "pan"). Included by LightingLab.inl.
//   {"pan":{"from":{"position":[],"direction":[]},"to":{...},"fov":100,"folder":"...","warmup":90,"frames":60,"first":20,"count":8}}
// The free camera stays at "from" for warmup rendered frames, then moves to "to" in even steps, one per frame. Frames
// first .. first+count-1 of the move are copied aside without stalling and written when the pan is over, with the camera
// each one was drawn with (poses.json).
//   {"pan":{"poses":[{"position":[],"direction":[]},...],"fov":100,"folder":"...","hold":90}}
// holds the camera at each pose in turn and writes the settled picture: the reference for the moving frames.
struct RtPan {
    bool active = false, still = false;
    int frame = 0, warmup = 90, frames = 60, first = 20, count = 8, hold = 90;
    float fov = 90.0f;
    std::vector<std::pair<glm::vec3, glm::vec3>> poses;   // position, direction: moving = from and to, still = every pose
    std::filesystem::path folder;
    std::vector<ID3D11Texture2D*> shots;
    nlohmann::json cameras = nlohmann::json::array();
    glm::vec3 drawnPosition{0}, drawnForward{1, 0, 0};
};
RtPan rtPan;
IDXGISwapChain* rtPanSwapChain = nullptr;

void RtPanStart(const nlohmann::json& request)
{
    for (auto* shot : rtPan.shots) SafeRelease(shot);
    rtPan = RtPan{};
    auto vector3 = [](const nlohmann::json& a) { return glm::vec3(a.at(0).get<float>(), a.at(1).get<float>(), a.at(2).get<float>()); };
    auto pose = [&](const nlohmann::json& p) { return std::pair(vector3(p.at("position")), glm::normalize(vector3(p.at("direction")))); };
    rtPan.still = request.contains("poses");
    if (rtPan.still) for (const auto& p : request.at("poses")) rtPan.poses.push_back(pose(p));
    else rtPan.poses = {pose(request.at("from")), pose(request.at("to"))};
    rtPan.fov = std::clamp(request.value("fov", 90.0f), 20.0f, 120.0f);
    rtPan.warmup = std::clamp(request.value("warmup", rtPan.warmup), 1, 2000);
    rtPan.frames = std::clamp(request.value("frames", rtPan.frames), 1, 2000);
    rtPan.first = std::clamp(request.value("first", rtPan.first), 0, 2000);
    rtPan.count = std::clamp(request.value("count", rtPan.count), 1, 12);   // 8 MB each in a 32-bit process
    rtPan.hold = std::clamp(request.value("hold", rtPan.hold), 4, 2000);
    rtPan.folder = request.at("folder").get<std::string>();
    std::filesystem::create_directories(rtPan.folder);
    std::filesystem::remove(rtPan.folder / "poses.json");
    Components::CameraManager::Get().SetActiveCamera(Components::Camera::Mode::Free);
    rtPan.active = !rtPan.poses.empty();
}

// Before the frame is drawn: where the camera goes for this frame.
void RtPanStep()
{
    if (!rtPan.active) return;
    auto& camera = Components::CameraManager::Get().GetActiveCamera();
    glm::vec3 position, forward;
    if (rtPan.still) {
        const auto& p = rtPan.poses[std::min<std::size_t>(rtPan.frame / rtPan.hold, rtPan.poses.size() - 1)];
        position = p.first; forward = p.second;
    } else {
        const float t = std::clamp(static_cast<float>(rtPan.frame - rtPan.warmup) / rtPan.frames, 0.0f, 1.0f);
        position = glm::mix(rtPan.poses[0].first, rtPan.poses[1].first, t);
        forward = glm::normalize(glm::mix(rtPan.poses[0].second, rtPan.poses[1].second, t));
    }
    camera->GetPosition() = position; camera->SetForwardVector(forward); camera->GetFov() = rtPan.fov;
}

bool RtPanCopy()
{
    ID3D11Texture2D* back = nullptr;
    if (!rtPanSwapChain || FAILED(rtPanSwapChain->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
    D3D11_TEXTURE2D_DESC desc{}; back->GetDesc(&desc);
    D3D11_TEXTURE2D_DESC staging = desc; staging.MipLevels = 1; staging.ArraySize = 1; staging.SampleDesc = {1, 0};
    staging.Usage = D3D11_USAGE_STAGING; staging.BindFlags = 0; staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ; staging.MiscFlags = 0;
    ID3D11Texture2D* shot = nullptr;
    const bool ok = desc.SampleDesc.Count == 1 && SUCCEEDED(device->CreateTexture2D(&staging, nullptr, &shot));
    if (ok) {
        context->CopyResource(shot, back);
        rtPan.shots.push_back(shot);
        const auto& p = rtPan.drawnPosition; const auto& f = rtPan.drawnForward;
        rtPan.cameras.push_back({{"position", {p.x, p.y, p.z}}, {"direction", {f.x, f.y, f.z}}});
    }
    back->Release();
    return ok;
}

void RtPanFinish()
{
    for (std::size_t n = 0; n < rtPan.shots.size(); ++n) {
        auto* shot = rtPan.shots[n];
        D3D11_TEXTURE2D_DESC desc{}; shot->GetDesc(&desc);
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(context->Map(shot, 0, D3D11_MAP_READ, 0, &m))) continue;
        const bool redFirst = desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM || desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || desc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS;
        BITMAPFILEHEADER header{}; BITMAPINFOHEADER info{};
        header.bfType = 0x4d42; header.bfOffBits = sizeof(header) + sizeof(info); header.bfSize = header.bfOffBits + desc.Width * desc.Height * 4;
        info.biSize = sizeof(info); info.biWidth = desc.Width; info.biHeight = -static_cast<LONG>(desc.Height); info.biPlanes = 1; info.biBitCount = 32; info.biCompression = BI_RGB;
        std::ofstream out(rtPan.folder / std::format("f{:02}.bmp", n), std::ios::binary);
        out.write(reinterpret_cast<const char*>(&header), sizeof(header)); out.write(reinterpret_cast<const char*>(&info), sizeof(info));
        std::vector<std::uint8_t> row(desc.Width * 4);
        for (UINT y = 0; y < desc.Height; ++y) {
            std::memcpy(row.data(), static_cast<const std::uint8_t*>(m.pData) + y * m.RowPitch, row.size());
            if (redFirst) for (std::size_t x = 0; x < row.size(); x += 4) std::swap(row[x], row[x + 2]);
            out.write(reinterpret_cast<const char*>(row.data()), row.size());
        }
        context->Unmap(shot, 0);
    }
    for (auto*& shot : rtPan.shots) SafeRelease(shot);
    rtPan.shots.clear();
    std::ofstream(rtPan.folder / "poses.json", std::ios::trunc) << rtPan.cameras.dump();
    LOG_INFO("Pan test: {} frames written to {}", rtPan.cameras.size(), rtPan.folder.string());
    rtPan.active = false;
}

// After the frame is drawn.
void RtPanCapture()
{
    if (!rtPan.active) return;
    const int frame = rtPan.frame++;
    if (rtPan.still) {
        if (frame % rtPan.hold == rtPan.hold - 1 && !RtPanCopy()) LOG_ERROR("Pan test: could not copy the frame");
        if (rtPan.frame >= static_cast<int>(rtPan.poses.size()) * rtPan.hold) RtPanFinish();
    } else {
        const int moving = frame - rtPan.warmup;
        if (moving >= rtPan.first && moving < rtPan.first + rtPan.count && !RtPanCopy()) LOG_ERROR("Pan test: could not copy the frame");
        if (moving >= rtPan.first + rtPan.count + 4) RtPanFinish();
    }
}
