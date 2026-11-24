#pragma once
#include "StdInclude.hpp"
#include "Types/BoneData.hpp"
#include "Types/Entity.hpp"

// The players and their bones, for the bone camera. cg_entities ([0x1140878], Structures::centity_t): the entity is its
// own pose (its place at the start), its number and type in its next state. A bone is found by its index in the
// entity's DObj (Com_GetClientDObj): DObjGetBoneIndex of the bone's script string (SL_FindString), then
// CG_DObjGetWorldBoneMatrix, as CG_DObjGetWorldTagMatrix (AimTarget_GetTagPos, 0x794DA0) does in one; by the index,
// a bone can be looked for in one model of the DObj too (a gun's, of the ones it carries).
//
// The game's functions are called on the client's thread only (from the camera's hook, see Camera.cpp): a bone asked for
// on another thread (the UI's) is the one found there last, and is looked up there from then on.
namespace IWXMVM::T6::Bones
{
    constexpr std::int32_t MAX_ENTITIES = 1024;
    constexpr std::int32_t MAX_CLIENTS = 18;

    // a bone's index in a DObj by its script string, in that model of it or the first that has it (-1); on the client's
    // thread, as the rest of the game's functions here
    std::optional<std::uint8_t> GetBoneIndex(void* obj, std::uint32_t tagName, std::int32_t modelIndex = -1);
    // a bone of a DObj in the world, by its index (CG_DObjGetWorldBoneMatrix): its axes and place; false without it
    bool GetWorldBoneByIndex(void* pose, void* obj, std::uint8_t boneIndex, float (&axis)[3][3], float (&origin)[3]);
    // the same by its script string, through its index
    bool GetWorldBone(void* pose, void* obj, std::uint32_t tagName, float (&axis)[3][3], float (&origin)[3],
                      std::int32_t modelIndex = -1);

    std::vector<Types::Entity> GetEntities();
    Types::BoneData GetBoneData(std::int32_t entityId, const std::string& name);
    // a player's name with their clan tag, as the snapshot has it (looked up on the client's thread, at most twice a
    // second); none for one not in it
    std::optional<std::string> GetPlayerName(std::int32_t clientNum);

    // On the client's thread, before the view is built: marks it as that thread and looks up the bones asked for
    void Update();
}  // namespace IWXMVM::T6::Bones
