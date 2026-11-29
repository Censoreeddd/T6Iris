#include "StdInclude.hpp"
#include "CampaignModels.hpp"

#include <d3d11.h>
#include <fstream>
#include <functional>
#include <malloc.h>
#include <map>
#include <mutex>

#include "D3D11.hpp"

namespace IWXMVM::T6::CampaignModels
{
    namespace
    {
        // The game's structures at 32 bits, as OpenAssetTools' T6_Assets.h lays them out (sizes and offsets from a
        // compile at 32 bits); only what's written here is read by the game.
        //   XModel (0xF8): name +0, numBones +4, numRootBones +5, numsurfs +6, lodRampType +7, boneNames +8,
        //   parentList +0xC, quats +0x10, trans +0x14 (four floats a bone), partClassification +0x18, baseMat +0x1C,
        //   surfs +0x20, materialHandles +0x24, lodInfo[4] +0x28 (0x1C each), collSurfs +0x98, numCollSurfs +0x9C,
        //   contents +0xA0, boneInfo +0xA4, radius +0xA8, mins +0xAC, maxs +0xB8, numLods +0xC4, collLod +0xC6,
        //   himipInvSqRadii +0xC8, memUsage +0xCC, flags +0xD0, bad +0xD4, physPreset +0xD8, numCollmaps +0xDC,
        //   collmaps +0xE0, physConstraints +0xE4, lightingOriginOffset +0xE8, lightingOriginRange +0xF4
        //   XSurface (0x50, 16 aligned): tileMode +0, vertListCount +1, flags +2, vertCount +4, triCount +6,
        //   baseVertIndex +8, triIndices +0xC, vertInfo +0x10 (vertCount[4] +0, vertsBlend +8, tensionData +0xC),
        //   verts0 +0x20, vb0 +0x24, vertList +0x28, indexBuffer +0x2C, partBits[5] +0x30
        //   XRigidVertList (12): boneOffset, vertCount, triOffset, triCount (u16s), collisionTree
        //   XBoneInfo (0x2C): bounds[2], offset (floats), radiusSquared, collmap (char)
        //   DObjAnimMat (0x20)
        constexpr std::size_t XMODEL_SIZE = 0xF8, XSURFACE_SIZE = 0x50, BONE_INFO_SIZE = 0x2C, MAT_SIZE = 0x20,
                              LOD_SIZE = 0x1C, RIGID_LIST_SIZE = 12;
        constexpr std::size_t MATERIAL_TECHSET = 92;
        constexpr std::uint32_t MAX_BONES = 160;

        std::mutex builtMutex;
        std::vector<Model> built;
        std::map<std::string, std::uint8_t*, std::less<>> byName;

        // memory the models live in (and so does for good: the game may be holding any of it); 16 aligned, zeroed
        std::uint8_t* Allocate(std::size_t size)
        {
            size = std::max<std::size_t>(size, 16);
            auto* memory = static_cast<std::uint8_t*>(_aligned_malloc((size + 15) & ~std::size_t(15), 16));
            if (memory)
                std::memset(memory, 0, (size + 15) & ~std::size_t(15));
            return memory;
        }

        template <typename T>
        void Store(std::uint8_t* at, std::size_t offset, T value)
        {
            std::memcpy(at + offset, &value, sizeof(T));
        }

        struct Reader
        {
            const std::uint8_t* position;
            const std::uint8_t* end;
            bool ok = true;

            const std::uint8_t* Take(std::size_t size)
            {
                if (!ok || static_cast<std::size_t>(end - position) < size)
                {
                    ok = false;
                    return nullptr;
                }
                const auto taken = position;
                position += size;
                return taken;
            }
            template <typename T>
            T Get()
            {
                T value{};
                if (const auto bytes = Take(sizeof(T)))
                    std::memcpy(&value, bytes, sizeof(T));
                return value;
            }
            std::string String()
            {
                const auto size = Get<std::uint16_t>();
                const auto bytes = Take(size);
                return bytes ? std::string(reinterpret_cast<const char*>(bytes), size) : std::string();
            }
            // an array copied into game memory
            std::uint8_t* Copy(std::size_t size)
            {
                const auto bytes = Take(size);
                if (!bytes)
                    return nullptr;
                auto* memory = Allocate(size);
                if (memory)
                    std::memcpy(memory, bytes, size);
                return memory;
            }
        };

        // a string kept for good (the game's materials point at their names)
        const char* KeepString(const std::string& text)
        {
            auto* memory = Allocate(text.size() + 1);
            if (memory)
                std::memcpy(memory, text.c_str(), text.size());
            return reinterpret_cast<const char*>(memory);
        }

        struct PackedMaterial
        {
            std::string name;
            std::string techset;
            std::uint8_t textureCount = 0;
        };

        // (what the pack's material says that this build doesn't use yet is skipped, as WriteMaterial writes it)
        bool ReadMaterial(Reader& reader, PackedMaterial& material)
        {
            material.name = reader.String();
            material.techset = reader.String();
            reader.Take(4 + 1 + 1 + 1 + 4 + 4 + 4 + 4);  // gameFlags, sortKey, atlas rows and columns, surface bits...
            reader.Take(36);                              // stateBitsEntry
            material.textureCount = reader.Get<std::uint8_t>();
            const auto constants = reader.Get<std::uint8_t>();
            reader.Take(4);  // stateBitsCount, stateFlags, cameraRegion, probeMipBits
            for (unsigned t = 0; t < material.textureCount && reader.ok; ++t)
            {
                reader.Take(4 + 1 + 1 + 1 + 1 + 1);  // nameHash, nameStart, nameEnd, samplerState, semantic, mature
                reader.String();                     // the image's name
            }
            reader.Take(32u * constants);
            return reader.ok;
        }

        bool SkipImage(Reader& reader)
        {
            reader.String();
            reader.Take(4 + 4 + 1 + 4 + 2 + 2);  // hash, dataHash, streaming, format, width, height
            if (reader.Get<std::uint8_t>())
            {
                const auto mips = reader.Get<std::uint8_t>();
                for (unsigned m = 0; m < mips && reader.ok; ++m)
                    reader.Take(reader.Get<std::uint32_t>());
            }
            return reader.ok;
        }

        struct SurfaceInfo
        {
            std::string material;
            float himip = 0.0f;
        };

        // A buffer of the game's device from bytes, null when it couldn't be made
        ID3D11Buffer* MakeBuffer(ID3D11Device* device, const void* bytes, std::size_t size, UINT bind)
        {
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = static_cast<UINT>(size);
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = bind;
            D3D11_SUBRESOURCE_DATA data{};
            data.pSysMem = bytes;
            ID3D11Buffer* buffer = nullptr;
            if (FAILED(device->CreateBuffer(&desc, &data, &buffer)))
                return nullptr;
            return buffer;
        }

        // One model of the pack, built; null (with the reason) when it can't be
        std::uint8_t* BuildModel(Reader& reader, const Donors& donors, std::vector<PackedMaterial>& materialsOut,
                                 std::string& why, std::vector<SurfaceInfo>& surfaceInfos, ID3D11Device* device)
        {
            auto* model = Allocate(XMODEL_SIZE);
            const auto name = reader.String();
            const auto bones = reader.Get<std::uint8_t>();
            const auto roots = reader.Get<std::uint8_t>();
            const auto surfaces = reader.Get<std::uint8_t>();
            const auto ramp = reader.Get<std::uint8_t>();
            const auto numLods = reader.Get<std::uint16_t>();
            const auto collLod = reader.Get<std::int16_t>();
            const auto radius = reader.Get<float>();
            float mins[3], maxs[3], origin[3];
            for (auto& value : mins)
                value = reader.Get<float>();
            for (auto& value : maxs)
                value = reader.Get<float>();
            const auto flags = reader.Get<std::uint32_t>();
            const auto contents = reader.Get<std::uint32_t>();
            for (auto& value : origin)
                value = reader.Get<float>();
            const auto originRange = reader.Get<float>();
            if (!reader.ok || bones == 0 || bones > MAX_BONES || roots > bones || surfaces == 0)
            {
                why = std::format("{}: its header is wrong ({} bones, {} roots, {} surfaces)", name, bones, roots,
                                  surfaces);
                return nullptr;
            }

            // the bones' names as script strings
            auto* boneNames = Allocate(2u * bones);
            for (unsigned b = 0; b < bones; ++b)
            {
                const auto text = reader.String();
                Store<std::uint16_t>(boneNames, 2u * b, donors.scriptString(text.c_str()));
            }
            const unsigned moving = bones - roots;
            auto* parentList = Allocate(moving);
            auto* quats = Allocate(8u * moving);
            auto* trans = Allocate(16u * moving);
            for (unsigned b = 0; b < moving; ++b)
            {
                Store<std::uint8_t>(parentList, b, reader.Get<std::uint8_t>());
                if (const auto* q = reader.Take(8))
                    std::memcpy(quats + 8u * b, q, 8);
                if (const auto* t = reader.Take(12))
                    std::memcpy(trans + 16u * b, t, 12);
            }
            auto* baseMat = Allocate(MAT_SIZE * bones);
            auto* classification = Allocate(bones);
            for (unsigned b = 0; b < bones; ++b)
            {
                if (const auto* m = reader.Take(MAT_SIZE))
                    std::memcpy(baseMat + MAT_SIZE * b, m, MAT_SIZE);
                Store<std::uint8_t>(classification, b, reader.Get<std::uint8_t>());
            }
            auto* boneInfo = Allocate(BONE_INFO_SIZE * bones);
            for (unsigned b = 0; b < bones; ++b)
            {
                if (const auto* i = reader.Take(40))
                    std::memcpy(boneInfo + BONE_INFO_SIZE * b, i, 40);
                Store<std::uint8_t>(boneInfo, BONE_INFO_SIZE * b + 40, reader.Get<std::uint8_t>());
            }
            for (unsigned l = 0; l < 4; ++l)
                if (const auto* lod = reader.Take(LOD_SIZE))
                    std::memcpy(model + 0x28 + LOD_SIZE * l, lod, LOD_SIZE);

            auto* surfs = Allocate(XSURFACE_SIZE * surfaces);
            auto* himip = Allocate(4u * surfaces);
            surfaceInfos.clear();
            for (unsigned s = 0; s < surfaces && reader.ok; ++s)
            {
                auto* surface = surfs + XSURFACE_SIZE * s;
                const auto tileMode = reader.Get<std::uint8_t>();
                const auto listCount = reader.Get<std::uint8_t>();
                const auto surfaceFlags = reader.Get<std::uint16_t>();
                const auto vertCount = reader.Get<std::uint16_t>();
                const auto triCount = reader.Get<std::uint16_t>();
                const auto baseVert = reader.Get<std::uint16_t>();
                Store(surface, 0, tileMode);
                Store(surface, 1, listCount);
                Store(surface, 2, surfaceFlags);
                Store(surface, 4, vertCount);
                Store(surface, 6, triCount);
                Store(surface, 8, baseVert);
                if (const auto* bits = reader.Take(20))
                    std::memcpy(surface + 0x30, bits, 20);
                std::uint16_t counts[4]{};
                if (const auto* c = reader.Take(8))
                    std::memcpy(counts, c, 8);
                std::memcpy(surface + 0x10, counts, 8);
                const bool hasBlend = reader.Get<std::uint8_t>() != 0;
                const bool hasTension = reader.Get<std::uint8_t>() != 0;

                auto* verts = reader.Copy(32u * vertCount);
                auto* tris = reader.Copy(6u * triCount);
                auto* lists = Allocate(RIGID_LIST_SIZE * std::max<unsigned>(listCount, 1));
                for (unsigned v = 0; v < listCount; ++v)
                    if (const auto* list = reader.Take(8))
                        std::memcpy(lists + RIGID_LIST_SIZE * v, list, 8);
                std::uint8_t* blend = nullptr;
                if (hasBlend)
                {
                    const std::size_t values = static_cast<std::size_t>(counts[0]) + 3u * counts[1] + 5u * counts[2] +
                                               7u * counts[3];
                    blend = reader.Copy(2 * values);
                }
                std::uint8_t* tension = nullptr;
                if (hasTension)
                    tension = reader.Copy(4u * (counts[0] + counts[1] + counts[2] + counts[3]));
                SurfaceInfo info;
                info.material = reader.String();
                info.himip = reader.Get<float>();
                if (!reader.ok || !verts || !tris)
                {
                    why = std::format("{}: surface {} is cut short", name, s);
                    return nullptr;
                }
                Store(surface, 0xC, tris);
                Store(surface, 0x18, blend);
                Store(surface, 0x1C, tension);
                Store(surface, 0x20, verts);
                Store(surface, 0x28, listCount ? lists : nullptr);
                // (the buffers: one pair for each surface, as the game's)
                if (vertCount && triCount && device)
                {
                    const auto vb = MakeBuffer(device, verts, 32u * vertCount, D3D11_BIND_VERTEX_BUFFER);
                    const auto ib = MakeBuffer(device, tris, 6u * triCount, D3D11_BIND_INDEX_BUFFER);
                    if (!vb || !ib)
                    {
                        why = std::format("{}: the buffers of surface {} weren't made", name, s);
                        return nullptr;
                    }
                    Store<void*>(surface, 0x24, vb);
                    Store<void*>(surface, 0x2C, ib);
                }
                Store(himip, 4u * s, info.himip);
                surfaceInfos.push_back(std::move(info));
            }
            if (!reader.ok)
            {
                why = std::format("{} is cut short", name);
                return nullptr;
            }

            // the pack's materials (those not read before), and the images (not read yet: their pixels come later)
            const auto materialCount = reader.Get<std::uint32_t>();
            for (std::uint32_t m = 0; m < materialCount && reader.ok; ++m)
            {
                PackedMaterial material;
                if (!ReadMaterial(reader, material))
                    break;
                materialsOut.push_back(std::move(material));
            }
            const auto imageCount = reader.Get<std::uint32_t>();
            for (std::uint32_t i = 0; i < imageCount && reader.ok; ++i)
                SkipImage(reader);
            if (!reader.ok)
            {
                why = std::format("{}: its materials or images are cut short", name);
                return nullptr;
            }

            // each surface's material: the game's with the same techset (made again by name where the pack had it)
            auto* handles = Allocate(4u * surfaces);
            for (unsigned s = 0; s < surfaces; ++s)
            {
                const std::uint8_t* material = nullptr;
                std::string techset;
                for (const auto& packed : materialsOut)
                    if (packed.name == surfaceInfos[s].material)
                        techset = packed.techset;
                if (const auto found = donors.byTechset.find(techset); found != donors.byTechset.end())
                    material = found->second;
                else
                    material = donors.standIn;
                if (!material)
                {
                    why = std::format("{}: no material for surface {}", name, s);
                    return nullptr;
                }
                LOG_INFO("T6: campaign model {}: surface {} material {} (techset {}) {}", name, s,
                         surfaceInfos[s].material, techset.empty() ? "?" : techset,
                         donors.byTechset.contains(techset) ? "from the game's materials with it" : "stand-in");
                Store(handles, 4u * s, material);
            }

            Store(model, 0x00, KeepString(name));
            Store(model, 0x04, bones);
            Store(model, 0x05, roots);
            Store(model, 0x06, surfaces);
            Store(model, 0x07, ramp);
            Store(model, 0x08, boneNames);
            Store(model, 0x0C, parentList);
            Store(model, 0x10, quats);
            Store(model, 0x14, trans);
            Store(model, 0x18, classification);
            Store(model, 0x1C, baseMat);
            Store(model, 0x20, surfs);
            Store(model, 0x24, handles);
            Store<std::uint32_t>(model, 0xA0, contents);
            Store(model, 0xA4, boneInfo);
            Store(model, 0xA8, radius);
            std::memcpy(model + 0xAC, mins, 12);
            std::memcpy(model + 0xB8, maxs, 12);
            Store(model, 0xC4, numLods);
            Store(model, 0xC6, collLod);
            Store(model, 0xC8, himip);
            Store<std::uint32_t>(model, 0xCC, 0x10000);
            Store<std::uint32_t>(model, 0xD0, flags);
            std::memcpy(model + 0xE8, origin, 12);
            Store(model, 0xF4, originRange);
            return model;
        }
    }  // namespace

    std::string Load(const std::filesystem::path& file, const Donors& donors)
    {
        std::ifstream stream(file, std::ios::binary);
        if (!stream)
            return std::format("{} isn't in the game's folder", file.filename().string());
        std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        if (bytes.size() < 12 || std::memcmp(bytes.data(), "IRISXM01", 8) != 0)
            return std::format("{} isn't a model pack", file.filename().string());
        const auto device = D3D11::GetDevice();
        if (!device)
            return "the game's Direct3D device isn't there yet";
        if (!donors.scriptString || (donors.byTechset.empty() && !donors.standIn))
            return "the game has no materials to borrow yet (load a film first)";

        Reader reader{bytes.data() + 8, bytes.data() + bytes.size()};
        const auto count = reader.Get<std::uint32_t>();
        std::size_t made = 0;
        std::string notes;
        // (a material of the pack is written once, with the first model that has it: the later models look it up)
        std::vector<PackedMaterial> materials;
        for (std::uint32_t m = 0; m < count && reader.ok; ++m)
        {
            std::vector<SurfaceInfo> surfaces;
            std::string why;
            // (the name is read inside: a copy of the reader's place tells it before the model is built)
            Reader peek = reader;
            const auto name = peek.String();
            const auto model = BuildModel(reader, donors, materials, why, surfaces, device);
            if (!model)
            {
                notes += std::format(" {} not built: {};", name, why);
                break;
            }
            {
                std::lock_guard lock(builtMutex);
                if (!byName.contains(name))
                {
                    byName[name] = model;
                    built.push_back({name, model, model[4]});
                    ++made;
                }
            }
            LOG_INFO("T6: campaign model {} built: {} bones, {} surfaces", name, static_cast<int>(model[4]),
                     static_cast<int>(model[6]));
        }
        return std::format("{} of {} campaign models built from {}{}", made, count, file.filename().string(), notes);
    }

    const std::uint8_t* Find(std::string_view name)
    {
        std::lock_guard lock(builtMutex);
        const auto found = byName.find(name);
        return found == byName.end() ? nullptr : found->second;
    }

    std::vector<Model> GetAll()
    {
        std::lock_guard lock(builtMutex);
        return built;
    }
}  // namespace IWXMVM::T6::CampaignModels
