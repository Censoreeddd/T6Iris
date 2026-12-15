// Included by LightingLab.inl after RtScene.inl.
// ---------------------------------------------------------------------------------------------------------------------------
// Outlines where the traced picture's surfaces are not the shape the game drew: far players and props are drawn with simpler
// models than the ones captured, swaying trunks and cloth move, a few objects are not captured at all. There the composite
// had no surface of the right depth and left a rim (bright on dark water, black against light strips). This pass finds
// those pixels (one depth in all samples, no G-buffer surface at it) and takes the light of nearby pixels that have the
// SAME depth and looked the SAME in the game's own picture: result = own game colour x (their traced / their game colour).
// Pixels with mixed depths are left to psEdges, which runs after and then reads repaired neighbours.
// ---------------------------------------------------------------------------------------------------------------------------
constexpr char RT_REPAIR_SHADER[] = R"HLSL(
cbuffer Lab : register(b0) {   // the first members of the composite's constants
    float4 eye; float4 forwardAxis; float4 leftAxis; float4 upAxis; float4 fog; float4 options; float4 look; float4 medium; float4 reflection;
};
Texture2D<float4> composite : register(t0);
Texture2D<float4> game : register(t1);
#ifdef PLAIN_DEPTH
Texture2D<float> depthMS : register(t3);   // the game's anti-aliasing is off: a plain depth texture, one sample a pixel
#else
Texture2DMS<float> depthMS : register(t3);
#endif
Texture2D<float4> gAlbedo : register(t7);
Texture2D<float4> gNormal : register(t8);
Texture2D<float4> gGlass : register(t19);
struct VOut { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
void depthInfo(out uint w,out uint h,out uint samples) {
#ifdef PLAIN_DEPTH
    w=(uint)eye.w; h=(uint)upAxis.w; samples=1;
#else
    depthMS.GetDimensions(w,h,samples);
#endif
}
float distanceOf(int2 px,uint s) {
#ifdef PLAIN_DEPTH
    uint dw,dh; depthMS.GetDimensions(dw,dh);   // (a plain depth can be another size than the picture)
    int2 at=min(int2((px+0.5)*float2(dw,dh)/float2(eye.w,upAxis.w)),int2((int)dw-1,(int)dh-1));
    float z=depthMS.Load(int3(at,0)), mode=options.y>=3 ? options.y-3 : options.y;
#else
    float z=depthMS.Load(px,s), mode=options.y-3;
#endif
    if(mode<0.5) return min(z>0 ? z : 40000.0, 40000.0);
    return min(options.z/max(mode<1.5 ? 1-z : z-reflection.y,0.000001),40000.0);
}
bool oneDepth(int2 px,uint n,float first) {
    float lo=first, hi=first;
    [loop] for(uint s=1;s<n;s++) { float d=distanceOf(px,s); lo=min(lo,d); hi=max(hi,d); }
    return hi<=lo*1.04+3;
}
// Does the G-buffer hold, at this pixel, the surface the game drew there?
bool captured(int2 px,float d) {
    float4 g=gAlbedo.Load(int3(px,0)), n=gNormal.Load(int3(px,0));
    if(g.a<0.5 || n.w<=0) return false;
    if(g.a>8.5) return true;
    if(g.a>0.55 && g.a<0.75) return n.w<=d*1.01+3;   // prop glass and glowing overlays lie in front of the game's depth by design
    float2 uv=(px+0.5)/float2(eye.w,upAxis.w);
    float3 ray=forwardAxis.xyz-leftAxis.xyz*((uv.x*2-1)*forwardAxis.w)+upAxis.xyz*((1-uv.y*2)*leftAxis.w);
    float slope=d*(2*leftAxis.w/upAxis.w)/max(abs(dot(n.xyz,normalize(ray))),0.08);
    float allowed=0.25+d*0.006+min(slope,14)*1.2;
    if(g.a>0.855 && g.a<0.885) allowed=max(8,d*0.03);   // water
    return abs(n.w-d)<=allowed*1.5;
}
// Is the G-buffer CLEARLY not what the game drew here (an object in front where the game shows the background, or the other way
// round, or nothing captured at all)? Surfaces that only differ a little (a coarser model of the same car, a slanted wall) are
// left alone: telling those apart pixel by pixel made a static speckle on cars and props.
bool clearlyWrong(int2 px,float d) {
    float4 g=gAlbedo.Load(int3(px,0)), n=gNormal.Load(int3(px,0));
    if(g.a<0.5 || n.w<=0) return true;
    if(g.a>8.5) return false;
    if(g.a>0.55 && g.a<0.75) return n.w>d*1.01+3;
    float2 uv=(px+0.5)/float2(eye.w,upAxis.w);
    float3 ray=forwardAxis.xyz-leftAxis.xyz*((uv.x*2-1)*forwardAxis.w)+upAxis.xyz*((1-uv.y*2)*leftAxis.w);
    float slope=d*(2*leftAxis.w/upAxis.w)/max(abs(dot(n.xyz,normalize(ray))),0.08);
    float allowed=0.25+d*0.006+min(slope,14)*1.2;
    return abs(n.w-d)>max(allowed*4,d*0.12);
}
float4 repairPS(VOut input) : SV_Target {
    int2 px=int2(input.position.xy);
    float4 centre=composite.Load(int3(px,0));
    uint w,h,samples; depthInfo(w,h,samples);
    uint n=min(samples,8u);
    float d=distanceOf(px,0);
    if(d>=20000 || !clearlyWrong(px,d) || !oneDepth(px,n,d)) return centre;
    float4 pane=gGlass.Load(int3(px,0));
    if(pane.w>1 && pane.w<=d+max(2,d*0.005)) return centre;   // seen through glass
    float3 own=max(game.Load(int3(px,0)).rgb,0);
    float3 traced=0, drawn=0; float total=0, best=0;
    const float2 directions[8]={float2(1,0),float2(-1,0),float2(0,1),float2(0,-1),float2(0.707,0.707),float2(-0.707,0.707),float2(0.707,-0.707),float2(-0.707,-0.707)};
    const float radii[9]={1,2,3,5,7,10,14,19,26};
    [loop] for(uint r=0;r<9;r++) {
        [loop] for(uint k=0;k<8;k++) {
            int2 q=px+int2(round(directions[k]*radii[r]));
            if(any(q<0) || q.x>=(int)w || q.y>=(int)h) continue;
            float dq=distanceOf(q,0);
            if(abs(dq-d)>max(3,d*(0.02+radii[r]*0.003)) || !captured(q,dq) || !oneDepth(q,n,dq)) continue;
            float3 theirs=max(game.Load(int3(q,0)).rgb,0), difference=theirs-own;
            float alike=exp(-dot(difference,difference)/(2*0.1*0.1));
            float weight=alike/(1+radii[r]*0.3);
            traced+=pow(max(composite.Load(int3(q,0)).rgb,0),2.2)*weight;
            drawn+=pow(theirs,2.2)*weight;
            total+=weight; best=max(best,alike);
        }
    }
    if(total<=1e-5) {
        // A whole patch is wrong (a cloud of leaves or a trunk the capture holds as a wide block, a ghost of a moved prop):
        // look further out, sparser, for the same depth and look.
        const float farRadii[6]={34,48,66,90,120,160};
        [loop] for(uint r=0;r<6;r++) {
            [loop] for(uint k=0;k<16;k++) {
                float angle=k*0.3926991+r*0.19;
                int2 q=px+int2(round(float2(cos(angle),sin(angle))*farRadii[r]));
                if(any(q<0) || q.x>=(int)w || q.y>=(int)h) continue;
                float dq=distanceOf(q,0);
                if(abs(dq-d)>max(4,d*0.05) || !captured(q,dq) || !oneDepth(q,n,dq)) continue;
                float3 theirs=max(game.Load(int3(q,0)).rgb,0), difference=theirs-own;
                float alike=exp(-dot(difference,difference)/(2*0.06*0.06));
                float weight=alike/(1+farRadii[r]*0.1);
                traced+=pow(max(composite.Load(int3(q,0)).rgb,0),2.2)*weight;
                drawn+=pow(theirs,2.2)*weight;
                total+=weight; best=max(best,alike);
            }
        }
    }
    if(total<=1e-5) return centre;   // nothing like it anywhere near: an object the capture does not hold at all
    float3 gain=clamp((traced+total*0.00002)/(drawn+total*0.00002),0,8);   // (a floor of 0.002 lifted dark surfaces)
    float3 repaired=pow(saturate(pow(own,2.2)*gain),1/2.2);
    return float4(lerp(centre.rgb,repaired,smoothstep(0.01,0.10,total)),1);   // by how much agrees, not by the best single match (that flickered per pixel)
}
)HLSL";

// ---------------------------------------------------------------------------------------------------------------------------
// Bright rims on WATER beside an edge: a palm standing in it, a boat, a beach umbrella over it. The traced picture there can come
// out 20 to 100 times brighter than the game's own water (a flat, sharp-edged band 10 to 20 pixels wide that keeps the game's
// ripples), because the shapes the capture holds around these objects are not the shapes the game draws. This pass looks only at
// pixels that (1) are far brighter than the game's own picture, (2) lie within 16 pixels of a bend in the game's depth, and (3) are
// on the same plane as water the G-buffer holds further away. Their light is then taken from that clean water: result = the game's
// own water colour x (the clean water's traced / game colour), the geometric mean of up to 8 taps 26 to 56 pixels away that
// are themselves clear of any edge. Pixels it leaves alone are discarded, so the picture under them is untouched.
// ---------------------------------------------------------------------------------------------------------------------------
constexpr char RT_RIM_SHADER[] = R"HLSL(
cbuffer Lab : register(b0) {   // the first members of the composite's constants
    float4 eye; float4 forwardAxis; float4 leftAxis; float4 upAxis; float4 fog; float4 options; float4 look; float4 medium; float4 reflection;
};
Texture2D<float4> composite : register(t0);
Texture2D<float4> game : register(t1);
#ifdef PLAIN_DEPTH
Texture2D<float> depthMS : register(t3);   // the game's anti-aliasing is off: a plain depth texture, one sample a pixel
#else
Texture2DMS<float> depthMS : register(t3);
#endif
Texture2D<float4> gAlbedo : register(t7);
Texture2D<float4> gNormal : register(t8);
struct VOut { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
void depthInfo(out uint w,out uint h,out uint samples) {
#ifdef PLAIN_DEPTH
    w=(uint)eye.w; h=(uint)upAxis.w; samples=1;
#else
    depthMS.GetDimensions(w,h,samples);
#endif
}
float distanceOf(int2 px) {
#ifdef PLAIN_DEPTH
    uint dw,dh; depthMS.GetDimensions(dw,dh);   // (a plain depth can be another size than the picture)
    int2 at=min(int2((px+0.5)*float2(dw,dh)/float2(eye.w,upAxis.w)),int2((int)dw-1,(int)dh-1));
    float z=depthMS.Load(int3(at,0)), mode=options.y>=3 ? options.y-3 : options.y;
#else
    float z=depthMS.Load(px,0), mode=options.y-3;
#endif
    if(mode<0.5) return min(z>0 ? z : 40000.0, 40000.0);
    return min(options.z/max(mode<1.5 ? 1-z : z-reflection.y,0.000001),40000.0);
}
float3 rayOf(int2 px) {
    float2 uv=(px+0.5)/float2(eye.w,upAxis.w);
    return forwardAxis.xyz-leftAxis.xyz*((uv.x*2-1)*forwardAxis.w)+upAxis.xyz*((1-uv.y*2)*leftAxis.w);
}
float lumaOf(float3 c) { return dot(c,float3(0.2126,0.7152,0.0722)); }
// Does the game's depth bend within `reach` pixels of px? 1 / distance runs in a straight line over a flat surface, so an edge or a
// crease shows as the middle of two taps on opposite sides being off that line.
bool nearStep(int2 px,float d,int2 size,int reach,int directions) {
    const int2 dirs[4]={int2(1,0),int2(0,1),int2(1,1),int2(1,-1)};
    float reciprocal=1/d;
    [loop] for(int k=0;k<directions;k++) {
        [loop] for(int r=4;r<=reach;r+=4) {
            int2 a=px+dirs[k]*r, b=px-dirs[k]*r;
            if(any(a<0) || any(b<0) || a.x>=size.x || a.y>=size.y || b.x>=size.x || b.y>=size.y) continue;
            if(abs(1/distanceOf(a)+1/distanceOf(b)-2*reciprocal)>0.05*reciprocal) return true;
        }
    }
    return false;
}
float4 rimPS(VOut input) : SV_Target {
    int2 px=int2(input.position.xy);
    float4 centre=composite.Load(int3(px,0));
    float3 gameLinear=pow(max(game.Load(int3(px,0)).rgb,0),2.2);
    float3 hereLinear=pow(max(centre.rgb,0),2.2);
    float lg=lumaOf(gameLinear), lc=lumaOf(hereLinear);
    if(lc<0.0015+3*lg) discard;   // not brighter than the game's own picture by much: nothing to clean
    uint w,h,samples; depthInfo(w,h,samples);
    int2 size=int2((int)w,(int)h);
    float d=distanceOf(px);
    if(d>=20000) discard;   // sky
    float4 surfaceHere=gAlbedo.Load(int3(px,0)), normalHere=gNormal.Load(int3(px,0));
    if(normalHere.w>0 && abs(normalHere.w-d)<=max(8.0,d*0.03) && !(surfaceHere.a>0.855 && surfaceHere.a<0.885)) discard;   // a real surface of another kind (sand, wood, cloth) here: its light is as it should be
    if(!nearStep(px,d,size,16,4)) discard;   // no edge within 16 pixels
    float3 worldHere=eye.xyz+rayOf(px)*d;
    const float2 directions[8]={float2(1,0),float2(-1,0),float2(0,1),float2(0,-1),float2(0.707,0.707),float2(-0.707,0.707),float2(0.707,-0.707),float2(-0.707,-0.707)};
    const float radii[4]={26,34,44,56};
    float3 logGain=0; float logLuma=0, taken=0;
    [loop] for(int r=0;r<4;r++) {
        [loop] for(int k=0;k<8;k++) {
            if(taken>=8) continue;
            int2 q=px+int2(round(directions[k]*radii[r]));
            if(any(q<0) || q.x>=size.x || q.y>=size.y) continue;
            float4 g=gAlbedo.Load(int3(q,0)), n=gNormal.Load(int3(q,0));
            if(!(g.a>0.855 && g.a<0.885) || n.w<=0) continue;   // water, as the G-buffer holds it
            float3 onWater=eye.xyz+rayOf(q)*n.w;
            if(abs(dot(worldHere-onWater,n.xyz))>max(6.0,d*0.01)) continue;   // the same plane as this pixel's own surface
            float dq=distanceOf(q);
            if(abs(dq-n.w)>max(8.0,dq*0.03) || nearStep(q,dq,size,24,2)) continue;   // really water in the game too, and clear of edges
            float3 theirsGame=pow(max(game.Load(int3(q,0)).rgb,0),2.2), theirsComposite=pow(max(composite.Load(int3(q,0)).rgb,0),2.2);
            logGain+=log((theirsComposite+0.0001)/(theirsGame+0.0001));
            logLuma+=log((lumaOf(theirsComposite)+0.0001)/(lumaOf(theirsGame)+0.0001));
            taken+=1;
        }
    }
    if(taken<3) discard;   // no clean water to learn from: leave it
    float3 gain=min(exp(logGain/taken),16);
    float reference=exp(logLuma/taken);
    float amount=smoothstep(3,12,((lc+0.0001)/(lg+0.0001))/reference);   // by how far its brightening is above the clean water's
    if(amount<=0.01) discard;
    float3 repaired=pow(saturate(gameLinear*gain),1/2.2);
    return float4(lerp(centre.rgb,repaired,amount),1);
}
)HLSL";

// A shader of this file in its two builds: the plain-depth one has PLAIN_DEPTH defined in front of its text (the game's depth is a
// Texture2D when its anti-aliasing is off and a Texture2DMS when it is on; the slot is the same, the declaration is not).
bool CompileRtOutlineShader(const char* source, std::size_t size, const char* name, const char* entry, bool plainDepth, ID3D11PixelShader** out)
{
    if (!plainDepth) return CompileRtPixel(source, size, name, entry, out);
    std::string text = "#define PLAIN_DEPTH 1\n";
    text.append(source, size);
    return CompileRtPixel(text.data(), text.size(), name, entry, out);
}

void DrawRtOutlineRepair(IDXGISwapChain* swapChain, ID3D11ShaderResourceView* depth, ID3D11RenderTargetView* target, bool multisampled)
{
    const int kind = multisampled ? 0 : 1;   // which build of the shaders reads this depth
    if (!labRepairTried[kind]) {
        labRepairTried[kind] = true;
        if (!CompileRtOutlineShader(RT_REPAIR_SHADER, sizeof(RT_REPAIR_SHADER) - 1, "LabRepair", "repairPS", !multisampled, &labRepairPS[kind]))
            LOG_ERROR("Outline repair: shader failed to compile ({} depth)", multisampled ? "multisampled" : "plain");
    }
    if (!labRimTried[kind]) {
        labRimTried[kind] = true;
        if (!CompileRtOutlineShader(RT_RIM_SHADER, sizeof(RT_RIM_SHADER) - 1, "LabRim", "rimPS", !multisampled, &labRimPS[kind]))
            LOG_ERROR("Rim clean-up: shader failed to compile ({} depth)", multisampled ? "multisampled" : "plain");
    }
    ID3D11PixelShader* const repairShader = labRepairPS[kind];
    ID3D11PixelShader* const rimShader = rtSettings.outlineClean ? labRimPS[kind] : nullptr;
    const bool rim = rimShader != nullptr;
    if ((!repairShader && !rim) || !blurFrame) return;
    // blurFrame still holds the game's own picture (the composite read it): kept aside, then the composite is copied there
    D3D11_TEXTURE2D_DESC desc{}; blurFrame->GetDesc(&desc);
    if (labGameCopy) { D3D11_TEXTURE2D_DESC held{}; labGameCopy->GetDesc(&held); if (held.Width != desc.Width || held.Height != desc.Height || held.Format != desc.Format) { SafeRelease(labGameCopyView); SafeRelease(labGameCopy); } }
    if (!labGameCopy) {
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &labGameCopy))) return;
        if (FAILED(device->CreateShaderResourceView(labGameCopy, nullptr, &labGameCopyView))) { SafeRelease(labGameCopy); return; }
    }
    context->CopyResource(labGameCopy, blurFrame);
    ID3D11Texture2D* frame = nullptr;
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&frame)))) return;
    ID3D11ShaderResourceView* surfaces[2] = {rtGbAlbedoSRV, rtGbNormalSRV};
    ID3D11ShaderResourceView* none[20]{};
    if (repairShader) {
        context->OMSetRenderTargets(0, nullptr, nullptr);
        const bool copied = CopyFrameForBlur(frame);
        context->OMSetRenderTargets(1, &target, nullptr);
        if (copied) {
            ID3D11ShaderResourceView* views[4] = {blurFrameView, labGameCopyView, nullptr, depth};
            context->PSSetShaderResources(0, 4, views);
            context->PSSetShaderResources(7, 2, surfaces);
            context->PSSetShaderResources(19, 1, &rtGbGlassSRV);
            context->PSSetShader(repairShader, nullptr, 0);
            context->Draw(3, 0);
            context->PSSetShaderResources(0, 20, none);
            static bool logged[2] = {};
            if (!std::exchange(logged[kind], true)) LOG_INFO("Outline repair: the pass is running ({} depth)", multisampled ? "multisampled" : "plain");
        }
    }
    if (rim) {   // after the repair: it reads the picture as the repair left it
        context->OMSetRenderTargets(0, nullptr, nullptr);
        const bool copied = CopyFrameForBlur(frame);
        context->OMSetRenderTargets(1, &target, nullptr);
        if (copied) {
            // pixels the pass changed, counted for the log: it discards every pixel it leaves alone
            for (unsigned i = 0; i < 4; ++i) {
                UINT64 changed = 0;
                if (labRimQueryOpen[i] && context->GetData(labRimQuery[i], &changed, sizeof(changed), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
                    labRimQueryOpen[i] = false; labRimPixels += changed; ++labRimFrames;
                }
            }
            if (labRimFrames >= 600) {
                LOG_INFO("Rim clean-up: {} pixels changed a frame on average over {} frames", labRimPixels / labRimFrames, labRimFrames);
                labRimPixels = 0; labRimFrames = 0;
            }
            const unsigned slot = labRimQueryNext++ & 3u;
            if (!labRimQuery[slot]) { D3D11_QUERY_DESC queryDesc{D3D11_QUERY_OCCLUSION, 0}; device->CreateQuery(&queryDesc, &labRimQuery[slot]); }
            const bool counting = labRimQuery[slot] && !labRimQueryOpen[slot];
            ID3D11ShaderResourceView* views[4] = {blurFrameView, labGameCopyView, nullptr, depth};
            context->PSSetShaderResources(0, 4, views);
            context->PSSetShaderResources(7, 2, surfaces);
            context->PSSetShader(rimShader, nullptr, 0);
            if (counting) context->Begin(labRimQuery[slot]);
            context->Draw(3, 0);
            if (counting) { context->End(labRimQuery[slot]); labRimQueryOpen[slot] = true; }
            context->PSSetShaderResources(0, 20, none);
            static bool logged[2] = {};
            if (!std::exchange(logged[kind], true)) LOG_INFO("Rim clean-up: the pass is running ({} depth)", multisampled ? "multisampled" : "plain");
        }
    }
    SafeRelease(frame);
}
