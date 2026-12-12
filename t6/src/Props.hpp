#pragma once
#include "Types/WeaponRig.hpp"
#include "Types/Actor.hpp"
#include "StdInclude.hpp"
#include "Types/AnimationPose.hpp"
#include "Types/BoneCamera.hpp"
#include "Types/ModelMesh.hpp"

// The Actors tab's props (models of the map on their own, Types::ActorPlacedProp) and its catalog of the models loaded.
//
// A prop is drawn as the client draws its own models: a DObj of the model (Com_ClientDObjCreate, 0x565FF0) on a handle
// of the client's entities from the top of cg_entities (Structures::centity_t, handles 0 to 1791, the pose at the
// start; the DObj handle 1792 is the first person gun's, whose pose is in cg_t), handed to the renderer each frame with R_AddDObjToScene (0x7269C0) as the client's
// general entities are (0x7A1DD0). The models are found in the assets' hash table (0x131D740, 0x9600 chains of
// entries of 16 bytes from 0x14342E0, as T5's).
namespace IWXMVM::T6::Props
{
    // As a film starts: the catalog of the models loaded (the map's too, by its clip map's zone), and the props drawn
    // before forgotten (the game freed their DObjs with the last map). On the game's thread.
    void OnFilmStarted();
    // Once a frame of a film, as the lights are added: the props in their bars, and the prop browser's preview
    void AddToScene();
    // Game thread, after AddToScene has submitted the actor's current pose.
    std::optional<Types::TargetBone> GetLightAttachment(std::uint32_t actorId, const std::string& bone);
    // the props' DObjs freed, as the mod unloads (main thread)
    void ReleaseAll();
    // DB_LoadXAssets hooked, for the packs to load with the films' maps
    void Install();
    // Whether the film's players' guns can be changed (the Players page's Loadout): the game's next snapshot is
    // hooked, which changes what each player holds as the snapshot goes to the game
    bool CanChangePlayersGuns();
    // A pack of more characters and animations (a zone of the catalog's packs, empty for none) to load with the films
    // from now on, with their maps (any thread); Update takes it, on the game's thread each frame of a film, and the
    // catalog says whether this film has it
    void LoadPack(const std::string& zone);
    void Update();
    // What needs Direct3D's context: on the thread the editor draws on, once a frame.
    void OnRenderFrame();
    // The height of the ground an actor on a path was last put on (Snap to ground), when that was around this tick.
    // Any thread.
    std::optional<float> GetGroundHeight(std::uint32_t actor, std::uint32_t tick);
    // A loaded model in a loaded animation at a time from 0 to 1, decoded from the animation's data, for the animation
    // browser's preview (GameInterface::GetAnimationPoseByName); none while a pack loads. Any thread.
    std::optional<Types::AnimationPose> GetAnimationPose(std::string_view animation, std::string_view model, float time);
    // Where a gun's (by its world model) magazine bone is on it at rest (GameInterface::GetWeaponRig, for the reload
    // profiles): worked out on the game's thread as an actor with the gun is drawn, none before. Any thread.
    std::optional<Types::WeaponRig> GetWeaponRig(std::string_view weapon);
    // the notetracks the game has for one of its own animations (sorted by time), which the actors' catalog leaves
    // out; none for the animation pack's, or one it hasn't. Any thread.
    std::vector<Types::ActorNotetrack> GetAnimationNotetracks(std::string_view animation);
    // A bone of an actor as it's drawn this frame (its gun's too: tag_flash, tag_weapon_right...), for what follows
    // or aims at it (lights, the bone camera); none while it isn't drawn or hasn't the bone. On the game's thread it's
    // looked up then (after AddToScene); elsewhere it's the one found last, and looked up each frame from then on.
    std::optional<Types::TargetBone> GetActorBone(std::uint32_t actorId, const std::string& bone);
    // The names of the bones of a prop in the scene, as it's drawn (none while it isn't). Any thread.
    std::vector<std::string> GetPropBoneNames(std::uint32_t actorId);
    // A loaded model's shape (its first level of detail's surfaces, posed as it stands at rest), for the prop browser's
    // pictures; none for one the game hasn't, or whose data can't be read. Any thread.
    std::optional<Types::ModelMesh> GetModelMesh(const std::string& model);
}  // namespace IWXMVM::T6::Props
