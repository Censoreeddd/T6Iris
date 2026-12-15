// DXR helper shader: for every pixel trace the camera ray, then the same lighting as the plugin's rtLightIn:
// soft sun shadow rays + cosine hemisphere rays with one bounce (hit albedo from the material colour table), sky on miss.
// Output: rgb = light arriving at the surface, a = forward distance of the primary hit (0 = no hit).
RaytracingAccelerationStructure world : register(t0);
ByteAddressBuffer positions : register(t1);          // non-indexed triangle list, float3 per vertex (static map)
ByteAddressBuffer dynPositions : register(t4);       // posed players + weapons this frame, float3 per vertex (instance 1)
StructuredBuffer<float> triMat : register(t2);       // material index per triangle
StructuredBuffer<float4> matColor : register(t3);    // average linear colour per material
RWTexture2D<float4> outTex : register(u0);
Texture2D<float4> envTex : register(t5);        // 64x32 linear equirect copy of the lighting environment (same mapping as Sky Replace)
struct Emitter { float4 posRadius; float4 normalArea; float4 radiance; float4 second; };
StructuredBuffer<Emitter> emitters : register(t6);   // glowing surfaces grouped by the plugin, colour = what the game draws right now (envB.y = count)
SamplerState envSamp : register(s0);
// The map's textures (soup-textures.bin), one slice per material: colour, and normal maps as tangent x, y with blue = usable.
Texture2DArray<float4> albedoMaps : register(t7);
Texture2DArray<float4> normalMaps : register(t8);
SamplerState surfaceSamp : register(s1);
cbuffer Cb : register(b0) {
    float4 camEye; float4 camFwd; float4 camLeft; float4 camUp;   // eye.xyz,w | fwd.xyz,tanX | left.xyz,tanY | up.xyz,h
    float4 sun;        // dir.xyz toward the sun, strength
    float4 sunColor;   // rgb, sun angular radius degrees
    float4 sky;        // rgb, intensity
    float4 misc;       // packed glass normal byte offset, sun rays, bounce, reflections
    uint W; uint H; uint frame; uint pad;
    float4 envA;       // rgb = environment tint * scale, w = mode (0 none: flat sky colour)
    float4 envB;       // x = rotation (radians), y = emitter count
    float4 fogA;       // density per game unit (0: no fog), brightness, anisotropy, farthest distance
};
static float2 hitBary=0;   // barycentrics of the last closest hit
bool traceClosest(float3 o,float3 d,float tmax,out float t,out uint prim,out uint inst) {
    RayDesc r; r.Origin=o; r.Direction=d; r.TMin=0.01; r.TMax=tmax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(world,RAY_FLAG_NONE,1,r);
    while(q.Proceed()) {}
    t=0; prim=0; inst=0;
    if(q.CommittedStatus()!=COMMITTED_TRIANGLE_HIT) return false;
    t=q.CommittedRayT(); prim=q.CommittedPrimitiveIndex(); inst=q.CommittedInstanceID(); hitBary=q.CommittedTriangleBarycentrics();
    return true;
}
// Glass and water only (instance mask 2): the nearest pane in front of what the camera sees.
bool traceGlass(float3 o,float3 d,float tmax,out float t,out uint prim) {
    RayDesc r; r.Origin=o; r.Direction=d; r.TMin=0.01; r.TMax=tmax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(world,RAY_FLAG_NONE,2,r);
    while(q.Proceed()) {}
    t=0; prim=0;
    if(q.CommittedStatus()!=COMMITTED_TRIANGLE_HIT) return false;
    t=q.CommittedRayT(); prim=q.CommittedPrimitiveIndex(); hitBary=q.CommittedTriangleBarycentrics(); return true;
}
bool traceAny(float3 o,float3 d,float tmax) {
    RayDesc r; r.Origin=o; r.Direction=d; r.TMin=0.01; r.TMax=tmax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE|RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(world,RAY_FLAG_NONE,1,r);
    while(q.Proceed()) {}
    return q.CommittedStatus()==COMMITTED_TRIANGLE_HIT;
}
float3 triNormal(uint prim,uint inst,float3 dir) {
    float3 a,b,c;
    if(inst==1) { a=asfloat(dynPositions.Load3(prim*36)); b=asfloat(dynPositions.Load3(prim*36+12)); c=asfloat(dynPositions.Load3(prim*36+24)); }
    else { a=asfloat(positions.Load3(prim*36)); b=asfloat(positions.Load3(prim*36+12)); c=asfloat(positions.Load3(prim*36+24)); }
    float3 n=normalize(cross(b-a,c-a));
    return dot(n,dir)>0?-n:n;
}
float3 smoothMeshNormal(float3 corners,float3 face) {
    float len2=dot(corners,corners);
    if(len2<0.25) return face;
    float3 n=corners*rsqrt(len2);
    float forward=dot(n,face);
    if(forward<0) n=-n;
    // Gradually fall back near grazing angles, where an imported normal can
    // point into the surface. A hard cutoff shows the outline of each triangle.
    return normalize(lerp(face,n,smoothstep(0.05,0.3,abs(forward))));
}
// Interpolated corner normals, with the geometric face as the fallback.
float3 shadingNormal(uint prim,uint inst,float2 bary,float3 face) {
    uint3 v;
    if(inst==1) v=dynPositions.Load3(14400000+prim*12);   // players: their normals lie behind room for 1200000 positions
    else if(inst!=0 || pad==0) return face;
    else v=positions.Load3(pad*12+prim*12);
    float3 n=0, w=float3(1-bary.x-bary.y,bary.x,bary.y);
    [unroll] for(uint k=0;k<3;k++) n+=w[k]*(float3(v[k]&1023,(v[k]>>10)&1023,(v[k]>>20)&1023)/511.5-1.0);
    return smoothMeshNormal(n,face);
}
// Glass is a separate mesh. Use its corner normals for the reflection and its face for ray bias.
float3 glassReflectionNormal(uint prim,float3 ray,out float3 face) {
    uint at=asuint(envB.z)+prim*36;
    float3 a=asfloat(positions.Load3(at)), b=asfloat(positions.Load3(at+12)), c=asfloat(positions.Load3(at+24));
    face=normalize(cross(b-a,c-a));
    if(dot(face,ray)>0) face=-face;
    uint normals=asuint(misc.x);
    if(normals==0) return face;
    uint3 packed=positions.Load3(normals+prim*12);
    if(any((packed&0x40000000u)==0)) return face;
    float3 w=float3(1-hitBary.x-hitBary.y,hitBary.x,hitBary.y), n=0;
    [unroll] for(uint k=0;k<3;k++)
        n+=w[k]*(float3(packed[k]&1023,(packed[k]>>10)&1023,(packed[k]>>20)&1023)/511.5-1.0);
    return smoothMeshNormal(n,face);
}

// Clouds (plugin time of day, RtScene.inl): one layer at a world height, value-noise fbm drifting with the wind. The same hash
// and octaves as the plugin shader (LightingLabShader.hpp cloudDensityAt), so the clouds in the sky are the ones whose shadows
// cross the map. Entry behind the smoke cells (helper.cpp cloudEntry): posRadius = cover, height, 1/size, opacity;
// normalArea = wind offset xy, flags (1: clouds on, 2: time of day on), the probes' share of old light (0: their default 0.93).
#define CLOUD_ENTRY 2847
bool cloudsOn() { return ((uint)(emitters[CLOUD_ENTRY].normalArea.z+0.5)&1u)!=0; }
uint cloudHash(int2 c) { uint h=asuint(c.x)*374761393u+asuint(c.y)*668265263u; h=(h^(h>>13))*1274126177u; return h^(h>>16); }
float cloudValue(float2 p) {
    float2 i=floor(p), f=p-i, u=f*f*(3-2*f); int2 k=int2(i); const float s=1.0/4294967295.0;
    return lerp(lerp(cloudHash(k)*s,cloudHash(k+int2(1,0))*s,u.x),lerp(cloudHash(k+int2(0,1))*s,cloudHash(k+int2(1,1))*s,u.x),u.y);
}
float cloudDensityAt(float2 xy) {
    Emitter e=emitters[CLOUD_ENTRY];
    float2 p=xy*e.posRadius.z+e.normalArea.xy; float n=0, amp=0.5;
    [unroll] for(int o=0;o<5;o++) { n+=amp*cloudValue(p); p=float2(p.x*1.6-p.y*1.2,p.x*1.2+p.y*1.6)+float2(17.3,9.1); amp*=0.5; }
    n/=0.96875;
    return saturate((n-(1-e.posRadius.x))/max(e.posRadius.x*0.5,0.05));
}
// sunlight left after crossing the layer on its way to p (1: clear sky): Beer-Lambert through the cloud's thickness
float cloudShadow(float3 p,float3 sdir) {
    if(!cloudsOn() || sdir.z<0.02) return 1;
    Emitter e=emitters[CLOUD_ENTRY];
    float t=(e.posRadius.y-p.z)/sdir.z;
    return t<=0 ? 1 : exp(-cloudDensityAt(p.xy+sdir.xy*t)*5*e.posRadius.w);
}
// the probes keep less old light while the sun and sky change fast (Majercik et al. 2021), set by the plugin
// (only while the time of day drives the light: a learned sky re-uploads as it fills in, and a plugin without the flag sent
// short histories on every map, which made the bounce light flicker)
float probeLightKeep() { float k=emitters[CLOUD_ENTRY].normalArea.w; bool tod=((uint)(emitters[CLOUD_ENTRY].normalArea.z+0.5)&2u)!=0; return tod && k>0 ? clamp(k,0.3,0.97) : 0.93; }
// The whole environment as L1 spherical harmonics in the panorama's frame (plugin RtHelper.inl skySh): radiance(d) ~ L0 + L1.d.
// k = 0.5: the mean over the hemisphere around n (the fog, lit from all of the sky above); k = 2/3: the cosine-weighted mean
// (irradiance / pi, a surface facing n). Falls back to one texel when the plugin sent none.
#define SKY_ENTRY 2848
float3 skyRadiance(float3 d);
float3 skyMean(float3 n,float k) {
    Emitter e=emitters[SKY_ENTRY];
    if(envA.w<0.5 || e.posRadius.w<0.5) return skyRadiance(n);
    float c=cos(envB.x), s=sin(envB.x);   // the panorama is turned by envB.x: yaw in it = world yaw + rotation
    float3 m=float3(n.x*c-n.y*s,n.x*s+n.y*c,n.z);
    return max(e.posRadius.rgb+k*(e.normalArea.rgb*m.x+e.radiance.rgb*m.y+e.second.rgb*m.z),0)*envA.rgb*sky.w;
}
// Distant radiance for rays that leave the scene: the lighting environment when there is one, else the flat sky colour.
float3 skyRadiance(float3 d) {
    if(envA.w<0.5) return sky.rgb*sky.w*(0.55+0.45*saturate(d.z));
    float yaw=atan2(d.y,d.x)+envB.x;
    float2 uv=float2(frac(0.5-yaw/6.283185307),0.5-asin(clamp(d.z,-1,1))/3.141592654);
    float3 c=envTex.SampleLevel(envSamp,uv,0).rgb*envA.rgb*sky.w;
    [branch] if(cloudsOn() && d.z>0.005) {   // as the plugin draws them (cloudySky), seen from the camera
        Emitter e=emitters[CLOUD_ENTRY];
        float t=(e.posRadius.y-camEye.z)/d.z;
        float dens=t>0 ? cloudDensityAt(camEye.xy+d.xy*t) : 0;
        if(dens>0) {
            float alpha=(1-exp(-dens*5*e.posRadius.w))*exp(-t*1.5e-6);
            float g=0.55, cosine=dot(d,normalize(sun.xyz)), hg=(1-g*g)/(12.566*pow(max(1+g*g-2*g*cosine,1e-3),1.5));
            float3 above=envTex.SampleLevel(envSamp,float2(0.5,0.02),0).rgb*envA.rgb*sky.w;
            float3 cloud=sunColor.rgb*sun.w*3.0*0.9*(lerp(0.9,0.3,dens)+hg*6.0*(1-dens))+above*1.6;
            c=lerp(c,cloud,alpha);
        }
    }
    return c;
}
uint hash(uint x){ x^=x>>16; x*=0x7feb352d; x^=x>>15; x*=0x846ca68b; x^=x>>16; return x; }
float rnd(inout uint s){ s=hash(s); return (s&0xffffff)/16777216.0; }

// Trace the strongest emitters individually. Spare rays sample the largest contributors a second time
// to soften their shadows without letting a random weak light stand in for the entire remainder.
// ---- The game's smoke, dust and steam shade the light through them (plugin RtSmoke.inl) --------------------------------------
// The plugin sends, per 16 x 16 pixel block of its picture, how deep the smoke lies and how much of the block it covers, with
// the camera of that picture. Each block is taken as a soft slab of smoke (thickness from the settings) around its depth; its
// extinction is -ln(1 - coverage) / thickness, so the slab lets through what the picture lets through. Light rays multiply
// by exp(-extinction x distance) (Beer-Lambert). Behind the emitter entries: camera, settings, then two floats per block.
#define SMOKE_ENTRY 797
float2 smokeCell(uint k) {
    Emitter e=emitters[SMOKE_ENTRY+2+k/8]; uint i=(k%8)>>1;
    float4 v=i==0 ? e.posRadius : (i==1 ? e.normalArea : (i==2 ? e.radiance : e.second));
    return (k&1) ? v.zw : v.xy;
}
bool smokeOn() { return emitters[SMOKE_ENTRY+1].normalArea.x>0.5; }
float smokeExtinction(float3 p) {
    Emitter cam=emitters[SMOKE_ENTRY], prm=emitters[SMOKE_ENTRY+1];
    float3 v=p-cam.posRadius.xyz; float z=dot(v,cam.normalArea.xyz);
    if(z<8) return 0;
    float2 uv=float2(0.5-0.5*dot(v,cam.radiance.xyz)/(z*cam.normalArea.w),0.5-0.5*dot(v,cam.second.xyz)/(z*cam.radiance.w));
    if(any(uv<0) || any(uv>1)) return 0;   // only smoke in the plugin's picture is known
    uint w=(uint)prm.posRadius.z, h=(uint)prm.posRadius.w; float thick=max(prm.posRadius.y,20);
    float2 at=uv*float2(w,h)-0.5; int2 b=(int2)floor(at); float2 f=at-(float2)b;
    float sigma=0;
    [unroll] for(uint k=0;k<4;k++) {
        int2 o=int2(k&1,k>>1), q=clamp(b+o,int2(0,0),int2(w,h)-1);
        float2 c=smokeCell((uint)q.x+(uint)q.y*w);
        if(c.y<=0.01 || c.x<=0) continue;
        float tap=(o.x ? f.x : 1-f.x)*(o.y ? f.y : 1-f.y);
        float slab=1-smoothstep(0.35,0.5,abs(z-c.x)/thick);   // soft edges in depth
        sigma+=tap*slab*(-log(1-min(c.y,0.97))/thick);
    }
    return sigma*prm.posRadius.x;
}
// Share of light that comes through the smoke from p along dir (first maxDist units, at most 1500).
float smokeTransmittance(float3 p,float3 dir,float maxDist,uint steps) {
    if(!smokeOn()) return 1;
    // a random start per point and frame: a start that changed smoothly with position stepped neighbouring pixels through the
    // smoke in lockstep and drew stripes; noise is averaged away by the light's history
    uint seed=hash(asuint(p.x)*73856093u^asuint(p.y)*19349663u^asuint(p.z)*83492791u^frame*2654435761u);
    float len=min(maxDist,1500), dt=len/steps, jitter=(seed&0xffffu)/65536.0;
    float depth=0;
    [loop] for(uint i=0;i<steps;i++) depth+=smokeExtinction(p+dir*((i+jitter)*dt))*dt;
    return exp(-depth);
}
// Sky and bounce light at a point in or under smoke: the light arriving from above and from the side the surface faces.
float smokeAmbient(float3 p,float3 n) {
    if(!smokeOn()) return 1;
    return 0.5*(smokeTransmittance(p,float3(0,0,1),500,6)+smokeTransmittance(p,n,300,5));
}
#define EMITTER_SHADOWED 13
static float3 emitterToward=0; static float emitterAmount=0;   // of the last emitterLight: light-weighted directions and their sum
static float3 probeToward=0; static float probeAmount=0;       // the same for the last probeIrradiance
float lightness(float3 c) { return dot(c,float3(0.299,0.587,0.114)); }
float emitterFacing(Emitter e,float3 towardLight) {
    float facing=length(e.normalArea.xyz);
    if(facing<=1e-3) return 1;
    float cosine=dot(e.normalArea.xyz/facing,-towardLight);
    if(e.second.w>0) return smoothstep(e.second.w,min(e.second.w+0.15,1),cosine)*saturate(cosine);
    return lerp(1,abs(cosine),saturate(facing));
}
static float3 shadowFace=0;   // the flat triangle's normal at the shaded point, when known
// Where a shadow ray starts: lifted off the flat triangle (a smoothed normal puts the start under the neighbouring facet on
// curved surfaces: shadow acne), by little, so objects still touch their shadows.
float3 shadowStart(float3 p,float3 n) {
    float3 up=dot(shadowFace,shadowFace)>0.5 ? shadowFace : n;
    float scale=max(max(abs(p.x),abs(p.y)),abs(p.z));
    return p+up*max(0.075,scale*2e-6);
}
// Chiang, Li and Burley 2019, equations 1–2: smooth the falloff at the geometric horizon.
float surfaceCosine(float3 n,float3 face,float3 toward) {
    float shading=saturate(dot(n,toward));
    float g=saturate(dot(face,toward)/max(shading*dot(face,n),1e-5));
    return shading*g*(1+g-g*g);
}
// Each world-space ray measures both contact and wider corner occlusion.
float indirectVisibility(float3 p,float3 n,float3 face) {
    const float nearReach=8, wideReach=44;
    float3 tx=normalize(cross(abs(n.z)<0.99?float3(0,0,1):float3(1,0,0),n)), ty=cross(n,tx);
    float3 origin=shadowStart(p,n);
    float contact=0, corner=0;
    [unroll] for(uint k=0;k<4;k++) {
        float r=sqrt((k+0.5)/4.0), a=6.2831853*(0.13+k*0.61803399);
        float3 d=tx*(r*cos(a))+ty*(r*sin(a))+n*sqrt(1-r*r);
        d=normalize(d+face*max(0.04-dot(d,face),0));
        float th; uint hp, hi;
        if(traceClosest(origin,d,wideReach,th,hp,hi)) {
            contact+=1-smoothstep(0,nearReach,th);
            corner+=1-smoothstep(0,wideReach,th);
        }
    }
    return 1-(0.35*contact+0.22*corner)*0.25;
}
// Which glowing surfaces light a point. With the plugin's "lights per surface" switch (fog block, second.y) a grid over the map
// (lightgrid.h) lists the lights that matter around the point, from all of the map's groups; otherwise the one list of the
// groups that matter around the camera. envB.y = 0 (nothing published, or lights dropped for safety) switches both off.
StructuredBuffer<Emitter> allLights : register(t14);
ByteAddressBuffer lightGrid : register(t15);   // origin, cell size | cells x y z, ready | per cell: byte offset, count | entries: light, fade << 16
struct LightList { uint first, count; bool local; };
LightList lightsAt(float3 p) {
    LightList l; l.first=0; l.count=min((uint)envB.y,128u); l.local=false;
    if(l.count==0 || emitters[768].second.y<0.5) return l;
    uint4 size=lightGrid.Load4(16);
    if(size.w!=1) return l;
    float4 grid=asfloat(lightGrid.Load4(0));
    int3 at=clamp((int3)floor((p-grid.xyz)/grid.w),0,(int3)size.xyz-1);
    uint2 range=lightGrid.Load2(32+(uint)(at.x+size.x*(at.y+size.y*at.z))*8);
    l.first=range.x; l.count=min(range.y,128u); l.local=true;
    return l;
}
Emitter lightAt(LightList l,uint k) {
    if(!l.local) return emitters[k];
    uint v=lightGrid.Load(l.first+k*4);
    Emitter e=allLights[v&0xffff]; e.radiance.rgb*=(v>>16)/65535.0;
    return e;
}
// Native light records store range instead of area and follow the map's attenuation.
float emitterForm(Emitter e,float3 d,float receiver,bool directional) {
    if(e.radiance.w<0) return 0;  // a fixture paired with a map light remains visible in mirrors
    float d2=dot(d,d);
    if(e.normalArea.w<0) {
        float distance=sqrt(d2), reach=-e.normalArea.w;
        if(distance<=1 || distance>=reach) return 0;
        float cone=e.second.w<=-0.999 ? 1 :
            smoothstep(e.second.w,max(e.second.x,e.second.w+1e-4),dot(e.normalArea.xyz,d/distance));
        float rangeFade=saturate(1-distance/reach);
        return receiver*cone*rangeFade*rangeFade/(1+0.00006*d2);
    }
    float near2=max(d2,e.posRadius.w*e.posRadius.w*0.8);
    float facing=directional ? emitterFacing(e,d*rsqrt(max(d2,1e-4))) : 1;
    return receiver*facing*e.normalArea.w/max(3.14159265*near2+e.normalArea.w,1e-6);
}
float emitterShadowGap(Emitter e) {
    return e.normalArea.w<0 ? 1 : clamp(e.posRadius.w*0.35,3,12);
}
bool emitterVisible(Emitter e,float3 origin,float3 target) {
    if(e.normalArea.w<0 && e.second.y<0.5) return true;
    float3 ray=target-origin;
    float distance=length(ray), end=distance-emitterShadowGap(e);
    float3 dir=ray/max(distance,1e-4);
    if(end>0.5 && traceAny(origin,dir,end)) return false;
    // The last few units before the light were never tested (so the ray does not stop on the lamp itself). A neon strip or
    // screen on the far side of a wall or floor thinner than that lit this side: round patches on walls with no lamp near.
    // Now that stretch is traced too, and only a glowing surface may be hit there. The lamp's own surface counts as glowing.
    if(e.normalArea.w<0) return true;   // the map's point lights have no surface of their own
    float3 from=origin+dir*max(end,0.0);
    float th; uint hp, hinst;
    if(!traceClosest(from,dir,distance-max(end,0.0)+1.0,th,hp,hinst)) return true;
    if(hinst!=0) return false;          // a player or weapon right in front of the light
    if(th>=distance-max(end,0.0)-1.5) return true;   // on the light's own surface (also glow the user gave a plain material)
    return matColor[(uint)(triMat[hp]+0.5)].a>0;
}
float3 secondEmitterSample(Emitter e,float3 p) {
    if(e.normalArea.w>=0) return lerp(e.posRadius.xyz,e.second.xyz,0.75);
    float3 toward=normalize(e.posRadius.xyz-p);
    float3 tangent=normalize(cross(abs(toward.z)<0.99 ? float3(0,0,1) : float3(1,0,0),toward));
    return e.posRadius.xyz+tangent*(e.posRadius.w*0.65);
}
float3 emitterLight(float3 p,float3 n) {
    emitterToward=0; emitterAmount=0;
    LightList list=lightsAt(p); uint count=list.count;   // at most 128: this loop runs for every pixel
    float best[EMITTER_SHADOWED]; uint bestId[EMITTER_SHADOWED]; float3 bestColour[EMITTER_SHADOWED];
    float cutoff=0;
    [unroll] for(uint k=0;k<EMITTER_SHADOWED;k++) { best[k]=0; bestId[k]=0; bestColour[k]=0; }
    [loop] for(uint i=0;i<count;i++) {
        Emitter e=lightAt(list,i);
        float3 d=e.posRadius.xyz-p; float dist2=dot(d,d); float3 dir=d*rsqrt(max(dist2,1e-4));
        float cosP=saturate(dot(n,dir)*0.9+0.1*saturate(1-dist2/(e.posRadius.w*e.posRadius.w*4+1)));
        if(cosP<=0) continue;
        if(e.normalArea.w<0) cosP=surfaceCosine(n,shadowFace,dir);
        float3 c=e.radiance.rgb*emitterForm(e,d,cosP,true);
        float lum=dot(c,float3(0.299,0.587,0.114));
        if(lum<=1e-6) continue;
        uint slot=0; float lowest=best[0];
        [unroll] for(uint k=1;k<EMITTER_SHADOWED;k++) if(best[k]<lowest) { lowest=best[k]; slot=k; }
        if(lum>lowest) {
            cutoff=max(cutoff,lowest);
            best[slot]=lum; bestId[slot]=i; bestColour[slot]=c;
        } else {
            cutoff=max(cutoff,lum);
        }
    }
    // Find the fourth-largest score. Three lights may spend a second ray,
    // but its influence must go to zero when a light is about to lose that ray.
    float4 top=0;
    [unroll] for(uint i=0;i<EMITTER_SHADOWED;i++) {
        float lum=best[i];
        float at=max(top.x,lum); lum=min(top.x,lum); top.x=at;
        at=max(top.y,lum); lum=min(top.y,lum); top.y=at;
        at=max(top.z,lum); lum=min(top.z,lum); top.z=at;
        top.w=max(top.w,lum);
    }
    float3 visibleColour=0;
    float3 origin=shadowStart(p,n);
    [loop] for(uint k=0;k<EMITTER_SHADOWED;k++) {
        if(best[k]<=0) continue;
        Emitter e=lightAt(list,bestId[k]);
        float share=emitterVisible(e,origin,e.posRadius.xyz) ? 1 : 0;
        float extra=0.5*smoothstep(top.w,max(top.w*1.3,top.w+1e-6),best[k]);
        if(extra>0 && !(e.normalArea.w<0 && e.posRadius.w<=0)) {
            float second=emitterVisible(e,origin,secondEmitterSample(e,p)) ? 1 : 0;
            share=lerp(share,second,extra);
        }
        // Weak lights fade in at the shadow-budget boundary. Keep the cutoff
        // band narrow so crowded scenes still receive light from near ties.
        if(cutoff>0) {
            float knee=max(cutoff*0.15,1e-6);
            float budget=smoothstep(cutoff,cutoff+knee,best[k]);
            float strength=saturate(cutoff/max(top.x,1e-6));
            share*=lerp(lerp(0.35,0.8,strength),1,budget);
        }
        if(share>0 && smokeOn()) { float3 toLight=e.posRadius.xyz-origin; float len=length(toLight); share*=smokeTransmittance(origin,toLight/max(len,1e-3),len,6); }
        visibleColour+=bestColour[k]*share;
        float3 delta=e.posRadius.xyz-p;
        emitterToward+=delta*rsqrt(max(dot(delta,delta),1e-4))*(best[k]*share);
        emitterAmount+=best[k]*share;
    }
    return visibleColour;
}
// ---- Indirect light: a grid of irradiance probes around the camera (after Majercik et al. 2019, "Dynamic Diffuse Global
// Illumination with Ray-Traced Irradiance Fields"). Each probe keeps the light arriving at it from all directions (here as a
// constant plus a linear term) and, per direction, the mean and mean squared distance to the nearest surface, which keeps
// light from leaking through walls. A quarter of the probes are re-traced each frame and blended into their history, so the
// result is smooth and does not shimmer. Rays that leave the map bring in the sky (or HDRI) light, with its shadowing.
#define PX 24
#define PY 24
#define PZ 8
#define PROBE_SPACING 64.0
#define PROBE_FLOATS 148   // 0..11 light (a0, ax, ay, az as rgb), 12..139 distance moments 8 x 8 x 2, 140..143 grid cell and "valid", 144..146 glowing surfaces seen directly (for the fog)
#define PROBE_RAYS 64
// Majercik et al. 2019 self-shadow bias (a little along the face, more back towards whoever sees the point) and Majercik
// et al. 2021 back-face detection: above this share of rays hitting the back of a surface, a probe is inside geometry.
#define PROBE_NORMAL_BIAS (0.045*PROBE_SPACING)
#define PROBE_VIEW_BIAS (0.18*PROBE_SPACING)
#define PROBE_INSIDE 0.25
RWStructuredBuffer<float> probes : register(u1);
StructuredBuffer<float> previousProbes : register(t16);

float readIrradianceProbe(uint address, bool previous) {
    return previous ? previousProbes[address] : probes[address];
}
int3 probeMod(int3 a) { int3 m=int3(PX,PY,PZ); return ((a%m)+m)%m; }
uint probeSlot(int3 s) { return (uint)(s.x+PX*(s.y+PY*s.z)); }
float2 octEncode(float3 d) {
    d/=abs(d.x)+abs(d.y)+abs(d.z);
    float2 o=d.z>=0 ? d.xy : (1-abs(d.yx))*float2(d.x>=0?1:-1,d.y>=0?1:-1);
    return o*0.5+0.5;
}
float3 octDecode(float2 uv) {
    float2 o=uv*2-1; float3 d=float3(o,1-abs(o.x)-abs(o.y));
    if(d.z<0) d.xy=(1-abs(d.yx))*float2(d.x>=0?1:-1,d.y>=0?1:-1);
    return normalize(d);
}
// Light arriving at a surface point from its surroundings (same units as the direct light: irradiance / pi).
float3 probeIrradiance(float3 p,float3 n,float3 face,bool previous=false,float3 toViewer=float3(0,0,0)) {
    // Keep the lookup on the visible side of thin walls and corners: a little along the face, more back along the ray that saw
    // p (toViewer, at most half that ray, so never through anything). A 1-unit push left a point in a wall/floor corner on the
    // plane of the floor, where probes under the floor could not be told apart from it: white patches along wall bases.
    float3 at=p+face*PROBE_NORMAL_BIAS+toViewer;
    probeToward=0; probeAmount=0;
    // Outside the grid, a sky visibility ray keeps overhangs from getting open-sky lighting.
    // Fade onto this estimate over the outer two cells.
    float3 half=float3(PX,PY,PZ)*0.5*PROBE_SPACING, from=abs(p-camEye.xyz);
    float3 margin=(half-from)/(2*PROBE_SPACING); float inside=saturate(min(min(margin.x,margin.y),margin.z));
    float3 open=0;
    if(inside<1) {
        float3 up=n+float3(0,0,0.6);
        float3 towardSky=up+face*max(0.05-dot(up,face),0);
        towardSky=normalize(towardSky);
        if(!traceAny(at,towardSky,4000)) open=skyMean(n,2.0/3.0)*0.6;   // the whole sky as the surface faces it (was one texel)
    }
    if(inside<=0) return open;
    float3 g=at/PROBE_SPACING-0.5; int3 base=(int3)floor(g); float3 f=g-floor(g);
    float3 sum=0; float total=0, possible=0;
    [loop] for(uint k=0;k<8;k++) {
        int3 off=int3(k&1,(k>>1)&1,k>>2), cell=base+off;
        uint b=probeSlot(probeMod(cell))*PROBE_FLOATS;
        if(readIrradianceProbe(b+143,previous)<0.5 || readIrradianceProbe(b+140,previous)!=(float)cell.x || readIrradianceProbe(b+141,previous)!=(float)cell.y || readIrradianceProbe(b+142,previous)!=(float)cell.z || readIrradianceProbe(b+147,previous)>PROBE_INSIDE) continue;
        float3 at0=(float3(cell)+0.5)*PROBE_SPACING, toProbe=at0-p;
        float side=dot(toProbe,face);
        if(side<-0.5) continue;
        float3 tri=lerp(1-f,f,float3(off));
        float wrap=(dot(toProbe*rsqrt(max(dot(toProbe,toProbe),1e-4)),n)+1)*0.5;
        float w=(wrap*wrap+0.2)*(tri.x*tri.y*tri.z+0.001);
        possible+=w;
        float3 v=at-at0; float dist=length(v);
        float2 t=clamp(octEncode(v/max(dist,1e-3))*8-0.5,0,7); uint2 t0=(uint2)t, t1=min(t0+1,uint2(7,7)); float2 tf=t-(float2)t0;
        float2 moments=0;
        [unroll] for(uint c=0;c<4;c++) {
            uint2 q=uint2((c&1)?t1.x:t0.x,(c>>1)?t1.y:t0.y); float qw=((c&1)?tf.x:1-tf.x)*((c>>1)?tf.y:1-tf.y);
            uint a=b+12+(q.y*8+q.x)*2; moments+=float2(readIrradianceProbe(a,previous),readIrradianceProbe(a+1,previous))*qw;
        }
        if(dist>moments.x) {   // Chebyshev bound: how likely the point is visible from the probe
            float variance=abs(moments.y-moments.x*moments.x)+1, delta=dist-moments.x, seen=variance/(variance+delta*delta);
            float vis=max(seen*seen*seen,0);
            if(vis<0.2) vis*=vis*vis*25.0;   // Majercik 2019: a mostly hidden probe gives next to nothing (it used to keep up to 20 %)
            w*=vis;
        }
        if(w<=1e-7) continue;
        float3 a0=float3(readIrradianceProbe(b,previous),readIrradianceProbe(b+1,previous),readIrradianceProbe(b+2,previous)), ax=float3(readIrradianceProbe(b+3,previous),readIrradianceProbe(b+4,previous),readIrradianceProbe(b+5,previous)),
               ay=float3(readIrradianceProbe(b+6,previous),readIrradianceProbe(b+7,previous),readIrradianceProbe(b+8,previous)), az=float3(readIrradianceProbe(b+9,previous),readIrradianceProbe(b+10,previous),readIrradianceProbe(b+11,previous));
        sum+=max(a0+2*(ax*n.x+ay*n.y+az*n.z),0)*w; total+=w;
        probeToward+=2*float3(lightness(ax),lightness(ay),lightness(az))*w; probeAmount+=lightness(a0)*w;
    }
    // Do not normalize nearly occluded probes back to full intensity.
    float inv=rcp(max(max(total,possible*0.15),1e-6));
    probeToward*=inv*inside;
    probeAmount*=inv*inside;
    return lerp(open,sum*inv,inside);
}
// The colour of a player or weapon where a ray hit it: the plugin samples each material at the vertices (sRGB), behind
// the positions and normals (room for 1200000 of each).
float3 actorColour(uint prim,float2 bary) {
    uint3 v=dynPositions.Load3(19200000+prim*12);
    float3 c=0, w=float3(1-bary.x-bary.y,bary.x,bary.y);
    [unroll] for(uint k=0;k<3;k++) c+=w[k]*pow(float3(v[k]&255,(v[k]>>8)&255,(v[k]>>16)&255)/255.0,2.2);
    return c;
}
// The glowing surfaces' light on a probe ray's hit: one light picked in proportion to its unshadowed share, one shadow ray.
// Noisy for a single ray; the probe's average over rays and frames is not.
uint sceneLightCount();
float3 sceneArrive(uint i,float3 p,out float3 dir,out float distance);
float3 emitterSample(float3 p,float3 n,inout uint seed) {
    LightList list=lightsAt(p); uint count=list.count;
    float sum=0, chosenWeight=0; uint chosen=0; float3 chosenColour=0;
    [loop] for(uint i=0;i<count;i++) {
        Emitter e=lightAt(list,i);
        float3 d=e.posRadius.xyz-p; float dist2=dot(d,d); float3 dir=d*rsqrt(max(dist2,1e-4));
        float cosP=e.normalArea.w<0 ? surfaceCosine(n,shadowFace,dir) :
            saturate(dot(n,dir)*0.9+0.1*saturate(1-dist2/(e.posRadius.w*e.posRadius.w*4+1)));
        if(cosP<=0) continue;
        float3 c=e.radiance.rgb*emitterForm(e,d,cosP,true);
        float w=dot(c,float3(0.299,0.587,0.114));
        if(w<=1e-6) continue;
        sum+=w; if(rnd(seed)*sum<w) { chosen=i; chosenWeight=w; chosenColour=c; }
    }
    float3 target=0; float gap=2;
    if(chosenWeight>0) {
        Emitter e=lightAt(list,chosen);
        target=rnd(seed)<0.5 ? e.posRadius.xyz : secondEmitterSample(e,p);
        gap=(e.normalArea.w<0 && e.second.y<0.5) ? 1e9 : emitterShadowGap(e);
    }
    // Include authored lights in the same one-ray bounce estimator.
    [loop] for(uint i=0;i<sceneLightCount();++i) {
        float3 to; float distance;
        float3 c=sceneArrive(i,p,to,distance)*saturate(dot(n,to));
        float w=lightness(c);
        if(w<=1e-6) continue;
        sum+=w;
        if(rnd(seed)*sum<w) { target=p+to*distance; gap=2; chosenWeight=w; chosenColour=c; }
    }
    if(chosenWeight<=0) return 0;
    float3 origin=shadowStart(p,n), d=target-origin; float len=length(d);
    float stop=len-gap;
    if(stop>0.5 && traceAny(origin,d/len,stop)) return 0;
    return chosenColour*(sum/chosenWeight);
}
// The ray met the back of a map surface (its stored normal points along the ray): the probe sits inside a wall, a floor slab
// or the closed space under the map. face: triNormal, already turned toward the ray.
bool hitBack(uint prim,uint inst,float2 bary,float3 face) {
    if(inst!=0 || pad==0) return false;
    uint3 v=positions.Load3(pad*12+prim*12);
    float3 n=0, w=float3(1-bary.x-bary.y,bary.x,bary.y);
    [unroll] for(uint k=0;k<3;k++) n+=w[k]*(float3(v[k]&1023,(v[k]>>10)&1023,(v[k]>>20)&1023)/511.5-1.0);
    return dot(n,n)>=0.25 && dot(n,face)<-0.2*length(n);
}
groupshared float4 probeRay[PROBE_RAYS];     // radiance, distance
groupshared float3 probeDir[PROBE_RAYS];
groupshared uint probeFresh;
[numthreads(PROBE_RAYS,1,1)]
void probeUpdate(uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    uint slot=group.x*4+(frame&3);
    int3 s=int3(slot%PX,(slot/PX)%PY,slot/(PX*PY));
    int3 base=(int3)floor(camEye.xyz/PROBE_SPACING)-int3(PX,PY,PZ)/2;
    int3 cell=base+probeMod(s-base);
    uint b=slot*PROBE_FLOATS;
    if(lane==0) probeFresh=(probes[b+143]<0.5 || probes[b+140]!=(float)cell.x || probes[b+141]!=(float)cell.y || probes[b+142]!=(float)cell.z) ? 1 : 0;
    float3 origin=(float3(cell)+0.5)*PROBE_SPACING;
    // spherical Fibonacci directions, turned randomly each frame
    uint turnSeed=hash(frame*7919u+13u);
    float3 axis=normalize(float3(rnd(turnSeed),rnd(turnSeed),rnd(turnSeed))*2-1+1e-3);
    float turn=rnd(turnSeed)*6.2831853;
    float z=1-(2*lane+1.0)/PROBE_RAYS, r=sqrt(saturate(1-z*z)), phi=lane*2.39996323;
    float3 d0=float3(r*cos(phi),r*sin(phi),z);
    float3 dir=d0*cos(turn)+cross(axis,d0)*sin(turn)+axis*dot(axis,d0)*(1-cos(turn));
    uint seed=hash(slot*131u+lane*9277u+frame*26699u+1u);
    float th; uint hp, hinst; float3 radiance=0; float dist=4000;
    if(traceClosest(origin,dir,4000,th,hp,hinst)) {
        dist=th;
        float4 mc=hinst==1 ? float4(actorColour(hp,hitBary),0) : matColor[(uint)(triMat[hp]+0.5)];
        float3 face=triNormal(hp,hinst,dir), hn=shadingNormal(hp,hinst,hitBary,face), hpos=origin+dir*th;
        if(hitBack(hp,hinst,hitBary,face)) dist=-0.2*th;   // back of a surface: no light, short distance (negative = counted below)
        else if(mc.a<=0) {   // glowing surfaces are left out: their direct light is computed exactly elsewhere
            float3 sdir=normalize(sun.xyz); float ndl=surfaceCosine(hn,face,sdir), vis=0;
            shadowFace=face;
            if(ndl>0 && sun.w>0) vis=traceAny(shadowStart(hpos,hn),sdir,30000)?0:cloudShadow(hpos,sdir);
            float3 light=sunColor.rgb*sun.w*3.0*ndl*vis+emitterSample(hpos,hn,seed)+probeIrradiance(hpos,hn,face,true,-dir*min(PROBE_VIEW_BIAS,0.5*th));
            radiance=mc.rgb*light;
        }
    } else radiance=skyRadiance(dir);
    probeRay[lane]=float4(min(radiance,64.0),dist); probeDir[lane]=dir;
    GroupMemoryBarrierWithGroupSync();   // the group now has all its traced rays
    float keep=probeFresh ? 0.0 : 0.93;
    {   // distance moments: this thread owns one direction texel
        uint2 q=uint2(lane%8,lane/8); float3 texel=octDecode((float2(q)+0.5)/8);
        float2 m=0; float w=0;
        [loop] for(uint i=0;i<PROBE_RAYS;i++) {
            float c=pow(saturate(dot(texel,probeDir[i])),50);
            if(c<=0.001) continue;
            float limited=min(abs(probeRay[i].w),PROBE_SPACING*1.8);
            m+=float2(limited,limited*limited)*c; w+=c;
        }
        uint a=b+12+lane*2;
        if(w>0) { m/=w; probes[a]=lerp(m.x,probes[a],keep); probes[a+1]=lerp(m.y,probes[a+1],keep); }
        else if(probeFresh) { probes[a]=PROBE_SPACING*1.8; probes[a+1]=PROBE_SPACING*PROBE_SPACING*3.24; }
    }
    if(lane<4) {   // light: a0 = mean radiance, ax/ay/az = mean radiance x direction (one thread per term)
        float3 term=0; float front=0;   // rays that met the back of a surface carry no light and do not count
        [loop] for(uint i=0;i<PROBE_RAYS;i++) if(probeRay[i].w>=0) { term+=probeRay[i].rgb*(lane==0 ? 1.0 : probeDir[i][lane-1]); front+=1; }
        term/=max(front,1.0);
        const float keepLight=probeFresh ? 0.0 : probeLightKeep();   // light may change fast (a moving sun); the distances only change with the map
        [unroll] for(uint c=0;c<3;c++) probes[b+lane*3+c]=lerp(term[c],probes[b+lane*3+c],keepLight);
    }
    if(lane==5) {   // light of the glowing surfaces at the probe itself, from all sides: one chosen light, its shadow ray, scaled to the sum
        LightList list=lightsAt(origin); uint count=list.count, chosen=0; float sum=0, chosenWeight=0; float3 chosenColour=0;
        [loop] for(uint i=0;i<count;i++) {
            Emitter e=lightAt(list,i);
            float3 d=e.posRadius.xyz-origin;
            float3 c=e.radiance.rgb*emitterForm(e,d,0.25,e.second.w>0);
            float w=lightness(c); if(w<=1e-7) continue;
            sum+=w; if(rnd(seed)*sum<w) { chosen=i; chosenWeight=w; chosenColour=c; }
        }
        float3 glow=0;
        if(chosenWeight>0) {
            Emitter c0=lightAt(list,chosen);
            if(emitterVisible(c0,origin,c0.posRadius.xyz)) glow=chosenColour*(sum/chosenWeight);
        }
        [unroll] for(uint c=0;c<3;c++) probes[b+144+c]=lerp(min(glow[c],64.0),probes[b+144+c],keep);
    }
    if(lane==4) {   // b+147 (unused until now): smoothed share of back-face rays; above PROBE_INSIDE the lookups skip this probe
        float back=0;
        [loop] for(uint i=0;i<PROBE_RAYS;i++) back+=probeRay[i].w<0 ? 1.0 : 0.0;
        probes[b+147]=keep>0 ? lerp(back/PROBE_RAYS,probes[b+147],keep) : back/PROBE_RAYS;
        probes[b+140]=cell.x; probes[b+141]=cell.y; probes[b+142]=cell.z; probes[b+143]=1;
    }
}
// Light arriving at a point in the air from all sides: indirect plus glowing surfaces, from the probes that see it.
// Light of the glowing surfaces at a point, as the probes around it saw it.
float3 probeGlow(float3 p) {
    float3 g=p/PROBE_SPACING-0.5; int3 base=(int3)floor(g); float3 f=g-floor(g);
    float3 sum=0; float total=0;
    [loop] for(uint k=0;k<8;k++) {
        int3 off=int3(k&1,(k>>1)&1,k>>2), cell=base+off;
        uint b=probeSlot(probeMod(cell))*PROBE_FLOATS;
        if(probes[b+143]<0.5 || probes[b+140]!=(float)cell.x || probes[b+141]!=(float)cell.y || probes[b+142]!=(float)cell.z) continue;
        float3 v=p-(float3(cell)+0.5)*PROBE_SPACING; float dist=length(v);
        uint2 q=(uint2)clamp(octEncode(v/max(dist,1e-3))*8,0,7); uint a=b+12+(q.y*8+q.x)*2;
        float w=1;
        if(dist>probes[a]) { float variance=abs(probes[a+1]-probes[a]*probes[a])+1, delta=dist-probes[a], seen=variance/(variance+delta*delta); w=seen*seen*seen; }
        float3 tri=lerp(1-f,f,float3(off)); w*=tri.x*tri.y*tri.z+0.001;
        sum+=float3(probes[b+144],probes[b+145],probes[b+146])*w; total+=w;
    }
    return total>1e-6 ? sum/total : float3(0,0,0);
}
// ---- Lights made by effects (explosions, muzzle flashes, fire, sparks), found by the plugin each frame: entry 771 holds
// their number, the entries behind it position + disk area and colour + range (range > 0: one of the game's own effect
// lights). Same falloff as the plugin's fxArrive.
// Editor lights have finite range and a smooth cone. They use the same acceleration
// structure for visibility as the rest of the scene, including moving actors.
#define SCENE_LIGHT_ENTRY 788
uint sceneLightCount() { return min((uint)emitters[SCENE_LIGHT_ENTRY].posRadius.x,8u); }
float3 sceneArrive(uint i,float3 p,out float3 dir,out float distance) {
    Emitter e=emitters[SCENE_LIGHT_ENTRY+1+i];
    float3 delta=e.posRadius.xyz-p;
    float d2=dot(delta,delta);
    dir=0; distance=0;
    if(d2<=1e-4 || d2>=e.posRadius.w*e.posRadius.w) return 0;
    distance=sqrt(d2); dir=delta/distance;
    float cone=e.normalArea.w<=-0.999 ? 1 :
        smoothstep(e.normalArea.w,max(e.radiance.w,e.normalArea.w+0.0001),-dot(dir,e.normalArea.xyz));
    float fade=1-distance/e.posRadius.w;
    return e.radiance.rgb*(cone*fade*fade);
}
float3 sceneSurfaceLight(float3 p,float3 n) {
    float3 total=0;
    [loop] for(uint i=0;i<sceneLightCount();++i) {
        float3 toward; float distance;
        float3 color=sceneArrive(i,p,toward,distance)*surfaceCosine(n,shadowFace,toward);
        if(!any(color>0)) continue;
        if(distance>2 && traceAny(shadowStart(p,n),toward,distance-2)) continue;
        total+=color;
        float weight=lightness(color);
        emitterToward+=toward*weight;
        emitterAmount+=weight;
    }
    return total;
}
float fogPhase(float cosine);
float3 sceneVolumeLight(float3 p,float3 view) {
    float3 total=0;
    [loop] for(uint i=0;i<sceneLightCount();++i) {
        float3 toward; float distance;
        float3 color=sceneArrive(i,p,toward,distance);
        if(!any(color>0)) continue;
        if(distance>2 && traceAny(p,toward,distance-2)) continue;
        total+=color*fogPhase(dot(view,toward));
    }
    return total;
}

#define FX_ENTRY 771
uint fxCount() { return min((uint)emitters[FX_ENTRY].posRadius.x,16u); }
float3 fxArrive(uint k,float3 p,out float3 to) {
    Emitter e=emitters[FX_ENTRY+1+k]; to=e.posRadius.xyz-p; float d2=dot(to,to), range=e.normalArea.w;
    if(range>0) { float x=d2/(range*range), fade=saturate(1-x*x); return e.normalArea.rgb*(fade*fade/(1+d2/(0.09*range*range))); }
    float area=max(e.posRadius.w,220); return min(e.normalArea.rgb*area/(3.14159265*d2+area),4);
}
// Whether the way from origin to effect light k is free. The light is taken a little towards the camera (a flame's sprite
// stands where its geometry would hide it), and the ray stops short of it (the weapon at a muzzle flash). Neighbouring
// traced points (corner 0..3) aim at different spots of the source, and the plugin averages them: a soft shadow edge
// without noise.
bool fxReaches(uint k,float3 origin,uint corner) {
    Emitter e=emitters[FX_ENTRY+1+k];
    float3 at=e.posRadius.xyz; float3 toEye=normalize(camEye.xyz-at); at+=toEye*10;
    float radius=e.normalArea.w>0 ? 14 : clamp(sqrt(e.posRadius.w/3.14159265)*0.6,6,28);
    float3 sx=normalize(cross(abs(toEye.z)<0.9?float3(0,0,1):float3(1,0,0),toEye)), sy=cross(toEye,sx);
    float turn=corner*1.5707963+0.6+k;
    at+=(sx*cos(turn)+sy*sin(turn))*radius*(corner&1 ? 1.0 : 0.5);
    float3 d=at-origin; float len=length(d), stop=len-clamp(len*0.15,6,18);
    return stop<=0.5 || !traceAny(origin,d/len,stop);
}
// Bit k set: effect light k reaches p, or is too weak there to matter.
uint fxShadows(float3 p,float3 n,uint corner) {
    uint bits=0xffff, count=fxCount();
    [loop] for(uint k=0;k<count;k++) {
        float3 to; float3 arrive=fxArrive(k,p,to);
        if(dot(n,to)<=0 || max(arrive.r,max(arrive.g,arrive.b))<0.004) continue;
        if(!fxReaches(k,shadowStart(p,n),corner)) bits&=~(1u<<k);
        else if(smokeOn()) {   // smoke in between: the light gets through with that chance (the plugin's 9-tap filter and history average it)
            float len=length(to); float through=smokeTransmittance(shadowStart(p,n),to/max(len,1e-3),len,6);
            uint seed=hash(asuint(p.x)^asuint(p.z)*2654435761u^(k*40503u)^(frame*9973u));
            if((seed&0xffffu)/65536.0>=through) bits&=~(1u<<k);
        }
    }
    return bits;
}
// Effect light on a surface a reflection ray hit.
float3 fxOnHit(float3 p,float3 n) {
    float3 sum=0; uint count=fxCount();
    [loop] for(uint k=0;k<count;k++) {
        float3 to; float3 arrive=fxArrive(k,p,to)*saturate(dot(n,normalize(to)));
        if(max(arrive.r,max(arrive.g,arrive.b))<0.012) continue;
        if(fxReaches(k,p+n*1.5,0)) { float len=length(to); sum+=arrive*smokeTransmittance(p+n*1.5,to/max(len,1e-3),len,4); }
    }
    return sum;
}
// The effects themselves as a reflection ray passes them (a flash or a fire seen in a mirror, also when it is out of the
// camera's view): a soft glowing ball where each light is.
float3 fxBalls(float3 o,float3 d,float reach) {
    float3 sum=0; uint count=fxCount();
    [loop] for(uint k=0;k<count;k++) {
        Emitter e=emitters[FX_ENTRY+1+k];
        float along=dot(e.posRadius.xyz-o,d);
        if(along<=2 || along>=reach+8) continue;
        float radius=e.normalArea.w>0 ? 9 : clamp(sqrt(e.posRadius.w/3.14159265),6,36);
        float off=length(o+d*along-e.posRadius.xyz)/radius;
        if(off<1) sum+=min(e.normalArea.rgb*0.7,6)*(1-off*off)*(1-off*off);
    }
    return sum;
}
// The fog controls: one extra entry behind the emitter list (helper.cpp).
#define FOG_ENTRY 768
float3 fogTint()        { return emitters[FOG_ENTRY].posRadius.xyz; }
float fogSunShare()     { return emitters[FOG_ENTRY].posRadius.w; }
float fogLampShare()    { return emitters[FOG_ENTRY].normalArea.x; }
float fogAmbientShare() { return emitters[FOG_ENTRY].normalArea.y; }
float fogLightShare()   { return emitters[FOG_ENTRY].second.z; }   // the editor's own lights in the air: apart from fogLampShare, the map's lamps and screens (plugin: fogMore[14])
float fogHash(float3 c) { c=frac(c*0.1031); c+=dot(c,c.yzx+33.33); return frac((c.x+c.y)*c.z); }
float fogValue(float3 q) {
    float3 c=floor(q), f=frac(q); f=f*f*(3-2*f);
    return lerp(lerp(lerp(fogHash(c),fogHash(c+float3(1,0,0)),f.x),lerp(fogHash(c+float3(0,1,0)),fogHash(c+float3(1,1,0)),f.x),f.y),
                lerp(lerp(fogHash(c+float3(0,0,1)),fogHash(c+float3(1,0,1)),f.x),lerp(fogHash(c+float3(0,1,1)),fogHash(c+1),f.x),f.y),f.z);
}
// Fog density at a point: thinning above the base height, broken up by drifting noise.
float fogDensityAt(float3 p,float cell) {   // cell: size of the volume cell asking (0: a point)
    float4 a=emitters[FOG_ENTRY].normalArea, b=emitters[FOG_ENTRY].radiance;
    float d=fogA.x;
    if(a.w>0) d*=exp(-max(p.z-a.z,0)*a.w);
    if(b.x>0) {
        float3 q=(p+float3(b.z*b.w,b.z*b.w*0.45,0))/max(b.y,16);
        float n=fogValue(q)*0.65+fogValue(q*2.3)*0.35;
        d*=max(1+b.x*saturate(b.y/(cell*5+1))*(n*2-1)*1.8,0);   // patches smaller than a few cells would only show as blocks
    }
    return d;
}
float3 fogLight(float3 p,bool withGlow) {
    float3 open=skyMean(float3(0,0,1),0.5)*0.4;   // the sky above as a whole (was the zenith texel alone)
    float3 g=p/PROBE_SPACING-0.5; int3 base=(int3)floor(g); float3 f=g-floor(g);
    float3 sum=0; float total=0;
    [loop] for(uint k=0;k<8;k++) {
        int3 off=int3(k&1,(k>>1)&1,k>>2), cell=base+off;
        uint b=probeSlot(probeMod(cell))*PROBE_FLOATS;
        if(probes[b+143]<0.5 || probes[b+140]!=(float)cell.x || probes[b+141]!=(float)cell.y || probes[b+142]!=(float)cell.z) continue;
        float3 at=(float3(cell)+0.5)*PROBE_SPACING, v=p-at; float dist=length(v);
        uint2 q=(uint2)clamp(octEncode(v/max(dist,1e-3))*8,0,7); uint a=b+12+(q.y*8+q.x)*2;
        float w=1;
        if(dist>probes[a]) { float variance=abs(probes[a+1]-probes[a]*probes[a])+1, delta=dist-probes[a], seen=variance/(variance+delta*delta); w=seen*seen*seen; }
        float3 tri=lerp(1-f,f,float3(off)); w*=tri.x*tri.y*tri.z+0.001;
        sum+=(float3(probes[b],probes[b+1],probes[b+2])*fogAmbientShare()+(withGlow ? float3(probes[b+144],probes[b+145],probes[b+146])*fogLampShare() : float3(0,0,0)))*w; total+=w;
    }
    return total>1e-6 ? sum/total : open;
}
// ---- Volumetric fog: a grid of cells that follows the camera's view (after Wronski 2014 / Hillaire 2015, "froxels"). Each frame
// every cell gets the light arriving at its point: the sun and one glowing surface (chosen from random candidates), each with
// its own shadow ray, plus the bounce light of the probes. Cells are jittered and blended with where they were last frame, so the
// result is smooth. Columns are then summed front to back; the plugin reads that sum at ANY distance, so players, glass,
// particles and sky each get exactly the air in front of them.
#define FOG_MAX (128*72*48)
#define FOG_BASE (PX*PY*PZ*PROBE_FLOATS)     // behind the probes: 16 floats previous camera, then this frame's cells, then the smoothed history
#define FOG_NEAR 8.0
uint3 fogGrid() { return (W/2)*(H/2)>=FOG_MAX ? uint3(128,72,48) : uint3(80,45,32); }
float fogDistance(float s) { return FOG_NEAR+(max(fogA.w,FOG_NEAR+1)-FOG_NEAR)*s*s; }       // finer near the camera
float fogSlice(float z) { return sqrt(saturate((z-FOG_NEAR)/max(fogA.w-FOG_NEAR,1))); }
float fogPhase(float cosine) { float g=clamp(fogA.z,-0.8,0.8); return (1-g*g)/pow(max(1+g*g-2*g*cosine,1e-3),1.5); }   // 1 when the air scatters evenly
float4 fogRead(uint at) { return float4(probes[at],probes[at+1],probes[at+2],probes[at+3]); }
void fogWrite(uint at,float4 v) { [unroll] for(uint c=0;c<4;c++) probes[at+c]=v[c]; }
[numthreads(64,1,1)]
void fogScatter(uint3 id : SV_DispatchThreadID) {
    uint3 g=fogGrid(); uint n=id.x; if(n>=g.x*g.y*g.z) return;
    uint3 f=uint3(n%g.x,(n/g.x)%g.y,n/(g.x*g.y));
    uint seed=hash(n*1973u+frame*26699u+7u);
    float jx=rnd(seed), jy=rnd(seed), jz=rnd(seed);
    float2 uv=(float2(f.xy)+float2(jx,jy))/float2(g.xy);
    float3 ray=camFwd.xyz-camLeft.xyz*((uv.x*2-1)*camFwd.w)+camUp.xyz*((1-uv.y*2)*camLeft.w);
    float3 p=camEye.xyz+ray*fogDistance((f.z+jz)/g.z), view=normalize(ray);
    // where this cell's centre was in the previous frame's grid
    float2 cuv=(float2(f.xy)+0.5)/float2(g.xy);
    float3 centre=camEye.xyz+(camFwd.xyz-camLeft.xyz*((cuv.x*2-1)*camFwd.w)+camUp.xyz*((1-cuv.y*2)*camLeft.w))*fogDistance((f.z+0.5)/g.z);
    float4 pe=fogRead(FOG_BASE), pf=fogRead(FOG_BASE+4), pl=fogRead(FOG_BASE+8), pu=fogRead(FOG_BASE+12);
    float3 v=centre-pe.xyz; float z=dot(v,pf.xyz);
    float4 before=0; bool known=false;
    if(pe.w>0 && z>FOG_NEAR) {
        float2 old=float2(0.5-0.5*dot(v,pl.xyz)/(z*pf.w),0.5-0.5*dot(v,pu.xyz)/(z*pl.w));
        float depthAt=fogSlice(z)*g.z-0.5;
        if(all(old>=0) && all(old<=1) && depthAt<g.z-0.5) {
            float3 at=clamp(float3(old*float2(g.xy)-0.5,depthAt),0,float3(g)-1);
            uint3 b=(uint3)at; float3 t=at-(float3)b;
            [unroll] for(uint k=0;k<8;k++) {
                uint3 o=uint3(k&1,(k>>1)&1,k>>2), q=min(b+o,g-1);
                float3 w=lerp(1-t,t,float3(o));
                before+=fogRead(FOG_BASE+16+FOG_MAX*4+(q.x+g.x*(q.y+g.y*q.z))*4)*(w.x*w.y*w.z);
            }
            known=true;
        }
    }
    bool same=abs(pe.w-emitters[FOG_ENTRY].second.x)<=0.001;
    // Half of the cells trace rays each frame (a checkerboard that swaps); the others carry what they had to their new place.
    if(known && same && ((f.x+f.y+f.z+frame)&1)!=0) { fogWrite(FOG_BASE+16+n*4,before); return; }
    float3 light=fogLight(p,false);
    light+=sceneVolumeLight(p,view)*fogLightShare();
    float3 sdir=normalize(sun.xyz);
    if(sun.w>0 && fogSunShare()>0 && !traceAny(p,sdir,30000)) light+=cloudShadow(p,sdir)*sunColor.rgb*sun.w*0.75*fogPhase(dot(view,sdir))*fogSunShare()*smokeTransmittance(p,sdir,1500,8);   // shafts cut by smoke; the particles are lit from these cells, so smoke shades itself
    LightList list=lightsAt(p); uint count=list.count;
    if(count>0) {
        uint tries=min(count,24u), chosen=0; float sum=0, chosenWeight=0; float3 chosenColour=0;
        [loop] for(uint k=0;k<tries;k++) {
            uint i=count<=24 ? k : min((uint)(rnd(seed)*count),count-1);
            Emitter e=lightAt(list,i);
            float3 d=e.posRadius.xyz-p;
            float3 c=e.radiance.rgb*emitterForm(e,d,0.25,false);
            float w=lightness(c); if(w<=1e-7) continue;
            sum+=w; if(rnd(seed)*sum<w) { chosen=i; chosenWeight=w; chosenColour=c; }
        }
        if(chosenWeight>0) {
            Emitter c0=lightAt(list,chosen); float3 d=c0.posRadius.xyz-p;
            if(emitterVisible(c0,p,c0.posRadius.xyz)) light+=chosenColour*(sum/chosenWeight)*((float)count/tries)*fogPhase(dot(view,normalize(d)))*fogLampShare();
        }
    }
    float density=fogDensityAt(p,length(p-camEye.xyz)*2*camFwd.w/g.x);
    float4 now=float4(min(light,12.0)*fogTint()*density*fogA.y,density);   // light scattered towards the eye per unit length, extinction
    // a control changed: catch up at once; drifting noise: a shorter memory
    if(known) {
        float keep=!same ? 0.4 : (emitters[FOG_ENTRY].radiance.x>0 && emitters[FOG_ENTRY].radiance.z>0 ? 0.8 : 0.9);
        now=lerp(now,before,keep);
    }
    fogWrite(FOG_BASE+16+n*4,now);
}
// Sums each column front to back into the odd pixels of the mirror band (cell n at odd pixel n), keeps this frame's cells as history.
[numthreads(8,8,1)]
void fogIntegrate(uint3 id : SV_DispatchThreadID) {
    uint3 g=fogGrid(); if(id.x>=g.x || id.y>=g.y) return;
    float2 uv=(float2(id.xy)+0.5)/float2(g.xy);
    float stretch=length(camFwd.xyz-camLeft.xyz*((uv.x*2-1)*camFwd.w)+camUp.xyz*((1-uv.y*2)*camLeft.w));
    float3 added=0; float through=1, from=0;
    [loop] for(uint k=0;k<g.z;k++) {
        uint n=id.x+g.x*(id.y+g.y*k);
        float to=fogDistance((k+1.0)/g.z);
        if(fogA.x>0) {
            fogWrite(FOG_BASE+16+FOG_MAX*4+n*4,fogRead(FOG_BASE+16+n*4));
            // each slab is a 5 x 5 blur of its cells: single shadow rays are on or off, and showed as square blocks
            float4 cell=0; float total=0;
            [unroll] for(int oy=-2;oy<=2;oy++) {
                [unroll] for(int ox=-2;ox<=2;ox++) {
                    int2 q=clamp(int2(id.xy)+int2(ox,oy),int2(0,0),int2(g.xy)-1);
                    float w=(3-abs(ox))*(3-abs(oy));
                    cell+=fogRead(FOG_BASE+16+(q.x+g.x*(q.y+g.y*k))*4)*w; total+=w;
                }
            }
            cell/=total;
            // the light arriving in this cell (the fog's light without its density), for the plugin to light particles with
            bool usable=cell.a>1e-12 && fogA.y>1e-3;
            outTex[uint2(2*(n%(W/2))+1,3*H+2*(n/(W/2))+1)]=usable ? float4(cell.rgb/(cell.a*max(fogTint()*fogA.y,1e-4)),1) : float4(0,0,0,0);
            float pass=exp(-cell.a*(to-from)*stretch);
            added+=through*cell.rgb/max(cell.a,1e-6)*(1-pass); through*=pass;
        }
        if(fogA.x<=0) outTex[uint2(2*(n%(W/2))+1,3*H+2*(n/(W/2))+1)]=float4(0,0,0,0);
        from=to;
        uint wide=W/2;
        outTex[uint2(2*(n%wide)+1,H+2*(n/wide)+1)]=float4(added,through);
    }
    if(id.x==0 && id.y==0) {
        fogWrite(FOG_BASE,float4(camEye.xyz,fogA.x>0 ? emitters[FOG_ENTRY].second.x : 0)); fogWrite(FOG_BASE+4,camFwd); fogWrite(FOG_BASE+8,camLeft); fogWrite(FOG_BASE+12,camUp);
    }
}
// The glowing-surface light is the expensive part, so it is evaluated once per 2 x 2 pixels (the even ones) and shared inside the 8 x 8 group.
groupshared float4 sharedLight[16];   // rgb, forward distance of the surface it was computed on (0 = none)
groupshared float3 sharedNormal[16];
groupshared float4 sharedMirror[16];  // reflected radiance, length of the reflection ray
groupshared float sharedMirrorActor[16];   // 1: that reflection ray hit a player or a weapon
static float mirrorHitActor=0;
groupshared float4 sharedIndirect[16];
groupshared float4 sharedToward[16];  // light-weighted directions toward the light, and the sum of the weights
groupshared float4 sharedGlass[16];   // what a pane or water surface in front mirrors; a = its forward distance (negative: glowing)
groupshared float4 sharedFx[16];      // which effect lights reach the point: bits 0..7, bits 8..15, 1 = traced, forward distance
// The surface a ray hit, from its own textures: the colour at the mip that matches the ray's width there (footprint, game
// units), and the normal map's bend of the shading normal. Leaves both as they are without exported textures.
// envB.w = byte offset of the texture coordinates behind the positions (0 = none).
void texturedHit(uint prim,float2 bary,float3 dir,float footprint,inout float3 albedo,inout float3 normal) {
    uint uvAt=asuint(envB.w);
    if(uvAt==0) return;
    float slice=floor(triMat[prim]+0.5);
    float3 a=asfloat(positions.Load3(prim*36)), e1=asfloat(positions.Load3(prim*36+12))-a, e2=asfloat(positions.Load3(prim*36+24))-a;
    float2 ta=asfloat(positions.Load2(uvAt+prim*24)), d1=asfloat(positions.Load2(uvAt+prim*24+8))-ta, d2=asfloat(positions.Load2(uvAt+prim*24+16))-ta;
    float2 uv=ta+d1*bary.x+d2*bary.y;
    float3 facet=cross(e1,e2); float area=max(length(facet),1e-6), det=d1.x*d2.y-d1.y*d2.x;
    float cosine=max(abs(dot(dir,facet/area)),0.2);
    float lod=0.5*log2(max(abs(det)/area,1e-14))+log2(max(footprint/cosine,1e-4));   // log2 of the footprint in texture units
    albedo=albedoMaps.SampleLevel(surfaceSamp,float3(uv,slice),lod+9).rgb;   // 512 texels = 2^9
    float3 bend=normalMaps.SampleLevel(surfaceSamp,float3(uv,slice),lod+8).xyz;
    if(bend.z>0.5 && abs(det)>1e-10) {
        float2 xy=bend.xy*2-1;
        float3 T=(e1*d2.y-e2*d1.y)/det, B=(e2*d1.x-e1*d2.x)/det;
        T-=normal*dot(normal,T); B-=normal*dot(normal,B);
        float scale=max(dot(T,T),dot(B,B));
        if(scale>1e-20) normal=normalize((T*xy.x+B*xy.y)*rsqrt(scale)+normal*sqrt(saturate(1-dot(xy,xy))));
    }
}
// What a perfect mirror at p sees. One fixed ray, no randomness: the plugin blurs it by the surface roughness and, where the thing hit is a
// glowing surface visible on screen, replaces it with the game's own pixel.
float4 mirrorSurface(float3 p,float3 origin,float3 r) {
    float th; uint hp, hinst;
    if(!traceClosest(origin,r,12000,th,hp,hinst)) return float4(skyRadiance(r),12000);
    if(hinst==1) mirrorHitActor=1;
    float4 mc=hinst==1 ? float4(actorColour(hp,hitBary),0) : matColor[(uint)(triMat[hp]+0.5)];
    float3 hface=triNormal(hp,hinst,r);
    float3 hn=shadingNormal(hp,hinst,hitBary,hface), hpos=origin+r*th;
    float3 albedo=mc.rgb;
    // the ray is as wide as the 2 x 2 pixels it stands for, grown over both legs of its path
    if(hinst==0) texturedHit(hp,hitBary,r,(length(p-camEye.xyz)+th)*2.8*camLeft.w/(float)H,albedo,hn);
    if(mc.a>0) {
        LightList list=lightsAt(hpos);
        float3 materialGlow=albedo*(list.count>0 ? abs(emitters[0].radiance.w) : 0);
        float3 liveGlow=0;
        float weightSum=0, strongest=0;
        [loop] for(uint i=0;i<list.count;i++) {
            Emitter e=lightAt(list,i);
            if(e.normalArea.w<0) continue;
            float3 segment=e.second.xyz-e.posRadius.xyz;
            float t=saturate(dot(hpos-e.posRadius.xyz,segment)/max(dot(segment,segment),1e-4));
            float3 offset=hpos-(e.posRadius.xyz+t*segment);
            float reach=clamp(e.posRadius.w*0.65,6,28);
            float weight=1-smoothstep(reach*0.25,reach,length(offset));
            if(dot(e.normalArea.xyz,e.normalArea.xyz)>0.5) {
                weight*=smoothstep(0.65,0.93,abs(dot(e.normalArea.xyz,hface)));
                weight*=1-smoothstep(2,6,abs(dot(offset,e.normalArea.xyz)));
            }
            liveGlow+=e.radiance.rgb*weight;
            weightSum+=weight;
            strongest=max(strongest,weight);
        }
        float3 colouredGlow=liveGlow/max(weightSum,1e-5)*min(albedo/max(mc.rgb,0.02),4);
        return float4(lerp(materialGlow,colouredGlow,strongest),-th);
    }
    float3 sdir=normalize(sun.xyz); float hndl=surfaceCosine(hn,hface,sdir), hvis=0;
    shadowFace=hface;
    if(hndl>0 && sun.w>0) hvis=traceAny(shadowStart(hpos,hn),sdir,30000)?0:cloudShadow(hpos,sdir);
    // Lamp light at the hit: within the probe grid the probes already know it (visible hits are replaced by the sharp screen
    // picture anyway); tracing every lamp again here was a third of the whole frame.
    float3 away=abs(hpos-camEye.xyz), reachGrid=float3(PX,PY,PZ)*0.5*PROBE_SPACING-PROBE_SPACING;
    float3 lamps=all(away<reachGrid) ? probeGlow(hpos+hface) : emitterLight(hpos,hn);
    float3 light=sunColor.rgb*sun.w*3.0*hndl*hvis+lamps+probeIrradiance(hpos,hn,hface,false,-r*min(PROBE_VIEW_BIAS,0.5*th))*misc.z+fxOnHit(hpos,hn)+sceneSurfaceLight(hpos,hn);
    float3 seen=albedo*light;
    if(fogA.x>0) {   // the air along the reflected ray, in three pieces from its far end
        float reach=min(th,fogA.w), pass=exp(-fogDensityAt(origin+r*(reach*0.5),reach/3)*reach/3);
        [loop] for(int k=2;k>=0;k--) {
            float3 q=origin+r*(reach*(k+0.5)/3);
            float3 air=fogLight(q,true)+sceneVolumeLight(q,r)*fogLightShare();
            seen=seen*pass+air*fogTint()*fogA.y*(1-pass);
        }
    }
    return float4(seen,th);
}
float4 mirrorRadiance(float3 p,float3 n,float3 face,float3 view,bool glass=false) {
    float3 r=reflect(view,n), origin=p+face*1.5;
    if(glass) {
        // Keep the reflected ray above the surface without snapping back to its flat face at grazing angles.
        r=normalize(r+face*max(0.002-dot(r,face),0));
    } else if(dot(r,face)<0.05) {
        r=reflect(view,face);
    }
    float4 seen=mirrorSurface(p,origin,r);
    seen.rgb+=fxBalls(origin,r,abs(seen.a));
    return seen;
}
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID, uint3 local : SV_GroupThreadID) {
    float2 uv=(id.xy+0.5)/float2(W,H);
    float3 ray=camFwd.xyz-camLeft.xyz*((uv.x*2-1)*camFwd.w)+camUp.xyz*((1-uv.y*2)*camLeft.w); // forward component 1: t = forward distance
    float t=0; uint prim=0, pinst=0;
    bool hit=id.x<W && id.y<H && traceClosest(camEye.xyz,ray,40000,t,prim,pinst);
    float3 n=float3(0,0,1), face=float3(0,0,1), p=0;
    if(hit) { face=triNormal(prim,pinst,ray); n=shadingNormal(prim,pinst,hitBary,face); p=camEye.xyz+ray*t; }
    // Where the probes are looked up, pushed off the surface (see probeIrradiance). A map surface: back along the ray that saw it. A player (v714): along its own
    // normal instead, so the bounce light on them does not depend on where this trace's camera happened to be: with the push towards the camera it differed from
    // one trace to the next whenever the camera moved (a soldier was dim while it moved and lit up some frames after it stopped).
    float3 probeBias=float3(0,0,0);
    if(hit) probeBias=pinst==1 ? n*(0.5*PROBE_VIEW_BIAS) : normalize(camEye.xyz-p)*min(PROBE_VIEW_BIAS,0.5*length(camEye.xyz-p));
    if(((local.x|local.y)&1)==0) {
        uint slot=local.y/2*4+local.x/2;
        shadowFace=face;
        float3 direct=hit ? emitterLight(p,n) : 0, bounced=hit ? probeIrradiance(p,n,face,false,probeBias)*misc.z : 0;
        if(hit && any(bounced>0)) bounced*=indirectVisibility(p,n,face)*smokeAmbient(p,n);
        if(hit) direct+=sceneSurfaceLight(p,n);
        sharedLight[slot]=hit ? float4(direct+bounced,t) : float4(0,0,0,0);
        sharedIndirect[slot]=hit ? float4(bounced,-20000-t) : 0;
        sharedToward[slot]=hit ? float4(emitterToward+probeToward*misc.z,emitterAmount+probeAmount*misc.z) : float4(0,0,0,0);   // before the mirror rays reuse these
        sharedNormal[slot]=n;
        sharedGlass[slot]=0;
        uint fxBits=(hit && fxCount()>0) ? fxShadows(p,n,((id.x>>1)&1)|(((id.y>>1)&1)<<1)) : 0xffffu;
        sharedFx[slot]=float4(fxBits&255,fxBits>>8,hit ? 1 : 0,t);
        uint glassAt=asuint(envB.z); float gt; uint gp;
        if(misc.w>0.5 && glassAt!=0 && id.x<W && id.y<H && traceGlass(camEye.xyz,ray,hit ? t*1.002+1.5 : 40000,gt,gp)) {
            float3 glassFace;
            float3 gn=glassReflectionNormal(gp,ray,glassFace);
            float4 seen=mirrorRadiance(camEye.xyz+ray*gt,gn,glassFace,normalize(ray),true);
            sharedGlass[slot]=float4(seen.rgb,seen.a<0 ? -gt : gt);
        }
        mirrorHitActor=0;   // (the glass ray above does not count)
        sharedMirror[slot]=(hit && misc.w>0.5) ? mirrorRadiance(p,n,face,normalize(ray)) : float4(0,0,0,0);   // misc.w: reflections wanted
        sharedMirrorActor[slot]=mirrorHitActor;
    }
    GroupMemoryBarrierWithGroupSync();
    if(id.x>=W||id.y>=H) return;
    // the output texture is three screen heights: light, mirror radiance, and the direction the light mostly comes from
    uint2 mirrorAt=uint2(id.x,id.y+H);
    // glass and water: the shared point of this pixel's 2 x 2 block
    // the odd pixels of the mirror and glass bands belong to the fog columns and the particle light (fogIntegrate); both images
    // are read from the even ones. In the glass band the pixel right of each even one holds that point's effect-light shadows.
    bool fogPixel=(id.x&1)!=0 && (id.y&1)!=0;
    // Even X / odd Y in the mirror band stores the diffuse bounce separately for screen-space contact occlusion.
    bool indirectPixel=(id.x&1)==0 && (id.y&1)!=0;
    if(indirectPixel) outTex[mirrorAt]=sharedIndirect[local.y/2*4+local.x/2];
    if(!fogPixel) outTex[uint2(id.x,id.y+3*H)]=((id.x&1)!=0 && (id.y&1)==0) ? sharedFx[local.y/2*4+local.x/2] : sharedGlass[local.y/2*4+local.x/2];
    if(!hit) { outTex[id.xy]=float4(0,0,0,0); if(!fogPixel && !indirectPixel) outTex[mirrorAt]=float4(0,0,0,0); outTex[uint2(id.x,id.y+2*H)]=float4(0,0,0,0); return; }
    float3 emit=0; float weight=0; float4 toward=0;
    float4 mirror=0; float mirrorWeight=0, glowWeight=0, actorSeen=sharedMirrorActor[local.y/2*4+local.x/2];
    float2 g=local.xy/2.0;
    [unroll] for(uint dy=0;dy<2;dy++) {
        [unroll] for(uint dx=0;dx<2;dx++) {
            uint2 c=min(uint2(g)+uint2(dx,dy),uint2(3,3));
            uint slot=c.y*4+c.x;
            float4 s=sharedLight[slot];
            float2 f=saturate(1-abs(g-float2(uint2(g)+uint2(dx,dy))));
            float w=(f.x*f.y+0.001)*((s.a>0 && abs(s.a-t)<max(3,t*0.02) && dot(sharedNormal[slot],n)>0.85)?1:0);
            emit+=s.rgb*w; weight+=w; toward+=sharedToward[slot]*w;
            float flat=pow(saturate(dot(sharedNormal[slot],n)),64);
            mirror+=float4(sharedMirror[slot].rgb,abs(sharedMirror[slot].a))*(w*flat); mirrorWeight+=w*flat;
            glowWeight+=sharedMirror[slot].a<0 ? w*flat : 0;
            if(w*flat>1e-4) actorSeen=max(actorSeen,sharedMirrorActor[slot]);
        }
    }
    if(weight>1e-4) { emit/=weight; toward/=weight; }
    else {   // an edge none of the shared points lies on
        shadowFace=face;
        emit=emitterLight(p,n)+sceneSurfaceLight(p,n);
        float3 creaseBounce=probeIrradiance(p,n,face,false,probeBias)*misc.z;
        if(any(creaseBounce>0)) creaseBounce*=indirectVisibility(p,n,face)*smokeAmbient(p,n);   // as the shared points get: crease pixels land here
        emit+=creaseBounce;
        toward=float4(emitterToward+probeToward*misc.z,emitterAmount+probeAmount*misc.z);
    }
    // curved or edge pixels take the shared mirror point of their own 2 x 2 block rather than paying for another trace
    if(mirrorWeight>1e-4) { mirror/=mirrorWeight; if(glowWeight>mirrorWeight*0.5) mirror.a=-mirror.a; }
    else mirror=sharedMirror[local.y/2*4+local.x/2];
    if(!fogPixel && !indirectPixel) outTex[mirrorAt]=float4(min(mirror.rgb,60000.0),mirror.a);
    float3 sdir=normalize(sun.xyz);
    uint s=hash(id.x*1973u+id.y*9277u+frame*26699u+1u);
    float3 up0=abs(sdir.z)<0.99?float3(0,0,1):float3(1,0,0);
    float3 stx=normalize(cross(up0,sdir)), sty=cross(sdir,stx);
    float sunRadius=tan(radians(sunColor.w));
    float ndl=surfaceCosine(n,face,sdir), sunVis=0;
    uint sunN=(uint)max(misc.y,1);
    if(ndl>0 && sun.w>0) {
        [loop] for(uint k=0;k<sunN;k++) {
            float r1=rnd(s), r2=rnd(s), rr=sqrt(r1)*sunRadius, ang=6.2831853*r2;
            float3 dir=normalize(sdir+stx*(rr*cos(ang))+sty*(rr*sin(ang)));
            shadowFace=face; sunVis+=traceAny(shadowStart(p,n),dir,30000)?0:1;
        }
        sunVis/=sunN;
        if(sunVis>0) sunVis*=cloudShadow(p,sdir);   // the cloud layer between the map and the sun
        if(sunVis>0) sunVis*=smokeTransmittance(shadowStart(p,n),sdir,1500,12);   // smoke between the surface and the sun
    }
    float3 sunIn=sunColor.rgb*sun.w*3.0*ndl*sunVis;
    toward+=float4(sdir*lightness(sunIn),lightness(sunIn));
    float3 oneSided=toward.xyz/max(toward.w,1e-5); float share=length(oneSided); if(share>1) oneSided/=share;
    // Players, at every pixel: what the light shared by 2 x 2 pixels cannot show — creases, and the shadows an arm, a hood or
    // a weapon throws on the body. Fixed rays (no noise): four short ones round the normal, three towards the main light.
    float contact=1;
    if(pinst==1) {
        shadowFace=face; float3 origin=shadowStart(p,n);
        float3 tx=normalize(cross(abs(n.z)<0.99?float3(0,0,1):float3(1,0,0),n)), ty=cross(n,tx);
        const float3 taps[4]={float3(0.8,0,0.6),float3(-0.4,0.693,0.6),float3(-0.4,-0.693,0.6),float3(0,0,1)};
        float open=0;
        [loop] for(uint k=0;k<4;k++) {
            float th; uint hp, hi;
            open+=traceClosest(origin,tx*taps[k].x+ty*taps[k].y+n*taps[k].z,8,th,hp,hi) ? saturate(th/8) : 1;
        }
        contact=lerp(0.4,1,open/4);
        float strength=saturate(length(oneSided));
        if(strength>0.05) {
            float3 L=normalize(oneSided);
            if(dot(n,L)>0.08) {
                float3 sx=normalize(cross(abs(L.z)<0.9?float3(0,0,1):float3(1,0,0),L)), sy=cross(L,sx);
                float lit=0;
                [loop] for(uint k=0;k<3;k++) {
                    float turn=k*2.0943951;
                    lit+=traceAny(origin,normalize(L+(sx*cos(turn)+sy*sin(turn))*0.05),60) ? 0 : 1;
                }
                contact*=lerp(1,lit/3,saturate(strength*1.3)*0.7);
            }
        }
    }
    // above 1.5: a player, 2 + its contact light x 0.9; else 1, + 0.25 when it mirrors a player
    outTex[uint2(id.x,id.y+2*H)]=float4(oneSided,pinst==1 ? 2+saturate(contact)*0.9 : 1+(actorSeen>0.5 ? 0.25 : 0));
    float3 lightIn=sunIn+emit;   // emit: glowing surfaces directly, bounce and sky light from the probes
    outTex[id.xy]=float4(min(lightIn,60000.0),t);
}
