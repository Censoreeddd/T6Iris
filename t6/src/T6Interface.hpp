#pragma once
#include "StdInclude.hpp"
#include "GameInterface.hpp"

#include "GameDevice.hpp"

// Black Ops II multiplayer (t6mp) on the Redacted LAN client.
//
// Phase 2 binding: every method core requires is here, and none of them needs an address of the game yet. The window
// and the D3D9 device are found without signatures (GameDevice), which is enough for the editor's overlay to draw over
// the main menu. Everything else returns "nothing here" values that keep core's demo paths switched off:
// GetGameState() never reports a demo, IsPlayingDemo() is false, and the playback addresses point at scratch memory
// so a stray rewind can't write into the game.
//
// Each TODO(T6) names what replaces the stub, in the order of the plan's phases.
namespace IWXMVM::T6
{
    class T6Interface : public GameInterface
    {
       public:
        T6Interface() : GameInterface(Types::Game::T6)
        {
        }

        // ---- Setup -------------------------------------------------------------------------------------------------

        void InitializeGameAddresses() override
        {
            char exePath[MAX_PATH]{};
            GetModuleFileNameA(nullptr, exePath, MAX_PATH);
            MODULEINFO moduleInfo{};
            GetModuleInformation(GetCurrentProcess(), GetModuleHandle(nullptr), &moduleInfo, sizeof(moduleInfo));
            LOG_DEBUG("Main module: {} (base {}, size {:X})", exePath, moduleInfo.lpBaseOfDll, moduleInfo.SizeOfImage);

            GameDevice::WaitForGameWindow();

            // TODO(T6) Phase 1: scan the game's signatures here (a T6 Signatures.hpp like T5's), with the same
            // "unsupported game version" message box when one isn't found.

            // core reads the game's device as soon as it hooks D3D9, right after this returns
            if (!GameDevice::CaptureDevice(std::chrono::seconds(30)))
            {
                MessageBoxA(nullptr,
                            "T6iris couldn't find the game's Direct3D 9 device, so it won't start.\n\nIf ReShade or "
                            "another D3D9 wrapper is installed, remove it for now and try again.",
                            "T6iris", MB_OK | MB_ICONWARNING);
                // Mod::Initialize catches this and stops before hooking anything
                throw std::runtime_error("the game's D3D9 device wasn't found");
            }
        }

        void InstallHooksAndPatches() override
        {
            // TODO(T6) Phase 3-4: the camera (CG_CalcViewValues equivalent), playback (timescale, pause) and
            // rendering hooks, as t5/src/Hooks does.
            LOG_INFO("T6: no game hooks yet (overlay only)");
        }

        void SetupEventListeners() override
        {
            // TODO(T6) Phase 3: register PostDemoLoad and the camera's OnCameraChanged, as T5 does.
        }

        std::string_view GetClientName() override
        {
            return "Redacted T6";
        }

        Types::Features GetSupportedFeatures() override
        {
            return Types::Features_None;
        }

        // ---- Window, device, input ---------------------------------------------------------------------------------

        IDirect3DDevice9* GetGameDevicePtr() const override
        {
            // TODO(T6) Phase 1: the game's own device pointer by signature (T5: d3d9DevicePointer), which also
            // works with ReShade
            return GameDevice::GetDevice();
        }

        uintptr_t GetWndProc() override
        {
            // TODO(T6) Phase 1: the game's MainWndProc by signature. GetWindowLongPtr gives what the window calls
            // now, which is the steam overlay's or another hook's procedure if one was installed before us.
            return GameDevice::GetWindowProcedure(GameDevice::FindGameWindow());
        }

        void SetMouseMode(Types::MouseMode mode) override
        {
            // TODO(T6) Phase 2: stop the game reading the mouse while the editor has it (T5 patches IN_Frame and
            // forces the system cursor). Until then the game still turns the view when the menu is closed.
            static std::optional<Types::MouseMode> logged;
            if (logged != mode)
            {
                logged = mode;
                LOG_DEBUG("T6: SetMouseMode({}) not implemented yet", magic_enum::enum_name(mode));
            }
        }

        bool IsConsoleOpen() override
        {
            // TODO(T6) Phase 2: the client's keyCatchers & KEYCATCH_CONSOLE, by signature
            return false;
        }

        void Quit() override
        {
            // TODO(T6): Cbuf_AddText("quit") once Cbuf_AddText is found
            if (const auto window = GameDevice::FindGameWindow())
                PostMessageA(window, WM_CLOSE, 0, 0);
        }

        void Vid_Restart() override
        {
            // Core asks for this when it hooks D3D9 without ReShade, so the game recreates its depth buffer through
            // core's hooks. Left empty, as T5 does, until a restart is known to be safe in T6 (Phase 5, capture
            // passes, needs the depth buffer).
        }

        // ---- Game state and demos ----------------------------------------------------------------------------------

        Types::GameState GetGameState() override
        {
            // TODO(T6) Phase 3: cl_ingame and clc.demoplaying (or the theater's own state)
            return Types::GameState::MainMenu;
        }

        bool IsPlayingDemo() override
        {
            // GameInterface's default is true, which would send core's playback logic into the game
            return false;
        }

        Types::DemoInfo GetDemoInfo() override
        {
            // TODO(T6) Phase 3: the film's name, path, current tick and length
            return {};
        }

        std::string_view GetDemoExtension() override
        {
            // TODO(T6) Phase 3: unverified. Redacted keeps films under Plugins\OpenNetStorage\Cloud\FILM_MP; check
            // what those files are called and set this to match.
            return ".demo";
        }

        void PlayDemo(std::filesystem::path demoPath) override
        {
            // TODO(T6) Phase 3: start the film through the theater, or a demo command if T6 still has one
            LOG_WARN("T6: playing demos isn't implemented yet ({})", demoPath.string());
        }

        std::string GetPlayDemoError() override
        {
            return "Playing demos isn't implemented in T6iris yet. Open the film from the game's Theater menu.";
        }

        void Disconnect() override
        {
            // TODO(T6): Cbuf_AddText("disconnect")
        }

        void ExecuteNewServerCommands() override
        {
            // TODO(T6) Phase 3: only needed if rewinding replays network snapshots as T5 does
        }

        // ---- Rewinding ---------------------------------------------------------------------------------------------

        void CL_FirstSnapshot() override
        {
            // TODO(T6) Phase 3: or seek through the theater's own timeline instead of core's rewinding
        }

        void ResetClientData(int serverTime) override
        {
        }

        Types::PlaybackData GetPlaybackDataAddresses() const override
        {
            // Scratch memory, never the game's: core's rewinding and skipping write through these addresses, and
            // with the game state never InDemo they shouldn't run at all. TODO(T6) Phase 3: the real fields.
            static std::int32_t scratch[16]{};
            const auto at = [](std::size_t i) { return reinterpret_cast<uintptr_t>(&scratch[i]); };

            Types::PlaybackData data{};
            data.cl = {at(0), at(1), at(2), at(3)};
            data.clc = {at(4), at(5), {at(6), 0}, 0};
            data.cgs = {at(7)};
            data.cls = {at(8)};
            data.s_compassActors = {at(9), 0};
            data.teamChatMsgs = {at(10), 0};
            data.cg_entities = {at(11), 0};
            data.clientInfo = {at(12), 0};
            data.gameState = {at(13), 0};
            data.killfeed = 0;
            return data;
        }

        // ---- Visuals -----------------------------------------------------------------------------------------------

        std::optional<Types::Dvar> GetDvar(const std::string_view name) override
        {
            // TODO(T6) Phase 6: Dvar_FindMalleableVar (or T6's Dvar_FindVar) by signature
            return std::nullopt;
        }

        void SetFov(float fov) override
        {
            // TODO(T6) Phase 4: cg_fov
        }

        Types::Sun GetSun() override
        {
            return {};
        }

        Types::DoF GetDof() override
        {
            return {};
        }

        Types::Filmtweaks GetFilmtweaks() override
        {
            return {};
        }

        Types::HudInfo GetHudInfo() override
        {
            return {};
        }

        void SetSun(Types::Sun) override
        {
        }

        void SetDof(Types::DoF) override
        {
        }

        void SetFilmtweaks(Types::Filmtweaks) override
        {
        }

        void SetHudInfo(Types::HudInfo) override
        {
        }

        // ---- Entities and bones (bone camera) ----------------------------------------------------------------------

        std::vector<Types::Entity> GetEntities() override
        {
            // TODO(T6) Phase 4: cg_entities
            return {};
        }

        Types::BoneData GetBoneData(int32_t entityId, const std::string& name) override
        {
            Types::BoneData bone{};
            bone.id = -1;  // "no such bone", which core checks for
            return bone;
        }

        constexpr std::vector<std::string> GetSupportedBoneNames() override
        {
            // TODO(T6) Phase 4: the same tags as T5 once GetBoneData works (j_head, tag_weapon, ...)
            return {};
        }
    };
}  // namespace IWXMVM::T6
