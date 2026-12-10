#pragma once
#include "StdInclude.hpp"

#include "D3D9.hpp"
#include "Components/Camera.hpp"
#include "Types/DvarInfo.hpp"
#include "Types/Fog.hpp"
#include "Types/GameState.hpp"
#include "Types/Game.hpp"
#include "Types/GraphicsApi.hpp"
#include "Types/DemoInfo.hpp"
#include "Types/MouseMode.hpp"
#include "Types/Dvar.hpp"
#include "Types/MapVisuals.hpp"
#include "Types/Sun.hpp"
#include "Types/Dof.hpp"
#include "Types/Filmtweaks.hpp"
#include "Types/AnimationPose.hpp"
#include "Types/BoneData.hpp"
#include "Types/ModelMesh.hpp"
#include "Types/BoneCamera.hpp"
#include "Types/Entity.hpp"
#include "Types/PlaybackData.hpp"
#include "Types/HudInfo.hpp"
#include "Types/RenderingFlags.hpp"
#include "Types/Features.hpp"
#include "Types/DemoEvents.hpp"
#include "Types/DrawnView.hpp"
#include "Types/WeaponRig.hpp"
#include "Types/Actor.hpp"
#include "Types/LevelAreas.hpp"
#include "Types/MapEffects.hpp"
#include "Types/NormalMap.hpp"
#include "Types/PackImages.hpp"
#include "Utilities/PathUtils.hpp"

namespace IWXMVM
{
    const auto DEMO_TEMP_DIRECTORY = "IWXTMP";

    class GameInterface
    {
       public:
        GameInterface(const Types::Game game) : game(game)
        {
        }
        virtual ~GameInterface() = default;

        Types::Game GetGame() const
        {
            return game;
        }

        // Whether a demo is playing, from its first frame to its last and through rewinds. Pause, freeze and bullet
        // time hold a demo only
        virtual bool IsPlayingDemo()
        {
            return true;
        }

        // Whether this is a live game this process hosts, the only place live actors can be (see
        // Components::LiveActors)
        virtual bool IsHostingLiveGame()
        {
            return false;
        }

        // the client the game runs in when it isn't the game's own executable, for About ("Plutonium T5"); empty when
        // it is
        virtual std::string_view GetClientName()
        {
            return {};
        }

        virtual void ExecuteNewServerCommands() = 0;
        // Before anything is hooked: waits, if the game needs it, until it's far enough along (its window and
        // device made) for the hooks and the renderer's probe to go in
        virtual void WaitForGame()
        {
        }
        virtual void InstallHooksAndPatches() = 0;
        virtual void SetupEventListeners() = 0;

        // Ejecting (the debug panel's Eject, the harness) unloads the mod while the game goes on. Before the hooks are
        // taken out, the game lets go of what the mod gave it that goes with the mod's memory (models and animations
        // made up for actors, say), on its own threads. Returns once it has, or has had long enough.
        virtual void PrepareUnload()
        {
        }

        // File > Exit: closes the game
        virtual void Quit() = 0;

        // The API the game renders with. D3D9 games give core their device (GetGameDevicePtr); a D3D11 game's device
        // and window come from its swap chain the first time it presents (D3D11), and GetGameDevicePtr is null.
        virtual Types::GraphicsApi GetGraphicsApi()
        {
            return Types::GraphicsApi::D3D9;
        }

        virtual IDirect3DDevice9* GetGameDevicePtr() const = 0;
        virtual uintptr_t GetWndProc() = 0;
        virtual void SetMouseMode(Types::MouseMode mode) = 0;
        virtual Types::GameState GetGameState() = 0;

        virtual std::optional<std::span<HMODULE>> GetModuleHandles(
            Types::ModuleType type = Types::ModuleType::BaseModule)
        {
            assert(type != Types::ModuleType::SecondaryModules);

            static std::vector<HMODULE> modules{::GetModuleHandle(nullptr)};
            return std::span{modules};
        }
        virtual void InitializeGameAddresses() = 0;

        virtual Types::Features GetSupportedFeatures()
        {
            return Types::Features_None;
        };

        // The folder the mod keeps its files in (config, keyframes, recordings) and searches for demos by default.
        // Games whose player files live outside the executable's folder override it.
        virtual std::filesystem::path GetUserDirectory()
        {
            return PathUtils::GetCurrentGameDirectory();
        }

        virtual Types::DemoInfo GetDemoInfo() = 0;
        virtual std::string_view GetDemoExtension() = 0;

        // The kills and other events of the demo that is playing (see Features_DemoEvents); null while the demo is
        // still being read
        virtual std::shared_ptr<const Types::DemoEvents> GetDemoEvents()
        {
            return nullptr;
        }

        virtual void PlayDemo(std::filesystem::path demoPath) = 0;
        virtual std::string_view GetDemoLobbyHint()
        {
            return {};
        }
        // why the last PlayDemo sent the game no demo command, empty when it sent one
        virtual std::string GetPlayDemoError()
        {
            return {};
        }
        // whether the game reads a demo it was asked to play, before it plays it (UI::DemoLoadLogic); none when it
        // can't tell
        virtual std::optional<bool> IsReadingDemo()
        {
            return std::nullopt;
        }
        virtual void Disconnect() = 0;
        virtual void Vid_Restart() = 0;

        // Game mods: the fs_game the game runs ("mods/mp_bots", empty for none), none
        // when the game has no mod switch, which leaves the Demo tab without the mods' tags, line and buttons
        virtual std::optional<std::string> GetLoadedFsGame()
        {
            return std::nullopt;
        }
        // the fs_game a demo was recorded with, read from its file on any thread; none when it can't be read
        virtual std::optional<std::string> GetDemoFsGame(const std::filesystem::path& demoPath)
        {
            return std::nullopt;
        }
        // the folders whose folders are the game's mods (see Components::DemoModLogic::FindMods)
        virtual std::vector<std::filesystem::path> GetModFolders()
        {
            return {};
        }
        // switches the game to a mod at the menu, empty to run none; the game reloads its files and renderer
        virtual void LoadMod(std::string_view fsGame)
        {
        }
        // how many frames the game's main thread has run, which it doesn't while it loads; none when unknown
        virtual std::optional<std::uint32_t> GetMainThreadFrames()
        {
            return std::nullopt;
        }

        virtual bool IsConsoleOpen() = 0;

        // Whether the game's own UI (its console, a menu, the chat field) has the keyboard, which takes keys instead of
        // the binds: then keys the editor doesn't use reach the game while the editor is shown (UI::InputRouting)
        virtual bool IsGameUITakingKeys()
        {
            return IsConsoleOpen();
        }

        // Whether the game's Escape in a demo opens its own demo menu rather than ending the demo; then it reaches the
        // game while the editor is hidden (UI::InputRouting)
        virtual bool DoesEscapeOpenDemoMenu()
        {
            return false;
        }

        // For a multi-pass capture: how many frames each pass is drawn first without being recorded, while what the
        // pass hides or shows reaches the frames the game draws (a game whose renderer draws a frame or two after
        // the game built it); 0 records each pass's first frame. The game holds the film's time in those frames
        // (CaptureManager::PassTimeAdvances).
        virtual std::int32_t GetPassSettleFrames()
        {
            return 0;
        }

        // Whether the game is on its way to a time of the demo asked for by SeekDemo (T6 plays on fast to it): a capture
        // takes no frames meanwhile
        virtual bool IsDemoSeeking()
        {
            return false;
        }

        // Whether the seek under way comes from the timeline being dragged: the game view then shows the film as it
        // goes instead of keeping its frame until the seek is there (Renderer.cpp)
        virtual bool IsDemoScrubbing()
        {
            return false;
        }

        // The size of the sun's shadow map (each half; Black Ops' 1,024, Features_ShadowQuality), and a new one, which
        // the renderer takes as it restarts: with restart, a restart now (about 0.6 s, the demo staying where it is), else
        // at the next one (a capture's change of render size); none and false in a game without
        virtual std::optional<std::int32_t> GetSunShadowMapSize()
        {
            return std::nullopt;
        }
        virtual bool SetSunShadowMapSize(std::int32_t size, bool restart)
        {
            return false;
        }
        // How many spawns of effects the game refused since the map loaded, all of its effects in use (Black Ops':
        // 1,024); 0 in a game that can't tell
        virtual std::uint32_t CountRefusedEffects()
        {
            return 0;
        }
        // The largest free block of the game's address space in bytes, as last measured (every few seconds, off the
        // frame's thread); none before it has been, and in a game that doesn't. The view notes when it falls low (see
        // AddressSpaceLogic::ShouldNoteNearlyOut).
        virtual std::optional<std::uint64_t> GetLargestFreeBlock()
        {
            return std::nullopt;
        }
        // The map's ambient effects that the mod plays (a campaign level's), none on a map
        // whose own scripts play its effects; and those of a level to hide, by definition, the rest shown
        virtual std::optional<Types::MapEffects> GetMapEffects()
        {
            return std::nullopt;
        }
        virtual void SetHiddenMapEffects(const std::string& level, const std::set<std::string>& definitions)
        {
        }
        // The parts of the level to go to, null on a map without them
        virtual std::shared_ptr<const Types::LevelAreas> GetLevelAreas()
        {
            return nullptr;
        }
        // where the demo's or live game's player is
        virtual glm::vec3 GetPlayerPosition()
        {
            return glm::vec3(0.0f);
        }
        // Moves the player of a live game so their eye is there, noclip on so they stay
        virtual void MovePlayer(const glm::vec3& eye, float yaw)
        {
        }
        // The normal maps of the map's surfaces and props (Components::SurfaceDepth), none in
        // a game that can't tell
        virtual std::vector<Types::NormalMap> GetMapNormalMaps()
        {
            return {};
        }
        // The images the game has registered now, with the map's zone, the zones loaded and what uses each image, for a
        // texture pack (Components::TexturePack); none in a game that can't tell, or when its
        // main thread didn't get to it. From any thread but the main one, which it waits for.
        virtual std::optional<Types::PackImages> GetPackImages()
        {
            return std::nullopt;
        }
        // the zones loaded now, as one string that changes when they do (any thread)
        virtual std::string GetLoadedZonesKey()
        {
            return {};
        }

        // TODO: Perhaps dvars shouldnt be exposed to core at all?
        virtual std::optional<Types::Dvar> GetDvar(const std::string_view name) = 0;

        // Required for setting the first person FOV
        // TODO: Perhaps this can be removed and consolidated into how we already set FOV for freecam?
        virtual void SetFov(float fov) = 0;

        // Required for all the settings of the "Visuals" tab
        virtual Types::Sun GetSun() = 0;
        virtual Types::DoF GetDof() = 0;
        virtual Types::Filmtweaks GetFilmtweaks() = 0;
        virtual Types::HudInfo GetHudInfo() = 0;
        virtual void SetSun(Types::Sun) = 0;
        virtual void SetDof(Types::DoF) = 0;
        virtual void SetFilmtweaks(Types::Filmtweaks) = 0;
        virtual void SetHudInfo(Types::HudInfo) = 0;
        // Whether the HUD's settings are applied in the editor's own cameras too (free, orbit, dolly): a game whose HUD
        // those cameras don't hide (T6's theater draws it whatever the camera)
        virtual bool AppliesHudInModCameras()
        {
            return false;
        }
        // What the map loaded has of them, whatever was changed since (the tab's Reset); nothing in a game that can't
        // say, whose first demo's values stay the defaults
        virtual std::optional<Types::MapVisuals> GetMapVisuals()
        {
            return std::nullopt;
        }

        // Required for BoneCamera
        virtual std::vector<Types::Entity> GetEntities() = 0;
        virtual Types::BoneData GetBoneData(int32_t entityId, const std::string& name) = 0;
        // A player's name as the game has it now, for a game whose demos aren't read for their events (T6); none
        // elsewhere, or for one not there
        virtual std::optional<std::string> GetPlayerName(std::int32_t clientNum)
        {
            return std::nullopt;
        }
        // The player the demo is seen through (its first and third person views), for a game whose demos have them
        // all (T6's theater films): which it is (none elsewhere), and seeing through another, as the game's own
        // theater switches players
        virtual std::optional<std::int32_t> GetFollowedPlayer()
        {
            return std::nullopt;
        }
        virtual void FollowPlayer(std::int32_t clientNum)
        {
        }

        // Where a bone of the bone camera's target is, with where the target stands and faces; nullopt while it isn't
        // there (a player not in the demo now, an actor not drawn) or hasn't the bone. Any thread: games that build
        // frames on another thread than the UI's give the UI the bone as of the frame built last.
        virtual std::optional<Types::TargetBone> GetTargetBone(const Types::BoneCameraTarget& target,
                                                               const std::string& name)
        {
            if (target.kind != Types::BoneCameraTargetKind::Player)
                return std::nullopt;
            const auto bone = GetBoneData(target.id, name);
            if (bone.id == -1)
                return std::nullopt;
            return Types::TargetBone{bone.position, bone.rotation, bone.position,
                                     glm::degrees(std::atan2(bone.rotation[0].y, bone.rotation[0].x))};
        }
        // The names of the bones of the target's models; empty while it isn't there. Any thread.
        // Render thread: where the frame being drawn was drawn from, which the camera has moved on from by then. None
        // for a game that can't tell, or with no view drawn of late.
        virtual std::optional<Types::DrawnView> GetDrawnView()
        {
            return std::nullopt;
        }

        // A loaded model's shape, for a picture of it in the prop browser; none for a game that can't tell, or a
        // model it hasn't. Any thread.
        virtual std::optional<Types::ModelMesh> GetModelMesh(const std::string& model)
        {
            return std::nullopt;
        }

        virtual std::vector<std::string> GetTargetBones(const Types::BoneCameraTarget& target)
        {
            return target.kind == Types::BoneCameraTargetKind::Player ? GetSupportedBoneNames()
                                                                      : std::vector<std::string>{};
        }

        // A player model in a death animation (by the game's number, see Components::PlayerAnimation) at a time from 0
        // to 1, for previewing it; nullopt where the game can't tell. Called on the render thread.
        virtual std::optional<Types::AnimationPose> GetAnimationPose(std::uint32_t animation, float time)
        {
            return std::nullopt;
        }
        // A loaded model (by name) in a loaded animation at a time from 0 to 1, as an actor of that model shows it, for
        // previewing actors' animations and working out their reloads (Components::ReloadProfiles); nullopt where the
        // game can't tell, as while it loads a content pack. Any thread.
        virtual std::optional<Types::AnimationPose> GetAnimationPoseByName(std::string_view animation,
                                                                           std::string_view model, float time)
        {
            return std::nullopt;
        }
        // whether the game plays the animation browser's preview on the selected actor in the view instead (see
        // Components::Props::GetAnimationPreview)
        virtual bool PlaysAnimationPreviews()
        {
            return false;
        }
        // Where the parts of a gun (a weapon's name, as loadouts have it) are on it, from its world model at rest;
        // nullopt for one that isn't loaded, or where the game can't tell (as while it loads a content pack). Any
        // thread, while a demo plays.
        virtual std::optional<Types::WeaponRig> GetWeaponRig(std::string_view weapon)
        {
            return std::nullopt;
        }

        // The notetracks the game has for an animation that its actors' catalog leaves out (sorted by time, from 0 to
        // 1); none where it has none or can't tell. Any thread, while a demo plays.
        virtual std::vector<Types::ActorNotetrack> GetAnimationNotetracks(std::string_view animation)
        {
            return {};
        }
        // The names of a loaded model's bones (by name), for the animations that fit it (Components::Actors::GetFits);
        // empty for one that isn't loaded, or where the game can't tell (as while it loads a content pack). Any thread,
        // while a demo plays.
        virtual std::vector<std::string> GetModelBones(std::string_view model)
        {
            return {};
        }
        virtual constexpr std::vector<std::string> GetSupportedBoneNames() = 0;

        // Whether core's rewinding (Components::Rewinding: back to the demo's first snapshot, then forward again,
        // re-reading the file through the game's FS_Read) works in this game. A game whose demo player seeks on its
        // own (T6's theater) says no; a rewind asked for then does nothing.
        virtual bool CanRewind()
        {
            return true;
        }

        // Seeks the demo to a world tick itself, for a game whose demo player can (T6's theater), in place of core's
        // skipping forward and rewinding; false when the game leaves it to core. Called as the timeline is dragged,
        // so as often as every frame.
        virtual bool SeekDemo(std::uint32_t worldTick)
        {
            return false;
        }

        // Required for working rewinding
        virtual void CL_FirstSnapshot() = 0;
        virtual void ResetClientData(int serverTime) = 0;
        virtual Types::PlaybackData GetPlaybackDataAddresses() const = 0;

        // Renders at the given size, in a window too, from the next frames on; nullopt goes back to the window's size.
        // Returns false when the game can't.
        virtual bool SetRenderSize(std::optional<std::pair<std::int32_t, std::int32_t>> size)
        {
            return false;
        }

        // Loads a content pack of characters (a name from the actor catalog's packs) in place of the one loaded before,
        // soon, on the game's thread; the catalog tells when it has. Does nothing for a pack that is already loaded.
        virtual void LoadContentPack(const std::string& name)
        {
        }

        // Some games have demo file footers/headers (see IW5)
        virtual uint32_t GetDemoFooterSize() { return 0; }

        // A dvar of the game's by its name, for a control of its own (the Look tab's Fog and Dvars sections): none
        // for a name the game doesn't have, a dvar of text, or a game that doesn't offer them
        virtual std::optional<Types::DvarInfo> GetDvarInfo(std::string_view name)
        {
            return std::nullopt;
        }
        // the names of the game's dvars a control can be made for (GetDvarInfo has one), to pick from; in no order
        virtual std::vector<std::string> GetDvarNames()
        {
            return {};
        }
        // sets a dvar's value (as many numbers as its DvarInfo's count); false when it couldn't be
        virtual bool SetDvarValue(std::string_view name, const std::array<float, 4>& value)
        {
            return false;
        }
        // The scene drawn as its triangles' edges, lit and glowing as the game draws them (a Wireframe pass), or
        // back as it is. HasWireframe: whether the game can. Any thread.
        virtual bool HasWireframe()
        {
            return false;
        }
        // (shaded: the lines in the colours of the surfaces they are of)
        virtual void SetWireframe(bool wireframe, bool shaded = false)
        {
        }
        // The height an actor on a path stands at where the game keeps it to the ground under the path (Snap to
        // ground), for the editor's markers; none where it stands at the path's own height. Any thread.
        virtual std::optional<float> GetActorGroundHeight(std::uint32_t actor, std::uint32_t tick)
        {
            return std::nullopt;
        }
        // The fog the film has now (the map's, as its scripts set it), and one of the editor's put in its place:
        // none for the film's own back. HasFogControls: whether the game offers them (the Look tab's Fog section).
        virtual bool HasFogControls()
        {
            return false;
        }
        virtual std::optional<Types::Fog> GetFog()
        {
            return std::nullopt;
        }
        virtual void SetFog(const std::optional<Types::Fog>& fog)
        {
        }
        // Runs a .cfg's text in the game's console, as its exec would (its commands and dvars, line by line); false
        // for a game that can't
        virtual bool RunConfig(std::string_view text)
        {
            return false;
        }
        // whether the killfeed's team colours (Types::HudInfo::killfeedTeam1Color) do anything
        virtual bool HasKillfeedColors()
        {
            return true;
        }
        // a dvar's value as a .cfg would set it ("1", "0.5 0.5 1", a string), none for no such dvar
        virtual std::optional<std::string> GetDvarText(std::string_view name)
        {
            return std::nullopt;
        }
        virtual uint32_t GetDemoHeaderSize() { return 0; }

       private:
        Types::Game game;
    };
}  // namespace IWXMVM
