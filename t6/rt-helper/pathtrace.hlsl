// Path-traced picture: the ray tracer draws the whole image itself; the game only shows it. Entry points, run in this order:
//   ptTrace    primary ray, textured materials, direct light from every glowing triangle (resampled, reservoirs reused over
//              time), sun or moon, one bounce (diffuse or glossy), mirror images in glass and water
//   ptTemporal blends with earlier frames, reprojected with the previous camera
//   ptFilter0..4  edge-aware smoothing (steps 1, 2, 4, 8, 16 pixels; compiled with -D STEP / -D FROM / -D TO)
//   ptExpose   auto exposure
//   ptFinal    colour x light, exposure, AgX tone curve, into the first band of the shared texture
// Follows Bitterli et al. 2020 (reservoir resampling), Heitz 2018 (visible-normal GGX sampling), Schied et al. 2017 (the
// filter's shape) and Sobotka's AgX curve (polynomial fit by B. Wrensch).
#include "helper.hlsl"

RWTexture2DArray<float4> ptGeo : register(u2);     // slices 0, 1 (this and the previous frame): normal, forward distance (negative: a player)
RWTexture2DArray<float4> ptImg : register(u3);     // see the slice numbers below
RWStructuredBuffer<float4> ptRes : register(u4);   // two reservoirs per pixel: light triangle + 1, its point, weight, samples seen
RWStructuredBuffer<float> ptState : register(u5);  // [0] exposure
Texture2DArray<float4> specMaps : register(t9);    // reflectance at normal incidence (linear), gloss in alpha
StructuredBuffer<float4> matRules : register(t10); // per material: reflectance floor, cap, roughness bias, wetness (the G-buffer's name rules)
struct Light { uint tri; float keep; uint other; float chance; };
StructuredBuffer<Light> lights : register(t11);    // every glowing triangle, as an alias table weighted by its power
struct Cell { uint offset, count; float total, cutoff; };
StructuredBuffer<Cell> lightCells : register(t12);   // a grid over the map: the lights that matter most in each cell
StructuredBuffer<float4> cellEntries : register(t13);   // per cell an alias table: light index, keep, other entry

#define S_ALBEDO 0
#define S_F0 1          // rgb F0, a roughness
#define S_EMIT 2        // light that needs no smoothing: glowing surfaces, sky, mirror images in glass
#define S_DIFF 3        // noisy diffuse light (irradiance / pi)
#define S_SPEC 4        // noisy glossy light
#define S_DHIST 5       // 5, 6
#define S_SHIST 7       // 7, 8
#define S_DPING 9       // 9, 10
#define S_SPING 11      // 11, 12
#define S_MOMENT 13     // 13, 14: mean and mean square of the light brightness over time (diffuse, glossy)
#define PATH_CAM 769    // emitter-buffer entry with the previous frame's camera
#define PATH_INFO 770   // entry: light count, history reset, exposure bias (stops), glow strength

float4 pathInfo() { return emitters[PATH_INFO].posRadius; }
bool standingStill() { return emitters[PATH_INFO].normalArea.x>0.5; }   // same camera and the same players as last frame
float glowStrength() { return pathInfo().w; }

struct Surface { float3 p, ng, n, albedo, f0, emission; float rough; bool gameOwn; };   // gameOwn: shown with the game's pixel (car paint)

float2 hitUV(uint prim,float2 bary,out float2 d1,out float2 d2) {
    uint uvAt=asuint(envB.w);
    float2 ta=asfloat(positions.Load2(uvAt+prim*24));
    d1=asfloat(positions.Load2(uvAt+prim*24+8))-ta; d2=asfloat(positions.Load2(uvAt+prim*24+16))-ta;
    return ta+d1*bary.x+d2*bary.y;
}
// Everything the shading needs at a hit. footprint: the ray's width there in game units (picks the texture mip).
Surface surfaceAt(uint prim,uint inst,float2 bary,float3 origin,float3 dir,float t,float footprint) {
    Surface s;
    s.p=origin+dir*t; s.ng=triNormal(prim,inst,dir); s.n=shadingNormal(prim,inst,bary,s.ng);
    s.emission=0; s.gameOwn=false;
    if(inst==1) { s.albedo=0.16; s.f0=0.04; s.rough=0.6; return s; }   // players: no textures yet
    uint mat=(uint)(triMat[prim]+0.5); float slice=floor(triMat[prim]+0.5);
    float4 mc=matColor[mat], rule=matRules[mat];
    s.gameOwn=rule.x<0; if(s.gameOwn) rule.x=0.16;
    float3 base=mc.rgb; float4 spec=float4(0.04,0.04,0.04,0.35);
    if(asuint(envB.w)!=0) {
        float2 d1,d2, uv=hitUV(prim,bary,d1,d2);
        float3 a=asfloat(positions.Load3(prim*36)), e1=asfloat(positions.Load3(prim*36+12))-a, e2=asfloat(positions.Load3(prim*36+24))-a;
        float3 facet=cross(e1,e2); float area=max(length(facet),1e-6), det=d1.x*d2.y-d1.y*d2.x;
        float lod=0.5*log2(max(abs(det)/area,1e-14))+log2(max(footprint/max(abs(dot(dir,facet/area)),0.25),1e-4));
        base=albedoMaps.SampleLevel(surfaceSamp,float3(uv,slice),lod+9).rgb;
        spec=specMaps.SampleLevel(surfaceSamp,float3(uv,slice),lod+8);
        float3 bend=normalMaps.SampleLevel(surfaceSamp,float3(uv,slice),lod+8).xyz;
        if(bend.z>0.5 && abs(det)>1e-10) {
            float2 xy=bend.xy*2-1;
            float3 T=(e1*d2.y-e2*d1.y)/det, B=(e2*d1.x-e1*d2.x)/det;
            T-=s.n*dot(s.n,T); B-=s.n*dot(s.n,B);
            float scale=max(dot(T,T),dot(B,B));
            if(scale>1e-20) s.n=normalize((T*xy.x+B*xy.y)*rsqrt(scale)+s.n*sqrt(saturate(1-dot(xy,xy))));
        }
    }
    // reflectivity and roughness exactly as the G-buffer derives them from the specular map and the material's name
    float refl=clamp(saturate(dot(spec.rgb,float3(0.299,0.587,0.114))*4),rule.x,rule.y);
    if(rule.x<0.99) refl=min(refl,0.98);
    s.rough=rule.z<-1 ? clamp(min(1-spec.a,-rule.z-1),0.03,1.0) : clamp(1-spec.a+rule.z,0.03,1.0);
    if(rule.w<0) s.rough=max(s.rough,-rule.w);
    bool metal=rule.x>=0.99;
    s.albedo=metal ? 0 : base;
    s.f0=metal ? max(base,0.5) : refl*0.25;
    if(mc.a>0) { s.emission=base*mc.a*glowStrength(); s.albedo=0; s.f0=0; s.gameOwn=true; }   // screens and lamps animate only in the game's picture
    return s;
}

void basis(float3 n,out float3 x,out float3 y) { x=normalize(cross(abs(n.z)<0.99?float3(0,0,1):float3(1,0,0),n)); y=cross(n,x); }
float3 cosineDirection(float3 n,float r1,float r2) {
    float3 x,y; basis(n,x,y); float r=sqrt(r1), a=6.2831853*r2;
    return normalize(x*(r*cos(a))+y*(r*sin(a))+n*sqrt(max(1-r1,0)));
}
float3 fresnelAt(float3 f0,float c) { return f0+max(1-f0,0)*pow(1-saturate(c),5)*saturate(dot(f0,16.67)); }   // nothing reflects where f0 is 0
float smithG1(float c,float a2) { return 2*c/(c+sqrt(a2+(1-a2)*c*c)); }
// GGX reflectance x cos(light), for a light direction l
float3 glossyTimesCos(Surface s,float3 v,float3 l) {
    float nl=dot(s.n,l), nv=max(dot(s.n,v),0.03);
    if(nl<=0) return 0;
    float3 h=normalize(v+l); float nh=saturate(dot(s.n,h)), a=max(s.rough*s.rough,0.002), a2=a*a, d=nh*nh*(a2-1)+1;
    float D=a2/(3.14159265*d*d), G=smithG1(nl,a2)*smithG1(nv,a2);
    return fresnelAt(s.f0,dot(v,h))*(D*G/(4*nv));
}
// A direction drawn from the visible GGX normals; weight = what arrives along it x weight = reflected radiance
bool glossyDirection(Surface s,float3 v,float r1,float r2,out float3 l,out float3 weight) {
    float3 x,y; basis(s.n,x,y); float a=max(s.rough*s.rough,0.002);
    float3 ve=float3(dot(v,x),dot(v,y),max(dot(v,s.n),0.03));
    float3 vh=normalize(float3(a*ve.x,a*ve.y,ve.z));
    float len=vh.x*vh.x+vh.y*vh.y;
    float3 t1=len>1e-7 ? float3(-vh.y,vh.x,0)*rsqrt(len) : float3(1,0,0), t2=cross(vh,t1);
    float r=sqrt(r1), phi=6.2831853*r2, p1=r*cos(phi), p2=r*sin(phi), k=0.5*(1+vh.z);
    p2=(1-k)*sqrt(max(1-p1*p1,0))+k*p2;
    float3 nh=p1*t1+p2*t2+sqrt(max(1-p1*p1-p2*p2,0))*vh;
    float3 h=normalize(float3(a*nh.x,a*nh.y,max(nh.z,1e-5)));
    float3 hw=x*h.x+y*h.y+s.n*h.z;
    l=reflect(-v,hw); weight=0;
    float nl=dot(s.n,l);
    if(nl<=0 || dot(s.ng,l)<=0) return false;
    weight=fresnelAt(s.f0,dot(v,hw))*smithG1(nl,a*a);
    return true;
}

// ---- Lights: every glowing triangle -------------------------------------------------------------------------------------
struct LightPoint { float3 p, n, Le, middle; float2 at; float pdf, chance, area; };   // pdf per unit area
LightPoint lightPoint(uint index,float2 b) {
    Light e=lights[index]; LightPoint q; q.at=b;
    float3 a=asfloat(positions.Load3(e.tri*36)), e1=asfloat(positions.Load3(e.tri*36+12))-a, e2=asfloat(positions.Load3(e.tri*36+24))-a;
    q.p=a+e1*b.x+e2*b.y; float3 c=cross(e1,e2); float twice=max(length(c),1e-4); q.n=c/twice;
    uint mat=(uint)(triMat[e.tri]+0.5); float4 mc=matColor[mat]; float3 base=mc.rgb;
    if(asuint(envB.w)!=0) { float2 d1,d2, uv=hitUV(e.tri,b,d1,d2); base=albedoMaps.SampleLevel(surfaceSamp,float3(uv,floor(triMat[e.tri]+0.5)),4).rgb; }
    q.Le=base*mc.a*glowStrength(); q.middle=a+(e1+e2)/3.0; q.chance=e.chance; q.area=0.5*twice; q.pdf=e.chance/q.area;
    return q;
}
uint pickLight(inout uint seed,uint count) {
    uint i=min((uint)(rnd(seed)*count),count-1);
    return rnd(seed)<lights[i].keep ? i : lights[i].other;
}
float2 trianglePoint(inout uint seed) { float r=sqrt(rnd(seed)), q=rnd(seed); return float2(r*(1-q),r*q); }
// Which lights to try at a point: most from the list of its grid cell (near and bright ones), a few from the whole map so
// that none is ever left out. A random neighbour cell is taken near cell borders, which hides them.
struct Source { Cell cell; float3 middle; float reach2; float locals, globals; };
Source lightsNear(float3 p,inout uint seed,float locals,float globals) {
    float4 grid=emitters[PATH_INFO].radiance; float3 dims=emitters[PATH_INFO].second.xyz;
    float3 jittered=p+(float3(rnd(seed),rnd(seed),rnd(seed))-0.5)*grid.w*0.7;
    float3 at=clamp(floor((jittered-grid.xyz)/grid.w),0,dims-1);
    Source s; s.cell=lightCells[(uint)(at.x+dims.x*(at.y+dims.y*at.z)+0.5)];
    s.middle=grid.xyz+(at+0.5)*grid.w; s.reach2=grid.w*grid.w*0.5625;
    s.locals=locals; s.globals=globals;
    if(s.cell.count==0) { s.globals+=locals; s.locals=0; }
    return s;
}
// One candidate; its pdf is that of the whole mix, whichever list it came from.
LightPoint drawLight(Source from,bool local,inout uint seed,uint count,out uint index) {
    if(local) {
        uint i=min((uint)(rnd(seed)*from.cell.count),from.cell.count-1);
        float4 e=cellEntries[from.cell.offset+i];
        if(rnd(seed)>=e.y) e=cellEntries[from.cell.offset+asuint(e.z)];
        index=asuint(e.x);
    } else index=pickLight(seed,count);
    LightPoint q=lightPoint(index,trianglePoint(seed));
    float3 away=q.middle-from.middle;
    float weight=q.chance/max(dot(away,away),from.reach2);
    float inCell=(from.cell.count>0 && weight>=from.cell.cutoff) ? weight/from.cell.total : 0;
    q.pdf=(from.locals*inCell+from.globals*q.chance)/(from.locals+from.globals)/q.area;
    return q;
}
// geometry term towards a light point; very close lamps are held at a minimum distance, or single samples blow up
float toward(Surface s,LightPoint q,out float3 l,out float dist) {
    float3 d=q.p-s.p; float d2=max(dot(d,d),1e-4); dist=sqrt(d2); l=d/dist;
    return saturate(dot(s.n,l))*abs(dot(q.n,l))/max(d2,144.0);
}
float reachValue(Surface s,float3 v,LightPoint q) {   // how much this light point would give, unshadowed
    float3 l; float dist; float g=toward(s,q,l,dist);
    if(g<=0 || dot(s.ng,l)<=0) return 0;
    float gloss=s.rough>0.3 ? lightness(fresnelAt(s.f0,dot(v,normalize(v+l))))*0.25 : 0;
    return lightness(q.Le)*g*(lightness(s.albedo)/3.14159265+gloss+0.001);
}
bool blocked(Surface s,float3 target) {
    float3 origin=s.p+s.ng*max(0.4,length(s.p-camEye.xyz)*0.0012), d=target-origin; float len=length(d);
    return len>2.5 && traceAny(origin,d/len,len-2.0);
}
float packPoint(float2 b) { uint2 q=(uint2)(saturate(b)*65535.0+0.5); return asfloat(q.x|(q.y<<16)); }
float2 unpackPoint(float v) { uint q=asuint(v); return float2(q&0xffff,q>>16)/65535.0; }

// Sun or moon with a soft edge: irradiance / pi in the same units as the sky.
float3 sunArrives(Surface s,inout uint seed,out float3 dir) {
    float3 sdir=normalize(sun.xyz), x,y; basis(sdir,x,y);
    float radius=tan(radians(max(sunColor.w,0.2))), r=sqrt(rnd(seed))*radius, a=6.2831853*rnd(seed);
    dir=normalize(sdir+x*(r*cos(a))+y*(r*sin(a)));
    float nl=saturate(dot(s.n,dir));
    if(sun.w<=0 || nl<=0 || dot(s.ng,dir)<=0 || traceAny(s.p+s.ng*max(0.5,length(s.p-camEye.xyz)*0.0015),dir,30000)) return 0;
    return sunColor.rgb*sun.w*3.0*nl;
}
// Direct light at a bounce hit: a few candidates, one shadow ray. Returns irradiance / pi.
float3 bounceDirect(Surface s,inout uint seed,uint count) {
    if(count==0) return 0;
    float total=0, chosenValue=0; LightPoint chosen=(LightPoint)0;
    Source from=lightsNear(s.p,seed,5,1);
    [loop] for(uint k=0;k<6;k++) {
        uint index; LightPoint q=drawLight(from,k<(uint)from.locals,seed,count,index);
        float3 l; float dist; float value=lightness(q.Le)*toward(s,q,l,dist);
        float w=value/max(q.pdf,1e-12);
        total+=w; if(w>0 && rnd(seed)*total<w) { chosen=q; chosenValue=value; }
    }
    if(chosenValue<=0 || blocked(s,chosen.p)) return 0;
    float3 l; float dist; float g=toward(s,chosen,l,dist);
    return chosen.Le*(g/3.14159265)*(total/(6*chosenValue));
}
// Light leaving the surface a bounce ray hits, towards where the ray came from (without its own glow).
float3 bounceRadiance(Surface s,float3 dir,inout uint seed,uint count) {
    float3 sdir; float3 arrive=bounceDirect(s,seed,count)+sunArrives(s,seed,sdir)+probeIrradiance(s.p,s.n,-dir)*misc.z;
    return (s.albedo+s.f0*0.5)*arrive;
}

void primaryRay(float2 pixel,out float3 ray) {
    float2 uv=pixel/float2(W,H);
    ray=camFwd.xyz-camLeft.xyz*((uv.x*2-1)*camFwd.w)+camUp.xyz*((1-uv.y*2)*camLeft.w);
}
// Where a world point was on screen last frame; false when it was off screen.
bool previousPixel(float3 p,out float2 pixel,out float depth) {
    Emitter c=emitters[PATH_CAM];   // eye, w | forward, tanX | left, tanY | up
    float3 v=p-c.posRadius.xyz; depth=dot(v,c.normalArea.xyz); pixel=0;
    if(depth<=1) return false;
    float2 uv=float2(0.5-0.5*dot(v,c.radiance.xyz)/(depth*c.normalArea.w),0.5-0.5*dot(v,c.second.xyz)/(depth*c.radiance.w));
    pixel=uv*float2(W,H)-0.5;
    return all(uv>0) && all(uv<1);
}
bool sameSurface(float4 old,float3 n,float depth) {
    float z=abs(old.w);
    return z>0 && abs(z-depth)<0.02*depth+1.5 && dot(old.xyz,n)>0.85;
}

[numthreads(8,8,1)]
void ptTrace(uint3 id : SV_DispatchThreadID) {
    if(id.x>=W || id.y>=H) return;
    uint now=frame&1;
    uint seed=hash(id.x*1973u+id.y*9277u+frame*26699u+7u);
    uint count=(uint)pathInfo().x;
    // the same sub-pixel offset for the whole frame (R2 sequence): over frames the edges smooth out
    float2 jitter=frac(float2(0.7548776662,0.5698402910)*(float)(frame&63)+0.5)-0.5;
    float3 ray; primaryRay(id.xy+0.5+jitter*0.8,ray);
    float t; uint prim,inst;
    bool hit=traceClosest(camEye.xyz,ray,40000,t,prim,inst);
    float2 bary=hitBary;
    float3 dir=normalize(ray), emit=0, diffuse=0, glossy=0; float glossyReach=0;
    Surface s=(Surface)0;
    float4 reservoir=0;
    if(hit) {
        float footprint=t*length(ray)*2*camLeft.w/(float)H;
        s=surfaceAt(prim,inst,bary,camEye.xyz,ray,t,footprint);
        float3 v=-dir;
        emit=s.emission;
        bool lit=any(s.albedo>0) || any(s.f0>0);
        if(lit && count>0) {   // ---- direct light: candidates, then last frame's choice, then one shadow ray
            float sum=0, seen=0, chosenValue=0; uint chosen=0; float2 chosenAt=0;
            Source from=lightsNear(s.p,seed,13,3);
            [loop] for(uint k=0;k<16;k++) {
                uint i; LightPoint q=drawLight(from,k<(uint)from.locals,seed,count,i); float value=reachValue(s,v,q);
                float w=value/max(q.pdf,1e-12);
                sum+=w; seen+=1; if(w>0 && rnd(seed)*sum<w) { chosen=i; chosenAt=q.at; chosenValue=value; }
            }
            float2 was; float wasDepth;
            if(pathInfo().y<0.5 && previousPixel(s.p,was,wasDepth)) {
                int2 q=clamp((int2)(was+float2(rnd(seed),rnd(seed))),int2(0,0),int2(W-1,H-1));
                float4 old=ptRes[(uint)(q.x+q.y*W)+(1-now)*W*H];
                if(sameSurface(ptGeo[uint3(q,1-now)],s.n,wasDepth) && asuint(old.x)>0 && old.w>0) {
                    uint i=asuint(old.x)-1; float2 b=unpackPoint(old.y);
                    if(i<count) {
                        LightPoint p2=lightPoint(i,b); float value=reachValue(s,v,p2);
                        float older=min(old.w,standingStill() ? 48.0 : 320.0), w=value*old.z*older;   // at rest, fresh choices average out the blotches
                        sum+=w; seen+=older; if(w>0 && rnd(seed)*sum<w) { chosen=i; chosenAt=b; chosenValue=value; }
                    }
                }
            }
            if(chosenValue>0) {
                float weight=sum/(seen*chosenValue);
                LightPoint q=lightPoint(chosen,chosenAt);
                if(blocked(s,q.p)) weight=0;
                else {
                    float3 l; float dist; float g=toward(s,q,l,dist);
                    diffuse+=q.Le*(g/3.14159265)*weight;
                    if(s.rough>0.3) glossy+=q.Le*glossyTimesCos(s,v,l)*(g/max(saturate(dot(s.n,l)),0.05))*weight;
                }
                reservoir=float4(asfloat(chosen+1),packPoint(chosenAt),weight,min(seen,320.0));
            }
        }
        if(lit) {
            float3 sdir; float3 sunIn=sunArrives(s,seed,sdir);
            diffuse+=sunIn;
            if(any(sunIn>0)) glossy+=sunIn*3.14159265*glossyTimesCos(s,v,sdir)/max(saturate(dot(s.n,sdir)),0.05);
            // ---- one bounce: the glossy lobe (mirror images, rough reflections)
            float3 l,w;
            if(any(s.f0>0.005) && s.rough<0.75 && glossyDirection(s,v,rnd(seed),rnd(seed),l,w)) {
                float th; uint hp,hi; float3 from=s.p+s.ng*0.6;
                if(traceClosest(from,l,20000,th,hp,hi)) {
                    float2 hb=hitBary;
                    Surface m=surfaceAt(hp,hi,hb,from,l,th,footprint+th*(0.002+s.rough*s.rough*0.5));
                    float3 seenLight=bounceRadiance(m,l,seed,count);
                    if(s.rough<=0.3) seenLight+=m.emission;   // rougher surfaces already got the lamps from the light sampling
                    glossy+=min(seenLight,16.0)*w; glossyReach=th;
                } else { glossy+=skyRadiance(l)*w; glossyReach=20000; }
            }
            // ---- one bounce: diffuse (colour bleeding, sky light)
            if(any(s.albedo>0)) {
                float3 d=cosineDirection(s.n,rnd(seed),rnd(seed));
                if(dot(d,s.ng)<0.02) d=cosineDirection(s.ng,rnd(seed),rnd(seed));
                float th; uint hp,hi; float3 from=s.p+s.ng*0.6;
                if(traceClosest(from,d,20000,th,hp,hi)) {
                    float2 hb=hitBary;
                    Surface m=surfaceAt(hp,hi,hb,from,d,th,8+th*0.1);
                    diffuse+=min(bounceRadiance(m,d,seed,count),8.0);
                } else diffuse+=skyRadiance(d);
            }
        }
    } else emit=skyRadiance(dir);
    // glass and water in front: their mirror image goes on top
    uint glassAt=asuint(envB.z); float gt; uint gp;
    if(glassAt!=0 && traceGlass(camEye.xyz,ray,hit ? t*1.002+1.5 : 40000,gt,gp)) {
        float3 glassFace;
        float3 gn=glassReflectionNormal(gp,dir,glassFace);
        float share=0.05+0.95*pow(1-saturate(dot(gn,-dir)),5);
        float4 seen=mirrorRadiance(camEye.xyz+ray*gt,gn,glassFace,dir,true);
        emit+=min(seen.rgb,20.0)*share;
        s.albedo*=1-share;
    }
    ptGeo[uint3(id.xy,now)]=hit ? float4(s.n,inst==1 || s.gameOwn ? -t : t) : float4(0,0,0,0);
    ptImg[uint3(id.xy,S_ALBEDO)]=float4(s.albedo,1);
    ptImg[uint3(id.xy,S_F0)]=float4(s.f0,s.rough);
    ptImg[uint3(id.xy,S_EMIT)]=float4(min(emit,200.0),t);
    ptImg[uint3(id.xy,S_DIFF)]=float4(min(diffuse,30.0),1);
    ptImg[uint3(id.xy,S_SPEC)]=float4(min(glossy,60.0),glossyReach);
    ptRes[id.x+id.y*W+now*W*H]=reservoir;
}

// A pixel far brighter than everything around it is a lucky sample, not detail: it is held to a multiple of its neighbours.
float3 tamed(int2 at,uint slice,float3 value,float allowance) {
    float sum=0;
    [unroll] for(int y=-1;y<=1;y++) { [unroll] for(int x=-1;x<=1;x++) if(x!=0 || y!=0) sum+=lightness(ptImg[uint3(clamp(at+int2(x,y),int2(0,0),int2(W-1,H-1)),slice)].rgb); }
    float limit=sum/8*3+allowance, l=lightness(value);
    return l>limit ? value*(limit/l) : value;
}
[numthreads(8,8,1)]
void ptTemporal(uint3 id : SV_DispatchThreadID) {
    if(id.x>=W || id.y>=H) return;
    uint now=frame&1;
    float4 geo=ptGeo[uint3(id.xy,now)];
    float rough=ptImg[uint3(id.xy,S_F0)].a;
    bool still=standingStill();
    float3 diffuse=ptImg[uint3(id.xy,S_DIFF)].rgb, glossy=ptImg[uint3(id.xy,S_SPEC)].rgb;
    if(!still) {   // at rest every sample is kept, so the picture converges to the true value
        diffuse=tamed(id.xy,S_DIFF,diffuse,0.15);
        if(rough>0.3) glossy=tamed(id.xy,S_SPEC,glossy,0.2);
    }
    float ld=lightness(diffuse), ls=lightness(glossy);
    float4 moments=float4(ld,ld*ld,ls,ls*ls);
    float3 oldD=0, oldS=0; float4 oldM=0; float length_=0, total=0;
    if(geo.w!=0 && pathInfo().y<0.5) {
        float3 ray; primaryRay(id.xy+0.5,ray);
        float depth=abs(geo.w); float3 p=camEye.xyz+ray*depth;
        float2 was; float wasDepth;
        if(previousPixel(p,was,wasDepth)) {
            int2 base=(int2)floor(was); float2 f=was-floor(was);
            [unroll] for(uint k=0;k<4;k++) {
                int2 q=base+int2(k&1,k>>1);
                if(any(q<0) || q.x>=(int)W || q.y>=(int)H) continue;
                if(!sameSurface(ptGeo[uint3(q,1-now)],geo.xyz,wasDepth)) continue;
                float w=((k&1)?f.x:1-f.x)*((k>>1)?f.y:1-f.y)+1e-3;
                float4 d=ptImg[uint3(q,S_DHIST+(1-now))];
                oldD+=d.rgb*w; oldS+=ptImg[uint3(q,S_SHIST+(1-now))].rgb*w; oldM+=ptImg[uint3(q,S_MOMENT+(1-now))]*w; length_+=d.a*w; total+=w;
            }
        }
    }
    float frames=1;
    if(total>0.01) {
        // at rest every frame counts the same, so the picture goes on clearing up; in motion old frames fade out
        oldD/=total; oldS/=total; oldM/=total; frames=min(length_/total+1,still ? 600 : 64);
        // a player moves on its own: its history is kept short
        if(geo.w<0 && !still) frames=min(frames,4);
        float keep=max(1.0/frames,still ? 0.0 : 0.03);
        diffuse=lerp(oldD,diffuse,keep);
        // glossy reflections move with the view: mirror-like surfaces remember less
        float keepShort=max(1.0/frames,still ? 0.0 : lerp(0.35,0.05,saturate(rough*2.5)));
        glossy=lerp(oldS,glossy,keepShort);
        moments=lerp(oldM,moments,float4(keep,keep,keepShort,keepShort));
    }
    ptImg[uint3(id.xy,S_DHIST+now)]=float4(diffuse,frames);
    ptImg[uint3(id.xy,S_SHIST+now)]=float4(glossy,1);
    ptImg[uint3(id.xy,S_MOMENT+now)]=moments;
}

#ifndef STEP
#define STEP 1
#define FROM 0
#define TO 0
#endif
// How uncertain a pixel's light still is (variance of its brightness, diffuse and glossy). Young pixels have too little
// history to know, so their neighbours on the same surface stand in.
float2 youngVariance(int2 at,uint now,float4 geo,float frames) {
    float4 m=ptImg[uint3(at,S_MOMENT+now)];
    if(frames<4) {
        float4 sum=0; float total=0;
        [unroll] for(int y=-2;y<=2;y++) {
            [unroll] for(int x=-2;x<=2;x++) {
                int2 q=clamp(at+int2(x,y)*2,int2(0,0),int2(W-1,H-1));
                float4 g=ptGeo[uint3(q,now)];
                if(g.w==0 || dot(g.xyz,geo.xyz)<0.9) continue;
                sum+=ptImg[uint3(q,S_MOMENT+now)]; total+=1;
            }
        }
        if(total>0) m=sum/total;
        return max(float2(m.y-m.x*m.x,m.w-m.z*m.z),0)*(4/max(frames,1));
    }
    return max(float2(m.y-m.x*m.x,m.w-m.z*m.z),0);
}
// Edge-aware a-trous pass: neighbours count by how well they lie in the surface's plane, share its direction, and differ
// in brightness no more than the uncertainty allows. FROM: 0 = the temporal result, 1 = ping, 2 = pong. TO: 0 ping, 1 pong.
[numthreads(8,8,1)]
void ptFilter(uint3 id : SV_DispatchThreadID) {
    if(id.x>=W || id.y>=H) return;
    uint now=frame&1;
    uint dFrom=FROM==0 ? S_DHIST+now : S_DPING+FROM-1, sFrom=FROM==0 ? S_SHIST+now : S_SPING+FROM-1;
    float4 geo=ptGeo[uint3(id.xy,now)];
    float4 centreD=ptImg[uint3(id.xy,dFrom)], centreS=ptImg[uint3(id.xy,sFrom)];
    float3 diffuse=centreD.rgb, glossy=centreS.rgb;
    float frames=ptImg[uint3(id.xy,S_DHIST+now)].a;
    float2 variance=0;
    if(geo.w!=0) {
#if FROM == 0
        variance=youngVariance(id.xy,now,geo,frames);
#else
        // a noisy variance estimate would filter unevenly: it is smoothed over the direct neighbours first
        variance=float2(centreD.a,centreS.a)*0.5;
        {
            const int2 near4[4]={int2(-1,0),int2(1,0),int2(0,-1),int2(0,1)};
            [unroll] for(uint k=0;k<4;k++) {
                int2 q=clamp((int2)id.xy+near4[k],int2(0,0),int2(W-1,H-1));
                variance+=float2(ptImg[uint3(q,dFrom)].a,ptImg[uint3(q,sFrom)].a)*0.125;
            }
        }
#endif
        float rough=ptImg[uint3(id.xy,S_F0)].a;
        float depth=abs(geo.w), lum=lightness(diffuse), lumS=lightness(glossy);
        float3 ray; primaryRay(id.xy+0.5,ray); float3 p=ray*depth;
        float2 spread=4.0*sqrt(variance)+0.004;
        float3 sumD=diffuse, sumS=glossy; float wD=1, wS=1, vD=variance.x, vS=variance.y;
        float glossyReachable=saturate((rough-0.08)*5);   // a sharp mirror image must not be blurred
        [unroll] for(int y=-1;y<=1;y++) {
            [unroll] for(int x=-1;x<=1;x++) {
                if(x==0 && y==0) continue;
                int2 q=(int2)id.xy+int2(x,y)*STEP;
                if(any(q<0) || q.x>=(int)W || q.y>=(int)H) continue;
                float4 g=ptGeo[uint3(q,now)];
                if(g.w==0) continue;
                float3 qray; primaryRay(q+0.5,qray);
                float off=abs(dot(geo.xyz,qray*abs(g.w)-p));
                float edge=pow(saturate(dot(g.xyz,geo.xyz)),48)*exp(-off/(0.0025*depth+0.4));
                float kernel=(x!=0 && y!=0) ? 0.25 : 0.5;
                float4 d=ptImg[uint3(q,dFrom)], sp=ptImg[uint3(q,sFrom)];
#if FROM == 0
                float2 qv=variance;   // the temporal result holds no variance yet
#else
                float2 qv=float2(d.a,sp.a);
#endif
                float w=kernel*edge*exp(-abs(lightness(d.rgb)-lum)/spread.x);
                sumD+=d.rgb*w; wD+=w; vD+=qv.x*w*w;
                float ws=kernel*edge*glossyReachable*exp(-abs(lightness(sp.rgb)-lumS)/spread.y)*(abs(ptImg[uint3(q,S_F0)].a-rough)<0.12 ? 1 : 0);
                sumS+=sp.rgb*ws; wS+=ws; vS+=qv.y*ws*ws;
            }
        }
        diffuse=sumD/wD; glossy=sumS/wS; variance=float2(vD/(wD*wD),vS/(wS*wS));
    }
    ptImg[uint3(id.xy,S_DPING+TO)]=float4(diffuse,variance.x);
    ptImg[uint3(id.xy,S_SPING+TO)]=float4(glossy,variance.y);
#if FROM == 1 && TO == 1 && STEP == 2
    // the first pass's result becomes the diffuse history: next frame starts from a calmer picture (it was read above)
    if(!standingStill()) ptImg[uint3(id.xy,S_DHIST+now)]=float4(ptImg[uint3(id.xy,S_DPING)].rgb,frames);
#endif
}

float3 composed(int2 q) {
    return ptImg[uint3(q,S_ALBEDO)].rgb*ptImg[uint3(q,S_DPING)].rgb+ptImg[uint3(q,S_SPING)].rgb+ptImg[uint3(q,S_EMIT)].rgb;
}
// Exposure from the geometric mean brightness of a 64 x 36 grid, eased over frames.
[numthreads(1,1,1)]
void ptExpose(uint3 id : SV_DispatchThreadID) {
    float sum=0, weight=0;
    [loop] for(uint y=0;y<36;y++) {
        [loop] for(uint x=0;x<64;x++) {
            int2 q=int2((x+0.5)*W/64,(y+0.5)*H/36);
            float2 c=(float2(x,y)+0.5)/float2(64,36)-0.5;
            float w=exp(-dot(c,c)*3);   // the middle of the picture counts most
            float l=lightness(composed(q));
            sum+=log2(clamp(l,0.002,8.0))*w; weight+=w;
        }
    }
    float average=exp2(sum/max(weight,1e-4));
    // a night scene stays darker than middle grey: the target rises only part of the way with the scene's darkness
    float key=0.075*pow(saturate(average/0.18),0.4);
    float target=clamp(key/max(average,1e-4),0.15,6.0)*exp2(pathInfo().z);
    float old=ptState[0];
    ptState[0]=(pathInfo().y>0.5 || !(old>0)) ? target : lerp(old,target,0.06);
}

// Sobotka's AgX: scene-linear in, display values out.
float3 agx(float3 c) {
    const float3x3 into=float3x3(0.842479062253094,0.0784335999999992,0.0792237451477643, 0.0423282422610123,0.878468636469772,0.0791661274605434, 0.0423756549057051,0.0784336,0.879142973793104);
    const float3x3 back=float3x3(1.19687900512017,-0.0980208811401368,-0.0990297440797205, -0.0528968517574562,1.15190312990417,-0.0989611768448433, -0.0529716355144438,-0.0980434501171241,1.15107367264116);
    c=mul(into,max(c,0));
    c=(clamp(log2(max(c,1e-10)),-12.47393,4.026069)+12.47393)/(4.026069+12.47393);
    float3 c2=c*c, c4=c2*c2;
    c=15.5*c4*c2-40.14*c4*c+31.96*c4-6.868*c2*c+0.4298*c2+0.1191*c-0.00232;
    c=saturate(mul(back,c));
    float l=dot(c,float3(0.2126,0.7152,0.0722));
    return saturate(l+(c-l)*1.12);   // the plain curve is a little washed out
}

[numthreads(8,8,1)]
void ptFinal(uint3 id : SV_DispatchThreadID) {
    if(id.x>=W || id.y>=H) return;
    uint now=frame&1;
    float4 geo=ptGeo[uint3(id.xy,now)];
    float3 colour=agx(composed(id.xy)*ptState[0]);
    float noise=(fogHash(float3(id.xy,frame&63))-0.5)/255.0;
    outTex[id.xy]=float4(colour+noise,geo.w);   // a: forward distance, negative on players, 0 sky
}
