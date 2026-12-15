#include "StdInclude.hpp"
#include "Lights.hpp"

#include "Addresses.hpp"
#include "Bones.hpp"
#include "Functions.hpp"
#include "Props.hpp"
#include "Components/Actors.hpp"
#include "Components/BoneCameraLogic.hpp"
#include "Components/CaptureManager.hpp"
#include "Components/LightLogic.hpp"
#include "Components/Lights.hpp"
#include "Components/Playback.hpp"
#include "D3D11.hpp"
#include "Mod.hpp"
#include "SceneSampler43.hpp"
#ifdef IRIS_RT
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <tuple>
#include "Utilities/HookManager.hpp"
#include "Utilities/MathUtils.hpp"
#endif

namespace IWXMVM::T6::Lights
{
    namespace
    {
        namespace LightLogic = Components::LightLogic;

        constexpr float PLACE_AHEAD = 120.0f;

        std::optional<std::uint32_t> sceneGeneration;
        std::vector<Types::Actor> scene;
        // where each light on a bone was put last, eased toward its bone with its Steady, and the tick it was at
        struct Followed
        {
            LightLogic::Placed placed;
            std::uint32_t tick;
        };
        std::map<std::uint32_t, Followed> followed;
        std::optional<std::uint32_t> lastTick;
        bool wasCapturing = false;
        bool loggedFirst = false;

#ifdef IRIS_RT
        bool geometryCaptured = false;
        int framesBeforeCapture = 0;

        // Vehicles the map shows as objects of their own rather than as part of the map (the nightclub's display sports
        // cars): entities whose only model is a civilian vehicle, where they stand when the scene is captured. Every other
        // vehicle (driven, destructible, killstreak) is captured every frame by RtActors, so it follows its live pose and
        // model; these civilian display cars are skipped there and stay in the static scene (RtActors.inl, captureAll).
        struct Vehicle { const std::uint8_t* model; glm::vec3 origin; glm::mat3 axis; };
        std::vector<Vehicle> FindVehicles()
        {
            std::vector<Vehicle> found;
            const auto* entities=*reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().cgEntities());
            if(!entities)return found;
            typedef const std::uint8_t*(__cdecl * Com_GetClientDObj_t)(int handle,int localClientNum);
            const auto getObject=reinterpret_cast<Com_GetClientDObj_t>(GetGameAddresses().Com_GetClientDObj());
            for(int e=18;e<1024;++e) {
                const auto* object=getObject(e,0);
                if(!object || IsBadReadPtr(object,0x7c) || object[9]!=1)continue;   // [9]: how many models it has
                const std::uint8_t* const* models=nullptr; std::memcpy(&models,object+0x78,4);
                if(!models || IsBadReadPtr(models,4) || !*models || IsBadReadPtr(*models,0xd0))continue;
                const char* name=nullptr; std::memcpy(&name,*models,4);
                if(!name || IsBadReadPtr(name,16) || std::strncmp(name,"veh_t6_civ_",11)!=0)continue;
                const auto* entity=entities+static_cast<std::size_t>(e)*0x380;
                if(IsBadReadPtr(entity,0x380))continue;
                glm::vec3 origin,angles; std::memcpy(&origin,entity+0x2C,12); std::memcpy(&angles,entity+0x38,12);
                if(!std::isfinite(origin.x+origin.y+origin.z+angles.x+angles.y+angles.z))continue;
                found.push_back({*models,origin,MathUtils::AnglesToAxis(angles)});
            }
            return found;
        }

        // BO2's render-world layout, derived from OpenAssetTools T6_Assets.h and checked
        // against every triangle of t6mpv43's live Uplink world. Offset0 is a BYTE offset;
        // firstVertex is not added to these local indices. Animated actors remain excluded.
        void CaptureWorldGeometry()
        {
            static_assert(sizeof(glm::vec3)==12);
            if (geometryCaptured) return;
            // Entities arrive with the demo's first snapshots: wait a moment for the vehicles (longer on a map where none show).
            const auto vehicles=FindVehicles();
            if (++framesBeforeCapture<(vehicles.empty()?300:30)) return;
            struct Asset { int type; const std::uint8_t* header; std::uint8_t zone,used; std::uint16_t next,over,frame; };
            static_assert(sizeof(Asset)==16);
            const auto* hashes=reinterpret_cast<const std::uint16_t*>(GetGameAddresses().db_hashTable());
            const auto* pool=reinterpret_cast<const Asset*>(GetGameAddresses().g_assetEntryPool());
            const std::uint8_t* world=nullptr;
            std::vector<const std::uint8_t*> commonWorlds;
            for (std::size_t h=0;h<0x9600;++h) {
                auto index=hashes[h];
                for (unsigned step=0;index && step<4096;++step) {
                    const auto& asset=pool[index];
                    if(asset.type==17 && asset.header && !world)world=asset.header;
                    if(asset.type==13 && asset.header)commonWorlds.push_back(asset.header);
                    index=asset.next;
                }
            }
            if (!world || IsBadReadPtr(world,0x370)) return;
            auto u32=[](const std::uint8_t* p,std::size_t o) {std::uint32_t v;std::memcpy(&v,p+o,4);return v;};
            auto pointer=[&](const std::uint8_t* p,std::size_t o) {return reinterpret_cast<const std::uint8_t*>(u32(p,o));};
            const auto surfaces=u32(world,0x10), size=u32(world,0x18c+0x20), indexCount=u32(world,0x18c+0x38);
            const auto *vertex=pointer(world,0x18c+0x24), *indices=pointer(world,0x18c+0x3c), *surface=pointer(world,0x310+0x58);
            if(surfaces>100000 || size>128*1024*1024 || indexCount>6000000 || !size || !indexCount ||
               IsBadReadPtr(vertex,size) || IsBadReadPtr(indices,indexCount*2) || IsBadReadPtr(surface,surfaces*80)) return;
            auto mesh=std::make_shared<D3D11::LabGeometry>();
            const auto name=reinterpret_cast<const char*>(pointer(world,0));
            mesh->world=name && !IsBadReadPtr(name,128)?std::string(name,strnlen_s(name,128)):"unknown";
            // ComWorld and ComPrimaryLight runtime layout for the 32-bit T6 build.
            for(const auto* common:commonWorlds) {
                if(IsBadReadPtr(common,16) || !u32(common,4))continue;
                const auto* commonName=reinterpret_cast<const char*>(pointer(common,0));
                if(!commonName || IsBadReadPtr(commonName,128) ||
                    std::string_view(commonName,strnlen_s(commonName,128))!=mesh->world)continue;
                const auto count=u32(common,8);
                constexpr unsigned stride=196;
                const auto* lights=pointer(common,12);
                if(!count || count>4096 || !lights || IsBadReadPtr(lights,count*stride))continue;
                auto scalar=[](const std::uint8_t* p) {
                    float value;std::memcpy(&value,p,sizeof(value));return value;
                };
                auto vector=[](const std::uint8_t* p) {
                    glm::vec3 value;std::memcpy(&value,p,sizeof(value));return value;
                };
                auto finite=[](const glm::vec3& v) {
                    return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);
                };
                for(unsigned i=0;i<count;++i) {
                    const auto* light=lights+stride*i;
                    const unsigned type=light[0];
                    if(type!=2 && type!=3)continue;
                    const auto color=vector(light+8),direction=vector(light+20),origin=vector(light+32);
                    const float range=scalar(light+44), outer=scalar(light+48),inner=scalar(light+52);
                    if(!finite(color)||!finite(origin)||!std::isfinite(range)||range<=1||range>100000||
                        glm::any(glm::lessThan(color,glm::vec3(0)))||glm::length(color)<=0.0001f)continue;
                    const bool spot=type==2;
                    if(spot && (!finite(direction)||glm::length(direction)<0.01f||
                        !std::isfinite(outer)||!std::isfinite(inner)||outer<=-1||outer>=1))continue;
                    // The asset stores range and cone, not emitter dimensions. Use a conservative
                    // estimate, with per-light radius overrides available in the Lab request.
                    const float spread=spot?std::sqrt(std::max(0.0f,1-outer*outer)):1.0f;
                    const float sourceRadius=std::clamp(range*0.035f*spread,1.0f,24.0f);
                    mesh->staticLights.push_back({glm::vec4(origin,range),
                        glm::vec4(spot?glm::normalize(direction):glm::vec3(0,0,-1),spot?outer:-1.0f),
                        glm::vec4(color,spot?std::clamp(inner,outer+0.0001f,1.0f):1.0f),i,sourceRadius});
                }
                LOG_INFO("RT map lights: captured {} local lights from {} primary records ({})",mesh->staticLights.size(),count,mesh->world);
                break;
            }
            mesh->triangles.reserve(indexCount);
            std::map<const std::uint8_t*,std::string> materialNames;
            auto materialName=[&](const std::uint8_t* material) -> std::string {
                if(auto it=materialNames.find(material);it!=materialNames.end())return it->second;
                std::string result;
                if(material && !IsBadReadPtr(material,4)) {
                    const auto name=reinterpret_cast<const char*>(pointer(material,0));
                    if(name && !IsBadReadPtr(name,128))result=std::string(name,strnlen_s(name,128));
                }
                materialNames[material]=result;return result;
            };
            // PackedTexCoords: two 16-bit half floats, U in the high half, V in the low half (verified visually in the albedo G-buffer view)
            auto halfToFloat=[](std::uint16_t h) {
                const std::uint32_t sign=(h&0x8000u)<<16, exp=(h>>10)&0x1f, mant=h&0x3ff;
                std::uint32_t bits;
                if(exp==0) {
                    if(!mant) bits=sign;
                    else {int e=-1;std::uint32_t m=mant;do{++e;m<<=1;}while(!(m&0x400));bits=sign|((127-15-e)<<23)|((m&0x3ff)<<13);}
                } else if(exp==31) bits=sign|0x7f800000u|(mant<<13);
                else bits=sign|((exp+127-15)<<23)|(mant<<13);
                float f;std::memcpy(&f,&bits,4);return f;
            };
            // Packed texcoords: U is the LOW 16-bit half float, V the HIGH half. (It was read the other way round, which turned every
            // texture 90 degrees; confirmed against the game's own picture on the nightclub posters.)
            auto unpackUV=[&](std::uint32_t packed) {return glm::vec2(halfToFloat(static_cast<std::uint16_t>(packed&0xffff)),halfToFloat(static_cast<std::uint16_t>(packed>>16)));};
            // Material: info is 48 bytes, stateBitsEntry[36], then textureCount at 0x54, textureTable pointer at 0x60.
            // MaterialTextureDef is 16 bytes: semantic at +7, GfxImage* at +12. GfxImage starts with the SRV pointer (D3D11 build).
            std::set<const std::uint8_t*> retainedViews;
            auto retainImageView=[&](const std::uint8_t* image) -> void* {
                const auto* raw=pointer(image,0);
                if(!raw || IsBadReadPtr(raw,sizeof(void*)))return nullptr;
                if(retainedViews.contains(raw))return const_cast<std::uint8_t*>(raw);
                const auto* methods=pointer(raw,0);
                // A streamed-out image can still have an address, even after its view has been released.
                if(!methods || IsBadReadPtr(methods,9*sizeof(void*)) ||
                   IsBadCodePtr(reinterpret_cast<FARPROC>(const_cast<std::uint8_t*>(pointer(methods,sizeof(void*))))) ||
                   IsBadCodePtr(reinterpret_cast<FARPROC>(const_cast<std::uint8_t*>(pointer(methods,8*sizeof(void*))))))return nullptr;
                auto* view=reinterpret_cast<ID3D11ShaderResourceView*>(const_cast<std::uint8_t*>(raw));
                view->AddRef();
                mesh->textureViews.emplace_back(std::shared_ptr<ID3D11ShaderResourceView>(view,[](ID3D11ShaderResourceView* held){held->Release();}));
                retainedViews.insert(raw);
                return view;
            };
            std::map<const std::uint8_t*,void*> colorSrvCache;
            auto colorSrvOf=[&](const std::uint8_t* material) -> void* {
                if(!material || IsBadReadPtr(material,0x64))return nullptr;
                if(auto it=colorSrvCache.find(material);it!=colorSrvCache.end())return it->second;
                void* found=nullptr;
                const unsigned count=material[0x54];
                const auto* table=pointer(material,0x60);
                {   // diagnostic: every material's texture table, appended to iris\material-tables.txt
                    const auto* nm=reinterpret_cast<const char*>(pointer(material,0));
                    if(nm && !IsBadReadPtr(nm,64) && count && count<32 && table && !IsBadReadPtr(table,count*16)) {
                        std::string line;
                        for(unsigned i=0;i<count;++i) {
                            const auto* e=table+i*16; const auto* img=pointer(e,12);
                            std::string iname="?";
                            if(img && !IsBadReadPtr(img,80)) { const auto* np=pointer(img,72); if(np && !IsBadReadPtr(np,32)) iname=std::string(reinterpret_cast<const char*>(np),strnlen_s(reinterpret_cast<const char*>(np),48)); }
                            line+=std::format(" [{}:sem{:x}:{}]",i,static_cast<unsigned>(e[7]),iname);
                        }
                        static bool first=true;
                        std::ofstream dump(PathUtils::GetModPath()/"material-tables.txt",first?std::ios::trunc:std::ios::app); first=false;
                        std::string bits;   // state bits: per-technique entry bytes, then the table's 8-byte entries (blend / alpha-test / depth state)
                        {
                            const unsigned sbCount=material[0x56]; const auto* sbTable=pointer(material,0x68);
                            bits+=std::format(" entry[{}]=",36);
                            for(int i=0;i<36;++i)bits+=std::format("{:02x}",static_cast<unsigned>(material[0x30+i]));
                            if(sbCount && sbCount<64 && sbTable && !IsBadReadPtr(sbTable,sbCount*8)) {
                                bits+=std::format(" table[{}]=",sbCount);
                                for(unsigned i=0;i<sbCount;++i){std::uint32_t a,b;std::memcpy(&a,sbTable+i*8,4);std::memcpy(&b,sbTable+i*8+4,4);bits+=std::format(" {:08x}:{:08x}",a,b);}
                            }
                        }
                        dump<<std::string(nm,strnlen_s(nm,100))<<" |region "<<static_cast<unsigned>(material[0x58])<<" |flags "<<std::format("{:02x}",static_cast<unsigned>(material[0x57]))<<" |"<<line<<" |"<<bits<<"\n";
                    }
                }
                if(count && count<32 && table && !IsBadReadPtr(table,count*16)) {
                    for(int pass=0;pass<2 && !found;++pass)
                        for(unsigned i=0;i<count && !found;++i) {
                            const auto* entry=table+i*16;
                            const unsigned semantic=entry[7];
                            if(semantic!=(pass==0?2u:0xcu))continue;
                            const auto* image=pointer(entry,12);
                            if(!image || IsBadReadPtr(image,80))continue;
                            found=retainImageView(image);
                        }
                }
                colorSrvCache[material]=found;return found;
            };
            // the specular map (semantic 8): its colour is the surface's reflectance at normal incidence, its alpha the gloss
            auto specSrvOf=[&](const std::uint8_t* material) -> void* {
                if(!material || IsBadReadPtr(material,0x64))return nullptr;
                const unsigned count=material[0x54]; const auto* table=pointer(material,0x60);
                if(!count || count>=32 || !table || IsBadReadPtr(table,count*16))return nullptr;
                // A layered material "*...(wpc/base:wpc/layer...)" lists every layer's maps. Only the base layer is drawn, so only
                // its specular map may be used: a puddle's glossy one, stretched over the whole surface, made a mirror rectangle.
                std::string base=materialName(material);
                if(const auto open=base.find('(');open!=std::string::npos){ base=base.substr(open+1); base=base.substr(0,base.find_first_of(":)")); if(const auto slash=base.rfind('/');slash!=std::string::npos)base=base.substr(slash+1); base=base.substr(0,12); }
                else base.clear();
                for(unsigned i=0;i<count;++i) {
                    const auto* entry=table+i*16; if(entry[7]!=8u)continue;
                    const auto* image=pointer(entry,12); if(!image || IsBadReadPtr(image,80))continue;
                    if(!base.empty()){ const auto* name=pointer(image,72); if(!name || IsBadReadPtr(name,64) || std::string_view(reinterpret_cast<const char*>(name),strnlen_s(reinterpret_cast<const char*>(name),64)).find(base)==std::string_view::npos)continue; }
                    if(auto* srv=retainImageView(image))return srv;
                }
                return nullptr;
            };
            // the first normal map (semantic 5) that is not the flat "$identitynormalmap" placeholder
            auto normalSrvOf=[&](const std::uint8_t* material) -> void* {
                if(!material || IsBadReadPtr(material,0x64))return nullptr;
                const unsigned count=material[0x54]; const auto* table=pointer(material,0x60);
                if(!count || count>=32 || !table || IsBadReadPtr(table,count*16))return nullptr;
                for(unsigned i=0;i<count;++i) {
                    const auto* entry=table+i*16; if(entry[7]!=5u)continue;
                    const auto* image=pointer(entry,12); if(!image || IsBadReadPtr(image,80))continue;
                    const auto* name=pointer(image,72); if(name && !IsBadReadPtr(name,16) && std::strncmp(reinterpret_cast<const char*>(name),"$identity",9)==0)continue;
                    if(auto* srv=retainImageView(image))return srv;
                }
                return nullptr;
            };
            // Alpha test, from the first state-bits entry: bit 0x800 of loadBits[0] switches it off; 0x1000 = "greater than 0",
            // otherwise "at least half". (Foliage cards read 00125012, opaque surfaces 00128812.) Opaque blend only.
            auto cutoutOf=[&](const std::uint8_t* material)->float {
                if(!material || IsBadReadPtr(material,0x6c))return 0.0f;
                const unsigned count=material[0x56]; const auto* table=pointer(material,0x68);
                if(!count || !table || IsBadReadPtr(table,8))return 0.0f;
                std::uint32_t bits;std::memcpy(&bits,table,4);
                if((bits&0xffu)!=0x12u || (bits&0x800u))return 0.0f;
                return (bits&0x3000u)==0x1000u ? 0.2f : 0.5f;
            };
            // Cloth the game animates in its vertex shader (wind): a static copy would cover or double it. Told by the
            // technique set's name (material + 0x5c), logged once per name.
            auto techniqueOf=[&](const std::uint8_t* material)->std::string {
                if(!material || IsBadReadPtr(material,0x60))return {};
                const auto* set=pointer(material,0x5c); if(!set || IsBadReadPtr(set,4))return {};
                const auto* name=pointer(set,0); if(!name || IsBadReadPtr(name,64))return {};
                return std::string(reinterpret_cast<const char*>(name),strnlen_s(reinterpret_cast<const char*>(name),64));
            };
            std::set<std::string> techniquesSeen;
            auto movingCloth=[&](const std::uint8_t* material)->bool {
                const std::string set=techniqueOf(material), mat=materialName(material);
                const bool moves=set.find("wind")!=std::string::npos || set.find("sway")!=std::string::npos || set.find("flag")!=std::string::npos || set.find("cloth_anim")!=std::string::npos;
                if(techniquesSeen.insert(set).second) LOG_INFO("T6 technique set: {} (first on {}){}",set,mat,moves?" -> moving, left to the game":"");
                return moves;
            };
            auto regionOf=[](const std::uint8_t* material)->std::uint8_t { return (material && !IsBadReadPtr(material,0x59))?material[0x58]:std::uint8_t(0); };
            // blend of the material's first state-bits entry: low byte of loadBits[0] = source blend | destination blend << 4
            // (1 zero, 2 one, 3 src colour, 4 inv src colour, 5 src alpha, 6 inv src alpha, 7 dest alpha, 8 inv dest alpha, 9 dest colour, 10 inv dest colour)
            auto blendOf=[&](const std::uint8_t* material)->std::uint8_t {
                if(!material || IsBadReadPtr(material,0x6c))return std::uint8_t(0x65);
                const unsigned count=material[0x56]; const auto* table=pointer(material,0x68);
                if(!count || !table || IsBadReadPtr(table,8))return std::uint8_t(0x65);
                return static_cast<std::uint8_t>(table[0]);
            };
            // Smooth vertex normals. Which 4 bytes of a vertex hold them, and how they are packed, is found by test: the candidate
            // whose decoded vectors are unit length and agree best with the triangles' own face normals wins (logged).
            auto decodeNormal=[](std::uint32_t v,int format)->glm::vec3 {
                const float x=static_cast<float>(v&255),y=static_cast<float>((v>>8)&255),z=static_cast<float>((v>>16)&255),w=static_cast<float>(v>>24);
                if(format==0) return glm::vec3(x-127,y-127,z-127)*((w+192.0f)/32385.0f);
                if(format==1) return glm::vec3(x,y,z)/127.5f-1.0f;
                if(format==2) return glm::vec3(static_cast<float>(v&1023),static_cast<float>((v>>10)&1023),static_cast<float>((v>>20)&1023))/511.5f-1.0f;
                auto s10=[](std::uint32_t b){return static_cast<float>(static_cast<int>(b&1023)-((b&512)?1024:0))/511.0f;};
                return glm::vec3(s10(v),s10(v>>10),s10(v>>20));
            };
            auto packNormal=[](glm::vec3 n)->std::uint32_t {
                const float len=glm::length(n); if(!(len>0.5f && len<1.5f))return 512u|(512u<<10)|(512u<<20);
                n/=len; std::uint32_t out=0;
                for(int k=0;k<3;++k) out|=static_cast<std::uint32_t>(std::clamp(n[k]*511.5f+511.5f+0.5f,0.0f,1023.0f))<<(10*k);
                return out;
            };
            struct NormalLayout { int offset=-1, format=0; };
            struct NormalSample { glm::vec3 face; std::uint8_t bytes[36]; };
            auto pickNormalLayout=[&](const std::vector<NormalSample>& samples,int stride,const char* what)->NormalLayout {
                NormalLayout best; float bestScore=0;
                for(const int offset:{12,16,24,28,32}) for(int format=0;format<4;++format) {
                    if(offset+4>stride || samples.empty())continue;
                    float agree=0; std::size_t unit=0;
                    for(const auto& s:samples) {
                        std::uint32_t v;std::memcpy(&v,s.bytes+offset,4); const glm::vec3 n=decodeNormal(v,format); const float len=glm::length(n);
                        if(len>0.9f && len<1.1f){++unit; agree+=std::fabs(glm::dot(n/len,s.face));}
                    }
                    const float score=agree/static_cast<float>(samples.size());   // non-unit vectors count as disagreement
                    if(unit && score>bestScore){bestScore=score;best={offset,format};}
                }
                // World surfaces are mostly flat, so the right layout agrees closely; round props agree less with their face
                // normals, so a lower score is enough for them.
                const float needed=std::string_view(what)=="prop"?0.65f:0.85f;
                LOG_INFO("T6 {} normals: offset {} format {} agreement {:.3f} over {} corners{}",what,best.offset,best.format,bestScore,samples.size(),bestScore<needed?" (too low: face normals used)":"");
                if(bestScore<needed)best.offset=-1;
                return best;
            };
            auto addSample=[](std::vector<NormalSample>& out,const glm::vec3 (&p)[3],const std::uint8_t* const (&raw)[3],int stride) {
                const glm::vec3 c=glm::cross(p[1]-p[0],p[2]-p[0]); const float len=glm::length(c); if(!(len>1e-3f))return;
                for(int j=0;j<3;++j){NormalSample s{};s.face=c/len;std::memcpy(s.bytes,raw[j],stride);out.push_back(s);}
            };
            NormalLayout worldNormals;
            {
                std::vector<NormalSample> samples;
                for(std::uint32_t s=0;s<surfaces && samples.size()<12000;s+=7) {
                    const auto* p=surface+s*80; const auto offset=u32(p,12), first=u32(p,44); std::uint16_t count;std::memcpy(&count,p+42,2);
                    if(first+static_cast<std::uint32_t>(count)*3>indexCount)continue;
                    for(std::uint32_t t=0;t<count && t<4;++t) {
                        glm::vec3 tri[3]; const std::uint8_t* raw[3]{}; bool ok=true;
                        for(unsigned j=0;j<3;++j){std::uint16_t i;std::memcpy(&i,indices+(first+t*3+j)*2,2);const std::uint64_t at=static_cast<std::uint64_t>(offset)+i*36;
                            if(at+36>size){ok=false;break;} raw[j]=reinterpret_cast<const std::uint8_t*>(vertex+at); std::memcpy(&tri[j],raw[j],12);}
                        if(ok)addSample(samples,tri,raw,36);
                    }
                }
                worldNormals=pickNormalLayout(samples,36,"world");
            }
            NormalLayout propNormals; bool propNormalsPicked=false;
            // Diagnostic census of every world surface and static-prop surface (kept or not) with its bounds, to find what the capture misses.
            std::ofstream census(PathUtils::GetModPath()/"surface-census.txt",std::ios::trunc);
            {   // Diagnostic: where layered materials keep their extra texture coordinates and blend weights (iris\layer-probe.txt).
                // The draw data has a second vertex stream (size at +0x2c, data at +0x30); a surface's offset into it is read at +28.
                std::ofstream probe(PathUtils::GetModPath()/"layer-probe.txt",std::ios::trunc);
                const auto size1=u32(world,0x18c+0x2c); const auto* data1=pointer(world,0x18c+0x30);
                auto hex=[&](const std::uint8_t* at,std::size_t n){ std::string out; if(IsBadReadPtr(at,n))return std::string("unreadable"); for(std::size_t k=0;k<n;++k){out+=std::format("{:02x}",static_cast<unsigned>(at[k])); if((k&3)==3)out+=' ';} return out; };
                probe<<"stream0 size "<<size<<" stream1 size "<<size1<<" surfaces "<<surfaces<<"\n";
                unsigned layered=0,puddles=0,plain=0;
                for(std::uint32_t s=0;s<surfaces;++s) {
                    const auto* p=surface+s*80; const auto material=pointer(p,48); const std::string n=materialName(material);
                    const bool isLayered=n.find(':')!=std::string::npos, isPuddle=n.find("puddle")!=std::string::npos;
                    if(isPuddle ? puddles++>=12 : (isLayered ? layered++>=60 : plain++>=4))continue;
                    const auto offset0=u32(p,12), offset1=u32(p,28), first=u32(p,44); std::uint16_t vertices,triangles;std::memcpy(&vertices,p+40,2);std::memcpy(&triangles,p+42,2);
                    probe<<"surface "<<s<<" mat "<<n<<"\n  struct "<<hex(p,80)<<"\n  offset0 "<<offset0<<" offset1 "<<offset1<<" vertices "<<vertices<<" triangles "<<triangles<<"\n";
                    // the next surfaces' offsets show how many bytes per vertex each stream uses
                    for(std::uint32_t k=s+1;k<surfaces && k<s+3;++k){const auto* q=surface+k*80; probe<<"  next "<<k<<" offset0 "<<u32(q,12)<<" offset1 "<<u32(q,28)<<" word32 "<<u32(q,32)<<" mat "<<materialName(pointer(q,48))<<"\n";}
                    std::uint16_t highest=0; std::vector<std::uint16_t> used;
                    for(std::uint32_t k=0;k<static_cast<std::uint32_t>(triangles)*3 && first+k<indexCount;++k){std::uint16_t i;std::memcpy(&i,indices+(first+k)*2,2);highest=std::max(highest,i);if(used.size()<6 && std::find(used.begin(),used.end(),i)==used.end())used.push_back(i);}
                    probe<<"  highest local index "<<highest<<"\n";
                    for(const auto i:used){ probe<<"  v"<<i<<" stream0 "<<hex(vertex+offset0+i*36,36)<<"\n"; }
                    if(data1 && offset1<size1) probe<<"  stream1 at offset1: "<<hex(data1+offset1,std::min<std::size_t>(160,size1-offset1))<<"\n";
                }
            }
            // Layered world materials "*...(base:layer:layer)" draw extra maps (bullet holes, blood, signs, grime) over the
            // base. Their texture coordinates are in the second vertex stream: 4 bytes per layer per vertex.
            auto layerMapsOf=[&](const std::uint8_t* material)->std::vector<std::pair<void*,std::string>> {
                std::vector<std::pair<void*,std::string>> out;
                std::array<std::pair<void*,std::string>,4> bySampler{};
                if(!material || IsBadReadPtr(material,0x64))return out;
                const unsigned count=material[0x54]; const auto* table=pointer(material,0x60);
                if(!count || count>=32 || !table || IsBadReadPtr(table,count*16))return out;
                for(unsigned i=0;i<count;++i) {
                    const auto* entry=table+i*16; if(entry[7]!=2u)continue;
                    const auto* image=pointer(entry,12); if(!image || IsBadReadPtr(image,80))continue;
                    const auto* name=pointer(image,72);
                    if(!name || IsBadReadPtr(name,64))continue;
                    auto* srv=retainImageView(image);
                    if(!srv)continue;

                    const auto map=std::pair<void*,std::string>{srv,std::string(reinterpret_cast<const char*>(name),strnlen_s(reinterpret_cast<const char*>(name),64))};
                    out.push_back(map);
                    for(unsigned layer=0;layer<bySampler.size();++layer) {
                        const std::string suffix=layer ? std::to_string(layer) : std::string();
                        for(const std::string_view base : {"colormapsampler","colormap"}) {
                            std::uint32_t hash=0;
                            for(const unsigned char c:std::string(base)+suffix)hash=hash*33u ^ c;
                            if(hash==u32(entry,0))bySampler[layer]=map;
                        }
                    }
                }
                for(std::size_t i=0;i<out.size() && i<bySampler.size();++i)if(bySampler[i].first)out[i]=std::move(bySampler[i]);
                return out;
            };
            const auto size1=u32(world,0x18c+0x2c); const auto* data1=pointer(world,0x18c+0x30);

            // MaterialWorldVertexFormat gives the packed stream-1 stride for each UV/normal layout.
            constexpr std::array<unsigned,9> layerStrides={0,4,8,8,12,16,12,16,20};
            unsigned layerRanges=0;
            for (std::uint32_t s=0;s<surfaces;++s) {
                const auto* p=surface+s*80;
                const auto offset=u32(p,12), first=u32(p,44);
                std::uint16_t count;std::memcpy(&count,p+42,2);
                const auto material=pointer(p,48);
                const auto rangeStart=static_cast<std::uint32_t>(mesh->triangles.size());
                {float b[6];std::memcpy(b,p+56,24);census<<"W "<<s<<" region "<<static_cast<unsigned>(regionOf(material))<<" blend "<<static_cast<unsigned>(blendOf(material))<<" tris "<<count<<" box "<<b[0]<<' '<<b[1]<<' '<<b[2]<<' '<<b[3]<<' '<<b[4]<<' '<<b[5]<<" mat "<<materialName(material)<<"\n";}
                if(material && !IsBadReadPtr(material,4)) {
                    const auto matName=reinterpret_cast<const char*>(pointer(material,0));
                    if(matName && !IsBadReadPtr(matName,128)) {
                        const std::string_view n(matName,strnlen_s(matName,128));
                        // (Glass is kept: opaque glass is ordinary geometry, blended glass is drawn as a layer over what lies behind.)
                        auto base=n;
                        if(const auto open=n.find('('); n.starts_with('*') && open!=std::string_view::npos) {
                            base.remove_prefix(open+1);
                            base=base.substr(0,base.find_first_of(":)"));
                        }
                        if(base.find("sky")!=std::string_view::npos ||
                           (base.find("water")!=std::string_view::npos && base.find("puddle")==std::string_view::npos)) {
                            ++mesh->skippedSurfaces;continue;
                        }
                        if(movingCloth(material)) {++mesh->skippedSurfaces;continue;}   // the game's own moving picture stays
                    }
                }
                if(first+static_cast<std::uint32_t>(count)*3>indexCount) {++mesh->skippedSurfaces;continue;}
                for(std::uint32_t t=0;t<count;++t) {
                    glm::vec3 triangle[3]; bool valid=true; glm::vec2 uv[3]{}; std::uint32_t packedNormal[3]{packNormal(glm::vec3(0)),packNormal(glm::vec3(0)),packNormal(glm::vec3(0))};
                    for(unsigned j=0;j<3;++j) {
                        std::uint16_t i;std::memcpy(&i,indices+(first+t*3+j)*2,2);
                        const std::uint64_t at=static_cast<std::uint64_t>(offset)+i*36;
                        if(at+12>size) {valid=false;break;}
                        std::memcpy(&triangle[j],vertex+at,12);
                        if(at+24<=size){std::uint32_t pk;std::memcpy(&pk,vertex+at+20,4);uv[j]=unpackUV(pk);}
                        if(worldNormals.offset>=0 && at+36<=size){std::uint32_t pk;std::memcpy(&pk,vertex+at+worldNormals.offset,4);packedNormal[j]=packNormal(decodeNormal(pk,worldNormals.format));}
                        for(unsigned k=0;k<3;++k) {
                            float low,high;std::memcpy(&low,p+56+k*4,4);std::memcpy(&high,p+68+k*4,4);
                            if(!std::isfinite(triangle[j][k]) || triangle[j][k]<low-0.2f || triangle[j][k]>high+0.2f) valid=false;
                        }
                    }
                    if(valid) {mesh->triangles.insert(mesh->triangles.end(),std::begin(triangle),std::end(triangle));mesh->uvs.insert(mesh->uvs.end(),std::begin(uv),std::end(uv));mesh->normals.insert(mesh->normals.end(),std::begin(packedNormal),std::end(packedNormal));}
                }
                if(mesh->triangles.size()>rangeStart)mesh->materialRanges.push_back({materialName(material),rangeStart,static_cast<std::uint32_t>(mesh->triangles.size()-rangeStart),colorSrvOf(material),regionOf(material),blendOf(material),specSrvOf(material),normalSrvOf(material),cutoutOf(material)});

                if(!data1 || mesh->triangles.size()==rangeStart || !materialName(material).starts_with('*') || blendOf(material)!=0x12)continue;
                const auto* set=pointer(material,0x5c);
                if(!set || IsBadReadPtr(set,5) || set[4]>=layerStrides.size())continue;
                const unsigned stride=layerStrides[set[4]];
                if(!stride)continue;
                const auto maps=layerMapsOf(material);
                if(maps.size()<2)continue;
                mesh->materialRanges.back().colorSrv=maps[0].first;
                const auto technique=techniqueOf(material);
                const auto offset1=u32(p,28);
                for(unsigned layer=1;layer<maps.size() && layer<=3 && layer*4<=stride;++layer) {
                    const auto& [view,image]=maps[layer];
                    const auto digit=std::to_string(layer);
                    const auto token=technique.find(digit+"c"+digit);
                    if(token==std::string::npos || token<2 || technique[token-2]!='_')continue;
                    char mode=technique[token-1];
                    if(std::string_view("bmat").find(mode)==std::string_view::npos)continue;
                    const auto flags=std::string_view(technique).substr(token,technique.find('_',token)-token);
                    // xN layers use the vertex weight without a separate texture opacity mask.
                    if(mode=='b' && flags.find("x"+digit)!=std::string_view::npos)mode='w';
                    // The baked AO overlays belong to the game's lighting.
                    if(image.find("occlusion")!=std::string::npos || image.find("ao_")!=std::string::npos)continue;
                    // Fillets are painted light gradients along wall and ceiling edges (left out as decals too, RtIsPaintedGlow):
                    // as a layer they showed as a pale ragged patch on nightclub's ceiling (plaster_ceiling_tan:decal_damage_wall_fillet).
                    if(image.find("fillet")!=std::string::npos)continue;
                    const auto layerStart=static_cast<std::uint32_t>(mesh->triangles.size());
                    const auto weightStart=mesh->layerWeights.size();
                    for(std::uint32_t t=0;t<count;++t) {
                        glm::vec3 triangle[3]; glm::vec2 uv[3]; std::uint8_t weight[3]{};
                        std::uint32_t normals[3]{packNormal(glm::vec3(0)),packNormal(glm::vec3(0)),packNormal(glm::vec3(0))};
                        bool valid=true;
                        for(unsigned j=0;j<3;++j) {
                            std::uint16_t index;std::memcpy(&index,indices+(first+t*3+j)*2,2);
                            const std::uint64_t at=static_cast<std::uint64_t>(offset)+index*36;
                            const std::uint64_t at1=static_cast<std::uint64_t>(offset1)+static_cast<std::uint64_t>(index)*stride+(layer-1)*4;
                            if(at+36>size || at1+4>size1 || IsBadReadPtr(data1+at1,4)) {valid=false;break;}
                            std::memcpy(&triangle[j],vertex+at,12);
                            std::uint32_t packed;std::memcpy(&packed,data1+at1,4);uv[j]=unpackUV(packed);
                            weight[j]=vertex[at+16+layer];
                            if(worldNormals.offset>=0)normals[j]=packNormal(decodeNormal(u32(vertex+at,worldNormals.offset),worldNormals.format));
                            for(unsigned k=0;k<3;++k) {
                                float low,high;std::memcpy(&low,p+56+k*4,4);std::memcpy(&high,p+68+k*4,4);
                                if(!std::isfinite(triangle[j][k]) || triangle[j][k]<low-0.2f || triangle[j][k]>high+0.2f)valid=false;
                            }
                            if(!std::isfinite(uv[j].x) || !std::isfinite(uv[j].y) || std::fabs(uv[j].x)>512 || std::fabs(uv[j].y)>512)valid=false;
                        }
                        if(!valid || !(weight[0] || weight[1] || weight[2]))continue;
                        mesh->triangles.insert(mesh->triangles.end(),std::begin(triangle),std::end(triangle));
                        mesh->uvs.insert(mesh->uvs.end(),std::begin(uv),std::end(uv));
                        mesh->normals.insert(mesh->normals.end(),std::begin(normals),std::end(normals));
                        mesh->layerWeights.insert(mesh->layerWeights.end(),std::begin(weight),std::end(weight));
                    }
                    if(mesh->triangles.size()==layerStart)continue;
                    ++layerRanges;
                    const std::uint8_t blend=mode=='m' ? 0x19 : (mode=='a' ? 0x25 : 0x65);
                    mesh->materialRanges.push_back({"wpc/layer_"+image,layerStart,static_cast<std::uint32_t>(mesh->triangles.size()-layerStart),
                        view,1,blend,nullptr,nullptr,0.0f,static_cast<std::uint8_t>(layer),mode,weightStart});
                }
            }
            LOG_INFO("T6 layered materials: {} weighted layer draws",layerRanges);
            const auto worldTriangles=mesh->triangles.size()/3;
            const auto modelCount=u32(world,0x310);
            const auto *instances=pointer(world,0x310+0x5c),*bounds=pointer(world,0x310+0x54);
            if(modelCount<20000 && !IsBadReadPtr(instances,modelCount*0x98) && !IsBadReadPtr(bounds,modelCount*36)) {
                // Placements use origin + scale * (axis0*x + axis1*y + axis2*z).
                // This convention passed all 51,962 sampled vertices against Uplink's instance AABBs.
                // The vehicles follow the static props, placed by their entities and without stored bounds.
                for(std::uint32_t m=0;m<modelCount+vehicles.size();++m) {
                    if(mesh->triangles.size()>10000000) {
                        LOG_WARN("Custom shadows: stopped static-prop extraction at the 120 MB CPU geometry budget; remaining props excluded");
                        break;
                    }
                    const bool vehicle=m>=modelCount;
                    const auto* instance=vehicle?nullptr:instances+m*0x98;
                    const auto model=vehicle?vehicles[m-modelCount].model:pointer(instance,0x38);
                    if(!model || IsBadReadPtr(model,0xd0))continue;
                    std::uint16_t numSurfs,startSurf;
                    std::memcpy(&numSurfs,model+0x2c,2);std::memcpy(&startSurf,model+0x2e,2);
                    const auto *surfs=pointer(model,0x20),*materials=pointer(model,0x24);
                    if(!numSurfs || numSurfs>256 || startSurf+numSurfs>256 || IsBadReadPtr(surfs,(startSurf+numSurfs)*80) || IsBadReadPtr(materials,(startSurf+numSurfs)*4))continue;
                    glm::vec3 origin,axis[3];float scale;
                    if(vehicle) {
                        const auto& placed=vehicles[m-modelCount];
                        origin=placed.origin;for(int k=0;k<3;++k)axis[k]=placed.axis[k];scale=1.0f;
                    } else {std::memcpy(&origin,instance+4,12);std::memcpy(axis,instance+16,36);std::memcpy(&scale,instance+52,4);}
                    if(!std::isfinite(scale) || scale<=0 || scale>1000)continue;
                    bool added=false;
                    for(unsigned s=startSurf;s<startSurf+numSurfs;++s) {
                        const auto* p=surfs+s*80;
                        std::uint16_t flags,vc,tc;std::memcpy(&flags,p+2,2);std::memcpy(&vc,p+4,2);std::memcpy(&tc,p+6,2);
                        {const auto m2=pointer(materials,s*4);float b[6]{};if(!vehicle)std::memcpy(b,bounds+m*36,24);const auto mn=reinterpret_cast<const char*>(pointer(model,0));
                         census<<"P "<<m<<" surf "<<s<<" region "<<static_cast<unsigned>(regionOf(m2))<<" blend "<<static_cast<unsigned>(blendOf(m2))<<" flags "<<flags<<" verts "<<vc<<" tris "<<tc<<" box "<<b[0]<<' '<<b[1]<<' '<<b[2]<<' '<<b[3]<<' '<<b[4]<<' '<<b[5]
                               <<" model "<<(mn && !IsBadReadPtr(mn,64)?std::string(mn,strnlen_s(mn,64)):std::string("?"))<<" mat "<<materialName(m2)<<"\n";}
                        if(flags!=0 || !vc || !tc) {   // unverified quantized/skinned layouts stay excluded
                            static std::set<std::string> loggedLayouts;   // diagnostic: materials lost to the layout filter
                            const auto layoutMaterial=pointer(materials,s*4);
                            if(layoutMaterial && !IsBadReadPtr(layoutMaterial,4) && loggedLayouts.size()<80) {const auto layoutName=materialName(layoutMaterial); if(loggedLayouts.insert(layoutName).second)LOG_INFO("Static prop surface skipped (layout flags {}, verts {}, tris {}): {}",flags,vc,tc,layoutName);}
                            continue;
                        }
                        const auto material=pointer(materials,s*4);
                        if(!material || IsBadReadPtr(material,0x59))continue;
                        if(movingCloth(material))continue;
                        // A vehicle model also holds its wrecked parts ("..._d", shattered glass), hidden until it is damaged.
                        if(vehicle) {const std::string part=materialName(material); if(part.ends_with("_d") || part.find("shattered")!=std::string::npos)continue;}
                        const auto region=material[0x58];
                        // Opaque regions only; no solid alpha cards. Translucent props (glass table tops, bottles: a blended material that is not a
                        // decal and not shadow-only) are kept too: the ray-traced scene draws them from the G-buffer but leaves them out of the BVH.
                        // Glass props (table tops: mtl_dub_lounge_table_01_glass, region 1, blend 0x65) sit in the decal regions, so they are admitted by name.
                        // The same holds for every blended model surface that is not a decal (glowing table tops: light_orange_grad_blend).
                        const bool overlayProp=region!=10 && blendOf(material)!=0x12 && materialName(material).find("decal")==std::string::npos;
                        // Decals printed on props (security stencils, signage stripes, hazard signs, grime): kept, so the G-buffer's
                        // decal pass lays them over the prop as it does on the map. Without them the traced prop showed bare.
                        // Glowing ones ("light") stay out: as emissive decals they would become new light sources.
                        const std::string decalName=materialName(material);
                        const bool decalProp=(region==1 || region==4) && decalName.find("decal")!=std::string::npos &&
                            (decalName.find("light")==std::string::npos || decalName.find("lightstain")!=std::string::npos);   // (a pale "lightstain" is grime)
                        if(region!=0 && region!=3 && region!=6 && !overlayProp && !decalProp && (region==1 || region==4 || region==10 || blendOf(material)==0x12)) {
                            static std::set<std::string> loggedSkips;   // diagnostic: which prop materials are left out, and why (region / blend)
                            const auto skipName=materialName(material);
                            if(loggedSkips.size()<80 && loggedSkips.insert(skipName).second)LOG_INFO("Static prop surface skipped: {} (region {}, blend {:02x})",skipName,static_cast<unsigned>(region),static_cast<unsigned>(blendOf(material)));
                            continue;
                        }
                        const auto *verts=pointer(p,0x20),*tris=pointer(p,0xc);
                        if(IsBadReadPtr(verts,vc*32) || IsBadReadPtr(tris,tc*6))continue;
                        if(!propNormalsPicked) {   // prop vertices: the layout is picked from the first large prop surface
                            std::vector<NormalSample> samples;
                            for(unsigned t=0;t<tc && t<2000;++t) {
                                glm::vec3 tri[3]; const std::uint8_t* raw[3]{}; bool ok=true;
                                for(unsigned j=0;j<3;++j){std::uint16_t i;std::memcpy(&i,tris+(t*3+j)*2,2);if(i>=vc){ok=false;break;}
                                    raw[j]=reinterpret_cast<const std::uint8_t*>(verts+i*32); std::memcpy(&tri[j],raw[j],12);}
                                if(ok)addSample(samples,tri,raw,32);
                            }
                            if(samples.size()>=600){propNormals=pickNormalLayout(samples,32,"prop");propNormalsPicked=true;}
                        }
                        // Separate disconnected mesh parts before building draw ranges. Vertex positions weld UV seams.
                        std::vector<unsigned> parent(vc);
                        std::map<std::tuple<int,int,int>, unsigned> vertices;
                        for(unsigned i=0;i<vc;++i) {
                            glm::vec3 p; std::memcpy(&p,verts+i*32,12);
                            if(!std::isfinite(glm::dot(p,p)) || glm::dot(p,p)>1e12f) {
                                parent[i]=i;
                                continue;
                            }
                            parent[i]=vertices.try_emplace({int(std::lround(p.x*50)),int(std::lround(p.y*50)),int(std::lround(p.z*50))},i).first->second;
                        }
                        const auto root=[&](unsigned v) {
                            while(parent[v]!=v) { parent[v]=parent[parent[v]]; v=parent[v]; }
                            return v;
                        };
                        for(unsigned t=0;t<tc;++t) {
                            std::uint16_t corner[3]; std::memcpy(corner,tris+t*6,6);
                            if(corner[0]>=vc || corner[1]>=vc || corner[2]>=vc)continue;
                            const auto first=root(corner[0]);
                            parent[root(corner[1])]=first;
                            parent[root(corner[2])]=first;
                        }
                        std::map<unsigned,std::vector<unsigned>> parts;
                        const auto propMaterial = materialName(material);
                        const bool keepSurface = propMaterial == "mc/mtl_ctl_light_spotlight_generator_on" ||
                            propMaterial.find("screen") != std::string::npos || propMaterial.find("holo") != std::string::npos;
                        for(unsigned t=0;t<tc;++t) {
                            std::uint16_t corner; std::memcpy(&corner,tris+t*6,2);
                            if(corner<vc)parts[keepSurface ? 0 : root(corner)].push_back(t);
                        }
                        const auto modelName=reinterpret_cast<const char*>(pointer(model,0));
                        const std::string partPrefix=modelName && !IsBadReadPtr(modelName,128)
                            ? std::format("{}:{}:",std::string_view(modelName,strnlen_s(modelName,128)),s) : std::string{};
                        for(const auto& [_, triangles]:parts) {
                        const auto rangeStart=static_cast<std::uint32_t>(mesh->triangles.size());
                        for(const auto t:triangles) {
                            glm::vec3 triangle[3];glm::vec2 uv[3]{};bool valid=true; std::uint32_t packedNormal[3]{packNormal(glm::vec3(0)),packNormal(glm::vec3(0)),packNormal(glm::vec3(0))};
                            for(unsigned j=0;j<3;++j) {
                                std::uint16_t i;std::memcpy(&i,tris+(t*3+j)*2,2);
                                if(i>=vc) {valid=false;break;}
                                glm::vec3 local;std::memcpy(&local,verts+i*32,12);{std::uint32_t pk;std::memcpy(&pk,verts+i*32+20,4);uv[j]=unpackUV(pk);}
                                triangle[j]=origin+scale*(axis[0]*local.x+axis[1]*local.y+axis[2]*local.z);
                                if(propNormals.offset>=0){std::uint32_t pk;std::memcpy(&pk,verts+i*32+propNormals.offset,4);const glm::vec3 n=decodeNormal(pk,propNormals.format);
                                    packedNormal[j]=packNormal(axis[0]*n.x+axis[1]*n.y+axis[2]*n.z);}
                                for(unsigned k=0;k<3;++k) {
                                    float low=origin[k]-400,high=origin[k]+400;
                                    if(!vehicle){std::memcpy(&low,bounds+m*36+k*4,4);std::memcpy(&high,bounds+m*36+12+k*4,4);}
                                    if(!std::isfinite(triangle[j][k]) || triangle[j][k]<low-2 || triangle[j][k]>high+2)valid=false;
                                }
                            }
                            if(valid) {mesh->triangles.insert(mesh->triangles.end(),std::begin(triangle),std::end(triangle));mesh->uvs.insert(mesh->uvs.end(),std::begin(uv),std::end(uv));mesh->normals.insert(mesh->normals.end(),std::begin(packedNormal),std::end(packedNormal));added=true;}
                        }
                        if(mesh->triangles.size()>rangeStart)mesh->materialRanges.push_back({propMaterial,rangeStart,
                            static_cast<std::uint32_t>(mesh->triangles.size()-rangeStart),colorSrvOf(material),regionOf(material),blendOf(material),
                            specSrvOf(material),normalSrvOf(material),cutoutOf(material),0,0,0,
                            partPrefix.empty() ? std::string{} : partPrefix+std::to_string(triangles.front())});
                        }
                    }
                    if(added)++mesh->staticProps;
                }
            }
            // When an authored light sits near a named luminous fixture, use the
            // dimensions of that fixture's emitting mesh to estimate its area.
            struct Fixture { glm::vec3 center; float radius; };
            std::vector<Fixture> fixtures;
            for(const auto& material:mesh->materialRanges) {
                const std::string_view name(material.material);
                const bool luminous=name.find("fluorescent_cover_lit")!=name.npos ||
                    name.find("light_fluorescent")!=name.npos ||
                    name.find("light_strip")!=name.npos ||
                    (name.find("light")!=name.npos && name.ends_with("_on"));
                if(!luminous || material.count<3)continue;
                glm::vec3 lo(std::numeric_limits<float>::max()),hi(-std::numeric_limits<float>::max());
                for(std::size_t j=material.first;j<material.first+material.count;++j) {
                    lo=glm::min(lo,mesh->triangles[j]);
                    hi=glm::max(hi,mesh->triangles[j]);
                }
                const auto extent=hi-lo;
                const float longest=std::max({extent.x,extent.y,extent.z});
                if(longest<2 || longest>160)continue;
                const float middle=extent.x+extent.y+extent.z-longest-std::min({extent.x,extent.y,extent.z});
                const float radius=0.5f*std::sqrt(longest*std::max(middle,1.0f));
                fixtures.push_back({(lo+hi)*0.5f,std::clamp(radius,1.0f,65.0f)});
            }
            unsigned fitted=0;
            for(auto& light:mesh->staticLights) {
                float best=30.0f*30.0f;
                const Fixture* nearest=nullptr;
                for(const auto& fixture:fixtures) {
                    const auto offset=fixture.center-glm::vec3(light.positionRadius);
                    const float distance=glm::dot(offset,offset);
                    if(distance<best) {best=distance;nearest=&fixture;}
                }
                if(nearest) {light.sourceRadius=nearest->radius;++fitted;}
            }
            if(!mesh->staticLights.empty())
                LOG_INFO("RT map lights: fitted {} emitter sizes from {} nearby luminous fixtures",fitted,fixtures.size());
            LOG_INFO("RT vehicles: {} added to the scene after {} frames", vehicles.size(), framesBeforeCapture);
            LOG_INFO("Custom shadow geometry: {} world triangles + {} prop triangles from {} instances in {}; animated casters not implemented",
                     worldTriangles,mesh->triangles.size()/3-worldTriangles,mesh->staticProps,mesh->world);
            geometryCaptured=true;
            // The vectors grew as triangles were pushed, so each holds up to a third more room than it uses. The game's address
            // space is small (the nightclub's three arrays are 142 MB), so what is not used goes back.
            {
                const auto trim=[](auto& v){ try { v.shrink_to_fit(); } catch(...) {} };
                trim(mesh->triangles); trim(mesh->uvs); trim(mesh->normals); trim(mesh->layerWeights); trim(mesh->materialRanges);
            }
            D3D11::SetLabGeometry(std::move(mesh));
        }
#endif  // IRIS_RT

        // the linear colour back to the sRGB the game's call takes (it makes it linear again, as LightLogic::ToLinear)
        float ToGamma(float linear)
        {
            linear = std::clamp(linear, 0.0f, 1.0f);
            return linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
        }

#ifdef IRIS_RT
        typedef void(__cdecl* R_AddOmniLightToScene_t)(const float* origin, float radius, float r, float g, float b,
                                                       float intensity);
        R_AddOmniLightToScene_t AddOmni_Trampoline = nullptr;
        thread_local bool addingOwnLight = false;

        // Every omni light added to the scene. Those not the mod's own are the game's effect lights (muzzle flashes,
        // explosions): the ray tracer gets them, on screen or off it.
        void __cdecl AddOmni_Hook(const float* origin, float radius, float r, float g, float b, float intensity)
        {
            if (!addingOwnLight && origin && radius > 1.0f && radius < 5000.0f && intensity > 0.0f && intensity < 1000.0f)
            {
                const glm::vec3 color = LightLogic::ToLinear(glm::clamp(glm::vec3(r, g, b), 0.0f, 1.0f)) * intensity;
                const glm::vec3 at = glm::make_vec3(origin);
                if (std::isfinite(at.x + at.y + at.z + color.x + color.y + color.z))
                    D3D11::NoteEffectLight({at, radius, color});
            }
            // Retain the transient effect event for RT even when the native scene is suppressed.
            if (!addingOwnLight && D3D11::ShouldSuppressNativeLights())
                return;
            AddOmni_Trampoline(origin, radius, r, g, b, intensity);
        }

#endif  // IRIS_RT

        void AddOmni(const LightLogic::State& state, glm::vec3 position)
        {
#ifndef IRIS_RT
            typedef void(__cdecl * R_AddOmniLightToScene_t)(const float* origin, float radius, float r, float g, float b,
                                                            float intensity);
#endif
            const auto R_AddOmniLightToScene =
                reinterpret_cast<R_AddOmniLightToScene_t>(GetGameAddresses().R_AddOmniLightToScene());
            // its colour at its brightest channel 1, that channel as the intensity
            const auto brightest = std::max({state.color.r, state.color.g, state.color.b});
            if (brightest <= 0.0f || state.radius <= 0.0f)
                return;
            const auto color = state.color / brightest;
#ifdef IRIS_RT
            addingOwnLight = true;
#endif
            R_AddOmniLightToScene(&position.x, state.radius, ToGamma(color.r), ToGamma(color.g), ToGamma(color.b),
                                  brightest);
#ifdef IRIS_RT
            addingOwnLight = false;
#endif
        }
        // The game gives each spot light R_AddSpotLightToScene adds (it starts with its type, 2, and a 1 for whether it may
        // take a shadow map) a place in its spot shadow map when the camera is near enough, and the surfaces it lights
        // then read that map as the code texture shadowmapSamplerSpot. The multiplayer game never made one (its maps
        // hold no spot light that casts a shadow), so there was nothing to read: with the camera near the editor's spot,
        // Com_Error(ERR_DROP, "Code texture 'shadowmapSamplerSpot' isn't valid") ended the film, and the game then
        // waited for good on the drawing it had left (the log's "hasn't drawn a frame" line, see Theater.cpp). A light
        // added with no right to a shadow map lights as a spot far from the camera does: plainly.
        std::size_t TakeShadowMapFromSpots(const std::int32_t lightsBefore)
        {
            constexpr std::int32_t MOST_LIGHTS = 32;
            constexpr std::size_t LIGHT_SIZE = 0x160;
            const auto& addresses = GetGameAddresses();
            const auto countAddress = addresses.sceneLightCount();
            const auto firstAddress = addresses.sceneLights();
            if (!countAddress || !firstAddress)
                return 0;
            const std::int32_t stored = *reinterpret_cast<const volatile std::int32_t*>(countAddress);
            const auto count = std::min(stored, MOST_LIGHTS);
            std::size_t changed = 0;
            // (the lights added since: ours, and another thread's now and then, which gets the same)
            for (auto number = std::max(lightsBefore, std::int32_t{0}) + 1; number <= count; ++number)
            {
                const auto light = reinterpret_cast<std::uint8_t*>(firstAddress + number * LIGHT_SIZE);
                if (light[0] == 2 && light[1] == 1)
                {
                    light[1] = 0;
                    ++changed;
                }
            }
            return changed;
        }
        void AddSpot(const LightLogic::State& state, const LightLogic::Placed& placed)
        {
            typedef void(__cdecl * R_AddSpotLightToScene_t)(const float* origin, const float* axis, float radius,
                                                            float innerFraction, float startRadius, float endRadius,
                                                            float r, float g, float b, float intensity,
                                                            const void* def);
            const auto R_AddSpotLightToScene =
                reinterpret_cast<R_AddSpotLightToScene_t>(GetGameAddresses().R_AddSpotLightToScene());
            const auto brightest = std::max({state.color.r, state.color.g, state.color.b});
            if (brightest <= 0.0f || state.radius <= 0.0f || glm::length(placed.direction) < 0.001f)
                return;
            const auto color = state.color / brightest;

            // its axes: forward along its aim, then its side and up
            const auto forward = glm::normalize(placed.direction);
            auto side = glm::cross(glm::vec3(0.0f, 0.0f, 1.0f), forward);
            if (glm::length(side) < 0.001f)
                side = glm::vec3(0.0f, 1.0f, 0.0f);
            side = glm::normalize(side);
            const auto up = glm::cross(forward, side);
            const float axis[9] = {forward.x, forward.y, forward.z, side.x, side.y, side.z, up.x, up.y, up.z};

            const auto halfAngle = glm::radians(std::clamp(state.cone, 2.0f, 170.0f) * 0.5f);
            const auto endRadius = state.radius * std::tan(halfAngle);
            const auto innerFraction = std::clamp(1.0f - state.softness, 0.0f, 0.99f);
            const auto countAddress = GetGameAddresses().sceneLightCount();
            const auto lightsBefore = countAddress ? *reinterpret_cast<const volatile std::int32_t*>(countAddress) : 0;
            R_AddSpotLightToScene(&placed.position.x, axis, state.radius, innerFraction, 0.0f, endRadius,
                                  ToGamma(color.r), ToGamma(color.g), ToGamma(color.b), brightest, nullptr);
            static bool noted = false;
            if (TakeShadowMapFromSpots(lightsBefore) > 0 && !noted)
            {
                noted = true;
                LOG_DEBUG("T6: the editor's spot lights are added with no place in the game's spot shadow map (it has "
                          "none to give in multiplayer: a lit surface reading it ended the film)");
            }
        }

        struct ViewGunFrame
        {
            std::int32_t player;
            std::uint32_t tick;
            std::map<std::uint32_t, Types::TargetBone> bones;
        };
        std::optional<ViewGunFrame> viewGunFrame;

        std::optional<Types::TargetBone> FindViewBone(const std::optional<ViewGunFrame>& viewGun, std::uint32_t id)
        {
            if (viewGun)
                if (const auto bone = viewGun->bones.find(id); bone != viewGun->bones.end())
                    return bone->second;
            return std::nullopt;
        }

        LightLogic::Placed PlaceFollowed(const Types::Actor& actor, std::uint32_t tick,
                                         std::optional<Types::TargetBone> viewGun = std::nullopt)
        {
            auto placed = LightLogic::Place(actor);
            if (const auto& follow = actor.light->follow)
            {
                if (const auto bone = viewGun ? viewGun : Mod::GetGameInterface()->GetTargetBone(follow->target, follow->bone))
                {
                    const auto target = LightLogic::Place(actor, bone->position, bone->axes, bone->yaw);
                    const auto [entry, fresh] = followed.try_emplace(actor.light->id, Followed{target, tick});
                    auto& last = entry->second;
                    // (eased over its Steady as the film plays on; without one, or after a jump back or far ahead,
                    // straight there; paused, as it was)
                    if (!fresh && follow->steady <= 0.0f)
                        last.placed = target;
                    else if (!fresh && tick != last.tick)
                    {
                        if (tick > last.tick && tick - last.tick < 500)
                        {
                            const auto weight = 1.0f - std::exp(-static_cast<float>(tick - last.tick) / 1000.0f /
                                                                follow->steady);
                            last.placed.position = glm::mix(last.placed.position, target.position, weight);
                            const auto direction = glm::mix(last.placed.direction, target.direction, weight);
                            last.placed.direction =
                                glm::length(direction) > 0.001f ? glm::normalize(direction) : target.direction;
                        }
                        else
                            last.placed = target;
                    }
                    last.tick = tick;
                    placed = last.placed;
                }
                else if (const auto last = followed.find(actor.light->id); last != followed.end())
                    placed = last->second.placed;
            }
            return placed;
        }

        // What the light shows in the air (the Look tab's Volumetric light): its beam or glow, whoever lights the scene with it
        void AddVolume(const LightLogic::State& state, const LightLogic::Placed& placed,
                       std::vector<D3D11::VolumeLight>& volume)
        {
            const bool spot = state.kind == Types::LightKind::Spot && glm::length(placed.direction) > 0.001f;
            volume.push_back({.position = placed.position,
                              .radius = state.radius,
                              .color = glm::vec3(state.color) / std::max({state.color.r, state.color.g,
                                                                          state.color.b, 0.0001f}),
                              .intensity = std::max({state.color.r, state.color.g, state.color.b}),
                              .direction = spot ? glm::normalize(placed.direction) : glm::vec3(0.0f, 0.0f, 1.0f),
                              .cone = spot ? state.cone : 0.0f,
                              .softness = state.softness});
        }

        // What the light gives the game's own scene: the game lights its surfaces with it
        void SubmitLight(const Types::Actor& actor, const LightLogic::State& placedState,
                         const LightLogic::Placed& placed, bool& spotUsed)
        {
            const auto* state = &placedState;
            if (state->kind == Types::LightKind::Spot && !spotUsed)
            {
                spotUsed = true;
                AddSpot(*state, placed);
            }
            else if (state->kind == Types::LightKind::Spot && glm::length(placed.direction) > 0.001f)
            {
                // (a point light a third of the way along the beam, as wide as the cone is there and a little more)
                auto point = *state;
                const auto& follow = actor.light->follow;
                if (follow && follow->distance > 0.0f)
                {
                    // (one set back from a bone: at the bone, reaching as far past it as its Radius says)
                    point.radius = std::max(state->radius - follow->distance, 8.0f);
                    AddOmni(point, placed.position + glm::normalize(placed.direction) * follow->distance);
                    return;
                }
                const auto along = state->radius * 0.35f;
                const auto halfAngle = glm::radians(std::clamp(state->cone, 2.0f, 170.0f) * 0.5f);
                // (no smaller than 32 units, unless the light is: a small one keeps its own)
                point.radius = std::clamp(along * std::tan(halfAngle) * 2.0f + state->radius * 0.25f,
                                          std::min(32.0f, state->radius), state->radius);
                AddOmni(point, placed.position + glm::normalize(placed.direction) * along);
            }
            else
                AddOmni(*state, placed.position);
        }

        std::optional<Types::TargetBone> ViewGunBone(const Types::LightFollow& follow, void* object,
                                                    void* pose, unsigned models)
        {
            const auto name = follow.bone == "tag_weapon_right" ? "j_gun" : follow.bone.c_str();
            using FindString = std::uint32_t(__cdecl*)(const char*);
            const auto tag = reinterpret_cast<FindString>(GetGameAddresses().SL_FindString())(name);
            // The first model contains the arms. Auto only selects a bone present on a weapon model.
            for (unsigned i = 1; i <= models; ++i)
            {
                const auto model = i % models;
                if (model == 0 && follow.firstPerson != Types::LightFirstPerson::ViewGun)
                    break;
                float axes[3][3]{}, origin[3]{};
                if (Bones::GetWorldBone(pose, object, tag, axes, origin, model))
                {
                    const auto rotation = glm::make_mat3(&axes[0][0]);
                    const auto position = glm::make_vec3(origin);
                    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
                        return std::nullopt;
                    return Types::TargetBone{position, rotation, position,
                                            glm::degrees(std::atan2(rotation[0].y, rotation[0].x))};
                }
            }
            return std::nullopt;
        }

        // An emitter of particles: what it is at this moment by its keys, and where it was over the stretch of time its
        // particles live (one that moves puts them out from where it was), as the renderer draws them. It has no light
        // for the game: it puts nothing in its scene.
        void AddParticles(std::vector<D3D11::ParticleSystem>& out, const Types::Actor& sceneActor,
                          const LightLogic::Keys& keys, std::uint32_t tick, std::uint32_t timelineTick,
                          const std::optional<Types::TargetBone>& viewBone)
        {
            using Channel = LightLogic::Channel;
            const auto& base = *sceneActor.light;
            if (!base.particles || tick < base.start || out.size() >= D3D11::MAX_PARTICLE_SYSTEMS)
                return;
            // its values as its keys have them now (what moves and looks as it does now); those a particle is born
            // with are as they were when it was, below
            const auto light = LightLogic::ApplyKeys(base, keys, timelineTick);
            if (!light.particles)
                return;
            const auto& emitter = *light.particles;
            // (the numbering of its particles goes by its most rate, and those alive are looked for back by its most
            // life, wherever its keys have them)
            const float maxRate = LightLogic::GetMostKeyed(keys, Channel::Rate, emitter.rate);
            const double maxLife =
                static_cast<double>(LightLogic::GetMostKeyed(keys, Channel::Life, emitter.lifetime)) *
                (1.0 + LightLogic::GetMostKeyed(keys, Channel::LifeVariation, emitter.lifetimeVariation));
            const double since = (static_cast<double>(tick) - static_cast<double>(base.start)) / 1000.0;
            const double emitSeconds = (static_cast<double>(base.end) - static_cast<double>(base.start)) / 1000.0;
            // (its last ones gone)
            if (since > emitSeconds + maxLife + 0.05)
                return;
            if (light.intensity <= 0.0f)
                return;

            D3D11::ParticleSystem system;
            system.id = base.id;
            system.emitter = emitter;
            system.color = glm::clamp(light.color, 0.0f, 1.0f);
            system.brightness = std::clamp(light.intensity, 0.0f, LightLogic::MAX_INTENSITY);
            system.radius = std::clamp(light.radius, LightLogic::MIN_RADIUS, LightLogic::MAX_RADIUS);
            system.spread = std::clamp(light.cone, LightLogic::MIN_CONE, LightLogic::MAX_CONE);
            system.time = since;
            system.emitSeconds = emitSeconds;
            system.history = static_cast<float>(std::min(maxLife, since));
            system.maxRate = maxRate;
            system.maxLife = maxLife;

            // where it is, as its keys have it, and on what it follows (the bone's place now, for the whole stretch)
            const auto placeAt = [&](std::uint32_t atTimeline) {
                return LightLogic::Place(Components::Lights::WithKeyedPlacement(sceneActor, atTimeline));
            };
            std::optional<LightLogic::Placed> fixed;
            if (const auto& follow = base.follow)
            {
                if (const auto bone = viewBone ? viewBone : Mod::GetGameInterface()->GetTargetBone(follow->target, follow->bone))
                {
                    fixed = LightLogic::Place(Components::Lights::WithKeyedPlacement(sceneActor, timelineTick),
                                              bone->position, bone->axes, bone->yaw);
                    followed[base.id] = Followed{*fixed, tick};
                }
                else if (const auto last = followed.find(base.id); last != followed.end())
                    fixed = last->second.placed;
                else
                    return;
            }
            const bool moves = !keys[static_cast<std::size_t>(Channel::Position)].empty() ||
                               !keys[static_cast<std::size_t>(Channel::Aim)].empty();
            LightLogic::Placed now = fixed ? *fixed : placeAt(timelineTick);
            for (int i = 0; i < D3D11::PARTICLE_PATH_SAMPLES; ++i)
            {
                auto placed = now;
                if (!fixed && moves && i + 1 < D3D11::PARTICLE_PATH_SAMPLES)
                {
                    const double along = 1.0 - static_cast<double>(i) / (D3D11::PARTICLE_PATH_SAMPLES - 1);
                    const double at = std::max(since - system.history * along, 0.0);
                    const auto actorTick = static_cast<std::uint32_t>(
                        std::llround(static_cast<double>(base.start) + at * 1000.0));
                    placed = placeAt(Components::Playback::ActorToTimelineTick(actorTick));
                }
                system.path[i] = placed.position;
                system.aim[i] = glm::length(placed.direction) > 0.001f ? glm::normalize(placed.direction)
                                                                      : glm::vec3(0.0f, 0.0f, 1.0f);
            }

            // what each is born with, as its keys had it at each of those moments
            const bool bornKeyed = std::ranges::any_of(
                std::array{Channel::Radius, Channel::Cone, Channel::Rate, Channel::Life, Channel::LifeVariation,
                           Channel::Speed, Channel::SpeedVariation, Channel::Size, Channel::SizeVariation},
                [&](Channel channel) { return !keys[static_cast<std::size_t>(channel)].empty(); });
            for (int i = 0; i < D3D11::PARTICLE_PATH_SAMPLES; ++i)
            {
                auto then = light;
                if (bornKeyed && i + 1 < D3D11::PARTICLE_PATH_SAMPLES)
                {
                    const double along = 1.0 - static_cast<double>(i) / (D3D11::PARTICLE_PATH_SAMPLES - 1);
                    const double at = std::max(since - system.history * along, 0.0);
                    const auto actorTick = static_cast<std::uint32_t>(
                        std::llround(static_cast<double>(base.start) + at * 1000.0));
                    then = LightLogic::ApplyKeys(base, keys, Components::Playback::ActorToTimelineTick(actorTick));
                }
                const auto& born = *then.particles;
                system.birth[i] = {.life = born.lifetime,
                                   .lifeVariation = born.lifetimeVariation,
                                   .speed = born.speed,
                                   .speedVariation = born.speedVariation,
                                   .size = born.size,
                                   .sizeVariation = born.sizeVariation,
                                   .rate = maxRate > 0.0f ? born.rate / maxRate : 0.0f,
                                   .spread = then.cone,
                                   .radius = then.radius};
            }

            // the floor: what is under it, looked for straight down (or this far below it)
            if (emitter.bounce)
            {
                if (!emitter.fixedFloor)
                    if (const auto hit = Functions::TraceMap(now.position + glm::vec3(0.0f, 0.0f, 4.0f),
                                                             now.position - glm::vec3(0.0f, 0.0f, 6000.0f)))
                        system.floorZ = hit->z;
                if (!system.floorZ)
                    system.floorZ = now.position.z - emitter.floorDrop;
            }
            out.push_back(std::move(system));
        }
    }  // namespace

#ifdef IRIS_RT
    void Install()
    {
        HookManager::CreateHook(GetGameAddresses().R_AddOmniLightToScene(),
                                reinterpret_cast<std::uintptr_t>(AddOmni_Hook),
                                reinterpret_cast<std::uintptr_t*>(&AddOmni_Trampoline));
    }
#endif

    void OnFilmStarted()
    {
        // (the catalog is the props', Props::OnFilmStarted)
        followed.clear();
#ifdef IRIS_RT
        geometryCaptured = false;
        framesBeforeCapture = 0;
        D3D11::SetLabGeometry(nullptr);
#endif
        viewGunFrame.reset();
        // (the lights of the film before, and the generation they were read at: this film's scene is read again)
        sceneGeneration.reset();
        scene.clear();
        loggedFirst = false;
        lastTick.reset();
    }

    void AddToScene(std::optional<std::int32_t> firstPersonClient)
    {
#ifdef IRIS_RT
        try
        {
            // (the map's geometry is a big copy in a 32 bit game: only once ray tracing is switched on)
            if (D3D11::RayTracingWanted())
                CaptureWorldGeometry();
        }
        catch (const std::exception& e)
        {
            geometryCaptured = true;
            D3D11::SetLabGeometry(nullptr);
            LOG_ERROR("Custom shadow geometry unavailable: {}", e.what());
        }
#endif
        auto viewGun = std::exchange(viewGunFrame, std::nullopt);
        if (viewGun && (!firstPersonClient || viewGun->player != *firstPersonClient ||
                        viewGun->tick != Mod::GetGameInterface()->GetDemoInfo().gameTick))
            viewGun.reset();
        // what's put in the scene goes where the line from the camera (or down from it, to drop it to the ground)
        // first hits the map; a light in front of the camera, in the air (core moves it there: see
        // Components::Actors::Place)
        for (const auto& request : Components::Actors::TakePlacementRequests())
        {
            // (Clip to nearest ground: where the game finds none, it stays)
            if (request.clip)
            {
                if (const auto ground = Functions::FindNearestGround(request.origin))
                    Components::Actors::Place(request, *ground);
                continue;
            }
            const auto actor = Components::Actors::GetActor(request.id);
            const bool light = actor && actor->light;
            // (a picture lies flat on what the line hits: which way that faces, from two more lines just beside it;
            // where those land on something else, an edge, it faces back along the line; an emitter of particles goes
            // there too, and points out of it)
            if (actor && ((actor->placedProp && actor->placedProp->IsImage()) ||
                          (actor->light && actor->light->particles)))
            {
                const auto along = glm::length(request.direction) > 0.0f ? glm::normalize(request.direction)
                                                                         : glm::vec3(1.0f, 0.0f, 0.0f);
                auto side = glm::cross(along, glm::vec3(0.0f, 0.0f, 1.0f));
                side = glm::length(side) < 0.001f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::normalize(side);
                const auto above = glm::cross(side, along);
                const auto hit = Functions::FindPlace(request.origin, along, PLACE_AHEAD);
                const auto beside = Functions::FindPlace(request.origin, along + side * 0.004f, PLACE_AHEAD);
                const auto over = Functions::FindPlace(request.origin, along + above * 0.004f, PLACE_AHEAD);
                auto normal = glm::cross(beside - hit, over - hit);
                const auto reach = glm::distance(hit, request.origin);
                const bool sameSurface = glm::length(normal) > 1e-8f &&
                                         std::abs(glm::distance(beside, request.origin) - reach) < reach * 0.05f + 1.0f &&
                                         std::abs(glm::distance(over, request.origin) - reach) < reach * 0.05f + 1.0f;
                normal = sameSurface ? glm::normalize(normal) : -along;
                if (glm::dot(normal, along) > 0.0f)
                    normal = -normal;
                Components::Actors::Place(request, hit, normal);
                continue;
            }
            Components::Actors::Place(request, light ? request.origin + glm::normalize(request.direction) * PLACE_AHEAD
                                                     : Functions::FindPlace(request.origin, request.direction,
                                                                            PLACE_AHEAD));
        }

        if (const auto generation = Components::Actors::GetGeneration(); sceneGeneration != generation)
        {
            sceneGeneration = generation;
            scene = Components::Actors::GetActors();
            followed.clear();
            viewGun.reset();
        }
        // the people of the scene, for the weather to leave out of the snow and wetness it lays over the ground (their
        // depth is a low poly mesh, whose flat faces took it as patches): each one's pelvis; and whether the view is a
        // first-person one, with the player's hands and gun close in front of it. All of them, the actors first (a demo's
        // own players can fill the weather's room by themselves: it keeps the ones nearest the camera)
        if (D3D11::WeatherNeedsPeople())
        {
            constexpr std::size_t MOST_PEOPLE = 96;
            std::vector<glm::vec3> people;
            const auto pelvis = [&](const Types::BoneCameraTarget& target) {
                if (people.size() < MOST_PEOPLE)
                    if (const auto bone = Mod::GetGameInterface()->GetTargetBone(target, "j_mainroot"))
                        people.push_back(bone->position);
            };
            for (const auto& actor : Components::Actors::GetActors())
                if (!actor.models.empty() && !actor.hidden)
                    pelvis({Types::BoneCameraTargetKind::Actor, static_cast<std::int32_t>(actor.id)});
            const auto actorsFound = people.size();
            for (std::int32_t client = 0; client < 18; ++client)
                pelvis({Types::BoneCameraTargetKind::Player, client});
            // (for the log, when it changes: whether the actors are among the people it is told of)
            static std::pair<std::size_t, std::size_t> told{9999, 9999};
            if (told != std::pair{actorsFound, people.size() - actorsFound})
            {
                told = {actorsFound, people.size() - actorsFound};
                LOG_DEBUG("T6: the weather is told of the pelvis of {} actors and {} players", told.first, told.second);
            }
            D3D11::SetWeatherPeople(std::move(people), firstPersonClient.has_value());
        }
        if (std::ranges::none_of(scene, [](const Types::Actor& actor) { return actor.light.has_value(); }))
        {
#ifdef IRIS_RT
            D3D11::SetLabLights({});
#endif
            D3D11::SetVolumeLights({});
            D3D11::SetParticleSystems({});
            return;
        }

        // (for finding why lights don't show: what was added, and the scene's count after, every 3 s)
        static ULONGLONG lastReport = 0;
        std::string report;
        const bool reporting = GetTickCount64() - lastReport > 3000;
        if (reporting)
            lastReport = GetTickCount64();
        // the game draws one spot light a frame (more are added to its list, but only one lights anything), so the
        // first spot is a spot and the others are drawn as point lights where their beams land, as near as it goes
        bool spotUsed = false;
#ifdef IRIS_RT
        const bool traced = D3D11::RayTracingOwnsCustomLights();
        std::vector<D3D11::LabLight> labLights;
#endif
        std::vector<D3D11::VolumeLight> volume;
        std::vector<D3D11::ParticleSystem> particleSystems;
        const auto tick = Components::Playback::GetActorTick();
        const auto timelineTick = Components::Playback::GetTimelineTick();
        const bool capturing = Components::CaptureManager::Get().IsCapturing();
        if ((capturing && !wasCapturing) ||
            (lastTick && (timelineTick < *lastTick ||
                          timelineTick - *lastTick > Components::BoneCameraLogic::MAX_STEADY_STEP)))
            followed.clear();
        wasCapturing = capturing;
        lastTick = timelineTick;
        const auto keys = Components::Lights::GetKeys();
        for (const auto& sceneActor : scene)
        {
            if (!sceneActor.light || sceneActor.hidden)
                continue;
            const auto viewBone = FindViewBone(viewGun, sceneActor.light->id);
            // (an emitter of particles: the renderer's, no light of the game's)
            if (sceneActor.light->particles)
            {
                const auto own = keys ? keys->find(sceneActor.light->id) : decltype(keys->end()){};
                AddParticles(particleSystems, sceneActor, keys && own != keys->end() ? own->second : LightLogic::Keys{},
                             tick, timelineTick, viewBone);
                continue;
            }
            const auto found = keys ? keys->find(sceneActor.light->id) : decltype(keys->end()){};
            auto state = LightLogic::GetState(
                sceneActor, keys && found != keys->end() ? found->second : LightLogic::Keys{}, tick, timelineTick);
            if (!state)
            {
                if (reporting)
                    report += std::format(" [{}: no state at this tick]", sceneActor.name);
                continue;
            }

            const auto actor = Components::Lights::WithKeyedPlacement(sceneActor, timelineTick);
            // (set back from a bone: its Radius is how far past the bone it reaches, so it lights the body and not
            // what's behind it)
            auto reach = *state;
            if (const auto& follow = actor.light->follow; follow && follow->distance > 0.0f)
                reach.radius = follow->distance + state->radius;
            state = reach;
            const auto placed = PlaceFollowed(actor, tick, viewBone);
            if (!loggedFirst)
            {
                loggedFirst = true;
                LOG_DEBUG("T6: adding light {} at ({:.0f}, {:.0f}, {:.0f}), radius {:.0f}", actor.name,
                          placed.position.x, placed.position.y, placed.position.z, state->radius);
            }
            if (reporting)
                report += std::format(" [{} {} at ({:.0f}, {:.0f}, {:.0f}) radius {:.0f} colour ({:.2f}, {:.2f}, {:.2f})]",
                                      actor.name, state->kind == Types::LightKind::Spot ? "spot" : "omni",
                                      placed.position.x, placed.position.y, placed.position.z, state->radius,
                                      state->color.r, state->color.g, state->color.b);
#ifdef IRIS_RT
            const auto outer = glm::radians(std::clamp(state->cone, 2.0f, 170.0f) * 0.5f);
            labLights.push_back({placed.position, state->radius, placed.direction,
                                 state->kind == Types::LightKind::Spot ? std::cos(outer) : -1.0f, state->color,
                                 std::cos(outer * std::clamp(1.0f - state->softness, 0.01f, 0.99f))});
#endif
            // (its beam and glow in the air: drawn over the picture whoever lights the scene with it, the ray tracer's picture too)
            AddVolume(*state, placed, volume);
#ifdef IRIS_RT
            // (the ray tracer lights with these, the first eight: the game's lights would be a second set of the same)
            if (traced && labLights.size() <= 8)
                continue;
#endif
            SubmitLight(actor, *state, placed, spotUsed);
        }
#ifdef IRIS_RT
        D3D11::SetLabLights(labLights);
#endif
        D3D11::SetVolumeLights(std::move(volume));
        D3D11::SetParticleSystems(std::move(particleSystems));
        if (reporting)
            LOG_DEBUG("T6: lights added this frame:{}; the scene's lights now {}, r_dlightLimit {}", report,
                      *reinterpret_cast<const int*>(0x3553BFC),
                      Functions::GetDvarNumber("r_dlightLimit").value_or(-1.0f));
    }
    void OnViewGunSubmitted(void* object, void* pose)
    {
        const auto followsViewGun = [](const Types::Actor& actor) {
            return !actor.hidden && actor.light && actor.light->follow &&
                   actor.light->follow->target.kind == Types::BoneCameraTargetKind::Player &&
                   actor.light->follow->firstPerson != Types::LightFirstPerson::Body;
        };
        if (std::ranges::none_of(scene, followsViewGun) || !GR::Readable(pose, 3) || !GR::Readable(object, 11))
            return;
        const auto models = static_cast<const std::uint8_t*>(object)[9];
        const auto player = Mod::GetGameInterface()->GetFollowedPlayer();
        if (!player || models == 0 || models > 64)
            return;
        // Redacted submits the view gun before CG_CalcViewValues on the main view path.
        // Save the resolved transforms. The engine owns the DObj and pose pointers.
        ViewGunFrame frame{*player, Mod::GetGameInterface()->GetDemoInfo().gameTick, {}};
        for (const auto& actor : scene)
            if (followsViewGun(actor) && actor.light->follow->target.id == *player)
                if (const auto bone = ViewGunBone(*actor.light->follow, object, pose, models))
                    frame.bones.emplace(actor.light->id, *bone);
        if (!frame.bones.empty())
            viewGunFrame = std::move(frame);
    }
}  // namespace IWXMVM::T6::Lights
