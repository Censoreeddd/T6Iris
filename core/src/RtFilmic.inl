// The LUT is baked from Blender's OCIO Filmic view for a Linear Rec.709 input
// and an sRGB output. The log shaper spans scene-linear [0, 64] on each channel.
constexpr UINT rtFilmicSize = 65;
ID3D11ShaderResourceView* rtFilmicView = nullptr;
bool rtFilmicTried = false;

void LoadRtFilmic()
{
    if (rtFilmicTried) return;
    rtFilmicTried = true;
    constexpr UINT rowBytes = rtFilmicSize * 8;
    std::vector<char> pixels(rtFilmicSize * rtFilmicSize * rowBytes);
    const auto path = PathUtils::GetModPath() / "filmic-blender.rgba16";
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file || file.tellg() != static_cast<std::streamoff>(pixels.size())) {
        LOG_WARN("Blender Filmic LUT unavailable: {}", path.string());
        return;
    }
    file.seekg(0);
    if (!file.read(pixels.data(), static_cast<std::streamsize>(pixels.size()))) return;

    D3D11_TEXTURE3D_DESC desc{};
    desc.Width = desc.Height = desc.Depth = rtFilmicSize;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA init{pixels.data(), rowBytes, rowBytes * rtFilmicSize};
    ID3D11Texture3D* texture = nullptr;
    if (SUCCEEDED(device->CreateTexture3D(&desc, &init, &texture))) {
        if (SUCCEEDED(device->CreateShaderResourceView(texture, nullptr, &rtFilmicView)))
            LOG_INFO("Blender Filmic: loaded the {}³ sRGB view transform", rtFilmicSize);
        texture->Release();
    }
}

struct RtFilmicBinding {
    ID3D11ShaderResourceView* previous = nullptr;
    RtFilmicBinding(bool enabled) {
        if (enabled) LoadRtFilmic();
        auto* view = enabled ? rtFilmicView : nullptr;
        context->PSGetShaderResources(41, 1, &previous);
        context->PSSetShaderResources(41, 1, &view);
    }
    ~RtFilmicBinding() {
        context->PSSetShaderResources(41, 1, &previous);
        SafeRelease(previous);
    }
};