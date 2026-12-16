// Included at the end of RtScene.inl (inside D3D11.cpp's private namespace).
// ---------------------------------------------------------------------------------------------------------------------------
// G-buffer of the static map, drawn by us with the game's own colour textures.
//   RT0 = linear albedo (rgb), a = 1 where our geometry covers the pixel
//   RT1 = world normal (xyz, facing the camera), w = forward distance (same units as the game depth)
// Dynamic things (characters, guns, effects), sky and anything we did not capture stay the game's own pixels.
// ---------------------------------------------------------------------------------------------------------------------------
#include "RtWorldMaterials.inl"
constexpr char RT_GBUFFER_SHADER[] = R"HLSL(
cbuffer Lab : register(b0) {
    float4 eye; float4 forwardAxis; float4 leftAxis; float4 upAxis;
};
cbuffer Draw : register(b2) { float4 drawInfo; float4 drawInfo2; float4 drawInfo3; float4 pomRelief; float4 pomQuality; float4 mapLook; }; // x: 1 if the texture is not an sRGB view (decode here), y: 1 if a texture is bound; drawInfo2.x: debug UV transform bits
// drawInfo2.z: specular map (0 none, 1 sRGB view, 2 decode here), .w: normal map (0 none, 1 linear view, 2 sRGB view); drawInfo3.x: normal strength, .y: green sign
Texture2D<float4> specMap : register(t3);
Texture2D<float4> normalMap : register(t4);
Texture2D<float4> occlusionMap : register(t5);   // players and weapons only (pomQuality.y)
Texture2D<float4> colorMap : register(t0);
SamplerState wrapSampler : register(s2);
struct VIn { float3 p : POSITION; float2 uv : TEXCOORD0; float4 n : NORMAL; float blendWeight : TEXCOORD1; };   // n: the game's smooth vertex normal as n*0.5+0.5
struct VOut { float4 position : SV_POSITION; float2 uv : TEXCOORD0; float3 world : TEXCOORD1; float3 normal : TEXCOORD2; float blendWeight : TEXCOORD3; };
VOut gbVS(VIn i) {
    VOut o; float3 v=i.p-eye.xyz; float z=dot(v,forwardAxis.xyz);
    const float n=2.0, f=40000.0;
    // Decals (drawInfo.z < -0.5) are pulled towards the eye by a distance that grows gently with range (0.09 units at 100,
    // 0.45 at 1000). A fixed depth bias grew with the square of the distance and let far decals paint over things in front.
    float zc=z-(drawInfo.z<-0.5 ? 0.05+z*0.0004 : 0);
    o.position=float4(-dot(v,leftAxis.xyz)/forwardAxis.w, dot(v,upAxis.xyz)/leftAxis.w, zc*(f/(f-n))-f*n/(f-n), z);
    o.uv=i.uv; o.world=i.p; o.normal=i.n.xyz*(1023.0/511.5)-1.0; o.blendWeight=i.blendWeight; return o;
}
struct FOut { float4 position : SV_POSITION; };
FOut fsVS(uint id : SV_VertexID) { FOut o; float2 uv=float2((id<<1)&2,id&2); o.position=float4(uv*float2(2,-2)+float2(-1,1),0,1); return o; }
// Average colour of a material's colour map: the smallest mip, one texel written per material into the albedo table.
float4 avgPS(FOut i) : SV_Target {
    float3 c=float3(0.5,0.5,0.5);
    if(drawInfo.y>0.5) { c=drawInfo.z>0.5 ? colorMap.Sample(wrapSampler,i.position.xy/128.0).rgb : colorMap.SampleLevel(wrapSampler,float2(0.5,0.5),16).rgb; if(drawInfo.x>0.5) c=pow(max(c,0),2.2); }
    return float4(c,1);
}
// Specular average of a material (row 1 of the material table): rgb = reflectance at normal incidence (linear), a = gloss. A material with no specular map gets a plastic-like default.
float4 avgSpecPS(FOut i) : SV_Target {
    float4 c=float4(0.04,0.04,0.04,0.35);
    if(drawInfo.y>0.5) { c=colorMap.SampleLevel(wrapSampler,float2(0.5,0.5),16); if(drawInfo.x>0.5) c.rgb=pow(max(c.rgb,0),2.2); }
    return c;
}
Texture2D<float4> matTable : register(t1);   // row 0 average colour, row 1 specular average (F0, gloss), row 2 name rules (reflectance floor, cap, roughness bias, wetness)
struct POut { float4 albedo : SV_Target0; float4 normal : SV_Target1; float4 props : SV_Target2; float4 bump : SV_Target3; };
// What the normal map adds to the surface normal (world space). The tangent frame comes from the screen derivatives of
// position and texture coordinates (Schueler, normal mapping without precomputed tangents). The two stored components are
// found from the texture itself: x sits in alpha (DXT5 swizzle) when alpha averages 0.5, else in red; y is green.
float3 normalDetail(float2 uv, float2 duv1, float2 duv2, float3 dp1, float3 dp2, float3 N) {
    float4 mean=normalMap.SampleLevel(wrapSampler,float2(0.5,0.5),16), s=normalMap.SampleGrad(wrapSampler,uv,duv1,duv2);
    if(drawInfo2.w>1.5) { mean.rgb=pow(max(mean.rgb,0),1/2.2); s.rgb=pow(max(s.rgb,0),1/2.2); }
    bool inAlpha=pomQuality.w<0.5 && abs(mean.a-0.5)<0.25;
    if(pomQuality.w<0.5 && (abs(mean.g-0.5)>0.25 || (!inAlpha && abs(mean.r-0.5)>0.25))) return float3(0,0,0);   // not a normal map in a layout known here
    float2 xy=(float2(inAlpha?s.a:s.r,s.g)*2-1)*drawInfo3.x*float2(1,drawInfo3.y);
    float3 dp2perp=cross(dp2,N), dp1perp=cross(N,dp1);
    float3 T=dp2perp*duv1.x+dp1perp*duv2.x, B=dp2perp*duv1.y+dp1perp*duv2.y;
    float scale=max(dot(T,T),dot(B,B));
    if(scale<=1e-20) return float3(0,0,0);
    float hand=dot(N,cross(dp1,dp2))<0 ? -1 : 1;
    float3 mapped=normalize((T*xy.x+B*xy.y)*(hand*rsqrt(scale))+N*sqrt(saturate(1-dot(xy,xy))));
    return mapped-N;
}
float luma(float3 c) { return dot(c,float3(0.299,0.587,0.114)); }
// Materials without a normal map: the colour map's brightness stands in for height (dark joints and cracks lie lower), so
// reflections and light still break up at them. Surface gradient from screen derivatives (Mikkelsen, unparametrized surfaces).
float3 heightDetail(float2 uv, float2 duv1, float2 duv2, float3 dp1, float3 dp2, float3 N) {
    float h0=sqrt(saturate(luma(colorMap.SampleGrad(wrapSampler,uv,duv1,duv2).rgb)));
    float h1=sqrt(saturate(luma(colorMap.SampleGrad(wrapSampler,uv+duv1,duv1,duv2).rgb)));
    float h2=sqrt(saturate(luma(colorMap.SampleGrad(wrapSampler,uv+duv2,duv1,duv2).rgb)));
    float3 r1=cross(dp2,N), r2=cross(N,dp1); float det=dot(dp1,r1);
    if(abs(det)<=1e-12) return float3(0,0,0);
    float3 slope=sign(det)*((h1-h0)*r1+(h2-h0)*r2)*(0.8*drawInfo3.x);   // 0.8: height in game units between black and white
    float3 d=normalize(abs(det)*N-slope)-N; float far=length(d);
    return far>0.5 ? d*(0.5/far) : d;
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
// A blended world pane, drawn after the map into its own targets (depth tested, not written): what lies behind stays.
struct GOut { float4 surface : SV_Target0; float4 colour : SV_Target1; };
GOut glassPS(VOut i) {
    GOut o;
    float4 t=drawInfo.y>0.5 ? colorMap.Sample(wrapSampler,i.uv) : float4(0.5,0.5,0.5,0);
    if(drawInfo.x>0.5) t.rgb=pow(max(t.rgb,0),2.2);
    float3 nrm=normalize(cross(ddx(i.world),ddy(i.world)));
    if(dot(nrm,eye.xyz-i.world)<0) nrm=-nrm;
    nrm=smoothMeshNormal(i.normal,nrm);
    o.surface=float4(nrm*(1+mapLook.x),dot(i.world-eye.xyz,forwardAxis.xyz)); o.colour=t;
    return o;
}
// How far a joint lies below the face (0 face, 1 bottom): texels much darker than their surroundings.
float sunkAt(float2 uv, float lod, float mean) {
    float3 c=colorMap.SampleLevel(wrapSampler,uv,lod).rgb; if(drawInfo.x>0.5) c=pow(max(c,0),2.2);
    return smoothstep(0.2,0.6,(mean-luma(c))/max(mean,0.002));
}
// Parallax occlusion mapping: march the eye ray below the surface through that height field and return where it lands,
// so joints between planks, tiles and bricks have depth that moves with the camera. depth in game units; no tangents
// needed (the texture coordinate's gradient over the surface comes from screen derivatives).
float2 parallax(float2 uv, float2 g1, float2 g2, float3 dp1, float3 dp2, float3 N, float3 toEye, float depth) {
    float3 r1=cross(dp2,N), r2=cross(N,dp1); float det=dot(dp1,r1);
    if(abs(det)<=1e-10) return uv;
    float3 gradU=(r1*g1.x+r2*g2.x)/det, gradV=(r1*g1.y+r2*g2.y)/det;
    float3 ray=-normalize(toEye); float facing=max(-dot(ray,N),0.25);
    float3 travel=(ray-N*dot(ray,N))*(depth/facing);
    float2 span=float2(dot(travel,gradU),dot(travel,gradV));
    uint w,h; colorMap.GetDimensions(w,h);
    float2 size=float2(w,h), t1=g1*size, t2=g2*size;
    float lod=max(0.5*log2(max(min(dot(t1,t1),dot(t2,t2)),1e-8)),0);
    float3 around=colorMap.SampleLevel(wrapSampler,uv,lod+5).rgb; if(drawInfo.x>0.5) around=pow(max(around,0),2.2);
    float mean=luma(around);
    int steps=(int)lerp(14,6,saturate(facing)); float step=1.0/steps;
    float2 at=uv, before=uv; float layer=0, below=sunkAt(uv,lod,mean), gapBefore=0;
    [loop] for(int k=0;k<steps && layer<below;k++) {
        before=at; gapBefore=below-layer; at+=span*step; layer+=step; below=sunkAt(at,lod,mean);
    }
    float gapAfter=layer-below;
    return gapBefore+gapAfter>1e-5 ? lerp(before,at,saturate(gapBefore/(gapBefore+gapAfter))) : uv;
}
float2 bakedParallax(float2 uv, float2 g1, float2 g2, float3 dx, float3 dy, float3 nrm, float3 toEye, out float cavity) {
    float distance = length(toEye);
    float strength = saturate((pomRelief.y-distance)*pomRelief.z);
    cavity = 1;
    if (strength<=0 || distance<1e-4) return uv;
    float3 view = -toEye/distance;
    float facing = -dot(view,nrm);
    float3 acrossY = cross(dy,nrm), acrossX = cross(nrm,dx);
    float3 gradU = acrossY*g1.x+acrossX*g2.x, gradV = acrossY*g1.y+acrossX*g2.y;
    float scale = sqrt(length(gradU)*length(gradV));
    if (facing<=0 || scale<1e-12) return uv;
    float2 span = float2(dot(view,gradU),dot(view,gradV))*sign(dot(dx,acrossY))/scale;
    span *= pomRelief.x*strength/max(facing,pomRelief.w);
    float steps = lerp(pomQuality.x,pomQuality.y,facing);
    float stepDepth = 1/steps;
    uint w,h; normalMap.GetDimensions(w,h);
    float2 tx=g1*float2(w,h), ty=g2*float2(w,h);
    float lod=max(0.5*log2(max(1e-8,min(dot(tx,tx),dot(ty,ty)))),0);
    float2 at=uv, before=uv;
    float layer=0, below=1-normalMap.SampleLevel(wrapSampler,at,lod).b, gapBefore=0;
    [loop] for (int k=0; k<steps && layer<below; ++k) {
        before=at;
        gapBefore=below-layer;
        at+=span*stepDepth;
        layer+=stepDepth;
        below=1-normalMap.SampleLevel(wrapSampler,at,lod).b;
    }
    float2 hit=lerp(before,at,saturate(gapBefore/max(gapBefore+layer-below,1e-5)));
    cavity=max(0,lerp(1,normalMap.SampleLevel(wrapSampler,hit,lod).a,pomQuality.z*strength));
    return hit;
}
float3 ledPixels(float2 panelUv,float horizontalCells) {
    float2 uv=clamp(panelUv,0.5/float2(480,204),1-0.5/float2(480,204));
    float3 video=colorMap.Sample(wrapSampler,uv).rgb;
    float2 grid=panelUv*float2(horizontalCells,66);
    float2 footprint=fwidth(grid);
    float3 phase=frac(grid.x+float3(0,0.666667,0.333333));
    float3 stripe=smoothstep(0.04,0.17,phase)*(1-smoothstep(0.38,0.53,phase));
    float row=smoothstep(0.02,0.15,frac(grid.y))*(1-smoothstep(0.83,0.99,frac(grid.y)));
    float3 mask=(0.45+1.65*stripe)*(0.74+0.36*row);
    float detail=1-smoothstep(0.20,0.65,max(footprint.x*3,footprint.y));
    return video*lerp(1,mask,detail);
}

float4 ledOverlayPS(VOut i) : SV_Target {
    float2 uv=float2(dot(pomRelief,float4(i.world,1)),dot(pomQuality,float4(i.world,1)));
    return float4(ledPixels(uv,drawInfo.x),dot(i.world-eye.xyz,forwardAxis.xyz));
}

float filteredSpecularRoughness(float roughness,float3 surfaceNormal,float3 detail) {
    float3 shading=normalize(surfaceNormal+detail);
    float3 nx=ddx(shading), ny=ddy(shading);
    float variance=min(0.025,0.14*(dot(nx,nx)+dot(ny,ny)));
    float alpha=roughness*roughness;
    return sqrt(sqrt(saturate(alpha*alpha+variance)));
}
POut gbPS(VOut i) {
    POut o;
    float3 dx=ddx(i.world), dy=ddy(i.world);
    float3 nrm=normalize(cross(dx,dy));
    float3 toEye=eye.xyz-i.world;
    if(dot(nrm,toEye)<0) nrm=-nrm;
    float2 uvm=i.uv; { int um=(int)drawInfo2.x; if(um&1) uvm=uvm.yx; if(um&2) uvm.y=1-uvm.y; if(um&4) uvm.x=1-uvm.x; }
    [branch] if(drawInfo3.w<0) {
        bool curved=drawInfo3.w < -1.5 && drawInfo3.w > -2.5;
        float2 panelUv=curved ? i.uv : float2(dot(pomRelief,float4(i.world,1)),dot(pomQuality,float4(i.world,1)));
        o.albedo=float4(ledPixels(panelUv,curved ? pomRelief.x*66 : 156),drawInfo3.w < -2.5 ? 9 : 8);
        o.normal=float4(nrm,dot(i.world-eye.xyz,forwardAxis.xyz));
        o.props=float4(0,1,0,1);
        o.bump=0;
        return o;
    }
    float2 g1=ddx(uvm), g2=ddy(uvm);
    bool solid=drawInfo.z>-0.5 && abs(drawInfo.w)<0.001 && drawInfo.y>0.5;   // lit opaque surface: not a decal, glow, glass, water or foliage
    float relief=drawInfo3.w*saturate((1500-length(toEye))/500);   // fades out far away, where a joint is under a pixel
    float cavity=1;
    [branch] if(solid && pomQuality.w>0.5 && drawInfo3.z<=0) uvm=bakedParallax(uvm,g1,g2,dx,dy,nrm,toEye,cavity);
    else if(solid && relief>0.01) uvm=parallax(uvm,g1,g2,dx,dy,nrm,toEye,relief);
    float3 c=float3(0.5,0.5,0.5); float texAlpha=1;
    if(drawInfo.y>0.5) {
        float4 t=colorMap.SampleGrad(wrapSampler,uvm,g1,g2); c=t.rgb; texAlpha=t.a;
        if(drawInfo.x>0.5) c=pow(max(c,0),2.2);
        if(drawInfo3.z>0 && texAlpha<drawInfo3.z) discard;   // alpha-tested materials: the holes of leaf cards and grates
    }
    // Layer mode is set only for generated world layers.
    float layerMode=pomQuality.z;
    bool waterFilm=drawInfo.z<-1.5 && drawInfo.z>=-2.5;
    if(waterFilm) {
        texAlpha=smoothstep(0.08,0.72,texAlpha)*(layerMode>0.5 ? saturate(i.blendWeight) : 1);
        if(texAlpha<=0.001) discard;
    } else if(layerMode>0.5 && drawInfo.z<-0.5) {
        float weight=saturate(i.blendWeight);
        if(layerMode==2) texAlpha=weight;
        else if(layerMode==3) { c=lerp(float3(1,1,1),c,weight); texAlpha=1; }
        else if(layerMode==4) texAlpha=(weight*texAlpha>=0.5) ? 1 : 0;
        else texAlpha*=weight;
    }
    // debug (request rt_gb_skip bit 8 = UV as colour, bit 16 = one colour per texture group)
    if(drawInfo.z>=1 && drawInfo.z<2) c=pow(float3(frac(i.uv.x),frac(i.uv.y),0.2),2.2);
    else if(drawInfo.z>=2) { float h=frac(drawInfo.z); c=pow(0.5+0.5*cos(6.2831853*(h+float3(0,0.33,0.67))),2.2); }
    float3 face=nrm;
    nrm=smoothMeshNormal(i.normal,face);
    // decal draws (drawInfo.z = -1) are alpha-blended over the surface already drawn: alpha = the decal texture's alpha
    o.albedo=float4(c*cavity, drawInfo.z<-0.5 ? texAlpha : 1+drawInfo.w);
    o.normal=float4(nrm,dot(i.world-eye.xyz,forwardAxis.xyz));
)HLSL"
R"HLSL(    // reflectivity from the material itself: F0 (specular map colour) mapped to a 0..1 reflection mask, kept inside the name rules' floor / cap; roughness from the gloss
    int id=(int)floor(drawInfo2.y+0.5);   // -1: a player or weapon, whose reflection rule comes with the draw (pomRelief)
    float4 spec=float4(0.04,0.04,0.04,0.35), rule=pomRelief;
    if(id>=0) { spec=matTable.Load(int3(id,1,0)); rule=matTable.Load(int3(id,2,0)); }
    // the specular map at this pixel, so scratches, smudges and wear change how much and how sharply it reflects
    if(drawInfo2.z>0.5) { spec=specMap.SampleGrad(wrapSampler,uvm,g1,g2); if(drawInfo2.z>1.5) spec.rgb=pow(max(spec.rgb,0),2.2); }
    float3 bump=float3(0,0,0);
    if(drawInfo3.x>0) { if(drawInfo2.w>0.5) bump=normalDetail(uvm,g1,g2,dx,dy,nrm); else if(solid) bump=heightDetail(uvm,g1,g2,dx,dy,nrm); }
    o.bump=float4(bump,0);
    float f0=dot(spec.rgb,float3(0.299,0.587,0.114));
    float refl=clamp(saturate(f0*4.0),rule.x,rule.y);
    if(rule.x<0.99) refl=min(refl,0.98);   // exactly 1 is kept for mirrors and chrome (name rule): the reflection shader reads it as metal
    float rough=rule.z<-1 ? clamp(min(1.0-spec.a,-rule.z-1),0.03,1.0) : clamp(1.0-spec.a+rule.z,0.03,1.0);
    // How open this texel is to reflect: joints between planks and tiles, grooves and cracks are much darker than their
    // surroundings or tilt steeply in the normal map. They reflect little and roughly, instead of mirroring like the face.
    float open=1;
    if(solid && rule.x<0.99 && id>=0) {
        float3 around=colorMap.SampleBias(wrapSampler,uvm,5.0).rgb; if(drawInfo.x>0.5) around=pow(max(around,0),2.2);
        float mean=luma(around), dark=(mean-luma(c))/max(mean,0.002);
        float gap=smoothstep(0.25,0.6,dark), tilt=smoothstep(0.08,0.45,length(bump));
        open=(1-0.92*gap)*(1-0.75*tilt);
        rough=clamp(rough+gap*0.5+tilt*0.3+clamp(dark,-0.3,0.3)*0.2,0.03,1.0);   // the last term: grain and wear vary the gloss
    }
    // Two Nightclub walkways. Match the finish on both stone materials near the joint.
    // The transition follows world position, so it never swims with the camera.
    if(solid && ((int)drawInfo2.x&8) && abs(face.z)>0.92 && abs(i.world.z+192)<2) {
        float2 p=i.world.xy;
        float2 patio=abs((p-float2(-19315,986))/float2(105,200));
        float2 plaza=abs((p-float2(-15948,3452))/float2(185,155));
        float main=1-smoothstep(0.72,1.38,max(patio.x,patio.y));
        float seam=1-smoothstep(0.78,1.42,max(plaza.x,plaza.y));
        float polish=max(main,seam);
        float finishRoughness=lerp(0.23,0.16,main);
        refl=lerp(refl,lerp(0.18,0.21,main),polish);
        rough=lerp(rough,finishRoughness+(1-open)*0.18,polish);
        open=lerp(open,0.65+0.35*open,polish);
    }
    if(drawInfo.z<-1.5) {
        bool blood=drawInfo.z<-2.5;
        // The same authored coverage controls the tint, roughness, and normal blend.
        o.albedo=blood ? float4(c,texAlpha) : float4((1-0.24*texAlpha).xxx,1);
        o.bump=float4(0,0,0,texAlpha);
        o.props=float4(blood ? 0.07 : 0.08,blood ? 0.22 : 0.10,blood ? 0 : 1,texAlpha);   // (blood 0.08 rough: every bump of the floor under it sparkled white)
        return o;
    }
    if(rule.w<0) rough=max(rough,-rule.w);   // the smoothest this kind of surface gets (name rules)
    if(solid && ((int)drawInfo2.x&16)) {
        // Material-space scratches, filtered by the projected footprint to avoid glitter at grazing angles.
        float2 grain=uvm*float2(7,106);
        float2 cell=floor(grain), local=frac(grain);
        float variation=frac(sin(dot(cell,float2(41.73,289.1)))*14761.23);
        float2 footprint=(abs(g1)+abs(g2))*float2(7,106);
        float width=max(footprint.y,0.009);
        float scratch=1-smoothstep(0.018,0.018+width,abs(local.y-lerp(0.22,0.78,variation)));
        scratch*=smoothstep(0.06,0.24,local.x)*(1-smoothstep(0.65,0.9,local.x));
        scratch*=step(0.71,variation)*(1-smoothstep(0.18,0.75,footprint.y));
        float wear=0.4+0.6*saturate(1.0-spec.a);
        rough=clamp(max(rough,0.16)+wear*0.06+0.15*scratch,0.16,0.42);
        open*=1-0.13*wear-0.24*scratch;
        o.albedo.rgb*=1-0.06*wear-0.13*scratch;
    }
    // props.w: 0.76 + 0.24 x openness; 0.5 on emissive decals (screens / light trims drawn as overlays): the final pass keeps the game's own colour there
    if (mapLook.x > 0 && drawInfo.z > -0.5) {
        if (mapLook.y >= 0) rough = clamp(mapLook.y, 0.03, 1);
        if (mapLook.z >= 0 || mapLook.w >= 1) refl = max(refl, 0.05);
        o.bump.w = 1 + mapLook.x;
    }
    o.props=float4(refl,rough,max(rule.w,0),(drawInfo.z<-0.5 && drawInfo.w>0) ? 0.5 : 0.76+0.24*open);
    [branch] if(id<0 && pomQuality.x>0.5) {
        // A player or weapon (pomQuality.x: RtActorKind). The final pass shades it by kind, from: props = (reflects, roughness,
        // specular reflectance F0, openness from the occlusion map) and bump.w = -kind.
        int kind=(int)(pomQuality.x+0.5);
        //                     none   skin   eye    glass  cloth  leath  gear   plast  weapon other
        const float f0Low[10]={0.04, 0.028, 0.025, 0.05,  0.02,  0.03,  0.03,  0.04,  0.035,  0.03};
        const float f0High[10]={0.04,0.028, 0.05,  0.12,  0.045, 0.06,  0.06,  0.07,  0.55,   0.06};
        const float roughLow[10]={0.5,0.34, 0.05,  0.04,  0.62,  0.50,  0.60,  0.40,  0.35,   0.50};   // (v723: leather, gear, plastic, weapons and the rest were as glossy as 0.32 / 0.46 / 0.24 / 0.16 / 0.40: plastic under one strong light)
        const float roughHigh[10]={0.8,0.55,0.12,  0.10,  0.95,  0.62,  0.80,  0.50,  0.55,   0.80};
        float shine=dot(spec.rgb,float3(0.299,0.587,0.114));
        float ao=pomQuality.y>0.5 ? saturate(occlusionMap.SampleGrad(wrapSampler,uvm,g1,g2).r) : 1;
        o.props=float4(0.9,clamp(1.0-spec.a,roughLow[kind],roughHigh[kind]),clamp(shine,f0Low[kind],f0High[kind]),0.76+0.24*lerp(0.35,1,ao));
        if(pomRelief.x>=0) o.props.y=clamp(pomRelief.x,0.03,1);   // the user's own values for this material
        if(pomRelief.y>=0) o.props.z=saturate(pomRelief.y);
        o.bump.w=-(kind+16*(int)(pomQuality.z+0.5));   // the final pass reads the kind and the material's slot
    }
    if(((int)drawInfo2.x&32)!=0 && drawInfo.z>-0.5)
        o.props.y=filteredSpecularRoughness(o.props.y,nrm,bump);
    return o;
}
)HLSL";

// Material ids: one per distinct colour-map view, in pointer order. The BVH stores the id in each triangle's first vertex .w
// so rays that hit a surface can look up its average colour in the albedo table (t9).
std::vector<void*> rtMatSrvs;
std::vector<void*> rtMatSpecSrvs;        // per material id: its specular map (null when it has none)
std::vector<void*> rtMatNormalSrvs;      // per material id: its normal map (null when it has none), for the external ray tracer
std::vector<std::string> rtMatNames;     // per material id: a material name (for the reflectivity name rules)
std::vector<float> rtMatEmit;            // per material id: emission gain (0 = not emissive); written to the helper's colour table alpha
bool rtMatTableDirty = false;
ID3D11Texture2D* rtMatTex = nullptr; ID3D11RenderTargetView* rtMatRTV = nullptr; ID3D11ShaderResourceView* rtMatSRV = nullptr;
ID3D11ShaderResourceView* rtHitTextures = nullptr;
ID3D11VertexShader* rtFsVS = nullptr; ID3D11PixelShader* rtAvgPS = nullptr; ID3D11PixelShader* rtAvgSpecPS = nullptr;
ID3D11Texture2D* rtGbPropsTex = nullptr; ID3D11RenderTargetView* rtGbPropsRTV = nullptr; ID3D11ShaderResourceView* rtGbPropsSRV = nullptr;   // RT2: reflection mask, roughness, wetness

std::string_view RtBaseMaterial(std::string_view name)
{
    if (const auto open = name.find('('); open != std::string_view::npos) {
        name.remove_prefix(open + 1);
        name = name.substr(0, name.find_first_of(":)"));
    }
    return name;
}

bool RtIsPatioStone(std::string_view name)
{
    const auto base = RtBaseMaterial(name);
    return base == "wpc/stone_patio_pool_terracotta" || base == "wpc/stone_patio_pool_creme" ||
           base == "wpc/stone_floor_granite_tile01_cream";
}

bool RtIsWeatheredChromeTrim(std::string_view name)
{
    const auto base = RtBaseMaterial(name);
    return base == "wpc/com_metal_chrome_trim" || base == "wpc/ap_chrome_trim";
}

// Name rules for reflectivity (floor, cap, roughness bias, wetness): the specular map gives the base, these say what a name already tells.
glm::vec4 RtMaterialRule(const std::string& name)
{
    // A layered world material is named "*...(base:layer:layer)". Only the base layer is drawn here, so only its name counts
    // (a puddle or glass layer on top would otherwise turn the whole surface, a hard-edged rectangle, into a mirror).
    const auto base = RtBaseMaterial(name);
    auto has = [&](const char* s) { return base.find(s) != std::string_view::npos; };
    // What reflects, after published references (F0: water 0.02, blood 0.022, glass / plastic / paint / stone 0.04 .. 0.05,
    // metals 0.5 and up: physicallybased.info, Filament material guide; wet surfaces after Lagarde 2013; roughness ranges
    // after the Roblox material reference where listed, otherwise estimates). The mask is 4 x F0, exactly 1 = mirror metal.
    // band: roughness is kept between 'smoothest' (the blur a surface always has) and 'roughest'. dull: surfaces whose
    // reflection cannot be seen in real life (cloth, leaves, concrete, plaster, paper) get none at all.
    auto band = [](float low, float high, float smoothest, float roughest) { return glm::vec4(low, high, -1.0f - roughest, -smoothest); };
    auto dull = [] { return glm::vec4(0.0f, 0.02f, 0.4f, 0.0f); };
    if (has("painting") || has("pictureframe") || has("poster") || has("_unlit")) return dull();
    if (base == "wpc/stone_patio_pool_creme") return band(0.055f, 0.095f, 0.44f, 0.62f);
    if (!has("wall") && (has("hardwood") || has("plank") || has("deck_") || has("_deck") || (has("wood") && has("floor")))) return band(0.16f, 0.22f, 0.14f, 0.28f);
    if (has("puddle") || has("pool_water") || has("water_ocean")) return band(0.08f, 0.09f, 0.0f, 0.04f);
    if (has("blood")) return band(0.09f, 0.10f, 0.0f, 0.10f);
    if (has("carpet") || has("rug_") || has("_rug") || has("cloth") || has("fabric") || has("curtain") || has("clothes") || has("coat") || has("outfit") || has("napkin") ||
        has("tarp") || has("sack") || has("umbrella") || has("tissue")) return dull();
    if (has("foliage") || has("grass") || has("leaf") || has("bush") || has("tree") || has("ivy") || has("flower") || has("palm") || has("plant0") || has("hedge")) return dull();
    if (has("ceiling_tiles") || has("rubber")) return dull();
    if (has("sanded") || has("frosted")) return band(0.10f, 0.14f, 0.65f, 0.85f);
    if (RtIsWeatheredChromeTrim(base)) return band(1.0f, 1.0f, 0.16f, 0.24f);
    if (has("mirror") || has("chrome")) return band(1.0f, 1.0f, 0.04f, 0.10f);
    if (has("screen") || has("monitor") || has("tv_led") || has("cell_phone_body")) return band(0.16f, 0.20f, 0.06f, 0.14f);
    if (has("bracket")) return band(0.8f, 0.98f, 0.35f, 0.5f);
    if (has("door") && !has("outdoor")) return band(0.14f, 0.20f, 0.42f, 0.6f);   // painted or brushed door leaves: a soft blur, never a mirror
    if ((has("window") && has("trim"))) return band(0.16f, 0.25f, 0.35f, 0.6f);
    if (has("glass") || has("window") || has("bottle") || has("aquarium")) return band(0.16f, 0.20f, 0.0f, 0.08f);
    if (has("veh_") && (has("_int") && !has("glass"))) return band(0.10f, 0.16f, 0.40f, 0.65f);   // a car's cabin: leather and soft plastic
    if (has("veh_") || has("vehicle") || has("paint_car") || has("car_paint") || has("_car_")) return band(0.16f, 0.20f, 0.05f, 0.14f);
    if (has("painted") || has("_paint") || has("trash") || has("ac_unit")) return band(0.16f, 0.22f, 0.38f, 0.65f);   // paint over metal reflects like paint
    if (has("stainless") || has("alumin") || has("brushed") || has("steel")) return band(0.75f, 0.9f, 0.34f, 0.5f);
    if (has("brass") || has("gold") || has("copper")) return band(0.85f, 0.98f, 0.16f, 0.32f);
    if (has("metal") || has("stanchion") || has("hookah") || has("pipe") || has("ladder") || has("vent") || has("duct") || has("grate") || has("railing") || has("scaffold") ||
        has("fountain") || has("hinge")) return band(0.25f, 0.8f, 0.36f, 0.75f);
    if (has("marble") || has("mrbl") || has("granite") || has("polish") || has("sparkle")) return band(0.17f, 0.22f, 0.07f, 0.18f);
    if (has("ceramic") || has("porcelain") || has("china") || has("vase") || has("plates") || has("cups")) return band(0.17f, 0.22f, 0.08f, 0.2f);
    if (has("tile") && !has("tileable") && !has("plastic")) return band(0.17f, 0.22f, 0.12f, 0.28f);
    if (has("varnish") || has("lacquer") || has("laminate") || has("table")) return band(0.16f, 0.22f, 0.16f, 0.32f);
    if (has("plastic") || has("laptop")) return band(0.16f, 0.22f, 0.25f, 0.5f);
    if (has("leather") || has("vinyl") || has("couch") || has("ottoman") || has("seat") || has("barstool") || has("bench")) return band(0.14f, 0.2f, 0.4f, 0.65f);
    if (has("wood")) return band(0.12f, 0.18f, 0.4f, 0.7f);
    if (has("paper") || has("cardboard") || has("box") || has("brochure") || has("books") || has("concrete") || has("asphalt") || has("dirt") || has("mud") || has("sand") ||
        has("gravel") || has("plaster") || has("drywall") || has("brick") || has("rock") || has("stone") || has("stucco") || has("skin") || has("fur") || has("hair")) return dull();
    return band(0.0f, 0.16f, 0.45f, 1.0f);   // unknown: at most a faint, blurred reflection
}

bool RtSrvIsSrgb(ID3D11ShaderResourceView* srv)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC d{}; srv->GetDesc(&d); const auto f = d.Format;
    return f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_BC1_UNORM_SRGB || f == DXGI_FORMAT_BC2_UNORM_SRGB || f == DXGI_FORMAT_BC3_UNORM_SRGB
        || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB || f == DXGI_FORMAT_BC7_UNORM_SRGB;
}

float RtMaterialEmission(std::string_view name);
// 1: a water puddle decal, 2: a pool or spill of blood, 0: any other decal.
// How a player's, weapon's or vehicle's material reflects, from its name (see RtMaterialRule for the encoding and sources):
// eyewear like glass, skin with a soft sheen, weapons as their specular map says (metal parts mirror), gear and cloth
// faintly, car paint glossy and tyres dull.
glm::vec4 RtActorRule(const std::string& name)
{
    auto has = [&](const char* s) { return name.find(s) != std::string::npos; };
    auto band = [](float low, float high, float smoothest, float roughest) { return glm::vec4(low, high, -1.0f - roughest, -smoothest); };
    if (has("goggle") || has("lens") || has("visor") || has("eyewear") || has("glasses") || has("glass")) return band(0.16f, 0.20f, 0.03f, 0.10f);
    // Vehicles the map drives or blows up: glossy paint, rubber tyres, chrome trim (a civilian car's body is not cloth).
    if (has("veh_") || has("_veh") || has("police") || has("ambulance") || has("suv_") || has("truck")) {
        if (has("tire") || has("tyre") || has("rubber") || has("leather")) return band(0.02f, 0.04f, 0.55f, 0.90f);
        if (has("chrome") || has("metal") || has("rim") || has("trim") || has("exhaust")) return band(0.40f, 0.90f, 0.05f, 0.25f);
        return band(0.05f, 0.09f, 0.06f, 0.32f);
    }
    if (has("wpn") || has("weapon") || has("optic") || has("scope") || has("attach")) return band(0.12f, 0.9f, 0.18f, 0.55f);
    if ((has("skin") || has("head") || has("face") || has("hand")) && !has("glove") && !has("headgear")) return band(0.10f, 0.12f, 0.38f, 0.55f);
    return band(0.0f, 0.5f, 0.30f, 0.9f);
}
// What a player, weapon or vehicle material is made of, from its name: each kind is lit by its own surface model
// (LightingLabShader, actorSurface). 1 skin, 2 eye, 3 glass and goggles, 4 cloth, 5 leather and rubber, 6 webbing and gear,
// 7 hard plastic (a car's painted panels), 8 weapon or chrome (metal by its specular map), 9 anything else.
int RtActorKind(const std::string& name)
{
    auto has = [&](const char* s) { return name.find(s) != std::string::npos; };
    if (has("_eye") || has("cornea") || has("iris")) return 2;
    if (has("goggle") || has("glasses") || has("glass") || has("lens") || has("visor") || has("eyewear") || has("window") || has("_gls") || has("gls_")) return 3;   // (vehicle windows: "window_outer", "gls_out")
    // A vehicle's painted body panels, rubber and chrome (the map's driven and destructible cars).
    if (has("veh_") || has("_veh") || has("police") || has("ambulance") || has("suv_") || has("truck")) {
        if (has("tire") || has("tyre") || has("rubber") || has("leather")) return 5;
        if (has("chrome") || has("metal") || has("rim") || has("trim") || has("exhaust")) return 8;
        return 7;
    }
    if (has("t6_wpn") || has("t6_attach") || has("weapon")) return 8;
    if (has("helmet") || has("datapad") || has("headset") || has("watch")) return 7;
    if (has("glove") || has("shoe") || has("boot") || has("leather")) return 5;
    if (has("balaclava") || has("jacket") || has("hoodie") || has("pants") || has("upperbody") || has("lowerbody") || has("shirt") || has("sleeve") || has("scarf") || has("shemagh") || has("hood")) return 4;
    if (has("vest") || has("gear") || has("lbr") || has("pouch") || has("belt") || has("pack") || has("armor")) return 6;
    if (has("_arm") || has("head") || has("face") || has("insidemouth") || has("skin") || has("hand")) return 1;
    return 9;
}
// The user's own settings for a player or weapon material, kept by material name in iris\rt-actor-materials.json.
// kind 0 and -1 mean "as worked out automatically".
struct RtActorLook {
    int kind = 0;
    float metallic = -1, roughness = -1, reflectance = -1, sheen = -1, coat = 0, relief = 1, brightness = 1, opacity = -1, tint[3] = {1, 1, 1};
};
constexpr int RT_ACTOR_SLOTS = 128;
std::vector<std::string> rtActorSlots;               // the materials seen this run: slot = index + 1 (0: none)
std::map<std::string, RtActorLook> rtActorLooks;
ULONGLONG rtActorPreviewUntil = 0;
int rtActorSelected = 0; bool rtActorPicking = false, rtActorHighlight = false;   // the orange mark hides the material being edited: off unless asked for
void RtActorLooksLoad()
{
    static bool loaded = false; if (std::exchange(loaded, true)) return;
    try {
        std::ifstream file(PathUtils::GetModPath() / "rt-actor-materials.json");
        if (!file) return;
        const auto all = nlohmann::json::parse(file);
        for (const auto& [name, j] : all.items()) {
            RtActorLook look;
            look.kind = std::clamp(j.value("kind", 0), 0, 9);
            look.metallic = j.value("metallic", -1.0f); look.roughness = j.value("roughness", -1.0f); look.reflectance = j.value("reflectance", -1.0f);
            look.sheen = j.value("sheen", -1.0f); look.coat = j.value("coat", 0.0f); look.relief = j.value("relief", 1.0f); look.brightness = j.value("brightness", 1.0f);
            look.opacity = std::clamp(j.value("opacity", -1.0f), -1.0f, 1.0f);
            if (j.contains("tint")) for (int k = 0; k < 3; ++k) look.tint[k] = j.at("tint").at(k).get<float>();
            rtActorLooks[name] = look;
        }
    } catch (const std::exception& e) { LOG_ERROR("rt-actor-materials.json: {}", e.what()); }
}
void RtActorLooksSave()
{
    nlohmann::json all = nlohmann::json::object();
    for (const auto& [name, l] : rtActorLooks)
        all[name] = {{"kind", l.kind}, {"metallic", l.metallic}, {"roughness", l.roughness}, {"reflectance", l.reflectance}, {"sheen", l.sheen},
                     {"coat", l.coat}, {"relief", l.relief}, {"brightness", l.brightness}, {"opacity", l.opacity}, {"tint", {l.tint[0], l.tint[1], l.tint[2]}}};
    std::ofstream file(PathUtils::GetModPath() / "rt-actor-materials.json", std::ios::trunc); file << all.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
}
int RtActorSlot(const std::string& name)
{
    RtActorLooksLoad();
    for (std::size_t i = 0; i < rtActorSlots.size(); ++i) if (rtActorSlots[i] == name) return static_cast<int>(i) + 1;
    if (rtActorSlots.size() + 1 >= RT_ACTOR_SLOTS) return 0;
    rtActorSlots.push_back(name); return static_cast<int>(rtActorSlots.size());
}
// A piece is one connected part of a mesh (a mask, a lens, a buckle). Its name is "material#model#surface#number"; it has
// a slot of its own only while it is picked or has settings, and otherwise follows its material.
std::vector<std::string> rtActorPieceKeys;           // by piece number, as the models are read
std::vector<std::uint8_t> rtActorPieceSlots;         // by piece number: its own slot, 0: the material's
std::string rtActorPickedPiece; bool rtActorPieceOnly = true;
bool rtActorPiecesChanged = true;
std::string RtActorMaterialOf(const std::string& name) { return name.substr(0, name.find('#')); }
int RtActorPieceSlot(const std::string& key)
{
    RtActorLooksLoad();
    for (std::size_t i = 0; i < rtActorSlots.size(); ++i) if (rtActorSlots[i] == key) return static_cast<int>(i) + 1;
    if (rtActorSlots.size() + 1 < RT_ACTOR_SLOTS) { rtActorSlots.push_back(key); return static_cast<int>(rtActorSlots.size()); }
    for (std::size_t i = 0; i < rtActorSlots.size(); ++i)   // full: a piece slot that was only looked at is used again
        if (rtActorSlots[i].find('#') != std::string::npos && !rtActorLooks.contains(rtActorSlots[i]) && rtActorSlots[i] != rtActorPickedPiece) { rtActorSlots[i] = key; return static_cast<int>(i) + 1; }
    return 0;
}
// Which pieces need a slot: before the actors are skinned, when a pick or a setting changed or a new model was read.
void RtActorUpdatePieces()
{
    static std::size_t known = 0;
    if (!rtActorPiecesChanged && known == rtActorPieceKeys.size()) return;
    rtActorPiecesChanged = false; known = rtActorPieceKeys.size();
    RtActorLooksLoad();
    rtActorPieceSlots.assign(known, 0);
    for (std::size_t i = 0; i < known; ++i) {
        const auto& key = rtActorPieceKeys[i];
        if (rtActorLooks.contains(key) || (rtActorPieceOnly && key == rtActorPickedPiece)) rtActorPieceSlots[i] = static_cast<std::uint8_t>(RtActorPieceSlot(key));
    }
}
const RtActorLook* RtActorLookOf(int slot)
{
    if (slot <= 0 || static_cast<std::size_t>(slot) > rtActorSlots.size()) return nullptr;
    const auto& name = rtActorSlots[slot - 1];
    auto found = rtActorLooks.find(name);
    if (found == rtActorLooks.end() && name.find('#') != std::string::npos) found = rtActorLooks.find(RtActorMaterialOf(name));
    return found == rtActorLooks.end() ? nullptr : &found->second;
}
// The per-material settings for the final pass (constant buffer b7), bound for one draw, then put back.
struct RtActorLookData { glm::vec4 pick; glm::vec4 a[RT_ACTOR_SLOTS], b[RT_ACTOR_SLOTS]; };   // a: metallic, sheen, coat; b: colour factor
Microsoft::WRL::ComPtr<ID3D11Buffer> rtActorLookBuffer;
class RtActorLookBinding {
    ID3D11Buffer* old = nullptr;
public:
    RtActorLookBinding() {
        context->PSGetConstantBuffers(7, 1, &old);
        static RtActorLookData data;
        data.pick = glm::vec4((rtActorHighlight || GetTickCount64() < rtActorPreviewUntil) ? static_cast<float>(rtActorSelected) : 0.0f, std::clamp(rtSettings.actorShine, 0.0f, 2.0f), 0, 0);   // y: "Shine on players" (v723)
        for (int slot = 0; slot < RT_ACTOR_SLOTS; ++slot) {
            const auto* look = RtActorLookOf(slot);
            data.a[slot] = look ? glm::vec4(look->metallic, look->sheen, look->coat, look->reflectance) : glm::vec4(-1, -1, 0, -1);
            data.b[slot] = look ? glm::vec4(glm::vec3(look->tint[0], look->tint[1], look->tint[2]) * look->brightness, look->opacity) : glm::vec4(1, 1, 1, -1);
        }
        if (!rtActorLookBuffer) {
            D3D11_BUFFER_DESC bd{}; bd.ByteWidth = sizeof(data); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            device->CreateBuffer(&bd, nullptr, &rtActorLookBuffer);
        }
        D3D11_MAPPED_SUBRESOURCE map{};
        if (rtActorLookBuffer && SUCCEEDED(context->Map(rtActorLookBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) {
            std::memcpy(map.pData, &data, sizeof(data)); context->Unmap(rtActorLookBuffer.Get(), 0);
        }
        context->PSSetConstantBuffers(7, 1, rtActorLookBuffer.GetAddressOf());
    }
    ~RtActorLookBinding() { context->PSSetConstantBuffers(7, 1, &old); SafeRelease(old); }
    RtActorLookBinding(const RtActorLookBinding&) = delete;
    RtActorLookBinding& operator=(const RtActorLookBinding&) = delete;
};
// The posed players of the picture: filled by RtActorsPublish (RtHelper.inl), drawn into the G-buffer here and sent to the ray tracer.
struct RtActorVertex { float position[3]; float uv[2]; std::uint32_t normal; float blendWeight = 1; };   // the layout of the map's G-buffer vertices
static_assert(sizeof(RtActorVertex) == 28);
struct RtActorDraw { ID3D11ShaderResourceView *colour, *spec, *bump; glm::vec4 rule; std::uint32_t first, count; ID3D11ShaderResourceView* occlusion; int kind, slot; bool nativePane = false; bool overlay = false; float overlayCut = 0; bool gameColour = false; /* the game draws it with an image or material swapped (a weapon's camo): the final pass takes its colour from the game's pixel */ };
bool RtActorPaneOverride(const RtActorDraw& draw, const RtActorLook* look)
{
    return rtSettings.actorMaterials && look && look->opacity >= 0 &&
           (look->kind ? look->kind == 3 || look->kind == 2 : draw.kind == 3 || draw.kind == 2);
}
struct RtActorFrame {
    std::vector<float> positions; std::vector<RtActorVertex> vertices; std::vector<RtActorDraw> draws; unsigned actors = 0;
    std::vector<std::uint32_t> colours;   // per vertex, sRGB: what the ray tracer paints a player with in reflections
    std::vector<std::uint32_t> pieces;    // per triangle: its piece number (rtActorPieceKeys)
    void clear() { positions.clear(); vertices.clear(); draws.clear(); colours.clear(); pieces.clear(); actors = 0; }
};
RtActorFrame rtActorFrame;
unsigned rtActorStamp = 0;   // goes up when rtActorFrame changes
ID3D11Buffer* rtActorVB = nullptr; std::size_t rtActorVBSize = 0;

int RtWetKind(std::string_view name) { if (name.find("puddle") != std::string::npos) return 1; return (name.find("blood") != std::string::npos && (name.find("spill") != std::string::npos || name.find("pool") != std::string::npos || name.find("drip") != std::string::npos)) ? 2 : 0; }
ID3D11BlendState* rtGbWetBlend[2] = {};
ID3D11BlendState* RtWetBlendState(int kind)
{
    ID3D11BlendState*& state = rtGbWetBlend[kind - 1];
    if (state) return state;
    D3D11_BLEND_DESC bl{}; bl.IndependentBlendEnable = TRUE;
    for (int i : {0, 2, 3}) {
        auto& t = bl.RenderTarget[i]; t.BlendEnable = TRUE; t.BlendOp = t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        t.SrcBlend = D3D11_BLEND_SRC_ALPHA; t.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; t.SrcBlendAlpha = D3D11_BLEND_ZERO; t.DestBlendAlpha = D3D11_BLEND_ONE;
        t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
    }
    if (kind == 1) { bl.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR; bl.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO; }   // darken what lies under the water
    device->CreateBlendState(&bl, &state); return state;
}
// How strongly a material's normal map shapes light and reflections: the fine grain of sanded or frosted glass read
// as hammered metal at full strength.
float RtDetailScale(const std::string& name) { return (name.find("sanded") != std::string::npos || name.find("frosted") != std::string::npos) ? 0.12f : 1.0f; }
// Depth (game units) of the joints parallax mapping gives a surface, from the base layer's name; 0 = flat.
float RtReliefDepth(const std::string& name)
{
    const auto base = RtBaseMaterial(name);
    auto has = [&](const char* s) { return base.find(s) != std::string_view::npos; };
    if (has("plank") || has("hardwood") || has("deck_") || has("_deck") || (has("wood") && has("floor"))) return 1.2f;
    if (has("brick") || has("tile") || has("stone") || has("block") || has("cobble") || has("grate") || has("groves")) return 0.9f;
    if (has("concrete") || has("wood")) return 0.4f;
    return 0.0f;
}
// Blended surfaces of a model (material "mc/..." or "mlv/...") sit in the decal regions but are real geometry: glass, glowing table tops, holograms.
// Falling water drawn by the game with scrolling textures: its picture is kept as it is.
// Open water too: every map's sea, river, pool and pond (all 31 maps' materials checked 2026-12-01, work\bo2-map-audit): an
// opaque region-0 plane the game shades with its own animated water shader (no shadow casting, state flags 0x18/0x19).
// Relit like a floor it was a flat painted plane; on the water path it keeps the game's animated picture and gets the
// traced mirror, tilted by its ripples (water_ocean_mp_*, water_pool_mp_raid/la, con_water_pond/river, bri_water_river,
// cas_water_ocean, p6_fro_water, ho_water_dam_01, mtl_water_karma_pool, t6_mp_overflow_water_canal, *_distant ...).
inline bool RtIsOpenWater(std::string_view m)
{
    if (m.starts_with("*") || m.find("decal") != m.npos || m.find("puddle") != m.npos || m.find("barrel") != m.npos ||
        m.find("caustic") != m.npos || m.find("bottle") != m.npos || m.find("cooler") != m.npos || m.find("jug") != m.npos ||
        m.find("nozzle") != m.npos || m.find("fountain") != m.npos || m.find("grate") != m.npos || m.find("metal") != m.npos ||
        m.find("pipe") != m.npos || m.find("tank") != m.npos || m.find("hose") != m.npos || m.find("tile") != m.npos ||
        m.find("tower") != m.npos || m.find("light") != m.npos)
        return false;
    const auto word = [&](std::string_view w) {   // "water" / "ocean" / "pond" / "river" as a word of the name
        for (auto at = m.find(w); at != m.npos; at = m.find(w, at + 1)) {
            const char before = at ? m[at - 1] : '/', after = at + w.size() < m.size() ? m[at + w.size()] : '_';
            if ((before == '/' || before == '_') && (after == '_')) return true;
            if ((before == '/' || before == '_') && at + w.size() == m.size()) return true;
        }
        return false;
    };
    return word("water") || word("ocean") || word("pond") || word("river");
}
inline bool RtIsWater(const LabGeometry::MaterialRange& r) { return r.material.find("dripping") != std::string::npos || r.material.find("waterfall") != std::string::npos || (r.region == 0 && RtIsOpenWater(r.material)); }
inline bool RtIsModelOverlay(const LabGeometry::MaterialRange& r) { return r.cutout <= 0 && (r.region == 1 || r.region == 4) && (r.material.starts_with("mc/") || r.material.starts_with("mlv/")) && r.material.find("decal") == std::string::npos; }
// Glass props share the decal regions. A material named "decal" is a decal whatever else it is: alpha-tested ones (masking
// tape, column decals) used to draw in the opaque pass with no offset (flickering against the wall, lit as foliage), and
// "decal_..._dark_glass" signage was taken for a glass pane.
inline bool RtIsDecal(const LabGeometry::MaterialRange& r) { return r.layerMode || ((r.region == 1 || r.region == 4) && (r.material.find("decal") != std::string::npos || (r.cutout <= 0 && !RtIsModelOverlay(r) && r.material.find("glass") == std::string::npos))); }
inline bool RtIsInvisible(const LabGeometry::MaterialRange& r) { return r.region == 10 || r.material.find("caulk") != std::string::npos; }
// Emission gain of a draw range: the game's own "emissive" camera region (3: unlit screens, light strips, lamps, billboards) or a light name.
// Translucent props (glass table tops, bottles): captured for the G-buffer only. Their camera region is not opaque (0), emissive (3) or 6.
inline bool RtIsGlass(const LabGeometry::MaterialRange& r) { return r.cutout <= 0 && !RtIsWater(r) && r.region != 0 &&r.region != 3 && r.region != 6 && !RtIsDecal(r) && !RtIsInvisible(r); }
// A blended glass pane of the world itself (not a model): drawn as a layer, so the surface behind it keeps its traced light.
// Translucent surfaces that glow (lamp discs, holograms, screens): G-buffer alpha 0.7, the final pass shows the game's own pixel unchanged.
// Translucent model surfaces that are not glass (screens, holograms, signs, light covers): shown as the game draws them. As
// see-through glass with a mirror image, monitors turned transparent (nightclub's holo shop screens, mp_la's monitors).
inline bool RtNamesGlass(const std::string& m) { return m.find("glass") != std::string::npos || m.find("window") != std::string::npos || m.find("windshield") != std::string::npos || m.find("_gls") != std::string::npos || m.find("gls_") != std::string::npos; }
// A pane is a glass surface by name (window, gls, windshield too, not only "glass"): panes are kept out of the surface G-buffer so what lies behind them is lit by the traced light, not left as the game's baked picture.
inline bool RtIsGlassPane(const LabGeometry::MaterialRange& r) { return RtIsGlass(r) && RtNamesGlass(r.material); }
inline bool RtIsGlowOverlay(const LabGeometry::MaterialRange& r) { return RtIsGlass(r) && !RtNamesGlass(r.material); }
// Glass writes G-buffer alpha 0.6 (gain -0.4): covered, but the final pass always treats such pixels as foreign and keeps the game's own colour.
// Light painted onto the world: the glow a lamp or a light trim throws on a wall, drawn as a decal ("wpc/decal_trim_light",
// "mc/mtl_p6_decal_hotel_light") or a world overlay named "glow". The traced light from the lamps themselves replaces it, so
// it is left out of every pass: not a light source (it was the strongest "lamp" in the mall shops), not paint on the wall
// (a grey gradient frame around the screens), not a glow. Lamps, strips and screens stay, and so do layered surfaces (a wall
// with such a layer keeps its wall).
// "light" as in lamps and glow, not "lightswitch" or a pale "lightstain" grime decal (decal_grunge_lightstain_04 on la,
// magma, nuketown, overflow; decal_lightstain_04 on drone, meltdown: all 31 maps' names checked 2026-12-01).
inline bool RtNamesLight(std::string_view m) { return m.find("light") != m.npos && m.find("lightswitch") == m.npos && m.find("lightstain") == m.npos && m.find("light_stain") == m.npos; }
inline bool RtIsPaintedGlow(const LabGeometry::MaterialRange& r)
{
    // Decals only: overlays named "glow" without "decal" are real glowing things (magma's lava, nuketown's glass).
    // Caught on the 31 maps: decal_trim_light, decal_lt_walllight_01(_blue), decal_wall_hilight, decal_light_gradient_03, mtl_p6_decal_hotel_light.
    const auto& m = r.material;
    if (r.layerMode || m.starts_with("*")) return false;
    // A decal drawn with a blend that ADDS light (destination ONE: additive 0x22, screen 0x2a) is painted light, not paint:
    // god rays (god_ray_mp_la01, god_ray_mp_turbine01), wall highlight fillets (pb_decal_wall_fillet_2, 15+ maps), dust in
    // light (atmos_particles_dust), vehicle glow decals (*_decal_add). Screens, signs, text and sea foam stay.
    const bool addsLight = ((r.blend >> 4) & 15) == 2 && (r.blend & 15) != 1;
    const bool quiet = m.find("screen") != m.npos || m.find("sign") != m.npos || m.find("text") != m.npos ||
                       m.find("starfield") != m.npos || m.find("nebula") != m.npos || m.find("holo") != m.npos;
    // Additive cracked glass over a screen (mtl_brokenglass_add on mp_la's p6_plaza_mall_ad_damaged) adds only a faint glint
    // in the game; drawn as a glass pane its crack texture covered the screen.
    // (its first state reads as alpha-over, 0x65, so the "_add" name decides)
    if ((addsLight || m.ends_with("_add")) && (m.find("glass") != m.npos || m.find("crack") != m.npos || m.find("shatter") != m.npos)) return true;
    if (addsLight && !quiet && (m.find("decal") != m.npos || m.find("foam") != m.npos || m.find("god_ray") != m.npos || m.find("godray") != m.npos || m.find("atmos_") != m.npos))
        return true;
    if (m.find("decal") == std::string::npos) return false;
    return RtNamesLight(m) || m.find("glow") != std::string::npos || m.find("hilight") != std::string::npos;
}
// Decals that are light sources, not dirt: video / starfield / nebula screens and light trims drawn as overlays (names starting with or containing "light").
inline bool RtIsEmissiveDecal(const LabGeometry::MaterialRange& r) { return RtIsDecal(r) && !RtIsPaintedGlow(r) && RtNamesLight(r.material); }
// (-0.13: water, the game's own pixel with a traced reflection; -0.3: the game's own pixel; -0.2: alpha-tested foliage, lit from its surroundings; -0.4: glass)
// (-0.05: car paint. The game mixes its colour in its own shader from a gradient, a mask and flakes, which no single texture
// holds: the final pass relights the game's own pixel and adds the traced reflections.)
inline bool RtNeedsNativeAlbedo(std::string_view name) { return name.find("concrete_pillarchunk") != name.npos || name.find("rubble_cluster") != name.npos; }
inline float RtRangeEmission(const LabGeometry::MaterialRange& r) { if (RtIsPaintedGlow(r)) return 0.0f; if (RtIsWater(r)) return -0.13f; if (RtIsGlass(r)) return RtIsGlowOverlay(r) ? -0.3f : -0.4f; if (r.material.find("veh_t6_") != std::string::npos && r.material.find("_int") == std::string::npos && r.material.find("rubber") == std::string::npos) return -0.05f; float g = RtMaterialEmission(r.material); if (r.region == 3 || RtIsEmissiveDecal(r)) return std::max(g, 3.5f); return g > 0 ? g : (r.cutout > 0 && !RtIsDecal(r)) ? -0.2f : RtNeedsNativeAlbedo(r.material) ? -0.025f : 0.0f; }

std::vector<float> BuildRtMaterialIds(const std::shared_ptr<const LabGeometry>& mesh)
{
    std::map<void*, int> ids;
    for (const auto& r : mesh->materialRanges) ids.emplace(r.colorSrv, 0);
    int n = 0; for (auto& [k, v] : ids) v = n++;
    rtMatSrvs.assign(static_cast<std::size_t>(n), nullptr);
    for (const auto& [k, v] : ids) rtMatSrvs[static_cast<std::size_t>(v)] = k;
    rtMatSpecSrvs.assign(static_cast<std::size_t>(n), nullptr); rtMatNames.assign(static_cast<std::size_t>(n), std::string());
    rtMatNormalSrvs.assign(static_cast<std::size_t>(n), nullptr);
    for (const auto& r : mesh->materialRanges) { auto& normal = rtMatNormalSrvs[static_cast<std::size_t>(ids[r.colorSrv])]; if (!normal && !RtIsDecal(r)) normal = r.normalSrv; }
    for (const auto& r : mesh->materialRanges) {   // per material id: the first range's name and specular map (reflectivity comes from them)
        const std::size_t i = static_cast<std::size_t>(ids[r.colorSrv]);
        if (rtMatNames[i].empty()) { rtMatNames[i] = r.material; rtMatSpecSrvs[i] = r.specSrv; }
        else if (!rtMatSpecSrvs[i] && r.specSrv) rtMatSpecSrvs[i] = r.specSrv;
    }
    rtMatEmit.assign(static_cast<std::size_t>(n), 0.0f);   // per material id: emission gain (glow strips, lamps, screens, anything the game draws unlit)
    for (const auto& r : mesh->materialRanges) {
        if ((RtIsDecal(r) && !RtIsEmissiveDecal(r)) || RtIsInvisible(r)) continue;
        const std::size_t i = static_cast<std::size_t>(ids[r.colorSrv]);
        rtMatEmit[i] = std::max(rtMatEmit[i], RtRangeEmission(r));
    }
    std::vector<float> triMat(mesh->triangles.size() / 3, 0.0f);
    for (const auto& r : mesh->materialRanges) {
        const float id = static_cast<float>(ids[r.colorSrv]);
        for (std::uint32_t t = r.first / 3; t < (r.first + r.count) / 3 && t < triMat.size(); ++t) triMat[t] = id;
    }
    rtMatTableDirty = true;
    return triMat;
}

float RtMaterialEmission(std::string_view name)
{
    // a lamp switched off is not a light: light_strip_led_01_off (carrier), con_light_strip_blue_off (concert) matched "light_strip"
    if (name.ends_with("_off") || name.find("_off_")!=name.npos) return 0.0f;
    // "_on_" inside the name too: ship_ols_light_on_green / _red / _yellow (carrier)
    if (name.find("light")!=name.npos && name.find("_on_")!=name.npos && name.find("lightswitch")==name.npos) return 3.5f;
    // Screens (vending machines, parking signs, monitors): layered unlit pictures, several colour maps scrolled and blended by the game, so
    // the G-buffer's one colour map showed the wrong image. They glow: the final pass keeps the game's own, animated pixel.
    if (name.find("_screen")!=name.npos && name.find("glass")==name.npos && name.find("broken")==name.npos && name.find("touch")==name.npos &&
        name.find("door")==name.npos && name.find("window")==name.npos && name.find("mesh")==name.npos && name.find("wire")==name.npos && name.find("fly")==name.npos && name.find("net")==name.npos && name.find("projector")==name.npos &&
        name.find("trim")==name.npos && name.find("railing")==name.npos && name.find("_ac_")==name.npos) return 3.5f;
    if (name.find("fluorescent_cover_lit")!=name.npos ||
        name.find("light_fluorescent")!=name.npos ||
        name.find("light_strip")!=name.npos ||
        (name.find("light")!=name.npos && (name.ends_with("_on") || name.ends_with("_on_a"))) ||
        (name.find("/light_")!=name.npos && name.find("_off")==name.npos) ||   // every "light_*" material: lamps, strips, video-wall ads, starfield screens
        name.find("karma_ad_")!=name.npos ||
        (name.ends_with("_unlit") && (name.find("sign")!=name.npos || name.find("display")!=name.npos || name.find("screen")!=name.npos)))                                      // the nightclub's animated advertising walls
        return 3.5f;
    return 0.0f;
}

struct RtDraw { ID3D11ShaderResourceView* srv; UINT first, count; float notSrgb, emission; bool decal; std::uint8_t blend; float matId; ID3D11ShaderResourceView* spec; ID3D11ShaderResourceView* bump; bool pane; float cutout; std::size_t led; bool patioStone; UINT videoFirst; bool manual; char layerMode; std::string_view materialName; std::string lookKey; };
ID3D11PixelShader* rtGbGlassPS = nullptr;
ID3D11Texture2D *rtGbGlassTex = nullptr, *rtGbGlassColourTex = nullptr; ID3D11RenderTargetView *rtGbGlassRTV = nullptr, *rtGbGlassColourRTV = nullptr; ID3D11ShaderResourceView *rtGbGlassSRV = nullptr, *rtGbGlassColourSRV = nullptr;
ID3D11Texture2D* rtGbBumpTex = nullptr; ID3D11RenderTargetView* rtGbBumpRTV = nullptr; ID3D11ShaderResourceView* rtGbBumpSRV = nullptr;   // RT3: normal-map detail (world space, added to the surface normal)
std::map<int, ID3D11BlendState*> rtGbDecalBlends;   // one per distinct decal blend mode (source | destination << 4 nibbles) and emissive flag (+256)
ID3D11BlendState* RtDecalBlendState(std::uint8_t bits, bool emissive)
{
    const int key = bits | (emissive ? 256 : 0);
    if (auto it = rtGbDecalBlends.find(key); it != rtGbDecalBlends.end()) return it->second;
    auto map = [](unsigned v) {
        switch (v) { case 1: return D3D11_BLEND_ZERO; case 2: return D3D11_BLEND_ONE; case 3: return D3D11_BLEND_SRC_COLOR; case 4: return D3D11_BLEND_INV_SRC_COLOR;
            case 5: return D3D11_BLEND_SRC_ALPHA; case 6: return D3D11_BLEND_INV_SRC_ALPHA; case 7: return D3D11_BLEND_DEST_ALPHA; case 8: return D3D11_BLEND_INV_DEST_ALPHA;
            case 9: return D3D11_BLEND_DEST_COLOR; case 10: return D3D11_BLEND_INV_DEST_COLOR; default: return D3D11_BLEND_ONE; }
    };
    D3D11_BLEND_DESC bl{}; bl.IndependentBlendEnable = TRUE;
    bl.RenderTarget[0].BlendEnable = TRUE; bl.RenderTarget[0].SrcBlend = map(bits & 15u); bl.RenderTarget[0].DestBlend = map(bits >> 4); bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    bl.RenderTarget[1].RenderTargetWriteMask = 0;
    bl.RenderTarget[2].RenderTargetWriteMask = emissive ? D3D11_COLOR_WRITE_ENABLE_ALPHA : 0;   // emissive decals mark props.w (replace, no blend)
    ID3D11BlendState* state = nullptr; device->CreateBlendState(&bl, &state);
    rtGbDecalBlends[key] = state; return state;
}
// Decal materials (camera region 1 or 4) are overlays on surfaces; region 10 / caulk is invisible shadow geometry.
ID3D11BlendState* rtGbDecalBlend = nullptr; ID3D11DepthStencilState* rtGbDecalDepth = nullptr; ID3D11RasterizerState* rtGbDecalRaster = nullptr;

// The scene the rays see: every captured triangle except decals (they are overlays, not geometry). Used for the in-game BVH and the helper export.
struct RtCompact { std::vector<glm::vec3> soup; std::vector<float> triMat, emission; std::vector<glm::vec2> uvs; std::vector<std::uint32_t> normals; };
// Per material range: 1 where the user made the surface glass (map materials tab, opacity set). Built on the game's thread
// (the looks are not locked), then handed to the scene build. Such ranges leave the solid scene, so sun, lamps and bounce
// light pass through, and join the glass the helper mirrors.
std::vector<char> RtSeeThroughRanges(const std::shared_ptr<const LabGeometry>& mesh)
{
    std::vector<char> out(mesh->materialRanges.size(), 0);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const auto& r = mesh->materialRanges[i];
        if (RtIsDecal(r) || RtIsInvisible(r)) continue;
        const auto* look = FindRtWorldLook(RtWorldLookKey(r, mesh->world));
        out[i] = look && look->opacity >= 0;
    }
    return out;
}
// Surfaces a mirror ray starts from but never hits (glass panes, water): the helper traces them separately.
std::vector<glm::vec3> RtMirrorSurfaces(const std::shared_ptr<const LabGeometry>& mesh, const std::vector<char>& seeThrough = {})
{
    std::vector<glm::vec3> out;
    for (std::size_t ri = 0; ri < mesh->materialRanges.size(); ++ri) {
        const auto& r = mesh->materialRanges[ri];
        const bool madeGlass = ri < seeThrough.size() && seeThrough[ri];
        if (!(madeGlass || RtIsWater(r) || (RtIsGlass(r) && !RtIsGlowOverlay(r)))) continue;
        for (std::size_t i = r.first; i + 2 < static_cast<std::size_t>(r.first) + r.count && i + 2 < mesh->triangles.size(); i += 3) out.insert(out.end(), {mesh->triangles[i], mesh->triangles[i + 1], mesh->triangles[i + 2]});
    }
    return out;
}
RtCompact RtCompactScene(const std::shared_ptr<const LabGeometry>& mesh, const std::vector<float>& triMat, const std::vector<float>& emission, const std::vector<char>& seeThrough = {}, bool wantNormals = true)
{
    const std::size_t n = mesh->triangles.size() / 3;
    std::vector<char> keep(n, 1);
    for (std::size_t ri = 0; ri < mesh->materialRanges.size(); ++ri) if (const auto& r = mesh->materialRanges[ri]; (RtIsDecal(r) && !RtIsEmissiveDecal(r)) || RtIsPaintedGlow(r) || RtIsGlass(r) || r.cutout > 0 || (ri < seeThrough.size() && seeThrough[ri])) for (std::size_t t = r.first / 3; t < (r.first + r.count) / 3 && t < n; ++t) keep[t] = 0;   // leaf cards would shadow and mirror as solid squares
    RtCompact out; const bool haveUv = mesh->uvs.size() == mesh->triangles.size();
    // Room for exactly what is kept, and no growing: each of these is one large block, and the game's address space is small
    // (the nightclub: 57 MB of positions, 38 MB of texture coordinates, 19 MB of normals, the largest free piece 74 MB). The scene build
    // (BuildRtBvh) does not read the normals, so it asks for none: 19 MB less at the moment the game's memory is tightest.
    std::size_t kept = 0; for (const char k : keep) kept += k ? 1 : 0;
    const bool keepNormals = wantNormals && mesh->normals.size() == mesh->triangles.size();
    out.soup.reserve(kept * 3); out.triMat.reserve(kept); out.emission.reserve(kept); if (haveUv) out.uvs.reserve(kept * 3); if (keepNormals) out.normals.reserve(kept * 3);
    for (std::size_t t = 0; t < n; ++t) {
        if (!keep[t]) continue;
        for (int k = 0; k < 3; ++k) { out.soup.push_back(mesh->triangles[t * 3 + k]); if (haveUv) out.uvs.push_back(mesh->uvs[t * 3 + k]); if (keepNormals) out.normals.push_back(mesh->normals[t * 3 + k]); }
        out.triMat.push_back(triMat[t]); out.emission.push_back(t < emission.size() ? emission[t] : 0.0f);
    }
    return out;
}
std::vector<RtDraw> rtDraws;
ID3D11Buffer* rtGeomVB = nullptr;
std::shared_ptr<const LabGeometry> rtGeomFor;
ID3D11VertexShader* rtGbVS = nullptr; ID3D11PixelShader* rtGbPS = nullptr; ID3D11InputLayout* rtGbLayout = nullptr;
ID3D11Buffer* rtDrawBuffer = nullptr;
ID3D11SamplerState* rtWrapSampler = nullptr; ID3D11DepthStencilState* rtGbDepthState = nullptr; ID3D11DepthStencilState* rtGbOverlayDepth = nullptr; ID3D11RasterizerState* rtGbRaster = nullptr;
ID3D11Texture2D *rtGbAlbedoTex = nullptr, *rtGbNormalTex = nullptr, *rtGbDepthTex = nullptr;
ID3D11RenderTargetView *rtGbAlbedoRTV = nullptr, *rtGbNormalRTV = nullptr; ID3D11DepthStencilView* rtGbDSV = nullptr;
ID3D11ShaderResourceView *rtGbAlbedoSRV = nullptr, *rtGbNormalSRV = nullptr;
UINT rtGbW = 0, rtGbH = 0;
std::string rtGbStatus = "G-buffer idle";
bool rtGbFailed = false;   // the map's vertices could not be made for the G-buffer (rtGbStatus says why): the next frame does not try again for the same map
std::shared_ptr<const LabGeometry> rtGeomFailedFor; std::size_t rtGeomFailedLed = 0; std::uint64_t rtGeomFailedPart = 0;

#include "RtLedVideo.inl"

ID3D11Texture2D* rtLedOverlayTexture = nullptr;
ID3D11RenderTargetView* rtLedOverlayRTV = nullptr;
ID3D11ShaderResourceView* rtLedOverlaySRV = nullptr;
ID3D11PixelShader* rtLedOverlayPS = nullptr;
bool rtLedOverlayReady = false;

void ReleaseRtGBuffer()
{
    SafeRelease(rtGeomVB); rtDraws.clear(); rtGeomFor.reset();
    rtGeomFailedFor.reset(); rtGbFailed = false;
    ReleaseRtLedVideo();
    SafeRelease(rtLedOverlayPS);
    SafeRelease(rtLedOverlayRTV);
    SafeRelease(rtLedOverlaySRV);
    SafeRelease(rtLedOverlayTexture);
    rtLedOverlayReady = false;
    SafeRelease(rtWorldLookSRV); rtWorldLookUploaded = 0;
    SafeRelease(rtGbVS); SafeRelease(rtGbPS); SafeRelease(rtGbLayout); SafeRelease(rtDrawBuffer); SafeRelease(rtActorVB); rtActorVBSize = 0;
    SafeRelease(rtHitTextures); SafeRelease(rtFsVS); SafeRelease(rtAvgPS); SafeRelease(rtAvgSpecPS); SafeRelease(rtMatSRV); SafeRelease(rtMatRTV); SafeRelease(rtMatTex); rtMatTableDirty = !rtMatSrvs.empty();
    SafeRelease(rtWrapSampler); SafeRelease(rtGbDepthState); SafeRelease(rtGbOverlayDepth); SafeRelease(rtGbRaster);
    SafeRelease(rtGbDecalBlend); SafeRelease(rtGbDecalDepth); SafeRelease(rtGbDecalRaster);
    for (auto& [bits, state] : rtGbDecalBlends) SafeRelease(state);
    SafeRelease(rtGbWetBlend[0]); SafeRelease(rtGbWetBlend[1]);
    rtGbDecalBlends.clear();
    SafeRelease(rtGbAlbedoRTV); SafeRelease(rtGbNormalRTV); SafeRelease(rtGbDSV);
    SafeRelease(rtGbAlbedoSRV); SafeRelease(rtGbNormalSRV); SafeRelease(rtGbPropsSRV); SafeRelease(rtGbPropsRTV); SafeRelease(rtGbPropsTex);
    SafeRelease(rtGbBumpSRV); SafeRelease(rtGbBumpRTV); SafeRelease(rtGbBumpTex); SafeRelease(rtGbGlassPS);
    SafeRelease(rtGbGlassSRV); SafeRelease(rtGbGlassRTV); SafeRelease(rtGbGlassTex); SafeRelease(rtGbGlassColourSRV); SafeRelease(rtGbGlassColourRTV); SafeRelease(rtGbGlassColourTex);
    SafeRelease(rtGbAlbedoTex); SafeRelease(rtGbNormalTex); SafeRelease(rtGbDepthTex);
    rtGbW = rtGbH = 0;
}

bool CompileRtPixel(const char* source, std::size_t size, const char* name, const char* entry, ID3D11PixelShader** out);

bool MakeRtGBufferResources(UINT w, UINT h)
{
    if (!rtGbVS) {
        ID3DBlob *vsCode = nullptr, *psCode = nullptr, *errors = nullptr;
        if (FAILED(RtCompile(RT_GBUFFER_SHADER, sizeof(RT_GBUFFER_SHADER) - 1, "RtGBuffer", nullptr, nullptr, "gbVS", "vs_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &vsCode, &errors))) {
            if (errors) { LOG_ERROR("RT G-buffer VS: {}", static_cast<const char*>(errors->GetBufferPointer())); errors->Release(); }
            return false;
        }
        if (FAILED(RtCompile(RT_GBUFFER_SHADER, sizeof(RT_GBUFFER_SHADER) - 1, "RtGBuffer", nullptr, nullptr, "gbPS", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &psCode, &errors))) {
            if (errors) { LOG_ERROR("RT G-buffer PS: {}", static_cast<const char*>(errors->GetBufferPointer())); errors->Release(); }
            vsCode->Release(); return false;
        }
        const D3D11_INPUT_ELEMENT_DESC elements[4] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R10G10B10A2_UNORM, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0}};
        bool ok = SUCCEEDED(device->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &rtGbVS))
            && SUCCEEDED(device->CreatePixelShader(psCode->GetBufferPointer(), psCode->GetBufferSize(), nullptr, &rtGbPS))
            && SUCCEEDED(device->CreateInputLayout(elements, static_cast<UINT>(std::size(elements)), vsCode->GetBufferPointer(), vsCode->GetBufferSize(), &rtGbLayout));
        vsCode->Release(); psCode->Release();
        CompileRtPixel(RT_GBUFFER_SHADER, sizeof(RT_GBUFFER_SHADER)-1, "RtLedOverlay", "ledOverlayPS", &rtLedOverlayPS);
        {
            ID3DBlob *fv = nullptr, *ap = nullptr, *er = nullptr;
            if (SUCCEEDED(RtCompile(RT_GBUFFER_SHADER, sizeof(RT_GBUFFER_SHADER) - 1, "RtGBuffer", nullptr, nullptr, "fsVS", "vs_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &fv, &er))
                && SUCCEEDED(RtCompile(RT_GBUFFER_SHADER, sizeof(RT_GBUFFER_SHADER) - 1, "RtGBuffer", nullptr, nullptr, "avgPS", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &ap, &er))) {
                {   ID3DBlob* gl = nullptr;
                    if (SUCCEEDED(RtCompile(RT_GBUFFER_SHADER, sizeof(RT_GBUFFER_SHADER) - 1, "RtGBuffer", nullptr, nullptr, "glassPS", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &gl, &er))) {
                        device->CreatePixelShader(gl->GetBufferPointer(), gl->GetBufferSize(), nullptr, &rtGbGlassPS); gl->Release();
                    } else if (er) { LOG_ERROR("RT glass shader: {}", static_cast<const char*>(er->GetBufferPointer())); er->Release(); er = nullptr; }
                }
                ID3DBlob* as = nullptr;
                if (SUCCEEDED(RtCompile(RT_GBUFFER_SHADER, sizeof(RT_GBUFFER_SHADER) - 1, "RtGBuffer", nullptr, nullptr, "avgSpecPS", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &as, &er))) {
                    device->CreatePixelShader(as->GetBufferPointer(), as->GetBufferSize(), nullptr, &rtAvgSpecPS); as->Release();
                } else if (er) { LOG_ERROR("RT specular shader: {}", static_cast<const char*>(er->GetBufferPointer())); er->Release(); er = nullptr; }
                ok = ok && SUCCEEDED(device->CreateVertexShader(fv->GetBufferPointer(), fv->GetBufferSize(), nullptr, &rtFsVS))
                    && SUCCEEDED(device->CreatePixelShader(ap->GetBufferPointer(), ap->GetBufferSize(), nullptr, &rtAvgPS));
            } else { ok = false; if (er) { LOG_ERROR("RT material shader: {}", static_cast<const char*>(er->GetBufferPointer())); er->Release(); } }
            if (fv) fv->Release(); if (ap) ap->Release();
        }
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = 96; bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_ANISOTROPIC; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxAnisotropy = 8; sd.MaxLOD = D3D11_FLOAT32_MAX; sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        D3D11_DEPTH_STENCIL_DESC ds{}; ds.DepthEnable = TRUE; ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; ds.DepthFunc = D3D11_COMPARISON_LESS;
        D3D11_RASTERIZER_DESC rs{}; rs.FillMode = D3D11_FILL_SOLID; rs.CullMode = D3D11_CULL_NONE; rs.DepthClipEnable = TRUE;
        // decal pass: alpha-blend colour over what is there, keep the alpha channel (coverage / emission), no normal+distance write, no depth write,
        // depth test LESS_EQUAL with a bias towards the camera because decals sit on the surface they decorate
        D3D11_BLEND_DESC bl{}; bl.IndependentBlendEnable = TRUE;
        bl.RenderTarget[0].BlendEnable = TRUE; bl.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA; bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA; bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        bl.RenderTarget[1].BlendEnable = FALSE; bl.RenderTarget[1].RenderTargetWriteMask = 0; bl.RenderTarget[2].BlendEnable = FALSE; bl.RenderTarget[2].RenderTargetWriteMask = 0;
        D3D11_DEPTH_STENCIL_DESC dds = ds; dds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; dds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        D3D11_RASTERIZER_DESC drs = rs; drs.DepthBias = 0; drs.SlopeScaledDepthBias = -1.5f;   // the constant offset is in gbVS now (scaled with distance)
        ok = ok && SUCCEEDED(device->CreateBuffer(&bd, nullptr, &rtDrawBuffer)) && SUCCEEDED(device->CreateSamplerState(&sd, &rtWrapSampler))
            && SUCCEEDED(device->CreateDepthStencilState(&ds, &rtGbDepthState)) && [&] { D3D11_DEPTH_STENCIL_DESC od = ds; od.DepthFunc = D3D11_COMPARISON_LESS_EQUAL; return SUCCEEDED(device->CreateDepthStencilState(&od, &rtGbOverlayDepth)); }() && SUCCEEDED(device->CreateRasterizerState(&rs, &rtGbRaster))
            && SUCCEEDED(device->CreateBlendState(&bl, &rtGbDecalBlend)) && SUCCEEDED(device->CreateDepthStencilState(&dds, &rtGbDecalDepth)) && SUCCEEDED(device->CreateRasterizerState(&drs, &rtGbDecalRaster));
        if (!ok) { ReleaseRtGBuffer(); return false; }
    }
    if (rtGbAlbedoTex && rtGbW == w && rtGbH == h) return true;
    SafeRelease(rtLedOverlayRTV);
    SafeRelease(rtLedOverlaySRV);
    SafeRelease(rtLedOverlayTexture);
    SafeRelease(rtGbAlbedoRTV); SafeRelease(rtGbNormalRTV); SafeRelease(rtGbDSV); SafeRelease(rtGbAlbedoSRV); SafeRelease(rtGbNormalSRV); SafeRelease(rtGbPropsSRV); SafeRelease(rtGbPropsRTV); SafeRelease(rtGbPropsTex);
    SafeRelease(rtGbAlbedoTex); SafeRelease(rtGbNormalTex); SafeRelease(rtGbDepthTex);
    D3D11_TEXTURE2D_DESC td{}; td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    bool ok = SUCCEEDED(device->CreateTexture2D(&td, nullptr, &rtGbAlbedoTex)) && SUCCEEDED(device->CreateTexture2D(&td, nullptr, &rtGbNormalTex))
        && SUCCEEDED(device->CreateRenderTargetView(rtGbAlbedoTex, nullptr, &rtGbAlbedoRTV)) && SUCCEEDED(device->CreateRenderTargetView(rtGbNormalTex, nullptr, &rtGbNormalRTV))
        && SUCCEEDED(device->CreateShaderResourceView(rtGbAlbedoTex, nullptr, &rtGbAlbedoSRV)) && SUCCEEDED(device->CreateShaderResourceView(rtGbNormalTex, nullptr, &rtGbNormalSRV));
    { D3D11_TEXTURE2D_DESC pd = td; pd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;   // RT2: reflection mask, roughness, wetness (8 bit is plenty)
      ok = ok && SUCCEEDED(device->CreateTexture2D(&pd, nullptr, &rtGbPropsTex)) && SUCCEEDED(device->CreateRenderTargetView(rtGbPropsTex, nullptr, &rtGbPropsRTV)) && SUCCEEDED(device->CreateShaderResourceView(rtGbPropsTex, nullptr, &rtGbPropsSRV)); }
    { SafeRelease(rtGbBumpSRV); SafeRelease(rtGbBumpRTV); SafeRelease(rtGbBumpTex);
      D3D11_TEXTURE2D_DESC nd = td; nd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
      ok = ok && SUCCEEDED(device->CreateTexture2D(&nd, nullptr, &rtGbBumpTex)) && SUCCEEDED(device->CreateRenderTargetView(rtGbBumpTex, nullptr, &rtGbBumpRTV)) && SUCCEEDED(device->CreateShaderResourceView(rtGbBumpTex, nullptr, &rtGbBumpSRV));
      SafeRelease(rtGbGlassSRV); SafeRelease(rtGbGlassRTV); SafeRelease(rtGbGlassTex); SafeRelease(rtGbGlassColourSRV); SafeRelease(rtGbGlassColourRTV); SafeRelease(rtGbGlassColourTex);
      ok = ok && SUCCEEDED(device->CreateTexture2D(&nd, nullptr, &rtGbGlassTex)) && SUCCEEDED(device->CreateRenderTargetView(rtGbGlassTex, nullptr, &rtGbGlassRTV)) && SUCCEEDED(device->CreateShaderResourceView(rtGbGlassTex, nullptr, &rtGbGlassSRV))
          && SUCCEEDED(device->CreateTexture2D(&nd, nullptr, &rtGbGlassColourTex)) && SUCCEEDED(device->CreateRenderTargetView(rtGbGlassColourTex, nullptr, &rtGbGlassColourRTV)) && SUCCEEDED(device->CreateShaderResourceView(rtGbGlassColourTex, nullptr, &rtGbGlassColourSRV)); }
    td.Format = DXGI_FORMAT_D32_FLOAT; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ok = ok && SUCCEEDED(device->CreateTexture2D(&td, nullptr, &rtGbDepthTex)) && SUCCEEDED(device->CreateDepthStencilView(rtGbDepthTex, nullptr, &rtGbDSV));
    if (!ok) { SafeRelease(rtGbAlbedoRTV); SafeRelease(rtGbNormalRTV); SafeRelease(rtGbDSV); SafeRelease(rtGbAlbedoSRV); SafeRelease(rtGbNormalSRV); SafeRelease(rtGbAlbedoTex); SafeRelease(rtGbNormalTex); SafeRelease(rtGbDepthTex); return false; }
    rtGbW = w; rtGbH = h; return true;
}

// The map's vertices go to the video card in pieces. The whole map as one array is 165 MB on the nightclub: more than the
// largest free piece of the 32-bit game's address space (74 MB there), so the single array could never be made.
struct RtVertexSink
{
    static constexpr std::size_t STRIDE = 7 * sizeof(float);   // position, UV, packed normal, layer weight
    static constexpr std::size_t PIECE = 262144;               // vertices per piece: 7 MB
    ID3D11Buffer* buffer = nullptr;
    std::vector<float> piece;
    std::size_t sent = 0, capacity = 0;   // vertices already in the buffer, and the room it has
    std::size_t Count() const { return sent + piece.size() / 7; }
    void Push(float a, float b, float c, float d, float e, float f, float g)
    {
        if (piece.empty()) piece.reserve(PIECE * 7);
        piece.insert(piece.end(), {a, b, c, d, e, f, g});
        if (piece.size() >= PIECE * 7) Flush();
    }
    void Flush()
    {
        if (piece.empty()) return;
        const std::size_t vertices = piece.size() / 7;
        if (buffer && sent + vertices <= capacity) {
            const D3D11_BOX box{static_cast<UINT>(sent * STRIDE), 0, 0, static_cast<UINT>((sent + vertices) * STRIDE), 1, 1};
            context->UpdateSubresource(buffer, 0, &box, piece.data(), 0, 0);
        }
        sent += vertices;
        piece.clear();
    }
};

// Interleaved (position, uv) vertices ordered by colour texture, so one draw covers every surface that shares a texture view.
bool UploadRtGeometryNow(const std::shared_ptr<const LabGeometry>& mesh)
{
    static std::uint64_t partRevision = 0;
    LoadRtWorldLooks();
    if (rtGeomFor == mesh && rtGeomVB && rtLedGeometryRevision == rtLedRevision && partRevision == rtWorldPartRevision) return true;
    SafeRelease(rtGeomVB); rtDraws.clear(); rtGeomFor.reset();
    if (!mesh || mesh->triangles.empty()) return false;
    ReleaseRtLedVideo();
    LoadRtLedBindings();
    const bool haveUv = mesh->uvs.size() == mesh->triangles.size();
    std::map<std::tuple<int,int,void*,float,void*,void*,float,std::size_t,bool,char,std::string_view,std::string>, std::vector<std::size_t>> groups;   // (pass, ordered blend, texture, emission, specular map, normal map, cutout)
    std::map<std::string, std::size_t> videoGroups;
    for (std::size_t r = 0; r < mesh->materialRanges.size(); ++r) {
        const auto& range = mesh->materialRanges[r];
        if (RtIsInvisible(range)) continue;
        if (RtIsPaintedGlow(range)) {   // the wall under it shows its own colour and the traced light
            static std::set<std::string> told;
            if (told.insert(range.material).second) LOG_INFO("RT: painted glow left out: {}", range.material);
            continue;
        }
        const bool decal = RtIsDecal(range);
        int pass = decal ? 1 : (RtIsGlassPane(range) ? 2 : 0);
        const int layer = decal ? (range.layerOrder ? range.layerOrder : 256) : 0;
        const int orderedBlend = decal ? layer * 256 + range.blend : 0;   // composite material layers in shader order before standalone decals
        std::size_t player = 0;
        if (auto panel = RtLedDescribe(*mesh, range)) {
            auto binding = RtLedGetBinding(*panel);
            if (!binding.asset.empty()) {
                auto [group, inserted] = videoGroups.try_emplace(panel->key, r + 1);
                player = group->second;
                if (panel->translucent) pass = -1; // win equal-depth ties with the stock scanline mesh
                if (inserted) {
                    auto& instance = rtLedPlayers[player];
                    instance.panel = std::move(*panel);
                    instance.binding = std::move(binding);
                }
            }
        }
        groups[{pass, orderedBlend, range.colorSrv, RtRangeEmission(range), decal ? nullptr : range.specSrv, decal ? nullptr : range.normalSrv, range.cutout, player, RtIsPatioStone(range.material), range.layerMode, range.material, RtWorldLookKey(range, mesh->world)}].push_back(r);
    }
    const bool haveNormals = mesh->normals.size() == mesh->triangles.size();
    // How many vertices there will be: every range once, again for a video's own copy, and the screens of the LED editor.
    std::size_t capacity = 6 * (rtLedTalentScreens.size() + rtLedManualScreens.size());
    for (const auto& [material, ranges] : groups) {
        std::size_t part = 0;
        for (const auto r : ranges) part += mesh->materialRanges[r].count;
        capacity += part;
        if (const auto player = std::get<7>(material); player && rtLedPlayers.at(player).panel.remapCurve) capacity += part;
    }
    RtVertexSink sink;
    sink.capacity = capacity;
    {
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = static_cast<UINT>(std::max<std::size_t>(capacity, 1) * RtVertexSink::STRIDE); bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        if (static_cast<std::uint64_t>(capacity) * RtVertexSink::STRIDE > 0x7fffffffull || FAILED(device->CreateBuffer(&bd, nullptr, &rtGeomVB))) {
            rtGbStatus = std::format("G-buffer geometry: the video card could not make room for {} vertices ({} MB)", capacity, capacity * RtVertexSink::STRIDE >> 20);
            LOG_ERROR("RT {}", rtGbStatus);
            rtDraws.clear(); SafeRelease(rtGeomVB); return false;
        }
        sink.buffer = rtGeomVB;
    }
    std::map<void*, int> matIds; for (std::size_t i = 0; i < rtMatSrvs.size(); ++i) matIds[rtMatSrvs[i]] = static_cast<int>(i);
    auto matIdOf = [&](ID3D11ShaderResourceView* s) { auto it = matIds.find(s); return it == matIds.end() ? 0.0f : static_cast<float>(it->second); };
    unsigned withTexture = 0, withoutTexture = 0;
    auto append = [&](const std::vector<std::size_t>& ranges, const RtLedPanel* remapped) {
        for (auto r : ranges) {
            const auto& range = mesh->materialRanges[r];
            for (std::uint32_t i = range.first; i < range.first + range.count; ++i) {
                const auto& p = mesh->triangles[i];
                const glm::vec2 uv = remapped ? remapped->Uv(p) : (haveUv ? mesh->uvs[i] : glm::vec2(0));
                float normal; const std::uint32_t packed = haveNormals ? mesh->normals[i] : 512u | (512u << 10) | (512u << 20); std::memcpy(&normal, &packed, 4);
                const float weight=range.layerMode ? mesh->layerWeights[range.layerWeightStart+i-range.first]/255.0f : 1.0f;
                sink.Push(p.x, p.y, p.z, uv.x, uv.y, normal, weight);
            }
        }
    };
    for (auto& [material, ranges] : groups) {
        const UINT first = static_cast<UINT>(sink.Count());
        append(ranges, nullptr);
        const UINT count = static_cast<UINT>(sink.Count()) - first;
        UINT videoFirst = first;
        if (const auto player = std::get<7>(material); player && rtLedPlayers.at(player).panel.remapCurve) {
            videoFirst = static_cast<UINT>(sink.Count());
            append(ranges, &rtLedPlayers.at(player).panel);
        }
        float notSrgb = 0;
        auto* srv = static_cast<ID3D11ShaderResourceView*>(std::get<2>(material));
        if (srv) {
            D3D11_SHADER_RESOURCE_VIEW_DESC d{}; srv->GetDesc(&d);
            const auto f = d.Format;
            const bool srgb = f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_BC1_UNORM_SRGB || f == DXGI_FORMAT_BC2_UNORM_SRGB || f == DXGI_FORMAT_BC3_UNORM_SRGB
                || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB || f == DXGI_FORMAT_BC7_UNORM_SRGB;
            notSrgb = srgb ? 0.0f : 1.0f; withTexture += count / 3;
        } else withoutTexture += count / 3;
        rtDraws.push_back({srv, first, count, notSrgb, std::get<3>(material), std::get<0>(material) == 1, static_cast<std::uint8_t>(std::get<1>(material) & 0xff), matIdOf(srv),
            static_cast<ID3D11ShaderResourceView*>(std::get<4>(material)), static_cast<ID3D11ShaderResourceView*>(std::get<5>(material)), std::get<0>(material) == 2, std::get<6>(material), std::get<7>(material), std::get<8>(material), videoFirst, false, std::get<9>(material), std::get<10>(material), std::get<11>(material)});
    }
    {
        const auto demo = Mod::GetGameInterface()->GetDemoInfo().name;
        std::size_t id = mesh->materialRanges.size();
        for (const auto* areas : {&rtLedTalentScreens, static_cast<const decltype(rtLedManualScreens)*>(&rtLedManualScreens)})
        for (const auto& [key, area] : *areas) {
            if (!RtLedAreaMatches(area,demo,areas == &rtLedTalentScreens)) continue;
            auto panel = RtLedManualPanel(key,area);
            auto binding = RtLedGetBinding(panel);
            if (binding.asset.empty()) continue;
            const glm::vec3 bottomRight = area.topRight + area.bottomLeft - area.topLeft;
            const glm::vec3 points[6] = {area.topLeft, area.bottomLeft, area.topRight,
                area.topRight, area.bottomLeft, bottomRight};
            const auto first = static_cast<UINT>(sink.Count());
            for (const auto p : points) sink.Push(p.x,p.y,p.z,0,0,0,1);
            auto& instance = rtLedPlayers[++id];
            instance.panel = std::move(panel);
            instance.binding = std::move(binding);
            RtDraw draw{};
            draw.first = draw.videoFirst = first;
            draw.count = 6;
            draw.led = id;
            draw.manual = true;
            rtDraws.insert(rtDraws.begin(),draw);
        }
    }
    sink.Flush();
    if (sink.sent > sink.capacity) {   // more vertices than were counted: the buffer would be missing the end of the map
        rtGbStatus = std::format("G-buffer geometry: {} vertices were made, {} counted", sink.sent, sink.capacity);
        LOG_ERROR("RT {}", rtGbStatus);
        rtDraws.clear(); SafeRelease(rtGeomVB); return false;
    }
    rtGeomFor = mesh;
    rtLedGeometryRevision = rtLedRevision;
    partRevision = rtWorldPartRevision;
    rtGbStatus = std::format("G-buffer geometry: {} draws, {} triangles textured, {} untextured, uv {}", rtDraws.size(), withTexture, withoutTexture, haveUv ? "yes" : "NO");
    LOG_INFO("{}", rtGbStatus);
    return true;
}

// The upload above, that does not start again every frame for a map it could not make (the failed upload took 140 ms each
// time, 7 times a second, on the nightclub). The map, the surfaces or the LED screens changing, or the ray tracing being
// switched on again, make it try anew.
bool UploadRtGeometry(const std::shared_ptr<const LabGeometry>& mesh)
{
    if (mesh && rtGeomFailedFor == mesh && rtGeomFailedLed == rtLedRevision && rtGeomFailedPart == rtWorldPartRevision) return false;
    bool ok = false;
    try { ok = UploadRtGeometryNow(mesh); }
    catch (const std::bad_alloc&) {
        rtGbStatus = std::format("G-buffer geometry: the game ran out of memory ({} triangles)", mesh ? mesh->triangles.size() / 3 : 0);
        LOG_ERROR("RT {}", rtGbStatus);
    }
    if (ok) { rtGbFailed = false; rtGeomFailedFor.reset(); return true; }
    if (mesh && !mesh->triangles.empty()) {
        SafeRelease(rtGeomVB); rtDraws.clear(); rtGeomFor.reset();
        rtGbFailed = true; rtGeomFailedFor = mesh; rtGeomFailedLed = rtLedRevision; rtGeomFailedPart = rtWorldPartRevision;
    }
    return false;
}

// One texel per material: its average colour (smallest mip of the colour map). Rebuilt when the map's geometry changes.
void BuildRtMaterialTable()
{
    if (!rtMatTableDirty || rtMatSrvs.empty() || !rtFsVS || !rtAvgPS) return;
    SafeRelease(rtMatSRV); SafeRelease(rtMatRTV); SafeRelease(rtMatTex);
    D3D11_TEXTURE2D_DESC td{}; td.Width = static_cast<UINT>(rtMatSrvs.size()); td.Height = 3; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &rtMatTex)) || FAILED(device->CreateRenderTargetView(rtMatTex, nullptr, &rtMatRTV)) || FAILED(device->CreateShaderResourceView(rtMatTex, nullptr, &rtMatSRV))) {
        SafeRelease(rtMatSRV); SafeRelease(rtMatRTV); SafeRelease(rtMatTex); return;
    }
    context->OMSetRenderTargets(1, &rtMatRTV, nullptr);
    SetOpaqueBlending(nullptr, nullptr); context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff);
    context->OMSetDepthStencilState(rtGbDepthState, 0); context->RSSetState(rtGbRaster);
    context->IASetInputLayout(nullptr); context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(rtFsVS, nullptr, 0); context->PSSetShader(rtAvgPS, nullptr, 0);
    context->PSSetConstantBuffers(2, 1, &rtDrawBuffer); context->PSSetSamplers(2, 1, &rtWrapSampler);
    for (std::size_t i = 0; i < rtMatSrvs.size(); ++i) {
        auto* srv = static_cast<ID3D11ShaderResourceView*>(rtMatSrvs[i]);
        D3D11_MAPPED_SUBRESOURCE m{}; if (FAILED(context->Map(rtDrawBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) continue;
        const glm::vec4 info(srv && !RtSrvIsSrgb(srv) ? 1.0f : 0.0f, srv ? 1.0f : 0.0f, 0, 0); std::memcpy(m.pData, &info, 16); context->Unmap(rtDrawBuffer, 0);
        D3D11_VIEWPORT vp{static_cast<float>(i), 0, 1, 1, 0, 1}; context->RSSetViewports(1, &vp);
        context->PSSetShaderResources(0, 1, &srv); context->Draw(3, 0);
    }
    // row 1: the specular map averages (F0 colour, gloss); materials without one get the shader's plastic-like default
    if (rtAvgSpecPS) {
        context->PSSetShader(rtAvgSpecPS, nullptr, 0);
        for (std::size_t i = 0; i < rtMatSrvs.size(); ++i) {
            auto* srv = i < rtMatSpecSrvs.size() ? static_cast<ID3D11ShaderResourceView*>(rtMatSpecSrvs[i]) : nullptr;
            D3D11_MAPPED_SUBRESOURCE m{}; if (FAILED(context->Map(rtDrawBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) continue;
            const glm::vec4 info[2] = {glm::vec4(srv && !RtSrvIsSrgb(srv) ? 1.0f : 0.0f, srv ? 1.0f : 0.0f, 0, 0), glm::vec4(0)}; std::memcpy(m.pData, info, 32); context->Unmap(rtDrawBuffer, 0);
            D3D11_VIEWPORT vp{static_cast<float>(i), 1, 1, 1, 0, 1}; context->RSSetViewports(1, &vp);
            context->PSSetShaderResources(0, 1, &srv); context->Draw(3, 0);
        }
    }
    ID3D11ShaderResourceView* none = nullptr; context->PSSetShaderResources(0, 1, &none);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    {   // row 2: name rules, written from the CPU (floor, cap, roughness bias, wetness per material id)
        std::vector<std::uint16_t> rules(rtMatSrvs.size() * 4);
        for (std::size_t i = 0; i < rtMatSrvs.size(); ++i) {
            const glm::vec4 r = RtMaterialRule(i < rtMatNames.size() ? rtMatNames[i] : std::string());
            for (int k = 0; k < 4; ++k) rules[i * 4 + k] = HdrImage::ToHalf(r[k]);
        }
        const D3D11_BOX box{0, 2, 0, static_cast<UINT>(rtMatSrvs.size()), 3, 1};
        context->UpdateSubresource(rtMatTex, 0, &box, rules.data(), static_cast<UINT>(rtMatSrvs.size() * 8), 0);
    }
    // Resample material color maps into a linear texture array for off-screen hits.
    SafeRelease(rtHitTextures);
    ID3D11Texture2D* hitTexture = nullptr;
    td.Width = td.Height = 128;
    td.MipLevels = 8;
    td.ArraySize = static_cast<UINT>(std::min<std::size_t>(rtMatSrvs.size(), D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION));
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    const auto makeHitArray = [&] {
        if (SUCCEEDED(device->CreateTexture2D(&td, nullptr, &hitTexture)) &&
            SUCCEEDED(device->CreateShaderResourceView(hitTexture, nullptr, &rtHitTextures))) return true;
        SafeRelease(rtHitTextures);
        SafeRelease(hitTexture);
        return false;
    };
    if (!makeHitArray() && td.ArraySize > 512) {
        LOG_WARN("RT reflection textures: {} slices unavailable, retrying with 512", td.ArraySize);
        td.ArraySize = 512;
        makeHitArray();
    }
    if (rtHitTextures) {
        D3D11_VIEWPORT hitViewport{0, 0, 128, 128, 0, 1};
        context->RSSetViewports(1, &hitViewport);
        for (UINT i = 0; i < td.ArraySize; ++i) {
            D3D11_RENDER_TARGET_VIEW_DESC slice{};
            slice.Format = td.Format;
            slice.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            slice.Texture2DArray.FirstArraySlice = i;
            slice.Texture2DArray.ArraySize = 1;
            ID3D11RenderTargetView* target = nullptr;
            if (FAILED(device->CreateRenderTargetView(hitTexture, &slice, &target))) {
                SafeRelease(rtHitTextures);
                break;
            }
            const float clear[4]{};
            context->ClearRenderTargetView(target, clear);
            auto* srv = static_cast<ID3D11ShaderResourceView*>(rtMatSrvs[i]);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (srv && SUCCEEDED(context->Map(rtDrawBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                const glm::vec4 info(!RtSrvIsSrgb(srv), 1, 1, 0);
                std::memcpy(mapped.pData, &info, sizeof(info));
                context->Unmap(rtDrawBuffer, 0);
                context->OMSetRenderTargets(1, &target, nullptr);
                context->PSSetShaderResources(0, 1, &srv);
                context->Draw(3, 0);
            }
            SafeRelease(target);
        }
        context->PSSetShaderResources(0, 1, &none);
        context->OMSetRenderTargets(0, nullptr, nullptr);
        if (rtHitTextures) {
            context->GenerateMips(rtHitTextures);
            LOG_INFO("RT reflection textures: {} slices at {}x{}", td.ArraySize, td.Width, td.Height);
        }
    }
    SafeRelease(hitTexture);
    rtMatTableDirty = false;
    LOG_INFO("RT material table: {} materials", rtMatSrvs.size());
}

// Draws the G-buffer. Returns true when the targets hold this frame's data.
void DrawRtLedOverlays(UINT w, UINT h)
{
    rtLedOverlayReady = false;
    if (!rtLedOverlayPS || std::none_of(rtLedPlayers.begin(), rtLedPlayers.end(), [](const auto& entry) {
        return entry.second.active && entry.second.panel.translucent;
    })) return;
    if (!rtLedOverlayRTV) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&td, nullptr, &rtLedOverlayTexture)) ||
            FAILED(device->CreateShaderResourceView(rtLedOverlayTexture, nullptr, &rtLedOverlaySRV)) ||
            FAILED(device->CreateRenderTargetView(rtLedOverlayTexture, nullptr, &rtLedOverlayRTV))) {
            SafeRelease(rtLedOverlayRTV);
            SafeRelease(rtLedOverlaySRV);
            SafeRelease(rtLedOverlayTexture);
            return;
        }
    }
    // Keep the replacement separate from the native ads and scanline geometry.
    // Native depth is used later for scene occlusion, while this depth buffer sorts the replacement screens.
    const float clear[4]{};
    context->ClearRenderTargetView(rtLedOverlayRTV, clear);
    context->ClearDepthStencilView(rtGbDSV, D3D11_CLEAR_DEPTH, 1, 0);
    context->OMSetRenderTargets(1, &rtLedOverlayRTV, rtGbDSV);
    context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff);
    context->OMSetDepthStencilState(rtGbDepthState, 0);
    context->RSSetState(rtGbRaster);
    context->PSSetShader(rtLedOverlayPS, nullptr, 0);
    for (const auto& d : rtDraws) {
        if (!d.led) continue;
        const auto& player = rtLedPlayers.at(d.led);
        if (!player.active || !player.panel.translucent) continue;
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(context->Map(rtDrawBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) continue;
        const glm::vec4 draw[5] = {glm::vec4(player.panel.aspect*66,0,0,0), {}, {}, player.panel.u, player.panel.v};
        std::memcpy(map.pData, draw, sizeof(draw));
        context->Unmap(rtDrawBuffer, 0);
        auto* srv = player.view.Get();
        context->PSSetShaderResources(0, 1, &srv);
        context->Draw(d.count, d.videoFirst);
    }
    rtLedOverlayReady = true;
}

// Players and weapons into the G-buffer, with their own textures: lit, shadowed and reflective like the map, and their
// edges are the game's edges. Depth tested against the map already drawn.
void DrawRtActorsGBuffer(bool panes = false)
{
    if (rtActorFrame.vertices.empty()) return;
    const std::size_t bytes = rtActorFrame.vertices.size() * sizeof(RtActorVertex);
    static unsigned uploaded = 0;
    if (!rtActorVB || rtActorVBSize < bytes) {
        SafeRelease(rtActorVB); rtActorVBSize = bytes + bytes / 4;
        D3D11_BUFFER_DESC bd{}; bd.ByteWidth = static_cast<UINT>(rtActorVBSize); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&bd, nullptr, &rtActorVB))) { rtActorVBSize = 0; return; }
        uploaded = 0;
    }
    if (uploaded != rtActorStamp) {
        D3D11_MAPPED_SUBRESOURCE m{}; if (FAILED(context->Map(rtActorVB, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        std::memcpy(m.pData, rtActorFrame.vertices.data(), bytes); context->Unmap(rtActorVB, 0); uploaded = rtActorStamp;
    }
    const UINT stride = sizeof(RtActorVertex), offset = 0; context->IASetVertexBuffers(0, 1, &rtActorVB, &stride, &offset);
    context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff); context->OMSetDepthStencilState(rtGbDepthState, 0); context->RSSetState(rtGbRaster);
    for (int round = 0; round < 2; ++round) {
    if (round == 1) { if (panes) break; context->OMSetDepthStencilState(rtGbOverlayDepth ? rtGbOverlayDepth : rtGbDepthState, 0); }   // overlays last, on the bodies they decorate
    for (const auto& d : rtActorFrame.draws) {
        if (d.overlay != (round == 1)) continue;
        const RtActorLook* look = rtSettings.actorMaterials ? RtActorLookOf(d.slot) : nullptr;
        // A blended lens or eye layer is a pane of its own: it used to be skipped in both passes unless the user had set an
        // opacity, so tinted glasses and the eyes' shadow and wet layers vanished under the traced picture.
        const bool isPane = d.nativePane || RtActorPaneOverride(d, look);
        if (isPane != panes) continue;
        D3D11_MAPPED_SUBRESOURCE m{}; if (FAILED(context->Map(rtDrawBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) continue;
        const float specMode = d.spec ? (RtSrvIsSrgb(d.spec) ? 1.0f : 2.0f) : 0.0f, bumpMode = d.bump ? (RtSrvIsSrgb(d.bump) ? 2.0f : 1.0f) : 0.0f;
        const int kind = d.overlay ? 0 : (rtSettings.actorMaterials ? (look && look->kind ? look->kind : d.kind) : 0);
        // with a kind, pomRelief carries the user's roughness and reflectance (-1: from the specular map)
        const glm::vec4 own = kind ? glm::vec4(look ? look->roughness : -1.0f, look ? look->reflectance : -1.0f, 0.0f, 0.0f) : d.rule;
        const glm::vec4 info[6] = {glm::vec4(d.colour && !RtSrvIsSrgb(d.colour) ? 1.0f : 0.0f, d.colour ? 1.0f : 0.0f, 0.0f, d.overlay ? (d.overlayCut > 0 ? -0.27f : -0.3f) : (d.gameColour ? -0.025f : 0.0f)), glm::vec4(rtSettings.specularAA ? 32.0f : 0.0f, -1.0f, specMode, bumpMode),
                                   glm::vec4(rtSettings.normalStrength * (look ? look->relief : 1.0f), rtSettings.normalFlip ? -1.0f : 1.0f, d.overlay ? d.overlayCut : 0.0f, 0.0f), own,
                                   glm::vec4(static_cast<float>(kind), d.occlusion ? 1.0f : 0.0f, static_cast<float>(d.slot), 0.0f), glm::vec4(panes ? 512 + d.slot : 0, 0, 0, 0)};
        std::memcpy(m.pData, info, sizeof(info)); context->Unmap(rtDrawBuffer, 0);
        context->PSSetShaderResources(0, 1, &d.colour);
        ID3D11ShaderResourceView* extra[3] = {d.spec, d.bump, d.occlusion}; context->PSSetShaderResources(3, 3, extra);
        context->Draw(d.count, d.first);
    }
    }
    context->OMSetDepthStencilState(rtGbDepthState, 0);
    context->IASetVertexBuffers(0, 1, &rtGeomVB, &stride, &offset);   // the map's vertices have the actors' layout: the glass panes draw next
}
bool DrawRtGBuffer(UINT w, UINT h)
{
    std::shared_ptr<const LabGeometry> mesh; { std::lock_guard lock(labMutex); mesh = labGeometry; }
    if (!MakeRtGBufferResources(w, h) || !UploadRtGeometry(mesh)) return false;
    UploadRtWorldLooks();
    ContextState state; state.Save();
    ID3D11Buffer *oldVB = nullptr, *oldCB2 = nullptr, *oldVS0 = nullptr, *oldVS2 = nullptr; ID3D11SamplerState* oldS2 = nullptr; UINT oldStride = 0, oldOffset = 0;
    context->VSGetConstantBuffers(0, 1, &oldVS0); context->VSGetConstantBuffers(2, 1, &oldVS2); context->PSGetSamplers(2, 1, &oldS2);
    context->IAGetVertexBuffers(0, 1, &oldVB, &oldStride, &oldOffset); context->PSGetConstantBuffers(2, 1, &oldCB2);
    if (rtSettings.gbSkip & 4) { state.Restore(); SafeRelease(oldVB); SafeRelease(oldCB2); SafeRelease(oldVS0); SafeRelease(oldVS2); SafeRelease(oldS2); return true; }
    BuildRtMaterialTable();
    const float clear[4]{}; if (!(rtSettings.gbSkip & 1)) { context->ClearRenderTargetView(rtGbAlbedoRTV, clear); context->ClearRenderTargetView(rtGbNormalRTV, clear); if (rtGbPropsRTV) context->ClearRenderTargetView(rtGbPropsRTV, clear); if (rtGbBumpRTV) context->ClearRenderTargetView(rtGbBumpRTV, clear); }
    context->ClearDepthStencilView(rtGbDSV, D3D11_CLEAR_DEPTH, 1.0f, 0);
    ID3D11RenderTargetView* targets[4] = {rtGbAlbedoRTV, rtGbNormalRTV, rtGbPropsRTV, rtGbBumpRTV};
    context->OMSetRenderTargets(4, targets, rtGbDSV);
    context->PSSetShaderResources(1, 1, &rtMatSRV);   // the material table (specular averages + name rules) for the reflectivity outputs
    SetOpaqueBlending(nullptr, nullptr); context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff);
    context->OMSetDepthStencilState(rtGbDepthState, 0); context->RSSetState(rtGbRaster);
    D3D11_VIEWPORT vp{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1}; context->RSSetViewports(1, &vp);
    const UINT stride = sizeof(RtActorVertex), offset = 0; context->IASetVertexBuffers(0, 1, &rtGeomVB, &stride, &offset); context->IASetInputLayout(rtGbLayout);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(rtGbVS, nullptr, 0); context->PSSetShader(rtGbPS, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0); context->HSSetShader(nullptr, nullptr, 0); context->DSSetShader(nullptr, nullptr, 0);
    context->VSSetConstantBuffers(0, 1, &labBuffer); context->PSSetConstantBuffers(0, 1, &labBuffer); context->PSSetConstantBuffers(2, 1, &rtDrawBuffer); context->PSSetSamplers(2, 1, &rtWrapSampler);
    context->VSSetConstantBuffers(2, 1, &rtDrawBuffer);   // gbVS reads drawInfo.z: decals get their distance-scaled offset there
    using AcquireRelief = ID3D11ShaderResourceView* (__cdecl*)(const ID3D11ShaderResourceView*, float*);
    const auto pomModule = GetModuleHandleW(L"POM.Red32n");
    const auto acquireRelief = pomModule ? reinterpret_cast<AcquireRelief>(GetProcAddress(pomModule, "POM_AcquireRelief")) : nullptr;
    if (!rtLedPlayers.empty()) {
        const auto tick = Components::Playback::GetTimelineTick();
        for (auto& [_, player] : rtLedPlayers) UpdateRtLedVideo(player, tick);
    }
    unsigned drawIndex = 0; bool inDecalPass = false;
    if (!(rtSettings.gbSkip & 2)) for (const auto& d : rtDraws) {
        const auto* look = FindRtWorldLook(d.lookKey);
        const bool paneOverride = !d.decal && !d.led && look && look->opacity >= 0;
        if (d.pane || paneOverride || (d.manual && !rtLedPlayers.at(d.led).active)) continue;
        if (d.decal != inDecalPass) {   // opaque groups come first, then the decal groups with their own blend / depth / bias state
            inDecalPass = d.decal;
            if (rtSettings.gbSkip & 32) break;   // debug: opaque only
            if (inDecalPass) { context->OMSetBlendState(rtGbDecalBlend, nullptr, 0xffffffff); context->OMSetDepthStencilState(rtGbDecalDepth, 0); context->RSSetState(rtGbDecalRaster); }
            else { context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff); context->OMSetDepthStencilState(rtGbDepthState, 0); context->RSSetState(rtGbRaster); }
        }
        const int wet = d.decal ? RtWetKind(d.materialName) : 0;
        if (d.decal) context->OMSetBlendState(wet ? RtWetBlendState(wet) : RtDecalBlendState(d.blend, d.emission > 0), nullptr, 0xffffffff);   // this material's own blend mode
        D3D11_MAPPED_SUBRESOURCE m{}; if (FAILED(context->Map(rtDrawBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) continue;
        const float debugMode = d.decal ? -1.0f - static_cast<float>(wet) : ((rtSettings.gbSkip & 8) ? 1.0f : ((rtSettings.gbSkip & 16) ? 2.0f + std::fmod(static_cast<float>(drawIndex) * 0.61803f, 1.0f) * 0.999f : 0.0f));
        ++drawIndex;
        const bool weatheredTrim = !d.decal && static_cast<std::size_t>(d.matId) < rtMatNames.size() &&
                                   RtIsWeatheredChromeTrim(rtMatNames[static_cast<std::size_t>(d.matId)]);
        const float uvMode = static_cast<float>(((rtSettings.gbSkip & 64) ? 1 : 0) | ((rtSettings.gbSkip & 128) ? 2 : 0) |
                                                ((rtSettings.gbSkip & 256) ? 4 : 0) | (d.patioStone ? 8 : 0) |
                                                (weatheredTrim ? 16 : 0) | (rtSettings.specularAA ? 32 : 0));
        float pom[8]{};
        // The boat trim is polished chrome. Keep subtle normal-map detail, but
        // do not turn its colour map into height or parallax on mirror reflections.
        const bool boatChrome = RtBaseMaterial(d.materialName) == "mc/metal_chrome_boat";
        const bool printedArt = d.materialName.find("painting") != std::string_view::npos ||
                                d.materialName.find("poster") != std::string_view::npos;
        auto* pomView = acquireRelief && d.bump && !boatChrome && !printedArt && !d.decal && d.cutout <= 0 && d.emission <= 0
            ? acquireRelief(d.bump, pom) : nullptr;
        auto* bumpView = pomView ? pomView : d.bump;
        const float specMode = d.spec ? (RtSrvIsSrgb(d.spec) ? 1.0f : 2.0f) : 0.0f;
        const float bumpMode = bumpView ? (RtSrvIsSrgb(bumpView) ? 2.0f : 1.0f) : 0.0f;
        const auto id = static_cast<std::size_t>(d.matId);
        const std::string materialName = id < rtMatNames.size() ? rtMatNames[id] : std::string();
        const float detailScale = (printedArt || RtNeedsNativeAlbedo(d.materialName)) ? 0.0f : (boatChrome ? (bumpView ? 0.2f : 0.0f) : RtDetailScale(materialName));
        const float reliefDepth = boatChrome || printedArt || RtNeedsNativeAlbedo(d.materialName) || d.decal ? 0.0f : rtSettings.normalStrength * RtReliefDepth(materialName);
        glm::vec4 info[3] = {glm::vec4(d.notSrgb, d.srv ? 1.0f : 0.0f, debugMode, d.emission), glm::vec4(uvMode, d.matId, specMode, bumpMode),
                                   glm::vec4(rtSettings.normalStrength * detailScale, rtSettings.normalFlip ? -1.0f : 1.0f, d.cutout, reliefDepth)};
        if(d.layerMode) {
            switch(d.layerMode) {
                case 'b': pom[6]=1; break;
                case 'w': pom[6]=2; break;
                case 'm': pom[6]=3; break;
                case 't': pom[6]=4; break;
                case 'a': pom[6]=5; break;
            }
        }
        auto* srv = d.srv;
        UINT first = d.first;
        if (d.led) {
            const auto& player = rtLedPlayers.at(d.led);
            if (player.active) {
                srv = player.view.Get();
                first = d.videoFirst;
                if (player.panel.curve.empty()) {
                    info[2].w = player.panel.translucent ? -3.0f : -1.0f;
                    std::memcpy(pom, &player.panel.u, sizeof(glm::vec4));
                    std::memcpy(pom + 4, &player.panel.v, sizeof(glm::vec4));
                } else {
                    info[2].w = -2.0f;
                    pom[0] = player.panel.aspect;
                }
            }
        }
        std::memcpy(m.pData, info, sizeof(info));
        std::memcpy(static_cast<char*>(m.pData) + sizeof(info), pom, sizeof(pom));
        const glm::vec4 material = look ? glm::vec4(RtWorldLookSlot(d.lookKey), look->roughness, look->metallic, look->ior) : glm::vec4(0);
        std::memcpy(static_cast<char*>(m.pData) + 80, &material, sizeof(material));
        context->Unmap(rtDrawBuffer, 0);
        context->PSSetShaderResources(0, 1, &srv);
        ID3D11ShaderResourceView* extra[2] = {d.spec, bumpView}; context->PSSetShaderResources(3, 2, extra);
        context->Draw(d.count, first);
        SafeRelease(pomView);
    }
    if (rtSettings.actorGBuffer && !(rtSettings.gbSkip & 2)) DrawRtActorsGBuffer();
    if (rtGbGlassRTV && rtGbGlassPS) {   // blended world panes over the finished map: depth tested against it, nothing else touched
        context->ClearRenderTargetView(rtGbGlassRTV, clear); context->ClearRenderTargetView(rtGbGlassColourRTV, clear);
        ID3D11RenderTargetView* panes[4] = {rtGbGlassRTV, rtGbGlassColourRTV, nullptr, nullptr};
        context->OMSetRenderTargets(4, panes, rtGbDSV);
        context->OMSetBlendState(opaqueBlendState, nullptr, 0xffffffff); context->OMSetDepthStencilState(rtGbDepthState, 0); context->RSSetState(rtGbRaster);
        context->PSSetShader(rtGbGlassPS, nullptr, 0);
        for (const auto& d : rtDraws) {
            const auto* look = FindRtWorldLook(d.lookKey);
            if (!d.pane && (d.decal || d.led || !look || look->opacity < 0)) continue;
            D3D11_MAPPED_SUBRESOURCE m{}; if (FAILED(context->Map(rtDrawBuffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) continue;
            const glm::vec4 info[6] = {glm::vec4(d.notSrgb, d.srv ? 1.0f : 0.0f, 0, 0), glm::vec4(0), glm::vec4(0), glm::vec4(0), glm::vec4(0), glm::vec4(RtWorldLookSlot(d.lookKey), 0, 0, 0)};
            std::memcpy(m.pData, info, sizeof(info)); context->Unmap(rtDrawBuffer, 0);
            ID3D11ShaderResourceView* srv = d.srv; context->PSSetShaderResources(0, 1, &srv);
            context->Draw(d.count, d.first);
        }
        if (rtSettings.actorGBuffer && !(rtSettings.gbSkip & 2)) DrawRtActorsGBuffer(true);
    }
    DrawRtLedOverlays(w,h);
    ID3D11ShaderResourceView* none2[5] = {}; context->PSSetShaderResources(0, 5, none2);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    context->IASetVertexBuffers(0, 1, &oldVB, &oldStride, &oldOffset); context->PSSetConstantBuffers(2, 1, &oldCB2);
    context->VSSetConstantBuffers(0, 1, &oldVS0); context->VSSetConstantBuffers(2, 1, &oldVS2); context->PSSetSamplers(2, 1, &oldS2);
    SafeRelease(oldVB); SafeRelease(oldCB2); SafeRelease(oldVS0); SafeRelease(oldVS2); SafeRelease(oldS2);
    state.Restore(); return true;
}
