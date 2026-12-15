// rthelper.exe: 64-bit DXR lighting helper for the 32-bit BO2 plugin.
// usage: rthelper <soup folder> [width height]
// Reads the exported map (soup-positions.bin, soup-trimat.bin, soup-matcolor.bin), builds a BLAS/TLAS once, then for every frame the plugin
// publishes in shared memory ("Local\BO2RT_Shared") traces the lighting into one of two shared textures ("Local\BO2RT_Light0/1").
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <cstdlib>
#include <string>
#include <stdexcept>
#include <vector>
#include <timeapi.h>
#include "lightgrid.h"
#include "glassnormals.h"
#pragma comment(lib,"winmm.lib")
using Microsoft::WRL::ComPtr;
void check(HRESULT hr,const char* op){ if(FAILED(hr)){ std::cerr<<op<<" failed: 0x"<<std::hex<<(unsigned)hr<<std::dec<<'\n'; throw std::runtime_error(op);} }
std::vector<char> read(const std::filesystem::path& p){
    std::ifstream f(p,std::ios::binary|std::ios::ate); if(!f||f.tellg()<=0) throw std::runtime_error("Missing input: "+p.string());
    std::vector<char> d((size_t)f.tellg()); f.seekg(0); if(!f.read(d.data(),d.size())) throw std::runtime_error("Cannot read "+p.string()); return d; }
struct RtShared {
    uint32_t magic, version, frameId, doneFrame, doneIndex, width, height, heartbeat;
    uint32_t pluginPid, texHandle[2], pad;
    float cam[16]; float doneCam[16]; float sun[4]; float sunColor[4]; float sky[4]; float misc[4]; float envp[8]; uint16_t env[64*32*4]; float fog[4]; float fogMore[16];
    uint32_t pathMode; float pathExposure, pathGlow; uint32_t doneMode;   // plugin: draw the whole picture (path tracing); helper: what the finished texture holds
    uint32_t fxCount, fxPad[3]; float fxLights[16][8];   // effect lights of this frame: position, disk area | colour, range
    uint32_t sceneLightCount, sceneLightPad[3];
    float sceneLights[8][12];   // position/range, axis/outer cone, linear colour/inner cone
    float cloud[8];   // clouds: cover, altitude, 1/size, opacity | wind offset x, y, on, probe light keep (plugin RtHelper.inl)
    float skySh[16];  // the environment as L1 spherical harmonics (helper.hlsl SKY_ENTRY)
};
int wmain(int argc,wchar_t** argv){
 try{
    if(argc<2) throw std::runtime_error("usage: rthelper <soup folder> [width height]");
    const std::filesystem::path folder=argv[1];
    UINT W=argc>=4?(UINT)_wtoi(argv[2]):1920, H=argc>=4?(UINT)_wtoi(argv[3]):1080;
    if(argc==4){ W=(UINT)_wtoi(argv[2]); H=(UINT)_wtoi(argv[3]); }
    const auto exeDir=std::filesystem::absolute(argv[0]).parent_path();
    auto vb=read(folder/"soup-positions.bin"), tm=read(folder/"soup-trimat.bin"), mc=read(folder/"soup-matcolor.bin");
    auto shader=read(exeDir/"helper.dxil");
    if(vb.size()%36) throw std::runtime_error("positions must be whole triangles");
    const UINT vertexCount=(UINT)(vb.size()/12), triangles=vertexCount/3;
    if(tm.size()!=triangles*4ull) throw std::runtime_error("trimat size does not match triangle count");
    std::cout<<"Triangles "<<triangles<<", materials "<<mc.size()/16<<", target "<<W<<"x"<<H<<'\n';

    ComPtr<IDXGIFactory6> factory; check(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory)),"factory");
    ComPtr<ID3D12Device5> device; DXGI_ADAPTER_DESC1 desc{};
    for(UINT i=0;;++i){ ComPtr<IDXGIAdapter1> a; if(factory->EnumAdapterByGpuPreference(i,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,IID_PPV_ARGS(&a))==DXGI_ERROR_NOT_FOUND)break;
        a->GetDesc1(&desc); if(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)continue;
        if(FAILED(D3D12CreateDevice(a.Get(),D3D_FEATURE_LEVEL_12_0,IID_PPV_ARGS(&device))))continue;
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 o{}; if(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5,&o,sizeof o))&&o.RaytracingTier>=D3D12_RAYTRACING_TIER_1_1)break; device.Reset(); }
    if(!device) throw std::runtime_error("no DXR 1.1 adapter");
    std::wcout<<L"Adapter: "<<desc.Description<<L"\n";
    auto buffer=[&](UINT64 bytes,D3D12_HEAP_TYPE heap,D3D12_RESOURCE_STATES st,D3D12_RESOURCE_FLAGS fl=D3D12_RESOURCE_FLAG_NONE){
        D3D12_HEAP_PROPERTIES hp{}; hp.Type=heap; hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC r{}; r.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; r.Width=bytes; r.Height=1; r.DepthOrArraySize=1; r.MipLevels=1; r.SampleDesc.Count=1; r.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR; r.Flags=fl;
        ComPtr<ID3D12Resource> out; check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&r,st,nullptr,IID_PPV_ARGS(&out)),"buffer"); return out; };
    D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue; check(device->CreateCommandQueue(&qd,IID_PPV_ARGS(&queue)),"queue");
    ComPtr<ID3D12CommandAllocator> alloc; check(device->CreateCommandAllocator(qd.Type,IID_PPV_ARGS(&alloc)),"alloc");
    ComPtr<ID3D12GraphicsCommandList4> list; check(device->CreateCommandList(0,qd.Type,alloc.Get(),nullptr,IID_PPV_ARGS(&list)),"list");
    ComPtr<ID3D12Fence> fence; check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)),"fence"); UINT64 fv=0;
    HANDLE ev=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    auto flush=[&](bool reopen){ check(list->Close(),"close"); ID3D12CommandList* c[]={list.Get()}; queue->ExecuteCommandLists(1,c); check(queue->Signal(fence.Get(),++fv),"signal");
        check(fence->SetEventOnCompletion(fv,ev),"event"); if(WaitForSingleObject(ev,60000)!=WAIT_OBJECT_0) throw std::runtime_error("GPU timeout"); check(device->GetDeviceRemovedReason(),"device removed");
        if(reopen){ check(alloc->Reset(),"reset alloc"); check(list->Reset(alloc.Get(),nullptr),"reset list"); } };
    std::vector<ComPtr<ID3D12Resource>> keepAlive;
    auto toDefault=[&](const std::vector<char>& data){
        auto up=buffer(data.size(),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        void* p=nullptr; D3D12_RANGE e{}; check(up->Map(0,&e,&p),"map"); std::memcpy(p,data.data(),data.size()); up->Unmap(0,nullptr);
        auto def=buffer(data.size(),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyBufferRegion(def.Get(),0,up.Get(),0,data.size());
        D3D12_RESOURCE_BARRIER tb{}; tb.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; tb.Transition={def.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
        list->ResourceBarrier(1,&tb); flush(true); return def; };
    // smooth vertex normals (optional, one packed uint per vertex) ride behind the positions in the same buffer
    uint32_t normalsAt=0;
    {   const auto path=folder/"soup-normals.bin"; std::error_code ec;
        if(std::filesystem::exists(path,ec)){ auto nb=read(path); if(nb.size()==vertexCount*4ull){ normalsAt=vertexCount; vb.insert(vb.end(),nb.begin(),nb.end()); } else std::cerr<<"soup-normals.bin does not match the positions; ignored\n"; }
        std::cout<<(normalsAt?"Smooth normals loaded":"No smooth normals: flat shading")<<'\n'; }
    // glass and water (optional): a second static structure the mirror rays can start from; its positions ride at the end
    uint32_t glassAt=0, glassVertices=0, glassNormalsAt=0;
    {   const auto path=folder/"soup-glass.bin"; std::error_code ec;
        if(std::filesystem::exists(path,ec)) {
            auto gb=read(path);
            if(gb.size()%36==0) {
                glassAt=(uint32_t)vb.size();
                glassVertices=(uint32_t)(gb.size()/12);
                vb.insert(vb.end(),gb.begin(),gb.end());
                const auto normals=glassNormals::build(gb);
                glassNormalsAt=(uint32_t)vb.size();
                const auto* bytes=reinterpret_cast<const char*>(normals.data());
                vb.insert(vb.end(),bytes,bytes+normals.size()*sizeof(normals[0]));
                std::cout<<"Glass reflection normals built for "<<glassVertices<<" corners\n";
            }
        }
        std::cout<<"Glass and water triangles: "<<glassVertices/3<<'\n'; }
    // textured ray hits (optional): the texture coordinates ride behind the positions, the maps become two texture arrays
    uint32_t uvAt=0, texHead[6]{};
    std::ifstream texFile(folder/"soup-textures.bin",std::ios::binary);
    {   const auto uvPath=folder/"soup-uvs.bin"; std::error_code ec;
        if(texFile && texFile.read(reinterpret_cast<char*>(texHead),sizeof texHead) && texHead[0]==0x31585452u && texHead[1]==mc.size()/16 && texHead[1]<=2048
           && texHead[2]==512 && texHead[3]==10 && texHead[4]==256 && texHead[5]==9 && std::filesystem::exists(uvPath,ec)){
            uint64_t perMaterial=0;
            for(uint32_t m=0;m<texHead[3];++m){ const uint64_t w=std::max<uint32_t>(texHead[2]>>m,1u); perMaterial+=w*w*4; }
            for(uint32_t m=0;m<texHead[5];++m){ const uint64_t w=std::max<uint32_t>(texHead[4]>>m,1u); perMaterial+=w*w*4; }
            auto ub=read(uvPath);
            if(std::filesystem::file_size(folder/"soup-textures.bin",ec)==sizeof texHead+perMaterial*texHead[1] && ub.size()==vertexCount*8ull){ uvAt=(uint32_t)vb.size(); vb.insert(vb.end(),ub.begin(),ub.end()); }
        }
        std::cout<<(uvAt?"Textured ray hits":"No usable soup-textures.bin / soup-uvs.bin: ray hits use average colours")<<'\n'; }
    auto vertices=toDefault(vb), triMat=toDefault(tm), matColor=toDefault(mc);
    // Fills one texture array from the file (every slice's mips, tightly packed), a slice at a time through one upload buffer.
    auto textureArray=[&](UINT size,UINT mips,UINT slices,DXGI_FORMAT format){
        D3D12_HEAP_PROPERTIES th{}; th.Type=D3D12_HEAP_TYPE_DEFAULT; th.CreationNodeMask=th.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{}; d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width=size; d.Height=size; d.DepthOrArraySize=(UINT16)slices; d.MipLevels=(UINT16)mips; d.Format=format; d.SampleDesc.Count=1;
        ComPtr<ID3D12Resource> t; check(device->CreateCommittedResource(&th,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&t)),"texture array");
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> at(mips); std::vector<UINT> rows(mips); std::vector<UINT64> rowBytes(mips); UINT64 total=0;
        device->GetCopyableFootprints(&d,0,mips,0,at.data(),rows.data(),rowBytes.data(),&total);
        auto up=buffer(total,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
        char* p=nullptr; { D3D12_RANGE e{}; check(up->Map(0,&e,reinterpret_cast<void**>(&p)),"map texture upload"); }
        for(UINT s=0;s<slices;++s){
            for(UINT m=0;m<mips;++m) for(UINT y=0;y<rows[m];++y)
                if(!texFile.read(p+at[m].Offset+(UINT64)at[m].Footprint.RowPitch*y,(std::streamsize)rowBytes[m])) throw std::runtime_error("soup-textures.bin is cut short");
            for(UINT m=0;m<mips;++m){ D3D12_TEXTURE_COPY_LOCATION dst{}, src{}; dst.pResource=t.Get(); dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex=m+s*mips;
                src.pResource=up.Get(); src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint=at[m]; list->CopyTextureRegion(&dst,0,0,0,&src,nullptr); }
            flush(true);
        }
        up->Unmap(0,nullptr);
        D3D12_RESOURCE_BARRIER tb{}; tb.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; tb.Transition={t.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
        list->ResourceBarrier(1,&tb); flush(true); return t; };
    ComPtr<ID3D12Resource> albedoMaps, normalMaps;
    if(uvAt){ const auto began=std::chrono::steady_clock::now();
        albedoMaps=textureArray(texHead[2],texHead[3],texHead[1],DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);   // the file holds all colour mips first
        normalMaps=textureArray(texHead[4],texHead[5],texHead[1],DXGI_FORMAT_R8G8B8A8_UNORM);
        std::cout<<"Textures of "<<texHead[1]<<" materials loaded in "<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-began).count()<<" ms\n"; }
    texFile.close();
    // For path tracing: the shine maps (soup-spec.bin, 256 texels with mips), the material rules (soup-matrules.bin) and every
    // glowing triangle in an alias table weighted by its power, so any of them can be drawn in one step.
    struct LightTriangle { uint32_t tri; float keep; uint32_t other; float chance; };
    ComPtr<ID3D12Resource> specMaps, matRules, lightBuf; uint32_t lightCount=0;
    // The path tracer is left out until it is finished. pathtrace.hlsl reads a grid of lights per cell (t12 lightCells, t13
    // cellEntries) that nothing here builds, and the root signature below has no slot for them, so Windows refuses the
    // "pt_trace" pipeline (0x80070057) and the whole helper used to quit with it, before it had drawn a frame. Everything the
    // real-time passes need is loaded above; what follows (shine maps, material rules, the light list, the path tracer's
    // images and pipelines) only serves the path tracer, and without it the helper starts sooner and holds less video memory.
    constexpr bool kPathTracing=false;
    if(!kPathTracing) std::cout<<"Path tracing is not part of this build: the real-time passes run on their own\n";
    if(uvAt && kPathTracing){ std::error_code ec; const auto specPath=folder/"soup-spec.bin", rulePath=folder/"soup-matrules.bin";
        uint64_t perMaterial=0; for(uint32_t m=0;m<9;++m){ const uint64_t w=std::max<uint32_t>(256u>>m,1u); perMaterial+=w*w*4; }
        if(std::filesystem::exists(specPath,ec) && std::filesystem::file_size(specPath,ec)==perMaterial*texHead[1] && std::filesystem::exists(rulePath,ec) && std::filesystem::file_size(rulePath,ec)==16ull*texHead[1]){
            texFile.open(specPath,std::ios::binary); specMaps=textureArray(256,9,texHead[1],DXGI_FORMAT_R8G8B8A8_UNORM); texFile.close();
            auto rules=read(rulePath);
            {   // car paint: its colour comes from the game's own gradient shader, which no exported texture holds. The game's
                // pixel is shown for it (marked by a negative reflectance floor); materials are listed in this order.
                std::ifstream names(folder/"material-spec.csv"); std::string line; std::getline(names,line);
                for(uint32_t m=0;m<texHead[1] && std::getline(names,line);++m){ const std::string name=line.substr(0,line.find(','));
                    if(name.find("veh_t6_")!=std::string::npos && name.find("_int")==std::string::npos && name.find("rubber")==std::string::npos && name.find("glass")==std::string::npos){ const float own=-1; std::memcpy(rules.data()+m*16,&own,4); } } }
            matRules=toDefault(rules);
            const float* position=reinterpret_cast<const float*>(vb.data()); const float* material=reinterpret_cast<const float*>(tm.data()); const float* colour=reinterpret_cast<const float*>(mc.data());
            std::vector<LightTriangle> list; std::vector<double> power; double total=0;
            for(UINT t=0;t<triangles;++t){ const uint32_t m=(uint32_t)(material[t]+0.5f); if(m>=texHead[1] || colour[m*4+3]<=0) continue;
                const float* p=position+t*9; const double ax=p[3]-p[0], ay=p[4]-p[1], az=p[5]-p[2], bx=p[6]-p[0], by=p[7]-p[1], bz=p[8]-p[2];
                const double cx=ay*bz-az*by, cy=az*bx-ax*bz, cz=ax*by-ay*bx, area=0.5*std::sqrt(cx*cx+cy*cy+cz*cz);
                const double weight=area*(0.02+0.299*colour[m*4]+0.587*colour[m*4+1]+0.114*colour[m*4+2])*colour[m*4+3];
                if(!(weight>0.01)) continue;
                list.push_back({t,1.0f,0,0}); power.push_back(weight); total+=weight; }
            const size_t n=list.size();
            if(n){ std::vector<double> scaled(n); std::vector<uint32_t> under, over;
                for(size_t i=0;i<n;++i){ list[i].chance=(float)(power[i]/total); list[i].other=(uint32_t)i; scaled[i]=power[i]/total*n; (scaled[i]<1?under:over).push_back((uint32_t)i); }
                while(!under.empty()&&!over.empty()){ const uint32_t s=under.back(), l=over.back(); under.pop_back(); over.pop_back();
                    list[s].keep=(float)scaled[s]; list[s].other=l; scaled[l]-=1-scaled[s]; (scaled[l]<1?under:over).push_back(l); }
                std::vector<char> bytes(n*sizeof(LightTriangle)); std::memcpy(bytes.data(),list.data(),bytes.size()); lightBuf=toDefault(bytes); lightCount=(uint32_t)n; }
            std::cout<<"Path tracing ready: "<<lightCount<<" glowing triangles\n";
        } else std::cout<<"No soup-spec.bin / soup-matrules.bin: path tracing unavailable\n";
    }
    const bool pathAble=specMaps && matRules && lightBuf;
    // acceleration structures
    D3D12_RAYTRACING_GEOMETRY_DESC g{}; g.Type=D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES; g.Flags=D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    g.Triangles.VertexBuffer={vertices->GetGPUVirtualAddress(),12}; g.Triangles.VertexFormat=DXGI_FORMAT_R32G32B32_FLOAT; g.Triangles.VertexCount=vertexCount;
    auto uav=[&](ID3D12Resource* r){ D3D12_RESOURCE_BARRIER b{}; b.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV; b.UAV.pResource=r; list->ResourceBarrier(1,&b); };
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS in{}; in.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL; in.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
    in.Flags=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE; in.NumDescs=1; in.pGeometryDescs=&g;
    auto build=[&](const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS& i2){
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO info{}; device->GetRaytracingAccelerationStructurePrebuildInfo(&i2,&info);
        auto target=buffer(info.ResultDataMaxSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        auto scratch=buffer(info.ScratchDataSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC c{}; c.Inputs=i2; c.DestAccelerationStructureData=target->GetGPUVirtualAddress(); c.ScratchAccelerationStructureData=scratch->GetGPUVirtualAddress();
        list->BuildRaytracingAccelerationStructure(&c,0,nullptr); uav(target.Get()); flush(true);
        return target; };
    auto t0=std::chrono::steady_clock::now();
    auto blas=build(in);
    ComPtr<ID3D12Resource> glassBlas;
    if(glassVertices){ D3D12_RAYTRACING_GEOMETRY_DESC gg=g; gg.Triangles.VertexBuffer={vertices->GetGPUVirtualAddress()+glassAt,12}; gg.Triangles.VertexCount=glassVertices;
        auto gin=in; gin.pGeometryDescs=&gg; glassBlas=build(gin); }
    // Dynamic part: posed players + weapons from the plugin ("Local\BO2RT_Actors"), rebuilt every frame as instance 1; the static map is instance 0.
    constexpr UINT MAXV=1200000;   // the plugin's RT_ACTOR_MAX_VERTS
    auto dynVB=buffer((UINT64)MAXV*20,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);   // positions, then one packed normal per vertex, then one colour
    float* dynMapped=nullptr; { D3D12_RANGE e{}; check(dynVB->Map(0,&e,reinterpret_cast<void**>(&dynMapped)),"map dynamic vertices"); }
    D3D12_RAYTRACING_GEOMETRY_DESC dg{}; dg.Type=D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES; dg.Flags=D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    dg.Triangles.VertexBuffer={dynVB->GetGPUVirtualAddress(),12}; dg.Triangles.VertexFormat=DXGI_FORMAT_R32G32B32_FLOAT; dg.Triangles.VertexCount=MAXV;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS din{}; din.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL; din.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
    // ALLOW_UPDATE: most frames only refit the players' boxes to their new pose (same triangles, same order); a full build when the
    // triangle count changes and every 30 frames, so the boxes never loosen for long (the rebuild was the helper's largest
    // cost outside its timed passes: 300k triangles every frame)
    din.Flags=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD|D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE; din.NumDescs=1; din.pGeometryDescs=&dg;
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO dinfo{}; device->GetRaytracingAccelerationStructurePrebuildInfo(&din,&dinfo);
    auto dynBlas=buffer(dinfo.ResultDataMaxSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    auto dynScratch=buffer((std::max)(dinfo.ScratchDataSizeInBytes,dinfo.UpdateScratchDataSizeInBytes),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    auto instUp=buffer(3*sizeof(D3D12_RAYTRACING_INSTANCE_DESC),D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    D3D12_RAYTRACING_INSTANCE_DESC* instMapped=nullptr; { D3D12_RANGE e{}; check(instUp->Map(0,&e,reinterpret_cast<void**>(&instMapped)),"map instances"); }
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tin{}; tin.Type=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL; tin.DescsLayout=D3D12_ELEMENTS_LAYOUT_ARRAY;
    tin.Flags=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD; tin.NumDescs=3; tin.InstanceDescs=instUp->GetGPUVirtualAddress();
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tinfo{}; device->GetRaytracingAccelerationStructurePrebuildInfo(&tin,&tinfo);
    auto tlas=buffer(tinfo.ResultDataMaxSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    auto tlasScratch=buffer(tinfo.ScratchDataSizeInBytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    struct ActorShared { uint32_t seq, vertexCount, frame, actors; float verts[1]; };
    HANDLE actMap=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,(DWORD)(16+(UINT64)MAXV*12),L"Local\\BO2RT_Actors");
    auto* act=actMap?static_cast<ActorShared*>(MapViewOfFile(actMap,FILE_MAP_ALL_ACCESS,0,0,16+(SIZE_T)MAXV*12)):nullptr;
    HANDLE normalMap=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,(DWORD)((UINT64)MAXV*8),L"Local\\BO2RT_ActorNormals");   // normals, then colours
    auto* actNormals=normalMap?static_cast<uint32_t*>(MapViewOfFile(normalMap,FILE_MAP_ALL_ACCESS,0,0,(SIZE_T)MAXV*8)):nullptr;
    static_assert(MAXV*12==14400000 && MAXV*16==19200000,"helper.hlsl reads the actors' normals and colours at these bytes");
    std::cout<<"Acceleration structures built in "<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count()<<" ms\n";
    // emitter lights from the plugin ("Local\BO2RT_Emitters"): glowing surfaces with their live colour, 4 float4 each, root SRV t6
    constexpr UINT MAXE=768;
    struct EmitterShared { uint32_t seq, count, pad[2]; float data[MAXE*16]; };
    HANDLE emMap=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(EmitterShared),L"Local\\BO2RT_Emitters");
    auto* em=emMap?static_cast<EmitterShared*>(MapViewOfFile(emMap,FILE_MAP_ALL_ACCESS,0,0,sizeof(EmitterShared))):nullptr;
    constexpr UINT sceneLightEntry = MAXE + 3 + 17;
    constexpr UINT emitterEntries = sceneLightEntry + 1 + 8;
    // the game's smoke that shades light (plugin RtSmoke.inl, "Local\BO2RT_Smoke"): camera, settings, then 2 floats per screen block
    constexpr UINT SMOKE_MAX_CELLS = 16384, smokeEntry = emitterEntries, cloudEntry = smokeEntry + 2 + SMOKE_MAX_CELLS * 2 / 16, allEntries = cloudEntry + 2;   // helper.hlsl SMOKE_ENTRY, CLOUD_ENTRY (2847)
    static_assert(cloudEntry == 2847, "helper.hlsl CLOUD_ENTRY");
    struct SmokeShared { uint32_t seq, width, height, enabled; float camera[16]; float params[4]; float cells[SMOKE_MAX_CELLS*2]; };
    HANDLE smokeMap=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(SmokeShared),L"Local\\BO2RT_Smoke");
    auto* smoke=smokeMap?static_cast<SmokeShared*>(MapViewOfFile(smokeMap,FILE_MAP_ALL_ACCESS,0,0,sizeof(SmokeShared))):nullptr;
    auto emBuf=buffer((UINT64)allEntries*64,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);   // behind the lights: fog controls, previous camera, path settings, smoke
    float* emMapped=nullptr; { D3D12_RANGE e{}; check(emBuf->Map(0,&e,reinterpret_cast<void**>(&emMapped)),"map emitters"); std::memset(emMapped,0,(size_t)allEntries*64); }
    UINT emitterCount=0; bool emitterOff=false, statReset=false;
    // every glowing-surface group of the map ("Local\BO2RT_AllLights") and the grid that lists, per place, the ones that matter (lightgrid.h): t14, t15
    HANDLE allMap=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(lightgrid::Shared),L"Local\\BO2RT_AllLights");
    auto* all=allMap?static_cast<lightgrid::Shared*>(MapViewOfFile(allMap,FILE_MAP_ALL_ACCESS,0,0,sizeof(lightgrid::Shared))):nullptr;
    constexpr UINT64 ALL_BYTES=(UINT64)lightgrid::MAX_LIGHTS*64;
    auto allUp=buffer(ALL_BYTES,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ), gridUp=buffer(lightgrid::BYTES,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
    auto allBuf=buffer(ALL_BYTES,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON), gridBuf=buffer(lightgrid::BYTES,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON);
    float* allMapped=nullptr; uint32_t* gridMapped=nullptr;
    { D3D12_RANGE e{}; check(allUp->Map(0,&e,reinterpret_cast<void**>(&allMapped)),"map all lights"); check(gridUp->Map(0,&e,reinterpret_cast<void**>(&gridMapped)),"map light grid"); }
    static std::vector<float> allCopy((size_t)lightgrid::MAX_LIGHTS*16);
    lightgrid::Builder grid; uint32_t allCount=0, gridCount=0, gridLogged=0; ULONGLONG gridTick=0;    // shared output textures + descriptors
    ComPtr<ID3D12Resource> tex[2]; HANDLE handles[2]{};
    D3D12_HEAP_PROPERTIES hp{}; hp.Type=D3D12_HEAP_TYPE_DEFAULT; hp.CreationNodeMask=hp.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC td{}; td.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D; td.Width=W; td.Height=H; td.DepthOrArraySize=1; td.MipLevels=1; td.SampleDesc.Count=1;
    td.Height=H*4;   // quarters: light, mirror reflections, the direction the light mostly comes from, glass and water reflections
    td.Format=DXGI_FORMAT_R16G16B16A16_FLOAT; td.Flags=D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS|D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET; // same flags as the verified probe
    D3D12_DESCRIPTOR_HEAP_DESC dh{}; dh.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; dh.NumDescriptors=14; dh.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ComPtr<ID3D12DescriptorHeap> heap; check(device->CreateDescriptorHeap(&dh,IID_PPV_ARGS(&heap)),"descriptor heap");
    for(int i=0;i<2;++i){
        check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_SHARED,&td,D3D12_RESOURCE_STATE_COMMON,nullptr,IID_PPV_ARGS(&tex[i])),"shared texture");
        // unnamed: the plugin gets duplicated handles. A named one made a restarted helper fail while the game still held the old texture.
        check(device->CreateSharedHandle(tex[i].Get(),nullptr,GENERIC_ALL,nullptr,&handles[i]),"shared handle");
    }
    // the shader writes a private UAV texture; each frame it is copied into the shared texture that is not being read
    ComPtr<ID3D12Resource> work;
    { D3D12_RESOURCE_DESC wd=td; wd.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
      check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&wd,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&work)),"work texture");
      D3D12_UNORDERED_ACCESS_VIEW_DESC ud{}; ud.Format=wd.Format; ud.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2D;
      device->CreateUnorderedAccessView(work.Get(),nullptr,&ud,heap->GetCPUDescriptorHandleForHeapStart()); }
    // the lighting environment: a 64 x 32 RGBA16F equirect copy from the plugin (HDRI / Sky Replace image / learned game sky), SRV t5 in descriptor slot 1
    ComPtr<ID3D12Resource> envTex, envUpload;
    { D3D12_RESOURCE_DESC ed{}; ed.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D; ed.Width=64; ed.Height=32; ed.DepthOrArraySize=1; ed.MipLevels=1; ed.SampleDesc.Count=1; ed.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
      check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&ed,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,nullptr,IID_PPV_ARGS(&envTex)),"environment texture");
      envUpload=buffer(64*32*8,D3D12_HEAP_TYPE_UPLOAD,D3D12_RESOURCE_STATE_GENERIC_READ);
      D3D12_SHADER_RESOURCE_VIEW_DESC sv{}; sv.Format=ed.Format; sv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D; sv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2D.MipLevels=1;
      D3D12_CPU_DESCRIPTOR_HANDLE h=heap->GetCPUDescriptorHandleForHeapStart(); h.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
      device->CreateShaderResourceView(envTex.Get(),&sv,h); }
    float lastEnvVersion=-1.0f;
    // the surface textures, SRVs t7 and t8 in descriptor slots 2 and 3 (empty descriptors without them)
    {   const UINT step=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        for(int k=0;k<2;++k){ ID3D12Resource* t=k?normalMaps.Get():albedoMaps.Get();
            D3D12_SHADER_RESOURCE_VIEW_DESC sv{}; sv.Format=k?DXGI_FORMAT_R8G8B8A8_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; sv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            sv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; sv.Texture2DArray.MipLevels=t?texHead[k?5:3]:1; sv.Texture2DArray.ArraySize=t?texHead[1]:1;
            D3D12_CPU_DESCRIPTOR_HANDLE h=heap->GetCPUDescriptorHandleForHeapStart(); h.ptr+=(SIZE_T)step*(2+k);
            device->CreateShaderResourceView(t,&sv,h); } }
    // path tracing's own memory (u2 .. u5) and tables (t9 .. t11), descriptor slots 4 .. 10
    ComPtr<ID3D12Resource> ptGeo, ptImg, ptRes, ptState; constexpr UINT PT_SLICES=13;
    {   const UINT step=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto slot=[&](UINT k){ D3D12_CPU_DESCRIPTOR_HANDLE h=heap->GetCPUDescriptorHandleForHeapStart(); h.ptr+=(SIZE_T)step*k; return h; };
        auto image=[&](DXGI_FORMAT format,UINT slices){ D3D12_RESOURCE_DESC d=td; d.Height=H; d.DepthOrArraySize=(UINT16)slices; d.Format=format; d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            ComPtr<ID3D12Resource> t; check(device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,nullptr,IID_PPV_ARGS(&t)),"path image"); return t; };
        if(pathAble){
            ptGeo=image(DXGI_FORMAT_R32G32B32A32_FLOAT,2); ptImg=image(DXGI_FORMAT_R16G16B16A16_FLOAT,PT_SLICES);
            ptRes=buffer((UINT64)W*H*2*16,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            ptState=buffer(256,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        }
        for(UINT k=0;k<2;++k){ D3D12_UNORDERED_ACCESS_VIEW_DESC u{}; u.Format=k?DXGI_FORMAT_R16G16B16A16_FLOAT:DXGI_FORMAT_R32G32B32A32_FLOAT; u.ViewDimension=D3D12_UAV_DIMENSION_TEXTURE2DARRAY; u.Texture2DArray.ArraySize=k?PT_SLICES:2;
            device->CreateUnorderedAccessView(k?ptImg.Get():ptGeo.Get(),nullptr,&u,slot(4+k)); }
        for(UINT k=0;k<2;++k){ D3D12_UNORDERED_ACCESS_VIEW_DESC u{}; u.ViewDimension=D3D12_UAV_DIMENSION_BUFFER; u.Buffer.NumElements=k?64:(pathAble?W*H*2:1); u.Buffer.StructureByteStride=k?4:16;
            device->CreateUnorderedAccessView(k?ptState.Get():ptRes.Get(),nullptr,&u,slot(6+k)); }
        { D3D12_SHADER_RESOURCE_VIEW_DESC sv{}; sv.Format=DXGI_FORMAT_R8G8B8A8_UNORM; sv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY; sv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
          sv.Texture2DArray.MipLevels=pathAble?9:1; sv.Texture2DArray.ArraySize=pathAble?texHead[1]:1; device->CreateShaderResourceView(specMaps.Get(),&sv,slot(8)); }
        for(UINT k=0;k<2;++k){ D3D12_SHADER_RESOURCE_VIEW_DESC sv{}; sv.ViewDimension=D3D12_SRV_DIMENSION_BUFFER; sv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sv.Buffer.NumElements=!pathAble?1:(k?lightCount:texHead[1]); sv.Buffer.StructureByteStride=16; device->CreateShaderResourceView(k?lightBuf.Get():matRules.Get(),&sv,slot(9+k)); } }
    {   const UINT step=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto slot=[&](UINT k){ D3D12_CPU_DESCRIPTOR_HANDLE h=heap->GetCPUDescriptorHandleForHeapStart(); h.ptr+=(SIZE_T)step*k; return h; };
        D3D12_SHADER_RESOURCE_VIEW_DESC sv{}; sv.ViewDimension=D3D12_SRV_DIMENSION_BUFFER; sv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Buffer.NumElements=lightgrid::MAX_LIGHTS; sv.Buffer.StructureByteStride=64; device->CreateShaderResourceView(allBuf.Get(),&sv,slot(11));
        sv.Format=DXGI_FORMAT_R32_TYPELESS; sv.Buffer.NumElements=(UINT)(lightgrid::BYTES/4); sv.Buffer.StructureByteStride=0; sv.Buffer.Flags=D3D12_BUFFER_SRV_FLAG_RAW; device->CreateShaderResourceView(gridBuf.Get(),&sv,slot(12)); }
    // pipeline
    D3D12_DESCRIPTOR_RANGE range[6]{};
    range[5].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range[5].NumDescriptors=3; range[5].BaseShaderRegister=14; range[5].OffsetInDescriptorsFromTableStart=11;
    range[2].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range[2].NumDescriptors=2; range[2].BaseShaderRegister=7; range[2].OffsetInDescriptorsFromTableStart=2;
    range[3].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_UAV; range[3].NumDescriptors=4; range[3].BaseShaderRegister=2; range[3].OffsetInDescriptorsFromTableStart=4;
    range[4].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range[4].NumDescriptors=3; range[4].BaseShaderRegister=9; range[4].OffsetInDescriptorsFromTableStart=8;
    range[0].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_UAV; range[0].NumDescriptors=1; range[0].BaseShaderRegister=0; range[0].OffsetInDescriptorsFromTableStart=0;
    range[1].RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range[1].NumDescriptors=1; range[1].BaseShaderRegister=5; range[1].OffsetInDescriptorsFromTableStart=1;
    D3D12_ROOT_PARAMETER params[9]{};
    params[8].ParameterType=D3D12_ROOT_PARAMETER_TYPE_UAV; params[8].Descriptor.ShaderRegister=1;   // irradiance probes (u1)
    for(int i=0;i<4;++i){ params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV; params[i].Descriptor.ShaderRegister=i; }
    params[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; params[4].DescriptorTable={6,range};
    params[5].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; params[5].Constants={0,0,48};
    params[6].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV; params[6].Descriptor.ShaderRegister=4;   // dynPositions (t4)
    D3D12_STATIC_SAMPLER_DESC ss{}; ss.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR; ss.AddressU=D3D12_TEXTURE_ADDRESS_MODE_WRAP; ss.AddressV=ss.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP; ss.ShaderRegister=0; ss.ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL; ss.MaxLOD=D3D12_FLOAT32_MAX;
    params[7].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV; params[7].Descriptor.ShaderRegister=6;   // emitters (t6)
    D3D12_STATIC_SAMPLER_DESC samplers[2]={ss,ss}; samplers[1].AddressV=samplers[1].AddressW=D3D12_TEXTURE_ADDRESS_MODE_WRAP; samplers[1].ShaderRegister=1;   // surfaces repeat
    D3D12_ROOT_SIGNATURE_DESC rs{}; rs.NumParameters=9; rs.pParameters=params; rs.NumStaticSamplers=2; rs.pStaticSamplers=samplers;
    ComPtr<ID3DBlob> ser,err; check(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&ser,&err),"serialize rs");
    ComPtr<ID3D12RootSignature> root; check(device->CreateRootSignature(0,ser->GetBufferPointer(),ser->GetBufferSize(),IID_PPV_ARGS(&root)),"root");
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd{}; pd.pRootSignature=root.Get(); pd.CS={shader.data(),shader.size()};
    ComPtr<ID3D12PipelineState> pso; check(device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&pso)),"pipeline");
    // Camera-local irradiance probes. One quarter is traced per helper frame.
    constexpr UINT PROBES=24*24*8, PROBE_FLOATS=148;
    auto probeShader=read(exeDir/"probes.dxil");
    D3D12_COMPUTE_PIPELINE_STATE_DESC ppd{}; ppd.pRootSignature=root.Get(); ppd.CS={probeShader.data(),probeShader.size()};
    ComPtr<ID3D12PipelineState> probePso; check(device->CreateComputePipelineState(&ppd,IID_PPV_ARGS(&probePso)),"probe pipeline");
    // the path tracer's passes (pathtrace.hlsl), in the order they run
    ComPtr<ID3D12PipelineState> ptPso[8];
    if(pathAble){ const char* names[8]={"pt_trace","pt_temporal","pt_filter0","pt_filter1","pt_filter2","pt_filter3","pt_expose","pt_final"};
        for(int i=0;i<8;++i){ auto code=read(exeDir/(std::string(names[i])+".dxil")); D3D12_COMPUTE_PIPELINE_STATE_DESC d{}; d.pRootSignature=root.Get(); d.CS={code.data(),code.size()};
            check(device->CreateComputePipelineState(&d,IID_PPV_ARGS(&ptPso[i])),names[i]); } }
    float lastCam[16]{}; uint32_t pathFrame=0; bool pathBefore=false; std::vector<float> lastActors; float lastInfo[3]{};
    constexpr UINT64 FOG_MAX=128*72*48;   // the fog cells live behind the probes (helper.hlsl)
    auto fogScatterShader=read(exeDir/"fog_scatter.dxil"), fogSumShader=read(exeDir/"fog_integrate.dxil");
    D3D12_COMPUTE_PIPELINE_STATE_DESC fpd{}; fpd.pRootSignature=root.Get(); fpd.CS={fogScatterShader.data(),fogScatterShader.size()};
    ComPtr<ID3D12PipelineState> fogScatterPso, fogSumPso; check(device->CreateComputePipelineState(&fpd,IID_PPV_ARGS(&fogScatterPso)),"fog pipeline");
    fpd.CS={fogSumShader.data(),fogSumShader.size()}; check(device->CreateComputePipelineState(&fpd,IID_PPV_ARGS(&fogSumPso)),"fog sum pipeline");
    constexpr UINT64 probeBytes=(UINT64)PROBES*PROBE_FLOATS*sizeof(float);
    auto probeBuf=buffer(probeBytes+(16+FOG_MAX*8)*sizeof(float),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    auto previousProbes=buffer(probeBytes,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
        view.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Buffer.NumElements=PROBES*PROBE_FLOATS;
        view.Buffer.StructureByteStride=sizeof(float);
        auto descriptor=heap->GetCPUDescriptorHandleForHeapStart();
        descriptor.ptr+=13ull*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        device->CreateShaderResourceView(previousProbes.Get(),&view,descriptor);
    }
    D3D12_QUERY_HEAP_DESC qh{}; qh.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count=2; ComPtr<ID3D12QueryHeap> qheap; check(device->CreateQueryHeap(&qh,IID_PPV_ARGS(&qheap)),"query heap");
    auto qbuf=buffer(16,D3D12_HEAP_TYPE_READBACK,D3D12_RESOURCE_STATE_COPY_DEST);
    UINT64 freq=0; check(queue->GetTimestampFrequency(&freq),"freq");
    // shared memory with the plugin
    HANDLE map=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(RtShared),L"Local\\BO2RT_Shared_v2");
    if(!map) throw std::runtime_error("cannot create shared memory");
    auto* sh=static_cast<RtShared*>(MapViewOfFile(map,FILE_MAP_ALL_ACCESS,0,0,sizeof(RtShared)));
    if(!sh) throw std::runtime_error("cannot map shared memory");
    sh->fxPad[1]=0;   // sequence for the completed texture and its camera
    sh->magic=0x42325254; sh->version=2; sh->pad=0x4d41504cu;  // map light record support
    timeBeginPeriod(1);   // the idle Sleep(1) otherwise lasts up to 16 ms, delaying every frame the plugin asks for
    std::cout<<"READY: waiting for the plugin (Ctrl+C or kill to stop)\n"<<std::flush;
    uint32_t dupFor=0; sh->texHandle[0]=sh->texHandle[1]=0; sh->fxPad[0]=0;
    uint32_t actorCountStat=0;
    uint32_t lastFrame=sh->frameId, produced=0; ULONGLONG lastBeat=0, statTick=GetTickCount64(); unsigned statFrames=0; double statGpu=0, statWall=0; unsigned statWaits=0, statGaveUp=0; double statWaitMs=0;   // (the last three: waits for the plugin's reads of a texture, below)
    auto lastTraceStart=std::chrono::steady_clock::now();   // for the plugin's limit on traces a second
    auto shareHold=std::chrono::steady_clock::time_point{};   // (v712) no trace starts before this: the plugin's limit on the share of the video card (sceneLightPad[2]), see below
    double busyAvg=0, statBusy=0; unsigned statActRetries=0, statActKept=0, statActAhead=0;   // average time a trace kept the GPU; for the log: copies of the players made again, times the earlier players stayed, times the next frame's camera was taken
    for(;;){
        const ULONGLONG now=GetTickCount64();
        if(now-lastBeat>100){ sh->heartbeat=sh->heartbeat+1; lastBeat=now; }
        // give the (32-bit) plugin process its own handles to the two shared textures
        if(sh->pluginPid && sh->pluginPid!=dupFor){
            HANDLE proc=OpenProcess(PROCESS_DUP_HANDLE,FALSE,sh->pluginPid);
            if(proc){
                HANDLE d0=nullptr,d1=nullptr;
                if(DuplicateHandle(GetCurrentProcess(),handles[0],proc,&d0,0,FALSE,DUPLICATE_SAME_ACCESS)&&
                   DuplicateHandle(GetCurrentProcess(),handles[1],proc,&d1,0,FALSE,DUPLICATE_SAME_ACCESS)){
                    sh->texHandle[0]=(uint32_t)(uintptr_t)d0; sh->texHandle[1]=(uint32_t)(uintptr_t)d1; dupFor=sh->pluginPid;
                    std::cout<<"Duplicated texture handles into process "<<dupFor<<'\n'<<std::flush;
                } else std::cerr<<"DuplicateHandle failed: "<<GetLastError()<<'\n';
                CloseHandle(proc);
            } else std::cerr<<"OpenProcess failed: "<<GetLastError()<<'\n';
        }
        uint32_t f=sh->frameId;   // (not const: a trace may take the next frame's camera, see the players below)
        if(f==lastFrame||sh->width!=W||sh->height!=H){ Sleep(1); continue; }
        // The plugin may ask for at most so many traces a second (fxPad[2], 0: every frame it publishes). The frames in between
        // are left out, and the newest one is taken when the time is up: the GPU is shared with the game, and this is its share.
        if(const uint32_t rate=sh->fxPad[2]; rate>0 && rate<=240 && std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-lastTraceStart).count()<1000.0/rate){ Sleep(1); continue; }
        // (v712) The plugin may also ask that the helper keeps the video card busy for no more than a share of the time (sceneLightPad[2],
        // percent, 0: no limit). After a trace that kept it B ms, the next one starts B x (100 / share - 1) ms later. A big scene (a crowd,
        // many lamps) makes every trace long, so they come less often and the game's own frames keep their pace; a light scene is not slowed.
        if(std::chrono::steady_clock::now()<shareHold){ Sleep(1); continue; }
        lastFrame=f;
        auto wall0=std::chrono::steady_clock::now(); lastTraceStart=wall0;
        float cam[16],sun[4],sunColor[4],sky[4],misc[4];
        std::memcpy(cam,sh->cam,64); std::memcpy(sun,sh->sun,16); std::memcpy(sunColor,sh->sunColor,16); std::memcpy(sky,sh->sky,16); std::memcpy(misc,sh->misc,16);
        const UINT idx=(++produced)&1;
        UINT cb[48]{}; std::memcpy(cb,cam,64); std::memcpy(cb+16,sun,16); std::memcpy(cb+20,sunColor,16); std::memcpy(cb+24,sky,16); std::memcpy(cb+28,misc,16);
        cb[32]=W; cb[33]=H; cb[34]=f; cb[35]=normalsAt;
        {   // lighting environment parameters (envA: tint * scale, mode; envB: rotation) and, when it changed, its pixels
            float envp[8]; std::memcpy(envp,sh->envp,32);
            float envA[4]={envp[3]*envp[2],envp[4]*envp[2],envp[5]*envp[2],envp[0]}, envB[4]={envp[1],0,0,0};
            std::memcpy(cb+36,envA,16); std::memcpy(cb+40,envB,16);
            if(envp[0]>0.5f && envp[6]!=lastEnvVersion){
                void* p=nullptr; D3D12_RANGE e{}; check(envUpload->Map(0,&e,&p),"map environment"); std::memcpy(p,sh->env,64*32*8); envUpload->Unmap(0,nullptr);
                D3D12_RESOURCE_BARRIER eb{}; eb.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; eb.Transition={envTex.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST};
                list->ResourceBarrier(1,&eb);
                D3D12_TEXTURE_COPY_LOCATION dst{}, src{}; dst.pResource=envTex.Get(); dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex=0;
                src.pResource=envUpload.Get(); src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint.Footprint={DXGI_FORMAT_R16G16B16A16_FLOAT,64,32,1,64*8};
                list->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
                std::swap(eb.Transition.StateBefore,eb.Transition.StateAfter); list->ResourceBarrier(1,&eb);
                lastEnvVersion=envp[6];
            }
        }
        std::memcpy(cb+44,sh->fog,16);
        std::memcpy(emMapped+MAXE*16,sh->fogMore,64);   // the other fog controls ride behind the last emitter (the root signature is full)
        std::memcpy(emMapped+cloudEntry*16,sh->cloud,32);   // clouds and the probes' light history (time of day)
        std::memcpy(emMapped+(cloudEntry+1)*16,sh->skySh,64);   // the sky as spherical harmonics (SKY_ENTRY)
        {   // smoke: copied as the plugin last wrote it (seqlock); switched off when the plugin stops writing (demo paused on another
            // screen, ray tracing off) so old smoke never lingers
            static uint32_t lastSeq=0; static UINT quiet=0; bool on=false;
            if(smoke){ for(int tries=0;tries<3;++tries){ const uint32_t s1=smoke->seq; if(s1&1u) continue; MemoryBarrier();
                const UINT w=smoke->width, h=smoke->height; const bool enabled=smoke->enabled!=0 && w && h && (UINT64)w*h<=SMOKE_MAX_CELLS;
                if(enabled){ std::memcpy(emMapped+smokeEntry*16,smoke->camera,64); const float prm[4]={smoke->params[0],smoke->params[1],(float)w,(float)h};
                    std::memcpy(emMapped+(smokeEntry+1)*16,prm,16); std::memcpy(emMapped+(smokeEntry+2)*16,smoke->cells,(size_t)w*h*8); }
                MemoryBarrier(); if(smoke->seq==s1){ on=enabled; if(s1!=lastSeq){ lastSeq=s1; quiet=0; } else ++quiet; break; } } }
            if(quiet>30) on=false;
            emMapped[(smokeEntry+1)*16+4]=on?1.0f:0.0f;
        }
        {   // and behind the path settings the effect lights: their number, then one entry each
            const float count[4]={(float)std::min<uint32_t>(sh->fxCount,16),0,0,0};
            std::memcpy(emMapped+(MAXE+3)*16,count,16);
            for(int i=0;i<16;++i) std::memcpy(emMapped+(MAXE+4+i)*16,sh->fxLights[i],32);
        }
        {
            const uint32_t count = std::min<uint32_t>(sh->sceneLightCount, 8u);
            emMapped[sceneLightEntry * 16] = static_cast<float>(count);
            for (uint32_t i = 0; i < count; ++i)
                std::memcpy(emMapped + (sceneLightEntry + 1 + i) * 16, sh->sceneLights[i], 48);
        }
        // this frame's emitter list (seqlock like the actors; on a torn read the previous list stays)
        if(em){ for(int tries=0;tries<3;++tries){ const uint32_t s1=em->seq; if(s1&1u)continue; MemoryBarrier(); const UINT n=std::min<UINT>(em->count,MAXE);
            static float scratch[MAXE*16]; if(n)std::memcpy(scratch,em->data,(size_t)n*64); MemoryBarrier(); if(em->seq==s1){ if(n)std::memcpy(emMapped,scratch,(size_t)n*64); emitterCount=n; break; } } }
        { const float count=emitterOff?0.0f:(float)std::min<UINT>(emitterCount,128); std::memcpy(cb+41,&count,4); }
        if(all){   // every light with its live colour, and now and then a fresh ranking per grid cell
            for(int tries=0;tries<3;++tries){ const uint32_t s1=all->seq; if(s1&1u)continue; MemoryBarrier(); const UINT n=std::min<UINT>(all->count,lightgrid::MAX_LIGHTS);
                if(n)std::memcpy(allCopy.data(),all->data,(size_t)n*64); MemoryBarrier(); if(all->seq==s1){ allCount=n; break; } }
            auto copy=[&](ID3D12Resource* to,ID3D12Resource* from,UINT64 bytes){
                list->CopyBufferRegion(to,0,from,0,bytes);
                D3D12_RESOURCE_BARRIER b{}; b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition={to,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE}; list->ResourceBarrier(1,&b); };
            if(allCount){ std::memcpy(allMapped,allCopy.data(),(size_t)allCount*64); copy(allBuf.Get(),allUp.Get(),(UINT64)allCount*64); }
            if(grid.finished()){
                if(grid.input.size()/16==allCount){ std::memcpy(gridMapped,grid.output.data(),grid.output.size()*4); copy(gridBuf.Get(),gridUp.Get(),grid.output.size()*4); gridCount=allCount;
                    if(gridLogged!=allCount){ gridLogged=allCount; std::cout<<"Light grid: "<<allCount<<" lights, "<<grid.output[4]<<" x "<<grid.output[5]<<" x "<<grid.output[6]<<" cells\n"<<std::flush; } }
            }
            if(gridCount && gridCount!=allCount){ std::memset(gridMapped,0,lightgrid::HEADER); copy(gridBuf.Get(),gridUp.Get(),lightgrid::HEADER); gridCount=0; }   // another map: the old lists are void
            if(allCount && !grid.busy && (gridCount!=allCount || now-gridTick>2000)){ grid.start(allCopy.data(),allCount); gridTick=now; }
        }
        { const uint32_t glassWhere=glassBlas?glassAt:0u; std::memcpy(cb+42,&glassWhere,4); }
        cb[28]=glassNormalsAt;   // byte offset of packed glass corner normals
        cb[43]=uvAt;   // byte offset of the texture coordinates (0: no textures)
        // this frame's posed actors: copy out of shared memory (seqlock), rebuild the dynamic BLAS, then the TLAS with the static map + actors
        // (v710) The plugin spends over a millisecond of every game frame writing them, and three tries in a row all fell inside one
        // such write about once in a dozen traces: that trace then had no players at all, and they went dark for a frame or two,
        // a flicker a few times a second. Now it waits for the write to end, and if it still cannot read them the players of the
        // trace before stay.
        // (v712) With a crowd the write lasts several milliseconds of every frame and the copy took longer still (13 MB into memory the
        // video card reads), so the plugin's next write often began inside the copy. The copy went straight into the buffer the video card
        // builds from, and when the time ran out the torn one stayed: half its players a frame ahead of the rest. Now the copy is made in
        // ordinary memory (quick) and reaches the buffer only when the plugin did not write over it meanwhile, and the helper waits 12 ms.
        static UINT lastActorVerts=0;
        static std::vector<char> actScratch;   // positions (n x 12 bytes), then one packed normal each (n x 4), then one colour each (n x 4)
        UINT actorVerts=lastActorVerts;
        if(act){ LARGE_INTEGER actFreq, actStart; QueryPerformanceFrequency(&actFreq); QueryPerformanceCounter(&actStart);
          bool clean=false; uint32_t stamp=0;
          for(int tries=0;;++tries){
            if(tries>=3){ LARGE_INTEGER now; QueryPerformanceCounter(&now); if((now.QuadPart-actStart.QuadPart)*1000>=actFreq.QuadPart*12) break; SwitchToThread(); }
            const uint32_t s1=act->seq; if(s1&1u)continue; MemoryBarrier(); const UINT n=std::min<UINT>(act->vertexCount,MAXV)/3*3; const uint32_t st=act->frame;
            if(n){ if(actScratch.empty()) actScratch.resize((size_t)MAXV*20);
                std::memcpy(actScratch.data(),act->verts,(size_t)n*12);
                if(actNormals){ std::memcpy(actScratch.data()+(size_t)n*12,actNormals,(size_t)n*4); std::memcpy(actScratch.data()+(size_t)n*16,actNormals+MAXV,(size_t)n*4); } }
            MemoryBarrier();
            if(act->seq==s1){   // nobody wrote while this was copied: it is one frame of players
                if(n){ std::memcpy(dynMapped,actScratch.data(),(size_t)n*12);
                    if(actNormals){ std::memcpy(reinterpret_cast<char*>(dynMapped)+(size_t)MAXV*12,actScratch.data()+(size_t)n*12,(size_t)n*4); std::memcpy(reinterpret_cast<char*>(dynMapped)+(size_t)MAXV*16,actScratch.data()+(size_t)n*16,(size_t)n*4); } }
                actorVerts=n; lastActorVerts=n; actorCountStat=act->actors; stamp=st; clean=true; break; }
            ++statActRetries; }
          if(!clean) ++statActKept;
          // (v712) The plugin writes the players, then, some milliseconds later in the same frame, the camera of that frame, and stamps the
          // players with the number it is about to give that frame (bit 31 set). A trace that began in between had the camera of the frame
          // before and the players of this one: they stood one frame of their movement away from where the plugin looks for them. With the
          // video card busy the helper begins its traces at any moment, and about a third of them fell in that gap. It now takes the camera
          // of the players' own frame, as soon as the plugin has published it.
          if(clean && (stamp&0x80000000u)){
            const uint32_t want=stamp&0x7fffffffu, ahead=(want-(f&0x7fffffffu))&0x7fffffffu;
            if(ahead>=1 && ahead<=8){
              const auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(20);
              auto reached=[&]{ return (((sh->frameId&0x7fffffffu)-want)&0x7fffffffu)<0x40000000u; };
              while(!reached() && std::chrono::steady_clock::now()<until) SwitchToThread();
              if(reached()){ MemoryBarrier(); f=sh->frameId; lastFrame=f; std::memcpy(cam,sh->cam,64); std::memcpy(cb,cam,64); cb[34]=f; ++statActAhead; } } } }
        {
            if(actorVerts){
                D3D12_RAYTRACING_GEOMETRY_DESC g2=dg; g2.Triangles.VertexCount=actorVerts;
                D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS d2=din; d2.pGeometryDescs=&g2;
                static UINT builtVerts=0, sinceBuild=0;
                const bool refit=actorVerts==builtVerts && sinceBuild<30;
                if(refit) d2.Flags|=D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE; else { builtVerts=actorVerts; sinceBuild=0; }
                ++sinceBuild;
                D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bd{}; bd.Inputs=d2; bd.DestAccelerationStructureData=dynBlas->GetGPUVirtualAddress(); bd.ScratchAccelerationStructureData=dynScratch->GetGPUVirtualAddress();
                if(refit) bd.SourceAccelerationStructureData=dynBlas->GetGPUVirtualAddress();   // in place
                list->BuildRaytracingAccelerationStructure(&bd,0,nullptr); uav(dynBlas.Get());
            }
            std::memset(instMapped,0,3*sizeof(D3D12_RAYTRACING_INSTANCE_DESC));
            instMapped[0].Transform[0][0]=instMapped[0].Transform[1][1]=instMapped[0].Transform[2][2]=1; instMapped[0].InstanceMask=1; instMapped[0].InstanceID=0; instMapped[0].AccelerationStructure=blas->GetGPUVirtualAddress();
            if(actorVerts){ instMapped[1].Transform[0][0]=instMapped[1].Transform[1][1]=instMapped[1].Transform[2][2]=1; instMapped[1].InstanceMask=1; instMapped[1].InstanceID=1; instMapped[1].AccelerationStructure=dynBlas->GetGPUVirtualAddress(); }
            UINT instances=actorVerts?2:1;
            if(glassBlas){ auto& gi=instMapped[instances++]; gi.Transform[0][0]=gi.Transform[1][1]=gi.Transform[2][2]=1; gi.InstanceMask=2; gi.InstanceID=2; gi.AccelerationStructure=glassBlas->GetGPUVirtualAddress(); }
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS t2=tin; t2.NumDescs=instances;
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC td2{}; td2.Inputs=t2; td2.DestAccelerationStructureData=tlas->GetGPUVirtualAddress(); td2.ScratchAccelerationStructureData=tlasScratch->GetGPUVirtualAddress();
            list->BuildRaytracingAccelerationStructure(&td2,0,nullptr); uav(tlas.Get());
        }
        ID3D12DescriptorHeap* heaps[]={heap.Get()}; list->SetDescriptorHeaps(1,heaps);
        list->SetPipelineState(pso.Get()); list->SetComputeRootSignature(root.Get());
        list->SetComputeRootShaderResourceView(6,dynVB->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(7,emBuf->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(0,tlas->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(1,vertices->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(2,triMat->GetGPUVirtualAddress());
        list->SetComputeRootShaderResourceView(3,matColor->GetGPUVirtualAddress());
        list->SetComputeRootDescriptorTable(4,heap->GetGPUDescriptorHandleForHeapStart());
        list->SetComputeRoot32BitConstants(5,48,cb,0);
        list->SetComputeRootUnorderedAccessView(8,probeBuf->GetGPUVirtualAddress());
        const bool pathNow=pathAble && sh->pathMode!=0;
        if(pathNow){   // history is kept in two halves that take turns, so these frames are counted here (the game's ids can skip)
            ++pathFrame; cb[34]=pathFrame; list->SetComputeRoot32BitConstants(5,48,cb,0);
            const float dx=cam[0]-lastCam[0], dy=cam[1]-lastCam[1], dz=cam[2]-lastCam[2], same=cam[4]*lastCam[4]+cam[5]*lastCam[5]+cam[6]*lastCam[6];
            const bool cut=!pathBefore || dx*dx+dy*dy+dz*dz>300.0f*300.0f || same<0.6f;
            std::memcpy(emMapped+(MAXE+1)*16,cut?cam:lastCam,64);
            // measuring (environment PT_TEST): 1 = as if always moving (short history), 2 = as if every frame were a cut
            static const int test=[]{ char v[8]{}; return GetEnvironmentVariableA("PT_TEST",v,8)?atoi(v):0; }();
            const float info[4]={(float)lightCount,cut||test==2?1.0f:0.0f,sh->pathExposure,sh->pathGlow>0?sh->pathGlow:1.0f};
            std::memcpy(emMapped+(MAXE+2)*16,info,16);
            // nothing moved (camera, players, settings): the shader may then keep adding frames up
            const bool samePlayers=lastActors.size()==(size_t)actorVerts*3 && (!actorVerts || std::memcmp(lastActors.data(),act->verts,(size_t)actorVerts*12)==0);
            const float settings[3]={sh->pathExposure,sh->pathGlow,sh->sun[3]};
            const float still[4]={(!test && !cut && samePlayers && std::memcmp(cam,emMapped+(MAXE+1)*16,64)==0 && std::memcmp(settings,lastInfo,12)==0)?1.0f:0.0f,0,0,0};
            std::memcpy(emMapped+(MAXE+2)*16+4,still,16);
            if(!samePlayers && act) lastActors.assign(act->verts,act->verts+(size_t)actorVerts*3);   // read from shared memory: the upload buffer is slow to read
            std::memcpy(lastInfo,settings,12);
            std::memcpy(lastCam,cam,64);
        }
        pathBefore=pathNow;
        list->EndQuery(qheap.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0);
        // Freeze the previous probe records before any group writes new ones. Fog history stays in place.
        D3D12_RESOURCE_BARRIER probeCopy[2]{};
        probeCopy[0].Type=probeCopy[1].Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        probeCopy[0].Transition={probeBuf.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE};
        probeCopy[1].Transition={previousProbes.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST};
        list->ResourceBarrier(2,probeCopy);
        list->CopyBufferRegion(previousProbes.Get(),0,probeBuf.Get(),0,probeBytes);
        for(auto& barrier:probeCopy) std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter);
        list->ResourceBarrier(2,probeCopy);

        // Game frame IDs can skip, so cycle through all four groups by completed helper frames.
        list->SetComputeRoot32BitConstant(5,produced,34);
        list->SetPipelineState(probePso.Get());
        list->Dispatch(PROBES/4,1,1);
        uav(probeBuf.Get());
        list->SetComputeRoot32BitConstant(5,cb[34],34);
        if(pathNow){
            const UINT gx=(W+7)/8, gy=(H+7)/8;
            for(int i=0;i<8;++i){ list->SetPipelineState(ptPso[i].Get()); if(i==6) list->Dispatch(1,1,1); else list->Dispatch(gx,gy,1); uav(nullptr); }
        } else {
        {   const bool full=(UINT64)(W/2)*(H/2)>=FOG_MAX; const UINT gx=full?128:80, gy=full?72:45, gz=full?48:32;
            if(sh->fog[0]>0){ list->SetPipelineState(fogScatterPso.Get()); list->Dispatch((gx*gy*gz+63)/64,1,1); uav(probeBuf.Get()); }
            list->SetPipelineState(fogSumPso.Get()); list->Dispatch((gx+7)/8,(gy+7)/8,1); uav(probeBuf.Get()); }
        list->SetPipelineState(pso.Get());
        list->Dispatch((W+7)/8,(H+7)/8,1);
        }
        list->EndQuery(qheap.Get(),D3D12_QUERY_TYPE_TIMESTAMP,1);
        const auto busy0=std::chrono::steady_clock::now();
        flush(true);   // the trace itself; its result goes into the shared texture below, once the plugin is through reading what that texture held
        const double traceBusyMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-busy0).count();   // (v712) how long it kept the GPU, builds and passes
        {   // The plugin may still have frames in its GPU queue that read this texture (the one it was told to use two traces ago), and the
            // textures have no lock: copying over it now would light those frames with a newer trace than the camera they reproject with.
            // sceneLightPad[slot] counts the plugin's frames that read the slot (low half) and those its GPU got past (high half).
            // Wait for the halves to meet, 45 ms at most so that a plugin that stopped asking can not hold this up. (An older plugin leaves both at 0.)
            const volatile uint32_t* word=&sh->sceneLightPad[idx];
            auto behind=[&]{ const uint32_t v=*word; return (v&0xffffu)!=(v>>16); };
            if(behind()){
                const auto waitFrom=std::chrono::steady_clock::now(); ++statWaits;
                while(behind()){
                    if(std::chrono::steady_clock::now()-waitFrom>std::chrono::milliseconds(45)){ ++statGaveUp; break; }
                    Sleep(1);
                }
                statWaitMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-waitFrom).count();
            }
        }
        {   // private UAV result -> shared texture
            D3D12_RESOURCE_BARRIER cb2[2]{}; cb2[0].Type=cb2[1].Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            cb2[0].Transition={work.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_COPY_SOURCE};
            cb2[1].Transition={tex[idx].Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_COPY_DEST};
            list->ResourceBarrier(2,cb2);
            list->CopyResource(tex[idx].Get(),work.Get());
            std::swap(cb2[0].Transition.StateBefore,cb2[0].Transition.StateAfter); std::swap(cb2[1].Transition.StateBefore,cb2[1].Transition.StateAfter);
            list->ResourceBarrier(2,cb2);
        }
        list->ResolveQueryData(qheap.Get(),D3D12_QUERY_TYPE_TIMESTAMP,0,2,qbuf.Get(),0);
        flush(true);
        { D3D12_RANGE r{0,16}; void* d=nullptr; if(SUCCEEDED(qbuf->Map(0,&r,&d))){ UINT64 t[2]; std::memcpy(t,d,16); D3D12_RANGE n{}; qbuf->Unmap(0,&n); statGpu+=(t[1]-t[0])*1000.0/freq; } }
        auto* completedSequence=reinterpret_cast<volatile LONG*>(&sh->fxPad[1]);
        InterlockedIncrement(completedSequence);
        sh->fxPad[0]=1;   // tells the plugin that this helper traces the effect lights and fills the particle light
        std::memcpy(sh->doneCam,cam,64); sh->doneIndex=idx; sh->doneMode=pathNow?1u:0u;
        sh->doneFrame=f;
        InterlockedIncrement(completedSequence);
        statWall+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-wall0).count(); ++statFrames; statBusy+=traceBusyMs;
        {   // (v712) the next trace waits so that the helper keeps the video card busy for the plugin's share of the time at most (see the top of the loop)
            const uint32_t share=sh->sceneLightPad[2];
            const double sample=(std::min)(traceBusyMs,150.0);   // (the first traces after start-up take seconds: they must not hold the rest back)
            busyAvg=busyAvg>0?busyAvg*0.7+sample*0.3:sample;
            shareHold=(share>=1 && share<=99)?std::chrono::steady_clock::now()+std::chrono::microseconds((long long)((std::min)(busyAvg*(100.0/share-1.0),400.0)*1000.0)):std::chrono::steady_clock::time_point{};
        }
        // safety: a frame that keeps the GPU too long can reset the graphics driver. Drop the glowing-surface lights if frames get slow.
        // (frames right after start-up are ignored; the lights come back after 5 s, and stay off after the third time)
        { static double lastTotal=0; static unsigned slow=0, trips=0; static ULONGLONG offSince=0; if(statReset){ lastTotal=0; statReset=false; } const double ms=statGpu-lastTotal; lastTotal=statGpu;
          if(produced>120 && ms>90) ++slow; else if(slow) --slow;
          if(slow>=5 && !emitterOff){ emitterOff=true; offSince=GetTickCount64(); ++trips; slow=0; std::cout<<"GPU frames above 90 ms: emitter lights switched off (time "<<trips<<")\n"<<std::flush; }
          if(emitterOff && trips<3 && GetTickCount64()-offSince>5000){ emitterOff=false; std::cout<<"Emitter lights on again\n"<<std::flush; } }
        if(GetTickCount64()-statTick>2000){
            std::cout<<std::fixed<<std::setprecision(2)<<statFrames/2.0<<" frames/s, GPU "<<statGpu/statFrames<<" ms, wall "<<statWall/statFrames<<" ms per frame, actors "<<actorCountStat<<" (last frame "<<actorVerts/3<<" triangles), reads waited "<<statWaits<<" times ("<<(statWaits?statWaitMs/statWaits:0.0)<<" ms each), gave up "<<statGaveUp
                <<", players copied again "<<statActRetries<<" times, earlier players kept "<<statActKept<<" times, next frame's camera taken "<<statActAhead<<" times, a trace kept the GPU "<<statBusy/statFrames<<" ms"
                <<(sh->sceneLightPad[2]>=1&&sh->sceneLightPad[2]<=99?" (share limit "+std::to_string(sh->sceneLightPad[2])+" %)":std::string(" (no share limit)"))<<"\n"<<std::flush;
            statTick=GetTickCount64(); statFrames=0; statGpu=statWall=statBusy=0; statWaits=statGaveUp=0; statWaitMs=0; statActRetries=statActKept=statActAhead=0; statReset=true;
        }
    }
 }catch(const std::exception& e){ std::cerr<<e.what()<<'\n'; return 1; }
}
