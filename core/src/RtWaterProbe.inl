// Included by LightingLab.inl after RtOutlineRepair.inl, inside D3D11.cpp's private namespace (ray tracing builds only).
//
// Water glow diagnostics. The water beside a palm, a boat or a beach umbrella can come out as a bright, pale blue strip a dozen
// pixels wide, and the two passes that were meant to clean it (RtOutlineRepair.inl) found nothing to change. Instead of guessing a
// third time, this pass reads off where the glow comes from: every few seconds one small pass over the same pictures the
// composite read finds the strongest case (a pixel several times brighter than the game drew it, with an object close beside it)
// and writes down, along a row of 24 pixels across it, what every stage had there: the G-buffer, the game's depth, the raw and the
// filtered light, the helper's answer, and the water's own terms (its diffuse light, its mirror, the path for what the G-buffer
// lacks). The numbers go to the log, a few times a session. The shader is appended to the composite's source and compiled on its
// own, in the background (the composite is not changed, so it is not recompiled): a mistake in it switches the diagnostics off
// (or down a level) and nothing else, and the compiler's message is in the log.
constexpr char RT_WATER_PROBE_SHADER[] = R"HLSL(
// ---- Water glow probe (RtWaterProbe.inl) -----------------------------------------------------------------------------------------
// PROBE_LEVEL 2: everything; 1: without the water's own terms; 0: only what the stages held.
// One pass of 48 x 21 pixels, two groups of 24 columns: the strongest case on water (G-buffer class 0.87) and on anything else.
// Every pixel first finds the same spots, then reports one number group about the pixel dx away from the spot: its x is the place
// along the row, its y the quantity (0 .. 18); rows 19 and 20 hold what the search counted.
#ifndef PROBE_LEVEL
#define PROBE_LEVEL 0
#endif
Texture2D<float4> probeFrame : register(t45);   // the composite as it was drawn this frame
Texture2D<float4> probeRaw : register(t46);     // this frame's raw light, before the filters
static const int probeDx[24]={-48,-40,-32,-26,-22,-18,-16,-14,-12,-10,-8,-6,-4,-2,0,2,4,6,8,12,16,24,32,48};
float probeLuma(float3 c) { return dot(c,float3(0.2126,0.7152,0.0722)); }
float3 probeLinear(float3 c) { return pow(max(c,0),2.2); }
#if PROBE_LEVEL>=2
// helperPane (the helper's mirror band) without its emitter branch: which of the four taps the pane accepts, and what they hold
bool probePane(float3 p,out float3 colour,out float4 taps) {
    colour=0; taps=0;
    if(hFlags.x<0.5) return false;
    const float3 v=p-hEye.xyz;
    const float z=dot(v,hFwd.xyz);
    if(z<=1) return false;
    const float2 huv=float2(0.5-0.5*dot(v,hLeft.xyz)/(z*hFwd.w), 0.5-0.5*dot(v,hUp.xyz)/(z*hLeft.w));
    if(any(huv<0) || any(huv>1)) return false;
    const float2 size2=float2(hEye.w,hUp.w);
    const float2 where2=huv*size2-0.5;
    const float2 base=floor(where2*0.5)*2;
    const float2 f=(where2-base)*0.5;
    float3 sum=0; float wsum=0;
    [unroll] for(int dy=0;dy<2;dy++) {
        [unroll] for(int dx=0;dx<2;dx++) {
            const float2 q=clamp((base+float2(dx,dy)*2+0.5)/size2,0.5/size2,1-0.5/size2);
            const float4 m=helperFinal.SampleLevel(pointClamp,float2(q.x,(3+q.y)/4),0);
            taps[dy*2+dx]=m.a;
            if(m.a==0 || abs(abs(m.a)-z)>max(6,z*0.05)) continue;
            const float w=(dx ? f.x : 1-f.x)*(dy ? f.y : 1-f.y)+0.001;
            sum+=m.rgb*w; wsum+=w;
        }
    }
    if(wsum<=0) return false;
    colour=sum/wsum;
    return true;
}
#endif
float4 psWaterProbe(VOut input) : SV_Target {
    const int column=(int)input.position.x, quantity=(int)input.position.y;
    const int group=column/24, spot=column-group*24;
    const float2 frameSize=float2(eye.w,upAxis.w);
    // The search: every 8th pixel across and 24th down, for a pixel at least 6 times brighter than the game drew it (where the game's
    // own pixel was not black), short of the sky, with something at least a third nearer to the eye 12 pixels to its left or right.
    int2 bestWater=int2(-1,-1), bestOther=int2(-1,-1);
    float ratioWater=0, ratioOther=0, brightWater=0, brightOther=0, nearWater=0, nearOther=0;
    [loop] for(int cellY=0;cellY<45;cellY++) {
        [loop] for(int cellX=0;cellX<240;cellX++) {
            const int2 q=int2(cellX*8+4,cellY*24+12);
            const float2 quv=(float2(q)+0.5)/frameSize;
            const float lc=probeLuma(probeLinear(probeFrame.SampleLevel(pointClamp,quv,0).rgb));
            if(lc>=0.05) {
                const float lg=probeLuma(probeLinear(image.SampleLevel(pointClamp,quv,0).rgb));
                const float ratio=(lc+0.0001)/(lg+0.0001);
                if(ratio>=6 && lg>=0.003) {
                    const float d0=depthAt(quv);
                    if(d0<20000) {
                        const float surface=gAlbedo.SampleLevel(pointClamp,quv,0).a;
                        const bool onWater=surface>0.855 && surface<0.885;
                        const float2 side=float2(12,0)/frameSize;
                        const bool beside=depthAt(quv-side)<0.6*d0 || depthAt(quv+side)<0.6*d0;
                        if(onWater) {
                            brightWater+=1;
                            if(beside) { nearWater+=1; if(ratio>ratioWater) { ratioWater=ratio; bestWater=q; } }
                        } else {
                            brightOther+=1;
                            if(beside) { nearOther+=1; if(ratio>ratioOther) { ratioOther=ratio; bestOther=q; } }
                        }
                    }
                }
            }
        }
    }
    if(quantity==19) return float4(brightWater,brightOther,nearWater,nearOther);
    if(quantity==20) return float4(ratioWater,ratioOther,0,0);
    const int2 best=group==0 ? bestWater : bestOther;
    if(best.x<0 || quantity>=19) return float4(-1,0,0,0);
    // the pixel this column reports on
    const int2 pixel=clamp(best+int2(probeDx[spot],0),int2(0,0),int2(frameSize)-int2(1,1));
    const float2 uv=(float2(pixel)+0.5)/frameSize;
    const float3 ray=rayAt(uv);
    const float3 rd=normalize(ray);
    const float4 ga=gAlbedo.SampleLevel(pointClamp,uv,0);
    const float4 gn=gNormal.SampleLevel(pointClamp,uv,0);
    const float3 gameDisplay=image.SampleLevel(pointClamp,uv,0).rgb;
    const float3 frameDisplay=probeFrame.SampleLevel(pointClamp,uv,0).rgb;
    const float depth=depthAt(uv);   // (the composite's own depth for a plain depth texture; a multisampled one is read the same way here)
    const float4 wl=denoised.SampleLevel(pointClamp,uv,0);
    const float4 rawLight=probeRaw.SampleLevel(pointClamp,uv,0);
    const float3 g=probeLinear(gameDisplay);
    const float gl=probeLuma(g);
    const float fl=probeLuma(probeLinear(frameDisplay));
    const float3 at=eye.xyz+ray*gn.w;
    // where this surface lands in the helper's own (older) camera, and what its light texture holds there (psHelperLight's lookup)
    const float3 v=at-hEye.xyz;
    const float z=dot(v,hFwd.xyz);
    const float2 huv=float2(0.5-0.5*dot(v,hLeft.xyz)/(z*hFwd.w), 0.5-0.5*dot(v,hUp.xyz)/(z*hLeft.w));
    const bool inHelper=z>1 && huv.x>0 && huv.x<1 && huv.y>0 && huv.y<1;
    const float hy=min(huv.y,1-0.5/hUp.w);
    const float4 h=inHelper ? helperLight.SampleLevel(pointClamp,float2(huv.x,hy/4),0) : float4(0,0,0,0);
    const float mark=inHelper ? helperLight.SampleLevel(pointClamp,float2(huv.x,(2+hy)/4),0).w : 0;
    // which way psSurface takes this pixel
    const bool covered=ga.a>=0.5;
    const bool isWater=ga.a>0.855 && ga.a<0.885;
    const bool waterBranch=covered && isWater && abs(gn.w-depth)<=max(8,depth*0.03);
    const bool matches=covered && ga.a>0.9 && matchesSceneSurface(depth,gn,uv);
    const float4 pane=gGlass.SampleLevel(pointClamp,uv,0);
    const bool inPane=pane.w>1 && pane.w<=depth+max(2,depth*0.005);
    const float flags=(covered ? 1 : 0)+(isWater ? 2 : 0)+(waterBranch ? 4 : 0)+(matches ? 8 : 0)+(inPane ? 16 : 0)+(hFlags.x>0.5 ? 32 : 0)+(inHelper ? 64 : 0);
    if(quantity==0) return float4(pixel.x,pixel.y,(fl+0.0001)/(gl+0.0001),flags);
    if(quantity==1) return ga;
    if(quantity==2) return gn;
    if(quantity==3) return float4(gameDisplay,depth);
    if(quantity==4) return float4(frameDisplay,gl);
    if(quantity==5) return wl;
    if(quantity==6) return rawLight;
    if(quantity==7) return h;
    if(quantity==8) return float4(z,huv.x,huv.y,mark);
#if PROBE_LEVEL>=1
    // the general path (what the G-buffer does not hold): the game's colour over the baked light near it, lit by the room's light
    const float baked=bakedLightNear(uv);
    const float3 pHere=waterBranch ? at : eye.xyz+ray*depth;
    const float3 around=surroundLight(pHere);
    const float3 fallback=min(withoutOldShine(g,uv,image)/baked,1.0)*max(around,0);
    if(quantity==9) return float4(baked,gn.w-depth,pane.w,0);
    if(quantity==14) return float4(around,0);
    if(quantity==15) return float4(fallback,0);
#endif
#if PROBE_LEVEL>=2
    // the water path, as psSurface takes it
    const float3 Y=float3(0.2126,0.7152,0.0722);
    float avg=0, counted=0;
    [unroll] for(int k=0;k<4;k++) {
        const float2 tapUV=uv+float2(k&1 ? 5 : -5,k&2 ? 5 : -5)/frameSize;
        const float tapClass=gAlbedo.SampleLevel(pointClamp,tapUV,0).a, tapDistance=gNormal.SampleLevel(pointClamp,tapUV,0).w;
        if(tapClass>0.855 && tapClass<0.885 && abs(depthAt(tapUV)-tapDistance)<=max(8,tapDistance*0.03)) { avg+=dot(probeLinear(image.SampleLevel(pointClamp,tapUV,0).rgb),Y); counted+=1; }
    }
    const float ripple=counted>0 ? clamp(gl/max(avg/counted,1e-5),0.6,1.7) : 1;
    const float3 hue=gl>1e-5 ? min(g/gl,3) : float3(0.6,0.9,1.0);
    const float3 zenith=environmentRadiance(float3(0,0,1),6);
    const float3 shown=hue*0.05*ripple*(wl.a>=0.5 ? wl.rgb : zenith);
    const float3 n=normalize(gn.xyz);
    const float2 step2=float2(2,2)/frameSize;
    const float3 weights=float3(0.299,0.587,0.114);
    const float gx=dot(image.SampleLevel(pointClamp,uv+float2(step2.x,0),0).rgb-image.SampleLevel(pointClamp,uv-float2(step2.x,0),0).rgb,weights);
    const float gy=dot(image.SampleLevel(pointClamp,uv+float2(0,step2.y),0).rgb-image.SampleLevel(pointClamp,uv-float2(0,step2.y),0).rgb,weights);
    float3 tilt=(-leftAxis.xyz*gx-upAxis.xyz*gy)*1.5;
    tilt-=n*dot(tilt,n);
    const float3 wn=normalize(n+tilt);
    const float3 away=reflect(rd,wn);
    const float share=saturate((0.02+0.98*pow(1-saturate(dot(wn,-rd)),5))*rtEnvironment2.w);
    // the mirror (paneMirror): the helper's answer, else the screen march, else the room's light blended with the sky
    float3 paneColour=float3(0,0,0);
    float4 paneTaps=float4(0,0,0,0);
    const bool paneOk=probePane(at,paneColour,paneTaps);
    float3 screenColour=float3(0,0,0);
    float screenHit=0;
    const bool screenOk=tracedScreenReflection(at+n*2,away,share,screenColour,screenHit);
    const float3 sky=skyWithClouds(away,1);
    const float vis=smoothstep(0.1,0.7,dot(around,weights)/max(dot(zenith,weights),1e-3));
    const float3 mirrored=paneOk ? paneColour : (screenOk ? screenColour : (hFlags.x<0.5 ? sky : lerp(around,sky,vis)));
    const float3 exposed=max(mirrored*exp2(rtControl.z),0);
    const float3 mixed=shown*(1-share)+exposed/(1+exposed*0.35)*share;
    if(quantity==10) return float4(shown,counted);
    if(quantity==11) return float4(mirrored,(paneOk ? 1 : 0)+(screenOk ? 2 : 0));
    if(quantity==12) return float4(paneColour,share);
    if(quantity==13) return float4(screenColour,screenHit);
    if(quantity==16) return float4(mixed,ripple);
    if(quantity==17) return paneTaps;
    if(quantity==18) return float4(vis,probeLuma(sky),probeLuma(zenith),rtControl.z);
#endif
    return float4(0,0,0,0);
}
)HLSL";

constexpr UINT RT_PROBE_SPOTS = 24, RT_PROBE_GROUPS = 2, RT_PROBE_QUANTITIES = 19, RT_PROBE_ROWS = RT_PROBE_QUANTITIES + 2;
constexpr unsigned RT_PROBE_MAX_DUMPS = 8;                // a few sets of numbers are enough, the log is not for this
constexpr unsigned long long RT_PROBE_EVERY_MS = 4000;
constexpr int RT_PROBE_DX[RT_PROBE_SPOTS] = {-48, -40, -32, -26, -22, -18, -16, -14, -12, -10, -8, -6, -4, -2, 0, 2, 4, 6, 8, 12, 16, 24, 32, 48};   // as in the shader

struct RtProbeCompile {
    Microsoft::WRL::ComPtr<ID3DBlob> code;
    std::string error;                 // why the levels above the one that worked did not compile
    int level = -1;                    // the level that did (2: everything), -1: none
    unsigned long long milliseconds = 0;
};
ID3D11PixelShader* labProbePS = nullptr;
std::future<RtProbeCompile> labProbeJob;
std::size_t labProbeJobHash = 0;                  // of the shader source the job compiles against
bool labProbeFailed = false;
int labProbeLevel = -1;
ID3D11Texture2D *labProbeTarget = nullptr, *labProbeFrame = nullptr, *labProbeStaging[2] = {};
ID3D11RenderTargetView* labProbeRTV = nullptr;
ID3D11ShaderResourceView* labProbeFrameView = nullptr;
bool labProbePending[2] = {};
unsigned long long labProbeLastRun = 0;
unsigned labProbeDumps = 0, labProbeQuiet = 0;

void ReleaseRtWaterProbe()
{
    SafeRelease(labProbePS);
    SafeRelease(labProbeRTV); SafeRelease(labProbeTarget);
    SafeRelease(labProbeFrameView); SafeRelease(labProbeFrame);
    for (auto& staging : labProbeStaging) SafeRelease(staging);
    for (auto& pending : labProbePending) pending = false;
    labProbeLastRun = 0; labProbeQuiet = 0; labProbeFailed = false; labProbeLevel = -1;
    // (a compile still running finishes on its own; its result is taken, and thrown away if the shader source changed meanwhile)
}

// The probe's pixel shader: from the cache, else compiled on another thread (seconds to a minute); null until it is ready.
ID3D11PixelShader* RtWaterProbeShader()
{
    if (labProbePS || labProbeFailed) return labProbePS;
    if (!labProbeJob.valid()) {
        std::string source(labShaderSource);
        source.append(RT_WATER_PROBE_SHADER, sizeof(RT_WATER_PROBE_SHADER) - 1);
        std::vector<std::string> texts(3);   // one text for each level (a vector: the job below owns it, an array would dangle)
        for (int level = 0; level < 3; ++level) texts[level] = std::format("#define PROBE_LEVEL {}\n", level) + source;
        for (int level = 2; level >= 0; --level) {
            Microsoft::WRL::ComPtr<ID3DBlob> cached;
            const auto path = RtPixelCachePath(texts[level].data(), texts[level].size(), "psWaterProbe");
            if (ReadLabShaderCache(path, cached.GetAddressOf()) &&
                SUCCEEDED(device->CreatePixelShader(cached->GetBufferPointer(), cached->GetBufferSize(), nullptr, &labProbePS))) {
                labProbeLevel = level;
                LOG_INFO("Water probe: its shader is ready (from the cache, level {})", level);
                return labProbePS;
            }
        }
        labProbeJobHash = std::hash<std::string>{}(labShaderSource);
        labProbeJob = std::async(std::launch::async, [texts = std::move(texts)] {
            RtProbeCompile result;
            const auto started = GetTickCount64();
            for (int level = 2; level >= 0 && !result.code; --level) {
                Microsoft::WRL::ComPtr<ID3DBlob> errors;
                const HRESULT hr = RtCompile(texts[level].data(), texts[level].size(), "LabWaterProbe", nullptr, nullptr, "psWaterProbe", "ps_4_1",
                                             D3DCOMPILE_ENABLE_STRICTNESS, 0, result.code.ReleaseAndGetAddressOf(), errors.GetAddressOf());
                if (SUCCEEDED(hr) && result.code) {
                    result.level = level;
                    SaveLabShaderCache(RtPixelCachePath(texts[level].data(), texts[level].size(), "psWaterProbe"), result.code.Get());
                    break;
                }
                result.code.Reset();
                std::string message = errors ? std::string(static_cast<const char*>(errors->GetBufferPointer())) : std::string("no message from the compiler");
                if (message.size() > 1500) message.resize(1500);
                result.error += std::format("[level {}] {}\n", level, message);
            }
            result.milliseconds = GetTickCount64() - started;
            return result;
        });
        return nullptr;
    }
    if (labProbeJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return nullptr;
    RtProbeCompile result = labProbeJob.get();
    if (labProbeJobHash != std::hash<std::string>{}(labShaderSource)) return nullptr;   // the composite's source changed meanwhile: compile again next frame
    if (!result.code || FAILED(device->CreatePixelShader(result.code->GetBufferPointer(), result.code->GetBufferSize(), nullptr, &labProbePS))) {
        labProbeFailed = true;
        LOG_ERROR("Water probe: its shader did not compile, the diagnostics are off: {}", result.error);
        return nullptr;
    }
    labProbeLevel = result.level;
    if (result.level == 2) LOG_INFO("Water probe: its shader is ready ({} ms)", result.milliseconds);
    else LOG_WARN("Water probe: only level {} compiled ({} ms), what the compiler said about the others: {}", result.level, result.milliseconds, result.error);
    return labProbePS;
}

bool MakeRtWaterProbeTargets()
{
    if (labProbeTarget && labProbeRTV && labProbeStaging[0] && labProbeStaging[1]) return true;
    D3D11_TEXTURE2D_DESC td{}; td.Width = RT_PROBE_SPOTS * RT_PROBE_GROUPS; td.Height = RT_PROBE_ROWS; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
    D3D11_TEXTURE2D_DESC sd = td; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    bool ok = true;
    if (!labProbeTarget) ok = ok && SUCCEEDED(device->CreateTexture2D(&td, nullptr, &labProbeTarget));
    if (!labProbeRTV && labProbeTarget) ok = ok && SUCCEEDED(device->CreateRenderTargetView(labProbeTarget, nullptr, &labProbeRTV));
    for (auto& staging : labProbeStaging) if (!staging) ok = ok && SUCCEEDED(device->CreateTexture2D(&sd, nullptr, &staging));
    if (!ok) { ReleaseRtWaterProbe(); labProbeFailed = true; LOG_ERROR("Water probe: its small textures could not be made, the diagnostics are off"); }
    return ok;
}

// The composite as it was just drawn, in a texture of its own (blurFrame still holds the game's picture, which the composite read).
bool CopyRtWaterProbeFrame(IDXGISwapChain* swapChain)
{
    if (!blurFrame) return false;
    D3D11_TEXTURE2D_DESC want{}; blurFrame->GetDesc(&want);
    if (labProbeFrame) {
        D3D11_TEXTURE2D_DESC have{}; labProbeFrame->GetDesc(&have);
        if (have.Width != want.Width || have.Height != want.Height || have.Format != want.Format) { SafeRelease(labProbeFrameView); SafeRelease(labProbeFrame); }
    }
    if (!labProbeFrame) {
        if (FAILED(device->CreateTexture2D(&want, nullptr, &labProbeFrame))) return false;
        if (FAILED(device->CreateShaderResourceView(labProbeFrame, nullptr, &labProbeFrameView))) { SafeRelease(labProbeFrame); return false; }
    }
    ID3D11Texture2D* frame = nullptr;
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&frame)))) return false;
    D3D11_TEXTURE2D_DESC drawn{}; frame->GetDesc(&drawn);
    const bool plain = drawn.SampleDesc.Count == 1 && drawn.Width == want.Width && drawn.Height == want.Height;
    if (plain) context->CopyResource(labProbeFrame, frame);
    SafeRelease(frame);
    return plain;
}

void LogRtWaterProbe(const D3D11_MAPPED_SUBRESOURCE& mapped)
{
    const auto row = [&](UINT y) { return reinterpret_cast<const float*>(static_cast<const char*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch); };
    const float* counts = row(RT_PROBE_QUANTITIES);          // bright pixels on water, on anything else, and those beside an object
    const float* ratios = row(RT_PROBE_QUANTITIES + 1);      // the strongest ratio on water, on anything else
    // a glow strip is 15 to 50 times the game's own water; a weaker case is not worth a page of the log
    constexpr float STRONG = 10.0f;
    const auto strong = [&](UINT group) { return row(0)[group * RT_PROBE_SPOTS * 4] >= 0 && ratios[group] >= STRONG; };
    if (!strong(0) && !strong(1)) {
        if ((labProbeQuiet++ % 6) == 0)
            LOG_INFO("Water probe: nothing comes out 10 times brighter than the game's own picture beside an object (strongest: {:.1f} on water, {:.1f} elsewhere; bright pixels looked at: {:.0f} on water, {:.0f} elsewhere; beside an object: {:.0f} and {:.0f})",
                ratios[0], ratios[1], counts[0], counts[1], counts[2], counts[3]);
        return;
    }
    ++labProbeDumps;
    static const char* const names[RT_PROBE_GROUPS] = {"on water", "on something else"};
    for (UINT group = 0; group < RT_PROBE_GROUPS; ++group) {
        if (!strong(group)) continue;
        const float* first = row(0) + group * RT_PROBE_SPOTS * 4;
        const float* centre = first + 14 * 4;                 // dx 0
        LOG_INFO("Water probe {}/{} {}: the strongest glow is {:.1f} times the game's own picture, at pixel ({:.0f},{:.0f}); bright pixels looked at: {:.0f} on water, {:.0f} elsewhere; beside an object: {:.0f} and {:.0f}; level {}",
            labProbeDumps, RT_PROBE_MAX_DUMPS, names[group], ratios[group], centre[0], centre[1], counts[0], counts[1], counts[2], counts[3], labProbeLevel);
        LOG_INFO("  groups of four numbers, in this order: 0 x y glow-ratio flags(1 covered, 2 water class, 4 water path, 8 relit as a surface, 16 behind a pane, 32 helper on, 64 inside the helper's view) | "
                 "1 G-buffer albedo+class | 2 G-buffer normal+distance | 3 game colour+depth | 4 composite colour+game luma | 5 filtered light+valid | 6 raw light | 7 helper light+its hit distance | "
                 "8 distance from the helper, its x, y, mark | 9 baked light nearby, G-buffer minus game distance, pane distance | 10 water diffuse+taps | 11 mirror+(1 helper, 2 screen) | 12 helper mirror+share | "
                 "13 screen mirror+hit | 14 room light | 15 path for what the G-buffer lacks | 16 water before exposure+ripple | 17 the helper's four glass-band depths | 18 sky share, sky luma, zenith luma, exposure");
        for (UINT s = 0; s < RT_PROBE_SPOTS; ++s) {
            std::string line = std::format("  dx {:+d}", RT_PROBE_DX[s]);
            for (UINT q = 0; q < RT_PROBE_QUANTITIES; ++q) {
                const float* value = row(q) + (group * RT_PROBE_SPOTS + s) * 4;
                line += std::format(" | {:.3g} {:.3g} {:.3g} {:.3g}", value[0], value[1], value[2], value[3]);
            }
            LOG_INFO("{}", line);
        }
    }
}

// Reads the numbers of an earlier run, if the video card has finished them (never waits).
void PollRtWaterProbe()
{
    for (unsigned i = 0; i < 2; ++i) {
        if (!labProbePending[i] || !labProbeStaging[i]) continue;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT hr = context->Map(labProbeStaging[i], 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) continue;
        labProbePending[i] = false;
        if (FAILED(hr)) continue;
        LogRtWaterProbe(mapped);
        context->Unmap(labProbeStaging[i], 0);
    }
}

// Called right after the composite's draw, in its bindings (the G-buffer, the depth, the filtered light and the helper's texture are all still
// bound where the composite had them). 'target', 'viewport' and 'composite' are the composite's: they are put back afterwards.
void RunRtWaterProbe(IDXGISwapChain* swapChain, ID3D11RenderTargetView* target, const D3D11_VIEWPORT& viewport, ID3D11PixelShader* composite)
{
    if (!rtSettings.waterProbe || labProbeFailed || !rtRawSRV) return;
    PollRtWaterProbe();
    if (labProbeDumps >= RT_PROBE_MAX_DUMPS) return;
    ID3D11PixelShader* const shader = RtWaterProbeShader();
    if (!shader) return;
    const auto now = GetTickCount64();
    if (labProbeLastRun && now - labProbeLastRun < RT_PROBE_EVERY_MS) return;
    unsigned slot = 2;
    for (unsigned i = 0; i < 2; ++i) if (!labProbePending[i]) { slot = i; break; }
    if (slot == 2 || !MakeRtWaterProbeTargets() || !CopyRtWaterProbeFrame(swapChain)) return;
    const D3D11_VIEWPORT probeViewport{0, 0, static_cast<float>(RT_PROBE_SPOTS * RT_PROBE_GROUPS), static_cast<float>(RT_PROBE_ROWS), 0, 1};
    context->OMSetRenderTargets(1, &labProbeRTV, nullptr);
    context->RSSetViewports(1, &probeViewport);
    context->PSSetShader(shader, nullptr, 0);
    ID3D11ShaderResourceView* extra[2] = {labProbeFrameView, rtRawSRV};
    context->PSSetShaderResources(45, 2, extra);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* none[2] = {};
    context->PSSetShaderResources(45, 2, none);
    context->OMSetRenderTargets(1, &target, nullptr);
    context->RSSetViewports(1, &viewport);
    context->PSSetShader(composite, nullptr, 0);
    context->CopyResource(labProbeStaging[slot], labProbeTarget);
    labProbePending[slot] = true;
    labProbeLastRun = now;
}
