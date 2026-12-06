#include "StdInclude.hpp"
#include "Test.hpp"

#include "../../t6/src/LeftHand.hpp"

using namespace IWXMVM;
using namespace IWXMVM::T6::LeftHand;
using GripLogic::BonePose;
using GripLogic::GripKind;

// The left hand on a Black Ops 2 actor's gun (t6/src/LeftHand.hpp): the weapon file's grip read at BO2's offsets, the
// arm found in a body's bones as the game keeps them, and the bones moved in the skeleton. The arm is the real one's:
// a soldier's, as the game's players and the actors' MP bodies have it.

namespace
{
    // the body's left arm and what is around it, in the order the game keeps bones: a root, then each after what it
    // hangs from
    struct Bone
    {
        const char* name;
        const char* parent;
    };
    constexpr std::array<Bone, 18> BODY{{
        {"tag_origin", nullptr},
        {"j_spine4", "tag_origin"},
        {"j_clavicle_le", "j_spine4"},
        {"j_shoulder_le", "j_clavicle_le"},
        {"j_elbow_bulge_le", "j_shoulder_le"},
        {"j_elbow_le", "j_shoulder_le"},
        {"j_wrist_le", "j_elbow_le"},
        {"j_index_le_1", "j_wrist_le"},
        {"j_index_le_2", "j_index_le_1"},
        {"tag_weapon_left", "j_wrist_le"},
        {"j_wristtwist_le", "j_elbow_le"},
        {"j_shouldertwist_le", "j_shoulder_le"},
        {"j_shoulderraise_le", "j_spine4"},
        {"j_clavicle_ri", "j_spine4"},
        {"j_shoulder_ri", "j_clavicle_ri"},
        {"j_elbow_ri", "j_shoulder_ri"},
        {"j_wrist_ri", "j_elbow_ri"},
        {"tag_weapon_right", "j_wrist_ri"},
    }};

    std::uint16_t IdOf(const char* name)
    {
        for (std::size_t i = 0; i < BODY.size(); ++i)
            if (std::string_view(BODY[i].name) == name)
                return static_cast<std::uint16_t>(500 + i);
        return 0;
    }

    int IndexOf(const char* name)
    {
        for (std::size_t i = 0; i < BODY.size(); ++i)
            if (std::string_view(BODY[i].name) == name)
                return static_cast<int>(i);
        return -1;
    }

    Names BodyNames()
    {
        return {.spine = IdOf("j_spine4"),
                .gun = IdOf("tag_weapon_right"),
                .clavicleLeft = IdOf("j_clavicle_le"),
                .shoulderLeft = IdOf("j_shoulder_le"),
                .elbowLeft = IdOf("j_elbow_le"),
                .wristLeft = IdOf("j_wrist_le"),
                .twistLeft = IdOf("j_wristtwist_le"),
                .clavicleRight = IdOf("j_clavicle_ri"),
                .shoulderRight = IdOf("j_shoulder_ri"),
                .elbowRight = IdOf("j_elbow_ri"),
                .wristRight = IdOf("j_wrist_ri")};
    }

    struct Model
    {
        std::vector<std::uint16_t> names;
        std::vector<std::uint8_t> parents;
        std::vector<glm::vec3> rest;
        Body body() const
        {
            return {1, names, parents, rest};
        }
    };

    Model MakeBody(bool soldier = true)
    {
        Model model;
        for (std::size_t i = 0; i < BODY.size(); ++i)
        {
            model.names.push_back(IdOf(BODY[i].name));
            model.rest.emplace_back(0.0f);
            if (BODY[i].parent)
                model.parents.push_back(static_cast<std::uint8_t>(i - IndexOf(BODY[i].parent)));
        }
        const auto arm = [&](const char* clavicle, const char* shoulder, const char* elbow, const char* wrist,
                             const GripLogic::ArmRest& rest) {
            model.rest[IndexOf(clavicle)] = rest.clavicle;
            model.rest[IndexOf(shoulder)] = rest.shoulder;
            model.rest[IndexOf(elbow)] = rest.elbow;
            model.rest[IndexOf(wrist)] = rest.wrist;
        };
        arm("j_clavicle_le", "j_shoulder_le", "j_elbow_le", "j_wrist_le", GripLogic::SOLDIER_LEFT_ARM);
        auto right = GripLogic::SOLDIER_RIGHT_ARM;
        if (!soldier)
            right.wrist.x *= 0.8f;  // shorter forearms
        arm("j_clavicle_ri", "j_shoulder_ri", "j_elbow_ri", "j_wrist_ri", right);
        return model;
    }

    // a real arm holding a rifle, on tag_weapon_right (the gun's own bone is the model here; see GripTests)
    const glm::vec3 SHOULDER(-17.42f, 12.23f, -0.15f);
    const glm::vec3 ELBOW(-9.41f, 10.0f, -8.45f);
    const glm::vec3 WRIST(-4.41f, 2.24f, -4.16f);

    glm::quat WristTurn()
    {
        const auto x = glm::normalize(glm::vec3(0.171f, -0.928f, 0.33f));
        const auto second = glm::vec3(-0.864f, 0.02f, 0.504f);
        const auto y = glm::normalize(second - x * glm::dot(second, x));
        return glm::normalize(glm::quat_cast(glm::mat3(x, y, glm::cross(x, y))));
    }

    void Put(SkelBone& bone, const glm::vec3& at, const glm::quat& turn)
    {
        const auto q = glm::normalize(turn);
        bone.quat[0] = q.x;
        bone.quat[1] = q.y;
        bone.quat[2] = q.z;
        bone.quat[3] = q.w;
        bone.trans[0] = at.x;
        bone.trans[1] = at.y;
        bone.trans[2] = at.z;
        bone.transWeight = 2.0f;
    }

    glm::vec3 At(const SkelBone& bone)
    {
        return {bone.trans[0], bone.trans[1], bone.trans[2]};
    }

    // the skeleton an animation that holds a rifle makes, the gun at a place in the model
    std::vector<SkelBone> Animated(const BonePose& gun = {})
    {
        std::vector<SkelBone> skel(BODY.size());
        const auto on = [&](const glm::vec3& p) { return gun.position + gun.rotation * p; };
        const auto turn = gun.rotation;
        for (std::size_t i = 0; i < skel.size(); ++i)
            Put(skel[i], on({-30.0f + 3.0f * static_cast<float>(i), 5.0f, 20.0f}), turn);
        Put(skel[IndexOf("tag_weapon_right")], gun.position, gun.rotation);
        Put(skel[IndexOf("j_shoulder_le")], on(SHOULDER), turn);
        Put(skel[IndexOf("j_elbow_bulge_le")], on(ELBOW + glm::vec3(0.2f, 0.3f, 0.0f)), turn);
        Put(skel[IndexOf("j_shouldertwist_le")], on(SHOULDER + glm::vec3(0.46f, 0.0f, 0.0f)), turn);
        Put(skel[IndexOf("j_elbow_le")], on(ELBOW), turn);
        Put(skel[IndexOf("j_wristtwist_le")], on(ELBOW + (WRIST - ELBOW) * 0.7f), turn);
        Put(skel[IndexOf("j_wrist_le")], on(WRIST), turn * WristTurn());
        Put(skel[IndexOf("j_index_le_1")], on(WRIST + glm::vec3(2.0f, -1.0f, 0.5f)), turn * WristTurn());
        Put(skel[IndexOf("j_index_le_2")], on(WRIST + glm::vec3(3.5f, -1.5f, 0.8f)), turn * WristTurn());
        Put(skel[IndexOf("tag_weapon_left")], on(WRIST + glm::vec3(-3.0f, 6.0f, -2.0f)), turn * WristTurn());
        return skel;
    }

    // the real AK's grip
    Input Ak()
    {
        Input input;
        input.weapon.standing = {{4.0f, 0.0f, 2.0f}, {50.0f, 0.0f, 0.0f}};
        return input;
    }

    bool Same(const std::vector<SkelBone>& a, const std::vector<SkelBone>& b)
    {
        return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(SkelBone)) == 0;
    }

    bool Near(const glm::vec3& a, const glm::vec3& b, float tolerance = 0.02f)
    {
        return glm::distance(a, b) <= tolerance;
    }

    struct Weapons
    {
        std::array<std::uint8_t, 700> variant{};
        std::array<std::uint8_t, 128> def{};
        template <class T>
        static void Set(std::uint8_t* base, std::size_t at, T value)
        {
            std::memcpy(base + at, &value, sizeof(T));
        }
        static void Vec(std::uint8_t* base, std::size_t at, glm::vec3 v)
        {
            Set(base, at, v.x);
            Set(base, at + 4, v.y);
            Set(base, at + 8, v.z);
        }
    };
}  // namespace

TEST("left hand: the weapon file's grip is read at BO2's offsets")
{
    Weapons weapons;
    Weapons::Vec(weapons.variant.data(), VARIANT_IK_OFFSET, {4.0f, 0.0f, 1.0f});
    Weapons::Vec(weapons.variant.data(), VARIANT_IK_ROTATION, {10.0f, 20.0f, 30.0f});
    Weapons::Vec(weapons.variant.data(), VARIANT_IK_PRONE_OFFSET, {5.0f, 1.0f, 0.0f});
    Weapons::Vec(weapons.variant.data(), VARIANT_IK_PRONE_ROTATION, {1.0f, 2.0f, 3.0f});
    weapons.variant[VARIANT_USING_PRONE_IK] = 1;
    Weapons::Set<std::int32_t>(weapons.def.data(), WEAPDEF_TYPE, 0);
    Weapons::Set<std::int32_t>(weapons.def.data(), WEAPDEF_CLASS, 2);

    const auto weapon = ReadWeapon(weapons.variant.data(), weapons.def.data(), {});
    CHECK(Near(weapon.standing.offset, {4.0f, 0.0f, 1.0f}, 0.0001f));
    CHECK(Near(weapon.standing.angles, {10.0f, 20.0f, 30.0f}, 0.0001f));
    CHECK(Near(weapon.prone.offset, {5.0f, 1.0f, 0.0f}, 0.0001f));
    CHECK(Near(weapon.prone.angles, {1.0f, 2.0f, 3.0f}, 0.0001f));
    CHECK(weapon.kind == GripKind::Gun);

    // a gun that doesn't say it has a prone grip is held as standing, whatever its file has there
    weapons.variant[VARIANT_USING_PRONE_IK] = 0;
    const auto standing = ReadWeapon(weapons.variant.data(), weapons.def.data(), {});
    CHECK(standing.prone.IsZero());
    CHECK(Near(standing.standing.offset, {4.0f, 0.0f, 1.0f}, 0.0001f));
}

TEST("left hand: an attachment that overrides the grip takes its place, the first one for each stance")
{
    Weapons weapons;
    Weapons::Vec(weapons.variant.data(), VARIANT_IK_OFFSET, {4.0f, 0.0f, 1.0f});
    Weapons::Vec(weapons.variant.data(), VARIANT_IK_PRONE_OFFSET, {5.0f, 1.0f, 0.0f});
    weapons.variant[VARIANT_USING_PRONE_IK] = 1;
    std::array<std::uint8_t, 400> plain{}, standing{}, both{};
    standing[UNIQUE_OVERRIDE_IK] = 1;
    Weapons::Vec(standing.data(), UNIQUE_IK_OFFSET, {7.0f, 0.5f, 0.0f});
    Weapons::Vec(standing.data(), UNIQUE_IK_ROTATION, {0.0f, 15.0f, 0.0f});
    both[UNIQUE_OVERRIDE_IK] = 1;
    both[UNIQUE_OVERRIDE_PRONE_IK] = 1;
    Weapons::Vec(both.data(), UNIQUE_IK_OFFSET, {9.0f, 9.0f, 9.0f});
    Weapons::Vec(both.data(), UNIQUE_IK_PRONE_OFFSET, {8.0f, 0.0f, 0.5f});
    Weapons::Vec(both.data(), UNIQUE_IK_PRONE_ROTATION, {0.0f, 0.0f, 25.0f});

    const std::array<const std::uint8_t*, 4> chosen{nullptr, plain.data(), standing.data(), both.data()};
    const auto weapon = ReadWeapon(weapons.variant.data(), weapons.def.data(), chosen);
    // (the second attachment's standing grip is not used: the first took it)
    CHECK(Near(weapon.standing.offset, {7.0f, 0.5f, 0.0f}, 0.0001f));
    CHECK(Near(weapon.standing.angles, {0.0f, 15.0f, 0.0f}, 0.0001f));
    CHECK(Near(weapon.prone.offset, {8.0f, 0.0f, 0.5f}, 0.0001f));
    CHECK(Near(weapon.prone.angles, {0.0f, 0.0f, 25.0f}, 0.0001f));

    // one that doesn't override leaves the variant's
    const auto without = ReadWeapon(weapons.variant.data(), weapons.def.data(), std::array{plain.data()});
    CHECK(Near(without.standing.offset, {4.0f, 0.0f, 1.0f}, 0.0001f));
    CHECK(Near(without.prone.offset, {5.0f, 1.0f, 0.0f}, 0.0001f));
}

TEST("left hand: what a weapon is to the grip, by its type and class")
{
    Weapons weapons;
    const auto kind = [&](std::int32_t type, std::int32_t weapClass, std::int32_t offhand = 0) {
        Weapons::Set(weapons.def.data(), WEAPDEF_TYPE, type);
        Weapons::Set(weapons.def.data(), WEAPDEF_CLASS, weapClass);
        Weapons::Set(weapons.def.data(), WEAPDEF_OFFHAND_CLASS, offhand);
        return ReadWeapon(weapons.variant.data(), weapons.def.data(), {}).kind;
    };
    CHECK(kind(0, 0) == GripKind::Gun);       // a rifle
    CHECK(kind(0, 1) == GripKind::Gun);       // a machine gun
    CHECK(kind(0, 2) == GripKind::Gun);       // a submachine gun
    CHECK(kind(0, 3) == GripKind::Gun);       // a shotgun
    CHECK(kind(0, 4) == GripKind::Pistol);    // a pistol
    CHECK(kind(0, 13) == GripKind::Pistol);   // a pistol that fires like a shotgun
    CHECK(kind(2, 6) == GripKind::Launcher);  // a rocket launcher
    CHECK(kind(1, 5, 1) == GripKind::Held);   // a grenade
    CHECK(kind(7, 11) == GripKind::Other);    // a knife
}

TEST("left hand: the arm's parts in BO2's body")
{
    const auto model = MakeBody();
    const auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    CHECK(rig->shoulder == IndexOf("j_shoulder_le"));
    CHECK(rig->elbow == IndexOf("j_elbow_le"));
    CHECK(rig->wrist == IndexOf("j_wrist_le"));
    CHECK(rig->gun == IndexOf("tag_weapon_right"));
    CHECK(!rig->otherArms);

    const auto part = [&](const char* name) {
        const auto at = std::ranges::find(rig->moved, IndexOf(name));
        return at == rig->moved.end() ? Part::None : rig->parts[at - rig->moved.begin()];
    };
    CHECK(part("j_shoulder_le") == Part::Upper);
    CHECK(part("j_shouldertwist_le") == Part::Upper);
    // (BO2's elbow bulge hangs from the shoulder, and sits at the elbow: it goes with the upper arm that ends there)
    CHECK(part("j_elbow_bulge_le") == Part::Upper);
    CHECK(part("j_elbow_le") == Part::Forearm);
    CHECK(part("j_wristtwist_le") == Part::Twist);
    CHECK(part("j_wrist_le") == Part::Hand);
    CHECK(part("j_index_le_1") == Part::Hand);
    CHECK(part("j_index_le_2") == Part::Hand);
    CHECK(part("tag_weapon_left") == Part::Hand);
    // what the arm doesn't move
    for (const auto* name : {"tag_origin", "j_spine4", "j_clavicle_le", "j_shoulderraise_le", "j_clavicle_ri",
                             "j_shoulder_ri", "j_elbow_ri", "j_wrist_ri", "tag_weapon_right"})
        CHECK(part(name) == Part::None);
    CHECK(rig->moved.size() == 9);
    // (all that is read or moved is asked for, once)
    CHECK(std::ranges::is_sorted(rig->asks));
    CHECK(std::ranges::adjacent_find(rig->asks) == rig->asks.end());
    for (const auto bone : rig->moved)
        CHECK(std::ranges::binary_search(rig->asks, bone));
    CHECK(std::ranges::binary_search(rig->asks, rig->gun));
    CHECK(std::ranges::binary_search(rig->asks, rig->spine));
}

TEST("left hand: a body without the arm's bones, or with a broken list, has no rig")
{
    auto model = MakeBody();
    auto names = BodyNames();
    names.wristLeft = 4000;  // not a bone of it
    CHECK(!BuildRig(model.body(), names).has_value());
    names = BodyNames();
    names.gun = 0;
    CHECK(!BuildRig(model.body(), names).has_value());
    // (a list of parents too short for its bones)
    auto broken = model.body();
    broken.parents = broken.parents.first(3);
    CHECK(!BuildRig(broken, BodyNames()).has_value());
    CHECK(!BuildRig({}, BodyNames()).has_value());
}

TEST("left hand: a body with other arms than a soldier's takes the right arm's bones too")
{
    const auto model = MakeBody(false);
    const auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    CHECK(rig->otherArms);
    CHECK(std::ranges::binary_search(rig->asks, static_cast<std::uint8_t>(IndexOf("j_wrist_ri"))));
    CHECK(std::ranges::binary_search(rig->asks, static_cast<std::uint8_t>(IndexOf("j_clavicle_ri"))));
    // (and a soldier's doesn't need them)
    const auto soldier = BuildRig(MakeBody().body(), BodyNames());
    CHECK(soldier.has_value() && !std::ranges::binary_search(soldier->asks, static_cast<std::uint8_t>(IndexOf("j_wrist_ri"))));
}

TEST("left hand: the grip moves the wrist the weapon file's offset")
{
    const auto model = MakeBody();
    auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    auto skel = Animated();
    const auto before = skel;
    CHECK(IsNeeded(*rig, Ak()));
    CHECK(Pose(skel, *rig, Ak()));
    // (where the animation had the wrist on the gun, and all of the grip: what the log says)
    CHECK(Near(rig->wristOnGun, WRIST, 0.001f));
    CHECK(rig->weight == 1.0f);
    // the real AK: wrist (-4.41 2.24 -4.16) to (-0.41 2.24 -2.16)
    CHECK(Near(At(skel[IndexOf("j_wrist_le")]), {-0.41f, 2.24f, -2.16f}));
    // (the shoulder stays, the arm keeps its lengths)
    CHECK(Near(At(skel[IndexOf("j_shoulder_le")]), SHOULDER));
    const auto elbow = At(skel[IndexOf("j_elbow_le")]);
    CHECK(std::abs(glm::distance(elbow, SHOULDER) - glm::distance(ELBOW, SHOULDER)) < 0.01f);
    CHECK(std::abs(glm::distance(elbow, At(skel[IndexOf("j_wrist_le")])) - glm::distance(ELBOW, WRIST)) < 0.01f);
    // (what isn't the arm is as it was)
    for (const auto* name : {"tag_origin", "j_spine4", "j_clavicle_le", "j_shoulderraise_le", "j_clavicle_ri",
                             "j_shoulder_ri", "j_elbow_ri", "j_wrist_ri", "tag_weapon_right"})
        CHECK(std::memcmp(&skel[IndexOf(name)], &before[IndexOf(name)], sizeof(SkelBone)) == 0);
}

TEST("left hand: each bone of the arm goes with its part, and keeps its place in it")
{
    const auto model = MakeBody();
    auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    auto skel = Animated();
    const auto before = skel;
    const auto read = [](const SkelBone& bone) {
        return BonePose{At(bone), glm::normalize(glm::quat(bone.quat[3], bone.quat[0], bone.quat[1], bone.quat[2]))};
    };
    const auto move = GripLogic::Solve(read(before[IndexOf("j_shoulder_le")]), read(before[IndexOf("j_elbow_le")]),
                                       read(before[IndexOf("j_wrist_le")]), read(before[IndexOf("tag_weapon_right")]),
                                       Ak().weapon.standing, GripKind::Gun);
    CHECK(move.has_value());
    if (!move)
        return;
    CHECK(Pose(skel, *rig, Ak()));
    const auto moved = [&](const char* name, const GripLogic::PartMove& by) {
        const auto i = IndexOf(name);
        CHECK(Near(At(skel[i]), GripLogic::Move(by, At(before[i])), 0.001f));
    };
    moved("j_shoulder_le", move->upper);
    moved("j_shouldertwist_le", move->upper);
    moved("j_elbow_bulge_le", move->upper);
    moved("j_elbow_le", move->forearm);
    moved("j_wristtwist_le", move->forearm);
    moved("j_wrist_le", move->hand);
    moved("j_index_le_1", move->hand);
    moved("j_index_le_2", move->hand);
    moved("tag_weapon_left", move->hand);
    // (a finger is the same distance from the wrist, and the hand's bones turn as one)
    for (const auto* finger : {"j_index_le_1", "j_index_le_2", "tag_weapon_left"})
        CHECK(std::abs(glm::distance(At(skel[IndexOf(finger)]), At(skel[IndexOf("j_wrist_le")])) -
                       glm::distance(At(before[IndexOf(finger)]), At(before[IndexOf("j_wrist_le")]))) < 0.001f);
    // (a rotation stays as long as it was: transWeight goes by that)
    for (const auto bone : rig->moved)
    {
        const auto& q = skel[bone].quat;
        CHECK_NEAR(std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]), 1.0, 0.0001);
        CHECK(skel[bone].transWeight == 2.0f);
    }
    // (the twist bone turns on its own about the forearm, on top of the forearm's move)
    const auto twist = glm::angleAxis(glm::radians(move->twist), glm::vec3(1, 0, 0));
    const auto expected = move->forearm.turn * read(before[IndexOf("j_wristtwist_le")]).rotation * twist;
    const auto now = read(skel[IndexOf("j_wristtwist_le")]);
    CHECK(std::abs(glm::dot(now.rotation, glm::normalize(expected))) > 0.9999f);
}

TEST("left hand: the grip is never put on twice while the film stands")
{
    const auto model = MakeBody();
    auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    auto skel = Animated();
    CHECK(Pose(skel, *rig, Ak()));
    const auto once = skel;
    // (the bones are the grip's still the next time: the game hasn't worked them out again)
    CHECK(Pose(skel, *rig, Ak()));
    CHECK(Same(skel, once));
    CHECK(Pose(skel, *rig, Ak()));
    CHECK(Same(skel, once));
}

TEST("left hand: a skeleton the game worked out again gets the grip as the first did")
{
    const auto model = MakeBody();
    auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    auto skel = Animated();
    const auto animation = skel;
    CHECK(Pose(skel, *rig, Ak()));
    const auto once = skel;
    // (a new time: the game puts the animation's bones back)
    skel = animation;
    CHECK(Pose(skel, *rig, Ak()));
    CHECK(Same(skel, once));
    // (and for another pose of the animation, the grip of that)
    const BonePose gun{{12.0f, -30.0f, 41.0f}, glm::angleAxis(glm::radians(70.0f), glm::normalize(glm::vec3(1, 2, 3)))};
    skel = Animated(gun);
    CHECK(Pose(skel, *rig, Ak()));
    CHECK(Near(glm::inverse(gun.rotation) * (At(skel[IndexOf("j_wrist_le")]) - gun.position), {-0.41f, 2.24f, -2.16f}, 0.05f));
}

TEST("left hand: with the film standing, a grip changed puts the arm as the animation has it, or at the new grip")
{
    const auto model = MakeBody();
    auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    auto skel = Animated();
    const auto animation = skel;
    CHECK(Pose(skel, *rig, Ak()));

    // the clip's Left hand turned off: the share of the grip is none
    auto off = Ak();
    off.share = 0.0f;
    CHECK(!Pose(skel, *rig, off));
    CHECK(Same(skel, animation));
    // (and nothing is left to put back after that)
    CHECK(!Pose(skel, *rig, off));
    CHECK(Same(skel, animation));

    // a half of it is half the way
    auto half = Ak();
    half.share = 0.5f;
    CHECK(Pose(skel, *rig, half));
    const auto wrist = At(skel[IndexOf("j_wrist_le")]);
    CHECK(Near(wrist, (WRIST + glm::vec3(-0.41f, 2.24f, -2.16f)) * 0.5f, 0.3f));

    // another weapon's grip
    auto other = Ak();
    other.weapon.standing.offset = {2.0f, 0.0f, 0.0f};
    CHECK(Pose(skel, *rig, other));
    CHECK(Near(At(skel[IndexOf("j_wrist_le")]), WRIST + glm::vec3(2.0f, 0.0f, 0.0f)));
}

TEST("left hand: a gun with no grip leaves the arm as the animation has it")
{
    const auto model = MakeBody();
    auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    Input none;
    CHECK(!IsNeeded(*rig, none));
    auto skel = Animated();
    const auto animation = skel;
    CHECK(!Pose(skel, *rig, none));
    CHECK(Same(skel, animation));
}

TEST("left hand: lying down goes by the weapon's prone grip, unless it has none")
{
    const auto model = MakeBody();
    auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    auto input = Ak();
    input.weapon.prone = {{1.0f, 0.0f, 0.0f}, {}};
    input.lying = true;
    auto skel = Animated();
    CHECK(Pose(skel, *rig, input));
    CHECK(Near(At(skel[IndexOf("j_wrist_le")]), WRIST + glm::vec3(1.0f, 0.0f, 0.0f)));
    // (none of its own: the standing one)
    input.weapon.prone = {};
    skel = Animated();
    CHECK(Pose(skel, *rig, input));
    CHECK(Near(At(skel[IndexOf("j_wrist_le")]), {-0.41f, 2.24f, -2.16f}));
}

TEST("left hand: a hand far from the gun is let go")
{
    const auto model = MakeBody();
    auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    // an animation that holds the hand out in the air, 30 units from where a player's goes
    auto skel = Animated();
    for (const auto* name : {"j_wrist_le", "j_index_le_1", "j_index_le_2", "tag_weapon_left"})
    {
        auto& bone = skel[IndexOf(name)];
        bone.trans[1] += 30.0f;
    }
    const auto animation = skel;
    CHECK(!Pose(skel, *rig, Ak()));
    CHECK(Same(skel, animation));
    CHECK(Near(rig->wristOnGun, WRIST + glm::vec3(0.0f, 30.0f, 0.0f), 0.001f));
    CHECK(rig->weight == 0.0f);
}

TEST("left hand: bones past the skeleton's end are not touched")
{
    const auto model = MakeBody();
    auto rig = BuildRig(model.body(), BodyNames());
    CHECK(rig.has_value());
    if (!rig)
        return;
    auto skel = Animated();
    const auto animation = skel;
    CHECK(!Pose(std::span<SkelBone>(skel).first(10), *rig, Ak()));
    CHECK(Same(skel, animation));
}
