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
Texture2DMS<float> depthMS : register(t3);
Texture2D<float4> gAlbedo : register(t7);
Texture2D<float4> gNormal : register(t8);
Texture2D<float4> gGlass : register(t19);
struct VOut { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
float distanceOf(int2 px,uint s) {
    float z=depthMS.Load(px,s), mode=options.y-3;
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
    uint w,h,samples; depthMS.GetDimensions(w,h,samples);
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

void DrawRtOutlineRepair(IDXGISwapChain* swapChain, ID3D11ShaderResourceView* depth, ID3D11RenderTargetView* target)
{
    if (!labRepairTried) {
        labRepairTried = true;
        if (!CompileRtPixel(RT_REPAIR_SHADER, sizeof(RT_REPAIR_SHADER) - 1, "LabRepair", "repairPS", &labRepairPS))
            LOG_ERROR("Outline repair: shader failed to compile");
    }
    if (!labRepairPS || !blurFrame) return;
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
    context->OMSetRenderTargets(0, nullptr, nullptr);
    const bool copied = CopyFrameForBlur(frame);
    SafeRelease(frame);
    context->OMSetRenderTargets(1, &target, nullptr);
    if (!copied) return;
    ID3D11ShaderResourceView* views[4] = {blurFrameView, labGameCopyView, nullptr, depth};
    context->PSSetShaderResources(0, 4, views);
    ID3D11ShaderResourceView* surfaces[2] = {rtGbAlbedoSRV, rtGbNormalSRV};
    context->PSSetShaderResources(7, 2, surfaces);
    context->PSSetShaderResources(19, 1, &rtGbGlassSRV);
    context->PSSetShader(labRepairPS, nullptr, 0);
    context->Draw(3, 0);
    ID3D11ShaderResourceView* none[20]{};
    context->PSSetShaderResources(0, 20, none);
}
