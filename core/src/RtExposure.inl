constexpr UINT rtMeterWidth = 48, rtMeterHeight = 27;
ID3D11Texture2D *rtMeterTexture = nullptr, *rtMeterStaging = nullptr;
ID3D11RenderTargetView* rtMeterRTV = nullptr;
ID3D11PixelShader* rtMeterPS = nullptr;
ULONGLONG rtMeterCaptureAt = 0, rtMeterReadAt = 0;
bool rtMeterPending = false, rtMeterDiscard = false;

constexpr char RT_METER_SHADER[] = R"(
Texture2D<float4> albedo : register(t0);
Texture2D<float4> irradiance : register(t1);
Texture2D<float4> props : register(t2);

float meterPS(float4 position : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    uint w, h;
    albedo.GetDimensions(w,h);
    int3 pixel = int3(min(uint2(saturate(uv)*float2(w,h)),uint2(w-1,h-1)),0);
    float4 a = albedo.Load(pixel), light = irradiance.Load(pixel);
    if (a.a < 0.9 || a.a > 1.01 || light.a < 0.5 || props.Load(pixel).w < 0.75) return -100;
    return log2(max(dot(max(a.rgb*light.rgb,0),float3(.2126,.7152,.0722)),0.000244140625));
}
)";

void ReleaseRtExposure()
{
    SafeRelease(rtMeterRTV);
    SafeRelease(rtMeterTexture);
    SafeRelease(rtMeterStaging);
    SafeRelease(rtMeterPS);
    rtMeterPending = rtMeterDiscard = false;
    rtMeterCaptureAt = rtMeterReadAt = 0;
}

bool MakeRtExposure()
{
    if (rtMeterStaging) return true;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = rtMeterWidth;
    desc.Height = rtMeterHeight;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R32_FLOAT;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (!CompileRtPixel(RT_METER_SHADER, sizeof(RT_METER_SHADER) - 1, "RtExposure", "meterPS", &rtMeterPS)
        || FAILED(device->CreateTexture2D(&desc, nullptr, &rtMeterTexture))
        || FAILED(device->CreateRenderTargetView(rtMeterTexture, nullptr, &rtMeterRTV))) {
        ReleaseRtExposure();
        return false;
    }
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &rtMeterStaging))) return true;
    ReleaseRtExposure();
    return false;
}

void ReadRtExposure(const D3D11_MAPPED_SUBRESOURCE& mapped, ULONGLONG now)
{
    constexpr int binCount = 48;
    constexpr float minLog = -12.f, binWidth = 20.f / binCount;
    std::array<float, binCount> bins{};
    float total = 0;
    for (UINT y = 0; y < rtMeterHeight; ++y) {
        const auto* row = reinterpret_cast<const float*>(static_cast<const char*>(mapped.pData) + y * mapped.RowPitch);
        const float dy = (y + 0.5f) / rtMeterHeight - 0.5f;
        for (UINT x = 0; x < rtMeterWidth; ++x) {
            const float value = row[x];
            if (!std::isfinite(value) || value < minLog) continue;
            const float dx = (x + 0.5f) / rtMeterWidth - 0.5f;
            const float weight = 1 - 1.5f * (dx * dx + dy * dy);
            const int bin = static_cast<int>(std::clamp((value - minLog) / binWidth, 0.f, binCount - 1.f));
            bins[bin] += weight;
            total += weight;
        }
    }
    if (total < 48) return;
    float cumulative = 0, sum = 0;
    const float low = total * 0.24f, high = total * 0.90f;
    for (int i = 0; i < binCount; ++i) {
        const float used = std::max(0.f, std::min(high, cumulative + bins[i]) - std::max(low, cumulative));
        sum += used * (minLog + (i + 0.5f) * binWidth);
        cumulative += bins[i];
    }

    const float target = std::clamp(std::log2(0.14f) - sum / (high - low), -2.f, 2.75f);
    const float seconds = rtMeterReadAt ? std::min((now - rtMeterReadAt) * 0.001f, 0.25f) : 0.1f;
    rtMeterReadAt = now;
    const float rate = target > rtAdaptedEV ? 1.8f : 4.f;
    rtAdaptedEV += (target - rtAdaptedEV) * (1.f - std::exp(-rate * seconds));
}

void UpdateRtExposure(ID3D11ShaderResourceView* irradiance, const D3D11_VIEWPORT& fullViewport)
{
    if (!rtSettings.adaptiveExposure || rtSettings.exposureLock || rtSettings.debugView != 8) {
        rtMeterDiscard = rtMeterPending;
        rtMeterReadAt = 0;
        return;
    }
    if (!rtGbPropsSRV || !MakeRtExposure()) return;

    const ULONGLONG now = GetTickCount64();
    if (rtMeterPending) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT result = context->Map(rtMeterStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (result == DXGI_ERROR_WAS_STILL_DRAWING) return;
        if (SUCCEEDED(result)) {
            if (!rtMeterDiscard) ReadRtExposure(mapped, now);
            context->Unmap(rtMeterStaging, 0);
        }
        rtMeterPending = rtMeterDiscard = false;
    }
    if (now - rtMeterCaptureAt < 100) return;
    rtMeterCaptureAt = now;
    const D3D11_VIEWPORT viewport{0, 0, rtMeterWidth, rtMeterHeight, 0, 1};
    context->OMSetRenderTargets(0, nullptr, nullptr);
    context->RSSetViewports(1, &viewport);
    ID3D11ShaderResourceView* views[] = {rtGbAlbedoSRV, irradiance, rtGbPropsSRV};
    context->PSSetShaderResources(0, 3, views);
    context->OMSetRenderTargets(1, &rtMeterRTV, nullptr);
    context->PSSetShader(rtMeterPS, nullptr, 0);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* none[3]{};
    context->PSSetShaderResources(0, 3, none);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    context->RSSetViewports(1, &fullViewport);
    context->CopyResource(rtMeterStaging, rtMeterTexture);
    rtMeterPending = true;
}
