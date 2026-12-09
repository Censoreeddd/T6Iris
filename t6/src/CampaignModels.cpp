#include "StdInclude.hpp"
#include "CampaignModels.hpp"

#include <array>
#include <d3d11.h>
#include <fstream>
#include <functional>
#include <malloc.h>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

#include "D3D11.hpp"
#include "IPakReader.hpp"

namespace IWXMVM::T6::CampaignModels
{
    namespace
    {
        // The game's structures at 32 bits, as OpenAssetTools' T6_Assets.h lays them out (sizes and offsets from a
        // compile at 32 bits); only what's written here is read by the game.
        //   XModel (0xF8): name +0, numBones +4, numRootBones +5, numsurfs +6, lodRampType +7, boneNames +8,
        //   parentList +0xC, quats +0x10, trans +0x14 (three floats a bone, as the game reads them), partClassification +0x18, baseMat +0x1C,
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

        struct PackedTexture
        {
            std::uint32_t nameHash = 0;  // the sampler's name's hash (colorMap, normalMap, ...): the same in the game's
            std::uint8_t semantic = 0;
            std::uint8_t sampler = 0;
            std::string image;
        };
        struct PackedMaterial
        {
            std::string name;
            std::string techset;
            std::uint8_t textureCount = 0;
            std::vector<PackedTexture> textures;
            // the material's own numbers (MaterialConstantDef, 32 bytes: name +0, its hash +0xC, the vector +0x10)
            struct Constant
            {
                std::uint32_t nameHash = 0;
                float value[4]{};
            };
            std::vector<Constant> constants;
        };
        struct PackedImage
        {
            std::string name;
            std::uint32_t hash = 0, dataHash = 0;
            std::uint8_t streaming = 0;
            std::uint32_t format = 0;
            std::uint16_t width = 0, height = 0;
        };

        // (what the pack's material says that this build doesn't use is skipped, as WriteMaterial writes it)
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
                PackedTexture texture;
                texture.nameHash = reader.Get<std::uint32_t>();
                reader.Take(2);  // nameStart, nameEnd
                texture.sampler = reader.Get<std::uint8_t>();
                texture.semantic = reader.Get<std::uint8_t>();
                reader.Take(1);  // isMatureContent
                texture.image = reader.String();
                material.textures.push_back(std::move(texture));
            }
            for (unsigned c = 0; c < constants && reader.ok; ++c)
            {
                const auto* bytes = reader.Take(32);
                if (!bytes)
                    break;
                PackedMaterial::Constant constant;
                std::memcpy(&constant.nameHash, bytes + 12, 4);
                std::memcpy(constant.value, bytes + 16, 16);
                material.constants.push_back(constant);
            }
            return reader.ok;
        }

        bool ReadImage(Reader& reader, PackedImage& image)
        {
            image.name = reader.String();
            image.hash = reader.Get<std::uint32_t>();
            image.dataHash = reader.Get<std::uint32_t>();
            image.streaming = reader.Get<std::uint8_t>();
            image.format = reader.Get<std::uint32_t>();
            image.width = reader.Get<std::uint16_t>();
            image.height = reader.Get<std::uint16_t>();
            if (reader.Get<std::uint8_t>())
            {
                // (pixels the tool had: not used, T6iris reads sp.ipak itself)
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

        // The zombies' eyes (techsets mc_sw4_3d_model_unlit_cheap_zombie_eyes and ..._eyes2, Buried's with a blue picture and
        // an orange one): the unlit surfaces of a head that glow. The game's unlit material whose place they take, and the
        // one number it has: scaleRGB, the brightness of a lit lamp (8 or more) where the zombies' shader draws its picture
        // just as it is (what the game's scripts give it, 1 with the eyes on). Buried's eyes are blue (the first of its
        // two pictures) until a script turns them orange; its second picture has no place in the material
        constexpr const char* UNLIT_REPLACE_TECHSET = "mc_unlit_replace_3j970129";
        constexpr std::uint32_t UNLIT_SCALE_HASH = 0xe27483cfu;
        constexpr float EYE_GLOW_SCALE = 1.0f;
        bool IsGlowingEyes(std::string_view techset)
        {
            return techset.find("unlit") != std::string_view::npos && techset.find("zombie_eyes") != std::string_view::npos;
        }

        // The game's material a surface of this techset borrows: the one with the same techset; where the game has none,
        // the closest kind (the skin with tension is the head's skin, hair is any hair), else the stand-in
        const std::uint8_t* PickDonor(const Donors& donors, const std::string& packTechset, const char** how = nullptr)
        {
            // (a techset the multiplayer zones' models name with a ',' first is the game's copy of its own: the same one)
            const std::string techset = packTechset.starts_with(',') ? packTechset.substr(1) : packTechset;
            const auto set = [&](const char* text) {
                if (how)
                    *how = text;
            };
            if (const auto found = donors.byTechset.find(techset); found != donors.byTechset.end())
            {
                set("the game's with that techset");
                return found->second;
            }
            const auto contains = [&](const char* part) -> const std::uint8_t* {
                for (const auto& [name, material] : donors.byTechset)
                    if (name.find(part) != std::string::npos)
                        return material;
                return nullptr;
            };
            const std::uint8_t* found = nullptr;
            // hair: the game's alpha-tested cloth of a person (a backpack's flap), colour and normal and specular like the
            // hair's, whose strands the colour's alpha cuts out
            if (techset.find("hair") != std::string::npos || techset.find("lit_sm_t0") != std::string::npos)
                if (const auto cloth = donors.byTechset.find("mc_sw4_3d_char_cloth_51771697");
                    cloth != donors.byTechset.end())
                {
                    set("an alpha-tested cloth of the game's");
                    return cloth->second;
                }
            // (or, where no map has one, the corneas': a character's too, which blends by its colour's alpha)
            if (techset.find("hair") != std::string::npos || techset.find("lit_sm_t0") != std::string::npos)
                if (const auto cornea = donors.byTechset.find("mc_sw4_3d_char_eye_cornea_2eww29wu");
                    cornea != donors.byTechset.end())
                {
                    set("the corneas' material, as it blends");
                    return cornea->second;
                }
            // the same techset but for its last part (the campaign's variant of an alpha-tested colour and normal map:
            // the multiplayer game's hedges and cords have it, so the milcas hair is one of those)
            if (const auto cut = techset.rfind('_'); cut != std::string::npos && techset.find("lit_sm") != std::string::npos)
                for (const auto& [name, material] : donors.byTechset)
                    if (name.size() > cut && name.compare(0, cut + 1, techset, 0, cut + 1) == 0)
                    {
                        set("a variant of the game's techset");
                        return material;
                    }
            if (techset.find("tension") != std::string::npos)
            {
                if ((found = contains("skin_hero")) || (found = contains("char_skin")))
                {
                    set("the head's skin");
                    return found;
                }
            }
            if (techset.find("hair") != std::string::npos)
            {
                if ((found = contains("hair")))
                {
                    set("a hair of the game's");
                    return found;
                }
            }
            // a cloth of another techset the game hasn't loaded (a backpack's alpha-tested flap): the plain cloth, whose
            // pieces show instead of nothing
            if (techset.starts_with("mc_sw4_3d_char_cloth"))
                if (const auto cloth = donors.byTechset.find("mc_sw4_3d_char_cloth_4z8fq5wu"); cloth != donors.byTechset.end())
                {
                    set("the game's plain cloth");
                    return cloth->second;
                }
            // the zombies' glowing eyes: an unlit "eyes" techset (the head's own picture drawn at the eye surfaces as it is,
            // lit by nothing). The game has no such shader in a match, but its plain unlit material (the equipment's lights,
            // the riot shield's, a vehicle's screen) is the same in everything but one number: its sort, flags, states and
            // its one colour map are those of the eyes', and it is common_mp's, so always loaded
            if (IsGlowingEyes(techset))
            {
                if (const auto unlit = donors.byTechset.find(UNLIT_REPLACE_TECHSET); unlit != donors.byTechset.end())
                {
                    set("the game's unlit material, as the eyes glow");
                    return unlit->second;
                }
                if ((found = contains("mc_unlit_replace")))
                {
                    set("a variant of the game's unlit material, as the eyes glow");
                    return found;
                }
            }
            set("the stand-in");
            return donors.standIn;
        }

        // what each built model needs to be given its textures later: where its surfaces' materials are, and their names
        struct Record
        {
            std::string name;
            std::uint8_t* handles = nullptr;
            std::vector<std::string> materials;
            // the model itself and its bones' names, to give the bones script strings again when the game's are new
            std::uint8_t* model = nullptr;
            std::vector<std::string> bones;
        };
        std::vector<Record> records;
        std::vector<std::string> lastBoneNames;
        // (the game's material a refresh compares: whether the materials the models were made of are still the game's)
        const std::uint8_t* lastCloth = nullptr;
        std::map<std::string, PackedMaterial> packMaterials;
        std::map<std::string, PackedImage> packImages;
        // the textures made (by the image's name), and the materials made of the game's with them (by name)
        std::map<std::string, ID3D11ShaderResourceView*> textures;
        // (the flat normal of a head's crown, which the pack writes as the head's material with "__crown" after its
        // name: made once from the game's device)
        ID3D11ShaderResourceView* crownNormal = nullptr;
        std::map<std::string, std::uint8_t*> givenMaterials;
        // The game's material each made one was cloned from (by the made one's name), and what the draw-time check of
        // the surfaces' pictures (D3D11::SetSurfaceViews) knows: what each surface it was given is (by its tag), the
        // game's images (to name the views the game binds), and what it was last given (given again where it changed)
        std::map<std::string, const std::uint8_t*> donorOf;
        struct SurfaceLabel
        {
            std::string model;
            unsigned surface = 0;
            std::string material;
            std::string donor;
            std::string own;  // the surface's pictures: "f039ec2d=name ..."
        };
        std::vector<SurfaceLabel> surfaceLabels;
        std::vector<std::pair<std::string, const std::uint8_t*>> gameImages;
        std::vector<D3D11::SurfaceViews> surfaceViewsGiven;
        std::vector<std::pair<void*, std::uint32_t>> kindsGiven;
        int surfaceLinesLogged = 0;
        int surfaceHarvests = 0;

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

        // The hair's tries, from a small text file next to the game's executable ("T6iris-hair.txt"), so they can be
        // changed without a build: "show 1" (the hair and beard cards drawn at all: read as the models are built),
        // "donor mc/mtl_name" (the game's material the hair is made of: auto for the game's pick), "beard" (the same for the
        // beard) and "inplace 1" (not a copy
        // of the donor but the donor itself, its images changed: for a donor whose copies show its own images)
        struct HairSettings
        {
            bool show = true;
            std::string donor = "mc/mtl_hologram_keypad";
            std::string beard = "mc/mtl_fxanim_gp_seagull";
            bool inplace = true;
        };
        std::filesystem::path settingsFolder;
        HairSettings ReadHairSettings()
        {
            HairSettings settings;
            if (settingsFolder.empty())
                return settings;
            const auto file = settingsFolder / "T6iris-hair.txt";
            std::error_code error;
            if (!std::filesystem::exists(file, error))
            {
                std::ofstream out(file);
                out << "show 1\ndonor mc/mtl_hologram_keypad\nbeard mc/mtl_fxanim_gp_seagull\ninplace 1\n";
                return settings;
            }
            std::ifstream in(file);
            std::string key, value;
            while (in >> key >> value)
            {
                if (key == "show")
                    settings.show = value != "0";
                else if (key == "donor")
                    settings.donor = value;
                else if (key == "beard")
                    settings.beard = value;
                else if (key == "inplace")
                    settings.inplace = value != "0";
            }
            return settings;
        }
        // the images a donor's slots had before an "inplace" try changed them: the image and its view
        std::map<std::uint8_t*, void*> changedImages;
        // A material made in place (hair) is the donor itself, which every hair of the same donor shares: whichever
        // hair's pictures came last are what it shows. So each such material keeps which of the donor's slots (by the
        // sampler's name hash) it put its pictures in, with the pictures' names, and where each picture of the pack keeps
        // its view (a place the draw-time check reads, as it reads a picture's first field): the surfaces of the
        // material are given those as their own, and the check puts them back where another hair's are bound.
        std::map<std::string, std::vector<std::pair<std::uint32_t, std::string>>> inPlaceSlots;
        std::map<std::string, void*> viewPlaces;

        // (the face bones of the model BuildModel made last, which Load keeps with it)
        FaceRig lastRig;
        std::map<const void*, FaceRig> faceRigs;

        // One model of the pack, built; null (with the reason) when it can't be
        std::uint8_t* BuildModel(Reader& reader, const Donors& donors, std::vector<PackedMaterial>& materialsOut,
                                 std::vector<PackedImage>& imagesOut, std::string& why,
                                 std::vector<SurfaceInfo>& surfaceInfos, ID3D11Device* device)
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
            lastRig = {};
            lastBoneNames.clear();
            for (unsigned b = 0; b < bones; ++b)
            {
                const auto text = reader.String();
                lastBoneNames.push_back(text);
                Store<std::uint16_t>(boneNames, 2u * b, donors.scriptString(text.c_str()));
                const int at = static_cast<int>(b);
                // (the face's bones, as t6xmodelpack's IsFaceBone has them)
                for (const std::string_view prefix : {"j_bridge", "j_brow", "j_cheek", "j_chin", "j_forehead", "j_jaw",
                                                      "j_levator", "j_lip", "j_mouth", "j_nose", "j_tarsal", "j_tongue",
                                                      "j_eyeball", "j_eye_lid"})
                    if (text.starts_with(prefix))
                    {
                        lastRig.bones.push_back(
                            {at, static_cast<std::uint16_t>(donors.scriptString(text.c_str()) & 0xFFFF), text});
                        break;
                    }
                if (text == "j_head")
                    lastRig.head = at;
                else if (text == "j_eyeball_le")
                    lastRig.eye[0] = at;
                else if (text == "j_eyeball_ri")
                    lastRig.eye[1] = at;
                else if (text == "j_eye_lid_top_le")
                    lastRig.lidTop[0] = at;
                else if (text == "j_eye_lid_top_ri")
                    lastRig.lidTop[1] = at;
                else if (text == "j_eye_lid_bot_le")
                    lastRig.lidBottom[0] = at;
                else if (text == "j_eye_lid_bot_ri")
                    lastRig.lidBottom[1] = at;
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
                    std::memcpy(trans + 12u * b, t, 12);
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
                // (the tension data is left out: the game's skin shaders here are the plain ones, and a surface with it
                // may be drawn a way the multiplayer game has none of)
                (void)tension;
                Store<std::uint8_t*>(surface, 0x1C, nullptr);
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
            {
                PackedImage image;
                if (!ReadImage(reader, image))
                    break;
                imagesOut.push_back(std::move(image));
            }
            if (!reader.ok)
            {
                why = std::format("{}: its materials or images are cut short", name);
                return nullptr;
            }

            // each surface's material: the game's with the same techset (made again by name where the pack had it)
            auto* handles = Allocate(4u * surfaces);
            std::vector<bool> withStandIn(surfaces, false);
            for (unsigned s = 0; s < surfaces; ++s)
            {
                const std::uint8_t* material = nullptr;
                std::string techset;
                for (const auto& packed : materialsOut)
                    if (packed.name == surfaceInfos[s].material)
                        techset = packed.techset;
                const char* how = "";
                material = PickDonor(donors, techset, &how);
                // (a material the multiplayer zones name with a ',' first, with no techset of its own in the pack: the game's
                // copy of one it has in common_mp, under the name without it. The eyes' irises, the wrist's datapad and the
                // mouth's inside were left out of the model as stand-ins, though the game has each: they are that material.
                // The cornea stays out, as below)
                if (surfaceInfos[s].material.starts_with(',') && techset.empty() &&
                    surfaceInfos[s].material.find("cornea") == std::string::npos)
                    if (const auto own = donors.byName.find(surfaceInfos[s].material.substr(1)); own != donors.byName.end())
                    {
                        material = own->second;
                        how = "the game's own";
                    }
                // (the cornea, the eye's shiny shell, is left out like the hair for now: drawn over the iris it hid it)
                // (the hair cards are left out: the head's own picture has the short hair, and the game has no material that
                // draws the cards well: the corneas' blended them as white blobs, the skinned ones' bones aren't posed)
                const bool hairCard = techset.find("hair") != std::string::npos ||
                                      techset.find("lit_sm_t0") != std::string::npos;
                withStandIn[s] = techset.find("eye_cornea") != std::string::npos ||
                                 (hairCard ? !ReadHairSettings().show : std::string_view(how) == "the stand-in");
                if (!material)
                {
                    why = std::format("{}: no material for surface {}", name, s);
                    return nullptr;
                }
                LOG_INFO("T6: campaign model {}: surface {} material {} (techset {}) {}", name, s,
                         surfaceInfos[s].material, techset.empty() ? "?" : techset,
                         how);
                Store(handles, 4u * s, material);
            }

            // A surface with only a stand-in's material (the hair: the game has no shader for it) would be drawn as
            // whatever the stand-in is, over the face: those of the first level of detail are moved to its end and left
            // out of it (its count), until they have a material
            {
                const unsigned lodCount = *reinterpret_cast<const std::uint16_t*>(model + 0x28 + 4);
                const unsigned first = *reinterpret_cast<const std::uint16_t*>(model + 0x28 + 6);
                if (lodCount && first + lodCount <= surfaces)
                {
                    std::vector<unsigned> order, hidden;
                    for (unsigned i = first; i < first + lodCount; ++i)
                        (withStandIn[i] ? hidden : order).push_back(i);
                    if (!hidden.empty() && !order.empty())
                    {
                        order.insert(order.end(), hidden.begin(), hidden.end());
                        std::vector<std::uint8_t> oldSurfs(surfs, surfs + XSURFACE_SIZE * surfaces);
                        std::vector<std::uint8_t> oldHandles(handles, handles + 4u * surfaces);
                        std::vector<std::uint8_t> oldHimip(himip, himip + 4u * surfaces);
                        const auto oldInfos = surfaceInfos;
                        for (std::size_t j = 0; j < order.size(); ++j)
                        {
                            const auto to = first + j, from = order[j];
                            std::memcpy(surfs + XSURFACE_SIZE * to, oldSurfs.data() + XSURFACE_SIZE * from,
                                        XSURFACE_SIZE);
                            std::memcpy(handles + 4 * to, oldHandles.data() + 4 * from, 4);
                            std::memcpy(himip + 4 * to, oldHimip.data() + 4 * from, 4);
                            surfaceInfos[to] = oldInfos[from];
                        }
                        Store<std::uint16_t>(model, 0x28 + 4, static_cast<std::uint16_t>(order.size() - hidden.size()));
                        LOG_INFO("T6: campaign model {}: {} surfaces (the hair, the corneas) left out of its "
                                 "first level of detail",
                                 name, hidden.size());
                    }
                }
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

    std::string Load(const std::filesystem::path& file, const Donors& donors, const std::filesystem::path& settings)
    {
        settingsFolder = settings;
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
        std::vector<PackedImage> images;
        for (std::uint32_t m = 0; m < count && reader.ok; ++m)
        {
            std::vector<SurfaceInfo> surfaces;
            std::string why;
            // (the name is read inside: a copy of the reader's place tells it before the model is built)
            Reader peek = reader;
            const auto name = peek.String();
            const auto model = BuildModel(reader, donors, materials, images, why, surfaces, device);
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
                    faceRigs[model] = lastRig;
                    built.push_back({name, model, model[4]});
                    Record record{name, *reinterpret_cast<std::uint8_t**>(model + 0x24), {}, const_cast<std::uint8_t*>(model),
                                  lastBoneNames};
                    for (const auto& surface : surfaces)
                        record.materials.push_back(surface.material);
                    records.push_back(std::move(record));
                    for (const auto& material : materials)
                        packMaterials.try_emplace(material.name, material);
                    for (const auto& image : images)
                        packImages.try_emplace(image.name, image);
                    ++made;
                }
            }
            LOG_INFO("T6: campaign model {} built: {} bones, {} surfaces", name, static_cast<int>(model[4]),
                     static_cast<int>(model[6]));
        }
        return std::format("{} of {} campaign models built from {}{}", made, count, file.filename().string(), notes);
    }

    namespace
    {
        // A 1x1 texture of one colour
        ID3D11ShaderResourceView* MakeSolid(ID3D11Device* device, std::uint8_t r, std::uint8_t g, std::uint8_t b)
        {
            const std::uint8_t pixel[4] = {r, g, b, 255};
            D3D11_SUBRESOURCE_DATA data{};
            data.pSysMem = pixel;
            data.SysMemPitch = 4;
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = 1;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ID3D11Texture2D* texture = nullptr;
            if (FAILED(device->CreateTexture2D(&desc, &data, &texture)) || !texture)
                return nullptr;
            ID3D11ShaderResourceView* view = nullptr;
            device->CreateShaderResourceView(texture, nullptr, &view);
            texture->Release();
            return view;
        }

        // DXGI's sRGB formats (the colour pictures the game samples with the hardware turning them to linear light), and
        // the sRGB twin of a format that has one
        bool IsSrgbFormat(std::uint32_t format)
        {
            return format == 29 || format == 72 || format == 75 || format == 78 || format == 91 || format == 93 ||
                   format == 99;
        }
        std::uint32_t SrgbTwin(std::uint32_t format)
        {
            switch (format)
            {
                case 28: return 29;
                case 71: return 72;
                case 74: return 75;
                case 77: return 78;
                case 87: return 91;
                case 98: return 99;
                default: return format;
            }
        }

        // Whether an address is code inside a loaded module (a COM object's methods are)
        bool IsModuleCode(const void* address)
        {
            MEMORY_BASIC_INFORMATION info{};
            if (!address || !VirtualQuery(address, &info, sizeof(info)) || info.State != MEM_COMMIT ||
                info.Type != MEM_IMAGE)
                return false;
            const auto protect = info.Protect & 0xFF;
            return protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ || protect == PAGE_EXECUTE_READWRITE ||
                   protect == PAGE_EXECUTE_WRITECOPY;
        }

        // The format of the view a game image (GfxImage: the view at +0) is sampled through; 0 where there is none, or
        // where what is there isn't a COM object (its table of methods in a module's data, GetDesc in its code)
        std::uint32_t ViewFormatOf(const std::uint8_t* image)
        {
            if (!image || IsBadReadPtr(image, 4))
                return 0;
            auto* view = *reinterpret_cast<ID3D11ShaderResourceView* const*>(image);
            if (!view || IsBadReadPtr(view, 4))
                return 0;
            const auto* table = *reinterpret_cast<void* const* const*>(view);
            if (!table || IsBadReadPtr(table, 4 * 9))
                return 0;
            MEMORY_BASIC_INFORMATION info{};
            if (!VirtualQuery(table, &info, sizeof(info)) || info.State != MEM_COMMIT || info.Type != MEM_IMAGE ||
                !IsModuleCode(table[8]))
                return 0;
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            view->GetDesc(&desc);
            return static_cast<std::uint32_t>(desc.Format);
        }

        // The name of a game image (GfxImage: name +0x48), "?" where it can't be read
        std::string ImageNameOf(const std::uint8_t* image)
        {
            if (!image || IsBadReadPtr(image, 0x50))
                return "?";
            const auto* name = *reinterpret_cast<const char* const*>(image + 0x48);
            return name && !IsBadReadPtr(name, 64) ? std::string(name, strnlen(name, 64)) : "?";
        }

        // The name of a game material's techset (the material's +92, whose name is first), "" where it can't be read
        std::string TechsetNameOf(const std::uint8_t* material)
        {
            if (!material || IsBadReadPtr(material, 0x70))
                return "";
            const auto* techset = *reinterpret_cast<const std::uint8_t* const*>(material + 92);
            if (!techset || IsBadReadPtr(techset, 4))
                return "";
            const auto* name = *reinterpret_cast<const char* const*>(techset);
            return name && !IsBadReadPtr(name, 64) ? std::string(name, strnlen(name, 64)) : "";
        }

        // The iwi format byte (DXT1 11, DXT3 12, DXT5 13, DXN 14) as the DXGI format the pack records, 0 where it isn't one
        std::uint32_t DxgiOfIwiFormat(std::uint8_t format)
        {
            switch (format)
            {
                case 11: return 71;
                case 12: return 74;
                case 13: return 77;
                case 14: return 83;
                default: return 0;
            }
        }

        // What an .iwi says of itself against what the pack recorded of the image: its width, height and block format
        // are the file's own where they differ (the data is laid out by those). The note is for the log.
        std::string CheckHeader(PackedImage& image, const std::vector<std::uint8_t>& file)
        {
            std::string note;
            if (file.size() < 16 || std::memcmp(file.data(), "IWi\x1b", 4) != 0)
                return note;
            std::uint16_t width = 0, height = 0;
            std::memcpy(&width, file.data() + 6, 2);
            std::memcpy(&height, file.data() + 8, 2);
            if (width && height && (width != image.width || height != image.height))
            {
                note += std::format(" HEADER {}x{} NOT THE PACK'S {}x{}", width, height, image.width, image.height);
                image.width = width;
                image.height = height;
            }
            if (const auto format = DxgiOfIwiFormat(file[4]); format && format != image.format)
            {
                note += std::format(" HEADER FORMAT {} NOT THE PACK'S {}", format, image.format);
                image.format = format;
            }
            return note;
        }

        // An image's .iwi (version 27: "IWi" 27, then a header 64 bytes in all, then its mips from the smallest up) as a
        // Direct3D texture; null with the reason. The formats are DXGI's, as the game's own images have: block
        // compressed (71 BC1, 74 BC2, 77 BC3, 83 BC5) and the plain ones the characters' images use. srgb: the sRGB
        // twin of the format, for a picture the game samples as such.
        ID3D11ShaderResourceView* MakeTexture(ID3D11Device* device, const PackedImage& image,
                                              const std::vector<std::uint8_t>& file, std::string& why, bool srgb)
        {
            constexpr std::size_t HEADER = 4 + 1 + 1 + 6 + 4 + 16 + 32;
            if (file.size() < HEADER || std::memcmp(file.data(), "IWi\x1b", 4) != 0)
            {
                why = "not an .iwi of version 27";
                return nullptr;
            }
            std::size_t blockBytes = 0, pixelBytes = 0;
            switch (image.format)
            {
                case 71: blockBytes = 8; break;
                case 74:
                case 77:
                case 83: blockBytes = 16; break;
                case 28: pixelBytes = 4; break;
                case 61:
                case 65: pixelBytes = 1; break;
                default:
                    why = std::format("format {} isn't one it makes", image.format);
                    return nullptr;
            }
            const bool mips = !(file[5] & 2);
            unsigned count = 1;
            if (mips)
                for (unsigned size = std::max<unsigned>(image.width, image.height); size > 1; size >>= 1)
                    ++count;
            const auto pitchOf = [&](unsigned width) {
                return blockBytes ? std::max<std::size_t>(1, (width + 3) / 4) * blockBytes : width * pixelBytes;
            };
            const auto sizeOf = [&](unsigned mip) {
                const unsigned w = std::max(1u, static_cast<unsigned>(image.width) >> mip);
                const unsigned h = std::max(1u, static_cast<unsigned>(image.height) >> mip);
                return pitchOf(w) * (blockBytes ? std::max<std::size_t>(1, (h + 3) / 4) : h);
            };
            std::size_t total = 0;
            for (unsigned m = 0; m < count; ++m)
                total += sizeOf(m);
            if (file.size() < HEADER + total)
            {
                why = std::format("the file is {} bytes, {} expected", file.size(), HEADER + total);
                return nullptr;
            }
            std::vector<D3D11_SUBRESOURCE_DATA> data(count);
            std::size_t cursor = HEADER;
            for (int m = static_cast<int>(count) - 1; m >= 0; --m)
            {
                data[m].pSysMem = file.data() + cursor;
                data[m].SysMemPitch = static_cast<UINT>(pitchOf(std::max(1u, static_cast<unsigned>(image.width) >> m)));
                cursor += sizeOf(m);
            }
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = image.width;
            desc.Height = image.height;
            desc.MipLevels = count;
            desc.ArraySize = 1;
            desc.Format = static_cast<DXGI_FORMAT>(srgb ? SrgbTwin(image.format) : image.format);
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ID3D11Texture2D* texture = nullptr;
            if (FAILED(device->CreateTexture2D(&desc, data.data(), &texture)) || !texture)
            {
                why = "Direct3D wouldn't make the texture";
                return nullptr;
            }
            ID3D11ShaderResourceView* view = nullptr;
            const auto result = device->CreateShaderResourceView(texture, nullptr, &view);
            texture->Release();
            if (FAILED(result) || !view)
            {
                why = "Direct3D wouldn't make its view";
                return nullptr;
            }
            return view;
        }

        // Material (0x70): info.name +0, textureCount +0x54, techniqueSet +0x5C, textureTable +0x60 (MaterialTextureDef,
        // 16 bytes: nameHash +0, the image +0xC); GfxImage (0x50): the view +0, width +0x14, height +0x16,
        // levelCount +0x1A, streaming +0x1B, pixels +0x20, streamedPartCount +0x3C, name +0x48, hash +0x4C.
        // A copy of a game material of the same techset with the pack's textures where it has the same sampler.
        std::uint8_t* CloneMaterial(const PackedMaterial& packed, const std::uint8_t* donor, const Donors& donors)
        {
            auto* clone = Allocate(0x70);
            std::memcpy(clone, donor, 0x70);
            Store(clone, 0, KeepString(packed.name));
            // the numbers (constantCount +0x55, the table +0x64): the campaign material's own, where the donor has the same
            const auto constantCount = donor[0x55];
            if (const auto* constantTable = *reinterpret_cast<const std::uint8_t* const*>(donor + 0x64);
                constantTable && constantCount)
            {
                auto* constantCopy = Allocate(32u * constantCount);
                std::memcpy(constantCopy, constantTable, 32u * constantCount);
                for (const auto& constant : packed.constants)
                    for (unsigned c = 0; c < constantCount; ++c)
                    {
                        std::uint32_t hash;
                        std::memcpy(&hash, constantCopy + 32u * c + 12, 4);
                        if (hash == constant.nameHash)
                            std::memcpy(constantCopy + 32u * c + 16, constant.value, 16);
                    }
                // (a zombie's eyes are drawn with the game's unlit material, as its picture is: not a lamp's 8 times that)
                if (IsGlowingEyes(packed.techset))
                    for (unsigned c = 0; c < constantCount; ++c)
                    {
                        std::uint32_t hash;
                        std::memcpy(&hash, constantCopy + 32u * c + 12, 4);
                        if (hash == UNLIT_SCALE_HASH)
                        {
                            const float scale[4] = {EYE_GLOW_SCALE, 0.0f, 0.0f, 1.0f};
                            std::memcpy(constantCopy + 32u * c + 16, scale, 16);
                        }
                    }
                Store(clone, 0x64, constantCopy);
            }
            const auto count = donor[0x54];
            const auto* table = *reinterpret_cast<const std::uint8_t* const*>(donor + 0x60);
            if (!table || count == 0)
                return clone;
            auto* copy = Allocate(16u * count);
            std::memcpy(copy, table, 16u * count);
            for (const auto& texture : packed.textures)
            {
                const auto view = textures.find(texture.image);
                const auto packedImage = packImages.find(texture.image);
                if (packed.name.find("hair") != std::string::npos)
                {
                    std::string slots;
                    for (unsigned slot = 0; slot < count; ++slot)
                    {
                        std::uint32_t hash;
                        std::memcpy(&hash, copy + 16u * slot, 4);
                        slots += std::format(" {:08x}", hash);
                    }
                    LOG_INFO("T6: campaign {}: texture {:08x} of image {} (made {}, in the pack {}); the donor's slots:{}",
                             packed.name, texture.nameHash, texture.image,
                             view != textures.end() && view->second ? "yes" : "no",
                             packedImage != packImages.end() ? "yes" : "no", slots);
                }
                const bool made = view != textures.end() && view->second && packedImage != packImages.end();
                // (a picture the pack only names, with a ',' first, is common_mp's own and the game has it loaded: its
                // copy of that one goes into the slot, the rim masks, eye maps and fabric the pack has no pixels of)
                const std::uint8_t* ownImage = nullptr;
                if (!made && texture.image.size() > 1 && texture.image.front() == ',')
                    if (const auto own = donors.imageByName.find(std::string_view(texture.image).substr(1));
                        own != donors.imageByName.end())
                        ownImage = own->second;
                if (!made && !ownImage)
                {
                    if (texture.image.starts_with(','))
                        LOG_INFO("T6: campaign {}: the game has no image {} for texture {:08x}: the donor's stays",
                                 packed.name, texture.image.substr(1), texture.nameHash);
                    continue;
                }
                // (a world material's colour and normal maps (a0ab1041, 59d30d0f) are a character material's
                // f039ec2d and 942cbff0: the hair has the first)
                std::uint32_t want = texture.nameHash;
                {
                    const auto has = [&](std::uint32_t wanted) {
                        for (unsigned slot = 0; slot < count; ++slot)
                        {
                            std::uint32_t hash;
                            std::memcpy(&hash, copy + 16u * slot, 4);
                            if (hash == wanted)
                                return true;
                        }
                        return false;
                    };
                    // (the corneas' material has colour and normal maps of other names: 003d4f14 and 0b39189a)
                    if (!has(want) && want == 0xa0ab1041u)
                        want = has(0xf039ec2du) ? 0xf039ec2du : 0x003d4f14u;
                    else if (!has(want) && want == 0x59d30d0fu)
                        want = has(0x942cbff0u) ? 0x942cbff0u : 0x0b39189au;
                }
                bool placed = false;
                for (unsigned slot = 0; slot < count; ++slot)
                {
                    std::uint32_t hash;
                    std::memcpy(&hash, copy + 16u * slot, 4);
                    if (hash != want)
                        continue;
                    placed = true;
                    // (the sampler's wrapping and filtering as the pack's own material had them)
                    if (texture.sampler)
                        copy[16u * slot + 6] = texture.sampler;
                    if (ownImage)
                    {
                        Store(copy, 16u * slot + 12, const_cast<std::uint8_t*>(ownImage));
                        break;
                    }
                    const auto* donorImage = *reinterpret_cast<const std::uint8_t* const*>(copy + 16u * slot + 12);
                    auto* image = Allocate(0x50);
                    if (donorImage)
                        std::memcpy(image, donorImage, 0x50);
                    Store<void*>(image, 0, view->second);
                    Store(image, 0x14, packedImage->second.width);
                    Store(image, 0x16, packedImage->second.height);
                    Store<std::uint8_t>(image, 0x1A, 0);  // levelCount: the pack's pyramid's
                    Store<std::uint8_t>(image, 0x1B, 0);  // not streamed: it's all there
                    Store<void*>(image, 0x20, nullptr);
                    Store<std::uint8_t>(image, 0x3C, 0);
                    Store(image, 0x48, KeepString(packedImage->second.name));
                    Store(image, 0x4C, packedImage->second.hash);
                    Store(copy, 16u * slot + 12, image);
                    break;
                }
                // (what a material of the pack gave its donor, for a look when a surface's picture is wrong)
                if (ownImage)
                    LOG_INFO("T6: campaign {}: texture {:08x} is the game's own {} ({})", packed.name, texture.nameHash,
                             texture.image.substr(1), placed ? "in the donor's slot of that name" : "no slot in the donor's table");
                else if (packed.name.find("shoes") != std::string::npos || packed.name.find("_snw") != std::string::npos ||
                         packed.name.find("head") != std::string::npos || !placed)
                    LOG_INFO("T6: campaign {}: texture {:08x} ({}, {}x{}) {}", packed.name, texture.nameHash, texture.image,
                             packedImage->second.width, packedImage->second.height,
                             placed ? "is in the donor's slot of that name" : "has no slot in the donor's table");
            }
            // a head's crown: the head's own material with a flat normal (the bald skull is smooth: its normal map's
            // margin made lobes and black wedges of it)
            if (packed.name.ends_with("__crown") && crownNormal)
            {
                const auto put = [&](std::uint32_t wanted, ID3D11ShaderResourceView* view, const char* name) {
                    for (unsigned slot = 0; slot < count; ++slot)
                    {
                        std::uint32_t hash;
                        std::memcpy(&hash, copy + 16u * slot, 4);
                        if (hash != wanted)
                            continue;
                        const auto* donorImage = *reinterpret_cast<const std::uint8_t* const*>(copy + 16u * slot + 12);
                        auto* image = Allocate(0x50);
                        if (donorImage)
                            std::memcpy(image, donorImage, 0x50);
                        Store<void*>(image, 0, view);
                        Store<std::uint16_t>(image, 0x14, 1);
                        Store<std::uint16_t>(image, 0x16, 1);
                        Store<std::uint8_t>(image, 0x1A, 0);
                        Store<std::uint8_t>(image, 0x1B, 0);
                        Store<void*>(image, 0x20, nullptr);
                        Store<std::uint8_t>(image, 0x3C, 0);
                        Store(image, 0x48, KeepString(name));
                        Store<std::uint32_t>(image, 0x4C, 0);
                        Store(copy, 16u * slot + 12, image);
                    }
                };
                put(0x942cbff0u, crownNormal, "t6iris_crown_n");
            }
            Store(clone, 0x60, copy);
            return clone;
        }

        // The iris's three numbers (Reflection_A 0ca1d014, Diffuse_Norm 3c5b3bf9, Specular_Amo 4de76f9c) from a small text
        // file next to the game ("refl 0.3", "diff 0.65", "spec 0.15" one to a line), put into the material's table as it
        // is now, so they can be tried without a build: the eyes come out blown out pale. The file is made with a first
        // guess when it isn't there.
        void TuneEye(std::uint8_t* material, const std::filesystem::path& file)
        {
            const auto count = material[0x55];
            auto* table = *reinterpret_cast<std::uint8_t**>(material + 0x64);
            if (!table || !count)
                return;
            std::error_code error;
            if (!std::filesystem::exists(file, error))
            {
                std::ofstream out(file);
                out << "refl 0.3\ndiff 0.65\nspec 0.15\n";
            }
            std::string dump;
            for (unsigned c = 0; c < count; ++c)
            {
                std::uint32_t hash;
                std::memcpy(&hash, table + 32u * c + 12, 4);
                float v[4];
                std::memcpy(v, table + 32u * c + 16, 16);
                dump += std::format(" [{} {:08x} {} {} {} {}]", std::string(reinterpret_cast<const char*>(table + 32u * c), strnlen(reinterpret_cast<const char*>(table + 32u * c), 12)), hash, v[0], v[1], v[2], v[3]);
            }
            LOG_INFO("T6: campaign eye material has {} numbers:{}", count, dump);
            std::ifstream in(file);
            std::string key;
            float value = 0;
            std::string applied;
            while (in >> key >> value)
            {
                const char* name = key == "refl" ? "Reflection_A" : key == "diff" ? "Diffuse_Norm"
                                 : key == "spec" ? "Specular_Amo" : nullptr;
                if (!name)
                    continue;
                for (unsigned c = 0; c < count; ++c)
                    if (std::memcmp(table + 32u * c, name, 12) == 0)
                    {
                        std::memcpy(table + 32u * c + 16, &value, 4);
                        applied += std::format(" {} {}", key, value);
                    }
            }
            LOG_INFO("T6: campaign eye numbers from {}:{}", file.string(), applied);
        }

        // The donor itself with the pack's images in its slots (its own images' views swapped: put back first when this
        // is made again): where a copy of a world material is drawn with the donor's images, the donor is what the
        // renderer finds. What else draws it shows the hair's images meanwhile.
        std::uint8_t* ChangeInPlace(const PackedMaterial& packed, std::uint8_t* donor)
        {
            const auto count = donor[0x54];
            const auto* table = *reinterpret_cast<const std::uint8_t* const*>(donor + 0x60);
            if (!table || !count)
                return donor;
            auto& slotsUsed = inPlaceSlots[packed.name];
            slotsUsed.clear();
            for (const auto& texture : packed.textures)
            {
                const auto view = textures.find(texture.image);
                if (view == textures.end() || !view->second)
                    continue;
                const auto has = [&](std::uint32_t wanted) {
                    for (unsigned slot = 0; slot < count; ++slot)
                    {
                        std::uint32_t hash;
                        std::memcpy(&hash, table + 16u * slot, 4);
                        if (hash == wanted)
                            return true;
                    }
                    return false;
                };
                std::uint32_t want = texture.nameHash;
                if (!has(want) && want == 0xa0ab1041u)
                    want = has(0xf039ec2du) ? 0xf039ec2du : 0x003d4f14u;
                else if (!has(want) && want == 0x59d30d0fu)
                    want = has(0x942cbff0u) ? 0x942cbff0u : 0x0b39189au;
                for (unsigned slot = 0; slot < count; ++slot)
                {
                    std::uint32_t hash;
                    std::memcpy(&hash, table + 16u * slot, 4);
                    if (hash != want)
                        continue;
                    auto* image = *reinterpret_cast<std::uint8_t* const*>(table + 16u * slot + 12);
                    if (!image)
                        break;
                    changedImages.try_emplace(image, *reinterpret_cast<void**>(image));
                    Store<void*>(image, 0, view->second);
                    slotsUsed.emplace_back(hash, texture.image);
                    viewPlaces[texture.image] = view->second;
                    LOG_INFO("T6: campaign hair: the donor's slot {:08x} now has {}", hash, texture.image);
                    break;
                }
            }
            return donor;
        }
    }  // namespace

    namespace
    {
        const std::uint8_t* ClothKey(const Donors& donors)
        {
            if (const auto found = donors.byTechset.find("mc_sw4_3d_char_cloth_4z8fq5wu"); found != donors.byTechset.end())
                return found->second;
            return donors.standIn;
        }

        // The pictures a material reads: the sampler's name hash and the view of its image (the image's first field)
        void MaterialViews(const std::uint8_t* material, std::vector<std::pair<std::uint32_t, void*>>& out)
        {
            if (!material || IsBadReadPtr(material, 0x70))
                return;
            const auto count = material[0x54];
            const auto* table = *reinterpret_cast<const std::uint8_t* const*>(material + 0x60);
            if (!table || !count || IsBadReadPtr(table, 16u * count))
                return;
            for (unsigned slot = 0; slot < count; ++slot)
            {
                std::uint32_t hash = 0;
                std::memcpy(&hash, table + 16u * slot, 4);
                const auto* image = *reinterpret_cast<const std::uint8_t* const*>(table + 16u * slot + 12);
                if (!image || IsBadReadPtr(image, 0x50))
                    continue;
                void* view = *reinterpret_cast<void* const*>(image);
                if (view)
                    out.emplace_back(hash, view);
            }
        }

        // Where each of a material's pictures keeps its view (the image's first field), by the sampler's name hash
        void MaterialPlaces(const std::uint8_t* material, std::vector<std::pair<std::uint32_t, void* const*>>& out)
        {
            if (!material || IsBadReadPtr(material, 0x70))
                return;
            const auto count = material[0x54];
            const auto* table = *reinterpret_cast<const std::uint8_t* const*>(material + 0x60);
            if (!table || !count || IsBadReadPtr(table, 16u * count))
                return;
            for (unsigned slot = 0; slot < count; ++slot)
            {
                std::uint32_t hash = 0;
                std::memcpy(&hash, table + 16u * slot, 4);
                const auto* image = *reinterpret_cast<const std::uint8_t* const*>(table + 16u * slot + 12);
                if (image && !IsBadReadPtr(image, 0x50))
                    out.emplace_back(hash, reinterpret_cast<void* const*>(image));
            }
        }

        // Gives the draw-time check of the surfaces' pictures the built models' surfaces: each one's index buffer (one
        // for each, as the game's) and the pictures of its own material, and what every picture of those materials
        // and of the game's they were made from is (a picture of the same kind another material's is, bound for a
        // surface of ours, is put back for the surface's own: see D3D11::SetSurfaceViews). Given again only where
        // something changed (a picture the game made again, a new film). Under builtMutex.
        void RegisterSurfaceViews()
        {
            std::vector<D3D11::SurfaceViews> surfaces;
            std::vector<std::pair<void*, std::uint32_t>> kinds;
            std::vector<SurfaceLabel> labels;
            std::set<const std::uint8_t*> known;
            const auto family = [&](const std::uint8_t* material) {
                if (!material || !known.insert(material).second)
                    return;
                std::vector<std::pair<std::uint32_t, void*>> views;
                MaterialViews(material, views);
                for (const auto& [hash, view] : views)
                    kinds.emplace_back(view, hash);
            };
            for (const auto& record : records)
            {
                const auto* surfs = *reinterpret_cast<const std::uint8_t* const*>(record.model + 0x20);
                for (std::size_t s = 0; surfs && s < record.materials.size(); ++s)
                {
                    const auto given = givenMaterials.find(record.materials[s]);
                    if (given == givenMaterials.end() || !given->second)
                        continue;
                    const auto* surface = surfs + 0x50 * s;
                    void* indexBuffer = *reinterpret_cast<void* const*>(surface + 0x2C);
                    std::uint16_t triangles = 0;
                    std::memcpy(&triangles, surface + 6, 2);
                    if (!indexBuffer || !triangles)
                        continue;
                    D3D11::SurfaceViews entry;
                    entry.indexBuffer = indexBuffer;
                    entry.indexCount = 3u * triangles;
                    entry.tag = static_cast<std::uint32_t>(labels.size());
                    MaterialPlaces(given->second, entry.own);
                    // (a material made in place is the donor with the pictures of the hair that came last: this
                    // surface's own are those its material put in the donor's slots)
                    if (const auto slots = inPlaceSlots.find(record.materials[s]); slots != inPlaceSlots.end())
                        for (const auto& [hash, imageName] : slots->second)
                        {
                            const auto place = viewPlaces.find(imageName);
                            if (place == viewPlaces.end())
                                continue;
                            const auto same = std::ranges::find_if(entry.own, [&](const auto& own) { return own.first == hash; });
                            if (same != entry.own.end())
                                same->second = &place->second;
                            else
                                entry.own.emplace_back(hash, &place->second);
                        }
                    std::ranges::sort(entry.own);
                    family(given->second);
                    std::string donorName = "-";
                    if (const auto donor = donorOf.find(record.materials[s]); donor != donorOf.end() && donor->second)
                    {
                        family(donor->second);
                        if (const auto* text = *reinterpret_cast<const char* const*>(donor->second); text)
                            donorName = text;
                    }
                    std::string ownNames;
                    for (const auto& [hash, place] : entry.own)
                        ownNames += std::format(" {:08x}={}", hash, ImageNameOf(reinterpret_cast<const std::uint8_t*>(place)));
                    surfaces.push_back(std::move(entry));
                    labels.push_back({record.name, static_cast<unsigned>(s), record.materials[s], donorName, ownNames});
                }
            }
            std::ranges::sort(kinds);
            kinds.erase(std::unique(kinds.begin(), kinds.end()), kinds.end());
            const auto same = [](const std::vector<D3D11::SurfaceViews>& a, const std::vector<D3D11::SurfaceViews>& b) {
                if (a.size() != b.size())
                    return false;
                for (std::size_t i = 0; i < a.size(); ++i)
                    if (a[i].indexBuffer != b[i].indexBuffer || a[i].indexCount != b[i].indexCount ||
                        a[i].own != b[i].own)
                        return false;
                return true;
            };
            if (same(surfaces, surfaceViewsGiven) && kinds == kindsGiven)
                return;
            surfaceLabels = std::move(labels);
            surfaceViewsGiven = surfaces;
            kindsGiven = kinds;
            D3D11::SetSurfaceViews(std::move(surfaces), std::move(kinds));
        }
    }  // namespace

    bool NeedsRefresh(const Donors& donors)
    {
        std::lock_guard lock(builtMutex);
        if (records.empty() || !donors.scriptString)
            return false;
        // a new film: the game's script strings were made again (the bones' names in the models are numbers of the old
        // ones), and its materials are others
        const auto& record = records.front();
        for (std::size_t b = 0; b < record.bones.size(); ++b)
            if (record.bones[b] == "j_head")
            {
                std::uint16_t before = 0;
                const auto* names = *reinterpret_cast<const std::uint8_t* const*>(record.model + 0x08);
                std::memcpy(&before, names + 2 * b, 2);
                if (donors.scriptString("j_head") != before)
                    return true;
                break;
            }
        return lastCloth && ClothKey(donors) != lastCloth;
    }

    void Refresh(const Donors& donors)
    {
        std::lock_guard lock(builtMutex);
        if (!donors.scriptString)
            return;
        for (const auto& record : records)
        {
            auto* names = *reinterpret_cast<std::uint8_t**>(record.model + 0x08);
            for (std::size_t b = 0; b < record.bones.size(); ++b)
            {
                const auto index = donors.scriptString(record.bones[b].c_str());
                std::memcpy(names + 2 * b, &index, 2);
            }
        }
        // (the materials made of the old film's: made again from this one's by the next GiveTextures; the images an in
        // place change had are the old film's too, and gone)
        givenMaterials.clear();
        changedImages.clear();
        donorOf.clear();
        // (nothing of the old film's looked at while the surfaces have no materials: GiveTextures gives the check again)
        surfaceLabels.clear();
        surfaceViewsGiven.clear();
        kindsGiven.clear();
        D3D11::SetSurfaceViews({}, {});
    }

    std::string GiveTextures(const Donors& donors, const std::filesystem::path& zoneFolder)
    {
        const auto device = D3D11::GetDevice();
        if (!device)
            return "the game's Direct3D device isn't there yet";
        // every archive of the game's zone folder, the campaign's and the shared ones first: an image is in one of them
        std::vector<std::filesystem::path> files;
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(zoneFolder, error))
            if (entry.is_regular_file(error) && entry.path().extension() == ".ipak")
                files.push_back(entry.path());
        constexpr std::array FIRST{"sp.ipak", "base.ipak", "patch.ipak"};
        std::ranges::stable_sort(files, {}, [&](const std::filesystem::path& file) {
            const auto name = file.filename().string();
            for (std::size_t i = 0; i < FIRST.size(); ++i)
                if (name == FIRST[i])
                    return i;
            return FIRST.size();
        });
        std::vector<std::pair<std::string, std::unique_ptr<IPak::File>>> archives;
        for (const auto& file : files)
        {
            auto archive = std::make_unique<IPak::File>();
            if (archive->Open(file))
                archives.emplace_back(file.filename().string(), std::move(archive));
        }
        if (archives.empty())
            return std::format("no archive this reads in {}", zoneFolder.string());
        std::lock_guard lock(builtMutex);
        if (records.empty())
            return "no campaign model is built yet";
        if (!crownNormal)
            crownNormal = MakeSolid(device, 128, 128, 255);
        lastCloth = ClothKey(donors);
        {
            std::string names;
            for (const auto& [techset, material] : donors.byTechset)
                if (techset.find("char") != std::string::npos || techset.find("alpha") != std::string::npos ||
                    techset.find("hair") != std::string::npos || techset.find("lit_sm_t0") != std::string::npos)
                    names += " " + techset;
            LOG_INFO("T6: campaign: the game's techsets of characters or alpha:{}", names);
        }
        // The colour space the game samples each sampler's picture in, as its own materials' views say (a colour map
        // of an sRGB format is turned to linear light by the hardware; a picture made as plain bytes where the game's
        // are sRGB comes out pale and flat): by the sampler's name hash, 1 sRGB, 0 not. The log has every donor's slots.
        std::map<std::uint32_t, int> slotGamma;
        {
            const auto probe = [&](const std::uint8_t* material, const std::string& label) {
                if (!material || IsBadReadPtr(material, 0x70))
                    return;
                const auto count = material[0x54];
                const auto* table = *reinterpret_cast<const std::uint8_t* const*>(material + 0x60);
                if (!table || !count || IsBadReadPtr(table, 16u * count))
                    return;
                std::string line;
                for (unsigned slot = 0; slot < count; ++slot)
                {
                    std::uint32_t hash = 0;
                    std::memcpy(&hash, table + 16u * slot, 4);
                    const auto* image = *reinterpret_cast<const std::uint8_t* const*>(table + 16u * slot + 12);
                    const auto format = ViewFormatOf(image);
                    line += std::format(" {:08x}={} (view format {}, sampler {:02x})", hash, ImageNameOf(image), format,
                                        table[16u * slot + 6]);
                    if (!format)
                        continue;
                    const int gamma = IsSrgbFormat(format) ? 1 : 0;
                    if (const auto [at, added] = slotGamma.try_emplace(hash, gamma); !added && at->second != gamma)
                        line += " [the other way from the first donor's]";
                }
                LOG_INFO("T6: campaign donor {}:{}", label, line);
            };
            const auto cloth = ClothKey(donors);
            probe(cloth, "plain cloth");
            for (const auto& [techset, material] : donors.byTechset)
                if (material != cloth && (techset.starts_with("mc_sw4_3d_char") || techset.starts_with("mc_lit_sm_b0c0n0s0")))
                    probe(material, techset);
            if (const auto blue = donors.byName.find("mc/mtl_gen_eye_iris_blue"); blue != donors.byName.end())
                probe(blue->second, "the game's blue iris");
            std::string known;
            for (const auto& [hash, gamma] : slotGamma)
                known += std::format(" {:08x}:{}", hash, gamma ? "sRGB" : "linear");
            LOG_INFO("T6: campaign: the colour space of the game's samplers:{}", known.empty() ? " (no view could be read)" : known);
        }
        // where each picture of the pack is used (the samplers' name hashes)
        std::map<std::string, std::set<std::uint32_t>> imageSlots;
        for (const auto& [materialName, material] : packMaterials)
            for (const auto& texture : material.textures)
                imageSlots[texture.image].insert(texture.nameHash);

        std::size_t made = 0, missing = 0, failed = 0, srgbMade = 0;
        std::map<std::string, std::size_t> fromArchive;
        for (auto& [name, image] : packImages)
        {
            if (textures.contains(name))
                continue;
            if (image.hash == 0 && image.dataHash == 0)
                continue;  // (the default image the pack's eye material had: the game's stays)
            std::vector<std::uint8_t> file;
            const std::string* where = nullptr;
            for (const auto& [archiveName, archive] : archives)
                if (archive->Read(image.hash, image.dataHash, file))
                {
                    where = &archiveName;
                    break;
                }
            if (!where)
            {
                ++missing;
                LOG_INFO("T6: campaign image {} ({:08x} {:08x}) isn't in any archive", name, image.hash, image.dataHash);
                continue;
            }
            // (the eyes' images, as the archive has them, next to the archives' folder for a look: the eyes come out wrong)
            // (not the zombies' pictures, which have nothing to look at)
            if (!name.starts_with("c_zom_") &&
                (name.find("eye") != std::string::npos || name.find("hair") != std::string::npos ||
                 name.find("snow_c") != std::string::npos || name.find("head_c") != std::string::npos ||
                 name.find("shoes_1_c") != std::string::npos || name.find("shoes_2_c") != std::string::npos ||
                 name.find("glass") != std::string::npos || name.find("visor") != std::string::npos ||
                 name.find("goggle") != std::string::npos || name.find("balaclava") != std::string::npos ||
                 name.find("hoodie") != std::string::npos || name.find("helmet") != std::string::npos ||
                 name.find("head_n") != std::string::npos || name.find("head_s") != std::string::npos ||
                 ((name.find("isa_") != std::string::npos || name.find("seal6") != std::string::npos) &&
                  name.ends_with("_c"))))
            {
                const auto folder = zoneFolder.parent_path().parent_path() / "T6iris-campaign-debug";
                std::error_code made;
                std::filesystem::create_directories(folder, made);
                std::ofstream out(folder / std::format("{:08x}_{:08x}_{}x{}_f{}.iwi", image.hash, image.dataHash,
                                                       image.width, image.height, image.format),
                                  std::ios::binary);
                out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
                LOG_INFO("T6: campaign debug image {} is {:08x}_{:08x}_{}x{}_f{}.iwi", name, image.hash, image.dataHash,
                         image.width, image.height, image.format);
            }
            // what the file says of itself (its size, its sizes, and whether it is marked as sRGB: bit 30 of the word at 12)
            const auto note = CheckHeader(image, file);
            const bool marked = file.size() >= 16 && (file[15] & 0x40) != 0;
            int votes = 0, views = 0;
            for (const auto hash : imageSlots[name])
                if (const auto gamma = slotGamma.find(hash); gamma != slotGamma.end())
                {
                    ++views;
                    votes += gamma->second;
                }
            // (the game's views for the sampler say how; where none could be read, the picture's own mark does)
            const bool srgb = (views ? votes > 0 : marked) && SrgbTwin(image.format) != image.format;
            std::string why;
            const auto view = MakeTexture(device, image, file, why, srgb);
            if (!view)
            {
                ++failed;
                LOG_INFO("T6: campaign image {} ({}x{}, format {}, {} bytes, in {}): {}{}", name, image.width,
                         image.height, image.format, file.size(), *where, why, note);
                continue;
            }
            LOG_INFO("T6: campaign image {} {}x{} f{} {} bytes from {}: {} (the file's mark {}, {} of the game's views){}",
                     name, image.width, image.height, image.format, file.size(), *where, srgb ? "sRGB" : "linear",
                     marked ? "sRGB" : "none", views, note);
            if (srgb)
                ++srgbMade;
            textures[name] = view;
            ++fromArchive[*where];
            ++made;
        }
        std::string where;
        for (const auto& [archiveName, count] : fromArchive)
            where += std::format(" {}: {};", archiveName, count);
        std::size_t materialsMade = 0;
        // (what an earlier "inplace" try changed, put back)
        for (const auto& [image, view] : changedImages)
            Store<void*>(image, 0, view);
        changedImages.clear();
        for (const auto& record : records)
        {
            for (std::size_t s = 0; s < record.materials.size(); ++s)
            {
                const auto& materialName = record.materials[s];
                const auto packed = packMaterials.find(materialName);
                if (packed == packMaterials.end())
                    continue;
                const bool hairMaterial = materialName.find("hair") != std::string::npos;
                if (hairMaterial)
                    givenMaterials.erase(materialName);
                auto clone = givenMaterials.find(materialName);
                if (clone == givenMaterials.end())
                {
                    // an eye is the game's own material of that name, where it has one; so is a material the multiplayer
                    // zones' models name with a ',' first (the game's copy of one it has in common_mp: the same material)
                    const bool copyOfOwn = materialName.starts_with(',');
                    const std::string ownName = copyOfOwn ? materialName.substr(1) : materialName;
                    if (copyOfOwn || materialName.find("eye_") != std::string::npos)
                        if (const auto own = donors.byName.find(ownName); own != donors.byName.end())
                        {
                            LOG_INFO("T6: campaign material {} is the game's own", materialName);
                            clone = givenMaterials.emplace(materialName, const_cast<std::uint8_t*>(own->second)).first;
                            std::memcpy(record.handles + 4 * s, &clone->second, 4);
                            continue;
                        }
                    const char* how = "";
                    const std::uint8_t* base = PickDonor(donors, packed->second.techset, &how);
                    // an iris of another colour is the game's blue one with that colour: its rim mask, eye normal and
                    // specular maps and its numbers are the game's own, not an arm's
                    if (materialName.find("eye_iris") != std::string::npos)
                        if (const auto blue = donors.byName.find("mc/mtl_gen_eye_iris_blue"); blue != donors.byName.end())
                        {
                            const auto wanted = packed->second.techset.starts_with(',') ? packed->second.techset.substr(1)
                                                                                        : packed->second.techset;
                            if (TechsetNameOf(blue->second) == wanted)
                            {
                                base = blue->second;
                                how = "the game's blue iris, for a colour of its own";
                            }
                            else
                                LOG_INFO("T6: campaign: the game's blue iris is of techset {}, not {}",
                                         TechsetNameOf(blue->second), wanted);
                        }
                    HairSettings hair;
                    if (hairMaterial)
                    {
                        hair = ReadHairSettings();
                        const auto& wanted = materialName.find("afghan") != std::string::npos ? hair.beard : hair.donor;
                        if (wanted != "auto")
                            if (const auto named = donors.byName.find(wanted); named != donors.byName.end())
                            {
                                base = named->second;
                                how = "the one the hair file names";
                            }
                            else
                                LOG_INFO("T6: campaign hair: the game has no material {}", wanted);
                    }
                    // a head's crown is drawn as plain cloth of the head's picture: the skin shader's lobes and black
                    // wedges were on the bald crown whatever its normal was (its vertex alpha is full there)
                    if (materialName.ends_with("__crown"))
                        if (const auto cloth = donors.byTechset.find("mc_sw4_3d_char_cloth_4z8fq5wu");
                            cloth != donors.byTechset.end())
                        {
                            base = cloth->second;
                            how = "plain cloth, for a crown";
                        }
                    const char* donorName = "?";
                    if (base)
                        if (const auto* text = *reinterpret_cast<const char* const*>(base); text)
                            donorName = text;
                    LOG_INFO("T6: campaign material {} (techset {}) is made of {} ({})", materialName,
                             packed->second.techset, how, donorName);
                    if (!base)
                        continue;
                    if (hairMaterial && hair.inplace)
                        clone = givenMaterials
                                    .emplace(materialName, ChangeInPlace(packed->second, const_cast<std::uint8_t*>(base)))
                                    .first;
                    else
                        clone = givenMaterials.emplace(materialName, CloneMaterial(packed->second, base, donors)).first;
                    ++materialsMade;
                    donorOf[materialName] = base;
                    // (what each slot of the material ended up with: the image's name and size, and the format of its view)
                    {
                        const auto* result = clone->second;
                        const auto count = result[0x54];
                        const auto* table = *reinterpret_cast<const std::uint8_t* const*>(result + 0x60);
                        std::string line;
                        for (unsigned slot = 0; table && slot < count; ++slot)
                        {
                            std::uint32_t hash = 0;
                            std::memcpy(&hash, table + 16u * slot, 4);
                            const auto* image = *reinterpret_cast<const std::uint8_t* const*>(table + 16u * slot + 12);
                            std::uint16_t width = 0, height = 0;
                            if (image && !IsBadReadPtr(image, 0x50))
                            {
                                std::memcpy(&width, image + 0x14, 2);
                                std::memcpy(&height, image + 0x16, 2);
                            }
                            line += std::format(" {:08x}={} {}x{} v{}", hash, ImageNameOf(image), width, height,
                                                ViewFormatOf(image));
                        }
                        LOG_INFO("T6: campaign slots of {}:{}", materialName, line);
                    }
                }
                if (false && materialName.find("eye_iris") != std::string::npos)
                    TuneEye(clone->second, zoneFolder.parent_path().parent_path() / "T6iris-eye.txt");
                std::memcpy(record.handles + 4 * s, &clone->second, 4);
            }
        }
        // the draw-time check of the surfaces' pictures: what the game binds when it draws them is looked at (and put
        // right where it's another material's), and logged a few seconds at a time (LogSurfaceDraws)
        gameImages.clear();
        for (const auto& [imageName, image] : donors.imageByName)
            gameImages.emplace_back(imageName, image);
        surfaceLinesLogged = 0;
        surfaceHarvests = 0;
        RegisterSurfaceViews();
        LOG_INFO("T6: campaign: {} surfaces' draws are looked at for the pictures bound ({} pictures known)",
                 surfaceLabels.size(), kindsGiven.size());
        return std::format("{} textures made ({}) {} of them sRGB, {} in no archive, {} not made, {} materials with them",
                           made, where, srgbMade, missing, failed, materialsMade);
    }

    void LogSurfaceDraws()
    {
        std::lock_guard lock(builtMutex);
        if (records.empty() || surfaceLabels.empty())
            return;
        // (taken before the pictures are given again, which starts the count over)
        const auto taken = D3D11::TakeSurfaceDraws();
        ++surfaceHarvests;
        const bool something = !taken.counts.empty() || taken.looked || !taken.bindings.empty() || !taken.others.empty();
        // (the first few, then now and then and whenever a surface is bound a new way)
        if (something && (surfaceHarvests <= 40 || surfaceHarvests % 30 == 0 || !taken.bindings.empty() ||
                          !taken.others.empty()))
        {
            std::uint32_t draws = 0, swapped = 0;
            for (const auto& count : taken.counts)
            {
                draws += count.draws;
                swapped += count.swapped;
            }
            LOG_INFO("T6: campaign draws since the last: {} surfaces drawn, {} draws, {} with a picture put right; {} "
                     "draws had an index count of a surface's; {} new ways bound, {} other draws with the pictures",
                     taken.counts.size(), draws, swapped, taken.looked, taken.bindings.size(), taken.others.size());
        }
        if (!taken.bindings.empty() || !taken.others.empty())
        {
            // names for the views: those of the pictures made here, and the game's images as they are now
            std::unordered_map<void*, std::string> names;
            for (const auto& [imageName, view] : textures)
                if (view)
                    names.try_emplace(view, "ours:" + imageName);
            for (const auto& [imageName, image] : gameImages)
                if (image && !IsBadReadPtr(image, 0x50))
                    if (void* view = *reinterpret_cast<void* const*>(image); view)
                        names.try_emplace(view, "game:" + imageName);
            const auto describe = [&](const D3D11::SurfaceBinding& binding) {
                std::string line;
                for (const auto& view : binding.views)
                {
                    const auto named = names.find(view.view);
                    // (what the game's materials and ours read it through, where it is one of their pictures)
                    std::string kind;
                    for (auto at = std::lower_bound(kindsGiven.begin(), kindsGiven.end(),
                                                    std::pair<void*, std::uint32_t>{view.view, 0});
                         at != kindsGiven.end() && at->first == view.view; ++at)
                        kind += std::format("{}{:08x}", kind.empty() ? " <" : "/", at->second);
                    line += std::format(" {}={}{}{} {}x{} f{}{}", view.slot,
                                        named != names.end() ? named->second : std::format("?{}", view.view), kind,
                                        kind.empty() ? "" : ">", view.width, view.height, view.format,
                                        view.swapped ? " [put right]" : "");
                }
                return line;
            };
            for (const auto& binding : taken.bindings)
            {
                if (surfaceLinesLogged >= 600 || binding.tag >= surfaceLabels.size())
                    continue;
                ++surfaceLinesLogged;
                const auto& label = surfaceLabels[binding.tag];
                LOG_INFO("T6: campaign draw of {} surface {} ({}, made of {}; its pictures{}), {} indices, bound:{}",
                         label.model, label.surface, label.material, label.donor, label.own, binding.indexCount,
                         describe(binding));
            }
            for (const auto& binding : taken.others)
                LOG_INFO("T6: campaign draw with the pictures from another index buffer {} (vertex buffer {}), {} "
                         "indices, bound:{}",
                         binding.indexBuffer, binding.vertexBuffer, binding.indexCount, describe(binding));
        }
        // (a picture the game made again, a surface's own pictures changed: given again then)
        RegisterSurfaceViews();
    }

    const FaceRig* GetFaceRig(const void* xmodel)
    {
        std::lock_guard lock(builtMutex);
        const auto found = faceRigs.find(xmodel);
        return found == faceRigs.end() ? nullptr : &found->second;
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
