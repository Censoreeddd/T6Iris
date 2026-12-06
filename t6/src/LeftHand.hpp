#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

#include "Components/GripLogic.hpp"

#include "glm/glm.hpp"
#include "glm/gtc/quaternion.hpp"

// The left hand on a gun, for Black Ops 2's actors. The game's players have it: their left hand goes to the gun's grip
// as the weapon file says (ikLeftHandOffset and ikLeftHandRotation, kept for standing and for lying down, and as an
// attachment overrides them). An actor is only an animation on a skeleton, so its hand stayed where the animation has
// it, a few inches back of the grip: on the gun's magazine, the fingers through the receiver. GripLogic (the same as
// Black Ops'; BO2's bodies have the same arms, to the thousandth of an inch) works out how the arm bends to reach the
// grip; this reads the weapon, finds the arm's bones in the body and moves them in the DObj's skeleton, which the game
// leaves as it is put (as PoseFace's bones are).
//
// Nothing here is the game's, so it is tested without it (tests/actors-tests/LeftHandTests.cpp).
namespace IWXMVM::T6::LeftHand
{
    // BO2's weapon assets as OpenAssetTools lays them out on 32 bits: the variant (WeaponVariantDef) and its weapon
    // (WeaponDef), and what an attachment has of its own (WeaponAttachmentUnique)
    constexpr std::size_t VARIANT_IK_OFFSET = 640, VARIANT_IK_ROTATION = 652, VARIANT_USING_PRONE_IK = 664,
                          VARIANT_IK_PRONE_OFFSET = 668, VARIANT_IK_PRONE_ROTATION = 680;
    constexpr std::size_t WEAPDEF_TYPE = 28, WEAPDEF_CLASS = 32, WEAPDEF_OFFHAND_CLASS = 96;
    constexpr std::size_t UNIQUE_OVERRIDE_IK = 348, UNIQUE_OVERRIDE_PRONE_IK = 349, UNIQUE_IK_OFFSET = 352,
                          UNIQUE_IK_ROTATION = 364, UNIQUE_IK_PRONE_OFFSET = 376, UNIQUE_IK_PRONE_ROTATION = 388;
    // how much of each is read
    constexpr std::size_t VARIANT_READ_SIZE = VARIANT_IK_PRONE_ROTATION + 12;
    constexpr std::size_t WEAPDEF_READ_SIZE = WEAPDEF_OFFHAND_CLASS + 4;
    constexpr std::size_t UNIQUE_READ_SIZE = UNIQUE_IK_PRONE_ROTATION + 12;
    // the class of a pistol that fires like a shotgun (weapClass_t), which the grip takes as a pistol
    constexpr std::int32_t WEAPCLASS_PISTOL = 4;
    constexpr std::int32_t WEAPCLASS_PISTOL_SPREAD = 13;

    // what the weapon file says of where the left hand goes, and what the weapon is to the grip
    struct Weapon
    {
        GripLogic::GunGrip standing;
        GripLogic::GunGrip prone;
        GripLogic::GripKind kind = GripLogic::GripKind::Gun;
    };

    template <class T>
    inline T ReadAt(const std::uint8_t* base, std::size_t at)
    {
        T value;
        std::memcpy(&value, base + at, sizeof(T));
        return value;
    }

    inline glm::vec3 ReadVec3(const std::uint8_t* base, std::size_t at)
    {
        const auto x = ReadAt<float>(base, at), y = ReadAt<float>(base, at + 4), z = ReadAt<float>(base, at + 8);
        return {x, y, z};
    }

    // A weapon's grip, from its variant, its WeaponDef and the attachments on it (their WeaponAttachmentUniques). An
    // attachment that overrides the grip (a foregrip, a grenade launcher) takes the variant's place, the first that does
    // for each of the stances.
    inline Weapon ReadWeapon(const std::uint8_t* variant, const std::uint8_t* def,
                             std::span<const std::uint8_t* const> attachments)
    {
        Weapon weapon;
        weapon.standing = {ReadVec3(variant, VARIANT_IK_OFFSET), ReadVec3(variant, VARIANT_IK_ROTATION)};
        // (the file's prone grip is for the guns that say they have one; the others are held as standing)
        if (variant[VARIANT_USING_PRONE_IK] != 0)
            weapon.prone = {ReadVec3(variant, VARIANT_IK_PRONE_OFFSET), ReadVec3(variant, VARIANT_IK_PRONE_ROTATION)};
        bool standing = false, prone = false;
        for (const auto unique : attachments)
        {
            if (!unique)
                continue;
            if (!standing && unique[UNIQUE_OVERRIDE_IK] != 0)
            {
                weapon.standing = {ReadVec3(unique, UNIQUE_IK_OFFSET), ReadVec3(unique, UNIQUE_IK_ROTATION)};
                standing = true;
            }
            if (!prone && unique[UNIQUE_OVERRIDE_PRONE_IK] != 0)
            {
                weapon.prone = {ReadVec3(unique, UNIQUE_IK_PRONE_OFFSET), ReadVec3(unique, UNIQUE_IK_PRONE_ROTATION)};
                prone = true;
            }
        }
        const auto weapClass = ReadAt<std::int32_t>(def, WEAPDEF_CLASS);
        weapon.kind = GripLogic::GetGripKind(ReadAt<std::int32_t>(def, WEAPDEF_TYPE),
                                             weapClass == WEAPCLASS_PISTOL_SPREAD ? WEAPCLASS_PISTOL : weapClass,
                                             ReadAt<std::int32_t>(def, WEAPDEF_OFFHAND_CLASS) != 0);
        return weapon;
    }

    // a bone of the DObj's skeleton (DObjAnimMat): where it is in the model, and how it is turned
    struct SkelBone
    {
        float quat[4];
        float trans[3];
        float transWeight;
    };
    static_assert(sizeof(SkelBone) == 32);

    // which part of the arm a bone moves with
    enum class Part : std::uint8_t
    {
        None,
        Upper,    // j_shoulder_le and what hangs from it, but the forearm
        Forearm,  // j_elbow_le and what hangs from it, but the hand
        Hand,     // j_wrist_le and what hangs from it (its fingers, tag_weapon_left)
        Twist,    // j_wristtwist_le, the forearm's with a turn of its own about the forearm
    };

    // the script strings (their 16 bits) of the bones the grip works on
    struct Names
    {
        std::uint16_t spine = 0;
        std::uint16_t gun = 0;  // tag_weapon_right
        std::uint16_t clavicleLeft = 0, shoulderLeft = 0, elbowLeft = 0, wristLeft = 0, twistLeft = 0;
        std::uint16_t clavicleRight = 0, shoulderRight = 0, elbowRight = 0, wristRight = 0;
    };

    // a model's bones as its XModel keeps them: the script string of each, for each past its roots how far back the bone
    // it hangs from is, and where each is from that one at rest
    struct Body
    {
        std::uint32_t numRootBones = 0;
        std::span<const std::uint16_t> names;   // all of its bones
        std::span<const std::uint8_t> parents;  // those past its roots
        std::span<const glm::vec3> rest;        // all of its bones
    };

    // A body's arm, found once for the DObj. The bones are the body's own (the first model's), so their numbers in the
    // DObj are their numbers in it.
    struct Rig
    {
        std::uint8_t spine = 0, gun = 0;
        std::uint8_t shoulder = 0, elbow = 0, wrist = 0;
        // bodies with other arms than a soldier's: how they rest, and what the bones of each arm hang from
        bool otherArms = false;
        GripLogic::ArmRest leftArm, rightArm;
        std::array<std::uint8_t, 4> leftParents{}, rightParents{};
        // the arm's bones and the part each is of
        std::vector<std::uint8_t> moved;
        std::vector<Part> parts;
        // every bone the grip reads or moves: for the game to work them out before it does
        std::vector<std::uint8_t> asks;
        // what the arm was before the grip moved it and what the grip put the arm's joints to, to tell whether the game
        // has worked the skeleton out again (as it does for a new time) or the film stands and the bones are still the
        // grip's: then they are put back first, so the grip is never put on twice
        bool posed = false;
        std::vector<SkelBone> before;
        std::array<SkelBone, 3> put{};
        // what the last Pose saw (for the log): where the animation has the wrist on the gun's bone, and how much of the
        // grip it made of that
        glm::vec3 wristOnGun{0.0f};
        float weight = 0.0f;
    };

    inline std::optional<Rig> BuildRig(const Body& body, const Names& names)
    {
        const auto count = static_cast<std::uint32_t>(body.names.size());
        if (count == 0 || count > 255 || body.rest.size() < count || body.numRootBones > count ||
            body.parents.size() < count - body.numRootBones)
            return std::nullopt;
        const auto find = [&](std::uint16_t name) -> std::optional<std::uint8_t> {
            if (name == 0)
                return std::nullopt;
            for (std::uint32_t b = 0; b < count; ++b)
                if (body.names[b] == name)
                    return static_cast<std::uint8_t>(b);
            return std::nullopt;
        };
        const auto spine = find(names.spine), gun = find(names.gun);
        const auto left = std::array{find(names.clavicleLeft), find(names.shoulderLeft), find(names.elbowLeft),
                                     find(names.wristLeft)};
        const auto right = std::array{find(names.clavicleRight), find(names.shoulderRight), find(names.elbowRight),
                                      find(names.wristRight)};
        const auto found = [](const auto& bone) { return bone.has_value(); };
        if (!spine || !gun || !std::ranges::all_of(left, found) || !std::ranges::all_of(right, found))
            return std::nullopt;

        Rig rig;
        rig.spine = *spine;
        rig.gun = *gun;
        rig.shoulder = *left[1];
        rig.elbow = *left[2];
        rig.wrist = *left[3];
        const auto rest = [&](const std::array<std::optional<std::uint8_t>, 4>& arm) {
            return GripLogic::ArmRest{body.rest[*arm[0]], body.rest[*arm[1]], body.rest[*arm[2]], body.rest[*arm[3]]};
        };
        rig.leftArm = rest(left);
        rig.rightArm = rest(right);
        rig.otherArms = !GripLogic::IsSoldierArm(rig.leftArm, GripLogic::SOLDIER_LEFT_ARM) ||
                        !GripLogic::IsSoldierArm(rig.rightArm, GripLogic::SOLDIER_RIGHT_ARM);
        rig.leftParents = {*spine, *left[0], *left[1], *left[2]};
        rig.rightParents = {*spine, *right[0], *right[1], *right[2]};

        // the parts of the arm: each bone is of its parent's part, but the ones that start a part
        std::vector<Part> parts(count, Part::None);
        for (std::uint32_t b = 0; b < count; ++b)
        {
            auto part = Part::None;
            if (b >= body.numRootBones)
            {
                const auto parent = static_cast<std::int32_t>(b) - body.parents[b - body.numRootBones];
                if (parent >= 0 && parent < static_cast<std::int32_t>(b))
                    part = parts[parent];
            }
            const auto name = body.names[b];
            part = name == names.shoulderLeft ? Part::Upper
                   : name == names.elbowLeft  ? Part::Forearm
                   : name == names.wristLeft  ? Part::Hand
                   : name == names.twistLeft  ? Part::Twist
                                              : part;
            // (what hangs from the twist bone goes with the forearm)
            parts[b] = part == Part::Twist && name != names.twistLeft ? Part::Forearm : part;
        }
        for (std::uint32_t b = 0; b < count; ++b)
            if (parts[b] != Part::None)
            {
                rig.moved.push_back(static_cast<std::uint8_t>(b));
                rig.parts.push_back(parts[b]);
            }
        if (rig.moved.empty() || parts[rig.shoulder] != Part::Upper || parts[rig.elbow] != Part::Forearm ||
            parts[rig.wrist] != Part::Hand)
            return std::nullopt;

        // what the game works out first: the arm, the gun's bone, what the arm hangs from, and (for other arms) the
        // right arm, which the wrist's shift is worked out from
        rig.asks = {rig.spine, rig.gun};
        for (const auto& bone : left)
            rig.asks.push_back(*bone);
        if (rig.otherArms)
            for (const auto& bone : right)
                rig.asks.push_back(*bone);
        for (const auto bone : rig.moved)
            rig.asks.push_back(bone);
        std::ranges::sort(rig.asks);
        rig.asks.erase(std::ranges::unique(rig.asks).begin(), rig.asks.end());
        return rig;
    }

    // what the grip goes by, as the actor shows it now
    struct Input
    {
        Weapon weapon;
        bool lying = false;     // animations of lying down are most of what it shows (GripLogic::PickGrip)
        float share = 1.0f;     // how much of the grip it shows (GripLogic::GetGripShare)
        float campaign = 0.0f;  // how much of what it shows is made for the AI (GripLogic::GetCampaignShare)
    };

    // whether the grip has anything to do for this weapon on this body: a gun with no grip in its file, on a soldier's
    // arms, is held as the animation holds it
    inline bool IsNeeded(const Rig& rig, const Input& input)
    {
        const auto& grip = GripLogic::PickGrip(input.weapon.standing, input.weapon.prone, input.lying);
        const bool places = input.weapon.kind == GripLogic::GripKind::Gun || input.weapon.kind == GripLogic::GripKind::Pistol;
        return rig.otherArms || !grip.IsZero() || (places && input.campaign > 0.0f);
    }

    // Bends the arm in the skeleton toward the grip (the bones have been worked out, see Rig::asks). False when it left
    // the arm as it was: the hand is not at the gun for the grip to hold it, or the file has no grip.
    inline bool Pose(std::span<SkelBone> skel, Rig& rig, const Input& input)
    {
        for (const auto bone : rig.asks)
            if (bone >= skel.size())
                return false;

        const std::array<std::uint8_t, 3> joints{rig.shoulder, rig.elbow, rig.wrist};
        // (still the grip's own from the last time: the film stands. As the animation had it, put back)
        if (rig.posed)
        {
            bool same = true;
            for (std::size_t i = 0; i < joints.size(); ++i)
                same &= std::memcmp(&skel[joints[i]], &rig.put[i], sizeof(SkelBone)) == 0;
            if (same)
                for (std::size_t i = 0; i < rig.moved.size(); ++i)
                    skel[rig.moved[i]] = rig.before[i];
            rig.posed = false;
        }

        const auto read = [&](std::uint8_t bone) {
            const auto& mat = skel[bone];
            return GripLogic::BonePose{glm::vec3(mat.trans[0], mat.trans[1], mat.trans[2]),
                                       glm::normalize(glm::quat(mat.quat[3], mat.quat[0], mat.quat[1], mat.quat[2]))};
        };
        auto shift = glm::vec3(0.0f);
        if (rig.otherArms)
        {
            const auto parents = [&](const std::array<std::uint8_t, 4>& bones) {
                return GripLogic::ArmParents{read(bones[0]).rotation, read(bones[1]).rotation, read(bones[2]).rotation,
                                             read(bones[3]).rotation};
            };
            shift = GripLogic::GetWristShift(rig.leftArm, parents(rig.leftParents), rig.rightArm,
                                             parents(rig.rightParents));
        }
        const auto& grip = GripLogic::PickGrip(input.weapon.standing, input.weapon.prone, input.lying);
        const auto gun = read(rig.gun), wrist = read(rig.wrist);
        rig.wristOnGun = glm::inverse(gun.rotation) * (wrist.position + shift - gun.position);
        const auto move = GripLogic::Solve(read(rig.shoulder), read(rig.elbow), wrist, gun, grip, input.weapon.kind,
                                           shift, input.share, input.campaign);
        rig.weight = move ? move->weight : 0.0f;
        if (!move)
            return false;

        rig.before.resize(rig.moved.size());
        const auto twist = glm::angleAxis(glm::radians(move->twist), glm::vec3(1, 0, 0));
        for (std::size_t i = 0; i < rig.moved.size(); ++i)
        {
            const auto part = rig.parts[i];
            const auto& by = part == Part::Upper  ? move->upper
                             : part == Part::Hand ? move->hand
                                                  : move->forearm;
            auto& mat = skel[rig.moved[i]];
            rig.before[i] = mat;
            const auto position = GripLogic::Move(by, glm::vec3(mat.trans[0], mat.trans[1], mat.trans[2]));
            // (the length of a blended rotation stays, which transWeight goes by)
            auto rotation = by.turn * glm::quat(mat.quat[3], mat.quat[0], mat.quat[1], mat.quat[2]);
            if (part == Part::Twist)
                rotation *= twist;
            mat.trans[0] = position.x;
            mat.trans[1] = position.y;
            mat.trans[2] = position.z;
            mat.quat[0] = rotation.x;
            mat.quat[1] = rotation.y;
            mat.quat[2] = rotation.z;
            mat.quat[3] = rotation.w;
        }
        for (std::size_t i = 0; i < joints.size(); ++i)
            rig.put[i] = skel[joints[i]];
        rig.posed = true;
        return true;
    }
}  // namespace IWXMVM::T6::LeftHand
