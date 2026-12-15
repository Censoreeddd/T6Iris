// Included at the end of RtScene.inl (inside D3D11.cpp's private namespace).
// Denoiser for the ray-traced lighting:
//   raw light (1 frame, noisy)  ->  temporal accumulation (reprojected history, up to 32 frames)  ->  3x edge-aware a-trous blur
// The blurred result is the light the final composite multiplies with the albedo. Static map only; the history is reset when
// the camera cut is too large for the reprojection checks (normal / distance) to find the same surface.
constexpr char RT_DENOISE_SHADER[] = R"HLSL(
cbuffer Den : register(b3) {
    float4 pEye; float4 pFwd; float4 pLeft; float4 pUp;   // previous camera: eye.w = width, fwd.w = tanX, left.w = tanY, up.w = height
    float4 cEye; float4 cFwd; float4 cLeft; float4 cUp;   // current camera
    float4 prm;                                           // x: a-trous step, y: 1 = ignore history
};
Texture2D<float4> tA : register(t0);   // temporal: raw light      a-trous: input
Texture2D<float4> tB : register(t1);   // temporal: history
Texture2D<float4> tN : register(t2);   // current normal.xyz + distance
Texture2D<float4> tPN : register(t3);  // previous normal.xyz + distance
SamplerState linClamp : register(s3);
struct VOut { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
float3 camRay(float2 uv) { return cFwd.xyz - cLeft.xyz*((uv.x*2-1)*cFwd.w) + cUp.xyz*((1-uv.y*2)*cLeft.w); }
float4 temporalPS(VOut i) : SV_Target {
    int2 px=int2(i.position.xy);
    float4 raw=tA.Load(int3(px,0)), n=tN.Load(int3(px,0));
    bool skipped=raw.a>0.1 && raw.a<0.5;   // checkerboard: this pixel was not traced this frame
    if(n.w<=0) return float4(0,0,0,0);
    bool missing=raw.a<0.1;   // no sample this frame (a surface the helper's older camera did not see, or nothing to trace): history may still know it
    float3 P=cEye.xyz+camRay(i.uv)*n.w;
    float3 v=P-pEye.xyz; float z=dot(v,pFwd.xyz);
    float2 puv=float2(0.5-0.5*dot(v,pLeft.xyz)/(z*pFwd.w), 0.5-0.5*dot(v,pUp.xyz)/(z*pLeft.w));
    float count=0; float3 hist=raw.rgb;
    if(prm.y<0.5 && z>1 && all(puv>0) && all(puv<1)) {
        // The history is a bilinear blend of the four previous texels around the reprojected point, and each of the four has to be
        // this same surface (distance and normal) and to hold light. One check on the nearest texel followed by a plain bilinear
        // fetch let the texels beside a silhouette (a soldier that just moved, the sky, holes) bleed into the history of the wall
        // behind: dark and bright ragged pieces trailing along every moving edge for the length of the history.
        float2 fp=puv*float2(pEye.w,pUp.w)-0.5;
        int2 p0=int2(floor(fp)); float2 fr=fp-float2(p0);
        float4 acc=float4(0,0,0,0); float wsum=0;
        [unroll] for(int k=0;k<4;k++) {
            int2 q=p0+int2(k&1,k>>1);
            float4 pn=tPN.Load(int3(q,0));      // outside the texture: all zero, so w = 0 and the tap is left out
            float4 h=tB.Load(int3(q,0));
            float w=((k&1)!=0 ? fr.x : 1-fr.x)*((k&2)!=0 ? fr.y : 1-fr.y);
            if(pn.w>0 && abs(pn.w-z)<max(4,z*0.03) && dot(pn.xyz,n.xyz)>0.9 && h.a>0.5) { acc+=h*w; wsum+=w; }
        }
        if(wsum>1e-3) { hist=acc.rgb/wsum; count=acc.a/wsum; }
    }
    if(skipped || missing) return count>0 ? float4(hist,count) : float4(0,0,0,0);
    // anti-ghosting: old light may not leave the range of what was just measured around this pixel (prm.w > 0.5, used for the smooth helper light)
    if(prm.w>0.5 && count>0) {
        float3 lo=raw.rgb, hi=raw.rgb, mean=0; float taken=0;
        for(int dy=-1;dy<=1;dy++) for(int dx=-1;dx<=1;dx++) {
            float4 s=tA.Load(int3(px+int2(dx,dy)*2,0));
            if(s.a>=0.5) { lo=min(lo,s.rgb); hi=max(hi,s.rgb); mean+=s.rgb; taken+=1; }
        }
        float3 slack=(hi-lo)*0.25+hi*0.05;
        float3 clamped=clamp(hist,lo-slack,hi+slack);
        // A flash (explosion, muzzle flash) moves the whole neighbourhood at once: clamping snapped the history onto this
        // frame's noisy samples and the picture turned to grain at the flash's peak. Then the smooth history is kept and only
        // brought to the brightness of the 3 x 3 mean around the pixel.
        const float3 Y=float3(0.299,0.587,0.114);
        float lh=dot(hist,Y), lc=dot(clamped,Y), lm=taken>0 ? dot(mean/taken,Y) : lc;
        hist=(abs(lc-lh)>0.25*max(lh,lc) && lh>1e-4) ? hist*(lm/lh) : clamped;
    }
    float maxCount=prm.z>0.5 ? prm.z : 32;
    if(prm.w>0.5 && raw.a<0.9) maxCount=min(maxCount,2);   // a player: older light belongs to another pose   // frames of history: short = quick to react (little ghosting), long = less noise
    float newCount=min(count+1,maxCount);
    float a=max(1.0/newCount,1.0/maxCount);
    return float4(lerp(hist,raw.rgb,a),newCount);
}
float4 atrousPS(VOut i) : SV_Target {
    int2 px=int2(i.position.xy);
    float4 c=tA.Load(int3(px,0)), n=tN.Load(int3(px,0));
    if(n.w<=0) return c;
    bool hole=c.a<0.5;   // fill pixels without light from neighbours on the same surface, so nothing falls back to a different light and flickers
    const float k[5]={0,1.0/4,1.0/2,1.0/4,0};   // 3x3 binomial inside the 5-wide index range (a third of the taps of 5x5)
    int step=(int)prm.x; float3 sum=0; float wsum=0;
    float lumC=dot(c.rgb,float3(0.299,0.587,0.114));
    for(int dy=-1;dy<=1;dy++) {
        for(int dx=-1;dx<=1;dx++) {
            int2 q=clamp(px+int2(dx,dy)*step,int2(0,0),int2((int)cEye.w-1,(int)cUp.w-1));
            float4 s=tA.Load(int3(q,0)), sn=tN.Load(int3(q,0));
            float valid=(s.a>=0.5 && sn.w>0)?1.0:0.0;
            float wn=pow(saturate(dot(n.xyz,sn.xyz)),32);
            float wz=exp(-abs(n.w-sn.w)/(n.w*0.02+2.0));
            float lum=dot(s.rgb,float3(0.299,0.587,0.114));
            float wl=hole?1.0:exp(-abs(lumC-lum)/(0.25+lumC*0.6));
            float w=k[dx+2]*k[dy+2]*wn*wz*wl*valid;
            sum+=s.rgb*w; wsum+=w;
        }
    }
    if(hole) return wsum>1e-5 ? float4(sum/wsum,1) : c;
    return float4(sum/max(wsum,1e-5),c.a);
}
Texture2D<float4> tP : register(t4);   // G-buffer properties: y = roughness
Texture2D<float4> tG : register(t5);   // G-buffer normal-map detail: pixels tilted differently (bevels, joints) are not blurred together
// Glossiness for the helper's mirror reflections: a purely spatial blur (no history, so nothing trails). The input alpha is
// 1 + the wanted radius in pixels (from roughness and hit distance); the passes' steps add up to 41 pixels at full radius.
// Neighbours count when they lie on the same plane, face the same way and have a similar roughness.
float4 reflectBlurPS(VOut i) : SV_Target {
    int2 px=int2(i.position.xy);
    float4 c=tA.Load(int3(px,0)), n=tN.Load(int3(px,0));
    if(c.a<0.5 || n.w<=0) return c;
    int reach=(int)round(prm.x*saturate((c.a-1)/41.0));
    if(reach<1) return c;
    float2 size=float2(cEye.w,cUp.w);
    float3 P=cEye.xyz+camRay((px+0.5)/size)*n.w;
    // roughness now varies from pixel to pixel (gloss map): only clearly different surfaces are kept apart, or the blur
    // would reject its neighbours and leave grain
    float2 material=tP.Load(int3(px,0)).yz;
    float rough=material.x, roughNorm=rough*0.5+0.15;
    bool actor=tG.Load(int3(px,0)).w<-0.5;
    // A rough surface seen at a shallow angle stretches a reflection along the plane of incidence (a lamp on a polished
    // floor is a vertical streak, not a ball): full radius along the normal's screen direction, radius x NoV across it.
    float2 along=float2(-dot(n.xyz,cLeft.xyz),-dot(n.xyz,cUp.xyz));
    along=dot(along,along)>1e-6 ? normalize(along) : float2(0,1);
    float2 across=float2(-along.y,along.x);
    float narrow=clamp(abs(dot(n.xyz,normalize(P-cEye.xyz))),0.2,1.0);
    float3 sum=0; float wsum=0;
    float3 tiltHere=tG.Load(int3(px,0)).xyz;
    for(int dy=-1;dy<=1;dy++) {
        for(int dx=-1;dx<=1;dx++) {
            int2 q=clamp(px+(int2)round((along*dy+across*(dx*narrow))*reach),int2(0,0),int2((int)cEye.w-1,(int)cUp.w-1));
            float4 s=tA.Load(int3(q,0)), sn=tN.Load(int3(q,0));
            float3 Q=cEye.xyz+camRay((q+0.5)/size)*sn.w;
            float wPlane=saturate(1-abs(dot(n.xyz,Q-P))/(n.w*0.01+1.0));
            float2 neighbour=tP.Load(int3(q,0)).yz;
            float wRough=saturate(1-abs(rough-neighbour.x)/roughNorm);
            if(!actor) wRough*=1-smoothstep(0.06,0.28,abs(material.y-neighbour.y));
            float wTilt=saturate(1-length(tiltHere-tG.Load(int3(q,0)).xyz)*5);
            float w=(2-abs(dx))*(2-abs(dy))*pow(saturate(dot(n.xyz,sn.xyz)),32)*wPlane*wRough*((dx==0 && dy==0) ? 1.0 : wTilt)*((s.a>=0.5 && sn.w>0)?1.0:0.0);
            sum+=s.rgb*w; wsum+=w;
        }
    }
    return float4(sum/max(wsum,1e-5),c.a);
}
// ---- History of the helper's mirror reflections ---------------------------------------------------------------------------
// A mirror image does not move with the surface that shows it. On a flat surface it moves like a point lying behind the
// surface, as far along the view ray as the reflected ray went (NVIDIA NRD calls this virtual motion). History is read there
// for smooth surfaces and at the surface itself for rough ones, and every texel read must have seen the same plane, a
// similar roughness and a similar ray length. Players, and what mirrors them, keep hardly any history: they move.
Texture2D<float4> tAux : register(t6);    // this frame: ray length, roughness, player involved
Texture2D<float4> tAuxH : register(t7);   // history: ray length, roughness, player involved, frames kept
struct ReflectHistory { float4 colour : SV_Target0; float4 aux : SV_Target1; };
bool previousUv(float3 X, out float2 uv) {
    float3 v=X-pEye.xyz; float z=dot(v,pFwd.xyz); uv=0;
    if(z<=1) return false;
    uv=float2(0.5-0.5*dot(v,pLeft.xyz)/(z*pFwd.w), 0.5-0.5*dot(v,pUp.xyz)/(z*pLeft.w));
    return all(uv>0) && all(uv<1);
}
Texture2D<float4> tMotionBump : register(t4);
float4 motionDebugPS(VOut i) : SV_Target {
    int2 pixel=int2(i.position.xy);
    float4 n=tN.Load(int3(pixel,0));
    if(tMotionBump.Load(int3(pixel,0)).w<0) return float4(0.68,0.15,0.75,1);
    if(n.w<=0) return float4(0.03,0.03,0.03,1);
    float3 worldPosition=cEye.xyz+camRay(i.uv)*n.w;
    float2 uv;
    if(prm.y>0.5 || !previousUv(worldPosition,uv)) return float4(0.82,0.27,0.04,1);
    float2 size=float2(pEye.w,pUp.w);
    float4 prev=tPN.Load(int3(int2(uv*size),0));
    float previousDepth=dot(worldPosition-pEye.xyz,pFwd.xyz);
    if(prev.w<=0 || abs(prev.w-previousDepth)>max(1.5,previousDepth*0.015) || dot(prev.xyz,n.xyz)<0.88)
        return float4(0.82,0.27,0.04,1);
    float2 velocity=(uv-i.uv)*size;
    return float4(0.5+0.48*velocity/(abs(velocity)+4),0.22,1);
}

void gatherHistory(float2 puv, float3 P, float3 n, float depth, float rough, float hit, out float4 colour, out float frames, out float actor, out float weight) {
    float2 size=float2(pEye.w,pUp.w), at=puv*size-0.5, base=floor(at), f=at-base;
    colour=0; frames=0; actor=0; weight=0;
    [unroll] for(int k=0;k<4;k++) {
        int2 q=int2(base)+int2(k&1,k>>1);
        if(any(q<0) || any(q>=int2(size))) continue;
        float4 pn=tPN.Load(int3(q,0)), a=tAuxH.Load(int3(q,0)), h=tB.Load(int3(q,0));
        if(pn.w<=0 || a.w<0.5 || h.a<0.5 || a.z>=2) continue;
        float2 uv=(q+0.5)/size;
        float3 Q=pEye.xyz+(pFwd.xyz-pLeft.xyz*((uv.x*2-1)*pFwd.w)+pUp.xyz*((1-uv.y*2)*pLeft.w))*pn.w;
        float off=abs(dot(n,Q-P))/(depth*0.006+0.8);
        float w=((k&1)?f.x:1-f.x)*((k>>1)?f.y:1-f.y)
            *saturate(1-off*off)*saturate((dot(pn.xyz,n)-0.9)*20)*saturate(1-abs(a.y-rough)*8)
            *(1-smoothstep(0.03*max(a.x,hit)+3,0.12*max(a.x,hit)+7,abs(a.x-hit)));
        colour+=h*w; frames+=a.w*w; actor=max(actor,w>0.05 ? a.z : 0); weight+=w;
    }
    if(weight>1e-4) { colour/=weight; frames/=weight; }
}
ReflectHistory reflectHistoryPS(VOut i) {   // prm.y: 1 = start over, prm.z: most frames kept, prm.w: clamp width
    int2 px=int2(i.position.xy);
    float4 raw=tA.Load(int3(px,0)), n=tN.Load(int3(px,0)), aux=tAux.Load(int3(px,0));
    ReflectHistory o; o.colour=raw; o.aux=0;
    if(n.w<=0 || raw.a<0.5) return o;
    float hit=aux.x, packedRough=aux.y, actor=aux.z;
    float rough=packedRough>=2 ? packedRough-2 : packedRough;
    o.aux=float4(hit,packedRough,actor,1);
    if(prm.y>0.5 || actor>=2) return o;
    float2 size=float2(cEye.w,cUp.w);
    float3 P=cEye.xyz+camRay(i.uv)*n.w, view=normalize(P-cEye.xyz);
    float2 surfaceUv, virtualUv;
    bool onSurface=previousUv(P,surfaceUv), onVirtual=previousUv(P+view*hit,virtualUv);
    float mirrorShare=1-smoothstep(0.3,0.7,rough);
    float parallax=onSurface && onVirtual ? length((virtualUv-surfaceUv)*size) : 100;
    float4 cs=0, cv=0; float fs=0, fv=0, as_=0, av=0, ws=0, wv=0;
    if(onSurface) gatherHistory(surfaceUv,P,n.xyz,n.w,packedRough,hit,cs,fs,as_,ws);
    if(onVirtual) gatherHistory(virtualUv,P,n.xyz,n.w,packedRough,hit,cv,fv,av,wv);
    wv*=mirrorShare;
    ws*=lerp(saturate(1-parallax/3),1,1-mirrorShare);
    float total=wv+ws;
    if(total<=0.01) return o;
    float4 history=(cv*wv+cs*ws)/total;
    float kept=(fv*wv+fs*ws)/total;
    float moved=(onSurface ? length((surfaceUv-i.uv)*size) : 100)*0.25+min(parallax,40);
    // neighbours of this frame (two pixels apart: the helper's rays are 2 x 2 blocks) bound what the history may say
    float3 mean=0, square=0; float count=0;
    [unroll] for(int dy=-1;dy<=1;dy++) {
        [unroll] for(int dx=-1;dx<=1;dx++) {
            int2 q=clamp(px+int2(dx,dy)*2,int2(0,0),int2(size)-1);
            float4 s=tA.Load(int3(q,0)), g=tN.Load(int3(q,0)), a=tAux.Load(int3(q,0));
            if(s.a<0.5 || g.w<=0 || a.z>=2 || dot(g.xyz,n.xyz)<0.92 || abs(g.w-n.w)>max(3,n.w*0.012)) continue;
            if(abs(a.x-hit)>max(4,0.16*hit) || abs(a.y-packedRough)>0.18) continue;
            mean+=s.rgb; square+=s.rgb*s.rgb; count+=1;
        }
    }
    if(count<=0) return o;
    mean/=count; float3 sigma=sqrt(max(square/count-mean*mean,0));
    float width=prm.w*lerp(4,1,saturate(moved/2));
    float3 slack=sigma*width+mean*0.03+0.003;
    history.rgb=clamp(history.rgb,mean-slack,mean+slack);
    float most=max(prm.z*lerp(1,0.5,saturate(moved/12)*mirrorShare),1);
    if(actor>0.5 || max(av,as_)>0.5) most=min(most,2);
    float frames=min(kept*saturate(total)+1,most);
    o.colour=lerp(history,raw,1/max(frames,1));
    o.aux.w=max(frames,1);
    return o;
}
)HLSL";

struct RtDenCb { glm::vec4 prev[4]; glm::vec4 cur[4]; glm::vec4 prm; };
static_assert(sizeof(RtDenCb) == 144);

ID3D11PixelShader *rtLightPS = nullptr, *rtTemporalPS = nullptr, *rtAtrousPS = nullptr;
ID3D11Buffer* rtDenCbuf = nullptr;
ID3D11SamplerState* rtLinClamp = nullptr;
ID3D11Texture2D *rtRawTex = nullptr, *rtHistTex[2] = {}, *rtSpTex[2] = {}, *rtPrevNormalTex = nullptr;
ID3D11RenderTargetView *rtRawRTV = nullptr, *rtHistRTV[2] = {}, *rtSpRTV[2] = {};
ID3D11ShaderResourceView *rtRawSRV = nullptr, *rtHistSRV[2] = {}, *rtSpSRV[2] = {}, *rtPrevNormalSRV = nullptr;
UINT rtDenW = 0, rtDenH = 0;
int rtHistCur = 0;
bool rtHaveHistory = false;
glm::vec4 rtPrevCam[4]{};
struct RtMotionDebugState {
    Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> previousNormals;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> previousView;
    std::array<glm::vec4, 4> camera{};
    UINT width = 0, height = 0;
    std::uint32_t tick = 0;
    bool valid = false;
    bool shaderFailed = false;
};
RtMotionDebugState rtMotionDebug;
std::string rtLightShaderCompiledFor;
ID3D11ShaderResourceView* rtDenoisedSRV = nullptr; // result of the last RunRtDenoise (a view into rtSpTex)
// Automatic reflections: raw pass + temporal history + a-trous ping-pong, the same filters as the light with their own textures.
ID3D11PixelShader* rtReflectPS = nullptr; std::string rtReflectShaderFor;
ID3D11PixelShader *rtHelperReflectPS = nullptr, *rtReflectBlurPS = nullptr;   // reflections traced by the DXR helper: reprojection + roughness blur
ID3D11PixelShader* rtReflectHistoryPS = nullptr;
ID3D11Texture2D *rtRfAuxTex = nullptr, *rtRfAuxHistTex[2] = {};   // ray length, roughness, player, frames
ID3D11RenderTargetView *rtRfAuxRTV = nullptr, *rtRfAuxHistRTV[2] = {};
ID3D11ShaderResourceView *rtRfAuxSRV = nullptr, *rtRfAuxHistSRV[2] = {};
void ReleaseRtReflectAux()
{
    SafeRelease(rtRfAuxSRV); SafeRelease(rtRfAuxRTV); SafeRelease(rtRfAuxTex);
    for (int i = 0; i < 2; ++i) { SafeRelease(rtRfAuxHistSRV[i]); SafeRelease(rtRfAuxHistRTV[i]); SafeRelease(rtRfAuxHistTex[i]); }
}
ID3D11Texture2D *rtRfRawTex = nullptr, *rtRfHistTex[2] = {}, *rtRfSpTex[2] = {};
ID3D11RenderTargetView *rtRfRawRTV = nullptr, *rtRfHistRTV[2] = {}, *rtRfSpRTV[2] = {};
ID3D11ShaderResourceView *rtRfRawSRV = nullptr, *rtRfHistSRV[2] = {}, *rtRfSpSRV[2] = {};
UINT rtRfW = 0, rtRfH = 0; int rtRfCur = 0; bool rtRfHave = false;
ID3D11ShaderResourceView* rtReflectSRV = nullptr;   // denoised reflections of the last RunRtDenoise (null when they were not run)
void ReleaseRtReflect()
{
    SafeRelease(rtReflectPS); rtReflectShaderFor.clear(); SafeRelease(rtHelperReflectPS); SafeRelease(rtReflectBlurPS); SafeRelease(rtReflectHistoryPS); ReleaseRtReflectAux();
    SafeRelease(rtRfRawSRV); SafeRelease(rtRfRawRTV); SafeRelease(rtRfRawTex);
    for (int i = 0; i < 2; ++i) { SafeRelease(rtRfHistSRV[i]); SafeRelease(rtRfHistRTV[i]); SafeRelease(rtRfHistTex[i]); SafeRelease(rtRfSpSRV[i]); SafeRelease(rtRfSpRTV[i]); SafeRelease(rtRfSpTex[i]); }
    rtRfW = rtRfH = 0; rtRfHave = false; rtReflectSRV = nullptr;
}

void ReleaseRtEmitters();   // RtEmitters.inl
void ReleaseRtExposure();
ID3D11Texture2D* rtOcclusionTex=nullptr;
ID3D11RenderTargetView* rtOcclusionRTV=nullptr;
ID3D11ShaderResourceView* rtOcclusionSRV=nullptr;
ID3D11ShaderResourceView* rtOcclusionField=nullptr;
ID3D11PixelShader* rtOcclusionPS=nullptr;
UINT rtOcclusionW=0,rtOcclusionH=0;
std::string rtOcclusionShaderSource;

void ReleaseRtOcclusion()
{
    rtOcclusionField=nullptr;
    SafeRelease(rtOcclusionTex); SafeRelease(rtOcclusionRTV); SafeRelease(rtOcclusionSRV); SafeRelease(rtOcclusionPS);
    rtOcclusionW=rtOcclusionH=0;
    rtOcclusionShaderSource.clear();
}

void ReleaseRtDenoise()
{
    ReleaseRtOcclusion();
    rtMotionDebug = {};
    SafeRelease(rtLightPS); SafeRelease(rtTemporalPS); SafeRelease(rtAtrousPS); SafeRelease(rtDenCbuf); SafeRelease(rtLinClamp);
    SafeRelease(rtRawSRV); SafeRelease(rtRawRTV); SafeRelease(rtRawTex);
    for (int i = 0; i < 2; ++i) {
        SafeRelease(rtHistSRV[i]); SafeRelease(rtHistRTV[i]); SafeRelease(rtHistTex[i]);
        SafeRelease(rtSpSRV[i]); SafeRelease(rtSpRTV[i]); SafeRelease(rtSpTex[i]);
    }
    SafeRelease(rtPrevNormalSRV); SafeRelease(rtPrevNormalTex);
    ReleaseRtReflect();
    ReleaseRtEmitters();
    ReleaseRtExposure();
    rtDenW = rtDenH = 0; rtHaveHistory = false; rtDenoisedSRV = nullptr; rtLightShaderCompiledFor.clear();
}

// The passes' pixel shaders, compiled on first use on the game's thread: several seconds each for the lighting entries, a
// stall at every start and after every shader change. They are kept on disk like the scene shaders (rt-shader-cache,
// "px-sm41-v1-<source hash>-<entry>.ps"; the same hash as LabShaderCachePath, with the entry), and the build fills the
// cache ahead (work\bo2-map-audit\precompile.ps1), so the game normally compiles nothing.
std::filesystem::path RtPixelCachePath(const char* source, std::size_t size, const char* entry)
{
    std::uint64_t hash = 14695981039346656037ull;
    for (std::size_t i = 0; i < size; ++i) {
        const unsigned char c = static_cast<unsigned char>(source[i]);
        if (c == '\r') continue;
        hash = (hash ^ c) * 1099511628211ull;
    }
    return PathUtils::GetModPath() / "rt-shader-cache" / std::format("px-sm41-v1-{:016x}-{}.ps", hash, entry);
}
bool CompileRtPixel(const char* source, std::size_t size, const char* name, const char* entry, ID3D11PixelShader** out)
{
    const auto path = RtPixelCachePath(source, size, entry);
    Microsoft::WRL::ComPtr<ID3DBlob> cached;
    if (ReadLabShaderCache(path, cached.GetAddressOf()) &&
        SUCCEEDED(device->CreatePixelShader(cached->GetBufferPointer(), cached->GetBufferSize(), nullptr, out)))
        return true;
    const auto started = GetTickCount64();
    ID3DBlob *code = nullptr, *errors = nullptr;
    if (FAILED(RtCompile(source, size, name, nullptr, nullptr, entry, "ps_4_1", D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors))) {
        if (errors) { LOG_ERROR("RT denoise shader {}: {}", entry, static_cast<const char*>(errors->GetBufferPointer())); errors->Release(); }
        return false;
    }
    LOG_INFO("RT shader {} compiled in {} ms (now cached)", entry, GetTickCount64() - started);
    SaveLabShaderCache(path, code);
    const bool ok = SUCCEEDED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, out));
    code->Release(); return ok;
}

bool MakeRtTarget(UINT w, UINT h, ID3D11Texture2D** tex, ID3D11RenderTargetView** rtv, ID3D11ShaderResourceView** srv)
{
    D3D11_TEXTURE2D_DESC td{}; td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (rtv ? D3D11_BIND_RENDER_TARGET : 0);
    if (FAILED(device->CreateTexture2D(&td, nullptr, tex))) return false;
    if (rtv && FAILED(device->CreateRenderTargetView(*tex, nullptr, rtv))) return false;
    return SUCCEEDED(device->CreateShaderResourceView(*tex, nullptr, srv));
}


bool MakeRtOcclusion(UINT w, UINT h)
{
    if (rtOcclusionShaderSource != labShaderSource) {
        ReleaseRtOcclusion();
        rtOcclusionShaderSource = labShaderSource;
        CompileRtPixel(labShaderSource.data(), labShaderSource.size(), "LabOcclusion", "psGtao", &rtOcclusionPS);
    }
    if (!rtOcclusionPS) return false;
    if (rtOcclusionW == w && rtOcclusionH == h) return rtOcclusionSRV != nullptr;
    SafeRelease(rtOcclusionRTV); SafeRelease(rtOcclusionSRV); SafeRelease(rtOcclusionTex);
    rtOcclusionW = w; rtOcclusionH = h;
    return MakeRtTarget(w, h, &rtOcclusionTex, &rtOcclusionRTV, &rtOcclusionSRV);
}

void DrawRtOcclusion(UINT w, UINT h)
{
    rtOcclusionField=nullptr;
    if (!(rtSettings.gtao || rtSettings.gtso || rtSettings.occlusionPreview) ||
        !MakeRtOcclusion((w+1)/2,(h+1)/2)) return;
    D3D11_VIEWPORT halfViewport{0,0,static_cast<float>(rtOcclusionW),static_cast<float>(rtOcclusionH),0,1};
    context->RSSetViewports(1,&halfViewport);
    context->OMSetRenderTargets(1,&rtOcclusionRTV,nullptr);
    context->PSSetShader(rtOcclusionPS,nullptr,0);
    context->Draw(3,0);
    context->OMSetRenderTargets(0,nullptr,nullptr);
    rtOcclusionField=rtOcclusionSRV;
}

struct RtOcclusionBinding {
    ID3D11ShaderResourceView* previous=nullptr;
    explicit RtOcclusionBinding(ID3D11ShaderResourceView* view) {
        context->PSGetShaderResources(42,1,&previous);
        context->PSSetShaderResources(42,1,&view);
    }
    ~RtOcclusionBinding() {
        context->PSSetShaderResources(42,1,&previous);
        SafeRelease(previous);
    }
};

bool DrawRtMotionDebug(UINT width, UINT height, const LabConstants& c)
{
    auto& motion = rtMotionDebug;
    if (!rtGbNormalSRV || !rtGbBumpSRV || motion.shaderFailed)
        return false;
    if (!motion.shader && !CompileRtPixel(RT_DENOISE_SHADER, sizeof(RT_DENOISE_SHADER) - 1,
                                         "RtMotionDebug", "motionDebugPS", motion.shader.GetAddressOf())) {
        motion.shaderFailed = true;
        return false;
    }
    if (!motion.constants) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(RtDenCb);
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&desc, nullptr, motion.constants.GetAddressOf())))
            return false;
    }
    if (!motion.previousView || motion.width != width || motion.height != height) {
        motion.valid = false;
        if (!MakeRtTarget(width, height, motion.previousNormals.ReleaseAndGetAddressOf(),
                          nullptr, motion.previousView.ReleaseAndGetAddressOf()))
            return false;
        motion.width = width;
        motion.height = height;
    }
    const std::array camera{c.eye, c.forward, c.left, c.up};
    const auto tick = Components::Playback::GetTimelineTick();
    const bool valid = motion.valid && tick >= motion.tick && tick - motion.tick <= 500 &&
        glm::distance(glm::vec3(c.eye), glm::vec3(motion.camera[0])) <= 150 &&
        glm::dot(glm::vec3(c.forward), glm::vec3(motion.camera[1])) >= 0.94f &&
        std::abs(c.forward.w - motion.camera[1].w) <= 0.10f;
    RtDenCb constants{};
    for (std::size_t i = 0; i < camera.size(); ++i) {
        constants.cur[i] = camera[i];
        constants.prev[i] = valid ? motion.camera[i] : camera[i];
    }
    constants.prm.y = valid ? 0.0f : 1.0f;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(motion.constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        motion.valid = false;
        return false;
    }
    std::memcpy(mapped.pData, &constants, sizeof(constants));
    context->Unmap(motion.constants.Get(), 0);
    ContextState state;
    state.Save();
    ID3D11Buffer* saved = nullptr;
    context->PSGetConstantBuffers(3, 1, &saved);
    auto* buffer = motion.constants.Get();
    context->PSSetConstantBuffers(3, 1, &buffer);
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(blurRasterizer);
    context->OMSetRenderTargets(1, &backBufferView, nullptr);
    const float blend[4]{};
    context->OMSetBlendState(opaqueBlendState, blend, 0xFFFFFFFF);
    context->OMSetDepthStencilState(blurDepthState, 0);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->GSSetShader(nullptr, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->VSSetShader(labVS, nullptr, 0);
    context->PSSetShader(motion.shader.Get(), nullptr, 0);
    ID3D11ShaderResourceView* views[]{rtGbNormalSRV, valid ? motion.previousView.Get() : nullptr, rtGbBumpSRV};
    context->PSSetShaderResources(2, 3, views);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* empty[3]{};
    context->PSSetShaderResources(2, 3, empty);
    context->CopyResource(motion.previousNormals.Get(), rtGbNormalTex);
    context->PSSetConstantBuffers(3, 1, &saved);
    SafeRelease(saved);
    state.Restore();
    motion.camera = camera;
    motion.tick = tick;
    motion.valid = true;
    return true;
}

bool MakeRtDenoiseResources(UINT w, UINT h)
{
    if (!rtTemporalPS) {
        if (!CompileRtPixel(RT_DENOISE_SHADER, sizeof(RT_DENOISE_SHADER) - 1, "RtDenoise", "temporalPS", &rtTemporalPS)
            || !CompileRtPixel(RT_DENOISE_SHADER, sizeof(RT_DENOISE_SHADER) - 1, "RtDenoise", "atrousPS", &rtAtrousPS)) { ReleaseRtDenoise(); return false; }
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = sizeof(RtDenCb); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.ComparisonFunc = D3D11_COMPARISON_NEVER; sd.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateBuffer(&bd, nullptr, &rtDenCbuf)) || FAILED(device->CreateSamplerState(&sd, &rtLinClamp))) { ReleaseRtDenoise(); return false; }
    }
    // the lighting pass is the lab shader's second entry point; recompile if the lab shader source was hot-reloaded
    if (!rtLightPS || rtLightShaderCompiledFor != labShaderSource) {
        SafeRelease(rtLightPS);
        if (!CompileRtPixel(labShaderSource.data(), labShaderSource.size(), "LabLight", "psLight", &rtLightPS)) return false;
        rtLightShaderCompiledFor = labShaderSource;
    }
    if (rtRawTex && rtDenW == w && rtDenH == h) return true;
    SafeRelease(rtRawSRV); SafeRelease(rtRawRTV); SafeRelease(rtRawTex);
    for (int i = 0; i < 2; ++i) { SafeRelease(rtHistSRV[i]); SafeRelease(rtHistRTV[i]); SafeRelease(rtHistTex[i]); SafeRelease(rtSpSRV[i]); SafeRelease(rtSpRTV[i]); SafeRelease(rtSpTex[i]); }
    SafeRelease(rtPrevNormalSRV); SafeRelease(rtPrevNormalTex);
    bool ok = MakeRtTarget(w, h, &rtRawTex, &rtRawRTV, &rtRawSRV) && MakeRtTarget(w, h, &rtPrevNormalTex, nullptr, &rtPrevNormalSRV);
    for (int i = 0; i < 2 && ok; ++i) ok = MakeRtTarget(w, h, &rtHistTex[i], &rtHistRTV[i], &rtHistSRV[i]) && MakeRtTarget(w, h, &rtSpTex[i], &rtSpRTV[i], &rtSpSRV[i]);
    if (!ok) { ReleaseRtDenoise(); return false; }
    rtDenW = w; rtDenH = h; rtHaveHistory = false; return true;
}

bool MakeRtReflectResources(UINT w, UINT h)
{
    if (!rtReflectPS || rtReflectShaderFor != labShaderSource) {   // the raw reflection pass is the lab shader's psReflect entry point
        SafeRelease(rtReflectPS);
        if (!CompileRtPixel(labShaderSource.data(), labShaderSource.size(), "LabReflect", "psReflect", &rtReflectPS)) return false;
        SafeRelease(rtHelperReflectPS);
        if (!CompileRtPixel(labShaderSource.data(), labShaderSource.size(), "LabHelperReflect", "psHelperReflect", &rtHelperReflectPS)) return false;
        rtReflectShaderFor = labShaderSource;
    }
    if (!rtReflectBlurPS && !CompileRtPixel(RT_DENOISE_SHADER, sizeof(RT_DENOISE_SHADER) - 1, "RtDenoise", "reflectBlurPS", &rtReflectBlurPS)) return false;
    if (!rtReflectHistoryPS && !CompileRtPixel(RT_DENOISE_SHADER, sizeof(RT_DENOISE_SHADER) - 1, "RtDenoise", "reflectHistoryPS", &rtReflectHistoryPS)) return false;
    if (rtRfRawTex && rtRfW == w && rtRfH == h) return true;
    ReleaseRtReflectAux();
    SafeRelease(rtRfRawSRV); SafeRelease(rtRfRawRTV); SafeRelease(rtRfRawTex);
    for (int i = 0; i < 2; ++i) { SafeRelease(rtRfHistSRV[i]); SafeRelease(rtRfHistRTV[i]); SafeRelease(rtRfHistTex[i]); SafeRelease(rtRfSpSRV[i]); SafeRelease(rtRfSpRTV[i]); SafeRelease(rtRfSpTex[i]); }
    bool ok = MakeRtTarget(w, h, &rtRfRawTex, &rtRfRawRTV, &rtRfRawSRV) && MakeRtTarget(w, h, &rtRfAuxTex, &rtRfAuxRTV, &rtRfAuxSRV);
    for (int i = 0; i < 2 && ok; ++i) ok = MakeRtTarget(w, h, &rtRfAuxHistTex[i], &rtRfAuxHistRTV[i], &rtRfAuxHistSRV[i]);
    for (int i = 0; i < 2 && ok; ++i) ok = MakeRtTarget(w, h, &rtRfHistTex[i], &rtRfHistRTV[i], &rtRfHistSRV[i]) && MakeRtTarget(w, h, &rtRfSpTex[i], &rtRfSpRTV[i], &rtRfSpSRV[i]);
    if (!ok) { ReleaseRtReflect(); return false; }
    rtRfW = w; rtRfH = h; rtRfHave = false; return true;
}

// Debug: read one pixel (x,y) of an RGBA16F texture back to the CPU and log it.
float RtHalf(std::uint16_t h)
{
    const std::uint32_t sign = (h & 0x8000u) << 16, exp = (h >> 10) & 0x1f, mant = h & 0x3ff; std::uint32_t bits;
    if (exp == 0) bits = sign | (mant ? 0 : 0); else if (exp == 31) bits = sign | 0x7f800000u | (mant << 13); else bits = sign | ((exp + 127 - 15) << 23) | (mant << 13);
    float f; std::memcpy(&f, &bits, 4); return exp == 0 ? 0.0f : f;
}
void RtProbe(ID3D11Texture2D* tex, UINT x, UINT y, const char* tag)
{
    static ID3D11Texture2D* staging = nullptr;
    if (!staging) {
        D3D11_TEXTURE2D_DESC td{}; td.Width = 1; td.Height = 1; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1; td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &staging))) return;
    }
    D3D11_BOX box{x, y, 0, x + 1, y + 1, 1}; context->CopySubresourceRegion(staging, 0, 0, 0, 0, tex, 0, &box);
    D3D11_MAPPED_SUBRESOURCE m{}; if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &m))) return;
    const auto* h = static_cast<const std::uint16_t*>(m.pData);
    LOG_INFO("RT probe {} ({},{}): {:.4f} {:.4f} {:.4f} {:.4f}", tag, x, y, RtHalf(h[0]), RtHalf(h[1]), RtHalf(h[2]), RtHalf(h[3]));
    context->Unmap(staging, 0);
}

#include "RtHelper.inl"
#include "RtExposure.inl"

// Runs: light pass -> temporal -> a-trous x3. 'c' is this frame's lab constants (camera in the first four vec4).
// 'views' are the lab pass's SRVs t0..t9 (depth, BVH, G-buffer, material table already in place).
bool RunRtDenoise(UINT w, UINT h, const LabConstants& c, ID3D11ShaderResourceView* const* labViews, UINT labViewCount)
{
    static bool loggedFail = false, loggedOk = false;
    if (!MakeRtDenoiseResources(w, h) || !rtGbNormalSRV) { if (!loggedFail) { loggedFail = true; LOG_ERROR("RT denoise: resources failed (normalSrv {}, rawTex {}, light PS {}, temporal PS {})", rtGbNormalSRV != nullptr, rtRawTex != nullptr, rtLightPS != nullptr, rtTemporalPS != nullptr); } return false; }
    rtOcclusionField=nullptr;
    RtWorldLookBinding worldMaterials;
    struct GlassBinding {   // the glass layer (t19): light and reflection passes look behind map surfaces the user made glass
        ID3D11ShaderResourceView* previous = nullptr;
        GlassBinding() { context->PSGetShaderResources(19, 1, &previous); context->PSSetShaderResources(19, 1, &rtGbGlassSRV); }
        ~GlassBinding() { context->PSSetShaderResources(19, 1, &previous); SafeRelease(previous); }
    } glassLayer;
    RtHelperUpdate(c, w, h);   // external DXR helper: publishes the camera, picks its newest finished light texture
    ContextState state; state.Save();
    ID3D11Buffer *oldPS1 = nullptr, *oldPS3 = nullptr, *oldPS4 = nullptr; ID3D11SamplerState* oldS3 = nullptr;
    context->PSGetConstantBuffers(1, 1, &oldPS1); context->PSGetConstantBuffers(3, 1, &oldPS3); context->PSGetConstantBuffers(4, 1, &oldPS4); context->PSGetSamplers(3, 1, &oldS3);
    D3D11_VIEWPORT vp{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1}; context->RSSetViewports(1, &vp); context->RSSetState(blurRasterizer);
    SetOpaqueBlending(nullptr, nullptr); context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff); context->OMSetDepthStencilState(blurDepthState, 0);
    context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(labVS, nullptr, 0); context->GSSetShader(nullptr, nullptr, 0); context->HSSetShader(nullptr, nullptr, 0); context->DSSetShader(nullptr, nullptr, 0);
    ID3D11ShaderResourceView* none[16]{};
    if (rtHelperActive) RtEmittersUpdate(c, w, h);   // glowing surfaces -> live colours -> the helper's light list
    if (rtHelperActive && rtHelperPath) {   // the helper drew the finished picture: no light or reflection passes of our own
        rtHaveHistory = false; rtRfHave = false;
        context->PSSetConstantBuffers(1, 1, &oldPS1); context->PSSetConstantBuffers(3, 1, &oldPS3); context->PSSetConstantBuffers(4, 1, &oldPS4); context->PSSetSamplers(3, 1, &oldS3);
        SafeRelease(oldPS1); SafeRelease(oldPS3); SafeRelease(oldPS4); SafeRelease(oldS3);
        state.Restore();
        return false;
    }
    if (rtHelperActive) RtActorSmoothPass(w, h);   // (v714) mixes the helper's newest trace into the smoothed light of the players (RtHelper.inl)
    ID3D11SamplerState* oldS4 = nullptr;
    context->PSGetSamplers(4, 1, &oldS4);
    context->PSSetSamplers(4, 1, &rtEnvironmentSampler);   // the light pass samples the HDRI (t14 comes from labViews)
    // 1. raw light
    ID3D11SamplerState* samplers[2] = {pointSampler, labShadowSampler}; context->PSSetSamplers(0, 2, samplers);
    context->PSSetConstantBuffers(0, 1, &labBuffer); context->PSSetConstantBuffers(1, 1, &rtParamBuffer);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    context->PSSetShaderResources(0, labViewCount, labViews);
    DrawRtOcclusion(w,h);
    context->RSSetViewports(1,&vp);
    const RtOcclusionBinding occlusion(rtOcclusionField);
    if (rtHelperActive) { context->PSSetShaderResources(13, 1, &rtHelperCurrent); context->PSSetConstantBuffers(4, 1, &rtHelperCb); }
    context->OMSetRenderTargets(1, &rtRawRTV, nullptr); context->PSSetShader(rtHelperActive ? rtHelperPS : rtLightPS, nullptr, 0); context->Draw(3, 0);
    static int probeRuns = 0; const bool probe = probeRuns < 3; if (probe) { ++probeRuns; context->OMSetRenderTargets(0, nullptr, nullptr); RtProbe(rtRawTex, w / 2, h * 3 / 4, "raw floor"); RtProbe(rtRawTex, w / 2, h / 2, "raw mid"); RtProbe(rtGbNormalTex, w / 2, h * 3 / 4, "gbuffer normal floor"); }
    context->PSSetShaderResources(0, 16, none);
    context->PSSetSamplers(4, 1, &oldS4);
    SafeRelease(oldS4);
    // 2. temporal accumulation
    static std::uint32_t previousTick=0;
    const auto tick=Components::Playback::GetTimelineTick();
    const bool cut=rtHaveHistory && (tick<previousTick || tick-previousTick>500 ||
        glm::distance(glm::vec3(c.eye),glm::vec3(rtPrevCam[0]))>150 ||
        glm::dot(glm::vec3(c.forward),glm::vec3(rtPrevCam[1]))<0.94f ||
        std::abs(c.forward.w-rtPrevCam[1].w)>0.10f);
    previousTick=tick;
    if(cut) { rtHaveHistory=false; rtRfHave=false; }
    RtDenCb cb{};
    for (int i = 0; i < 4; ++i) { cb.cur[i] = (&c.eye)[i]; cb.prev[i] = rtHaveHistory ? rtPrevCam[i] : (&c.eye)[i]; }
    // the helper's direct light is noise-free: keep only a short history and clamp it (no trails in motion); the in-game tracer needs the long one
    // (a time-lapse: half the history while the sun and sky move, as the helper's probes do, rtLightChangeBoost)
    cb.prm = glm::vec4(1, rtHaveHistory ? 0.0f : 1.0f, rtHelperActive ? (rtLightChangeBoost > 0.3f ? 3.0f : 6.0f) : (rtLightChangeBoost > 0.3f ? 12.0f : 32.0f), rtHelperActive ? 1.0f : 0.0f);
    D3D11_MAPPED_SUBRESOURCE m{};
    auto upload = [&](float step) { cb.prm.x = step; if (SUCCEEDED(context->Map(rtDenCbuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { std::memcpy(m.pData, &cb, sizeof(cb)); context->Unmap(rtDenCbuf, 0); } };
    context->PSSetConstantBuffers(3, 1, &rtDenCbuf); context->PSSetSamplers(3, 1, &rtLinClamp);
    const int prevIdx = 1 - rtHistCur;
    upload(1);
    ID3D11ShaderResourceView* tv[4] = {rtRawSRV, rtHistSRV[prevIdx], rtGbNormalSRV, rtPrevNormalSRV};
    context->OMSetRenderTargets(0, nullptr, nullptr); // unbind the previous output first: a texture bound as RTV and SRV reads as null
    context->PSSetShaderResources(0, 4, tv); context->OMSetRenderTargets(1, &rtHistRTV[rtHistCur], nullptr);
    context->PSSetShader(rtTemporalPS, nullptr, 0); context->Draw(3, 0); context->PSSetShaderResources(0, 16, none);
    // 3. spatial filter, three passes with growing step
    ID3D11ShaderResourceView* input = rtHistSRV[rtHistCur]; int out = 0;
    const float steps[3] = {1, 2, 4};
    for (int pass = 0; pass < 3; ++pass) {
        upload(steps[pass]);
        ID3D11ShaderResourceView* sv[3] = {input, nullptr, rtGbNormalSRV};
        context->OMSetRenderTargets(0, nullptr, nullptr);
        context->PSSetShaderResources(0, 3, sv); context->OMSetRenderTargets(1, &rtSpRTV[out], nullptr);
        context->PSSetShader(rtAtrousPS, nullptr, 0); context->Draw(3, 0); context->PSSetShaderResources(0, 16, none);
        if (probe) { context->OMSetRenderTargets(0, nullptr, nullptr); RtProbe(rtSpTex[out], w / 2, h * 3 / 4, pass == 0 ? "atrous pass 1" : (pass == 1 ? "atrous pass 2" : "atrous pass 3")); RtProbe(rtSpTex[out], w / 2, h / 2, "atrous mid"); }
        input = rtSpSRV[out]; out = 1 - out;
    }
    rtDenoisedSRV = input;
    UpdateRtExposure(input, vp);
    if (probe) { context->OMSetRenderTargets(0, nullptr, nullptr); RtProbe(rtHistTex[rtHistCur], w / 2, h * 3 / 4, "temporal floor"); RtProbe(rtSpTex[1 - out], w / 2, h * 3 / 4, "denoised floor"); }
    context->OMSetRenderTargets(0, nullptr, nullptr);
    // 4. automatic reflections: own raw pass (psReflect), the same temporal + a-trous filters, separate history
    rtReflectSRV = nullptr;
    const bool measureReflections = rtSettings.autoReflect > 0.001f && rtGbPropsSRV;
    if (measureReflections) labReflectionTimer.Start();
    if (rtHelperActive && rtSettings.autoReflect > 0.001f && rtGbPropsSRV && MakeRtReflectResources(w, h)) {
        // the helper already traced the mirror rays: reproject them, optionally keep them over frames, then blur by roughness.
        ID3D11ShaderResourceView *rv[19]{}, *noneAll[19]{};
        for (UINT i = 0; i < labViewCount && i < 15; ++i) rv[i] = labViews[i];
        rv[0] = blurFrameView; rv[10] = rtDenoisedSRV; rv[13] = rtHelperCurrent; rv[14] = rtEnvironmentView; rv[15] = rtHelperCurrent; rv[16] = rtGbPropsSRV; rv[18] = rtGbBumpSRV;
        ID3D11SamplerState* envSamplers = nullptr; context->PSGetSamplers(4, 1, &envSamplers); context->PSSetSamplers(4, 1, &rtEnvironmentSampler);
        context->PSSetConstantBuffers(0, 1, &labBuffer); context->PSSetConstantBuffers(1, 1, &rtParamBuffer); context->PSSetConstantBuffers(4, 1, &rtHelperCb);
        context->PSSetShaderResources(0, 19, rv);
        ID3D11ShaderResourceView* oldFxGlow = nullptr;
        context->PSGetShaderResources(36, 1, &oldFxGlow);
        const bool reflectEffects = rtSettings.keepEffects && fxOnlyLayer && fxFrameViews[0];
        auto* reflectGlow = reflectEffects ? fxGlowView : nullptr;
        context->PSSetShaderResources(21, 3, reflectEffects ? fxFrameViews : noneAll);
        context->PSSetShaderResources(36, 1, &reflectGlow);
        ID3D11ShaderResourceView* oldAdditiveDepth = nullptr;
        context->PSGetShaderResources(43, 1, &oldAdditiveDepth);
        auto* additiveDepth = reflectGlow ? fxLayer.depthView[fxLegacyDepth ? 0 : 1] : nullptr;
        context->PSSetShaderResources(43, 1, &additiveDepth);
        ID3D11RenderTargetView* traced[2] = {rtRfRawRTV, rtRfAuxRTV};
        ID3D11ShaderResourceView* oldLed[2]{};
        context->PSGetShaderResources(25, 2, oldLed);
        ID3D11ShaderResourceView* ledViews[2] = {RtOriginalLedView(), rtLedOverlayReady ? rtLedOverlaySRV : nullptr};
        context->PSSetShaderResources(25, 2, ledViews);
        {   const RtLedShaderBinding ledPanels(rtWrapSampler);
            context->OMSetRenderTargets(2, traced, nullptr); context->PSSetShader(rtHelperReflectPS, nullptr, 0); context->Draw(3, 0); }
        context->PSSetShaderResources(25, 2, oldLed);
        for (auto*& view : oldLed) SafeRelease(view);
        context->PSSetShaderResources(36, 1, &oldFxGlow);
        SafeRelease(oldFxGlow);
        context->PSSetShaderResources(43, 1, &oldAdditiveDepth);
        SafeRelease(oldAdditiveDepth);
        context->OMSetRenderTargets(0, nullptr, nullptr); context->PSSetShaderResources(0, 19, noneAll); context->PSSetShaderResources(21, 3, noneAll);
        context->PSSetSamplers(4, 1, &envSamplers); SafeRelease(envSamplers);
        context->PSSetConstantBuffers(3, 1, &rtDenCbuf);
        ID3D11ShaderResourceView* rin = rtRfRawSRV; int rout = 0;
        const bool useReflectionHistory = rtSettings.stableReflections || rtSettings.reflectHistory;
        if (useReflectionHistory) {   // accumulate raw samples before the spatial blur
            const float frames = rtSettings.reflectHistory ? rtSettings.reflectFrames : 3.0f;
            const float clampWidth = rtSettings.reflectHistory ? rtSettings.reflectClamp : 0.8f;
            cb.prm = glm::vec4(1, (rtRfHave && rtHaveHistory) ? 0.0f : 1.0f, frames, clampWidth);
            upload(1);
            const int before = 1 - rtRfCur;
            ID3D11ShaderResourceView* hv[8] = {rtRfRawSRV, rtRfHistSRV[before], rtGbNormalSRV, rtPrevNormalSRV, nullptr, nullptr, rtRfAuxSRV, rtRfAuxHistSRV[before]};
            ID3D11RenderTargetView* kept[2] = {rtRfHistRTV[rtRfCur], rtRfAuxHistRTV[rtRfCur]};
            context->PSSetShaderResources(0, 8, hv); context->OMSetRenderTargets(2, kept, nullptr);
            context->PSSetShader(rtReflectHistoryPS, nullptr, 0); context->Draw(3, 0);
            context->OMSetRenderTargets(0, nullptr, nullptr); context->PSSetShaderResources(0, 16, none);
            rin = rtRfHistSRV[rtRfCur]; rtRfCur = before;
        }
        const float reach[5] = {1, 2, 5, 11, 22};   // widening steps without gaps; each is scaled by the surface's roughness
        for (int pass = 0; pass < 5; ++pass) {
            upload(reach[pass]);
            ID3D11ShaderResourceView* sv[6] = {rin, nullptr, rtGbNormalSRV, nullptr, rtGbPropsSRV, rtGbBumpSRV};
            context->OMSetRenderTargets(0, nullptr, nullptr);
            context->PSSetShaderResources(0, 6, sv); context->OMSetRenderTargets(1, &rtRfSpRTV[rout], nullptr);
            context->PSSetShader(rtReflectBlurPS, nullptr, 0); context->Draw(3, 0); context->PSSetShaderResources(0, 16, none);
            rin = rtRfSpSRV[rout]; rout = 1 - rout;
        }
        context->OMSetRenderTargets(0, nullptr, nullptr);
        rtReflectSRV = rin; rtRfHave = useReflectionHistory;
    } else if (rtSettings.autoReflect > 0.001f && rtGbPropsSRV && rtHitTextures && rtUvSRV && MakeRtReflectResources(w, h)) {
        ID3D11ShaderResourceView* rv[17]{};
        for (UINT i = 0; i < labViewCount && i < 15; ++i) rv[i] = labViews[i];
        rv[0] = blurFrameView;
        ID3D11ShaderResourceView* oldLedOverlay = nullptr;
        context->PSGetShaderResources(26, 1, &oldLedOverlay);
        ID3D11ShaderResourceView* ledOverlay = rtLedOverlayReady ? rtLedOverlaySRV : nullptr;
        context->PSSetShaderResources(26, 1, &ledOverlay);
        rv[11] = rtHitTextures; rv[12] = rtUvSRV; rv[13] = rtMapLightSRV; rv[16] = rtGbPropsSRV;   // the light pass leaves these empty; the reflection rays hit textured surfaces
        ID3D11SamplerState *rs2 = nullptr, *rs4 = nullptr; context->PSGetSamplers(2, 1, &rs2); context->PSGetSamplers(4, 1, &rs4);
        context->PSSetSamplers(2, 1, &rtWrapSampler); context->PSSetSamplers(4, 1, &rtEnvironmentSampler);
        context->PSSetConstantBuffers(0, 1, &labBuffer); context->PSSetConstantBuffers(1, 1, &rtParamBuffer);
        context->PSSetShaderResources(0, 17, rv);
        context->OMSetRenderTargets(1, &rtRfRawRTV, nullptr); context->PSSetShader(rtReflectPS, nullptr, 0); context->Draw(3, 0);
        context->PSSetShaderResources(26, 1, &oldLedOverlay);
        SafeRelease(oldLedOverlay);
        context->OMSetRenderTargets(0, nullptr, nullptr); context->PSSetShaderResources(0, 17, none);
        context->PSSetSamplers(2, 1, &rs2); context->PSSetSamplers(4, 1, &rs4); SafeRelease(rs2); SafeRelease(rs4);
        context->PSSetConstantBuffers(3, 1, &rtDenCbuf); context->PSSetSamplers(3, 1, &rtLinClamp);
        cb.prm.y = (rtRfHave && rtHaveHistory) ? 0.0f : 1.0f;
        cb.prm.z = 12.0f; cb.prm.w = 0.0f;   // reflections move differently from their surface: shorter history than before to limit trails
        const int rfPrev = 1 - rtRfCur;
        upload(1);
        ID3D11ShaderResourceView* rtv4[4] = {rtRfRawSRV, rtRfHistSRV[rfPrev], rtGbNormalSRV, rtPrevNormalSRV};
        context->PSSetShaderResources(0, 4, rtv4); context->OMSetRenderTargets(1, &rtRfHistRTV[rtRfCur], nullptr);
        context->PSSetShader(rtTemporalPS, nullptr, 0); context->Draw(3, 0); context->PSSetShaderResources(0, 16, none);
        ID3D11ShaderResourceView* rin = rtRfHistSRV[rtRfCur]; int rout = 0;
        for (int pass = 0; pass < 3; ++pass) {
            upload(steps[pass]);
            ID3D11ShaderResourceView* sv[3] = {rin, nullptr, rtGbNormalSRV};
            context->OMSetRenderTargets(0, nullptr, nullptr);
            context->PSSetShaderResources(0, 3, sv); context->OMSetRenderTargets(1, &rtRfSpRTV[rout], nullptr);
            context->PSSetShader(rtAtrousPS, nullptr, 0); context->Draw(3, 0); context->PSSetShaderResources(0, 16, none);
            rin = rtRfSpSRV[rout]; rout = 1 - rout;
        }
        context->OMSetRenderTargets(0, nullptr, nullptr);
        rtReflectSRV = rin; rtRfCur = 1 - rtRfCur; rtRfHave = true;
    } else rtRfHave = false;
    if (measureReflections) labReflectionTimer.Stop();
    // history bookkeeping: this frame's normals and camera become next frame's "previous"
    ID3D11Resource *src = nullptr; rtGbNormalSRV->GetResource(&src);
    if (src) { context->CopyResource(rtPrevNormalTex, src); src->Release(); }
    for (int i = 0; i < 4; ++i) rtPrevCam[i] = (&c.eye)[i];
    if (!loggedOk) { loggedOk = true; LOG_INFO("RT denoise: first frame ran at {}x{}", w, h); }
    rtHaveHistory = true; rtHistCur = 1 - rtHistCur;
    context->PSSetConstantBuffers(1, 1, &oldPS1); context->PSSetConstantBuffers(3, 1, &oldPS3); context->PSSetConstantBuffers(4, 1, &oldPS4); context->PSSetSamplers(3, 1, &oldS3);
    SafeRelease(oldPS1); SafeRelease(oldPS3); SafeRelease(oldPS4); SafeRelease(oldS3);
    state.Restore();
    return true;
}
