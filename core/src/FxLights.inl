// Included in LightingLab.inl after RtScene.inl.
// ---------------------------------------------------------------------------------------------------------------------------
// Explosions, muzzle flashes, fire and sparks as real lights. Two sources, joined every frame into one list of up to 16:
//   1. the lights the game's own effects add to its scene (position, colour, range): they exist on screen or off it;
//   2. the bright parts of the effect picture (EffectLayer.inl): the additive light, and strongly coloured bright bodies
//      (flames). Two small passes gather them in 48 x 27 cells and turn the strongest into up to eight patches, which are
//      read back at once. A patch that leaves the view stays for a moment of film time, fading.
// The list goes to the ray tracer (shadows, reflections; RtHelper.inl) and to the final pass (surfaces, players, smoke,
// fog) in the same frame, so a one-frame flash is never late.
// ---------------------------------------------------------------------------------------------------------------------------
constexpr char FX_LIGHT_SHADER[] = R"HLSL(
cbuffer Lab : register(b0) { float4 eye; float4 forwardAxis; float4 leftAxis; float4 upAxis; float4 fog; float4 options; };
cbuffer FxLight : register(b5) { float4 setup; };   // x brightness threshold, y strength
Texture2D<float4> glow : register(t25);             // the effects' additive light
Texture2DMS<float> effectDepth : register(t26);
Texture2D<float4> cellPlace : register(t27);        // sum of position x weight, sum of weight
Texture2D<float4> cellLight : register(t28);        // sum of linear colour x weight, sum of lit area (game units squared)
Texture2D<float4> bodies : register(t29);           // everything the effects add (drawn over black)
Texture2DMS<float> additiveDepth : register(t31);
Texture2D<float4> overWhite : register(t30);        // the same drawn over white: with it, how much the effects cover
struct Cell { float4 place : SV_Target0; float4 light : SV_Target1; };
Cell cellsPS(float4 position : SV_POSITION) {
    Cell o; o.place=0; o.light=0;
    uint W,H; bodies.GetDimensions(W,H);
    float2 size=float2(W,H)/float2(48,27);
    [loop] for(uint y=0;y<8;y++) {
        [loop] for(uint x=0;x<8;x++) {
            float2 at=(floor(position.xy)+(float2(x,y)+0.5)/8)*size;
            float3 body=max(bodies.Load(int3(at,0)).rgb,0), through=saturate(overWhite.Load(int3(at,0)).rgb-body);
            float cover=1-min(through.r,min(through.g,through.b));
            float3 added=max(glow.Load(int3(at,0)).rgb,0);
            float3 seen=saturate(max(body-added,0)/max(cover,0.02));
            // bright and warm: fire (white or grey smoke is no light)
            float flame=smoothstep(0.55,0.85,seen.r)*smoothstep(0.15,0.4,(seen.r-seen.b)/max(seen.r,0.01))*step(seen.b,seen.g+0.05)*smoothstep(0.08,0.4,cover);
            float spark=saturate((max(added.r,max(added.g,added.b))-setup.x)/max(1-setup.x,0.05));
            float e=max(spark,flame);
            if(e<=0.02) continue;
            float3 c=max(pow(max(added,0),2.2)*(spark>0 ? 1 : 0),pow(seen,2.2)*cover*flame);   // linear light given off
            uint dw,dh,ds;
            if(spark>=flame) additiveDepth.GetDimensions(dw,dh,ds);
            else effectDepth.GetDimensions(dw,dh,ds);
            if(ds==0) continue;
            float mode=options.y; if(mode>=3) mode-=3;
            float z=20001;
            [loop] for(uint sampleIndex=0;sampleIndex<ds;sampleIndex++) {
                float raw=spark>=flame ? additiveDepth.Load(int2(at),sampleIndex) : effectDepth.Load(int2(at),sampleIndex);
                float candidate=mode<0.5 ? raw : options.z/max(mode<1.5 ? 1-raw : raw,1e-6);
                if(candidate>=8) z=min(z,candidate);
            }
            if(z<8 || z>20000) continue;
            float2 uv=at/float2(W,H);
            float3 ray=forwardAxis.xyz-leftAxis.xyz*((uv.x*2-1)*forwardAxis.w)+upAxis.xyz*((1-uv.y*2)*leftAxis.w);
            float pixel=z*2*forwardAxis.w/W;
            o.place+=float4((eye.xyz+ray*z)*e,e);
            o.light+=float4(c*e,e*size.x*size.y/64*pixel*pixel);
        }
    }
    return o;
}
float4 smokeDepthGuidePS(float4 position : SV_POSITION, float2 uv : TEXCOORD0) : SV_Target {
    uint w,h,n;
    effectDepth.GetDimensions(w,h,n);
    int2 center=int2(uv*float2(w,h));
    float mode=options.y>=3 ? options.y-3 : options.y;
    float depthSum=0, opacitySum=0, smokeDepthSum=0, smokeSum=0;
    [loop] for(int y=-6;y<=6;y+=4) [loop] for(int x=-6;x<=6;x+=4) {
        int2 q=clamp(center+int2(x,y),0,int2(w,h)-1);
        float3 own=max(bodies.Load(int3(q,0)).rgb,0);
        float3 coverage=1-saturate(overWhite.Load(int3(q,0)).rgb-own);
        float opacity=max(coverage.r,max(coverage.g,coverage.b));
        if(opacity<=0) continue;
        float depth=0, valid=0;
        [loop] for(uint i=0;i<n;i++){
            float raw=effectDepth.Load(q,i);
            float z=mode<0.5 ? raw : options.z/max(mode<1.5 ? 1-raw : raw,1e-6);
            if(z>2 && z<20000){depth+=z;valid+=1;}
        }
        if(valid>0){
            depthSum+=(depth/valid)*opacity;opacitySum+=opacity;
            // for the smoke that blocks light (zw): not flames, which are light sources themselves (same test as cellsPS)
            float3 seen=saturate(own/max(opacity,0.02));
            float flame=smoothstep(0.55,0.85,seen.r)*smoothstep(0.15,0.4,(seen.r-seen.b)/max(seen.r,0.01))*step(seen.b,seen.g+0.05);
            float smoke=opacity*(1-flame);
            smokeDepthSum+=(depth/valid)*smoke; smokeSum+=smoke;
        }
    }
    return float4(depthSum/16, opacitySum/16, smokeDepthSum/16, smokeSum/16);
}
float4 inspectPS(float4 position : SV_POSITION) : SV_Target {
    uint w,h; bodies.GetDimensions(w,h);
    int2 pixel=int2(position.xy);
    uint2 pane=(uint2)pixel*2/uint2(w,h);
    int2 q=(pixel*2)%int2(w,h);
    float3 own=max(bodies.Load(int3(q,0)).rgb,0);
    float3 cover=1-saturate(overWhite.Load(int3(q,0)).rgb-own);
    float amount=max(cover.r,max(cover.g,cover.b));
    if(pane.y==0) {
        if(pane.x==0) return float4(pow(saturate(own),0.5),1);
        return float4(amount.xxx,1);
    }
    uint dw,dh,n;
    if(pane.x==0) effectDepth.GetDimensions(dw,dh,n);
    else additiveDepth.GetDimensions(dw,dh,n);
    float mode=options.y>=3 ? options.y-3 : options.y;
    float closest=20001, count=0;
    [loop] for(uint i=0;i<n;i++) {
        float raw=pane.x==0 ? effectDepth.Load(q,i) : additiveDepth.Load(q,i);
        float z=mode<0.5 ? raw : options.z/max(mode<1.5 ? 1-raw : raw,1e-6);
        if(z>2 && z<20000) { closest=min(closest,z); count+=1; }
    }
    if(count==0) return float4(0,0,0,1);
    float response=pane.x==0 ? amount : max(glow.Load(int3(q,0)).r,max(glow.Load(int3(q,0)).g,glow.Load(int3(q,0)).b));
    float t=1-saturate(log2(1+closest)/14);
    float3 normal=float3(0.13+t,0.3+t*0.65,0.45+t*0.45);
    return float4(lerp(float3(1,0.15,0.05),normal,saturate(response*64))*max(0.25,count/max(n,1)),1);
}
float4 pickPS(float4 position : SV_POSITION) : SV_Target {
    uint k=(uint)position.x, row=(uint)position.y;
    float3 taken[8]; [unroll] for(uint u=0;u<8;u++) taken[u]=float3(1e9,1e9,1e9);
    float3 centre=0; float found=0;
    [loop] for(uint j=0;j<=k;j++) {
        float best=0.05; float3 bestAt=0;
        [loop] for(uint c=0;c<48*27;c++) {
            float4 p=cellPlace.Load(int3(c%48,c/48,0));
            if(p.w<=best) continue;
            float3 at=p.xyz/p.w; bool used=false;
            [loop] for(uint m=0;m<j;m++) if(distance(at,taken[m])<128) used=true;
            if(!used) { best=p.w; bestAt=at; }
        }
        if(best<=0.05) return float4(0,0,0,0);
        taken[j]=bestAt; centre=bestAt; found=best;
    }
    float4 place=0, light=0;
    [loop] for(uint c=0;c<48*27;c++) {
        float4 p=cellPlace.Load(int3(c%48,c/48,0));
        if(p.w<=0) continue;
        float3 at=p.xyz/p.w;
        if(distance(at,centre)>=128) continue;
        bool used=false; [loop] for(uint m=0;m<k;m++) if(distance(at,taken[m])<128) used=true;
        if(used) continue;
        place+=p; light+=cellLight.Load(int3(c%48,c/48,0));
    }
    if(place.w<=0) return float4(0,0,0,0);
    return row==0 ? float4(place.xyz/place.w,max(light.w,1)) : float4(light.rgb/place.w*setup.y,0);
}
)HLSL";

unsigned rtFxGameLamps = 0, rtFxPictureLamps = 0;
ID3D11PixelShader *fxCellsPS = nullptr, *fxPickPS = nullptr; bool fxLightTried = false;
ID3D11Texture2D* fxLightTex[3]{}; ID3D11RenderTargetView* fxLightRTV[3]{}; ID3D11ShaderResourceView* fxLightSRV[3]{};
ID3D11Texture2D *fxLightRead = nullptr, *fxListTex = nullptr; ID3D11ShaderResourceView* fxListSRV = nullptr;
ID3D11Buffer* fxLightCb = nullptr;

bool MakeFxLights()
{
    if (!std::exchange(fxLightTried, true)) {
        CompileRtPixel(FX_LIGHT_SHADER, sizeof(FX_LIGHT_SHADER) - 1, "FxLights", "cellsPS", &fxCellsPS);
        CompileRtPixel(FX_LIGHT_SHADER, sizeof(FX_LIGHT_SHADER) - 1, "FxLights", "pickPS", &fxPickPS);
        D3D11_TEXTURE2D_DESC td{}; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1; td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        for (int i = 0; i < 3; ++i) {
            td.Width = i < 2 ? 48 : 8; td.Height = i < 2 ? 27 : 2;
            if (FAILED(device->CreateTexture2D(&td, nullptr, &fxLightTex[i])) || FAILED(device->CreateRenderTargetView(fxLightTex[i], nullptr, &fxLightRTV[i]))
                || FAILED(device->CreateShaderResourceView(fxLightTex[i], nullptr, &fxLightSRV[i]))) { SafeRelease(fxLightSRV[2]); LOG_ERROR("Effect lights: targets failed"); break; }
        }
        D3D11_TEXTURE2D_DESC read = td; read.Width = 8; read.Height = 2; read.Usage = D3D11_USAGE_STAGING; read.BindFlags = 0; read.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        device->CreateTexture2D(&read, nullptr, &fxLightRead);
        D3D11_TEXTURE2D_DESC list = td; list.Width = FX_MAX_LIGHTS; list.Height = 3; list.Usage = D3D11_USAGE_DYNAMIC; list.BindFlags = D3D11_BIND_SHADER_RESOURCE; list.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (SUCCEEDED(device->CreateTexture2D(&list, nullptr, &fxListTex))) device->CreateShaderResourceView(fxListTex, nullptr, &fxListSRV);
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 16; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        device->CreateBuffer(&bd, nullptr, &fxLightCb);
    }
    return fxCellsPS && fxPickPS && fxLightSRV[2] && fxLightRead && fxListSRV && fxLightCb;
}

// The bright patches of the effect picture, as lamps. Saves and restores the pipeline state it uses.
void ReadFxPictureLamps(ID3D11ShaderResourceView* black, ID3D11ShaderResourceView* white, ID3D11ShaderResourceView* glow, ID3D11ShaderResourceView* depthMs,
                        ID3D11ShaderResourceView* glowDepth,
                        ID3D11Buffer* camera, float threshold, float strength, std::vector<FxLamp>& out)
{
    if (!black || !white || !glow || (!depthMs && !glowDepth)) return;
    ID3D11ShaderResourceView* oldViews[7]{}; context->PSGetShaderResources(25, 7, oldViews);
    ID3D11Buffer* oldCb = nullptr; context->PSGetConstantBuffers(5, 1, &oldCb);
    ContextState state; state.Save();
    const float setup[4]{threshold, strength, 0, 0}; context->UpdateSubresource(fxLightCb, 0, nullptr, setup, 0, 0);
    context->PSSetConstantBuffers(0, 1, &camera); context->PSSetConstantBuffers(5, 1, &fxLightCb);
    context->RSSetState(blurRasterizer); context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff); context->OMSetDepthStencilState(blurDepthState, 0);
    context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(labVS, nullptr, 0); context->GSSetShader(nullptr, nullptr, 0); context->HSSetShader(nullptr, nullptr, 0); context->DSSetShader(nullptr, nullptr, 0);
    ID3D11ShaderResourceView* none[7]{};
    context->PSSetShaderResources(25, 7, none);
    D3D11_VIEWPORT cells{0, 0, 48, 27, 0, 1}; context->RSSetViewports(1, &cells);
    context->OMSetRenderTargets(2, fxLightRTV, nullptr);
    ID3D11ShaderResourceView* in[2] = {glow, depthMs}; context->PSSetShaderResources(25, 2, in); ID3D11ShaderResourceView* levels[2] = {black, white}; context->PSSetShaderResources(29, 2, levels);
    context->PSSetShaderResources(31, 1, &glowDepth);
    context->PSSetShader(fxCellsPS, nullptr, 0); context->Draw(3, 0);
    context->OMSetRenderTargets(1, &fxLightRTV[2], nullptr);
    ID3D11ShaderResourceView* gathered[2] = {fxLightSRV[0], fxLightSRV[1]}; context->PSSetShaderResources(27, 2, gathered);
    D3D11_VIEWPORT eight{0, 0, 8, 2, 0, 1}; context->RSSetViewports(1, &eight);
    context->PSSetShader(fxPickPS, nullptr, 0); context->Draw(3, 0);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    context->PSSetShaderResources(25, 7, oldViews); context->PSSetConstantBuffers(5, 1, &oldCb);
    for (auto*& view : oldViews) SafeRelease(view);
    SafeRelease(oldCb);
    state.Restore();
    context->CopyResource(fxLightRead, fxLightTex[2]);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context->Map(fxLightRead, 0, D3D11_MAP_READ, 0, &m))) return;   // waits for the GPU: the lamps belong to this very frame
    const auto* place = static_cast<const float*>(m.pData);
    const auto* light = reinterpret_cast<const float*>(static_cast<const char*>(m.pData) + m.RowPitch);
    for (int i = 0; i < 8; ++i) {
        FxLamp lamp{{place[i * 4], place[i * 4 + 1], place[i * 4 + 2]}, place[i * 4 + 3], {light[i * 4], light[i * 4 + 1], light[i * 4 + 2]}, 0.0f};
        if (lamp.area > 0 && std::max({lamp.colour.r, lamp.colour.g, lamp.colour.b}) > 0.001f) out.push_back(lamp);
    }
    context->Unmap(fxLightRead, 0);
}

// This frame's list (rtFxLamps) and the 16 x 3 texture the final pass reads: row 0 position + area, row 1 colour + range,
// row 2 share in the fog + the area it has there (0: no light in this column). Null when it cannot be made.
ID3D11ShaderResourceView* RunFxLights(ID3D11ShaderResourceView* black, ID3D11ShaderResourceView* white, ID3D11ShaderResourceView* glow, ID3D11ShaderResourceView* depthMs,
                                      ID3D11Buffer* camera, const LabConstants& c, float threshold, float strength, float softness, float fogShare)
{
    rtFxLamps.clear(); rtFxGameLamps = rtFxPictureLamps = 0;
    if (!MakeFxLights()) return nullptr;
    // These are transient effect events, independent of the map's static lights.
    // The covered flash may be invisible to the effect-picture detector.
    {
        auto added = GetEffectLights();
        const glm::vec3 eye(c.eye);
        auto weight = [&](const EffectLight& l) { return std::max({l.color.r, l.color.g, l.color.b}) * l.radius * l.radius / (glm::dot(l.position - eye, l.position - eye) + l.radius * l.radius); };
        std::sort(added.begin(), added.end(), [&](const auto& a, const auto& b) { return weight(a) > weight(b); });
        for (const auto& l : added) {
            if (rtFxLamps.size() >= 8) break;
            // lifted a little: a blast's light stands on the ground, where it would only graze the floor and shadow itself
            rtFxLamps.push_back({l.position + glm::vec3(0.0f, 0.0f, std::min(40.0f, l.radius * 0.1f)), 0.0f, l.color * (strength / 25.0f) * (2.1f - 0.8f * softness), l.radius});
        }
        rtFxGameLamps = static_cast<unsigned>(rtFxLamps.size());
    }
    std::vector<FxLamp> seen;
    ReadFxPictureLamps(black, white, glow, depthMs, fxLayer.depthView[fxLegacyDepth ? 0 : 1], camera, threshold, strength, seen);
    // patches that have left the view live on for a moment of the film
    struct Held { FxLamp lamp; std::uint32_t tick; };
    static std::vector<Held> held;
    const auto tick = static_cast<std::uint32_t>(Components::Playback::GetTimelineTick());
    auto onScreen = [&](glm::vec3 p) {
        const glm::vec3 v = p - glm::vec3(c.eye);
        const float z = glm::dot(v, glm::vec3(c.forward));
        if (z <= 8) return false;
        return std::fabs(glm::dot(v, glm::vec3(c.left)) / (z * c.forward.w)) < 0.98f && std::fabs(glm::dot(v, glm::vec3(c.up)) / (z * c.left.w)) < 0.98f;
    };
    std::vector<Held> next;
    for (const auto& lamp : seen) next.push_back({lamp, tick});
    for (const auto& old : held) {
        const std::uint32_t age = tick - old.tick;   // a seek backwards wraps to a huge age
        if (age >= 600 || onScreen(old.lamp.at) || next.size() >= 8) continue;
        if (std::any_of(seen.begin(), seen.end(), [&](const FxLamp& l) { return glm::distance(l.at, old.lamp.at) < 96.0f; })) continue;
        next.push_back(old);
    }
    held = next;
    for (const auto& h : held) {
        if (rtFxLamps.size() >= FX_MAX_LIGHTS) break;
        // where a game effect light stands, it already is that light
        if (std::any_of(rtFxLamps.begin(), rtFxLamps.begin() + rtFxGameLamps, [&](const FxLamp& l) { return glm::distance(l.at, h.lamp.at) < std::max(96.0f, l.range * 0.35f); })) continue;
        FxLamp lamp = h.lamp; lamp.colour *= 1.0f - static_cast<float>(tick - h.tick) / 600.0f;
        // Soft light: the patch's energy spread over a wider source, so far surfaces get the same and near ones no hot
        // blot, shadows have soft edges; a ceiling on how bright it gets right at the source.
        const float real = std::max(lamp.area, 220.0f), spread = std::max(real, 220.0f + 3600.0f * softness);
        lamp.colour *= (real / spread) * (1.0f - 0.35f * softness); lamp.area = spread;
        const float peak = std::max({lamp.colour.r, lamp.colour.g, lamp.colour.b}), ceiling = 3.0f - 2.2f * softness;
        if (peak > ceiling) {   // wider rather than weaker: the same light far away
            const float wider = std::min(peak / ceiling, std::max(20000.0f / lamp.area, 1.0f));
            lamp.area *= wider; lamp.colour *= ceiling / peak;
        }
        rtFxLamps.push_back(lamp); ++rtFxPictureLamps;
    }
    static unsigned report = 0;
    if ((report++ % 600) == 0) LOG_INFO("Effect lights: {} from the game's effects, {} from the effect picture", rtFxGameLamps, rtFxPictureLamps);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context->Map(fxListTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return nullptr;
    for (int row = 0; row < 3; ++row) std::memset(static_cast<char*>(m.pData) + row * m.RowPitch, 0, FX_MAX_LIGHTS * 16);
    for (std::size_t i = 0; i < rtFxLamps.size(); ++i) {
        const auto& l = rtFxLamps[i];
        const float first[4]{l.at.x, l.at.y, l.at.z, l.area}, second[4]{l.colour.r, l.colour.g, l.colour.b, l.range};
        const float third[4]{fogShare, l.range > 0 ? std::max(l.range * l.range * 0.07f, 220.0f) : std::max(l.area, 220.0f), 0, 0};
        std::memcpy(static_cast<char*>(m.pData) + i * 16, first, 16);
        std::memcpy(static_cast<char*>(m.pData) + m.RowPitch + i * 16, second, 16);
        std::memcpy(static_cast<char*>(m.pData) + 2 * m.RowPitch + i * 16, third, 16);
    }
    context->Unmap(fxListTex, 0);
    return fxListSRV;
}

ID3D11ShaderResourceView* DrawSmokeDepthGuide(ID3D11ShaderResourceView* const (&fx)[3], ID3D11Buffer* camera)
{
    if (!fx[0] || !fx[1] || !fx[2]) return nullptr;
    auto& guide = fxSmokeGuide;
    if (!guide.shader && !CompileRtPixel(FX_LIGHT_SHADER, sizeof(FX_LIGHT_SHADER) - 1,
                                        "FxSmokeDepth", "smokeDepthGuidePS", guide.shader.GetAddressOf()))
        return nullptr;
    const UINT width = (fxLayer.width + 15) / 16, height = (fxLayer.height + 15) / 16;
    if (!guide.view || guide.width != width || guide.height != height) {
        if (!MakeRtTarget(width, height, guide.texture.ReleaseAndGetAddressOf(), guide.target.ReleaseAndGetAddressOf(),
                          guide.view.ReleaseAndGetAddressOf()))
            return nullptr;
        guide.width = width;
        guide.height = height;
    }
    ContextState state;
    state.Save();
    ID3D11ShaderResourceView* saved[5]{};
    context->PSGetShaderResources(26, 5, saved);
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    context->RSSetState(blurRasterizer);
    context->RSSetViewports(1, &viewport);
    context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff);
    context->OMSetDepthStencilState(blurDepthState, 0);
    context->OMSetRenderTargets(1, guide.target.GetAddressOf(), nullptr);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(labVS, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &camera);
    context->PSSetShader(guide.shader.Get(), nullptr, 0);
    ID3D11ShaderResourceView* inputs[5]{fx[2], nullptr, nullptr, fx[0], fx[1]};
    context->PSSetShaderResources(26, 5, inputs);
    context->Draw(3, 0);
    context->PSSetShaderResources(26, 5, saved);
    for (auto*& srv : saved) SafeRelease(srv);
    state.Restore();
    return guide.view.Get();
}

void DrawFxLayerInspection(ID3D11ShaderResourceView* const (&fx)[3], ID3D11Buffer* camera)
{
    static Microsoft::WRL::ComPtr<ID3D11PixelShader> inspection;
    if (!inspection && !CompileRtPixel(FX_LIGHT_SHADER, sizeof(FX_LIGHT_SHADER) - 1,
                                        "FxInspection", "inspectPS", inspection.GetAddressOf()))
        return;
    ID3D11ShaderResourceView* saved[7]{};
    context->PSGetShaderResources(25, 7, saved);
    ID3D11ShaderResourceView* views[]{fxGlowView, fx[2], nullptr, nullptr, fx[0], fx[1], fxLayer.depthView[fxLegacyDepth ? 0 : 1]};
    context->PSSetShaderResources(25, 7, views);
    context->PSSetConstantBuffers(0, 1, &camera);
    context->OMSetRenderTargets(1, &backBufferView, nullptr);
    context->PSSetShader(inspection.Get(), nullptr, 0);
    context->Draw(3, 0);
    context->PSSetShaderResources(25, 7, saved);
    for (auto*& view : saved) SafeRelease(view);
}
