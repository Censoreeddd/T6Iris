// Writes a character of a BO2 zone (.ff) to an Iris Studio model pack, rebuilt on the multiplayer skeleton, which
// T6iris builds in memory for actors: the campaign's people, whose zones the multiplayer game can't load.
//
// Built against OpenAssetTools (https://github.com/Laupetin/OpenAssetTools, GPL-3.0), whose zone loading reads the
// zones: see build.sh.
//
// Usage: t6xmodelpack out.bin donor.ff donorModel source.ff ipaks [--whole-heads] [--face-weights] sourceModel...
//   A sourceModel is "body", or "body+head+hat=name" for a body with the models joined on that the game holds on it
//   (the zombies' heads and hats, the civilians' heads, clothes and legs): they are written as one model, name. The
//   flags below hold for the models after them (--no-whole-heads and --no-face-weights end them), and
//   "--zone other.ff" starts the models of another zone.
//   donor: a multiplayer person (c_mul_mp_cordis_smg_fb of faction_cd_mp.ff) whose skeleton the models are put on.
//   --whole-heads: leave each head whole, with its crown (the campaign's people have their hair painted into the
//     head's picture); without it a head's crown is cut off as a surface of its own, drawn bald (the multiplayer people).
//   --face-weights: keep the weights of the face's bones (brows, cheeks, lips, jaw, nose, eyes, lids) instead of
//     folding them into j_head, and make the rest of the donor's face bones chain to the source's base pose, so the
//     face animations (pf_*, which move them by name) can move the face (the campaign's people). A joined part's
//     face bones that the body hasn't (the civilians' heads are models of their own, with the face's bones, on bodies
//     that have none) are put on the body's skeleton first, placed by the part's root bone (AddFaceBonesOfParts), so
//     the head's face keeps its weights and base poses and moves as well.
//   --refs a.ff,b.ff: the zones that define the materials a gump zone's models only name (karma_gump_club.ff has the
//     club's people and no materials: its surfaces point to karma.ff's by name). A material no zone defines stays the
//     game's own by its name (the eyes', the mouth's).
//   ipaks: the archives (comma apart) the source's images are streamed from (sp.ipak): their pixels aren't in the zone.
//
// The campaign's and multiplayer's people are one rig (their bones the same place and way up, but for a few of the
// face's, a unit off) with a different spine: campaign's j_spinelower is a child of j_mainroot, multiplayer's of
// torso_stabilizer, which has back_low, back_mid, neck, pelvis and shoulder beside. So the model's skeleton is the
// donor's, then the source's own bones the donor hasn't (the face's), each after its parent; the mesh keeps its
// vertices (which stay where they are, the bones' base pose the source's own) and has its bone references made
// again: the bones' offsets of the vertex lists and blends (64 bytes a bone) and the parts' bits.
//
// Format (little endian), "IRISXM01", then the number of models (u32), then each:
//   string name (u16 length, bytes); u8 numBones, numRootBones, numsurfs, lodRampType; u16 numLods; i16 collLod;
//   f32 radius, mins[3], maxs[3]; u32 flags, contents; f32 lightingOriginOffset[3], lightingOriginRange
//   numBones strings (the bones' names); numBones - numRootBones of: u8 parent offset (bone - parent),
//     i16 quat[4], f32 trans[3] (the bone's rest, in its parent's space)
//   numBones of: f32 baseMat[8] (DObjAnimMat: quat[4], trans[3], transWeight); u8 partClassification
//   numBones of: f32 boneInfo[10] (XBoneInfo: bounds[2][3], offset[3], radiusSquared), u8 collmap
//   4 of (XModelLodInfo): f32 dist, u16 numsurfs, u16 surfIndex, u32 partBits[5]
//   numsurfs of (XSurface): u8 tileMode, u8 vertListCount, u16 flags, vertCount, triCount, baseVertIndex;
//     u32 partBits[5]; i16 vertCount[4] (by weights); u8 hasBlend, hasTension
//     vertCount of 32 bytes (GfxPackedVertex); triCount of u16[3]
//     vertListCount of (XRigidVertList): u16 boneOffset, vertCount, triOffset, triCount
//     if hasBlend: u16 blends[count] (count = n1 + 3 n2 + 5 n3 + 7 n4: bone offsets and weights as the game has);
//     if hasTension: f32 tension[n1 + n2 + n3 + n4]
//     string material, u8 same for himipInvSqRadii: f32 himipInvSqRadii
//   the materials, one for each surface, by name (an equal one is written once): see WriteMaterial
//   u32 image count, then the images of those materials (once each): string name, u32 hash and u32 dataHash (the
//     ipak entry's name and data hashes), u8 streaming, u32 dxgiFormat, u16 width, height, then u8 found: 0 where
//     the archives the tool was given hadn't its pixels (T6iris reads the entry from the game's own sp.ipak), else
//     u8 mipCount and each mip, largest first: u32 size, bytes (the .iwi's mips, which the file has smallest first)
#include "Game/T6/T6.h"
#include "ObjContainer/IPak/IPak.h"
#include "Zone/Zone.h"
#include "ZoneLoading.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace T6;

namespace
{
    std::vector<std::uint8_t> out;

    template<typename T> void Put(const T& value)
    {
        const auto bytes = reinterpret_cast<const std::uint8_t*>(&value);
        out.insert(out.end(), bytes, bytes + sizeof(T));
    }
    void PutBytes(const void* data, std::size_t size)
    {
        const auto bytes = static_cast<const std::uint8_t*>(data);
        out.insert(out.end(), bytes, bytes + size);
    }
    void PutString(const std::string& text)
    {
        Put(static_cast<std::uint16_t>(text.size()));
        PutBytes(text.data(), text.size());
    }

    struct Bone
    {
        std::string name;
        int parent = -1;  // an index in the list, -1 for a root
        XModelQuat quat{};
        float trans[3]{};
        DObjAnimMat base{};
        unsigned char classification = 0;
        XBoneInfo info{};
    };

    struct Skeleton
    {
        std::vector<Bone> bones;
        int roots = 0;
    };

    Skeleton ReadSkeleton(const Zone& zone, const XModel& model)
    {
        Skeleton skeleton;
        skeleton.roots = model.numRootBones;
        for (int b = 0; b < model.numBones; ++b)
        {
            Bone bone;
            bone.name = zone.m_script_strings[model.boneNames[b]];
            if (b >= model.numRootBones)
            {
                const int local = b - model.numRootBones;
                bone.parent = b - model.parentList[local];
                bone.quat = model.quats[local];
                // (three floats a bone: XModel.txt counts four a bone, as the memory is made, but the game reads
                // them as vec3s, which was found by standing the bones up on the base pose: stride 3 does to 1e-5)
                bone.trans[0] = model.trans[local * 3 + 0];
                bone.trans[1] = model.trans[local * 3 + 1];
                bone.trans[2] = model.trans[local * 3 + 2];
            }
            bone.base = model.baseMat[b];
            bone.classification = model.partClassification[b];
            bone.info = model.boneInfo[b];
            skeleton.bones.push_back(bone);
        }
        return skeleton;
    }

    const XModel* FindModel(const Zone& zone, const std::string& name)
    {
        for (const auto* asset : zone.m_pools.PoolAssets<AssetXModel>())
            if (asset->m_name == name)
                return asset->Asset();
        return nullptr;
    }

    // --face-weights: the campaign's people keep the weights of their face's bones (the brows, cheeks, lips, jaw, nose,
    // eyes and lids), where the multiplayer people's collapse to j_head, so that the face animations (which move those
    // bones by name) can move the face. For that the bones have to stand where the mesh was made for them: see Rebuild
    bool faceWeights = false;

    // a bone of the face rig the face animations move (not j_head_end, j_helmet or tag_eye, which only carry things)
    bool IsFaceBone(const std::string& name)
    {
        for (const char* prefix : {"j_bridge", "j_brow", "j_cheek", "j_chin", "j_forehead", "j_jaw", "j_levator", "j_lip",
                                   "j_mouth", "j_nose", "j_tarsal", "j_tongue", "j_eyeball", "j_eye_lid"})
            if (name.rfind(prefix, 0) == 0)
                return true;
        return false;
    }

    struct Quat
    {
        double x = 0, y = 0, z = 0, w = 1;
    };
    Quat Multiply(const Quat& a, const Quat& b)
    {
        return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
    }
    Quat Conjugate(const Quat& q)
    {
        return {-q.x, -q.y, -q.z, q.w};
    }
    Quat Normalized(const Quat& q)
    {
        const double length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
        return length > 1e-12 ? Quat{q.x / length, q.y / length, q.z / length, q.w / length} : Quat{};
    }
    std::array<double, 3> Rotate(const Quat& q, const std::array<double, 3>& v)
    {
        // v + 2 u x (u x v + w v), u the quaternion's vector
        const std::array<double, 3> u{q.x, q.y, q.z};
        const auto cross = [](const std::array<double, 3>& a, const std::array<double, 3>& b) {
            return std::array<double, 3>{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        };
        auto inner = cross(u, v);
        for (int k = 0; k < 3; ++k)
            inner[k] += q.w * v[k];
        const auto outer = cross(u, inner);
        return {v[0] + 2 * outer[0], v[1] + 2 * outer[1], v[2] + 2 * outer[2]};
    }
    Quat ToQuat(const XModelQuat& q)
    {
        return {q.v[0] / 32768.0, q.v[1] / 32768.0, q.v[2] / 32768.0, q.v[3] / 32768.0};
    }

    // The donor's bones, then the source's the donor has not
    Skeleton Rebuild(const Skeleton& donor, const Skeleton& source, std::vector<int>& sourceToNew)
    {
        Skeleton result = donor;
        // (the donor's bones whose parent is another than the source's: the donor's rest, in its parent's space, isn't
        // where the source's base pose has the bone, see the end)
        std::vector<char> restless(result.bones.size(), 0);
        std::map<std::string, int> byName;
        for (std::size_t i = 0; i < result.bones.size(); ++i)
            byName[result.bones[i].name] = static_cast<int>(i);
        sourceToNew.assign(source.bones.size(), -1);
        for (std::size_t i = 0; i < source.bones.size(); ++i)
        {
            const auto& bone = source.bones[i];
            if (const auto found = byName.find(bone.name); found != byName.end())
            {
                sourceToNew[i] = found->second;
                // (the mesh is the source's: its bones' base pose is too, as the vertices lie on it)
                auto& mine = result.bones[found->second];
                if (std::getenv("T6_BONE_DIAG") && bone.parent >= 0 && mine.parent >= 0 &&
                    source.bones[bone.parent].name == result.bones[mine.parent].name)
                {
                    const double dot = std::abs(mine.quat.v[0] * bone.quat.v[0] + mine.quat.v[1] * bone.quat.v[1] +
                                                mine.quat.v[2] * bone.quat.v[2] + mine.quat.v[3] * bone.quat.v[3]) /
                                       (32768.0 * 32768.0);
                    const double dist = std::hypot(mine.trans[0] - bone.trans[0], mine.trans[1] - bone.trans[1],
                                                   mine.trans[2] - bone.trans[2]);
                    if (dist > 0.01 || dot < 0.9999)
                        std::fprintf(stderr, "bone %s: donor's rest differs from the source's: %.3f apart, quat dot %.4f\n",
                                     bone.name.c_str(), dist, dot);
                }
                mine.base = bone.base;
                mine.info = bone.info;
                // (the rest of the model's own bones too, where the bone has the same parent: its rest chains to the base
                // pose the vertices lie on, as the game's own model has it, and the animations turn it from there; a model
                // whose shoulders sit a little apart from the donor's had its arms drawn into its chest)
                if (bone.parent >= 0 && mine.parent >= 0 && source.bones[bone.parent].name == result.bones[mine.parent].name &&
                    !std::getenv("T6_DONOR_REST"))
                {
                    mine.quat = bone.quat;
                    std::memcpy(mine.trans, bone.trans, sizeof(mine.trans));
                }
                else if (faceWeights && IsFaceBone(bone.name) && bone.parent >= 0 && mine.parent >= 0)
                    restless[found->second] = 1;
                continue;
            }
            Bone added = bone;
            added.parent = bone.parent < 0 ? -1 : sourceToNew[bone.parent];
            if (added.parent < 0)
            {
                std::fprintf(stderr, "bone %s has no parent in the rebuilt skeleton\n", bone.name.c_str());
                std::exit(2);
            }
            sourceToNew[i] = static_cast<int>(result.bones.size());
            byName[bone.name] = sourceToNew[i];
            result.bones.push_back(added);
        }
        if (faceWeights)
        {
            // The game places a bone no animation moves by its rest (its quat and trans, in its parent's space), and
            // moves one an animation turns from its rest too: the face's bones the donor has hang under the donor's
            // "head" (a bone the source hasn't), their rest the donor's, a unit from where the source's base pose, which
            // the mesh lies on, has them (the eyes sank into the head, the lips and cheeks shifted from their skin). So a
            // face bone of those has its rest made again from the base pose, to chain to where the source's base pose has
            // it from j_head (the body's bones keep the donor's rest, which its animations are made for: where a body's
            // proportions aren't the donor's, as a child's, j_head chains to another place than its base pose has it,
            // and the face goes with it as one)
            int headBone = -1;
            for (std::size_t i = 0; i < result.bones.size(); ++i)
                if (result.bones[i].name == "j_head")
                    headBone = static_cast<int>(i);
            const auto quatOf = [](const DObjAnimMat& mat) {
                return Normalized({mat.quat.v[0], mat.quat.v[1], mat.quat.v[2], mat.quat.v[3]});
            };
            const auto atOf = [](const DObjAnimMat& mat) {
                return std::array<double, 3>{mat.trans.v[0], mat.trans.v[1], mat.trans.v[2]};
            };
            std::vector<Quat> worldQuat(result.bones.size());
            std::vector<std::array<double, 3>> worldAt(result.bones.size());
            std::size_t mended = 0;
            double worstAway = 0.0, worstTurn = 1.0;
            for (std::size_t i = 0; i < result.bones.size(); ++i)
            {
                auto& bone = result.bones[i];
                const Quat baseQuat = quatOf(bone.base);
                const auto baseAt = atOf(bone.base);
                if (bone.parent < 0)
                {
                    worldQuat[i] = baseQuat;
                    worldAt[i] = baseAt;
                    continue;
                }
                const bool wanted = headBone >= 0 && static_cast<int>(i) > headBone && IsFaceBone(bone.name);
                // (and under j_head, as the source has them: the donor's "head" between is a bone nothing moves, which
                // the game may leave unworked out, with the face's bones that an animation moves under it)
                if (i < restless.size() && restless[i] && wanted)
                    bone.parent = headBone;
                const auto& parentQuat = worldQuat[bone.parent];
                const auto parentAt = worldAt[bone.parent];
                // where the source's base pose has the bone from j_head, carried to where j_head chains to
                Quat targetQuat = baseQuat;
                std::array<double, 3> targetAt = baseAt;
                if (wanted)
                {
                    const auto headBase = result.bones[headBone].base;
                    const auto shift = Multiply(worldQuat[headBone], Conjugate(quatOf(headBase)));
                    const auto headBaseAt = atOf(headBase);
                    const auto offset = Rotate(shift, {baseAt[0] - headBaseAt[0], baseAt[1] - headBaseAt[1],
                                                       baseAt[2] - headBaseAt[2]});
                    targetQuat = Normalized(Multiply(shift, baseQuat));
                    targetAt = {worldAt[headBone][0] + offset[0], worldAt[headBone][1] + offset[1],
                                worldAt[headBone][2] + offset[2]};
                }
                if (i < restless.size() && restless[i] && wanted)
                {
                    const auto local = Normalized(Multiply(Conjugate(parentQuat), targetQuat));
                    const auto localAt = Rotate(Conjugate(parentQuat), {targetAt[0] - parentAt[0], targetAt[1] - parentAt[1],
                                                                        targetAt[2] - parentAt[2]});
                    const std::array<double, 4> parts{local.x, local.y, local.z, local.w};
                    for (int k = 0; k < 4; ++k)
                        bone.quat.v[k] = static_cast<std::int16_t>(std::lround(std::clamp(parts[k], -1.0, 1.0) * 32767.0));
                    for (int k = 0; k < 3; ++k)
                        bone.trans[k] = static_cast<float>(localAt[k]);
                    ++mended;
                }
                const auto local = Normalized(ToQuat(bone.quat));
                const auto localAt = Rotate(parentQuat, {bone.trans[0], bone.trans[1], bone.trans[2]});
                worldQuat[i] = Multiply(parentQuat, local);
                worldAt[i] = {parentAt[0] + localAt[0], parentAt[1] + localAt[1], parentAt[2] + localAt[2]};
                // (how far the rest chains from there now, of the face's bones: that is the check)
                if (wanted)
                {
                    const auto away = std::hypot(worldAt[i][0] - targetAt[0], worldAt[i][1] - targetAt[1],
                                                 worldAt[i][2] - targetAt[2]);
                    if (away > 0.05)
                        std::fprintf(stderr, "face weights: %s chains %.3f from where the base pose has it (parent %s)\n",
                                     bone.name.c_str(), away, result.bones[bone.parent].name.c_str());
                    worstAway = std::max(worstAway, away);
                    const auto& q = worldQuat[i];
                    worstTurn = std::min(worstTurn, std::abs(q.x * targetQuat.x + q.y * targetQuat.y +
                                                             q.z * targetQuat.z + q.w * targetQuat.w));
                }
            }
            if (headBone >= 0)
                std::fprintf(stderr,
                             "face weights: j_head chains %.3f from its base pose; the face's rest is within %.4f of "
                             "where the base pose has it from j_head (quat dot %.5f)\n",
                             std::hypot(worldAt[headBone][0] - atOf(result.bones[headBone].base)[0],
                                        worldAt[headBone][1] - atOf(result.bones[headBone].base)[1],
                                        worldAt[headBone][2] - atOf(result.bones[headBone].base)[2]),
                             worstAway, worstTurn);
            else
                std::fprintf(stderr, "face weights: the skeleton has no j_head: the face's rest is as it was\n");
            std::fprintf(stderr, "face weights: %zu bones' rest made again from the base pose\n", mended);
        }
        return result;
    }

    // a bone bit (in a surface's or a lod's partBits) of the source's, as the new bone has it
    void RemapPartBits(const unsigned (&from)[5], unsigned (&to)[5], const std::vector<int>& map)
    {
        std::memset(to, 0, sizeof(to));
        for (std::size_t bone = 0; bone < map.size() && bone < 160; ++bone)
            if (from[bone / 32] & (1u << (31 - bone % 32)))
                if (map[bone] >= 0 && map[bone] < 160)
                    to[map[bone] / 32] |= 1u << (31 - map[bone] % 32);
    }

    std::set<std::string> writtenMaterials;
    std::vector<const Material*> materialQueue;

    // (the multiplayer game has the plain blue iris and not the bloodshot one: the model's is written as the game's own,
    // by that name, which T6iris finds in the game)
    std::string MaterialName(const char* name)
    {
        std::string text = name ? name : "";
        const auto at = text.find("eye_bloodshot_iris");
        if (at != std::string::npos)
            text.erase(at + 4, 10);
        return text;
    }

    // --refs: a gump zone (karma_gump_club.ff) holds models but defines no materials: its surfaces name the ones the
    // mission's own zone (karma.ff) has, as a reference (the name with a comma first, which points to nothing). The zones
    // the option names are read for them, and a reference they define is written as that material, its images with it; one
    // they don't is left as it is (the game's own material of that name is used: the eyes', the mouth's).
    std::vector<std::unique_ptr<Zone>> refZones;
    std::map<std::string, const Material*> refMaterials;
    std::set<std::string> refsResolved, refsLeft;

    const Material* Resolved(const Material* material)
    {
        if (!material || !material->info.name || material->info.name[0] != ',')
            return material;
        const std::string name = material->info.name + 1;
        const auto found = refMaterials.find(name);
        if (found == refMaterials.end())
        {
            refsLeft.insert(name);
            return material;
        }
        refsResolved.insert(name);
        return found->second;
    }

    void WriteMaterial(const Material& material, const std::string* writtenName = nullptr)
    {
        if (std::getenv("T6_MATDIAG"))
        {
            std::fprintf(stderr, "MAT %s tech %s sort %u game %x stateFlags %u bits %u cam %u:", material.info.name,
                         material.techniqueSet && material.techniqueSet->name ? material.techniqueSet->name : "?",
                         static_cast<unsigned>(material.info.sortKey), static_cast<unsigned>(material.info.gameFlags),
                         static_cast<unsigned>(material.stateFlags), static_cast<unsigned>(material.stateBitsCount),
                         static_cast<unsigned>(material.cameraRegion));
            for (int i = 0; material.stateBitsTable && i < material.stateBitsCount; ++i)
            {
                const auto& b = material.stateBitsTable[i].loadBits.structured;
                std::fprintf(stderr, " [src%u dst%u op%u at%u/%u cull%u zw%u zt%u/%u raw %08x %08x]", b.srcBlendRgb, b.dstBlendRgb,
                             b.blendOpRgb, b.alphaTest, b.alphaTestDisabled, b.cullFace, b.depthWrite, b.depthTest,
                             b.depthTestDisabled, material.stateBitsTable[i].loadBits.raw[0],
                             material.stateBitsTable[i].loadBits.raw[1]);
            }
            std::fprintf(stderr, "\n   textures:");
            for (int t = 0; t < material.textureCount; ++t)
                std::fprintf(stderr, " [%08x sem%u %s]", material.textureTable[t].nameHash,
                             static_cast<unsigned>(material.textureTable[t].semantic),
                             material.textureTable[t].image && material.textureTable[t].image->name ? material.textureTable[t].image->name : "-");
            std::fprintf(stderr, "\n   entries:");
            for (int i = 0; i < 36; ++i)
                std::fprintf(stderr, " %d", static_cast<int>(static_cast<unsigned char>(material.stateBitsEntry[i])));
            std::fprintf(stderr, "\n");
        }
        PutString(writtenName ? *writtenName : MaterialName(material.info.name));
        PutString(material.techniqueSet && material.techniqueSet->name ? material.techniqueSet->name : "");
        Put(material.info.gameFlags);
        Put(material.info.sortKey);
        Put(material.info.textureAtlasRowCount);
        Put(material.info.textureAtlasColumnCount);
        Put(material.info.surfaceTypeBits);
        Put(material.info.layeredSurfaceTypes);
        Put(material.info.surfaceFlags);
        Put(material.info.contents);
        PutBytes(material.stateBitsEntry, sizeof(material.stateBitsEntry));
        Put(material.textureCount);
        Put(material.constantCount);
        Put(material.stateBitsCount);
        Put(material.stateFlags);
        Put(material.cameraRegion);
        Put(material.probeMipBits);
        for (int t = 0; t < material.textureCount; ++t)
        {
            const auto& texture = material.textureTable[t];
            Put(texture.nameHash);
            Put(texture.nameStart);
            Put(texture.nameEnd);
            PutBytes(&texture.samplerState, 1);
            Put(texture.semantic);
            Put(static_cast<std::uint8_t>(texture.isMatureContent));
            PutString(texture.image && texture.image->name ? texture.image->name : "");
        }
        for (int c = 0; c < material.constantCount; ++c)
            PutBytes(&material.constantTable[c], sizeof(MaterialConstantDef));
    }

    std::uint16_t Remap16(std::uint16_t offset, const std::vector<int>& map, const Skeleton& skeleton,
                          const Skeleton& source)
    {
        const std::size_t old = offset / 64u;
        if (old >= map.size() || map[old] < 0)
        {
            std::fprintf(stderr, "a vertex references bone %zu, which has no new place\n", old);
            std::exit(3);
        }
        // (the bone may be another than the source's: see "skin" in WriteModel)
        (void)skeleton;
        (void)source;
        return static_cast<std::uint16_t>(map[old] * 64);
    }


    std::vector<std::unique_ptr<IIPak>> ipaks;
    std::set<std::string> writtenImages;
    std::size_t imagesFound = 0, imagesMissing = 0;
    // --whole-heads: the heads are written whole, with no crown cut off them. The campaign's people have their hair
    // painted into the head's picture (the crown's triangles have their own places in it: two domes of hair), so
    // their crowns keep the picture's coordinates; the cut below is for the multiplayer people's bald heads
    bool wholeHeads = false;

    // (bytes of a mip level: DXGI's block formats and the plain ones the characters' images have)
    std::size_t MipSize(unsigned format, unsigned width, unsigned height)
    {
        const std::size_t blocks = static_cast<std::size_t>(std::max(1u, (width + 3) / 4)) * std::max(1u, (height + 3) / 4);
        switch (format)
        {
            case 71: return blocks * 8;   // BC1
            case 74:
            case 77:
            case 83: return blocks * 16;  // BC2, BC3, BC5
            case 28: return static_cast<std::size_t>(width) * height * 4;
            case 61:
            case 65: return static_cast<std::size_t>(width) * height;
            default: return 0;
        }
    }

    bool ReadEntry(const GfxImage& image, std::vector<std::uint8_t>& data)
    {
        if (image.streamedPartCount == 0)
            return false;
        for (const auto& ipak : ipaks)
        {
            auto stream = ipak->GetEntryStream(image.hash, image.streamedParts[0].hash);
            if (!stream)
                continue;
            data.assign(std::istreambuf_iterator<char>(*stream), std::istreambuf_iterator<char>());
            stream->close();
            return !data.empty();
        }
        return false;
    }

    void WriteImage(const GfxImage& image)
    {
        PutString(image.name ? image.name : "");
        Put(static_cast<std::uint32_t>(image.hash));
        Put(static_cast<std::uint32_t>(image.streamedPartCount ? image.streamedParts[0].hash : 0));
        Put(static_cast<std::uint8_t>(image.streaming));
        std::vector<std::uint8_t> file;
        const unsigned format = image.texture.loadDef ? static_cast<unsigned>(image.texture.loadDef->format) : 0;
        Put(format);
        Put(static_cast<std::uint16_t>(image.width));
        Put(static_cast<std::uint16_t>(image.height));
        // (the .iwi of version 27: "IWi" 27, then its header, then its mips from the smallest up)
        constexpr std::size_t HEADER = 4 + 1 + 1 + 6 + 4 + 16 + 32;
        if (!ReadEntry(image, file) || file.size() < HEADER || std::memcmp(file.data(), "IWi\x1b", 4) != 0 ||
            MipSize(format, image.width, image.height) == 0)
        {
            Put(static_cast<std::uint8_t>(0));
            ++imagesMissing;
            return;
        }
        const std::uint8_t flags = file[5];
        const bool mips = !(flags & 2);
        unsigned count = 1;
        if (mips)
            for (unsigned size = std::max<unsigned>(image.width, image.height); size > 1; size >>= 1)
                ++count;
        std::size_t total = 0;
        for (unsigned m = 0; m < count; ++m)
            total += MipSize(format, std::max(1u, static_cast<unsigned>(image.width) >> m), std::max(1u, static_cast<unsigned>(image.height) >> m));
        if (flags & 12 || HEADER + total != file.size())
        {
            std::fprintf(stderr, "%s: the file is %zu bytes, %zu expected (flags %x): left out\n", image.name,
                         file.size(), HEADER + total, static_cast<unsigned>(flags));
            Put(static_cast<std::uint8_t>(0));
            ++imagesMissing;
            return;
        }
        ++imagesFound;
        Put(static_cast<std::uint8_t>(1));
        Put(static_cast<std::uint8_t>(count));
        // (the smallest mip is first in the file)
        std::vector<std::size_t> at(count);
        std::size_t cursor = HEADER;
        for (int m = static_cast<int>(count) - 1; m >= 0; --m)
        {
            at[m] = cursor;
            cursor += MipSize(format, std::max(1u, static_cast<unsigned>(image.width) >> m), std::max(1u, static_cast<unsigned>(image.height) >> m));
        }
        for (unsigned m = 0; m < count; ++m)
        {
            const auto size = MipSize(format, std::max(1u, static_cast<unsigned>(image.width) >> m), std::max(1u, static_cast<unsigned>(image.height) >> m));
            Put(static_cast<std::uint32_t>(size));
            PutBytes(file.data() + at[m], size);
        }
    }

    // A model joined onto another's (a zombie's head or hat, which the game holds on its body as a model of its own): its
    // bones are the body's, by name (a head's own root is the body's j_spine4, a hat's is j_head, each lying at the origin
    // of its model), so it is the body's bone's place put on its vertices, and its weights go to the body's bones
    struct Part
    {
        const XModel* model = nullptr;
        Skeleton source;
        std::vector<int> skin;  // each of its bones' places in the joined model's skeleton
        Quat turn;              // a vertex of it is turn * vertex + shift in the joined model's space
        std::array<double, 3> shift{};
    };

    // A packed unit vector (a normal or a tangent: three signed 10-bit values, 1/511 a step; OpenAssetTools' pack32)
    constexpr double UNIT_STEP = 8208.0312 / 4194304.0;
    void UnpackUnit(std::uint32_t packed, std::array<double, 3>& out)
    {
        for (int k = 0; k < 3; ++k)
        {
            int v = static_cast<int>((packed >> (10 * k)) & 0x3FFu);
            if (v & 0x200)
                v -= 0x400;
            out[k] = v * UNIT_STEP;
        }
    }
    std::uint32_t PackUnit(const std::array<double, 3>& in, std::uint32_t keep)
    {
        const double length = std::sqrt(in[0] * in[0] + in[1] * in[1] + in[2] * in[2]);
        std::uint32_t bits = 0;
        for (int k = 0; k < 3; ++k)
        {
            const double unit = length > 1e-9 ? in[k] / length : 0.0;
            const int v = std::clamp(static_cast<int>(std::lround(unit / UNIT_STEP)), -511, 511);
            bits |= (static_cast<std::uint32_t>(v) & 0x3FFu) << (10 * k);
        }
        return bits | (keep & 0xC0000000u);
    }

    // a part's vertices (32 bytes each: position, binormal sign, colour, texture coordinates, normal, tangent) put
    // where the joined model has them
    std::vector<std::uint8_t> MovedVertices(const void* verts, int count, const Part& part)
    {
        std::vector<std::uint8_t> bytes(32u * static_cast<std::size_t>(count));
        std::memcpy(bytes.data(), verts, bytes.size());
        for (int i = 0; i < count; ++i)
        {
            auto* vertex = bytes.data() + 32u * static_cast<std::size_t>(i);
            float position[3];
            std::memcpy(position, vertex, 12);
            const auto moved = Rotate(part.turn, {position[0], position[1], position[2]});
            for (int k = 0; k < 3; ++k)
                position[k] = static_cast<float>(moved[k] + part.shift[k]);
            std::memcpy(vertex, position, 12);
            for (const std::size_t at : {24u, 28u})
            {
                std::uint32_t packed;
                std::memcpy(&packed, vertex + at, 4);
                std::array<double, 3> unit;
                UnpackUnit(packed, unit);
                packed = PackUnit(Rotate(part.turn, unit), packed);
                std::memcpy(vertex + at, &packed, 4);
            }
        }
        return bytes;
    }

    // The level of detail of a joined part that goes with the body's level l of n (the far one with the far one)
    int PartLevel(const XModel& part, int l, int n)
    {
        return l >= n - 1 ? part.numLods - 1 : std::min<int>(l, part.numLods - 1);
    }

    // --face-weights with a head joined on a body (a civilian's: the game holds the head on the body as a model of its
    // own, with the face's bones under its j_head): the face's bones the body hasn't are added to the source's, standing
    // where the head's base pose has them once the head is put where the body has it (as its vertices are, MovedVertices),
    // so the rebuilt skeleton has them where the head's mesh was made for, and keeps their weights (see Rebuild)
    void AddFaceBonesOfParts(const Zone& zone, Skeleton& source, const std::vector<const XModel*>& extras)
    {
        std::map<std::string, int> byName;
        for (std::size_t i = 0; i < source.bones.size(); ++i)
            byName.emplace(source.bones[i].name, static_cast<int>(i));
        for (const auto* extra : extras)
        {
            const auto part = ReadSkeleton(zone, *extra);
            const auto& root = part.bones[0];
            const auto rootAt = byName.find(root.name);
            if (rootAt == byName.end())
                continue;  // (WriteModel says so)
            const auto& there = source.bones[rootAt->second].base;
            const Quat inBody = Normalized({there.quat.v[0], there.quat.v[1], there.quat.v[2], there.quat.v[3]});
            const Quat inPart = Normalized({root.base.quat.v[0], root.base.quat.v[1], root.base.quat.v[2], root.base.quat.v[3]});
            const Quat turn = Multiply(inBody, Conjugate(inPart));
            const auto partAt = Rotate(turn, {root.base.trans.v[0], root.base.trans.v[1], root.base.trans.v[2]});
            std::array<double, 3> shift{};
            for (int k = 0; k < 3; ++k)
                shift[k] = there.trans.v[k] - partAt[k];
            std::size_t added = 0;
            for (const auto& bone : part.bones)
            {
                if (bone.parent < 0 || !IsFaceBone(bone.name) || byName.contains(bone.name))
                    continue;
                const auto parent = byName.find(part.bones[bone.parent].name);
                if (parent == byName.end())
                    continue;
                Bone face = bone;
                face.parent = parent->second;
                const Quat turned = Normalized(
                    Multiply(turn, Normalized({bone.base.quat.v[0], bone.base.quat.v[1], bone.base.quat.v[2], bone.base.quat.v[3]})));
                face.base.quat.v[0] = static_cast<float>(turned.x);
                face.base.quat.v[1] = static_cast<float>(turned.y);
                face.base.quat.v[2] = static_cast<float>(turned.z);
                face.base.quat.v[3] = static_cast<float>(turned.w);
                const auto at = Rotate(turn, {bone.base.trans.v[0], bone.base.trans.v[1], bone.base.trans.v[2]});
                for (int k = 0; k < 3; ++k)
                    face.base.trans.v[k] = static_cast<float>(at[k] + shift[k]);
                byName.emplace(face.name, static_cast<int>(source.bones.size()));
                source.bones.push_back(std::move(face));
                ++added;
            }
            std::fprintf(stderr, "%s: %zu of its face bones the body hasn't are added to the skeleton\n", extra->name, added);
        }
    }

    void WriteModel(const Zone& zone, const XModel& model, const Skeleton& donor,
                    const std::vector<const XModel*>& extras = {}, const std::string& outName = "")
    {
        const std::string label = outName.empty() ? std::string(model.name) : outName;
        auto source = ReadSkeleton(zone, model);
        if (faceWeights && !extras.empty())
            AddFaceBonesOfParts(zone, source, extras);
        std::vector<int> map;
        const auto skeleton = Rebuild(donor, source, map);
        if (skeleton.bones.size() > 160)
        {
            std::fprintf(stderr, "%s: %zu bones, the game has 160 at most\n", model.name, skeleton.bones.size());
            std::exit(2);
        }
        // The bones the source has and the donor hasn't (the extra face rig) are in no multiplayer animation, and the game
        // doesn't pose them (the face fell apart): what is weighted to one is weighted to its closest bone the donor has,
        // which moves rigidly with it (the bone stays in the skeleton, unused)
        auto skin = map;
        for (std::size_t i = 0; i < skin.size(); ++i)
        {
            int bone = skin[i];
            // (--face-weights: a face bone keeps its own, the face animations move it: see IsFaceBone)
            if (faceWeights && IsFaceBone(source.bones[i].name))
                continue;
            while (bone >= static_cast<int>(donor.bones.size()))
                bone = skeleton.bones[bone].parent;
            // (the face's bones the donor has are no better off: its animations don't pose them either, the eyes
            // were buried in the head: the whole face, from j_head down, follows j_head; but for the eyeballs and the
            // lids, which T6iris poses itself, as the eyes turn and blink; --face-weights, above, keeps them all)
            const auto& own = skeleton.bones[bone].name;
            const bool posed = own == "j_eyeball_le" || own == "j_eyeball_ri" || own == "j_eye_lid_top_le" ||
                               own == "j_eye_lid_top_ri" || own == "j_eye_lid_bot_le" || own == "j_eye_lid_bot_ri";
            for (int up = bone, steps = 0; !posed && up >= 0 && steps < 64; up = skeleton.bones[up].parent, ++steps)
                if (up != bone && skeleton.bones[up].name == "j_head")
                {
                    bone = up;
                    break;
                }
            if (bone != skin[i])
                std::fprintf(stderr, "%s: weights of %s go to %s\n", model.name, source.bones[i].name.c_str(),
                             skeleton.bones[bone].name.c_str());
            skin[i] = bone;
        }
        // What is joined on (see Part): its bones are the body's of the same name, or where the body has none the nearest of
        // its parents the body has; the face's, from j_head down, follow j_head as the body's own do, but for the eyes and
        // the lids that T6iris poses (--face-weights keeps them all)
        std::vector<Part> parts;
        for (const auto* extra : extras)
        {
            Part part;
            part.model = extra;
            part.source = ReadSkeleton(zone, *extra);
            std::map<std::string, int> byName;
            for (std::size_t i = 0; i < skeleton.bones.size(); ++i)
                byName.emplace(skeleton.bones[i].name, static_cast<int>(i));
            part.skin.assign(part.source.bones.size(), -1);
            for (std::size_t i = 0; i < part.source.bones.size(); ++i)
            {
                int bone = -1;
                int at = static_cast<int>(i);
                for (int steps = 0; at >= 0 && steps < 64; at = part.source.bones[at].parent, ++steps)
                    if (const auto found = byName.find(part.source.bones[at].name); found != byName.end())
                    {
                        bone = found->second;
                        break;
                    }
                if (bone < 0)
                {
                    std::fprintf(stderr, "%s: joined %s: bone %s has none of the body's to go to\n", label.c_str(),
                                 extra->name, part.source.bones[i].name.c_str());
                    std::exit(2);
                }
                while (bone >= static_cast<int>(donor.bones.size()))
                    bone = skeleton.bones[bone].parent;
                if (!(faceWeights && IsFaceBone(part.source.bones[i].name)))
                {
                    const auto& own = skeleton.bones[bone].name;
                    const bool posed = own == "j_eyeball_le" || own == "j_eyeball_ri" || own == "j_eye_lid_top_le" ||
                                       own == "j_eye_lid_top_ri" || own == "j_eye_lid_bot_le" || own == "j_eye_lid_bot_ri";
                    for (int up = bone, steps = 0; !posed && up >= 0 && steps < 64; up = skeleton.bones[up].parent, ++steps)
                        if (up != bone && skeleton.bones[up].name == "j_head")
                        {
                            bone = up;
                            break;
                        }
                }
                part.skin[i] = bone;
            }
            // its root bone lies where the body's bone of that name does: that place, less where the root is in its model
            const auto& root = part.source.bones[0];
            const auto rootAt = byName.find(root.name);
            if (rootAt == byName.end())
            {
                std::fprintf(stderr, "%s: joined %s: its root bone %s isn't one of the body's\n", label.c_str(),
                             extra->name, root.name.c_str());
                std::exit(2);
            }
            const auto& there = skeleton.bones[rootAt->second].base;
            const Quat inBody = Normalized({there.quat.v[0], there.quat.v[1], there.quat.v[2], there.quat.v[3]});
            const Quat inPart = Normalized({root.base.quat.v[0], root.base.quat.v[1], root.base.quat.v[2], root.base.quat.v[3]});
            part.turn = Multiply(inBody, Conjugate(inPart));
            const auto partAt = Rotate(part.turn, {root.base.trans.v[0], root.base.trans.v[1], root.base.trans.v[2]});
            for (int k = 0; k < 3; ++k)
                part.shift[k] = there.trans.v[k] - partAt[k];
            std::fprintf(stderr, "%s: joined %s on its %s (%zu bones' weights go to the body's)\n", label.c_str(),
                         extra->name, root.name.c_str(), part.source.bones.size());
            parts.push_back(std::move(part));
        }

        // The crown of a bare head: the multiplayer people's heads are bald in their picture (the hair is the black of the
        // image's margin, which the crown's triangles reach at the edges), so the skinned head's triangles above a hairline
        // (from the eyes up, lower at the back) are written as a surface of their own, of a material T6iris draws dark.
        // Each level of detail has its heads split; the surfaces are written in that order
        struct Out
        {
            int source = 0;
            int part = 0;  // 0 whole, 1 a head without its crown, 2 its crown
            std::vector<std::uint16_t> tris;
            // a crown is bald skin: all its vertices take the texture coordinates of a point of the forehead (the
            // picture's own coordinates there are the hair painted or the black of the margin)
            std::uint32_t foreheadUv = 0;
            bool hasForehead = false;
            int owner = 0;  // 0 the body's own, else the part (from 1) the surface is of
        };
        std::vector<Out> outs;
        std::uint16_t lodCounts[4]{}, lodStarts[4]{};
        bool tiled = true;
        {
            const auto nameOf = [&](int s) -> std::string {
                const Material* m = Resolved(model.materialHandles[s]);
                return m && m->info.name ? m->info.name : "";
            };
            float eyeZ = 0.0f;
            bool eyes = false;
            for (int s = 0; s < model.numsurfs && !eyes; ++s)
            {
                const auto name = nameOf(s);
                if ((name.find("iris") != std::string::npos || name.find("cornea") != std::string::npos) &&
                    model.surfs[s].verts0 && model.surfs[s].vertCount)
                {
                    const auto* v = reinterpret_cast<const std::uint8_t*>(model.surfs[s].verts0);
                    double sum = 0;
                    for (int i = 0; i < model.surfs[s].vertCount; ++i)
                    {
                        float p[3];
                        std::memcpy(p, v + 32u * i, 12);
                        sum += p[2];
                    }
                    eyeZ = static_cast<float>(sum / model.surfs[s].vertCount);
                    eyes = true;
                }
            }
            int next = 0;
            for (int l = 0; l < model.numLods && tiled; ++l)
                if (model.lodInfo[l].surfIndex != next)
                    tiled = false;
                else
                    next += model.lodInfo[l].numsurfs;
            tiled = tiled && next == model.numsurfs;
            const auto smooth = [](float t) {
                t = std::clamp((t - 0.30f) / 0.50f, 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            };
            if (!tiled && !parts.empty())
            {
                std::fprintf(stderr, "%s: its surfaces aren't in order of their levels of detail, so nothing is joined on\n",
                             label.c_str());
                std::exit(2);
            }
            for (const auto& part : parts)
            {
                int expect = 0;
                for (int l = 0; l < part.model->numLods; ++l)
                {
                    if (part.model->lodInfo[l].surfIndex != expect)
                    {
                        std::fprintf(stderr, "%s: joined %s: its surfaces aren't in order of their levels\n", label.c_str(),
                                     part.model->name);
                        std::exit(2);
                    }
                    expect += part.model->lodInfo[l].numsurfs;
                }
            }
            const int levels = tiled ? model.numLods : 0;
            for (int l = 0; l < levels; ++l)
            {
                lodStarts[l] = static_cast<std::uint16_t>(outs.size());
                for (int k = 0; k < model.lodInfo[l].numsurfs; ++k)
                {
                    const int s = model.lodInfo[l].surfIndex + k;
                    const XSurface& surface = model.surfs[s];
                    const auto name = nameOf(s);
                    const bool head = !wholeHeads && eyes && name.find("head") != std::string::npos &&
                                      name.find("gear") == std::string::npos && surface.vertInfo.vertsBlend != nullptr &&
                                      surface.vertListCount == 0 && surface.verts0 && surface.triIndices &&
                                      surface.vertCount > 100;
                    std::vector<std::uint16_t> crown, rest;
                    if (head)
                    {
                        const auto* bytes = reinterpret_cast<const std::uint8_t*>(surface.verts0);
                        std::vector<std::array<float, 3>> pos(surface.vertCount);
                        float xFront = -1e9f, xBack = 1e9f, zTop = -1e9f;
                        for (int i = 0; i < surface.vertCount; ++i)
                        {
                            std::memcpy(pos[i].data(), bytes + 32u * i, 12);
                            xFront = std::max(xFront, pos[i][0]);
                            xBack = std::min(xBack, pos[i][0]);
                            zTop = std::max(zTop, pos[i][2]);
                        }
                        const float up = zTop - eyeZ;
                        const auto* tris = reinterpret_cast<const std::uint16_t*>(surface.triIndices);
                        for (int t = 0; t < surface.triCount; ++t)
                        {
                            float x = 0, z = 0;
                            bool inside = true;
                            for (int c = 0; c < 3; ++c)
                            {
                                const auto vert = tris[3 * t + c];
                                inside = inside && vert < surface.vertCount;
                                if (vert < surface.vertCount)
                                {
                                    x += pos[vert][0] / 3.0f;
                                    z += pos[vert][2] / 3.0f;
                                }
                            }
                            const float back = std::clamp((xFront - x) / std::max(xFront - xBack, 0.001f), 0.0f, 1.0f);
                            const float front = eyeZ + 0.5f * up, behind = eyeZ - 0.65f * up;
                            const float hairline = front + (behind - front) * smooth(back);
                            auto& into = inside && up > 1.0f && z > hairline ? crown : rest;
                            into.insert(into.end(), tris + 3 * t, tris + 3 * t + 3);
                        }
                    }
                    if (head && !crown.empty() && !rest.empty())
                    {
                        // The forehead: of the vertices the face's triangles use, the one in front, between the brows and
                        // the hairline, nearest the middle across; its texture coordinates are what the crown gets.
                        std::uint32_t foreheadUv = 0;
                        bool haveForehead = false;
                        {
                            const auto* bytes = reinterpret_cast<const std::uint8_t*>(surface.verts0);
                            float xFront = -1e9f, xBack = 1e9f, zTop = -1e9f, yMin = 1e9f, yMax = -1e9f;
                            std::vector<std::array<float, 3>> pos(surface.vertCount);
                            for (int i = 0; i < surface.vertCount; ++i)
                            {
                                std::memcpy(pos[i].data(), bytes + 32u * i, 12);
                                xFront = std::max(xFront, pos[i][0]);
                                xBack = std::min(xBack, pos[i][0]);
                                zTop = std::max(zTop, pos[i][2]);
                                yMin = std::min(yMin, pos[i][1]);
                                yMax = std::max(yMax, pos[i][1]);
                            }
                            const float up = zTop - eyeZ;
                            const float yMid = 0.5f * (yMin + yMax), yWidth = std::max(yMax - yMin, 0.001f);
                            const float zLow = eyeZ + 0.15f * up, zHigh = eyeZ + 0.42f * up, zMid = 0.5f * (zLow + zHigh);
                            const float xLeast = xFront - 0.30f * (xFront - xBack);
                            std::vector<bool> used(surface.vertCount, false);
                            for (const auto vert : rest)
                                if (vert < surface.vertCount)
                                    used[vert] = true;
                            float best = 1e9f;
                            for (int i = 0; i < surface.vertCount; ++i)
                            {
                                if (!used[i] || pos[i][0] < xLeast || pos[i][2] < zLow || pos[i][2] > zHigh)
                                    continue;
                                const float score = std::fabs(pos[i][1] - yMid) / yWidth + std::fabs(pos[i][2] - zMid) / up;
                                if (score < best)
                                {
                                    best = score;
                                    std::memcpy(&foreheadUv, bytes + 32u * i + 20, 4);
                                    haveForehead = true;
                                }
                            }
                        }
                        outs.push_back({s, 1, std::move(rest)});
                        outs.push_back({s, 2, std::move(crown), foreheadUv, haveForehead});
                    }
                    else
                        outs.push_back({s, 0, {}});
                }
                // (what is joined on: its surfaces of the level that goes with this one)
                for (std::size_t p = 0; p < parts.size(); ++p)
                {
                    const auto& extra = *parts[p].model;
                    const int level = PartLevel(extra, l, model.numLods);
                    for (int k = 0; k < extra.lodInfo[level].numsurfs; ++k)
                    {
                        Out joined;
                        joined.source = extra.lodInfo[level].surfIndex + k;
                        joined.owner = static_cast<int>(p) + 1;
                        outs.push_back(std::move(joined));
                    }
                }
                lodCounts[l] = static_cast<std::uint16_t>(outs.size() - lodStarts[l]);
            }
            if (!tiled)
                for (int s = 0; s < model.numsurfs; ++s)
                    outs.push_back({s, 0, {}});
            if (outs.size() > 255)
            {
                std::fprintf(stderr, "%s: %zu surfaces in all, the game has 255 at most\n", model.name, outs.size());
                std::exit(2);
            }
        }

        const auto tiledLod = [&](int l) { return tiled && l < model.numLods; };
        PutString(label);
        Put(static_cast<std::uint8_t>(skeleton.bones.size()));
        Put(static_cast<std::uint8_t>(skeleton.roots));
        Put(static_cast<decltype(model.numsurfs)>(outs.size()));
        Put(static_cast<std::uint8_t>(model.lodRampType));
        Put(model.numLods);
        Put(model.collLod);
        Put(model.radius);
        PutBytes(&model.mins, 12);
        PutBytes(&model.maxs, 12);
        Put(model.flags);
        Put(static_cast<std::uint32_t>(model.contents));
        PutBytes(&model.lightingOriginOffset, 12);
        Put(model.lightingOriginRange);

        for (const auto& bone : skeleton.bones)
            PutString(bone.name);
        for (std::size_t b = skeleton.roots; b < skeleton.bones.size(); ++b)
        {
            const auto& bone = skeleton.bones[b];
            Put(static_cast<std::uint8_t>(b - bone.parent));
            PutBytes(bone.quat.v, 8);
            PutBytes(bone.trans, 12);
        }
        for (const auto& bone : skeleton.bones)
        {
            PutBytes(&bone.base, sizeof(DObjAnimMat));
            Put(bone.classification);
        }
        for (const auto& bone : skeleton.bones)
        {
            PutBytes(&bone.info, 10 * 4);
            Put(static_cast<std::uint8_t>(bone.info.collmap));
        }

        for (int l = 0; l < 4; ++l)
        {
            XModelLodInfo lod{};
            if (l < model.numLods)
                lod = model.lodInfo[l];
            unsigned bits[5];
            RemapPartBits(lod.partBits, bits, skin);
            if (l < model.numLods)
                for (const auto& part : parts)
                {
                    unsigned more[5];
                    RemapPartBits(part.model->lodInfo[PartLevel(*part.model, l, model.numLods)].partBits, more, part.skin);
                    for (int w = 0; w < 5; ++w)
                        bits[w] |= more[w];
                }
            Put(lod.dist);
            // (the split heads make a level's surfaces more)
            Put(tiledLod(l) ? lodCounts[l] : lod.numsurfs);
            Put(tiledLod(l) ? lodStarts[l] : lod.surfIndex);
            PutBytes(bits, sizeof(bits));
        }

        std::vector<std::pair<const Material*, std::string>> materials;
        for (const auto& out : outs)
        {
            const int s = out.source;
            const XModel& owner = out.owner ? *parts[out.owner - 1].model : model;
            const std::vector<int>& ownerSkin = out.owner ? parts[out.owner - 1].skin : skin;
            const XSurface& surface = owner.surfs[s];
            if (!surface.verts0)
            {
                std::fprintf(stderr, "%s: surface %d has no vertices in the zone (flags %x)\n", model.name, s,
                             static_cast<unsigned>(surface.flags));
                std::exit(2);
            }
            // A skinned surface the game's world techsets can't draw (the face-hair cards have the character's hair
            // techset, and the multiplayer game's stand-in for it is a world one, which draws rigid surfaces only): all of
            // its vertices already follow j_head (see "skin"), so it is written as one rigid list on that bone
            const Material* surfaceMaterial = Resolved(owner.materialHandles[s]);
            const bool asRigid = surface.vertInfo.vertsBlend != nullptr && surfaceMaterial &&
                                 surfaceMaterial->techniqueSet && surfaceMaterial->techniqueSet->name &&
                                 std::strstr(surfaceMaterial->techniqueSet->name, "hair") != nullptr;
            int headBone = -1;
            for (std::size_t b = 0; asRigid && b < skeleton.bones.size(); ++b)
                if (skeleton.bones[b].name == "j_head")
                    headBone = static_cast<int>(b);
            if (asRigid && headBone < 0)
            {
                std::fprintf(stderr, "%s: no j_head for surface %d\n", model.name, s);
                std::exit(2);
            }
            Put(surface.tileMode);
            Put(static_cast<std::uint8_t>(asRigid ? 1 : surface.vertListCount));
            Put(static_cast<std::uint16_t>(asRigid ? 0 : surface.flags));
            Put(surface.vertCount);
            const std::uint16_t* triList = out.part ? out.tris.data() : reinterpret_cast<const std::uint16_t*>(surface.triIndices);
            const auto triTotal = static_cast<std::uint16_t>(out.part ? out.tris.size() / 3 : surface.triCount);
            Put(triTotal);
            Put(surface.baseVertIndex);
            unsigned bits[5];
            RemapPartBits(surface.partBits, bits, ownerSkin);
            // (a surface written rigid on j_head needs that bone worked out, which its bits may not have where its
            // weights were on the face's bones: --face-weights)
            if (asRigid)
                bits[headBone / 32] |= 1u << (31 - headBone % 32);
            PutBytes(bits, sizeof(bits));
            const std::int16_t noCounts[4] = {0, 0, 0, 0};
            PutBytes(asRigid ? noCounts : surface.vertInfo.vertCount, 8);
            const bool blend = !asRigid && surface.vertInfo.vertsBlend != nullptr;
            const bool tension = !asRigid && surface.vertInfo.tensionData != nullptr;
            Put(static_cast<std::uint8_t>(blend));
            Put(static_cast<std::uint8_t>(tension));
            if (out.part == 2 && out.hasForehead)
            {
                // (the crown's vertices all look at one point of the forehead: its picture is skin all over)
                std::vector<std::uint8_t> bald(32u * surface.vertCount);
                std::memcpy(bald.data(), surface.verts0, bald.size());
                for (int i = 0; i < surface.vertCount; ++i)
                    std::memcpy(bald.data() + 32u * i + 20, &out.foreheadUv, 4);
                PutBytes(bald.data(), bald.size());
            }
            else if (out.owner)
            {
                const auto moved = MovedVertices(surface.verts0, surface.vertCount, parts[out.owner - 1]);
                PutBytes(moved.data(), moved.size());
            }
            else
                PutBytes(surface.verts0, 32u * surface.vertCount);
            PutBytes(triList, 6u * triTotal);
            if (asRigid)
            {
                Put(static_cast<std::uint16_t>(headBone * 64));
                Put(surface.vertCount);
                Put(static_cast<std::uint16_t>(0));
                Put(surface.triCount);
                std::fprintf(stderr, "%s: surface %d (%s) is rigid on j_head now\n", model.name, s,
                             surfaceMaterial->info.name);
            }
            for (int v = 0; !asRigid && v < surface.vertListCount; ++v)
            {
                const auto& list = surface.vertList[v];
                Put(Remap16(list.boneOffset, ownerSkin, skeleton, source));
                Put(list.vertCount);
                Put(list.triOffset);
                Put(list.triCount);
            }
            if (blend)
            {
                const auto* v = surface.vertInfo.vertsBlend;
                std::size_t at = 0;
                for (int count = 0; count < 4; ++count)
                {
                    // (n bones: the offsets of the first, the second and its weight, ...: 1, 3, 5, 7 values)
                    for (int vert = 0; vert < surface.vertInfo.vertCount[count]; ++vert)
                    {
                        Put(Remap16(v[at], ownerSkin, skeleton, source));
                        for (int extra = 1; extra <= count; ++extra)
                        {
                            Put(Remap16(v[at + extra * 2 - 1], ownerSkin, skeleton, source));
                            Put(v[at + extra * 2]);
                        }
                        at += 1 + count * 2;
                    }
                }
            }
            if (tension)
            {
                const int total = surface.vertInfo.vertCount[0] + surface.vertInfo.vertCount[1] +
                                  surface.vertInfo.vertCount[2] + surface.vertInfo.vertCount[3];
                PutBytes(surface.vertInfo.tensionData, 4u * total);
            }
            const Material* material = Resolved(owner.materialHandles[s]);
            const std::string writtenName =
                material ? MaterialName(material->info.name) + (out.part == 2 ? "__crown" : "") : "";
            PutString(writtenName);
            Put(owner.himipInvSqRadii ? owner.himipInvSqRadii[s] : 0.0f);
            if (material)
                materials.emplace_back(material, writtenName);
            if (material && std::getenv("T6_MATDIAG2"))
            {
                std::fprintf(stderr, "SURF %s %d %s :", model.name, s, writtenName.c_str());
                for (int t = 0; t < material->textureCount; ++t)
                    std::fprintf(stderr, " %s", material->textureTable[t].image && material->textureTable[t].image->name
                                                    ? material->textureTable[t].image->name
                                                    : "-");
                std::fprintf(stderr, "\n");
            }
        }

        std::vector<std::pair<const Material*, std::string>> toWrite;
        for (const auto& [material, name] : materials)
            if (writtenMaterials.insert(name).second)
                toWrite.emplace_back(material, name);
        Put(static_cast<std::uint32_t>(toWrite.size()));
        for (const auto& [material, name] : toWrite)
            WriteMaterial(*material, &name);
        std::vector<const GfxImage*> images;
        for (const auto& [material, name] : toWrite)
            for (int t = 0; t < material->textureCount; ++t)
                if (const auto* image = material->textureTable[t].image;
                    image && image->name && writtenImages.insert(image->name).second)
                    images.push_back(image);
        Put(static_cast<std::uint32_t>(images.size()));
        for (const auto* image : images)
        {
            const auto before = out.size();
            WriteImage(*image);
            (void)before;
        }
        std::printf("%s: %zu bones (%zu of the donor's + %zu more), %zu surfaces, %zu materials\n", label.c_str(),
                    skeleton.bones.size(), donor.bones.size(), skeleton.bones.size() - donor.bones.size(), outs.size(),
                    toWrite.size());
    }
}  // namespace

int main(int argc, char** argv)
{
    if (argc < 7)
    {
        std::fprintf(stderr, "usage: t6xmodelpack out.bin donor.ff donorModel source.ff ipak[,ipak...] sourceModel...\n");
        return 1;
    }
    auto donorZone = ZoneLoading::LoadZone(argv[2], std::nullopt);
    if (!donorZone)
    {
        std::cerr << argv[2] << ": " << donorZone.error() << "\n";
        return 1;
    }
    const auto* donorModel = FindModel(**donorZone, argv[3]);
    if (!donorModel)
    {
        std::fprintf(stderr, "%s isn't in %s\n", argv[3], argv[2]);
        return 1;
    }
    const auto donor = ReadSkeleton(**donorZone, *donorModel);
    {
        const std::string list = argv[5];
        for (std::size_t start = 0; start < list.size();)
        {
            const auto end = std::min(list.find(',', start), list.size());
            const auto path = list.substr(start, end - start);
            start = end + 1;
            if (path.empty())
                continue;
            auto stream = std::make_unique<std::ifstream>(path, std::ios::binary);
            auto ipak = IIPak::Create(path, std::move(stream));
            if (!ipak || !ipak->Initialize())
            {
                std::fprintf(stderr, "%s isn't an ipak the tool reads\n", path.c_str());
                return 1;
            }
            ipaks.push_back(std::move(ipak));
        }
    }

    // (the models are in one zone or more: "source.ff" and the models of it, then "--zone other.ff" and its models, ...)
    // A model is "body", or "body+head+hat=name": the body with the others (of its zone) joined on, written as name.
    // --whole-heads and --face-weights hold for the models after them (--no-whole-heads, --no-face-weights end them)
    struct Item
    {
        std::string body;
        std::vector<std::string> joined;
        std::string name;
        bool wholeHeads = false;
        bool faceWeights = false;
    };
    struct Group
    {
        std::string zone;
        std::vector<Item> models;
    };
    std::vector<Group> groups{{argv[4], {}}};
    bool nowWholeHeads = false, nowFaceWeights = false;
    for (int a = 6; a < argc; ++a)
    {
        const std::string arg = argv[a];
        if (arg == "--zone" && a + 1 < argc)
            groups.push_back({argv[++a], {}});
        else if (arg == "--refs" && a + 1 < argc)
        {
            // (the zones that define the materials a gump zone's models only name: see Resolved)
            const std::string list = argv[++a];
            for (std::size_t start = 0; start < list.size();)
            {
                const auto end = std::min(list.find(',', start), list.size());
                const auto path = list.substr(start, end - start);
                start = end + 1;
                if (path.empty())
                    continue;
                auto refZone = ZoneLoading::LoadZone(path, std::nullopt);
                if (!refZone)
                {
                    std::cerr << path << ": " << refZone.error() << "\n";
                    return 1;
                }
                for (const auto* asset : (*refZone)->m_pools.PoolAssets<AssetMaterial>())
                {
                    const Material* material = asset->Asset();
                    if (material && material->info.name && material->info.name[0] != ',')
                        refMaterials.emplace(material->info.name, material);
                }
                refZones.push_back(std::move(*refZone));
            }
        }
        else if (arg == "--whole-heads")
            nowWholeHeads = true;
        else if (arg == "--face-weights")
            nowFaceWeights = true;
        else if (arg == "--no-whole-heads")
            nowWholeHeads = false;
        else if (arg == "--no-face-weights")
            nowFaceWeights = false;
        else
        {
            Item item;
            item.wholeHeads = nowWholeHeads;
            item.faceWeights = nowFaceWeights;
            const auto equals = arg.find('=');
            if (equals != std::string::npos)
                item.name = arg.substr(equals + 1);
            const auto names = arg.substr(0, equals);
            for (std::size_t start = 0; start <= names.size();)
            {
                const auto end = std::min(names.find('+', start), names.size());
                (start == 0 ? item.body : item.joined.emplace_back()) = names.substr(start, end - start);
                start = end + 1;
            }
            groups.back().models.push_back(std::move(item));
        }
    }
    std::uint32_t total = 0;
    for (const auto& group : groups)
        total += static_cast<std::uint32_t>(group.models.size());
    PutBytes("IRISXM01", 8);
    Put(total);
    for (const auto& group : groups)
    {
        auto sourceZone = ZoneLoading::LoadZone(group.zone, std::nullopt);
        if (!sourceZone)
        {
            std::cerr << group.zone << ": " << sourceZone.error() << "\n";
            return 1;
        }
        for (const auto& item : group.models)
        {
            const auto* model = FindModel(**sourceZone, item.body.c_str());
            if (!model)
            {
                std::fprintf(stderr, "%s isn't in %s\n", item.body.c_str(), group.zone.c_str());
                return 1;
            }
            std::vector<const XModel*> joined;
            for (const auto& name : item.joined)
            {
                const auto* extra = FindModel(**sourceZone, name.c_str());
                if (!extra)
                {
                    std::fprintf(stderr, "%s isn't in %s\n", name.c_str(), group.zone.c_str());
                    return 1;
                }
                joined.push_back(extra);
            }
            wholeHeads = item.wholeHeads;
            faceWeights = item.faceWeights;
            WriteModel(**sourceZone, *model, donor, joined, item.name);
        }
    }
    std::ofstream file(argv[1], std::ios::binary);
    file.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (!refZones.empty())
    {
        std::printf("%zu material references resolved from the --refs zones, %zu left to the game's own:", refsResolved.size(),
                    refsLeft.size());
        for (const auto& name : refsLeft)
            std::printf(" %s", name.c_str());
        std::printf("\n");
    }
    std::printf("%zu images with their pixels, %zu without; %zu bytes\n", imagesFound, imagesMissing, out.size());
    return 0;
}
