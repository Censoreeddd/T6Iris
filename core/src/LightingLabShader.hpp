#pragma once
// Prototype: depth-limited single scattering and optional diffuse overlay.
// Shadow maps use actual static world geometry. Material albedo and animated casters
// are not integrated yet; the optional surface term remains a diagnostic overlay.
inline constexpr char LIGHTING_LAB_SHADER[] = R"HLSL(
struct Light { float4 positionRadius; float4 directionOuter; float4 colorInner; float4x4 worldToShadow; float4 shadow; };
cbuffer Lab : register(b0) {
    float4 eye; float4 forwardAxis; float4 leftAxis; float4 upAxis;
    float4 fog; // density, scattering gain, max distance, steps
    float4 options; // light count, depth mode (0 linear, 1 normal Z, 2 reversed Z), zNear, diagnostic
    float4 look; // ambient fog, surface overlay, anisotropy, padding
    float4 medium; // noise amount, world-space scale, height falloff, reference height
    float4 reflection; // global strength, native depth offset, max ray distance, unused
    Light lights[8];
};
Texture2D<float4> image : register(t0);
Texture2D<float> depthTexture : register(t1);
Texture2DMS<float> depthMS : register(t3);
Texture2DArray<float> shadowTexture : register(t2);
Texture2D<float4> receiverMask : register(t4);
SamplerState pointClamp : register(s0);
SamplerComparisonState shadowSampler : register(s1);
cbuffer ShadowDraw : register(b13) { float4x4 casterWorldToClip; };
float4 shadowVS(float3 position : POSITION) : SV_POSITION { return mul(casterWorldToClip,float4(position,1)); }
struct VOut { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
VOut vs(uint id : SV_VertexID) {
    VOut o; o.uv=float2((id<<1)&2,id&2);
    o.position=float4(o.uv*float2(2,-2)+float2(-1,1),0,1); return o;
}
float hardwareDistance(float z,float mode) {
    return options.z / max(mode < 1.5 ? 1-z : z-reflection.y,0.000001);
}
float depthAt(float2 uv) {
    uv=clamp(uv,0.5/float2(eye.w,upAxis.w),1-0.5/float2(eye.w,upAxis.w));
    float mode=options.y;
    float z=mode>=3 ? depthMS.Load(int2(uv*float2(eye.w,upAxis.w)),0) : depthTexture.SampleLevel(pointClamp,uv,0);
    if(mode>=3)mode-=3;
    if(mode < 0.5) return z > 0 ? z : fog.z;
    return hardwareDistance(z,mode);
}
float3 rayAt(float2 uv) {
    return forwardAxis.xyz - leftAxis.xyz*((uv.x*2-1)*forwardAxis.w)
        + upAxis.xyz*((1-uv.y*2)*leftAxis.w);
}
// How far the game's depth may differ from our G-buffer's and still be the same surface: tight, so a can lying on a bin
// (or a foot on a floor) is not painted over by what is under it; looser far away (the game uses simpler models there)
// and on surfaces seen edge-on (one pixel spans more depth).
float surfaceTolerance(float z,float3 n,float2 uv) {
    float slope=z*(2*leftAxis.w/upAxis.w)/max(abs(dot(n,normalize(rayAt(uv)))),0.08);
    return 0.25+z*0.006+min(slope,14)*1.2;
}
float3 illumination(float3 p, Light l, out float3 toLight) {
    float3 delta=l.positionRadius.xyz-p;
    float distance=length(delta); toLight=delta/max(distance,0.001);
    float attenuation=saturate(1-distance/max(l.positionRadius.w,0.001));
    attenuation*=attenuation;
    if(l.directionOuter.w > -0.999) {
        float c=dot(-toLight,l.directionOuter.xyz);
        attenuation*=smoothstep(l.directionOuter.w,max(l.colorInner.w,l.directionOuter.w+0.0001),c);
    }
    float visibility=1;
    if(l.shadow.x >= 0 && attenuation > 0) {
        float4 q=mul(l.worldToShadow,float4(p,1));
        float3 ndc=q.xyz/max(q.w,0.00001);
        float2 uv=ndc.xy*float2(0.5,-0.5)+0.5;
        if(q.w>0 && all(uv>=0) && all(uv<=1) && ndc.z>0 && ndc.z<1) {
            visibility=0;
            [unroll] for(int y=-1;y<=1;y++) [unroll] for(int x=-1;x<=1;x++)
                visibility+=shadowTexture.SampleCmpLevelZero(shadowSampler,float3(uv+float2(x,y)*l.shadow.y,l.shadow.x),ndc.z-l.shadow.z);
            visibility/=9;
        }
    }
    return max(l.colorInner.rgb,0)*attenuation*visibility;
}
float phaseHG(float cosine) {
    float g=look.z;
    return (1-g*g)/max(pow(max(1+g*g-2*g*cosine,0.001),1.5),0.001);
}
float hash3(float3 p) { p=frac(p*0.1031); p+=dot(p,p.yzx+33.33); return frac((p.x+p.y)*p.z); }
float noise3(float3 p) {
    float3 cell=floor(p), f=frac(p); f=f*f*(3-2*f);
    return lerp(lerp(lerp(hash3(cell),hash3(cell+float3(1,0,0)),f.x),lerp(hash3(cell+float3(0,1,0)),hash3(cell+float3(1,1,0)),f.x),f.y),
        lerp(lerp(hash3(cell+float3(0,0,1)),hash3(cell+float3(1,0,1)),f.x),lerp(hash3(cell+float3(0,1,1)),hash3(cell+1),f.x),f.y),f.z);
}
float densityAt(float3 p) {
    float3 q=p*medium.y;
    float n=0.5;
    if(medium.x>0) n=(noise3(q)*0.65+noise3(q*2.03+17)*0.35);
    return fog.x*lerp(1,smoothstep(0.15,0.85,n)*2,medium.x)
        *exp(clamp(-(p.z-medium.w)*medium.z,-4,4));
}
float3 positionAt(float2 uv) { return eye.xyz+rayAt(uv)*depthAt(uv); }
struct ReceiverOut { float4 position:SV_POSITION; float3 world:TEXCOORD0; };
cbuffer ReceiverDraw : register(b12) { float4 receiverProperties; };
ReceiverOut receiverVS(float3 p:POSITION) {
    ReceiverOut o;float3 v=p-eye.xyz;float z=dot(v,forwardAxis.xyz);
    o.position=float4(-dot(v,leftAxis.xyz)/forwardAxis.w,dot(v,upAxis.xyz)/leftAxis.w,z*0.5,z);
    o.world=p;return o;
}
float4 receiverPS(ReceiverOut input):SV_Target {
    float2 uv=input.position.xy/float2(eye.w,upAxis.w);
    float z=dot(input.world-eye.xyz,forwardAxis.xyz),sceneZ=depthAt(uv);
    // Match native scene visibility, so receivers cannot paint through foreground geometry.
    clip(max(2.0,sceneZ*0.01)-abs(z-sceneZ));
    return receiverProperties;
}
// Average consistent slopes on the same surface. A silhouette or hard edge
// keeps the shorter one-sided slope, so its neighbour cannot tilt the normal.
float3 smoothDepthSlope(float3 a,float3 b) {
    float aa=dot(a,a), bb=dot(b,b);
    if(aa<1e-12) return b;
    if(bb<1e-12) return a;
    float agreement=dot(a,b)*rsqrt(aa*bb);
    float ratio=min(aa,bb)/max(aa,bb);
    float share=0.5*smoothstep(0.86,0.99,agreement)*smoothstep(0.17,0.72,ratio);
    return aa<bb ? lerp(a,b,share) : lerp(b,a,share);
}
float3 facingDepthNormal(float3 area,float3 toward) {
    float area2=dot(area,area);
    if(area2<=1e-12) return toward;
    float3 n=area*rsqrt(area2);
    return dot(n,toward)<0 ? -n : n;
}
float3 surfaceNormal(float2 uv,float3 p) {
    float2 texel=1/float2(eye.w,upAxis.w);
    float3 a=positionAt(uv+float2(texel.x,0))-p, b=p-positionAt(uv-float2(texel.x,0));
    float3 c=positionAt(uv+float2(0,texel.y))-p, d=p-positionAt(uv-float2(0,texel.y));
    return facingDepthNormal(cross(smoothDepthSlope(a,b),smoothDepthSlope(c,d)),normalize(eye.xyz-p));
}
float2 projectWorld(float3 p,out float z) {
    float3 v=p-eye.xyz; z=dot(v,forwardAxis.xyz);
    return float2(0.5-0.5*dot(v,leftAxis.xyz)/(z*forwardAxis.w),0.5-0.5*dot(v,upAxis.xyz)/(z*leftAxis.w));
}
float3 screenReflection(float3 p,float3 rd,float3 n,float3 scene,float2 material) {
    float mask=material.x,roughness=material.y;
    if(reflection.x<=0 || mask<=0) return scene;
    float3 direction=reflect(rd,n), start=p+n*2;
    float previous=2, stride=reflection.z/64;
    [loop] for(uint i=1;i<=64;i++) {
        float t=2+i*stride, z; float2 hitUV=projectWorld(start+direction*t,z);
        if(z<=options.z || any(hitUV<=0) || any(hitUV>=1)) break;
        float gap=z-depthAt(hitUV);
        if(gap>0 && gap<max(8,stride*2)) {
            float lo=previous,hi=t;
            [unroll] for(uint j=0;j<5;j++) {
                float mid=(lo+hi)*0.5,mz;float2 mu=projectWorld(start+direction*mid,mz);
                if(mz>depthAt(mu))hi=mid;else lo=mid;
            }
            hitUV=projectWorld(start+direction*hi,z);
            float edge=saturate(min(min(hitUV.x,hitUV.y),min(1-hitUV.x,1-hitUV.y))*12);
            float2 spread=roughness*float2(12/eye.w,12/upAxis.w);
            float3 reflected=image.SampleLevel(pointClamp,hitUV,0).rgb*0.4;
            reflected+=(image.SampleLevel(pointClamp,hitUV+spread,0).rgb+image.SampleLevel(pointClamp,hitUV-spread,0).rgb+
                image.SampleLevel(pointClamp,hitUV+float2(spread.x,-spread.y),0).rgb+image.SampleLevel(pointClamp,hitUV+float2(-spread.x,spread.y),0).rgb)*0.15;
            float fresnel=0.04+0.96*pow(1-saturate(dot(n,-rd)),5);
            return lerp(scene,pow(max(reflected,0),2.2),mask*edge*fresnel*reflection.x*(1-roughness*0.65));
        }
        previous=t;
    }
    return scene;
}
Buffer<float4> bvhNodes : register(t5); // 2 float4 per node: (lo.xyz, a bits), (hi.xyz, b bits); b>0 leaf(first=a,count=b), else inner(left=a, right=a+1)
Buffer<float4> bvhTris : register(t6);  // 3 float4 per triangle
cbuffer Rt : register(b1) { float4 rtSun; float4 rtControl; float4 rtCounts; float4 rtSky; float4 rtFog; float4 rtMap; float4 rtEnvironment; float4 rtEnvironment2; float4 rtGradeWhite; float4 rtGradeLook; float4 rtGradeDetail; float4 rtReflectOpt; float4 rtOcclusion; float4 rtCloudA; float4 rtCloudB; float4 rtEnvRow0; float4 rtEnvRow1; float4 rtEnvRow2; }

float3 gradeSceneColor(float3 color) {
    color=max(color,0)*rtGradeWhite.xyz;
    float luminance=dot(color,float3(0.2126,0.7152,0.0722));
    // Shape the color of the darker room separately from the light hitting it.
    const float shadow=(1-smoothstep(0.035,0.24,luminance))*smoothstep(0.002,0.025,luminance);
    const float warm=smoothstep(0.09,0.45,luminance)*(1-smoothstep(0.48,1.2,luminance));
    float3 split=color*(1+rtGradeLook.w*(shadow*float3(-0.36,-0.03,0.54)+warm*float3(0.16,0.012,-0.15)));
    color=split*(luminance/max(dot(split,float3(0.2126,0.7152,0.0722)),1e-6));
    float minChannel=min(color.r,min(color.g,color.b));
    float saturation=min(rtGradeLook.y,luminance/max(luminance-minChannel,1e-6));
    color=lerp(luminance.xxx,color,saturation);
    // Contrast pivots around scene middle gray. Fade the curve out in highlights.
    float slope=(rtGradeLook.x-1)*(1-smoothstep(0.4,2,luminance));
    float contrastGain=exp2(slope*log2(max(luminance,1e-6)/0.18));
    return color*contrastGain;
}

float3 cinematicSrgb(float3 linearColor) {
    linearColor=saturate(linearColor);
    return lerp(linearColor*12.92,1.055*pow(linearColor,1.0/2.4)-0.055,step(0.0031308,linearColor));
}

Texture3D<float4> blenderFilmic : register(t41);
SamplerState hitSampler : register(s2);
bool usesBlenderFilmic() {
    uint w,h,d;
    blenderFilmic.GetDimensions(w,h,d);
    return w==65;
}
float3 filmicOutput(float3 hdr) {
    float3 color=rtGradeWhite.w>0.5 ? gradeSceneColor(hdr) : hdr;
    float3 logColor=saturate(log2(1+max(color,0)*64)/12.00035218);
    return blenderFilmic.SampleLevel(hitSampler,(0.5+logColor*64)/65,0).rgb;
}

// Khronos PBR Neutral's published Rec.709 tone scale and highlight desaturation.
float3 cinematicOutput(float3 hdr) {
    float3 color=gradeSceneColor(hdr);
    float x=min(color.r,min(color.g,color.b));
    color-=x < 0.08 ? x*(1-6.25*x) : 0.04;
    float peak=max(color.r,max(color.g,color.b));
    if(peak>0.76) {
        float compressed=1-0.0576/(peak-0.52);
        float chroma=rcp(1+0.15*(peak-compressed));
        color=lerp(compressed.xxx,color*(compressed/peak),chroma);
    }
    return cinematicSrgb(color);
}

float3 cinematicGameColor(float3 displayColor) {
    if(rtGradeWhite.w<0.5 || rtGradeLook.z<0.5) return displayColor;
    // BO2 has already compressed these pixels. Match the grade without applying a second HDR shoulder.
    float3 linearColor=lerp(displayColor/12.92,pow((max(displayColor,0)+0.055)/1.055,2.4),step(0.04045,displayColor));
    float3 color=gradeSceneColor(linearColor);
    return cinematicSrgb(color/max(1,max(color.r,max(color.g,color.b))));
}
Texture2D<float4> environmentMap : register(t14);
SamplerState environmentSampler : register(s4);
// Distant radiance for rays that leave the map: the HDRI panorama (rtEnvironment.x = 1) rotated by .y, scaled by .z (exposure) and the sky intensity,
// otherwise the plain sky colour. lod blurs the panorama for rough / diffuse lookups.
// rtEnvironment: x = mode (0 none -> flat sky colour, 1 linearColor HDR texture, 2 LDR display-encoded texture, 3 sky learned from the game's frame),
// y = rotation (radians; it and the HDRI's tilt are in rtEnvRow0..2, the rows of the matrix), z = exposure * brightness, w = fog gain; rtEnvironment2.xyz = tint. Mapping = Sky Replace's: u = frac(0.5 - (yaw + rotation)/2pi).
// The sky seen directly, in mirrors and on glass: the HDRI (time of day and clouds were removed 2026-12-01).
float3 environmentRadiance(float3 direction, float lod);
float3 skyWithClouds(float3 direction, float lod) { return environmentRadiance(direction, lod); }
float3 environmentRadiance(float3 direction, float lod) {
    if (rtEnvironment.x < 0.5)
        return rtSky.xyz * rtSky.w * (0.55 + 0.45 * saturate(direction.z));
    float3 envDirection = float3(dot(rtEnvRow0.xyz, direction), dot(rtEnvRow1.xyz, direction), dot(rtEnvRow2.xyz, direction));   // the panorama's turn about the up axis (rtEnvironment.y), then its tilt
    float2 uv = float2(frac(0.5 - atan2(envDirection.y, envDirection.x) / 6.283185307), 0.5 - asin(clamp(envDirection.z,-1,1)) / 3.141592654);
    float3 c = environmentMap.SampleLevel(environmentSampler, uv, lod).rgb;
    if (rtEnvironment.x > 1.5 && rtEnvironment.x < 2.5) c = pow(max(c,0), 2.2);   // an LDR image holds display values
    c *= rtEnvironment.z * rtEnvironment2.xyz * rtSky.w;
    return c;
}
float clarityLuma(float3 color) { return dot(color,float3(0.2126,0.7152,0.0722)); }
float3 cinematicClarity(int2 pixel,int2 dimensions) {
    const float3 center=image.Load(int3(pixel,0)).rgb;
    const float y=clarityLuma(center);
    if(rtGradeDetail.x<=0 || y<=0.035 || y>=0.99) return center;
    const int radius=max(2,(int)round(dimensions.y*0.007));
    const int diagonal=max(1,(int)round(radius*0.7));
    const int2 taps[8]={int2(-1,0)*radius,int2(1,0)*radius,int2(0,-1)*radius,int2(0,1)*radius,
        int2(-1,-1)*diagonal,int2(1,-1)*diagonal,int2(-1,1)*diagonal,int2(1,1)*diagonal};
    float sum=0, weights=0;
    [unroll] for(uint i=0;i<8;++i) {
        int2 at=clamp(pixel+taps[i],0,dimensions-1);
        float sampleY=clarityLuma(image.Load(int3(at,0)).rgb);
        float weight=1-smoothstep(0.045,0.22,abs(y-sampleY));
        sum+=weight*sampleY;
        weights+=weight;
    }
    float difference=y-sum/max(weights,1e-5);
    // Suppress isolated edges and grain while keeping broad texture contrast.
    float strength=smoothstep(0.035,0.21,y)*(1-smoothstep(0.62,0.99,y))*saturate(weights*0.25);
    float detail=sign(difference)*max(abs(difference)-0.005,0);
    float shift=clamp(detail*1.45,-0.085,0.085)*strength*rtGradeDetail.x;
)HLSL"
R"HLSL(    float peak=max(center.r,max(center.g,center.b));
    return center*min(1+shift/y,1/peak);
}
float4 psClarity(VOut input) : SV_Target {
    uint w,h;
    image.GetDimensions(w,h);
    return float4(cinematicClarity(int2(input.position.xy),int2(w,h)),1);
}
static float3 rtLastNormal=float3(0,0,1);
static uint rtLastTri=0;
static float2 rtLastBary=0;
Texture2DArray<float4> hitTextures : register(t11);
Buffer<float2> hitUVs : register(t12);
Texture2D<float4> matAlbedo : register(t9); // one texel per material: average colour
Texture2D<float4> denoised : register(t10); // denoised light (rgb), a = valid
Texture2D<float4> gAlbedo : register(t7); // G-buffer: rgb linear albedo, a = covered
Texture2D<float4> gNormal : register(t8); // G-buffer: xyz world normal, w forward distance

bool matchesSceneSurface(float depth,float4 geom,float2 uv) {
    if (geom.w <= 0 || depth >= 20000) return false;
    if (abs(geom.w-depth)<=surfaceTolerance(depth,geom.xyz,uv)) return true;
    const float error=(depth-geom.w)/max(geom.w,1);
    if (abs(error)>0.06) return false;
    // Reconstructed terrain can shift from the native depth after LOD and tessellation.
    // Accept a coherent surface only. A foreground prop or silhouette breaks the local depth agreement.
    const float2 stepUV=2/float2(eye.w,upAxis.w);
    [unroll] for(int axis=0;axis<2;axis++) {
        const float2 shift=axis==0 ? float2(stepUV.x,0) : float2(0,stepUV.y);
        const float2 sampleUV=uv+shift;
        if (any(sampleUV>=1)) return false;
        const float4 neighbour=gNormal.SampleLevel(pointClamp,sampleUV,0);
        const float nativeNeighbour=depthAt(sampleUV);
        if (neighbour.w<=0 || dot(neighbour.xyz,geom.xyz)<0.94 ||
            abs(neighbour.w-geom.w)>max(2,geom.w*0.035) ||
            abs(nativeNeighbour-depth)>max(2,depth*0.035) ||
            abs((nativeNeighbour-neighbour.w)/neighbour.w-error)>0.006) return false;
    }
    return true;
}
// The game's depth (depthAt) is its multisample 0, off the pixel centre the G-buffer is drawn at: along silhouettes one
// pixel in two failed the passes' depth tests and kept the game's baked colour, a dotted outline round players. This
// gives the distance of the sample nearest the G-buffer's surface. A farther one (the G-buffer shows what is behind
// sample 0's surface) only when that nearer surface is in the G-buffer beside it: a prop it lacks keeps its rim.
float nativeDistanceFor(float2 uv,float depth0,float4 gn) {   // (the pixel from uv as depthAt reads it: some passes are smaller)
    if(options.y<3 || gn.w<=0 || abs(gn.w-depth0)<=surfaceTolerance(depth0,gn.xyz,uv)) return depth0;
    uint w,h,n; depthMS.GetDimensions(w,h,n);
    const int2 px=int2(clamp(uv,0.5/float2(eye.w,upAxis.w),1-0.5/float2(eye.w,upAxis.w))*float2(eye.w,upAxis.w));
    float best=depth0, m=options.y-3, seeing=0;
    [loop] for(uint s=1;s<min(n,8u);s++) {
        float z=depthMS.Load(px,s), d=m<0.5 ? (z>0 ? z : fog.z) : hardwareDistance(z,m);
        if(abs(d-gn.w)<abs(best-gn.w)) best=d;
        if(abs(d-gn.w)<=surfaceTolerance(d,gn.xyz,uv)) seeing+=1;
    }
    // A farther surface only where most of the pixel shows it (a real edge): thin leaves and cars the G-buffer holds in another
    // level of detail have a sample on what is behind in most pixels, and turned see-through.
    if(best>depth0+max(2,depth0*0.01) && seeing*2<min(n,8u)) return depth0;
    if(best>depth0+max(2,depth0*0.01)) {
        const float2 t=1/float2(eye.w,upAxis.w);
        bool captured=false;
        [unroll] for(int k=0;k<4;k++) {
            float4 nb=gNormal.SampleLevel(pointClamp,uv+(k<2 ? float2(k==0 ? t.x : -t.x,0) : float2(0,k==2 ? t.y : -t.y)),0);
            captured=captured || (nb.w>0 && abs(nb.w-depth0)<=surfaceTolerance(depth0,nb.xyz,uv));
        }
        if(!captured) return depth0;
    }
    return best;
}
Texture2D<float4> ledOverlay : register(t26);
// The video screens themselves (RtLedShaderBinding): ledSpan = top, bottom, first curve point, number of points (0: flat).
cbuffer LedPanels : register(b6) { float4 ledCount; float4 ledU[6]; float4 ledV[6]; float4 ledCentre[6]; float4 ledNormal[6]; float4 ledSpan[6]; float4 ledCurve[192]; };
Texture2D<float4> ledPanel0 : register(t30); Texture2D<float4> ledPanel1 : register(t31); Texture2D<float4> ledPanel2 : register(t32);
Texture2D<float4> ledPanel3 : register(t33); Texture2D<float4> ledPanel4 : register(t34); Texture2D<float4> ledPanel5 : register(t35);
// The live video of a screen at world point 'at' (no farther than 'reach' from the screen), on camera or not.
bool ledPanelAt(float3 at,float reach,out float3 colour) {
    colour=0;
    int found=-1; float2 foundUv=0; float nearest=reach;
    [loop] for(uint i=0;i<min((uint)ledCount.x,6u);i++) {
        float2 uv; float off;
        uint first=(uint)ledSpan[i].z, n=(uint)ledSpan[i].w;
        if(n>1) {   // a curved wall: along its top edge in plan view, then down from the top
            float best=1e30, u=0;
            [loop] for(uint k=first+1;k<first+n;k++) {
                float2 a=ledCurve[k-1].xy, e=ledCurve[k].xy-a;
                float t=saturate(dot(at.xy-a,e)/max(dot(e,e),1e-4)), d=length(at.xy-a-e*t);
                if(d<best) { best=d; u=lerp(ledCurve[k-1].z,ledCurve[k].z,t); }
            }
            uv=float2(u,(ledSpan[i].x-at.z)/max(ledSpan[i].x-ledSpan[i].y,1e-3)); off=best;
        } else {
            uv=float2(dot(ledU[i],float4(at,1)),dot(ledV[i],float4(at,1))); off=abs(dot(at-ledCentre[i].xyz,ledNormal[i].xyz));
        }
        if(off<=nearest && all(uv>=0) && all(uv<=1)) { nearest=off; found=i; foundUv=uv; }
    }
    if(found<0) return false;
    float2 uv=clamp(foundUv,0.5/float2(480,204),1-0.5/float2(480,204));
    if(found==0) colour=ledPanel0.SampleLevel(hitSampler,uv,0).rgb;
    else if(found==1) colour=ledPanel1.SampleLevel(hitSampler,uv,0).rgb;
    else if(found==2) colour=ledPanel2.SampleLevel(hitSampler,uv,0).rgb;
    else if(found==3) colour=ledPanel3.SampleLevel(hitSampler,uv,0).rgb;
    else if(found==4) colour=ledPanel4.SampleLevel(hitSampler,uv,0).rgb;
    else colour=ledPanel5.SampleLevel(hitSampler,uv,0).rgb;
    return true;
}

// The replacement textures already contain linear video RGB and the LED pattern.
bool visibleLed(float2 uv,float hitDepth,out float3 colour) {
    colour=0;
    float4 replacement=ledOverlay.SampleLevel(pointClamp,uv,0);
    float sceneDepth=depthAt(uv);
    if(replacement.a>0 && replacement.a<=sceneDepth+max(1.8,sceneDepth*0.008) &&
       abs(replacement.a-hitDepth)<=max(4,hitDepth*0.012)) {
        colour=replacement.rgb;
        return true;
    }
    float4 source=gAlbedo.SampleLevel(pointClamp,uv,0);
    if(source.a<=7.5) return false;
    float4 geom=gNormal.SampleLevel(pointClamp,uv,0);
    float tolerance=surfaceTolerance(sceneDepth,geom.xyz,uv);
    if(abs(geom.w-hitDepth)>max(4,hitDepth*0.012)) return false;
    if(source.a>8.5 ? geom.w>sceneDepth+tolerance : abs(geom.w-sceneDepth)>tolerance) return false;
    colour=source.rgb;
    return true;
}

bool visibleLedAt(float3 position,out float3 colour) {
    float z;
    float2 uv=projectWorld(position,z);
    colour=0;
    return z>1 && all(uv>0) && all(uv<1) && visibleLed(uv,z,colour);
}

// Closest (anyHit=false) or any (anyHit=true) hit along o+d*t, t in (0,tMax). d need not be normalized; t is in units of d.
bool rtTrace(float3 o,float3 d,float tMax,bool anyHit,out float tHit) {
    tHit=tMax;
    float3 sg=step(0,d)*2-1;
    float3 inv=1/(d+sg*1e-8);
    uint stack[32]; uint sp=1; stack[0]=0;
    bool hit=false;
    [loop] for(uint iter=0; iter<2048 && sp>0; iter++) {
        sp--; uint node=stack[sp];
        float4 n0=bvhNodes[node*2], n1=bvhNodes[node*2+1];
        float3 t0=(n0.xyz-o)*inv, t1=(n1.xyz-o)*inv;
        float3 tn=min(t0,t1), tf=max(t0,t1);
        float enter=max(max(tn.x,tn.y),max(tn.z,0)), leave=min(min(tf.x,tf.y),min(tf.z,tHit));
        uint count=asuint(n1.w), a=asuint(n0.w);
        if(enter<=leave) {
            if(count>0) {
                for(uint i=0;i<count;i++) {
                    float3 v0=bvhTris[(a+i)*3].xyz, v1=bvhTris[(a+i)*3+1].xyz, v2=bvhTris[(a+i)*3+2].xyz;
                    float3 e1=v1-v0, e2=v2-v0, pv=cross(d,e2);
                    float det=dot(e1,pv);
                    float id=1/(abs(det)<1e-12?1e-12:det); float3 tv=o-v0;
                    float u=dot(tv,pv)*id;
                    float3 qv=cross(tv,e1);
                    float v=dot(d,qv)*id;
                    float t=dot(e2,qv)*id;
                    bool ok=abs(det)>=1e-12 && u>=0 && u<=1 && v>=0 && u+v<=1 && t>1e-4 && t<tHit;
                    if(ok) { tHit=t; hit=true; rtLastNormal=normalize(cross(e1,e2)); rtLastTri=a+i; rtLastBary=float2(u,v); }
                }
                if(anyHit && hit) sp=0;
            } else if(sp<30) {
                float4 l0=bvhNodes[a*2], l1=bvhNodes[a*2+1], r0=bvhNodes[(a+1)*2], r1=bvhNodes[(a+1)*2+1];
                float3 lc=(l0.xyz+l1.xyz)*0.5-o, rc=(r0.xyz+r1.xyz)*0.5-o;
                bool leftFirst=dot(lc,lc)<dot(rc,rc);
                stack[sp]=leftFirst?a+1:a; stack[sp+1]=leftFirst?a:a+1; sp+=2;
            }
        }
    }
    return hit;
}
float3 tracedEditorContribution(float3 p,float3 n,float3 view,float f0,float roughness) {
    if(lights[0].shadow.w<0.5) return 0;
    float3 result=0;
    [loop] for(uint i=0;i<(uint)options.x;i++) {
        Light light=lights[i];
        float3 delta=light.positionRadius.xyz-p;
        float d2=dot(delta,delta), range=light.positionRadius.w;
        if(d2<=1e-4 || d2>=range*range) continue;
        float distance=sqrt(d2);
        float3 toward=delta/distance;
        float facing=saturate(dot(n,toward));
        float outer=light.directionOuter.w;
        float cone=outer<=-0.999 ? 1 :
            smoothstep(outer,max(light.colorInner.w,outer+0.0001),-dot(toward,light.directionOuter.xyz));
        float fade=1-distance/range;
        float3 energy=light.colorInner.rgb*(facing*cone*fade*fade);
        if(f0>0) {
            float3 h=toward+view;
            float nh=saturate(dot(n,h*rsqrt(max(dot(h,h),1e-5))));
            float alpha=max(roughness*roughness,0.08), alpha2=alpha*alpha;
            float ggx=nh*nh*(alpha2-1)+1;
            energy*=min(f0*alpha2/(12.56637*ggx*ggx),2);
        }
        float hit;
        if(any(energy>0) && (distance<=2 || !rtTrace(p+n*0.75,toward,distance-2,true,hit))) result+=energy;
    }
    return result;
}

float3 tracedEditorLight(float3 p,float3 n) {
    return tracedEditorContribution(p,n,0,0,0);
}
Buffer<float4> mapLights : register(t13);

float3 mapDirectLight(float3 p,float3 n,float seed) {
    float3 total=0;
    if(rtMap.y<=0)return total;
    [loop] for(uint i=0;i<(uint)rtMap.x;i++) {
        float4 positionRange=mapLights[i*4];
        float3 delta=positionRange.xyz-p;
        float distance=length(delta);
        if(distance<=1 || distance>=positionRange.w)continue;
        float3 toward=delta/distance;
        float facing=saturate(dot(n,toward));
        if(facing<=0)continue;
        float4 directionCone=mapLights[i*4+1], colorInner=mapLights[i*4+2];
        bool spot=directionCone.w>-0.999;
        // ComPrimaryLight stores the axis toward the source.
        float cone=spot?smoothstep(directionCone.w,colorInner.w,dot(directionCone.xyz,toward)):1;
        if(cone<=0)continue;
        float rangeFade=saturate(1-distance/positionRange.w);
        float attenuation=rangeFade*rangeFade/(1+distance*distance*0.00006);
        float visibility=1;
        uint samples=(uint)rtMap.w;
        if(samples>0) {
            float radius=mapLights[i*4+3].x*rtMap.z;
            if(radius<=0.01)samples=1;
            float3 axis=spot?directionCone.xyz:toward;
            float3 basis=abs(axis.z)<0.99?float3(0,0,1):float3(1,0,0);
            float3 tangent=normalize(cross(axis,basis)), bitangent=cross(axis,tangent);
            visibility=0;
            float3 origin=p+n*0.75;
            [loop] for(uint s=0;s<samples;s++){
                float angle=6.2831853*frac(seed+i*0.381966+s*0.618034);
                float r=radius*sqrt((s+0.5)/samples);
                float3 samplePosition=positionRange.xyz+r*(cos(angle)*tangent+sin(angle)*bitangent);
                float3 ray=samplePosition-origin;
                float lengthToLight=length(ray), hit;
                visibility+=rtTrace(origin,ray/lengthToLight,max(0.01,lengthToLight-1),true,hit)?0:1;
            }
            visibility/=samples;
        }
        total+=colorInner.rgb*(facing*cone*attenuation*visibility);
    }
    return total*rtMap.y;
}


)HLSL";
inline constexpr char LIGHTING_LAB_SHADER_MIDDLE[] = R"HLSL(
Texture2D<float4> indirectVisibilityField : register(t42);
static const float AO_PI=3.14159265;

float2 aoOctWrap(float2 v) {
    return (1-abs(v.yx))*float2(v.x<0 ? -1 : 1,v.y<0 ? -1 : 1);
}
float2 aoEncode(float3 n) {
    n/=max(dot(abs(n),float3(1,1,1)),1e-5);
    return n.z<0 ? aoOctWrap(n.xy) : n.xy;
}
float3 aoDecode(float2 v) {
    float3 n=float3(v,1-dot(abs(v),float2(1,1)));
    if(n.z<0) n.xy=aoOctWrap(n.xy);
    return normalize(n);
}
float aoArc(float horizon,float normalAngle) {
    return 0.25*(cos(normalAngle)+2*horizon*sin(normalAngle)-cos(2*horizon-normalAngle));
}
float4 psGtao(VOut input) : SV_Target {
    float2 uv=input.uv;
    float4 gn=gNormal.SampleLevel(pointClamp,uv,0);
    float depth=nativeDistanceFor(uv,depthAt(uv),gn);
    if(depth<=0 || depth>=6000 || dot(gn.xyz,gn.xyz)<0.5 ||
       abs(gn.w-depth)>max(2,depth*0.015)) return 0;
    float3 ray=rayAt(uv), n=normalize(gn.xyz), v=-normalize(ray);
    float radius=rtOcclusion.z;
    float pixelReach=clamp(radius*upAxis.w/(2*leftAxis.w*depth),2,70);
    float2 texel=1/float2(eye.w,upAxis.w);
    float3 push=0;
    float visible=0, open=0;
    [loop] for(int slice=0;slice<3;slice++) {
        float angle=(slice+0.2)*AO_PI/3;
        float2 axis=float2(cos(angle),sin(angle));
        float3 offset=rayAt(uv+axis*texel)-ray;
        float3 tangent=normalize(offset-v*dot(offset,v));
        float normalAngle=atan2(dot(n,tangent),max(dot(n,v),1e-4));
        float2 horizon=float2(-1,-1);
        [unroll] for(int side=0;side<2;side++) {
            [unroll] for(int step=1;step<=4;step++) {
                float pixel=max(2,step*step*pixelReach/16);
                float2 sampleUv=uv+axis*(side==0 ? -pixel : pixel)*texel;
                if(any(sampleUv<=texel*0.5) || any(sampleUv>=1-texel*0.5)) continue;
                float sampleZ=depthAt(sampleUv);
                if(sampleZ<=0 || sampleZ>=6000) continue;
                float3 delta=rayAt(sampleUv)*sampleZ-ray*depth;
                float distance=length(delta);
                if(distance<0.5 || dot(n,delta)<0.45) continue;
                float local=1-smoothstep(radius*0.4,radius,distance);
                horizon[side]=max(horizon[side],lerp(-1,dot(delta,v)/distance,local));
            }
        }
        float lOpen=clamp(-AO_PI,normalAngle-AO_PI*0.5,normalAngle+AO_PI*0.5);
        float rOpen=clamp(AO_PI,normalAngle-AO_PI*0.5,normalAngle+AO_PI*0.5);
        float l=clamp(-acos(clamp(horizon.x,-1,1)),lOpen,rOpen);
        float r=clamp(acos(clamp(horizon.y,-1,1)),lOpen,rOpen);
        float arcL=aoArc(l,normalAngle), arcR=aoArc(r,normalAngle);
        float baseL=aoArc(lOpen,normalAngle), baseR=aoArc(rOpen,normalAngle);
        float weight=length(float2(dot(n,v),dot(n,tangent)));
        visible+=(arcL+arcR)*weight;
        open+=(baseL+baseR)*weight;
        push+=tangent*((arcR-baseR)-(arcL-baseL))*weight;
    }
    float ao=saturate(visible/max(open,1e-4));
    float3 bent=normalize(n+push/max(open,1e-4));
    return float4(aoEncode(bent),ao,depth);
}

// Bilateral upsample. Reject other surfaces before filtering their horizons.
float4 aoVisibility(float2 uv,float depth,float3 n) {
    uint w,h; indirectVisibilityField.GetDimensions(w,h);
    if(w==0 || h==0) return float4(n,1);
    float2 p=uv*float2(w,h)-0.5, f=frac(p);
    float4 sum=0;
    float weights=0;
    [unroll] for(int k=0;k<4;k++) {
        int2 offset=int2(k&1,k>>1);
        int2 q=clamp(int2(floor(p))+offset,0,int2(w,h)-1);
        float4 tap=indirectVisibilityField.Load(int3(q,0));
        if(tap.w<=0) continue;
        float2 spatial=lerp(1-f,f,float2(offset));
        float3 bent=aoDecode(tap.xy);
        float wTap=spatial.x*spatial.y*(1-smoothstep(0.4,max(2,depth*0.015),abs(tap.w-depth)));
        wTap*=smoothstep(0.2,0.7,dot(n,bent));
        sum+=float4(bent,tap.z)*wTap;
        weights+=wTap;
    }
    return weights>1e-4 ? float4(normalize(sum.xyz),sum.w/weights) : float4(n,1);
}

// Approximate the intersection of the visible cone and the rough specular lobe.
float aoSpecularVisibility(float2 uv,float depth,float3 normal,float3 direction,float roughness) {
    if(rtOcclusion.y<=0) return 1;
    float4 visibility=aoVisibility(uv,depth,normal);
    if(visibility.w>=0.995) return 1;
    float cone=asin(sqrt(saturate(visibility.w)));
    float lobe=lerp(0.08,1.28,roughness*roughness);
    float separation=acos(clamp(dot(visibility.xyz,direction),-1,1));
    float containment=min(1,(1-cos(cone))/max(1-cos(lobe),0.001));
    float overlap=containment*(1-smoothstep(abs(cone-lobe),cone+lobe,separation));
    return lerp(1,overlap,rtOcclusion.y);
}

// Irradiance-like light arriving at surface point p with normal n: traced soft sun + hemisphere sky/one-bounce light.
float3 rtLightIn(float2 pix,float3 p,float3 n,float ambientVisibility=1) {
    float3 sun=normalize(rtSun.xyz);
    float3 up0=abs(sun.z)<0.99?float3(0,0,1):float3(1,0,0);
    float3 stx=normalize(cross(up0,sun)), sty=cross(sun,stx);
    float sunRadius=tan(radians(rtControl.w));
    float ndl=saturate(dot(n,sun));
    float seed=frac(52.9829189*frac(dot(floor(pix),float2(0.06711056,0.00583715))));
    float sunVis=0;
    if(ndl>0) {
        uint sunN=(uint)max(rtFog.z,1);
        [loop] for(uint s=0;s<sunN;s++) {
            float r1=frac(seed+s*0.61803398875), r2=frac(seed*7.13+s*0.7548776662);
            float rr=sqrt(r1)*sunRadius, ang=6.2831853*r2;
            float3 dir=normalize(sun+stx*(rr*cos(ang))+sty*(rr*sin(ang))); float tt;
            sunVis+=rtTrace(p+n*1.5,dir,30000,true,tt)?0:1;
        }
        sunVis/=sunN;
    }
    // sky: cosine-weighted hemisphere rays, visible sky adds light, blocked rays add a dim interior bounce
    float3 ntx=normalize(cross(abs(n.z)<0.99?float3(0,0,1):float3(1,0,0),n)), nty=cross(n,ntx);
    float3 skyLight=0;
    uint giN=(uint)max(rtFog.y,1);
    [loop] for(uint k=0;k<giN;k++) {
        float u1=frac(seed*3.1+k*0.61803398875), u2=frac(seed*5.7+k*0.7548776662);
        float r=sqrt(u1), a=6.2831853*u2;
        float3 hd=normalize(ntx*(r*cos(a))+nty*(r*sin(a))+n*sqrt(max(1-u1,0.0001))); float th;
        if(rtTrace(p+n*1.5,hd,8000,false,th)) {
            // one bounce: the surface this ray hit, lit by the sun (with its own shadow ray) and a dim sky fill
            float3 hn=rtLastNormal; if(dot(hn,hd)>0) hn=-hn;
            uint tri=rtLastTri; float3 hp=p+n*1.5+hd*th;
            float3 alb=matAlbedo.Load(int3((int)(bvhTris[tri*3].w+0.5),0,0)).rgb;
            float hndl=saturate(dot(hn,sun)), hvis=0; float ht;
            if(hndl>0) hvis=rtTrace(hp+hn*1.5,sun,30000,true,ht)?0:1;
            float3 fill=rtEnvironment.x>0.5 ? float3(0,0,0) : rtSky.xyz*rtSky.w*0.12;
            float3 hitIn=rtCounts.yzw*rtSun.w*3.0*hndl*hvis+fill+bvhTris[tri*3+1].w;
            skyLight+=alb*hitIn*rtFog.w;
        } else skyLight+=environmentRadiance(hd,3);
    }
    skyLight*=ambientVisibility/giN;
    float3 lightIn=rtCounts.yzw*rtSun.w*3.0*ndl*sunVis+skyLight;
    return lightIn+mapDirectLight(p,n,seed)+tracedEditorLight(p,n);
}
// Ray-traced reflection for a pixel on a selected material. ray = unnormalized camera ray (forward component 1).
// The primary hit gives an exact geometric normal and position; each reflected ray is traced against the map BVH.
// Hit colour: the frame itself where the hit point is visible on screen, otherwise a dim interior colour; rays that
// leave the map get the sky colour (rtSky, to be replaced by an HDRI).
float3 reflectionHitAlbedo(uint tri,float2 bary,float lod) {
    uint index=tri*3;
    uint material=(uint)(bvhTris[index].w+0.5);
    uint width=0,height=0,layers=0;
    hitTextures.GetDimensions(width,height,layers);
    if(material<layers) {
        float2 uv=hitUVs[index]*(1-bary.x-bary.y)+hitUVs[index+1]*bary.x+hitUVs[index+2]*bary.y;
        float4 texel=hitTextures.SampleLevel(hitSampler,float3(uv,material),lod);
        if(texel.a>0.5)return texel.rgb;
    }
    return matAlbedo.Load(int3(material,0,0)).rgb;
}

// Reflected share of light for the GGX model (split-sum environment BRDF, Karis 2013): F0*A+B. The table holds A and B,
// integrated numerically; rows are roughness 0..1 in steps of 1/7, columns sqrt(NoV) 0..1 in steps of 1/7.
static const float2 envAB[64]={
    float2(0.0463,0.8102),float2(0.0930,0.8335),float2(0.3410,0.6412),float2(0.6331,0.3599),float2(0.8586,0.1381),float2(0.9703,0.0282),float2(0.9981,0.0013),float2(1.0000,0.0000),
    float2(0.1674,0.4805),float2(0.1598,0.4723),float2(0.3133,0.4914),float2(0.5910,0.3219),float2(0.8263,0.1319),float2(0.9520,0.0281),float2(0.9906,0.0014),float2(0.9995,0.0000),
    float2(0.4511,0.3174),float2(0.4181,0.2977),float2(0.3995,0.2548),float2(0.5376,0.2001),float2(0.7378,0.1030),float2(0.8865,0.0272),float2(0.9579,0.0021),float2(0.9899,0.0000),
    float2(0.6310,0.1796),float2(0.6067,0.1716),float2(0.5425,0.1399),float2(0.5649,0.1048),float2(0.6636,0.0614),float2(0.7848,0.0215),float2(0.8797,0.0028),float2(0.9432,0.0000),
    float2(0.7049,0.0983),float2(0.6898,0.0948),float2(0.6333,0.0774),float2(0.6075,0.0557),float2(0.6285,0.0330),float2(0.6854,0.0135),float2(0.7572,0.0026),float2(0.8282,0.0000),
    float2(0.7062,0.0548),float2(0.6968,0.0529),float2(0.6543,0.0433),float2(0.6146,0.0305),float2(0.5940,0.0178),float2(0.5956,0.0077),float2(0.6165,0.0018),float2(0.6518,0.0000),
    float2(0.6609,0.0317),float2(0.6542,0.0306),float2(0.6206,0.0247),float2(0.5778,0.0171),float2(0.5366,0.0097),float2(0.5025,0.0042),float2(0.4779,0.0011),float2(0.4631,0.0000),
    float2(0.5885,0.0190),float2(0.5830,0.0183),float2(0.5529,0.0145),float2(0.5087,0.0098),float2(0.4572,0.0054),float2(0.4040,0.0023),float2(0.3532,0.0006),float2(0.3068,0.0000)};
// mask: the G-buffer's reflection mask (4 x the specular map's F0, inside the name rules; exactly 1 only for mirrors and chrome)
float2 mapEnvironmentBrdf(float roughness,float nov) {
    float2 at=float2(saturate(roughness),sqrt(saturate(nov)))*7.0;
    uint2 i=min((uint2)at,uint2(6,6)); float2 f=at-(float2)i;
    uint base=i.x*8+i.y;
    float2 ab=lerp(lerp(envAB[base],envAB[base+1],f.y),lerp(envAB[base+8],envAB[base+9],f.y),f.x);
    return ab;
}
float autoReflectance(float mask,float roughness,float nov) {
    float f0=mask>0.99?0.9:clamp(mask*0.25,0.02,0.245);
    float2 ab=mapEnvironmentBrdf(roughness,nov);
    return saturate(f0*ab.x+ab.y);
}
// A glowing surface lights the room with colour x gain, so its mirror image carries that radiance too. After the reflectance
// the result may not exceed how bright the surface itself is drawn (colour x 1.2): returns the radiance that, multiplied by
// the reflectance st, gives that soft-limited result.
float3 glowReflection(float3 colour,float st) {
    float gain=max(rtGradeDetail.y,1.2), amount=max(st,1e-4);
    return colour*1.2*(1-exp(-amount*gain/1.2))/amount;
}
static float reflectionStrengthNow=0;   // the reflectance of the pixel being traced (in-game tracer)

float3 reflectionRadiance(float3 origin,float3 direction,float roughness) {
    float hitDistance;
    if(!rtTrace(origin,direction,40000,false,hitDistance))
        return environmentRadiance(direction,roughness*roughness*7);
    float3 normal=rtLastNormal;
    if(dot(normal,direction)>0)normal=-normal;
    float3 position=origin+direction*hitDistance;
    float mip=clamp(log2(1+hitDistance*(0.001+0.03*roughness*roughness)),0,7);
    float3 albedo=reflectionHitAlbedo(rtLastTri,rtLastBary,mip);
    float emission=bvhTris[rtLastTri*3+1].w;
    float3 sun=normalize(rtSun.xyz);
    float facing=saturate(dot(normal,sun));
    float shadowDistance;
    float3 direct=0;
    if(facing>0 && rtSun.w>0 && !rtTrace(position+normal*1.5,sun,30000,true,shadowDistance))
        direct=rtCounts.yzw*rtSun.w*3*facing;
    direct+=tracedEditorLight(position,normal);
    float3 fill=rtEnvironment.x>0.5 ? float3(0,0,0) : rtSky.xyz*rtSky.w*0.35;
    if(emission>0) {
        float3 video;
        if(visibleLedAt(position,video)) return glowReflection(video,reflectionStrengthNow);
        float3 v=position-eye.xyz; float z=dot(v,forwardAxis.xyz);
        if(z>1) {
            float2 suv=float2(0.5-0.5*dot(v,leftAxis.xyz)/(z*forwardAxis.w), 0.5-0.5*dot(v,upAxis.xyz)/(z*leftAxis.w));
            if(all(suv>0) && all(suv<1) && abs(gNormal.SampleLevel(pointClamp,suv,0).w-z)<max(6,z*0.02))
                return glowReflection(pow(max(image.SampleLevel(pointClamp,suv,0).rgb,0),2.2),reflectionStrengthNow);
        }
    }
    return albedo*(emission+direct+fill+mapDirectLight(position,normal,0.5));
}

// Reflection of one pixel: 'strength' is how much of the surface colour it replaces; the traced radiance is only computed when doTrace is set
// (the automatic reflections trace in their own denoised pass, psReflect, and the final pass only needs the strength).
float3 reflectionTerm(float3 p,float3 n,float3 rd,float3 material,float2 pixel,float autoFlag,bool doTrace,out float strength) {
    strength=0;
    float roughness=material.y;
    if(material.z>0 && n.z>0.65) {
        // World-space wet patches stay inside the selected material's receiver mask.
        float broad=noise3(float3(p.xy*0.035,p.z*0.009));
        float small=noise3(float3(p.xy*0.16,p.z*0.031));
        float puddle=smoothstep(0.36,0.62,broad*0.8+small*0.2);
        material.x*=lerp(1,lerp(0.16,1,puddle),material.z);
        roughness=lerp(roughness,lerp(max(roughness,0.36),min(roughness,0.045),puddle),material.z);
        float2 ripple=float2(noise3(p*0.22)-0.5,noise3(p*0.23+31)-0.5);
        n=normalize(n+float3(ripple,0)*material.z*lerp(0.055,0.009,puddle));
    }
    float fresnel=0.04+0.96*pow(1-saturate(dot(n,-rd)),5);
    strength=saturate(material.x*reflection.x*(0.35+0.65*fresnel));
    // automatic reflections: physical reflectance for the material (material.x carries mask x the strength slider; 1 = physical).
    // Roughness widens the reflection (blur); how much it reflects follows the table.
)HLSL"
R"HLSL(    if(autoFlag>0.5) strength=saturate(autoReflectance(saturate(material.x/max(rtEnvironment2.w,1e-4)),roughness,saturate(dot(n,-rd)))*rtEnvironment2.w);
    reflectionStrengthNow=strength;
    if(!doTrace || strength<=0.002)return float3(0,0,0);
    float3 reflected=reflect(rd,n);
    float3 basis=abs(reflected.z)<0.99?float3(0,0,1):float3(1,0,0);
    float3 tangent=normalize(cross(basis,reflected)), bitangent=cross(reflected,tangent);
    float seed=frac(52.9829189*frac(dot(floor(pixel),float2(0.06711056,0.00583715))));
    if(autoFlag>0.5) seed=frac(seed+floor(look.w*0.25)*0.6180339887);   // automatic reflections: a new jitter every frame so the temporal filter can average the noise away
    uint samples=(roughness<0.08||autoFlag>0.5)?1:4;   // automatic reflections: one ray per pixel
    float3 total=0;
    [loop] for(uint i=0;i<samples;i++) {
        float angle=6.2831853*frac(seed+i*0.61803399);
        // Automatic reflections take one ray per frame: its distance from the mirror direction must change too. With a fixed radius the temporal average
        // is a circle of directions, so every small bright lamp showed up as a ring on rough surfaces.
        float along=autoFlag>0.5 ? frac(52.9829189*frac(dot(floor(pixel),float2(0.00583715,0.06711056)))+floor(look.w*0.25)*0.7548776662) : (i+0.5)/samples;
        float radius=roughness*roughness*sqrt(along);
        float3 direction=normalize(reflected+radius*(cos(angle)*tangent+sin(angle)*bitangent));
        if(dot(direction,n)<=0)direction=reflected;
        total+=reflectionRadiance(p+n*1.5,direction,roughness);
    }
    return total/samples;
}
float3 blendTracedReflection(float3 scene,float3 p,float3 n,float3 rd,float3 material,float2 pixel,float autoFlag) {
    float strength;
    float3 traced=reflectionTerm(p,n,rd,material,pixel,autoFlag,true,strength);
    if(strength<=0.002)return scene;
    return lerp(scene,traced,strength);
}
// Cheap light for pixels outside the map G-buffer (models, glass): one traced sun ray, one any-hit sky-visibility ray, no bounce.
float3 rtLightCheap(float2 pix,float3 p,float3 n) {
    float3 sun=normalize(rtSun.xyz);
    float seed=frac(52.9829189*frac(dot(floor(pix),float2(0.06711056,0.00583715))));
    float ndl=saturate(dot(n,sun)), sunVis=0, tt;
    if(ndl>0) sunVis=rtTrace(p+n*1.5,sun,30000,true,tt)?0:1;
    float3 ntx=normalize(cross(abs(n.z)<0.99?float3(0,0,1):float3(1,0,0),n)), nty=cross(n,ntx);
    float r=sqrt(seed), a=6.2831853*frac(seed*7.7);
    float3 hd=normalize(ntx*(r*cos(a))+nty*(r*sin(a))+n*sqrt(max(1-seed,0.0001)));
    float skyVis=rtTrace(p+n*1.5,hd,4000,true,tt)?0.0:1.0;
    float3 fill=rtEnvironment.x>0.5 ? environmentRadiance(hd,4)*skyVis :
        rtSky.xyz*rtSky.w*(0.12+0.5*skyVis);
    return rtCounts.yzw*rtSun.w*3.0*ndl*sunVis+fill+tracedEditorLight(p,n);
}
Texture2D<float4> gGlass : register(t19);        // blended world glass in front of the map: normal.xyz, forward distance (0 = none)
Texture2D<float4> gGlassColour : register(t20);  // its colour map: linear rgb, a = how much it covers (tint, dirt, smudges)
Texture2D<float4> mapLooks : register(t40);
float4 mapLookAt(int slot,int column) {
    return slot>0 ? mapLooks.Load(int3(column,slot-1,0)) : float4(-1,-1,-1,0);
}
// A map surface the user turned into glass (map materials tab): the game drew it solid, so its depth is the window. The light
// and reflection passes then take the G-buffer surface behind it, which the final pass shows through the pane.
float depthBehindGlass(float2 uv,float depth,float4 gn) {
    float4 pane=gGlass.SampleLevel(pointClamp,uv,0);
    int slot=max((int)round(length(pane.xyz))-1,0);
    if(pane.w<=1 || slot<=0 || slot>512 || mapLookAt(slot,0).w<0) return depth;
    if(abs(pane.w-depth)>surfaceTolerance(depth,normalize(pane.xyz),uv) || gn.w<pane.w) return depth;
    return gn.w;
}
// Raw (noisy) light for the denoiser: rgb = rtLightIn at the G-buffer surface, a = 1 where valid (covered, nothing in front).
float4 psLight(VOut input) : SV_Target {
    float2 uv=input.uv;
    float4 ga=gAlbedo.SampleLevel(pointClamp,uv,0), gn=gNormal.SampleLevel(pointClamp,uv,0);
    float depth=depthBehindGlass(uv,nativeDistanceFor(uv,depthAt(uv),gn),gn);
    if(ga.a<0.5 || !matchesSceneSurface(depth,gn,uv)) return float4(0,0,0,0);
    // Checkerboard: only half the pixels trace this frame (alpha 0.25 = skipped, temporal pass keeps their history).
    // 8x8 blocks, not single pixels: a GPU runs groups of ~32 pixels together, so only whole skipped groups save work.
    // One quarter of the blocks trace per frame (2x2 block pattern, phase = frame mod 4).
    if(((((uint)input.position.x>>3)&1u)+2u*((((uint)input.position.y>>3)&1u)))!=((uint)look.w&3u)) return float4(0,0,0,0.25);
    float3 p=eye.xyz+rayAt(uv)*gn.w;
    return float4(rtLightIn(input.position.xy,p,normalize(gn.xyz)),1);
}
// Raw light from the external DXR helper (rthelper.exe). The helper traced the map from its own (slightly older) camera hEye/hFwd/hLeft/hUp
// and wrote light in rgb and the forward distance of its hit in a. Each G-buffer surface is projected into that camera; the light is used when the
// helper saw the same surface there (forward distance within tolerance), otherwise the pixel is marked invalid like any other mismatch.
Texture2D<float4> helperLight : register(t13);
cbuffer Helper : register(b4) { float4 hEye; float4 hFwd; float4 hLeft; float4 hUp; float4 hFlags; float4 hOldEye; float4 hOldFwd; float4 hOldLeft; float4 hOldUp; float4 hFade; };   // hFlags.x = 1 while the helper's light is available to the final pass. hOld*, hFade.xyw: the plugin's smoothing pass uses them (RtHelper.inl); hFade.z = 1 when the players' light is read from the plugin's smoothed texture
Texture2D<float4> gProps : register(t16);   // G-buffer RT2: reflection mask, roughness, wetness derived from each material
Texture2D<float4> gReflect : register(t17); // denoised automatic reflections (rgb radiance, a = valid)
Texture2D<float4> gBump : register(t18);    // G-buffer RT3: normal detail and shared material slot
int mapLookSlot(float2 uv) {
    return max((int)round(gBump.SampleLevel(pointClamp,uv,0).w)-1,0);
}
float3 mapMaterialF0(float4 look,float3 albedo,float fallback) {
    float ratio=(look.z-1)/max(look.z+1,1e-4);
    return lerp((look.z>=1 ? ratio*ratio : fallback).xxx,saturate(albedo),saturate(look.x));
}
float3 mapReflectance(float4 look,float3 albedo,float fallback,float rough,float nov) {
    float2 ab=mapEnvironmentBrdf(rough,nov);
    return saturate(mapMaterialF0(look,albedo,fallback)*ab.x+ab.y);
}
Texture2D<float4> fxBlack : register(t21);  // the game's effects drawn over black, and over white (EffectLayer.inl)
Texture2D<float4> fxWhite : register(t22);
Texture2DMS<float> fxAdditiveDepth : register(t43);
Texture2DMS<float> fxDepth : register(t23);  // the nearest depth the game's effects were drawn at (same encoding as the game's depth)
Texture2D<float4> fxLights : register(t24);  // 16 lights of this frame's effects (FxLights.inl): row 0 position + area, 1 colour + range, 2 fog share + fog area
Texture2D<float4> fxGlow : register(t36);    // the effects' additive light alone (fire, sparks, glows), dimmed by what lies over it
float3 reflectedParticles(float3 colour,float2 uv,float depth,bool relight);   // (second half)
// Contact shade from what the ray tracer does not know (players, loose props, cars): nearby pixels where the game drew
// something standing in front of our surface.
float looseContact(float3 p,float3 n,float2 uv,float z) {
    float2 radius=float2(1/eye.w,1/upAxis.w)*min(16/max(z*2*leftAxis.w/upAxis.w,0.001),48);   // about 16 game units
    float hidden=0;
    [loop] for(uint k=0;k<10;k++) {
        float a=2.39996323*k, r=sqrt((k+0.5)/10.0);
        float2 q=uv+float2(cos(a),sin(a))*r*radius;
        if(any(q<0) || any(q>1)) continue;
        float dq=depthAt(q); float4 g=gNormal.SampleLevel(pointClamp,q,0);
        if(dq>=g.w-surfaceTolerance(dq,g.xyz,q)-1 && g.w>0) continue;   // our own geometry: its shadows are traced
        float3 v=eye.xyz+rayAt(q)*dq-p; float far=length(v), above=dot(v,n);
        if(above>0.6 && far<26) hidden+=saturate(above/far)*(1-far/26);
    }
    return 1-saturate(hidden*0.28);
}
// How much of a light at 'at' reaches p past what the depth buffer shows between them (explosions, muzzle flashes).
float fxShadow(float3 p,float3 at) {
    float3 path=at-p; float lit=1;
    [loop] for(uint k=1;k<=10;k++) {
        float3 v=p+path*(k/12.0)-eye.xyz; float z=dot(v,forwardAxis.xyz);
        if(z<=8) break;
        float2 uvq=float2(0.5-0.5*dot(v,leftAxis.xyz)/(z*forwardAxis.w), 0.5-0.5*dot(v,upAxis.xyz)/(z*leftAxis.w));
        if(any(uvq<0) || any(uvq>1)) break;
        float behind=z-depthAt(uvq);
        if(behind>max(3,z*0.01) && behind<60) { lit=0.15; break; }
    }
    return lit;
}
Texture2D<float4> helperFinal : register(t15);   // the same helper texture, bound for the final composite (players / weapons use it)
Texture2D<float4> helperSmooth : register(t47);  // the plugin's smoothed light of the players (rows 0..h) and marker band (rows h..2h), in the newest trace's camera
// Helper light at a world position (players, weapons: surfaces the map G-buffer does not cover). 3x3 bilateral taps, 2 texels apart, weighted by
// how well each tap's hit distance matches: the helper's light is one raw sample per pixel and has no temporal filter for these surfaces.
bool helperLightAt(float3 p,bool actorOnly,out float3 light,out float confidence) {
    light=0; confidence=0;
    if(hFlags.x<0.5) return false;
    float3 v=p-hEye.xyz; float z=dot(v,hFwd.xyz);
    if(z<=1) return false;
    float2 huv=float2(0.5-0.5*dot(v,hLeft.xyz)/(z*hFwd.w), 0.5-0.5*dot(v,hUp.xyz)/(z*hLeft.w));
    if(any(huv<0) || any(huv>1)) return false;
    float2 texel=float2(1/hEye.w,1/hUp.w);
    float3 sum=0; float wsum=0;
    [loop] for(int dy=-1;dy<=1;dy++) {
        [loop] for(int dx=-1;dx<=1;dx++) {
            float2 q=huv+float2(dx,dy)*2*texel; q.y=clamp(q.y,0.5*texel.y,1-0.5*texel.y)/4;   // the helper texture's first quarter holds the light
            float4 h=helperFinal.SampleLevel(pointClamp,q,0);
            float limit=actorOnly ? max(2,z*0.012) : max(4,z*0.03);
            float w=h.a>0 ? (1-smoothstep(limit*0.35,limit,abs(h.a-z)))*exp(-0.25*(dx*dx+dy*dy)) : 0;
            if(actorOnly) {
                float marker=helperFinal.SampleLevel(pointClamp,float2(q.x,0.5+q.y),0).w;
                if(marker<1.5) w=0;
            }
            sum+=h.rgb*w; wsum+=w;
        }
    }
    if(wsum<=1e-5) return false;
    light=sum/wsum;
    confidence=saturate(wsum*0.45)*(actorOnly ? 1-smoothstep(2,8,hFlags.y) : 1);
    return true;
}
// Light around a surface the helper does not know (players, weapons, glass props): the traced light of the surfaces near it on screen and at a similar
// distance, averaged over fixed offsets. Not directional, but stable (no noise, no history) and it follows the room's lamps and screens.
float3 surroundLight(float3 p) {
    float3 v=p-hEye.xyz; float z=dot(v,hFwd.xyz);
    if(z<=1) return 0;
    float2 huv=float2(0.5-0.5*dot(v,hLeft.xyz)/(z*hFwd.w), 0.5-0.5*dot(v,hUp.xyz)/(z*hLeft.w));
    float2 texel=float2(1/hEye.w,1/hUp.w);
    // 24 taps around the pixel, then 24 fixed ones over the whole picture. A player close to the camera (or zoomed in on)
    // covers every tap around its middle: there the picture-wide light takes over smoothly instead of leaving black.
    float3 sum=0, wide=0, models=0; float wsum=0, widesum=0, modelsum=0;
    [loop] for(uint i=0;i<48;i++) {
        float angle=2.39996323*i, radius=12+190*sqrt((i+0.5)/24.0);
        float2 q=i<24 ? clamp(huv+float2(cos(angle),sin(angle))*radius*texel,0.5*texel,1-0.5*texel)
                      : (float2((i-24)%6,(i-24)/6)+0.5)/float2(6,4);
        float4 h=helperFinal.SampleLevel(pointClamp,float2(q.x,q.y/4),0);
        if(h.a<=0) continue;
        float apart=(h.a-z)/120, w=1/(1+apart*apart);   // nearer in depth counts more, and nothing ever counts for zero
        float3 seen=min(h.rgb,4);
        if(helperFinal.SampleLevel(pointClamp,float2(q.x,0.5+q.y/4),0).w>1.5) {   // a player: lit per triangle, only a last resort
            if(i>=24) { models+=seen*w; modelsum+=w; }
        } else if(i<24) { sum+=seen*w; wsum+=w; }
        else { wide+=seen*w; widesum+=w; }
    }
    float3 room=widesum>1e-5 ? wide/widesum : (modelsum>1e-5 ? models/modelsum : float3(0,0,0));
    return wsum>1e-5 ? lerp(room,sum/wsum,saturate(wsum/8)) : room;
}
// Volumetric fog the helper traced for its view: columns of cells summed front to back, cell n in the odd pixel n of the
// mirror band (grid and depth spacing as in helper.hlsl). Readable at any distance: rgb = light the air adds between the eye
// and p, a = how much of what lies behind gets through.
float4 fogSample(float3 p) {
    float3 v=p-hEye.xyz; float z=dot(v,hFwd.xyz);
    if(hFlags.x<0.5 || z<=1) return float4(0,0,0,1);
    uint wide=(uint)(hEye.w+0.5)/2, high=(uint)(hUp.w+0.5)/2, rows=(uint)(hUp.w+0.5);
    uint3 g=wide*high>=128*72*48 ? uint3(128,72,48) : uint3(80,45,32);
    float2 huv=saturate(float2(0.5-0.5*dot(v,hLeft.xyz)/(z*hFwd.w), 0.5-0.5*dot(v,hUp.xyz)/(z*hLeft.w)));
    float2 at=clamp(huv*(float2)g.xy-0.5,0,(float2)g.xy-1); uint2 b=(uint2)at; float2 f=at-(float2)b;
    float slice=sqrt(saturate((z-8)/max(hFlags.z-8,1)))*g.z-1;   // hFlags.z: the fog's farthest distance, .w: how much of it lies over the sky
    int low=(int)floor(slice); float fz=slice-low;
    float4 ends[2];
    [unroll] for(int s=0;s<2;s++) {
        int k=min(low+s,(int)g.z-1);
        float4 sum=float4(0,0,0,0);
        [unroll] for(uint c=0;c<4;c++) {
            uint2 q=min(b+uint2(c&1,c>>1),g.xy-1);
            uint n=q.x+g.x*(q.y+g.y*(uint)max(k,0));
            float w=((c&1)?f.x:1-f.x)*((c>>1)?f.y:1-f.y);
            sum+=helperFinal.Load(int3(2*(n%wide)+1,rows+2*(n/wide)+1,0))*w;
        }
        ends[s]=k<0 ? float4(0,0,0,1) : sum;
    }
    float4 air=lerp(ends[0],ends[1],fz);
    return z>=20000 ? lerp(float4(0,0,0,1),air,saturate(hFlags.w)) : air;
}
float3 foggy(float3 colour,float3 p) {
    float4 air=fogSample(p);
    return colour*saturate(air.a)+max(air.rgb,0);
}float3 fogGameColour(float3 displayColour,float3 at) {
    float3 linearColour=pow(max(displayColour,0),2.2);
)HLSL"
R"HLSL(    return cinematicGameColor(pow(max(foggy(linearColour,at),0),1/2.2));
}
float4 helperActorMirror(float3 p) {
    float3 v=p-hEye.xyz; float z=dot(v,hFwd.xyz);
    if(z<=1) return 0;
    float2 size=float2(hEye.w,hUp.w);
    float2 at=float2(0.5-0.5*dot(v,hLeft.xyz)/(z*hFwd.w),0.5-0.5*dot(v,hUp.xyz)/(z*hLeft.w))*size-0.5;
    if(any(at<0) || any(at>size-1)) return 0;
    float2 base=floor(at*0.5)*2, phase=(at-base)*0.5;
    float4 result=0;
    [unroll] for(uint i=0;i<4;i++) {
        float2 step=float2(i&1,i>>1);
        float2 q=(min(base+step*2,floor((size-1)*0.5)*2)+0.5)/size;
        float4 geom=helperFinal.SampleLevel(pointClamp,float2(q.x,(2+q.y)/4),0);
        float d=helperFinal.SampleLevel(pointClamp,float2(q.x,q.y/4),0).a;
        float err=abs(d-z), limit=max(2,z*0.012);
        if(geom.w<1.5 || d<=0 || err>=limit) continue;
        float2 spatial=lerp(1-phase,phase,step);
        float w=spatial.x*spatial.y*(1-smoothstep(limit*0.35,limit,err));
        float4 hit=helperFinal.SampleLevel(pointClamp,float2(q.x,(1+q.y)/4),0);
        if(hit.a==0) continue;
        float3 colour=hit.a<0 ? min(hit.rgb,2.5) : hit.rgb;
        result+=float4(colour,1)*w;
    }
    return float4(result.rgb/max(result.a,1e-5),saturate(result.a));
}
float4 psHelperLight(VOut input) : SV_Target {
    float2 uv=input.uv;
    float4 ga=gAlbedo.SampleLevel(pointClamp,uv,0), gn=gNormal.SampleLevel(pointClamp,uv,0);
    float depth=depthBehindGlass(uv,nativeDistanceFor(uv,depthAt(uv),gn),gn);
    if(ga.a<0.5 || !matchesSceneSurface(depth,gn,uv)) return float4(0,0,0,0);
    float3 p=eye.xyz+rayAt(uv)*gn.w;
    float3 v=p-hEye.xyz; float z=dot(v,hFwd.xyz);
    if(z<=1) return float4(0,0,0,0);
    float2 huv=float2(0.5-0.5*dot(v,hLeft.xyz)/(z*hFwd.w), 0.5-0.5*dot(v,hUp.xyz)/(z*hLeft.w));
    if(any(huv<0) || any(huv>1)) return float4(0,0,0,0);
    // The four helper texels around the point (first quarter of the helper texture), weighted bilinearly, each only where it shows
    // this same surface (its distance in a is within the tolerance). A nearest-texel fetch made every sharp edge of the light (a
    // shadow's rim, the lit patch on the floor) step from texel to texel while the camera drifted, and the picture crawled.
    float2 hsz=float2(hEye.w,hUp.w);
    float2 hfp=huv*hsz-0.5;
    int2 h0=int2(floor(hfp)); float2 hfr=hfp-float2(h0);
    float lim=max(4,z*0.03);
    float4 h=float4(0,0,0,0); float hw=0;
    [unroll] for(int k=0;k<4;k++) {
        int2 hq=clamp(h0+int2(k&1,k>>1),int2(0,0),int2(hsz)-1);
        float4 t=helperLight.Load(int3(hq,0));
        float w=((k&1)!=0 ? hfr.x : 1-hfr.x)*((k&2)!=0 ? hfr.y : 1-hfr.y);
        if(t.a>0 && abs(t.a-z)<=lim) { h.rgb+=t.rgb*w; hw+=w; }
    }
    if(hw<=1e-3) return float4(0,0,0,0);
    h.rgb/=hw;
    float mark=helperLight.SampleLevel(pointClamp,float2(huv.x,(2+min(huv.y,1-0.5/hUp.w))/4),0).w;
    if(rtOcclusion.x>0) {
        int2 size=int2(hEye.w,hUp.w);
        int2 block=min((int2(huv*size)/2)*2,size-2);
        float4 bounced=helperLight.Load(int3(block+int2(0,size.y+1),0));
        if(bounced.a<-19000 && abs((-bounced.a-20000)-z)<max(24,z*0.035)) {
            float ao=aoVisibility(uv,depth,normalize(gn.xyz)).w;
            h.rgb-=min(h.rgb,bounced.rgb)*(rtOcclusion.x*(1-ao));
        }
    }
    return float4(h.rgb,mark>1.5 ? 0.75 : 1);   // 0.75: a player, who moves on its own (the denoiser keeps little history)
}
// Raw automatic reflections for the reflection denoiser: rgb = traced radiance along the mirror ray (a = 1), a = 0.25 for blocks skipped this frame, 0 where
// nothing reflects. One quarter of the 8x8 blocks trace per frame like the light pass; the temporal pass fills the rest from history.
float4 psReflect(VOut input) : SV_Target {
    float2 uv=input.uv;
    float4 ga=gAlbedo.SampleLevel(pointClamp,uv,0), gn=gNormal.SampleLevel(pointClamp,uv,0);
    float depth=depthBehindGlass(uv,nativeDistanceFor(uv,depthAt(uv),gn),gn);
    if(ga.a<0.9 || !matchesSceneSurface(depth,gn,uv)) return float4(0,0,0,0);
    float4 gp=gProps.SampleLevel(pointClamp,uv,0);
    float3 mat=float3(gp.x*rtEnvironment2.w,gp.y,0);
    if(mat.x<=0.03) return float4(0,0,0,0);
    if(((((uint)input.position.x>>3)&1u)+2u*((((uint)input.position.y>>3)&1u)))!=((uint)look.w&3u)) return float4(0,0,0,0.25);
    float3 ray=rayAt(uv); float3 rd=normalize(ray);
    float strength;
    float3 r=reflectionTerm(eye.xyz+ray*gn.w,normalize(gn.xyz),rd,mat,input.position.xy,1.0,true,strength);
    float peak=max(max(r.r,r.g),r.b); if(peak>8) r*=8/peak;   // clamp fireflies: a lone ray that hits a bright neon strip
    return float4(r,1);
}
// Reflections from the DXR helper: the bottom half of its texture holds what a mirror sees at each surface (traced with fixed rays, no noise).
// Reproject it like the light; where the thing hit is a glowing surface visible on screen, use the game's own pixel (sharp, animated screens).
Texture2D<float4> ledVideo : register(t25);
struct ReflectOut { float4 colour : SV_Target0; float4 aux : SV_Target1; };   // aux: ray length, roughness, 1 when a player is involved
bool tracedScreenReflection(float3 p,float3 r,float st,out float3 colour,out float hitDistance);
ReflectOut psHelperReflect(VOut input) {
    float2 uv=input.uv;
    float4 ga=gAlbedo.SampleLevel(pointClamp,uv,0), gn=gNormal.SampleLevel(pointClamp,uv,0);
    float depth=depthBehindGlass(uv,nativeDistanceFor(uv,depthAt(uv),gn),gn);
    if(ga.a<0.9 || !matchesSceneSurface(depth,gn,uv)) return (ReflectOut)0;
    float4 gp=gProps.SampleLevel(pointClamp,uv,0);
    if(gp.x*rtEnvironment2.w<=0.03) return (ReflectOut)0;
    float3 ray=rayAt(uv); float3 n=normalize(gn.xyz); float3 p=eye.xyz+ray*gn.w;
    bool movingReceiver=gBump.SampleLevel(pointClamp,uv,0).w<-0.5;
    if(movingReceiver) gp.z=0;   // actors use this channel for F0
    float wetRoughness=gp.y+(gp.z>0.3 ? 2 : 0);
    float st; reflectionTerm(p,n,normalize(ray),float3(gp.x*rtEnvironment2.w,gp.y,0),input.position.xy,1.0,false,st);
    float4 look=mapLookAt(mapLookSlot(uv),0);
    if(look.x>=0 || look.z>=1) {
        float3 share=mapReflectance(look,ga.rgb,gp.x*0.25,gp.y,saturate(dot(n,-normalize(ray))));
        st=saturate(max(share.x,max(share.y,share.z))*rtEnvironment2.w);
    }
    float gain=max(rtGradeDetail.y,1.2);
    float3 v=p-hEye.xyz; float z=dot(v,hFwd.xyz);
    float safeZ=max(z,1);
    float2 huv=float2(0.5-0.5*dot(v,hLeft.xyz)/(safeZ*hFwd.w), 0.5-0.5*dot(v,hUp.xyz)/(safeZ*hLeft.w));
    bool helperCovers=z>1 && all(huv>=0) && all(huv<=1);
    // the helper traces one mirror ray per 2 x 2 block (its even pixels): interpolate between those, so block and group edges do not show
    // Normal-map detail: the helper traced the flat surface. Tilting the normal by d turns the reflected ray by 2d in the
    // plane of incidence and 2d x NoV across it, so the mirror image is looked up that far away on screen.
    float3 bump=gBump.SampleLevel(pointClamp,uv,0).xyz;
    float2 shift=0;
    if(helperCovers && dot(bump,bump)>1e-8) {
        float3 view=normalize(ray), ahead=view-n*dot(view,n);
        if(dot(ahead,ahead)>1e-5) {
            ahead=normalize(ahead); float3 side=cross(n,ahead);
            float2 aheadOn=-float2(dot(n,leftAxis.xyz),dot(n,upAxis.xyz)), sideOn=-float2(dot(side,leftAxis.xyz),dot(side,upAxis.xyz));
            aheadOn=dot(aheadOn,aheadOn)>1e-6 ? normalize(aheadOn) : float2(0,-1);
            sideOn=dot(sideOn,sideOn)>1e-6 ? normalize(sideOn) : float2(1,0);
            float2 evenAt=(floor(huv*float2(hEye.w,hUp.w)*0.5)*2+0.5)/float2(hEye.w,hUp.w);   // mirror data sits on even pixels
            float len=helperLight.SampleLevel(pointClamp,float2(evenAt.x,(1+evenAt.y)/4),0).a;
            float reach=abs(len)/max(length(p-eye.xyz)+abs(len),1)*(hUp.w*0.5)/leftAxis.w;
            shift=(aheadOn*(2*dot(bump,ahead))+sideOn*(2*dot(bump,side)*saturate(-dot(view,n))))*reach;
            // A large offset can pick an adjacent strip on narrow or edge-on chrome.
            float reachCap=lerp(7,26,smoothstep(0.12,0.5,gp.y));
            float far=length(shift); if(far>reachCap) shift*=reachCap/far;
        }
    }
    float2 size=float2(hEye.w,hUp.w);
    float3 sum=0; float rayLen=0, wsum=0;
    float nearest=1e30, actor=0;   // the shortest ray of the four: at an object's edge an average belongs to neither side
    bool animatedReflection=false;
    // The unshifted taps take over gradually when the normal-map lookup
    // has little support. This avoids a hard swap on a narrow strip.
    [loop] for(int attempt=0;helperCovers && attempt<2;attempt++) {
        if(attempt==1 && (wsum>=0.7 || dot(shift,shift)<0.0625)) break;
        float attemptWeight=attempt==0 ? 1 : 1-smoothstep(0.0,0.7,wsum);
        float2 at=huv*size+(attempt==0?shift:float2(0,0))-0.5, base=floor(at*0.5)*2, f=(at-base)*0.5;
        float tolerance=attempt==0 && dot(shift,shift)>0.25 ? max(8,z*0.12) : max(4,z*0.03);
        [unroll] for(int dy=0;dy<2;dy++) {
            [unroll] for(int dx=0;dx<2;dx++) {
                float2 q=clamp((base+float2(dx,dy)*2+0.5)/size,0.5/size,1-0.5/size);
                float d=helperLight.SampleLevel(pointClamp,float2(q.x,q.y/4),0).a;
                if(d<=0 || abs(d-z)>tolerance) continue;
                // A depth range alone lets a floor borrow the mirror image of whatever stands on it (a sign, a player's
                // feet): a faint second outline beside the object. The helper's point must lie on this surface's plane.
                float3 there=hEye.xyz+(hFwd.xyz-hLeft.xyz*((q.x*2-1)*hFwd.w)+hUp.xyz*((1-q.y*2)*hLeft.w))*d;
                float planeError=abs(dot(n,there-p));
                float planeReach=lerp(1.3,4.0,gp.y)+z*lerp(0.002,0.01,gp.y);
                if(rtReflectOpt.y>0.5) planeReach*=0.7;
                float planeWeight=1-smoothstep(planeReach*0.45,planeReach,planeError);
                if(planeWeight<=0) continue;
                float4 m=helperLight.SampleLevel(pointClamp,float2(q.x,(1+q.y)/4),0);
                if(abs(m.a)<=1e-5) continue;
                float w=(dx?f.x:1-f.x)*(dy?f.y:1-f.y)*planeWeight*attemptWeight;
                if(w<=1e-5) continue;
                animatedReflection=animatedReflection || m.a<0;
                float mark=helperLight.SampleLevel(pointClamp,float2(q.x,(2+q.y)/4),0).w;   // above 1.5: a player; fraction: mirrors one
                if(mark>1.5 || frac(mark)>0.2) actor=1;
                if(abs(m.a)>0) nearest=min(nearest,abs(m.a));
                // a negative ray length marks a glowing surface: its radiance is soft-limited like the one taken from the screen
                sum+=(m.a<0 ? glowReflection(m.rgb/gain,st) : m.rgb)*w; rayLen+=abs(m.a)*w; wsum+=w;
            }
        }
    }
    float3 fallback=0;
    float hitDistance=12000;
    float coverage=smoothstep(0.01,0.4,wsum);
    [branch] if(coverage<1) {
        float3 direction=reflect(normalize(ray),normalize(n+bump));
        float3 from=p+n*2;
        if(rtReflectOpt.x<0.5 || !tracedScreenReflection(from,direction,st,fallback,hitDistance)) {
            fallback=environmentRadiance(direction,gp.y*gp.y*7)*aoSpecularVisibility(uv,depth,n,direction,gp.y);
            hitDistance=12000;
        }
        if(coverage<=0) {
            float halfAngle=1.5707963*gp.y*gp.y/(1+gp.y*gp.y);
            float spread=hitDistance*tan(halfAngle)/max(length(p-eye.xyz)+hitDistance,1)*(upAxis.w*0.5)/leftAxis.w;
            ReflectOut o;
            o.colour=float4(fallback,1+min(spread,41));
            o.aux=float4(hitDistance,wetRoughness,2,0);   // do not accumulate a fallback into a real hit
            return o;
        }
    }
    float3 radiance=sum/wsum; rayLen/=wsum;
    float3 hit=p+n*1.5+reflect(normalize(ray),normalize(n+bump))*rayLen-eye.xyz; float hz=dot(hit,forwardAxis.xyz);
    bool screenSwap=rtReflectOpt.x>0.5;   // take what is also on screen from the picture (off: only what the helper traced)
    bool sampledLed=false;
    if(rayLen<11000 && hz>1) {
        float2 suv=float2(0.5-0.5*dot(hit,leftAxis.xyz)/(hz*forwardAxis.w), 0.5-0.5*dot(hit,upAxis.xyz)/(hz*leftAxis.w));
        if(all(suv>0) && all(suv<1)) {
            float4 sn=gNormal.SampleLevel(pointClamp,suv,0);
            float4 source=gAlbedo.SampleLevel(pointClamp,suv,0);
            float3 video;
            sampledLed=visibleLed(suv,hz,video);
            float4 emission=mapLookAt(mapLookSlot(suv),1);
            if(sampledLed) radiance=glowReflection(video,st);
            else if(emission.w>0 && abs(sn.w-hz)<max(4,hz*0.02)) {
                radiance=source.rgb*denoised.SampleLevel(pointClamp,suv,0).rgb+emission.rgb;
                sampledLed=true;
            }
            else if(screenSwap && (source.a>1.5 || gProps.SampleLevel(pointClamp,suv,0).a<0.75)) {
                float2 edge=min(suv,1-suv);
                float error=max(abs(sn.w-hz),abs(depthAt(suv)-hz));
                float confidence=smoothstep(0,0.06,min(edge.x,edge.y))*(1-smoothstep(2,max(5,hz*0.018),error));
                if(confidence>0) {
                    float3 drawn=glowReflection(pow(max(image.SampleLevel(pointClamp,suv,0).rgb,0),2.2),st);
                    radiance=lerp(radiance,reflectedParticles(drawn,suv,hz,true),confidence);
                }
            }
        }
    }
    // Whatever the ray reaches that is also on screen takes what the picture shows there: the surface's finished light x
    // albedo, effects and sky from the game's frame. The helper's own estimate (nearby lights only) serves what is out of
    // view, so a reflected building or sign no longer comes and goes with the helper's light list.
    {
        float3 mirrorDir=reflect(normalize(ray),normalize(n+bump));
        bool toSky=rayLen>=11000;
        if(toSky && rtGradeDetail.w>0.5) radiance=skyWithClouds(mirrorDir,gp.y*gp.y*7);   // the loaded HDRI (or the time of day's sky and clouds) at full resolution
        float3 target=p+n*1.5+mirrorDir*(toSky ? 30000 : rayLen)-eye.xyz; float tz=dot(target,forwardAxis.xyz);
        if(!sampledLed && screenSwap && tz>1) {
            float2 tuv=float2(0.5-0.5*dot(target,leftAxis.xyz)/(tz*forwardAxis.w), 0.5-0.5*dot(target,upAxis.xyz)/(tz*leftAxis.w));
            if(all(tuv>0) && all(tuv<1)) {
                float seenDepth=depthAt(tuv);
                float2 fromEdge=min(tuv,1-tuv);
                float screenWeight=smoothstep(0.0,0.06,min(fromEdge.x,fromEdge.y));
                if(toSky) {
                    if(seenDepth>=20000 && rtGradeDetail.w<0.5)
                        radiance=lerp(radiance,pow(max(image.SampleLevel(pointClamp,tuv,0).rgb,0),2.2),screenWeight);
                }
                else {
)HLSL"
R"HLSL(                    float4 a=gAlbedo.SampleLevel(pointClamp,tuv,0), sn=gNormal.SampleLevel(pointClamp,tuv,0);
                    if(a.a>0.9 && a.a<1.5 && abs(sn.w-tz)<max(6,tz*0.02) && abs(seenDepth-tz)<max(8,tz*0.03) && gProps.SampleLevel(pointClamp,tuv,0).a>0.75) {
                        float4 lit=denoised.SampleLevel(pointClamp,tuv,0);
                        float depthError=max(abs(sn.w-tz),abs(seenDepth-tz));
                        float depthWeight=1-smoothstep(2,max(6,tz*0.02),depthError);
                        if(lit.a>=0.5) radiance=lerp(radiance,reflectedParticles(a.rgb*lit.rgb,tuv,tz,true),screenWeight*depthWeight);
                    }
                }
            }
        }
    }
    // Resolve a reflected video sample using the traced hit distance and the physical panel plane.
    // This works when the panel itself is outside the camera frame.
    uint ledW, ledH; ledVideo.GetDimensions(ledW,ledH);
    if(!sampledLed && ledW>0 && rayLen>0 && rayLen<11000) {
        float3 start=p+n*1.5, direction=reflect(normalize(ray),normalize(n+bump));
        if(direction.x>0.015) {
            float t=(-19192.5-start.x)/direction.x;
            float3 at=start+direction*t;
            float2 panelUv=float2((1025-at.y)/132,(-100-at.z)/56);
            if(t>0 && abs(t-rayLen)<clamp(rayLen*0.03,2.5,8) && all(panelUv>=0) && all(panelUv<=1)) {
                float2 edge=0.5/float2(ledW,ledH);
                radiance=glowReflection(ledVideo.SampleLevel(hitSampler,clamp(panelUv,edge,1-edge),0).rgb,st);
                animatedReflection=true;
            }
        }
    }
    // A ray that ends on a video screen takes its live picture, whether or not that spot shows on screen.
    if(rayLen>0 && rayLen<11000) {
        float3 video;
        if(ledPanelAt(p+n*1.5+reflect(normalize(ray),normalize(n+bump))*rayLen,clamp(rayLen*0.03,4,16),video)) {
            radiance=glowReflection(video,st);
            animatedReflection=true;
        }
    }
    // How far the reflection spreads on screen: the GGX lobe's half angle (90m/(1+m) degrees, m = roughness^2) over the
    // distance to the reflected surface, seen from the eye. Contact reflections stay sharp, far ones soften.
    uint screenW, screenH; image.GetDimensions(screenW,screenH);
    float m2=gp.y*gp.y, halfAngle=1.5707963*m2/(1+m2);
    float spread=rayLen*tan(halfAngle)/max(length(p-eye.xyz)+rayLen,1)*(screenH*0.5)/leftAxis.w;
    ReflectOut o;
    o.colour=float4(lerp(fallback,radiance,coverage),1+min(spread,41));
    o.aux=float4(nearest<1e29 ? nearest : rayLen,wetRoughness,movingReceiver || animatedReflection || sampledLed || coverage<0.6 ? 2 : actor,0);
    return o;
}
// Sky learning: drawn into a 64x36 target; each texel samples the game frame where the depth buffer says "sky" (a = 1); the CPU files them into a panorama.
float4 psSkySample(VOut input) : SV_Target {
    float2 uv=(floor(input.position.xy)+0.5)/float2(64,36);
    if(depthAt(uv)<20000) return float4(0,0,0,0);
    return float4(pow(max(image.SampleLevel(pointClamp,uv,0).rgb,0),2.2),1);
}
void integrateFog(float depth,float rayLength,float3 rd,float2 pixel,out float transmittance,out float3 scatter) {
    float distance=min(depth*rayLength,fog.z);
    uint count=(uint)options.x, steps=(uint)fog.w;
    float stepLength=distance/max(steps,1);
    transmittance=1; scatter=0;
    float3 environmentScatter=0;
    uint groupSize=max((steps+3)/4,1u);
    // Stable stratification removes regular depth bands without time-varying shimmer.
    float jitter=frac(52.9829189*frac(dot(floor(pixel),float2(0.06711056,0.00583715))));
    [loop] for(uint s=0;s<steps;s++) {
        float3 p=eye.xyz+rd*((s+jitter)*stepLength);
        float stepTransmittance=exp(-densityAt(p)*stepLength);
        float3 source=look.x*float3(0.48,0.60,0.75);
        [loop] for(uint i=0;i<count;i++) {
            float3 toLight; float3 energy=illumination(p,lights[i],toLight);
            source+=energy*phaseHG(dot(toLight,-rd))*fog.y;
        }
        bool sampleEnvironment=rtEnvironment.x>0.5 && rtEnvironment.w>0 && rtCounts.x>0;
        [loop] for(uint channel=0;channel<2;channel++) {
            float3 lightDirection, lightRadiance;
            if(channel==0) {
                if(rtFog.x<=0 || rtCounts.x<=0) continue;
                lightDirection=normalize(rtSun.xyz);
                lightRadiance=rtCounts.yzw*fog.y*rtFog.x*rtSun.w;
            } else {
                if(!sampleEnvironment || s%groupSize!=0) continue;
                float index=(float)(s/groupSize);
                float z=frac(jitter+index*0.61803398875);
                float phi=6.283185307*frac(jitter*7.13+index*0.7548776662);
                float xy=sqrt(max(0,1-z*z));
                lightDirection=float3(xy*cos(phi),xy*sin(phi),z);
                lightRadiance=environmentRadiance(lightDirection,5)*rtEnvironment.w;
            }
            float visibility;
            float3 incoming=rtTrace(p,lightDirection,40000,true,visibility) ? float3(0,0,0) :
                lightRadiance*phaseHG(dot(lightDirection,-rd));
            if(channel==0) source+=incoming;
            else environmentScatter=incoming;
        }
        if(sampleEnvironment) source+=environmentScatter;
        scatter+=transmittance*(1-stepTransmittance)*source;
        transmittance*=stepTransmittance;
    }
}

// Screen-space reflection fallback. Read the relit surface, the active LED, or a depth-matched emitter.
bool tracedScreenReflection(float3 p,float3 r,float st,out float3 colour,out float hitDistance) {
    colour=0; hitDistance=0;
    float s=6, before=0;
    [loop] for(uint i=0;i<32;i++) {
        float z;
        float2 suv=projectWorld(p+r*s,z);
        if(z<=2 || any(suv<=0) || any(suv>=1)) break;
        float d=depthAt(suv);
        if(z>d && before>0) {
            float lo=before, hi=s;
            [loop] for(int step=0;step<4;step++) {
                float mid=(lo+hi)*0.5, midDepth;
                float2 midUv=projectWorld(p+r*mid,midDepth);
                if(midDepth>depthAt(midUv)) hi=mid;
                else lo=mid;
            }
            suv=projectWorld(p+r*hi,z);
            d=depthAt(suv);
            float2 edge=min(suv,1-suv);
            float thickness=clamp(d*0.012,3,24);
            float confidence=smoothstep(0,0.05,min(edge.x,edge.y))*(1-smoothstep(thickness*0.25,thickness,abs(z-d)));
            if(confidence<=0.01) return false;
            float3 video;
            hitDistance=hi;
            if(visibleLed(suv,d,video)) {
                colour=lerp(environmentRadiance(r,2),glowReflection(video,st),confidence);
                return true;
            }
            float4 a=gAlbedo.SampleLevel(pointClamp,suv,0), n=gNormal.SampleLevel(pointClamp,suv,0);
            if(a.a<0.9 || abs(n.w-d)>=max(4,d*0.03)) return false;
            float openness=gProps.SampleLevel(pointClamp,suv,0).a;
            float4 emission=mapLookAt(mapLookSlot(suv),1);
            if(emission.w>0) colour=a.rgb*denoised.SampleLevel(pointClamp,suv,0).rgb+emission.rgb;
            else if(a.a>=1.5 || openness<0.75)
                colour=glowReflection(pow(max(image.SampleLevel(pointClamp,suv,0).rgb,0),2.2),st);
            else {
                float4 light=denoised.SampleLevel(pointClamp,suv,0);
                if(rtControl.x<7.5 || light.a<0.5) return false;
                colour=a.rgb*light.rgb;
            }
            colour=lerp(environmentRadiance(r,2),reflectedParticles(colour,suv,d,false),confidence);
            return true;
        }
        if(z<=d) before=s;
        s*=1.18;
    }
    return false;
}
// The ray tracer's mirror image for a pane or water surface at world point p (traced once per 2 x 2 pixels), share st.
bool helperPane(float3 p,float3 n,float3 direction,float st,out float3 colour) {
    colour=0;
    if(hFlags.x<0.5) return false;
    float3 v=p-hEye.xyz; float z=dot(v,hFwd.xyz);
    if(z<=1) return false;
    float2 huv=float2(0.5-0.5*dot(v,hLeft.xyz)/(z*hFwd.w), 0.5-0.5*dot(v,hUp.xyz)/(z*hLeft.w));
    if(any(huv<0) || any(huv>1)) return false;
    float2 size=float2(hEye.w,hUp.w), at=huv*size-0.5, base=floor(at*0.5)*2, f=(at-base)*0.5;
    float gain=max(rtGradeDetail.y,1.2); float3 sum=0; float wsum=0, glowWeight=0;
    [unroll] for(int dy=0;dy<2;dy++) {
        [unroll] for(int dx=0;dx<2;dx++) {
            float2 q=clamp((base+float2(dx,dy)*2+0.5)/size,0.5/size,1-0.5/size);
            float4 m=helperFinal.SampleLevel(pointClamp,float2(q.x,(3+q.y)/4),0);
            if(m.a==0 || abs(abs(m.a)-z)>max(6,z*0.05)) continue;
            float w=(dx?f.x:1-f.x)*(dy?f.y:1-f.y)+0.001;
            sum+=(m.a<0 ? glowReflection(m.rgb/gain,st) : m.rgb)*w; wsum+=w;
            if(m.a<0) glowWeight+=w;
        }
    }
    if(wsum<=0) return false;
    // The glass helper stores pane depth, so trace the reflection hit when it reports an emitter.
    if(glowWeight>0.5*wsum) {
        float3 start=p+n*1.5, video;
        float hitDistance;
        [branch] if(rtTrace(start,direction,12000,false,hitDistance)) {
            float3 hitAt=start+direction*hitDistance;
            bool shown=ledPanelAt(hitAt,7,video);   // the screen itself: whole even where someone stands in front of it
            if(!shown) shown=visibleLedAt(hitAt,video);
            if(shown) { colour=glowReflection(video,st); return true; }
        }
    }
    colour=sum/wsum; return true;
}
// What a pane or water mirrors: the ray tracer's answer, else the screen march, else the sky. Written as one condition
// (!helperPane && !paneReflection) HLSL ran both, and the screen march replaced the traced picture.
float3 paneMirror(float3 at,float3 n,float3 from,float3 direction,float share) {
    float3 colour;
    [branch] if(helperPane(at,n,direction,share,colour)) return colour;
    float hitDistance;
    if(tracedScreenReflection(from,direction,share,colour,hitDistance)) return colour;
    float3 sky=skyWithClouds(direction,1);
    if(hFlags.x<0.5) return sky;
    // Nothing traced or on screen: the sky only where the sky can be seen. In a garage or under an overhang the window mirrored
    // the HDRI sky (bright blue windows in a dark car park); there the room's own light, as the traced surroundings carry it.
    float3 around=surroundLight(at);
    float vis=smoothstep(0.1,0.7,dot(around,float3(0.299,0.587,0.114))/max(dot(environmentRadiance(float3(0,0,1),6),float3(0.299,0.587,0.114)),1e-3));
    return lerp(around,sky,vis);
}
// The game's own picture without its own highlights: a pixel far brighter than the 4 around it (2 px away) is the game's
// baked shine or reflection (white sparkles on blood and wet floors, glints on paint), held to 1.3 x their mean, colour kept.
// Every path that takes a surface's colour from the game's picture uses this before dividing out the baked light, so what
// is left is the colour alone and only the traced light shows on it.
float3 withoutOldShine(float3 c,float2 uv,Texture2D<float4> from) {
    const float3 Y=float3(0.2126,0.7152,0.0722); float m=0;
    [unroll] for(int k=0;k<4;k++) m+=dot(pow(max(from.SampleLevel(pointClamp,uv+float2(k==0 ? 2 : (k==1 ? -2 : 0),k==2 ? 2 : (k==3 ? -2 : 0))/float2(eye.w,upAxis.w),0).rgb,0),2.2),Y);
    float l=dot(c,Y), cap=1.3*m*0.25;
    return l>cap && l>1e-5 ? c*(cap/l) : c;
}
// Players and weapons (v707). The helper traced them in an older pose, so a look-up at a pixel's own place flipped between "found" and
// "missing" as they moved, and the light, the direction it comes from and the highlight on rifles and gloves flickered with it. This is
// one wide, soft look-up instead: 5 x 5 taps, 4 texels apart, over the players' triangles only (the helper marks them in its third
// quarter). Returns how much of it found a player (0..1); light = their light there, support = the main light's direction (xyz, w = sure).
// (v713, v714) the look-up reads either the helper's own texture (its marker band is 2 heights down) or the plugin's smoothed copy of the light (1 height
// down); cEye.. is the camera the texture was traced from.
float actorHelperTrace(Texture2D<float4> tex,float4 cEye,float4 cFwd,float4 cLeft,float4 cUp,int markBand,float3 p,out float3 light,out float4 support) {
    light=0; support=float4(0,0,0,1);
    float3 at=p-cEye.xyz; float z=dot(at,cFwd.xyz);
    if(z<=1) return 0;
    float2 q=float2(0.5-0.5*dot(at,cLeft.xyz)/(z*cFwd.w),0.5-0.5*dot(at,cUp.xyz)/(z*cLeft.w));
    if(any(q<0) || any(q>1)) return 0;
    int2 size=int2(cEye.w,cUp.w);
    int2 middle=int2(q*size);
    float3 lightSum=0, dirSum=0; float dirSure=0, weightSum=0, dirWeight=0;
    [loop] for(uint k=0;k<25;k++) {
        int2 offset=int2((int)(k%5)-2,(int)(k/5)-2);
        int2 tap=clamp(middle+offset*4,int2(0,0),size-1);
        float4 mark=tex.Load(int3(tap+int2(0,size.y*markBand),0));
        if(mark.w<1.5) continue;
        float4 seen=tex.Load(int3(tap,0));
        if(seen.a<=0) continue;
        float2 spread=(float2)offset;
        float w=exp(-0.12*dot(spread,spread))*(1-smoothstep(max(6,z*0.08),max(18,z*0.24),abs(seen.a-z)));
        lightSum+=min(seen.rgb,4)*w; weightSum+=w;
        if(mark.w>=2) { dirSum+=mark.xyz*w; dirSure+=saturate((mark.w-2)/0.9)*w; dirWeight+=w; }
    }
    if(weightSum>1e-4) light=lightSum/weightSum;
    if(dirWeight>1e-4) support=lerp(float4(0,0,0,1),float4(dirSum/dirWeight,dirSure/dirWeight),smoothstep(0.03,0.35,saturate(dirWeight/6)));
    return saturate(weightSum/6);
}
// The light on the players changed in a step every time the helper's next trace replaced the last one (about 8 times a second in a big scene), and with
// the camera. v714: the plugin smooths it over time (RtHelper.inl) in a texture of its own; this reads that when hFade.z says it is there, else the helper's.
float actorHelperWide(float3 p,out float3 light,out float4 support) {
    light=0; support=float4(0,0,0,1);
    if(hFlags.x<0.5) return 0;
    [branch] if(hFade.z<0.5) return actorHelperTrace(helperFinal,hEye,hFwd,hLeft,hUp,2,p,light,support);
    return actorHelperTrace(helperSmooth,hEye,hFwd,hLeft,hUp,1,p,light,support);
}
)HLSL";
// (second half: one string literal is limited to 64 KB by the compiler)
inline constexpr char LIGHTING_LAB_SHADER_B[] = R"HLSL(
// Anti-aliasing of the composite's silhouettes. image = the finished composite; depthMS = the game's multisampled depth.
float sampleDistance(int2 px,int s) {
    float z=depthMS.Load(px,s), mode=options.y-3;
    if(mode<0.5) return min(z>0 ? z : 40000.0, 40000.0);
    return min(hardwareDistance(z,mode),40000.0);
}
float4 psEdges(VOut input) : SV_Target {
    int2 px=int2(input.position.xy);
    float3 centre=image.Load(int3(px,0)).rgb;
    uint w,h,samples; depthMS.GetDimensions(w,h,samples);
    uint n=min(samples,8u);
    float lowest=1e9, highest=0;
    [loop] for(uint s=0;s<n;s++) { float d=sampleDistance(px,s); lowest=min(lowest,d); highest=max(highest,d); }
    if(highest<=lowest*1.04+3) return float4(centre,1);   // one surface covers the whole pixel
    float split=sqrt(lowest*highest), nearShare=0;
    [loop] for(uint s=0;s<n;s++) nearShare+=sampleDistance(px,s)<split ? 1 : 0;
    nearShare/=n;
    float3 nearSum=0, farSum=0; float nearWeight=0, farWeight=0;
    [loop] for(int dy=-2;dy<=2;dy++) {
        [loop] for(int dx=-2;dx<=2;dx++) {
            if(dx==0 && dy==0) continue;
            int2 q=clamp(px+int2(dx,dy),int2(0,0),int2(w-1,h-1));
            float a=sampleDistance(q,0), b=a;
            [loop] for(uint neighbourSample=1;neighbourSample<n;neighbourSample++) {
                float d=sampleDistance(q,neighbourSample);
                a=min(a,d); b=max(b,d);
            }
            if(b>a*1.04+3) continue;
            float weight=1.0/(dx*dx+dy*dy);
            if(abs(a-lowest)<=lowest*0.06+4) { nearSum+=image.Load(int3(q,0)).rgb*weight; nearWeight+=weight; }
            else if(abs(a-highest)<=highest*0.06+4) { farSum+=image.Load(int3(q,0)).rgb*weight; farWeight+=weight; }
        }
    }
    if(nearWeight<=0 || farWeight<=0) return float4(centre,1);
    return float4(lerp(farSum/farWeight,nearSum/nearWeight,nearShare),1);
}

// The ray tracer's finished picture (path tracing, pathtrace.hlsl). The game's own pixel stays where the tracer has
// nothing: the sky, players (no textures for them yet) and whatever stands in front of the surface it saw (weapons, loose
// props, leaves). The game's effects go on top.
float4 pathPicture(float2 uv,float depth) {
    int2 size=int2(hEye.w+0.5,hUp.w+0.5);
    float4 traced=helperFinal.Load(int3(min((int2)(uv*(float2)size),size-1),0));
    float z=abs(traced.a);
    float3 game=image.SampleLevel(pointClamp,uv,0).rgb;
    if(depth>=20000 || z<=0 || traced.a<0 || depth<z-(0.8+z*0.012)) return float4(game,1);
    float3 colour=traced.rgb;
    uint fxW=0, fxH=0; fxWhite.GetDimensions(fxW,fxH);
    if(fxW>0) {
        float3 own=fxBlack.SampleLevel(pointClamp,uv,0).rgb, through=saturate(fxWhite.SampleLevel(pointClamp,uv,0).rgb-own);
        colour=colour*through+own;
    }
    return float4(colour,1);
}
// ---- Players and weapons: a physically based surface for each kind of material -------------------------------------------
// kind (RtActorKind): 1 skin, 2 eye, 3 glass and goggles, 4 cloth, 5 leather and rubber, 6 webbing and gear, 7 hard
// plastic, 8 weapon, 9 other. props = (reflects, roughness, specular reflectance, openness). light = the ray traced light
// arriving (albedo x light is the matte picture). GGX highlight from the direction most light comes from (Walter 2007,
// Schlick Fresnel), reflections of the room weighted by Karis' environment BRDF fit, specular occlusion (Lagarde 2014).
float2 environmentBrdf(float roughness,float nv) {
    float4 r=roughness*float4(-1,-0.0275,-0.572,0.022)+float4(1,0.0425,1.04,-0.04);
    float a004=min(r.x*r.x,exp2(-9.28*nv))*r.x+r.y;
    return float2(-1.04,1.04)*a004+r.zw;
}

// The user's settings per material (RtActorLookBinding): actorPick.x = the picked slot; a: metallic, sheen (-1: automatic),
// clear coat; b: colour factor.
cbuffer ActorLooks : register(b7) { float4 actorPick; float4 actorLookA[128]; float4 actorLookB[128]; };
float3 actorSurface(int kind,float3 albedo,float3 light,float3 n,float3 flat,float3 rd,float4 support,float4 props,float2 uv,float4 look) {
    const float3 luma=float3(0.299,0.587,0.114);
    float3 v=-rd; float nv=saturate(dot(n,v))+1e-4;
    float rough=props.y, f0=props.z, open=saturate((props.w-0.76)/0.24);
    if(kind==4) rough=lerp(0.72,0.92,saturate((rough-0.62)/0.33));   // matte (v723; was 0.45: chalky camo under one strong light); the sheen is the fibre term
    if(kind==1) { f0=0.028; rough=clamp(rough,0.38,0.6); }   // skin: F0 0.028 and an oily layer of moderate gloss (UE4 skin)
    float amount=length(support.xyz);
    float3 l=normalize(flat+float3(0,0,1.05));
    float directional=0.25;
    if(amount>0.05) {
        l=normalize(lerp(l,support.xyz/max(amount,1e-4),smoothstep(0.05,0.35,amount)));
        directional=lerp(0.25,saturate(amount),smoothstep(0.05,0.35,amount));
    }
    bool ownMetal=look.x>=0;
    float metal=ownMetal ? saturate(look.x) : (kind==8 ? smoothstep(0.08,0.22,f0) : 0);
    float3 hue=albedo/max(max(albedo.r,max(albedo.g,albedo.b)),0.05);
    float3 F0=lerp(f0.xxx,saturate(lerp(1,hue,0.5)*(ownMetal ? clamp(f0*2.5,0.55,0.85) : clamp(f0*2.5,0.3,0.75))),metal);
    float3 diffuse=albedo*light*(1-(ownMetal ? 0.95 : 0.75)*metal)*(1-0.5*f0);
    // The normal map against the real light: the traced light is for the smooth triangle, so the mapped normal takes more or
    // less of it by how it faces the main light direction (wrapped, so shaded folds keep the room's soft light).
    diffuse*=lerp(1,clamp((dot(n,l)*0.6+0.4)/max(dot(flat,l)*0.6+0.4,0.15),0.45,1.8),directional);
    if(kind==1) {   // light scatters under skin: warmth where it turns away from the light
        float turning=saturate(1-saturate(dot(flat,l)+0.2));
        diffuse*=1+float3(0.30,0.07,0.03)*turning*directional;
    }
    float3 h=normalize(l+v); float nl=saturate(dot(n,l)), nh=saturate(dot(n,h)), vh=saturate(dot(v,h));
    float a=max(rough,0.2); a*=a;
    float spread=nh*nh*(a*a-1)+1, d=a*a/max(3.14159265*spread*spread,1e-5);
    if(kind==1) {   // skin: two specular lobes, 0.75x and 1.3x the roughness mixed 85 / 15 (Kelemen & Szirmay-Kalos; UE4 dual specular)
        float a0=a*0.5625, a1=min(a*1.69,1), s0=nh*nh*(a0*a0-1)+1, s1=nh*nh*(a1*a1-1)+1;
        d=0.85*a0*a0/max(3.14159265*s0*s0,1e-5)+0.15*a1*a1/max(3.14159265*s1*s1,1e-5);
    }
    float k=a*0.5, visible=0.25/max((nl*(1-k)+k)*(nv*(1-k)+k),1e-4);
    float3 F=F0+(1-F0)*pow(1-vh,5);
    float3 irradiance=3.14159265*light*directional/max(saturate(dot(flat,l)),0.35);
    float shine=(kind==2 || kind==3) ? 1.0 : clamp(actorPick.y,0.0,2.0)*0.6;   // "Shine on players" (v723); eyes and goggles keep their glints
    float3 highlight=min(d*visible,16)*F*irradiance*nl*lerp(0.3,1,open)*shine;
    // the room in the surface: the traced mirror image, blurred by roughness; rough surfaces see the average light
    float4 seen=gReflect.SampleLevel(pointClamp,uv,0);
    float3 room=seen.a>=0.5 ? seen.rgb : light;
    float limit=lerp(30,4,saturate(rough*2))*dot(light,luma)+0.05;   // a rough facet that happens to face a lamp must not sparkle
    room*=min(1,limit/max(dot(room,luma),1e-4));
    room=lerp(room,light,smoothstep(0.55,0.9,rough));
    float2 ab=environmentBrdf(rough,nv);
    float occluded=saturate(pow(nv+open,exp2(-16*rough-1))-1+open);
    float3 reflected=room*(F0*ab.x+ab.y)*occluded;
    if(kind==2 || kind==3) reflected+=room*(0.04+0.96*pow(1-nv,5))*1.5*occluded;   // the clear glossy face of goggles and eyes
    reflected+=room*(0.04+0.96*pow(1-nv,5))*2*saturate(look.z)*occluded;   // the user's clear coat
    // cloth and webbing: loose fibres catch light at grazing angles
    float sheen=look.y>=0 ? look.y : (kind==4 ? 0.30 : (kind==6 ? 0.16 : (kind==5 ? 0.06 : 0)));
    // Charlie sheen (Estevez & Kulla 2017) with Ashikhmin's visibility: fibres glow along the light's grazing side, not only
    // at the outline. The room's part stays the soft rim it was.
    float sa=max(lerp(0.35,0.7,rough),0.07), sinH=sqrt(saturate(1-nh*nh));
    float charlie=(2+1/sa)*pow(sinH,1/sa)/(2*3.14159265)/max(4*(nl+nv-nl*nv),1e-3);
    float3 cloth=albedo*0.9+0.015;   // the fibres' own colour: a grey offset washed orange camo out to grey-blue
    float3 fuzz=sheen*open*cloth*(min(charlie,3)*irradiance*nl*0.7+light*0.9*pow(1-nv,4));
    return diffuse+highlight+reflected*saturate(rtEnvironment2.w)+fuzz;
}
// ---- Lights made by effects: explosions, muzzle flashes, fire, sparks (FxLights.inl) --------------------------------------
// What effect light k brings to p, with the way to it. Range > 0: one of the game's own effect lights, fading to nothing at
// its range; else a glowing patch of the picture, a disk of the stored area.
float3 fxArrive(uint k,float3 p,out float3 to,out float4 where) {
    where=fxLights.Load(int3(k,0,0)); float4 what=fxLights.Load(int3(k,1,0));
    to=where.xyz-p; float d2=dot(to,to);
    if(what.a>0) { float x=d2/(what.a*what.a), fade=saturate(1-x*x); return what.rgb*(fade*fade/(1+d2/(0.09*what.a*what.a))); }
    if(where.w<=0) return 0;
    float area=max(where.w,220); return min(what.rgb*area/(3.14159265*d2+area),4);
}
// The ray tracer's shadow test for each effect light (helper.hlsl: one bit per light, in the glass band at x + 1 of each
// shared point): nine traced points around p that lie on this surface. Neighbouring points test different spots of the
// source (a pattern two points wide); along each axis the weights (1-t)/2, 1/2, t/2 give both parities exactly half
// wherever p falls, so each spot counts the same: a soft edge without pattern.
bool fxMasks(float3 p,out uint bits[9],out float weight[9]) {
    [unroll] for(uint u=0;u<9;u++) { bits[u]=0; weight[u]=0; }
    float3 v=p-hEye.xyz; float z=dot(v,hFwd.xyz);
    if(hFlags.x<1.1 || z<=1) return false;   // (a helper that does not trace effect lights leaves hFlags.x at 1)
    float2 huv=float2(0.5-0.5*dot(v,hLeft.xyz)/(z*hFwd.w), 0.5-0.5*dot(v,hUp.xyz)/(z*hLeft.w));
    if(any(huv<0) || any(huv>1)) return false;
    float2 size=float2(hEye.w,hUp.w), at=(huv*size-0.5)*0.5-0.5, first=floor(at), t=at-first;   // in shared points
    float3 across=float3((1-t.x)*0.5,0.5,t.x*0.5), down=float3((1-t.y)*0.5,0.5,t.y*0.5);
    float total=0;
    [unroll] for(uint k=0;k<9;k++) {
        float4 h=helperFinal.Load(int3((int2)clamp((first+float2(k%3,k/3))*2,0,size-2)+int2(1,3*(int)size.y),0));
        if(h.b<0.5 || abs(h.a-z)>max(5,z*0.03)) continue;
        bits[k]=(uint)(h.r+0.5)|((uint)(h.g+0.5)<<8);
        weight[k]=across[k%3]*down[k/3]+0.0001; total+=weight[k];
    }
    [unroll] for(uint m=0;m<9;m++) weight[m]/=max(total,1e-5);
    return total>0;
}
// ---- The game's particles, bullet marks and blood, composited in scene light (EffectLayer.inl) ----------------------------
// The layer over black and over white gives what the effects add (own) and how much shows through (T). The additive part
// (fire, sparks) is light of its own; the rest is a scattering body: its colour from the game's picture, its light from the
// ray tracer's froxel volume at the particle's depth (shadowed lamps, sun, bounce: the same volume that lights the fog),
// plus explosions and muzzle flashes. Premultiplied "over" compositing: result = surface x T + body x air + glow, with the
// air between eye and particle added for the covered share (Cantlay 2007; Wronski 2014 / Hillaire 2015).
float particleLight(float3 p,out float3 light) {
    light=0;
    float3 v=p-hEye.xyz; float z=dot(v,hFwd.xyz);
    if(hFlags.x<1.1 || hFlags.x>1.5 || z<=1) return 0;
    uint wide=(uint)(hEye.w+0.5)/2, high=(uint)(hUp.w+0.5)/2, rows=(uint)(hUp.w+0.5);
    uint3 g=wide*high>=128*72*48 ? uint3(128,72,48) : uint3(80,45,32);
    float2 huv=float2(0.5-0.5*dot(v,hLeft.xyz)/(z*hFwd.w), 0.5-0.5*dot(v,hUp.xyz)/(z*hLeft.w));
    float2 edge=min(huv,1-huv);
    if(any(edge<=0)) return 0;
    float2 at=clamp(huv*(float2)g.xy-0.5,0,(float2)g.xy-1); uint2 b=(uint2)at; float2 f=at-(float2)b;
    float slice=clamp(sqrt(saturate((z-8)/max(hFlags.z-8,1)))*g.z-0.5,0,(float)g.z-1);
    uint low=(uint)slice; float fz=slice-low, total=0;
    [loop] for(uint c=0;c<8;c++) {
        uint3 q=uint3(min(b+uint2(c&1,(c>>1)&1),g.xy-1),min(low+(c>>2),g.z-1));
        uint n=q.x+g.x*(q.y+g.y*q.z);
        float w=((c&1)?f.x:1-f.x)*(((c>>1)&1)?f.y:1-f.y)*((c>>2)?fz:1-fz);
        float4 cell=helperFinal.Load(int3(2*(n%wide)+1,3*rows+2*(n/wide)+1,0));
        if(cell.a>0.5) { light+=cell.rgb*w; total+=w; }
    }
    light/=max(total,1e-4);
    return smoothstep(0.05,0.4,total)*smoothstep(0,0.065,min(edge.x,edge.y));
}
// The colour buffers are resolved across MSAA samples. Read the covered
// depth samples too, so sample zero cannot make a sprite edge switch depth.
float effectDepthAt(float2 uv,float sceneDepth,bool mirror,bool additive,out float confidence) {
    uint w,h,samples;
    if(additive) fxAdditiveDepth.GetDimensions(w,h,samples);
    else fxDepth.GetDimensions(w,h,samples);
    confidence=0;
    if(w==0 || h==0 || samples==0) return sceneDepth;
)HLSL"
R"HLSL(    int2 pixel=min(int2(saturate(uv)*float2(w,h)),int2(w,h)-1);
    float weights=0, total=0, coveredSamples=0;
    float mode=options.y>=3 ? options.y-3 : options.y;
    [loop] for(uint sampleIdx=0;sampleIdx<samples;sampleIdx++) {
        float raw=additive ? fxAdditiveDepth.Load(pixel,sampleIdx) : fxDepth.Load(pixel,sampleIdx);
        float z=mode<0.5 ? raw : hardwareDistance(raw,mode);
        if(z<=2 || z>=20000 || z>sceneDepth+12) continue;
        float wSample=1-smoothstep(2,12,z-sceneDepth);
        if(mirror) wSample*=1-smoothstep(135,250,sceneDepth-z);
        total+=min(z,sceneDepth)*wSample;
        weights+=wSample;
        coveredSamples+=1;
    }
    confidence=saturate(weights/max(mirror ? coveredSamples : samples,1));
    return weights>1e-5 ? total/weights : sceneDepth;
}
Texture2D<float4> smokeDepthGuide : register(t44);
SamplerState smokeGuideSampler : register(s3);
float visibleSmokeDepth(float2 uv,float sceneDepth,out float confidence) {
    float2 guide=max(smokeDepthGuide.SampleLevel(smokeGuideSampler,uv,0).xy,0);
    float z=guide.x/max(guide.y,1e-5);
    confidence=smoothstep(0.002,0.04,guide.y)*
               (1-smoothstep(2,max(12,sceneDepth*0.08),z-sceneDepth));
    // Confidence fades the light, never moves the smoke through the light field.
    return confidence>0 ? clamp(z,2,sceneDepth) : sceneDepth;
}

// The game's baked light around a pixel: its own picture over the G-buffer's albedo on plain map surfaces nearby (as view
// 10 measures it). Dividing a game pixel by it leaves roughly the surface's colour, which the traced light can then light:
// rubble, painted vehicles and objects the G-buffer lacks kept the game's baked brightness and glowed on dark traced maps.
float bakedLightNear(float2 uv) {
    // Only surfaces about as far away as the pixel itself, and only where they are most of what is around it (v709): a dark
    // rock or palm trunk in front of open water gave the water within 14 px of it that rock's dim baked light, and the water
    // divided by it came out as a pale blue band round everything standing in front of it.
    float2 t=float2(14/eye.w,14/upAxis.w); float sg=0, sa=0, found=0; const float d0=depthAt(uv);
    [loop] for(int k=0;k<8;k++) {
        float a=k*0.785398; float2 q=uv+float2(cos(a),sin(a))*t;
        float4 g=gAlbedo.SampleLevel(pointClamp,q,0);
        if(g.a<0.9 || g.a>1.05 || (g.a>=0.93 && g.a<0.99)) continue;
        if(abs(gNormal.SampleLevel(pointClamp,q,0).w-d0)>max(24,d0*0.2)) continue;
        sg+=dot(pow(max(image.SampleLevel(pointClamp,q,0).rgb,0),2.2),float3(0.299,0.587,0.114));
        sa+=dot(g.rgb,float3(0.299,0.587,0.114)); found+=1;
    }
    return sa>0.02 ? lerp(1.0,clamp(sg/sa,0.05,4.0),smoothstep(1.5,5.5,found)) : 1.0;
}
// A pixel the G-buffer does not shade itself, taken from the game's picture (car paint, glass props, decals on vehicles): its
// baked shine and light are taken out (highlights held down, divided by the game's baked light around it) and the traced light
// of the surface goes in. Never the game's own lighting or reflections while ray tracing is on.
float3 relitGamePixel(float3 shown,float2 uv) {
    shown=withoutOldShine(shown,uv,image);
    float2 o=3/float2(eye.w,upAxis.w); float4 lit=0;
    [unroll] for(int k=0;k<4;k++) { float4 l=denoised.SampleLevel(pointClamp,uv+o*float2(k&1 ? 1 : -1,k&2 ? 1 : -1),0); if(l.a>=0.5) lit+=float4(l.rgb,1); }
    if(lit.a<=0) return shown;
    float3 l=lit.rgb/lit.a; float y=dot(l,float3(0.2126,0.7152,0.0722));
    float3 tint=y>1e-4 ? l/y : 1;
    return shown*clamp(y/bakedLightNear(uv),0.02,2.5)*lerp(1,tint,0.4);
}
float3 relitParticleBody(float3 drawn,float3 arriving) {
    float shine=dot(drawn,float3(0.299,0.587,0.114));
    float3 albedo=min(drawn/max(shine,0.004),2)*clamp(0.2+shine*1.6,0.12,0.9);
    // Keep the dark and transparent texels of a card dark when a light passes by.
    return lerp(drawn,albedo*arriving,saturate(rtReflectOpt.w)*smoothstep(0.012,0.075,shine));
}
// A screen contribution can carry the effects that are close to its validated hit.
float3 reflectedParticles(float3 colour,float2 uv,float depth,bool relight) {
    uint w,h; fxWhite.GetDimensions(w,h);
    if(w==0) return colour;
    float3 own=max(fxBlack.SampleLevel(pointClamp,uv,0).rgb,0);
    float3 cover=1-saturate(fxWhite.SampleLevel(pointClamp,uv,0).rgb-own);
    float amount=max(cover.r,max(cover.g,cover.b));
    if(amount<=0 && all(own<=0)) return colour;
    float confidence;
    float effectZ=effectDepthAt(uv,depth,true,false,confidence);
    float3 glow=clamp(fxGlow.SampleLevel(pointClamp,uv,0).rgb,0,own);
    float3 drawn=pow(saturate((own-glow)/max(amount,1e-5)),2.2), arriving;
    if(relight && amount>0 && confidence>0) {
        float lit=particleLight(eye.xyz+rayAt(uv)*effectZ,arriving);
        drawn=lerp(drawn,relitParticleBody(drawn,arriving),lit);
    }
    float glowConfidence=0;
    if(any(glow>0)) effectDepthAt(uv,depth,true,true,glowConfidence);
    return colour*(1-cover*confidence)+drawn*amount*confidence+pow(glow,2.2)*1.8*glowConfidence;
}
float3 particlesOver(float3 hdr,float2 uv,float depth) {
    uint w=0,h=0; fxWhite.GetDimensions(w,h);
    if(w==0) return hdr;
    float3 own=max(fxBlack.SampleLevel(pointClamp,uv,0).rgb,0), through=saturate(fxWhite.SampleLevel(pointClamp,uv,0).rgb-own);
    if(all(own<=0) && all(through>=1)) return hdr;
    const float3 luma=float3(0.299,0.587,0.114);
    float3 glow=clamp(fxGlow.SampleLevel(pointClamp,uv,0).rgb,0,own);
    float3 cover=1-through, body=own-glow;
    float amount=max(cover.r,max(cover.g,cover.b)), depthConfidence;
    float effectZ=visibleSmokeDepth(uv,depth,depthConfidence);
    float3 at=eye.xyz+rayAt(uv)*min(effectZ,20000);
    float3 drawn=pow(saturate(body/max(amount,1e-5)),2.2);   // the body's own colour, as the game drew it
    float3 bodyLight=drawn, flashes=0;
    const float opacityWeight=smoothstep(0.0,0.14,amount);
    if(amount>0 && rtReflectOpt.w>0) {
        // The sprite depth guide is for fog compositing. Do not turn its support
        // into a brightness mask. Sample the room on a stable point along the ray
        // and estimate flash scattering over the visible ray segment.
        float3 ray=rayAt(uv), arriving;
        float maxZ=clamp(depth,4,20000);
        float ambientZ=min(maxZ*0.55,256);
        // The guide holds the nearest effect's depth, so smoke seen through a closer particle (rain, dust) would take the
        // light at that closer point, often in shade or inside a pillar, and turn dark. Sample the ray at the guide's depth,
        // between it and the surface, and at a stable room point; the brightest share that is valid lights the body.
        float nearZ=depthConfidence>0.3 ? clamp(effectZ,4,maxZ) : ambientZ;
        float3 l0,l1,l2;
        float c0=particleLight(eye.xyz+ray*nearZ,l0);
        float c1=particleLight(eye.xyz+ray*lerp(nearZ,maxZ,0.5),l1);
        float c2=particleLight(eye.xyz+ray*ambientZ,l2);
        arriving=max(l0*step(0.01,c0),max(l1*step(0.01,c1),l2*step(0.01,c2)));
        float volumeConfidence=max(c0,max(c1,c2));
        // (not weighted by opacity: faint mist, as from falling water, kept the game's bright baked colour and showed as a
        // grey veil over the darker traced room)
        bodyLight=lerp(drawn,relitParticleBody(drawn,arriving),volumeConfidence);   // (was max(drawn,...): never darker than the game drew it, so smoke glowed on dark traced maps)
        uint lw=0,lh=0; fxLights.GetDimensions(lw,lh);
        if(lw>0) [loop] for(uint k=0;k<16;k++) {
            float4 source=fxLights.Load(int3(k,0,0)), light=fxLights.Load(int3(k,1,0));
            if(source.w<=0 && light.a<=0) continue;
            float nearest=clamp(dot(source.xyz-eye.xyz,ray)/dot(ray,ray),4,maxZ);
            float3 to; float4 where;
            float visible=1-smoothstep(2,24,dot(source.xyz-eye.xyz,forwardAxis.xyz)-maxZ);
            flashes+=fxArrive(k,eye.xyz+ray*nearest,to,where)*visible;
        }
    }
    {   // marks lying on a surface (blood, water, scorch, bullet holes): the game's colour under its baked light is taken back to
        // the mark's own colour and lit with the surface's traced light, as the surface under it is (they kept the old shading)
        float4 lit=denoised.SampleLevel(pointClamp,uv,0);
        float onSurface=depthConfidence*(1-smoothstep(max(3,depth*0.006),max(10,depth*0.02),abs(effectZ-depth)));
        if(lit.a>=0.5 && onSurface>0.01 && depth<20000)
            bodyLight=lerp(bodyLight,min(withoutOldShine(drawn,uv,fxBlack)/bakedLightNear(uv),1.0)*lit.rgb,onSurface);
    }
    {   // bright, warm bodies are flames (blended, not added): they give light of their own, whatever the room
        float3 seen=saturate(body/max(amount,1e-5));
        float flame=smoothstep(0.55,0.85,seen.r)*smoothstep(0.15,0.4,(seen.r-seen.b)/max(seen.r,0.01))*step(seen.b,seen.g+0.05);
        bodyLight=lerp(bodyLight,drawn*1.8,flame);
    }
    float4 air=fogSample(at);
    if(depthConfidence<0.999 && effectZ<depth) {
        float3 solidPoint=eye.xyz+rayAt(uv)*min(depth,20000);
        air=lerp(fogSample(solidPoint),air,depthConfidence);
    }
    // Scatter flash light through the existing smoke coverage even with the fog volume off.
    float3 scatter=relitParticleBody(drawn,flashes/(1+flashes))-relitParticleBody(drawn,0);
    float3 added=(bodyLight+scatter*opacityWeight)*amount*saturate(air.a);
    if(any(glow>0)) {
        float glowConfidence;
        float glowZ=effectDepthAt(uv,depth,false,true,glowConfidence);
        float glowT=glowConfidence>0 ? fogSample(eye.xyz+rayAt(uv)*min(glowZ,20000)).a : air.a;
        added+=pow(glow,2.2)*1.8*saturate(glowT);
    }
    return hdr*through+added+max(air.rgb,0)*dot(cover,luma);
}
// A path that ends before its tone curve hands the picture over here, so the effects go into every one of them once.
// kind 1: scene light before exposure. kind 2: the game's own displayed colour, still without the air in front of it.
static int outKind=0; static float3 outColour=0, outPoint=0; static float outDepth=0; static float outMark=0;
float4 compose(int kind,float3 colour,float3 at,float depth) { outKind=kind; outColour=colour; outPoint=at; outDepth=depth; return 0; }
Texture2D<float> viewmodelDepth : register(t37);
Texture2DMS<float> viewmodelDepthMS : register(t38);
Texture2D<float4> viewmodelLighting : register(t39);
cbuffer Viewmodel : register(b8) {
    float4x4 vmInverseProjection;
    float4x4 vmInverseView;
    float4 vmOrigin;
    float4 vmViewport;
    float4 vmDepthRange;
};
float viewmodelRawDepth(int2 pixel) {
    int2 highest=int2(eye.w,upAxis.w)-1;
    if(any(pixel<0) || any(pixel>highest)) return -1;
    // Retain only samples also present in the native scene depth, including occlusion by closer geometry.
    if(options.y<3) {
        float raw=viewmodelDepth.Load(int3(pixel,0));
        return abs(raw-vmDepthRange.z)>1e-6 && abs(raw-depthTexture.Load(int3(pixel,0)))<2e-6 ? raw : -1;
    }
    uint w,h,samples;
    viewmodelDepthMS.GetDimensions(w,h,samples);
    [loop] for(uint s=0;s<samples;s++) {
        float raw=viewmodelDepthMS.Load(pixel,s);
        if(abs(raw-vmDepthRange.z)>1e-6 && abs(raw-depthMS.Load(pixel,s))<2e-6) return raw;
    }
    return -1;
}
float3 viewmodelPosition(float2 pixel,float raw) {
    float2 ndc=(pixel-vmViewport.xy)/vmViewport.zw*float2(2,-2)+float2(-1,1);
    float z=(raw-vmDepthRange.x)/(vmDepthRange.y-vmDepthRange.x);
    float4 view=mul(vmInverseProjection,float4(ndc,z,1));
    return mul((float3x3)vmInverseView,view.xyz/max(abs(view.w),1e-5)*sign(view.w));
}
float3 viewmodelNeighbour(int2 pixel,int2 offset,float3 centre) {
    float raw=viewmodelRawDepth(pixel+offset);
    if(raw<0) return float3(0,0,0);
    float3 delta=viewmodelPosition(float2(pixel+offset)+0.5,raw)-centre;
    return dot(delta,delta)<16 ? delta : float3(0,0,0);
}
float3 viewmodelSlope(int2 pixel,int2 step,float3 centre) {
    float3 a=viewmodelNeighbour(pixel,step,centre);
    float3 b=-viewmodelNeighbour(pixel,-step,centre);
    // The second pixel steadies rounded details. Require a valid inner tap,
    // so the filter cannot cross a hole or the captured weapon silhouette.
    if(dot(a,a)>1e-12) a=smoothDepthSlope(a,viewmodelNeighbour(pixel,2*step,centre)*0.5);
    if(dot(b,b)>1e-12) b=smoothDepthSlope(b,-viewmodelNeighbour(pixel,-2*step,centre)*0.5);
    return smoothDepthSlope(a,b);
}
float3 viewmodelRoomLight(float3 p) {
    if(hFlags.x<0.5 || hFlags.x>1.5) return rtSky.rgb*rtSky.w*0.32;
    float3 to=p-hEye.xyz;
    float distance=dot(to,hFwd.xyz);
    if(distance<=1) return rtSky.rgb*rtSky.w*0.32;
    float2 q=float2(0.5-0.5*dot(to,hLeft.xyz)/(distance*hFwd.w),0.5-0.5*dot(to,hUp.xyz)/(distance*hLeft.w));
    float3 total=0; float weight=0;
    [loop] for(int tap=0;tap<8;tap++) {
        float angle=tap*2.39996323;
        float2 uv=clamp(q+float2(cos(angle),sin(angle))*sqrt(tap+1)*0.038,0.005,0.995);
        float4 light=helperFinal.SampleLevel(pointClamp,float2(uv.x,uv.y/4),0);
        float w=light.a>0 ? rcp(1+abs(light.a-distance)/180) : 0;
        total+=min(light.rgb,3)*w; weight+=w;
    }
    return weight>0 ? total/weight : rtSky.rgb*rtSky.w*0.32;
}
float4 psViewmodel(VOut input) : SV_Target {
    int2 pixel=int2(input.position.xy);
    float raw=viewmodelRawDepth(pixel);
    if(raw<0) return 0;
    float3 local=viewmodelPosition(input.position.xy,raw);
    float3 p=vmOrigin.xyz+local, rd=normalize(local);
    float viewDepth=dot(p-eye.xyz,forwardAxis.xyz);
    if(!(viewDepth>0.1 && viewDepth<240)) return 0;
    float3 dx=viewmodelSlope(pixel,int2(1,0),local);
    float3 dy=viewmodelSlope(pixel,int2(0,1),local);
    float3 area=cross(dx,dy); float area2=dot(area,area);
    float3 n=facingDepthNormal(area,-rd);
    float3 room=viewmodelRoomLight(p);
    float3 direct=0;
    float3 sun=normalize(rtSun.xyz); float facing=dot(n,sun), shadowHit;
    if(facing>0 && rtSun.w>0 && !rtTrace(p+n*0.35,sun,20000,true,shadowHit))
        direct=rtCounts.yzw*rtSun.w*facing*1.5;
    direct+=tracedEditorLight(p,n);
    // Muzzle flashes, explosions and fire light the weapon in the hand too (unshadowed: it is held right at the flash).
    float3 flash=0;
    {
        uint lightsW=0, lightsH=0; fxLights.GetDimensions(lightsW,lightsH);
        [loop] for(uint k=0;k<lightsW && k<16;k++) {
            float3 toLight; float4 where; float3 arrive=fxArrive(k,p,toLight,where);
)HLSL"
R"HLSL(            flash+=arrive*saturate(dot(n,toLight*rsqrt(max(dot(toLight,toLight),1))));
        }
    }
    float3 scene=pow(max(image.Load(int3(pixel,0)).rgb,0),2.2);
    // The game's own pixel holds the weapon lit by the game's dim baked light. How dim: on map pixels across the screen
    // (not behind the weapon) the game's colour against the G-buffer's albedo. Dividing that out leaves the weapon's own
    // colour, which then takes the traced light like the map does (map: albedo x light).
    float nativeLevel=0, albedoLevel=0;
    [loop] for(uint t=0;t<32;t++) {
        int2 at=int2(float2(eye.w,upAxis.w)*float2((t%8+0.5)/8,(t/8+0.5)/4));
        if(viewmodelRawDepth(at)>=0) continue;
        float4 ga=gAlbedo.Load(int3(at,0));
        if(ga.a<0.5 || ga.a>0.96) continue;   // nothing there, or glowing
        const float3 luma=float3(0.2126,0.7152,0.0722);
        nativeLevel+=dot(pow(max(image.Load(int3(at,0)).rgb,0),2.2),luma); albedoLevel+=dot(ga.rgb,luma);
    }
    float native=albedoLevel>0.05 ? clamp(nativeLevel/albedoLevel,0.04,1.5) : 0.35;
    float3 albedo=min(scene/native,0.9);
    float3 lit=albedo*(max(room,0.03)+direct+min(flash,4)*1.6);
    float strength=saturate(rtEnvironment2.w)*lerp(0.035,0.18,pow(1-saturate(dot(n,-rd)),5));
    [branch] if(strength>0.002 && area2>1e-12) {
        reflectionStrengthNow=strength;
        float3 reflected=reflectionRadiance(p+n*0.35,reflect(rd,n),0.48);
        // Normals rebuilt from depth wobble from pixel to pixel: a bright wall caught by one of them showed as white
        // specks. As on the players' weapons, a reflection may be only a little brighter than the surface itself.
        float limit=2*dot(lit,float3(0.299,0.587,0.114))+0.05;
        reflected*=min(1,limit/max(dot(reflected,float3(0.299,0.587,0.114)),1e-4));
        lit=lerp(lit,reflected,strength);
    }
    return float4(lit,viewDepth);
}

float4 psSurface(VOut input) {
    float2 uv=input.uv;
    float3 ray=rayAt(uv); float rayLength=length(ray); float3 rd=ray/rayLength;
    float depth=depthAt(uv);
    [branch] if(rtControl.x>6.5 && rtControl.x<8.5) {
        float4 weapon=viewmodelLighting.Load(int3(int2(input.position.xy),0));
        if(weapon.a>0) return compose(1,foggy(weapon.rgb,eye.xyz+ray*weapon.a),0,weapon.a);
        float4 replacement=ledOverlay.SampleLevel(pointClamp,uv,0);
        // The measured Talent panel face and hologram meshes can differ from native multisampled depth at their edges.
        if(replacement.a>0 && replacement.a<=depth+max(1.8,depth*0.008)) {
            return compose(1,foggy(replacement.rgb*1.2,eye.xyz+ray*replacement.a),0,min(depth,replacement.a));
        }
    }
    [branch] if(rtControl.x>6.5 && rtControl.x<8.5 && hFlags.x>1.5) {
        float4 source=gAlbedo.SampleLevel(pointClamp,uv,0);
        float4 geom=gNormal.SampleLevel(pointClamp,uv,0);
        if(source.a>7.5 && (source.a>8.5 ? geom.w<=depth+surfaceTolerance(depth,geom.xyz,uv) : abs(geom.w-depth)<=surfaceTolerance(depth,geom.xyz,uv))) {
            return compose(1,foggy(source.rgb*1.2,eye.xyz+ray*geom.w),0,min(depth,geom.w));
        }
        return pathPicture(uv,depth);
    }
    float3 material=receiverMask.SampleLevel(pointClamp,uv,0).xyz;
    if(rtControl.x>4.5 && rtCounts.x>0) {
        float4 ga=gAlbedo.SampleLevel(pointClamp,uv,0), gn=gNormal.SampleLevel(pointClamp,uv,0);
        float3 game=image.SampleLevel(pointClamp,uv,0).rgb;
        if(ga.a>=0.5) depth=nativeDistanceFor(uv,depth,gn);   // silhouettes: before the panes, foliage and water see it
        if(ga.a>8.5 && gn.w<=depth+surfaceTolerance(depth,gn.xyz,uv)) depth=gn.w;
        bool covered=ga.a>=0.5;
        const float4 pane=gGlass.SampleLevel(pointClamp,uv,0);
        const int paneSlot=max((int)round(length(pane.xyz))-1,0);
        const int lensSlot=paneSlot>512 ? min(paneSlot-512,127) : 0;
        const float paneOpacity=lensSlot>0 ? actorLookB[lensSlot].w : mapLookAt(paneSlot,0).w;
        const bool inPane=pane.w>1 && pane.w<=depth+max(2,depth*0.005);
        const bool manualPane=inPane && paneSlot>0 && paneOpacity>=0;
        const bool replacesNativeDepth=manualPane &&
            abs(pane.w-depth)<=surfaceTolerance(depth,normalize(pane.xyz),uv) &&
            (!covered || gn.w>=pane.w);
        if(replacesNativeDepth) depth=covered ? gn.w : 20000;
        bool depthMatches=covered && ga.a>0.9 && matchesSceneSurface(depth,gn,uv);   // alpha 0.6 = translucent prop (glass): always keep the game's colour
        if(rtControl.x>9.5) {
            // View 10, game-material relight: every texture, decal and glow strip is the GAME's own pixel. The picture is split into a
            // fine-detail layer (game colour / its local average) and low-frequency lighting. Our traced light replaces the lighting:
            //   result = game colour * traced light / (game local luminance / our albedo local luminance)
            // The local averages use a 5x5 footprint (4 px apart) restricted to the same surface (distance + normal), so detail cancels.
            // Sky, models, characters and glass the map G-buffer does not cover stay the game's own pixels.
            if(depth>=20000 || !depthMatches) return float4(cinematicGameColor(game),1);
            float4 light=denoised.SampleLevel(pointClamp,uv,0);
            [branch] if(light.a<0.5) light=float4(rtLightIn(input.position.xy,eye.xyz+ray*gn.w,normalize(gn.xyz)),1);
            float3 gameLin=pow(max(game,0),2.2);
            float2 texel=float2(1/eye.w,1/upAxis.w);
            float sg=0, sa=0, sw=0;
            [loop] for(int dy=-2;dy<=2;dy++) {
                [loop] for(int dx=-2;dx<=2;dx++) {
                    float2 q=uv+float2(dx,dy)*4*texel;
                    float4 ga2=gAlbedo.SampleLevel(pointClamp,q,0), gn2=gNormal.SampleLevel(pointClamp,q,0);
                    float w=exp(-0.125*(dx*dx+dy*dy))*(ga2.a>=0.5?1:0)*(abs(gn2.w-gn.w)<max(4,gn.w*0.03)?1:0)*(dot(gn2.xyz,gn.xyz)>0.85?1:0);
                    float3 g2=pow(max(image.SampleLevel(pointClamp,q,0).rgb,0),2.2);
                    sg+=w*dot(g2,float3(0.299,0.587,0.114)); sa+=w*dot(ga2.rgb,float3(0.299,0.587,0.114)); sw+=w;
                }
            }
            float oldLight=max(sg/max(sw,1e-4),1e-3)/max(sa/max(sw,1e-4),0.02);   // what the baked lighting looked like here
            float3 outLin=gameLin*light.rgb*exp2(rtControl.z)/oldLight;
            [branch] if(usesBlenderFilmic()) return float4(filmicOutput(outLin),1);
            [branch] if(rtGradeWhite.w>0.5) return float4(cinematicOutput(outLin),1);
            // soft shoulder: identity below 0.7, compresses above (the game picture is already display-referred)
            float3 over=max(outLin-0.7,0);
            float3 shoulder=min(outLin,0.7)+0.3*(1-exp(-over/0.3));
            return float4(pow(saturate(shoulder),1/2.2),1);
        }
        if(rtControl.x>8.5) {
            // Green: relighting coverage. Red: depth rejected. Purple: no captured surface.
            float3 tint=depthMatches?float3(0,1,0):covered?float3(1,0.1,0):float3(0.8,0,1);
            return float4(lerp(game,tint,0.65),1);
        }
        if(rtControl.x>6.5) {
            // The native pixel may contain the stock window. Use the captured background or sky
            // so the new opacity controls the pane only once.
            if(manualPane && (replacesNativeDepth || depthMatches || depth>=20000))
                game=pow(max(depth<20000 ? ga.rgb : environmentRadiance(rd,0),0),1/2.2);
            // Beyond 20000 units is not always sky: the maps draw far cards (LA's skyline, the nightclub's palm vistas) out there. Only
            // the far plane itself (depth buffer 1 or 0: a distance of zNear / 1e-6) is sky; a card keeps the game's own picture
            // (the HDRI used to replace them: a wedge of sky over the buildings, dark rectangles behind the palms).
            const float depthMode=options.y>=3 ? options.y-3 : options.y;
            const bool farCard=depth>=20000 && depthMode>=0.5 && depth<options.z*500000;
            if(farCard && !manualPane) {
                if(rtGradeDetail.w<0.5) return compose(2,game,eye.xyz+ray*30000,depth);
                // with an HDRI (or time of day) the card is lit as a wall facing you is: its picture the colour, the sky behind you the light
                float3 cf=normalize(float3(-rd.x,-rd.y,0.0001));
                float3 cl=(2*environmentRadiance(cf,6)+environmentRadiance(normalize(cf+float3(0,0,1)),6)+0.5*environmentRadiance(normalize(cf-float3(0,0,1)),6))/3.5;
                return compose(1,foggy(pow(max(game,0),2.2)*cl,eye.xyz+ray*30000),0,depth);
            }
            if(depth>=20000 && !manualPane) {
                if(rtGradeDetail.w<0.5) return compose(2,game,eye.xyz+ray*30000,depth);
                // an HDRI is loaded: it is the sky, shown through the same exposure and tone curve as the lit scene
                return compose(1,foggy(skyWithClouds(rd,0),eye.xyz+ray*30000),0,depth);
            }
            // a decal on a vehicle (police lettering): its own colour under the traced light of the body it lies on
            if(!manualPane && covered && ga.a>0.72 && ga.a<0.74 && rtControl.x>7.5)
                return compose(2,pow(saturate(relitGamePixel(pow(max(game,0),2.2),uv)),1/2.2),eye.xyz+ray*depth,depth);
            if(!manualPane && covered && ga.a>0.65 && ga.a<0.75) return compose(2,game,eye.xyz+ray*depth,depth);   // translucent glow (lamp table tops, holograms): light of its own, the game's pixel
            [branch] if(!manualPane && covered && ga.a>0.855 && ga.a<0.885 && abs(gn.w-depth)<=max(8,depth*0.03)) {
                // water: the game's animated picture, plus a traced mirror image. Its ripples tilt the normal as they show in
                // that picture (the brightness slope), so the reflection moves with the water. (Whatever stands in front of it and
                // is not in the G-buffer goes to the general path and the repair pass.)
                // Its colour from its own hue and ripple detail under the traced light, not the game's baked brightness: the hue of
                // the game's water, the ripples as the pixel's brightness over the WATER around it (taps on a palm, a boat or the
                // beach made a 12 px bright band around everything standing in the water), an albedo of 5 %.
                float3 g=pow(max(game,0),2.2); const float3 Y=float3(0.2126,0.7152,0.0722);
                float gl=dot(g,Y), avg=0, counted=0;
                [unroll] for(int k=0;k<4;k++) {
                    float2 q=uv+float2(k&1 ? 5 : -5,k&2 ? 5 : -5)/float2(eye.w,upAxis.w);
                    float qa=gAlbedo.SampleLevel(pointClamp,q,0).a, qw=gNormal.SampleLevel(pointClamp,q,0).w;
                    if(qa>0.855 && qa<0.885 && abs(depthAt(q)-qw)<=max(8,qw*0.03)) { avg+=dot(pow(max(image.SampleLevel(pointClamp,q,0).rgb,0),2.2),Y); counted+=1; }
                }
                float ripple=counted>0 ? clamp(gl/max(avg/counted,1e-5),0.6,1.7) : 1;
                float4 wl=denoised.SampleLevel(pointClamp,uv,0);
                float3 hue=gl>1e-5 ? min(g/gl,3) : float3(0.6,0.9,1.0);
                float3 shown=hue*0.05*ripple*(wl.a>=0.5 ? wl.rgb : environmentRadiance(float3(0,0,1),6));
                float3 n=normalize(gn.xyz), at=eye.xyz+ray*gn.w;
                float2 px=float2(2/eye.w,2/upAxis.w); const float3 weights=float3(0.299,0.587,0.114);
                float gx=dot(image.SampleLevel(pointClamp,uv+float2(px.x,0),0).rgb-image.SampleLevel(pointClamp,uv-float2(px.x,0),0).rgb,weights);
                float gy=dot(image.SampleLevel(pointClamp,uv+float2(0,px.y),0).rgb-image.SampleLevel(pointClamp,uv-float2(0,px.y),0).rgb,weights);
                float3 tilt=(-leftAxis.xyz*gx-upAxis.xyz*gy)*1.5; tilt-=n*dot(tilt,n);
                float3 wn=normalize(n+tilt), away=reflect(rd,wn);
                float share=saturate((0.02+0.98*pow(1-saturate(dot(wn,-rd)),5))*rtEnvironment2.w);
                float3 mirrored;
                mirrored=paneMirror(at,n,at+n*2,away,share);
                float3 exposed=max(mirrored*exp2(rtControl.z),0);
                float3 mixed=shown*(1-share)+exposed/(1+exposed*0.35)*share;
                return compose(2,pow(saturate(mixed),1/2.2),at,depth);
            }
            // Car paint (G-buffer alpha 0.95) and the glass of props and cars (0.6): the game's own picture already has their
            // colour, shading and highlights. Relighting it a second time over-sharpened and burnt it, so it stays as it is
            // and only gets the traced mirror image on top.
            bool paint7=covered && ga.a>0.93 && ga.a<0.97 && abs(gn.w-depth)<=surfaceTolerance(depth,gn.xyz,uv);
            bool clear7=covered && ga.a>0.55 && ga.a<0.65 && gn.w<=depth+max(2,depth*0.005);
            [branch] if(!manualPane && (paint7 || clear7)) {
                float3 shown=pow(max(game,0),2.2), n=normalize(gn.xyz), at=eye.xyz+ray*gn.w;
                if((paint7 || clear7) && rtControl.x>7.5) {   // the paint (or glass prop) under the traced light, not the baked one   // the paint under the traced light, not the baked one (cars, trucks, buses)
                    shown=relitGamePixel(shown,uv);   // (the paint keeps its colour, takes 40 % of the light tint; no baked shine)
                }
                float fresnel=pow(1-saturate(dot(n,-rd)),5);
                float share=0; float3 mirrored=0;
                if(paint7) {
                    // black trim and tyres use the paint's material: dull, they barely mirror
                    float4 rf=gReflect.SampleLevel(pointClamp,uv,0);
                    float glossy=smoothstep(0.012,0.09,dot(shown,float3(0.333,0.333,0.333)));
                    if(rf.a>=0.5) { mirrored=rf.rgb; share=min(0.035+0.965*fresnel,0.3)*lerp(0.1,1,glossy); }
                } else {
                    share=min(0.05+0.95*fresnel,0.35);
                    mirrored=paneMirror(at,n,at+n,reflect(rd,n),share);
                }
                share=saturate(share*rtEnvironment2.w);
                float3 exposed=max(mirrored*exp2(rtControl.z),0);
                float3 mixed=shown*(1-share)+exposed/(1+exposed*0.8)*share;
                return compose(2,pow(saturate(mixed),1/2.2),at,depth);
            }
            float3 p7, n7, alb7, in7=1;
            float3 under=game;   // the effects are not in the game's picture here: compose() lays them in at the end
)HLSL"
R"HLSL(            bool fromHelper7=false, foliage7=false, actorLit=false, nativeFallback=false; float actorConfidence=0; float3 leafExtra=0; bool actorPixel=false; float4 actorSupportWide=float4(0,0,0,1);
            if(depthMatches) {
                p7=eye.xyz+ray*gn.w; n7=normalize(gn.xyz); alb7=ga.a>=0.97 && ga.a<0.99 ? min(withoutOldShine(pow(max(game,0),2.2),uv,image)/bakedLightNear(uv),1.0) : ga.rgb;
                float4 light=rtControl.x>7.5?denoised.SampleLevel(pointClamp,uv,0):float4(0,0,0,0);
                // A player or weapon (v707) is lit by one wide look-up in the helper's texture (below), not by its own pixel's light:
                // that pixel is found in the helper's older pose one frame and missing the next, and the figure flickered with it.
                actorPixel=hFlags.x>0.5 && gBump.SampleLevel(pointClamp,uv,0).w<-0.5;
                if(actorPixel) light=float4(0,0,0,0);
                // A missing filter result must not restore baked light on a covered surface.
                // With the helper, never mix in the in-game tracer (a different, noisy light that would flicker at moving edges).
                [branch] if(light.a<0.5) {
                    if(hFlags.x>0.5) { light=float4(0,0,0,1); fromHelper7=true; }   // filled by the single helper lookup below
                    else light=float4(rtLightIn(input.position.xy,p7,n7),1);
                }
                in7=light.rgb;
            } else {
                // Models, glass and props the map G-buffer does not cover: the game's baked light cannot be removed from
                // its colour, so use that colour as a dimmed albedo stand-in, rebuild the surface from depth and light it
                // with the same traced sun + sky instead of keeping the game's own shading.
                p7=eye.xyz+ray*depth; n7=surfaceNormal(uv,p7);
                if(covered && ga.a>0.75 && ga.a<0.85 && abs(gn.w-depth)<=max(4,depth*0.03) && hFlags.x>0.5) {
                    // foliage (alpha-tested, not in the ray-traced map): its own colour, lit like the surfaces around it
                    alb7=ga.rgb; foliage7=true;
                } else if(hFlags.x>0.5) {
                    // With the helper: keep the game's own shading and let the room's traced light brighten or darken it (it used to turn black here).
                    alb7=min(withoutOldShine(pow(max(under,0),2.2),uv,image)/bakedLightNear(uv),1.0);
                    fromHelper7=true;
                } else {
                    alb7=pow(max(under,0),2.2);
                    in7=lerp(0.82,1.10,saturate(rtLightCheap(input.position.xy,p7,n7)));
                }
            }
            [branch] if(fromHelper7 || foliage7) {
                float3 around=surroundLight(p7);   // one call: two inlined copies overflow the compiler
                if(foliage7) {
                    in7=around;
                    // Leaves (Sousa, GPU Gems 3 ch. 16; UE4 two-sided foliage): sunlight shines through them in their own
                    // colour, most when looking towards the sun, and their waxy face shows a soft highlight. Shadow: a march
                    // through the depth buffer towards the sun (a second inlined BVH trace overflows the compiler), scaled
                    // by how lit the surroundings are, so leaves in a shaded courtyard do not glow.
                    float3 sunDir=normalize(rtSun.xyz);
                    float leafSun=rtSun.w>0 ? fxShadow(p7+n7*2,p7+sunDir*600)*smoothstep(0.05,0.4,dot(around,float3(0.3,0.6,0.1))) : 0;
                    if(leafSun>0.01) {
                        float3 sunLight=rtCounts.yzw*rtSun.w*leafSun;
                        float through=0.6*pow(saturate(dot(rd,sunDir)),4)+0.4*saturate(dot(-n7,sunDir));
                        in7+=sunLight*(through*0.9*saturate(alb7*2.5)+saturate(dot(n7,sunDir))*0.35);
                        float3 hv=normalize(sunDir-rd); float nh=saturate(dot(n7,hv)), dd=nh*nh*(0.04-1)+1;   // roughness 0.45
                        leafExtra=sunLight*saturate(dot(n7,sunDir))*min(0.04/(3.14159265*dd*dd),6)*(0.04+0.96*pow(1-saturate(dot(sunDir,hv)),5))*0.25;
                    }
                }
                else if(!depthMatches) {
                    // Players, weapons, glass props: only the smooth light of the room around them. The helper knows them as
                    // flat triangles in an older pose; its light showed as pale triangular flecks that came and went.
                    in7=max(around,0.0);   // (was 0.82..1.10 of the baked look: uncaptured objects did not follow the traced light)
                } else {
                    float3 traced;
                    float confidence;
                    [branch] if(actorPixel) confidence=smoothstep(0.0,0.5,actorHelperWide(p7,traced,actorSupportWide));
                    else { helperLightAt(p7,false,traced,confidence); confidence=smoothstep(0.0,0.8,confidence); }
                    float ao=rtOcclusion.x>0 ? aoVisibility(uv,depth,n7).w : 1;
                    in7=lerp(max(around,0.12)*lerp(1,ao,rtOcclusion.x),traced,confidence);
                }
            }
            if(rtOcclusion.w>0.5) return float4(aoVisibility(uv,depth,n7).www,1);
            // Normal maps in the light itself: the helper reports which way the light mostly comes from (xyz, length = how
            // one-sided it is); the mapped normal catches more or less of it than the smooth surface does.
            float4 detail7=depthMatches ? gBump.SampleLevel(pointClamp,uv,0) : float4(0,0,0,0);
            float3 bump7=detail7.xyz;
            float actorCode=-detail7.w;
            int actorBits=actorCode>0.5 ? (int)(actorCode+0.5) : 0;
            int actorKind=actorBits&15, actorSlot=min(actorBits>>4,127);
            [branch] if(actorKind==0 && hFlags.x>0.5 && dot(bump7,bump7)>1e-6) {
                float3 v7=p7-hEye.xyz; float z7=dot(v7,hFwd.xyz);
                if(z7>1) {
                    float2 q=saturate(float2(0.5-0.5*dot(v7,hLeft.xyz)/(z7*hFwd.w), 0.5-0.5*dot(v7,hUp.xyz)/(z7*hLeft.w)));
                    float3 toward=helperFinal.SampleLevel(pointClamp,float2(q.x,(2+min(q.y,1-0.5/hUp.w))/4),0).xyz;
                    float oneSided=length(toward);
                    if(oneSided>0.05) {
                        float3 dir=toward/oneSided;
                        float flatCos=saturate(dot(n7,dir)), mappedCos=saturate(dot(normalize(n7+bump7),dir));
                        in7*=lerp(1,clamp((mappedCos+0.05)/(max(flatCos,0.2)+0.05),0,2.5),saturate(oneSided));
                    }
                }
            }
            // Relief: the traced light lands on the flat triangle, so depth comes from here. Joints and grooves get less light,
            // bevels turned towards the eye (or upwards) catch it and the opposite sides fall into shade.
            float4 gp7=gProps.SampleLevel(pointClamp,uv,0);   // reflectivity derived from the material (specular map + name rules); a manual mask still wins; w = 0.5 on emissive decals
            float4 actorSupport=actorKind>0 ? actorSupportWide : float4(0,0,0,1);
            float glint7=0, relief7=0;
            if(actorKind>0) {
                // seams, folds and grain: the normal map's slopes catch or lose the light, as on the map's surfaces
                float3 key=-rd+float3(0,0,0.8); key-=n7*dot(key,n7);
                in7*=lerp(0.75,1,saturate((gp7.w-0.76)/0.24))*clamp(1+0.4*dot(bump7,key/max(length(key),0.35)),0.82,1.18);   // half: actorSurface now turns the normal map to the real light
                in7*=lerp(0.68,1,actorSupport.w);
            }
            else if(depthMatches && gp7.w>0.75) {
                in7*=lerp(0.4,1,saturate((gp7.w-0.76)/0.24));
                if(rtReflectOpt.z>0.5) in7*=looseContact(p7,n7,uv,gn.w);   // off by default: its fixed taps leave faint copies of objects
                float3 key=-rd+float3(0,0,0.8); key-=n7*dot(key,n7);
                relief7=dot(bump7,key/max(length(key),0.35));
                in7*=clamp(1+2.2*relief7,0.3,2.4);
                glint7=saturate(relief7*3-0.1)*0.3*(1-gp7.y);   // a thin highlight along lit edges of smooth surfaces
            }
            // (rubble with the game's pixel as colour used to keep at least 60% of its baked brightness: it glowed at night)
            float3 hdr=alb7*in7+in7*glint7+leafExtra;
            [branch] if(actorKind>0) hdr=actorSurface(actorKind,alb7*actorLookB[actorSlot].rgb,in7,normalize(n7+bump7),n7,rd,actorSupport,gp7,uv,actorLookA[actorSlot]);
            [branch] if(actorLit && rtEnvironment2.w>0.001) {
                float4 actorMirror=helperActorMirror(p7);
                float fresnel=0.04+0.20*pow(1-saturate(dot(n7,-rd)),5);
                float limit=2*dot(in7,float3(0.299,0.587,0.114))+0.05;   // rough kit: a facet that happens to face a lamp must not sparkle
                float3 seen=actorMirror.rgb*min(1,limit/max(dot(actorMirror.rgb,float3(0.299,0.587,0.114)),1e-4));
                hdr=lerp(hdr,seen,fresnel*actorMirror.a*actorConfidence*saturate(rtEnvironment2.w));
            }
            // Emissive surfaces (the game's unlit region: video screens, billboards, light strips, lamps): the G-buffer alpha is 1 + gain.
            // Their glow, and animated pictures like video walls, only exist in the game's own pixel, so show that colour instead of the albedo texture.
            int lookSlot=depthMatches ? mapLookSlot(uv) : 0;
            float4 worldLook=mapLookAt(lookSlot,0), worldGlow=mapLookAt(lookSlot,1);
            bool customSpec=worldLook.x>=0 || worldLook.z>=1;
            if(worldLook.x>=0) hdr*=1-worldLook.x;
            float emit7=depthMatches?saturate(ga.a-1):0;
            if(depthMatches && gp7.w<0.75) emit7=1;
            [branch] if(emit7>0.01 && worldGlow.w<=0) hdr=lerp(hdr,(ga.a>7.5 ? ga.rgb : pow(max(game,0),2.2))*1.2,emit7);
            bool manual7=material.x>0 && lookSlot==0;
            float3 mat7=manual7?material:float3(gp7.x*rtEnvironment2.w,gp7.y,0);
            [branch] if(depthMatches && actorKind==0 && mat7.x>0.03 && (manual7 ? reflection.x>0 : rtEnvironment2.w>0)) {
                if(manual7) hdr=blendTracedReflection(hdr,p7,n7,rd,mat7,input.position.xy,0.0);
                else if(emit7<0.5) {   // automatic reflections come from their own denoised pass (psReflect -> temporal -> a-trous); glowing surfaces (lamps, strips, screens) keep the game's own pixel: the reflection layer blended over a lamp turned it into dark streaks of its grime texture for a few frames at a time
                    float st; reflectionTerm(p7,normalize(n7+bump7),rd,mat7,input.position.xy,1.0,false,st);
                    float3 specShare=st.xxx;
                    if(customSpec) specShare=mapReflectance(worldLook,alb7,gp7.x*0.25,mat7.y,saturate(dot(normalize(n7+bump7),-rd)))*rtEnvironment2.w;
                    specShare*=saturate((gp7.w-0.76)/0.24)*clamp(1+3*relief7,0.2,1.6);   // joints and grooves of this texel (G-buffer openness), shaded sides of bevels
                    // under a pane the glass is the mirror: the surface below reflecting too drew the same player twice more
                    if(inPane && pane.w<depth-1) specShare*=0.1;
                    float4 rf=gReflect.SampleLevel(pointClamp,uv,0);
                    // a very rough surface reflects a wide part of the room, which one blurred mirror ray cannot show:
                    // it fades to the light arriving at the surface (the average of what it sees). rtGradeDetail.z sets how much of
                    // that sheen a matte surface shows: 0 leaves its own colour, 1 is the full average.
                    if(rf.a>=0.5) hdr=lerp(hdr,lerp(rf.rgb,lerp(hdr,in7,rtGradeDetail.z),smoothstep(0.45,0.75,mat7.y)),saturate(specShare));
                }
            }
            // Retain authored diffuse detail if the replacement material or indirect lighting is nearly black.
            // Compare luminance so valid traced colour and highlights survive. Apply it before glass, air and
            // effects so those layers still attenuate the surface normally.
            if(depthMatches && emit7<0.01 && lookSlot==0 && !manual7 &&
               gp7.w>=0.75 && rtGradeDetail.w<0.5 && rtSky.w>0) {
                const float3 luma=float3(0.2126,0.7152,0.0722);
                const float3 actorTint=actorKind>0 ? max(actorLookB[actorSlot].rgb,0) : float3(1,1,1);
                const float3 nativeDiffuse=pow(saturate(game),2.2)*actorTint;
                const float nativeLevel=dot(nativeDiffuse,luma);
                const float floorShare=lerp(0.66,lerp(0.48,0.32,smoothstep(0.7,1.0,gp7.x)),
                                            smoothstep(0.002,0.035,dot(alb7,luma)));
                hdr=all(isfinite(hdr)) ? max(hdr,0) : 0;
                const float lost=max(nativeLevel*floorShare-dot(hdr,luma),0);
                hdr+=nativeDiffuse*(lost/max(nativeLevel,1e-5));
            }
            if(worldGlow.w>0) hdr+=worldGlow.rgb;
            // Glass: blended world panes are a layer over the surface behind (tint and dirt from their colour map); glass
            // props keep the game's picture. Both mirror the scene by the angle they are seen at.
            bool propGlass=covered && ga.a>0.55 && ga.a<0.65 && gn.w<=depth+max(2,depth*0.005);
            [branch] if(inPane || (rtEnvironment2.w>0 && propGlass)) {
                float3 glassNormal=normalize(inPane?pane.xyz:gn.xyz);
                float3 at=eye.xyz+ray*(inPane?pane.w:gn.w);
                int glassSlot=inPane ? paneSlot : mapLookSlot(uv);
                float4 glassLook=mapLookAt(lensSlot>0 ? 0 : glassSlot,0), glassGlow=mapLookAt(lensSlot>0 ? 0 : glassSlot,1);
                if(lensSlot>0) glassLook=float4(-1,-1,-1,actorLookB[lensSlot].w);
                float4 layer=inPane ? gGlassColour.SampleLevel(pointClamp,uv,0) : float4(ga.rgb,0);
                if(inPane) hdr=lerp(hdr,layer.rgb*in7,glassSlot>0 && glassLook.w>=0 ? saturate(glassLook.w) : saturate(layer.a));
                float nov=saturate(dot(glassNormal,-rd));
                float3 f0=glassSlot>0 ? saturate((manualPane ? 1 : 2)*mapMaterialF0(glassLook,layer.rgb,0.04)) : 0.08.xxx;
                if(lensSlot>0) f0=(actorLookA[lensSlot].w>=0 ? actorLookA[lensSlot].w : 0.04).xxx;
                float3 share=lerp(f0,1,pow(1-nov,5))*rtEnvironment2.w;
                if(glassLook.y>=0) share*=1-0.65*glassLook.y;
                float3 mirrorDir=reflect(rd,glassNormal);
                float3 mirrored=0;
                [branch] if(rtEnvironment2.w>0) mirrored=paneMirror(at,glassNormal,at+glassNormal,mirrorDir,saturate(max(share.x,max(share.y,share.z))));
                if(glassLook.y>=0) mirrored=lerp(mirrored,in7,smoothstep(0.12,0.9,glassLook.y));
)HLSL"
R"HLSL(                hdr=lerp(hdr,mirrored,saturate(share));
                if(glassGlow.w>0) hdr+=glassGlow.rgb;
            }
            // (v723: not players: their highlight is in actorSurface; this took their 0.9 "reflects" flag for a 22% reflectance: chalky)
            [branch] if(depthMatches && actorKind==0 && gp7.x>0.03 && emit7<0.5 && rtEnvironment2.w>0.001) {
                float f0=min(gp7.x*0.25,0.245)*saturate(rtEnvironment2.w);
                hdr+=tracedEditorContribution(p7,normalize(n7+bump7),-rd,f0,gp7.y);
            }
            // Explosions and muzzle flashes as real lights: diffuse on surfaces and players, a highlight on shiny ones.
            uint lightsW=0, lightsH=0; fxLights.GetDimensions(lightsW,lightsH);
            float3 flashAir=0;
            [branch] if(lightsW>0 && depth<20000 && emit7<0.5) {
                float3 surfaceN=depthMatches ? normalize(n7+bump7) : n7;
                float shine=depthMatches ? (gp7.x>0.99 ? 0.9 : clamp(gp7.x*0.25,0.02,0.245)) : 0.04;
                float alpha=max(depthMatches ? gp7.y*gp7.y : 0.5,0.08);   // the effects are wide lights: no pinpoint highlights
                uint bits[9]; float share[9]; bool traced=fxMasks(p7,bits,share);
                [loop] for(uint k=0;k<16;k++) {
                    float3 toLight; float4 where;
                    float3 arrive=fxArrive(k,p7,toLight,where);
                    float4 air=fxLights.Load(int3(k,2,0));
                    if(air.y<=0) continue;
                    float3 at=where.xyz-rd*10;
                    // the same light in the fog: the integral of 1 / distance^2 along the view ray up to the surface
                    float along=dot(at-eye.xyz,rd), off=max(length(at-eye.xyz-rd*along),12), reach=length(p7-eye.xyz);
                    flashAir+=fxLights.Load(int3(k,1,0)).rgb*air.x*air.y*0.05*(atan((reach-along)/off)-atan(-along/off))/off;
                    toLight-=rd*10;
                    float3 l=toLight*rsqrt(max(dot(toLight,toLight),1)); float ndl=saturate(dot(surfaceN,l));
                    if(ndl<=0 || max(arrive.r,max(arrive.g,arrive.b))<0.004) continue;
                    float lit=0;
                    if(traced) { [unroll] for(uint j=0;j<9;j++) lit+=share[j]*((bits[j]>>k)&1); }
                    else lit=fxShadow(p7+n7*3,at);
                    arrive*=lit;
                    float3 hv=normalize(l-rd); float ndh=saturate(dot(surfaceN,hv)), dd=ndh*ndh*(alpha*alpha-1)+1;
                    float lobe=min(alpha*alpha/max(3.14159265*dd*dd,1e-5)*(shine+(1-shine)*pow(1-saturate(dot(l,hv)),5))*0.25,3);
                    hdr+=(alb7+lobe)*arrive*ndl;
                }
            }
            hdr=foggy(hdr,eye.xyz+ray*min(depth,20000))+flashAir;   // volumetric fog in front of the surface
            outMark=(actorSlot>0 && actorSlot==(int)(actorPick.x+0.5)) ? 0.45 : 0;   // the part being edited
            return compose(1,hdr,0,depth);
        }
        if(!covered) return float4(game,1);
        if(rtControl.x<5.5) return float4(pow(max(ga.rgb,0),1/2.2),1);
        return float4(gn.xyz*0.5+0.5,1);
    }
    if(rtControl.x>0.5 && rtControl.x<3.5 && rtCounts.x>0) {
        float3 shown=pow(max(image.SampleLevel(pointClamp,uv,0).rgb,0),2.2);
        bool sky=depth>=20000;
        if(rtControl.x<1.5) {
            // alignment: trace the camera ray (ray has forward component 1, so t is forward distance like depth)
            float t; bool h=rtTrace(eye.xyz,ray,30000,false,t);
            float3 c;
            if(!h) c=sky?float3(0.05,0.05,0.05):float3(0,0.1,1);
            else if(sky) c=float3(1,0.5,0);
            else c=abs(t-depth)<max(2,depth*0.02)?float3(0,1,0):float3(1,0,0);
            return float4(lerp(pow(shown,1/2.2),c,0.6),1);
        }
        if(sky) return float4(pow(shown,1/2.2),1);
        float3 p=eye.xyz+ray*depth;
        float3 n=surfaceNormal(uv,p);
        float3 sun=normalize(rtSun.xyz);
        float facing=dot(n,sun), t;
        bool lit=facing>0 && !rtTrace(p+n*1.5,sun,20000,true,t);
        if(rtControl.x>2.5) {
            // Sun lighting + soft shadows: jittered rays across the sun's disk. rtControl.w = sun angular radius in degrees,
            // rtControl.z = exposure in stops, rtCounts.yzw = sun colour, rtSun.w = sun strength, rtControl.y = shadow darkness.
            float ndl=saturate(facing);
            float3 up0=abs(sun.z)<0.99?float3(0,0,1):float3(1,0,0);
            float3 tx=normalize(cross(up0,sun)), ty=cross(sun,tx);
            float radius=tan(radians(rtControl.w));
            float vis=0; const uint SAMPLES=8;
            float seed=frac(52.9829189*frac(dot(floor(input.position.xy),float2(0.06711056,0.00583715))));
            [loop] for(uint s=0;s<SAMPLES;s++) {
                float r1=frac(seed+s*0.61803398875), r2=frac(seed*7.13+s*0.7548776662);
                float rr=sqrt(r1)*radius, ang=6.2831853*r2;
                float3 dir=normalize(sun+tx*(rr*cos(ang))+ty*(rr*sin(ang)));
                float tt;
                vis+=(ndl>0 && !rtTrace(p+n*1.5,dir,20000,true,tt))?1:0;
            }
            vis/=SAMPLES;
            float3 sunColor=rtCounts.yzw;
            float3 lit3=shown*(1+rtSun.w*0.5*ndl*vis*sunColor);
            float shade=1-rtControl.y*(1-vis)*saturate(ndl*2);
            float3 outc=lit3*shade*exp2(rtControl.z);
            return float4(pow(max(outc,0),1/2.2),1);
        }
        float3 result=shown*(lit?(1+0.35*rtSun.w):(1-rtControl.y));
        return float4(pow(max(result,0),1/2.2),1);
    }
    // Diagnostic export: forward distance in 1/16 world units, low byte R / high byte G.
    if(options.w>3.5) {uint d=(uint)clamp(depth*16,0,65535);return float4((d&255)/255.0,(d>>8)/255.0,0,1);}
    if(options.w>2.5)return float4(material.x,material.y*material.x,0,1);
    if(options.w > 1.5) {
        float z=shadowTexture.SampleLevel(pointClamp,float3(uv,0),0);
        float farPlane=max(lights[0].positionRadius.w,2);
        float d=farPlane/max(farPlane-z*(farPlane-1),0.001);
        return float4((1-saturate(d/farPlane)).xxx,1);
    }
    if(options.w > 0.5) return float4(saturate(depth/fog.z).xxx,1);
    float transmittance; float3 scatter;
    integrateFog(depth,rayLength,rd,input.position.xy,transmittance,scatter);
    float3 scene=pow(max(image.SampleLevel(pointClamp,uv,0).rgb,0),2.2);
    float3 surfacePosition=eye.xyz+ray*depth;
    if(reflection.x>0 && material.x>0 && depth<fog.z) {
        if(rtControl.x>3.5 && rtCounts.x>0) {
            float4 receiver=gNormal.SampleLevel(pointClamp,uv,0);
            if(receiver.w>0 && abs(receiver.w-depth)<=max(4,depth*0.03))
                scene=blendTracedReflection(scene,eye.xyz+ray*receiver.w,normalize(receiver.xyz),rd,material,input.position.xy,0.0);
        }
        else scene=screenReflection(surfacePosition,rd,surfaceNormal(uv,surfacePosition),scene,material.xy);
    }
    if(look.y > 0 && depth < fog.z) {
        float3 p=eye.xyz+ray*depth;
        float3 n=surfaceNormal(uv,p);
        float3 surface=0;
        [loop] for(uint j=0;j<(uint)options.x;j++) {
            float3 toLight; surface+=illumination(p,lights[j],toLight)*saturate(dot(n,toLight));
        }
        scene+=surface*look.y; // debug diffuse overlay, not material replacement
    }
    return float4(pow(max(scene*transmittance+scatter,0),1.0/2.2),1);
}
// The picture: the surface, then the effects over it, then the tone curve, once.
float4 ps(VOut input) : SV_Target {
    float4 own=psSurface(input);
    if(outKind==0) return own;
    float e=exp2(rtControl.z);
    float3 scene=outKind==1 ? outColour : foggy(pow(max(outColour,0),2.2),outPoint)/e;
    float3 hdr=max(particlesOver(scene,input.uv,outDepth)*e,0);
    float3 finished;
    if(outKind==2) finished=cinematicGameColor(pow(hdr,1/2.2));
    else if(usesBlenderFilmic()) finished=filmicOutput(hdr);
    else if(rtGradeWhite.w>0.5) finished=cinematicOutput(hdr);
    else finished=pow(saturate((hdr*(2.51*hdr+0.03))/(hdr*(2.43*hdr+0.59)+0.14)),1/2.2);
    return float4(lerp(finished,float3(1,0.55,0.05),outMark),1);   // outMark: the player part being edited
}
)HLSL";
