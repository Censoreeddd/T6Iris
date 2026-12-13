// Included at the top of RtHelper.inl.
// ---------------------------------------------------------------------------------------------------------------------------
// The map's textures for the external ray tracer (soup-textures.bin), so that what a ray hits has its real picture instead
// of one average colour. Every material's colour map is resampled to 512 x 512 (sRGB bytes) and its normal map to 256 x 256
// in one known layout: red and green hold the tangent-space x and y (strength and green direction already applied), blue 1
// where there is a usable normal map. File: uint32 'RTX1', materials, colour size, colour mips, normal size, normal mips;
// then every material's colour mips, then every material's normal mips, tightly packed. Material order is soup-trimat's.
// ---------------------------------------------------------------------------------------------------------------------------
constexpr char RT_TEXTURE_EXPORT_SHADER[] = R"HLSL(
cbuffer Draw : register(b2) { float4 info; float4 detail; };   // info: x convert, y has a texture, z target size. detail: x strength, y green sign
Texture2D<float4> source : register(t0);
SamplerState wrapSampler : register(s2);
float4 colourPS(float4 position : SV_POSITION) : SV_Target {
    if(info.y<0.5) return float4(0.18,0.18,0.18,1);
    float3 c=source.Sample(wrapSampler,position.xy/info.z).rgb;
    if(info.x>0.5) c=pow(max(c,0),2.2);   // stored gamma without an sRGB view
    return float4(c,1);                   // the sRGB target encodes it
}
float4 normalPS(float4 position : SV_POSITION) : SV_Target {
    if(info.y<0.5) return float4(0.5,0.5,0,1);
    float4 mean=source.SampleLevel(wrapSampler,float2(0.5,0.5),16), s=source.Sample(wrapSampler,position.xy/info.z);
    if(info.x>0.5) { mean.rgb=pow(max(mean.rgb,0),1/2.2); s.rgb=pow(max(s.rgb,0),1/2.2); }   // an sRGB view: back to the stored bytes
    // x sits in alpha (DXT5 swizzle) when alpha averages one half, else in red; y is green (as the G-buffer pass reads them)
    bool inAlpha=abs(mean.a-0.5)<0.25;
    if(abs(mean.g-0.5)>0.25 || (!inAlpha && abs(mean.r-0.5)>0.25)) return float4(0.5,0.5,0,1);
    float2 xy=(float2(inAlpha?s.a:s.r,s.g)*2-1)*detail.x*float2(1,detail.y);
    return float4(saturate(xy*0.5+0.5),1,1);
}
// The shine map for path tracing: reflectance at normal incidence (linear) and gloss, with the G-buffer's default.
float4 specPS(float4 position : SV_POSITION) : SV_Target {
    if(info.y<0.5) return float4(0.04,0.04,0.04,0.35);
    float4 c=source.Sample(wrapSampler,position.xy/info.z);
    if(info.x>0.5) c.rgb=pow(max(c.rgb,0),2.2);
    return c;
}
)HLSL";

bool RtExportHitTextures(const std::filesystem::path& folder)
{
    static ID3D11PixelShader *colourPS = nullptr, *normalPS = nullptr, *specPS = nullptr;
    if (!colourPS) CompileRtPixel(RT_TEXTURE_EXPORT_SHADER, sizeof(RT_TEXTURE_EXPORT_SHADER) - 1, "RtTextureExport", "colourPS", &colourPS);
    if (!normalPS) CompileRtPixel(RT_TEXTURE_EXPORT_SHADER, sizeof(RT_TEXTURE_EXPORT_SHADER) - 1, "RtTextureExport", "normalPS", &normalPS);
    if (!specPS) CompileRtPixel(RT_TEXTURE_EXPORT_SHADER, sizeof(RT_TEXTURE_EXPORT_SHADER) - 1, "RtTextureExport", "specPS", &specPS);
    const std::size_t materials = rtMatSrvs.size();
    if (!colourPS || !normalPS || !specPS || !rtFsVS || !rtDrawBuffer || !rtWrapSampler || !materials || materials > 2048) return false;
    const auto started = GetTickCount64();
    const auto partial = folder / "soup-textures.part", complete = folder / "soup-textures.bin";
    std::ofstream file(partial, std::ios::binary);
    if (!file) return false;
    constexpr UINT COLOUR = 512, COLOUR_MIPS = 10, NORMAL = 256, NORMAL_MIPS = 9;
    const std::uint32_t header[6] = {0x31585452u, static_cast<std::uint32_t>(materials), COLOUR, COLOUR_MIPS, NORMAL, NORMAL_MIPS};
    file.write(reinterpret_cast<const char*>(header), sizeof(header));
    const auto shineFile = folder / "soup-spec.bin"; std::ofstream shine(shineFile, std::ios::binary);   // path tracing: the shine maps, same order

    ContextState state; state.Save();
    ID3D11Buffer* oldCb = nullptr; ID3D11SamplerState* oldSampler = nullptr;
    context->PSGetConstantBuffers(2, 1, &oldCb); context->PSGetSamplers(2, 1, &oldSampler);
    bool ok = true;
    for (int pass = 0; pass < 3 && ok; ++pass) {   // colour, normal, shine
        const UINT size = pass ? NORMAL : COLOUR, mips = pass ? NORMAL_MIPS : COLOUR_MIPS;
        D3D11_TEXTURE2D_DESC td{}; td.Width = td.Height = size; td.MipLevels = mips; td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Format = pass ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;   // shine stays linear
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE; td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        D3D11_TEXTURE2D_DESC sd = td; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.MiscFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D *target = nullptr, *staging = nullptr; ID3D11RenderTargetView* targetView = nullptr; ID3D11ShaderResourceView* targetRead = nullptr;
        ok = SUCCEEDED(device->CreateTexture2D(&td, nullptr, &target)) && SUCCEEDED(device->CreateTexture2D(&sd, nullptr, &staging))
            && SUCCEEDED(device->CreateRenderTargetView(target, nullptr, &targetView)) && SUCCEEDED(device->CreateShaderResourceView(target, nullptr, &targetRead));
        for (std::size_t i = 0; i < materials && ok; ++i) {
            const auto& maps = pass == 1 ? rtMatNormalSrvs : (pass == 2 ? rtMatSpecSrvs : rtMatSrvs);
            auto* source = static_cast<ID3D11ShaderResourceView*>(i < maps.size() ? maps[i] : nullptr);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (FAILED(context->Map(rtDrawBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { ok = false; break; }
            // colour: a view without sRGB holds gamma bytes; normals: an sRGB view has to be undone
            const bool srgb = source && RtSrvIsSrgb(source);
            const float detail = rtSettings.normalStrength * RtDetailScale(i < rtMatNames.size() ? rtMatNames[i] : std::string());
            const glm::vec4 info[2] = {glm::vec4((pass == 1 ? srgb : (source && !srgb)) ? 1.0f : 0.0f, source ? 1.0f : 0.0f, static_cast<float>(size), 0),
                                       glm::vec4(detail, rtSettings.normalFlip ? -1.0f : 1.0f, 0, 0)};
            std::memcpy(m.pData, info, sizeof(info)); context->Unmap(rtDrawBuffer, 0);
            context->OMSetRenderTargets(1, &targetView, nullptr);
            context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff); context->OMSetDepthStencilState(rtGbDepthState, 0); context->RSSetState(rtGbRaster);
            D3D11_VIEWPORT vp{0, 0, static_cast<float>(size), static_cast<float>(size), 0, 1}; context->RSSetViewports(1, &vp);
            context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(rtFsVS, nullptr, 0); context->GSSetShader(nullptr, nullptr, 0); context->HSSetShader(nullptr, nullptr, 0); context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(pass == 1 ? normalPS : (pass == 2 ? specPS : colourPS), nullptr, 0);
            context->PSSetConstantBuffers(2, 1, &rtDrawBuffer); context->PSSetSamplers(2, 1, &rtWrapSampler);
            context->PSSetShaderResources(0, 1, &source);
            context->Draw(3, 0);
            context->OMSetRenderTargets(0, nullptr, nullptr);
            context->GenerateMips(targetRead);
            context->CopyResource(staging, target);
            for (UINT mip = 0; mip < mips && ok; ++mip) {
                D3D11_MAPPED_SUBRESOURCE r{};
                if (FAILED(context->Map(staging, mip, D3D11_MAP_READ, 0, &r))) { ok = false; break; }
                const UINT wide = std::max(size >> mip, 1u);
                for (UINT y = 0; y < wide; ++y) (pass == 2 ? shine : file).write(static_cast<const char*>(r.pData) + static_cast<std::size_t>(r.RowPitch) * y, static_cast<std::streamsize>(wide) * 4);
                context->Unmap(staging, mip);
            }
        }
        ID3D11ShaderResourceView* none = nullptr; context->PSSetShaderResources(0, 1, &none);
        SafeRelease(targetRead); SafeRelease(targetView); SafeRelease(staging); SafeRelease(target);
    }
    context->PSSetConstantBuffers(2, 1, &oldCb); context->PSSetSamplers(2, 1, &oldSampler);
    SafeRelease(oldCb); SafeRelease(oldSampler);
    state.Restore();
    {   // the name rules per material (reflectance floor, cap, roughness bias, wetness)
        std::ofstream rules(folder / "soup-matrules.bin", std::ios::binary);
        for (std::size_t i = 0; i < materials; ++i) { const glm::vec4 r = RtMaterialRule(i < rtMatNames.size() ? rtMatNames[i] : std::string()); rules.write(reinterpret_cast<const char*>(&r), 16); }
        ok = ok && rules.good() && shine.good();
    }
    shine.close();
    ok = ok && file.good();
    file.close();
    std::error_code ec;
    if (ok) std::filesystem::rename(partial, complete, ec); else std::filesystem::remove(partial, ec);
    if (!ok || ec) { LOG_ERROR("RT soup: texture export failed"); return false; }
    LOG_INFO("RT soup: wrote textures of {} materials in {} ms", materials, GetTickCount64() - started);
    return true;
}
