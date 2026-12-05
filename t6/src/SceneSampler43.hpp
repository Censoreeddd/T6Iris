#pragma once
#include "StdInclude.hpp"
#include <array>
#include <map>
#include <set>
#include "Components/SceneExport.hpp"

namespace IWXMVM::T6::GR
{
    // Redacted MP v43 DObj and XModel layouts, shared with the T6MVM recorder.
    struct ModelHeader43
    {
        const char* name;
        std::uint8_t boneCount, rootBoneCount, surfaceCount, lodRamp;
        const std::uint16_t* boneNames;
    };
    struct AnimatedBone43
    {
        float quaternion[4];
        float origin[3];
        float translationWeight;
    };
    static_assert(sizeof(ModelHeader43)==12,"Redacted collector requires x86.");
    static_assert(sizeof(AnimatedBone43)==32,"Unexpected engine bone layout.");

    inline bool Readable(const void* pointer, size_t size)
    {
        const auto address=reinterpret_cast<uintptr_t>(pointer);
        MEMORY_BASIC_INFORMATION region{};
        if (!address || !size || address > UINTPTR_MAX-size ||
            !VirtualQuery(pointer,&region,sizeof(region)) || region.State!=MEM_COMMIT ||
            (region.Protect & (PAGE_NOACCESS|PAGE_GUARD))) return false;
        return address+size <= reinterpret_cast<uintptr_t>(region.BaseAddress)+region.RegionSize;
    }
    template<class T> inline T Read(const void* pointer,size_t offset=0)
    {
        const auto* address=static_cast<const std::uint8_t*>(pointer)+offset;
        if (!Readable(address,sizeof(T))) throw std::runtime_error("Unreadable engine model data.");
        T result;
        memcpy(&result,address,sizeof(result));
        return result;
    }
    inline std::string Name(const char* pointer)
    {
        if (!pointer) throw std::runtime_error("Missing engine asset name.");
        std::string name;
        while (name.size()<256)
        {
            const auto* current=pointer+name.size();
            MEMORY_BASIC_INFORMATION region{};
            if (!VirtualQuery(current,&region,sizeof(region)) || region.State!=MEM_COMMIT ||
                (region.Protect&(PAGE_NOACCESS|PAGE_GUARD)))
                throw std::runtime_error("Unreadable engine asset name.");
            const auto available=reinterpret_cast<uintptr_t>(region.BaseAddress)+region.RegionSize-reinterpret_cast<uintptr_t>(current);
            const auto length=(std::min)(size_t(256-name.size()),size_t(available));
            const auto* end=static_cast<const char*>(memchr(current,0,length));
            name.append(current,end ? size_t(end-current) : length);
            if (end) { if (name.empty()) throw std::runtime_error("Empty engine asset name."); return name; }
        }
        throw std::runtime_error("Engine asset name exceeds the expected limit.");
    }

    namespace capture = workbench::capture;

    class SceneSampler43
    {
    public:
        static std::uintptr_t GameBase()
        {
            return reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
        }

        std::optional<capture::EntitySample> Observe(void* object, void* pose, int id,
                                                      std::uint8_t category, float scale)
        {
            if (!object || !pose)
                return std::nullopt;
            const auto count = Read<std::uint8_t>(object, 10);
            if (count == 0 || count > 160)
                return std::nullopt;
            const Submission submission{object, pose, id, scale};
            Evaluate(submission, count);
            return Sample(submission, category);
        }

        void Reset() { models_.clear(); boneNames_.clear(); }

        static bool SupportsCurrentGame()
        {
    
            // DObjGetRotTransArray: mov eax,[esp+4]; mov eax,[eax+54h]; ret.
            const std::uint8_t expected[]{0x8b,0x44,0x24,0x04,0x8b,0x40,0x54,0xc3};
            const void* entry=reinterpret_cast<void*>(GameBase()+0x2e6450);
            return Readable(entry,sizeof(expected)) && memcmp(entry,expected,sizeof(expected))==0;
        }

    private:
        struct Submission { void* object; void* pose; int id; float scale; };
        struct ModelMetadata { std::string name; std::vector<std::string> bones; };
        const ModelMetadata& Metadata(ModelHeader43* pointer)
        {
            auto existing=models_.find(pointer);
            if (existing!=models_.end()) return existing->second;
            const auto header=Read<ModelHeader43>(pointer);
            if (!header.boneCount || !Readable(header.boneNames,header.boneCount*sizeof(std::uint16_t)))
                throw std::runtime_error("Invalid model bone range.");
            ModelMetadata model{Name(header.name),{}};
            for (unsigned b=0;b<header.boneCount;++b)
            {
                const auto tag=header.boneNames[b];
                auto found=boneNames_.find(tag);
                if (found==boneNames_.end())
                {
                    const auto pool=GameBase()+0x2822f80;
                    found=boneNames_.emplace(tag,Name(reinterpret_cast<const char*>(pool+24u*tag+4))).first;
                }
                model.bones.push_back(found->second);
            }
            return models_.emplace(pointer,std::move(model)).first->second;
        }

        static void Evaluate(const Submission& submission,unsigned count)
        {
            const auto base=GameBase();
            using Lock=void(__cdecl*)(void*);
            using Prepare=int(__cdecl*)(void*,unsigned,AnimatedBone43**);
            using Pose=void(__cdecl*)(void*,void*,const std::uint32_t*);
            using Skeleton=void(__cdecl*)(void*,const std::uint32_t*);
            reinterpret_cast<Lock>(base+0x13d0c0)(submission.object);
            struct Unlock
            {
                void* object; Lock release;
                ~Unlock() { release(object); }
            } unlock{submission.object,reinterpret_cast<Lock>(base+0x1f14f0)};
            AnimatedBone43* matrices=nullptr;
            reinterpret_cast<Prepare>(base+0x01cd70)(submission.object,0,&matrices);
            if (!matrices) throw std::runtime_error("The engine could not allocate the current skeleton.");
            std::array<std::uint32_t,5> bits{};
            for (unsigned i=0;i<count;++i) bits[i/32]|=0x80000000u>>(i%32);
            const auto complete=Read<std::array<std::uint32_t,5>>(submission.object,0x3c);
            bool ready=true;
            for (unsigned i=0;i<5;++i) if ((complete[i]&bits[i])!=bits[i]) ready=false;
            if (!ready)
            {
                reinterpret_cast<Pose>(base+0x073020)(submission.pose,submission.object,bits.data());
                reinterpret_cast<Skeleton>(base+0x25b4e0)(submission.object,bits.data());
            }
        }

        static capture::BoneSample Bone(const AnimatedBone43& bone,const std::string& name,float scale)
        {
            const float x=bone.quaternion[0], y=bone.quaternion[1], z=bone.quaternion[2], w=bone.quaternion[3];
            const float t=bone.translationWeight;
            const float xx=x*x*t, yy=y*y*t, zz=z*z*t;
            capture::BoneSample result{name,{bone.origin[0],bone.origin[1],bone.origin[2],
                (1-yy-zz)*scale,(x*y*t+z*w*t)*scale,(x*z*t-y*w*t)*scale,
                (x*y*t-z*w*t)*scale,(1-xx-zz)*scale,(y*z*t+x*w*t)*scale,
                (x*z*t+y*w*t)*scale,(y*z*t-x*w*t)*scale,(1-xx-yy)*scale}};
            return result;
        }

        capture::EntitySample Sample(const Submission& submission,std::uint8_t category)
        {
            const auto count=Read<std::uint8_t>(submission.object,9);
            const auto totalBones=Read<std::uint8_t>(submission.object,10);
            const auto models=Read<ModelHeader43**>(submission.object,0x78);
            if (!count || count>64 || !totalBones || totalBones>160 || !Readable(models,count*sizeof(void*)))
                throw std::runtime_error("Unsupported DObj model layout.");
            capture::EntitySample entity;
            entity.id=static_cast<std::int32_t>(submission.id);
            entity.category=static_cast<std::uint8_t>(category);
            // DObjGetHidePartBits (RVA 0x078580) copies these five words;
            // DObjSetHidePartBits (0x257270) writes the same range.
            const auto hidden=Read<std::array<std::uint32_t,5>>(submission.object,0x5c);
            unsigned offset=0;
            for (unsigned m=0;m<count;++m)
            {
                const auto& metadata=Metadata(models[m]);
                if (offset+metadata.bones.size()>totalBones)
                    throw std::runtime_error("Invalid model bone range.");

                capture::ModelSample model;
                model.name=metadata.name;
                const auto* matrices=Read<AnimatedBone43*>(submission.object,0x54);
                if (!Readable(matrices,totalBones*sizeof(AnimatedBone43)))
                    throw std::runtime_error("The rendered model has no current bone matrices.");
                for (unsigned b=0;b<metadata.bones.size();++b)
                {
                    model.bones.push_back(Bone(matrices[offset+b],metadata.bones[b],submission.scale));
                    const unsigned index=offset+b;
                    if (hidden[index/32] & (0x80000000u>>(index%32)))
                        model.hiddenBones.push_back(metadata.bones[b]);
                }
                offset+=static_cast<unsigned>(metadata.bones.size());
                entity.models.push_back(std::move(model));
            }
            return entity;
        }

        std::map<std::uint16_t,std::string> boneNames_;
        std::map<ModelHeader43*,ModelMetadata> models_;
    };
}
