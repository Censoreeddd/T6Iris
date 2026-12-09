#include "StdInclude.hpp"
#include "Camera.hpp"

#include "Addresses.hpp"
#include "Bones.hpp"
#include "Lights.hpp"
#include "Props.hpp"
#include "Mod.hpp"
#include "Structures.hpp"
#include "Functions.hpp"
#include "Components/CameraManager.hpp"
#include "Components/CameraShake.hpp"
#include "Components/LensFlare.hpp"
#include "Components/Lens.hpp"
#include "Components/Tracking.hpp"
#include "SceneSampler43.hpp"
#include "FxSpriteSampler43.hpp"
#include "Functions.hpp"
#include "Components/KeyframeManager.hpp"
#include "Components/Playback.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "Utilities/HookManager.hpp"
#include "Utilities/MathUtils.hpp"

namespace IWXMVM::T6::Camera
{
    namespace
    {
        typedef void(__cdecl* CG_ViewFunction_t)(int localClientNum);
        CG_ViewFunction_t CG_CalcViewValues_Trampoline = nullptr;
        CG_ViewFunction_t CG_TheaterCamera_Trampoline = nullptr;
        CG_ViewFunction_t CG_TheaterFreeCamera_Trampoline = nullptr;
        CG_ViewFunction_t CG_OtherView_Trampoline = nullptr;

        std::uintptr_t GetCg()
        {
            return *reinterpret_cast<const std::uintptr_t*>(GetGameAddresses().cgViewPointer());
        }

        // The camera for this frame, taken once before the game builds its view, as T5iris does
        struct CameraState
        {
            bool isModControlled = false;
            Components::Camera::Mode mode = Components::Camera::Mode::FirstPerson;
            glm::vec3 position{};
            glm::vec3 rotation{};
            float fov = 0.0f;
        };
        CameraState frameState;
        // the theater's camera mode from before the editor flew the camera, to go back to afterwards
        std::optional<std::int32_t> savedTheaterMode;

        std::optional<std::int32_t> FirstPersonClient()
        {
            if (frameState.isModControlled || frameState.mode != Components::Camera::Mode::FirstPerson)
                return std::nullopt;
            const auto theater = *reinterpret_cast<const std::uintptr_t*>(GetGameAddresses().theater());
            if (!theater || *reinterpret_cast<const std::int32_t*>(theater + Structures::THEATER_CAMERA_MODE) !=
                                Structures::THEATER_CAMERA_FIRST_PERSON)
                return std::nullopt;
            const auto client = Mod::GetGameInterface()->GetFollowedPlayer();
            return client && *client >= 0 && *client < Bones::MAX_CLIENTS ? client : std::nullopt;
        }

        // The dolly camera: the campath at the timeline's tick, of the camera the cuts have playing then (else the
        // edited camera's). The nodes are copied first, as the UI may be editing them on the render thread.
        // TODO(T6): copy them at the render thread's sync, as T5iris does.
        void ApplyDollyCamera(CameraState& state)
        {
            const auto tick = Components::Playback::GetTimelineTick();
            const auto value = Components::KeyframeManager::Get().EvaluateCampath(tick);
            if (!value)
                return;

            auto pose = *value;
            Components::KeyframeManager::Get().ApplyDollyAim(pose, tick);
            state.position = pose.position;
            state.rotation = pose.rotation;
            state.fov = pose.fov;
        }

        CameraState GetCameraState()
        {
            CameraState state;
            auto& camera = Components::CameraManager::Get().GetActiveCamera();
            if (!camera)
                return state;
            state = {camera->IsModControlledCameraMode(), camera->GetMode(), camera->GetPosition(),
                     camera->GetRotation(), camera->GetFov()};
            if (camera->GetMode() == Components::Camera::Mode::Dolly)
                ApplyDollyCamera(state);
            return state;
        }

        // While the editor flies the camera, the theater's camera is its free camera, so the game draws the view as
        // from outside: the followed player's body, and no gun or first-person hud. (BO2 never reads cg_thirdPerson.)
        // It's set again whenever it isn't, as going back in the film restores a snapshot with its first-person
        // camera, and set back to what it was once the editor stops flying it.
        void UpdateTheaterCameraMode(int localClientNum)
        {
            const auto theater = *reinterpret_cast<const std::uintptr_t*>(GetGameAddresses().theater());
            if (!theater)
            {
                savedTheaterMode.reset();
                return;
            }
            const auto mode = *reinterpret_cast<const std::int32_t*>(theater + Structures::THEATER_CAMERA_MODE);

            typedef void(__cdecl * Demo_SetCameraMode_t)(int localClientNum, std::int32_t mode);
            const auto Demo_SetCameraMode = reinterpret_cast<Demo_SetCameraMode_t>(GetGameAddresses().Demo_SetCameraMode());

            // the editor's third person camera is the theater's, which follows its player from behind
            const auto wanted = frameState.isModControlled ? std::optional(Structures::THEATER_CAMERA_FREE)
                                : frameState.mode == Components::Camera::Mode::ThirdPerson
                                    ? std::optional(Structures::THEATER_CAMERA_THIRD_PERSON)
                                    : std::nullopt;
            if (wanted)
            {
                if (!savedTheaterMode)
                {
                    savedTheaterMode = mode;
                    LOG_DEBUG("T6: the editor has the camera; the theater's camera was mode {}", mode);
                }
                if (mode != *wanted)
                    Demo_SetCameraMode(localClientNum, *wanted);
                return;
            }

            if (savedTheaterMode)
            {
                if (mode != *savedTheaterMode && *savedTheaterMode >= Structures::THEATER_CAMERA_FIRST_PERSON &&
                    *savedTheaterMode <= Structures::THEATER_CAMERA_FREE)
                    Demo_SetCameraMode(localClientNum, *savedTheaterMode);
                LOG_DEBUG("T6: the game has the camera again; the theater's camera is back to mode {}", *savedTheaterMode);
                savedTheaterMode.reset();
            }
        }

        // the view moved by a camera shake: turned, and moved along its own axes (forward, right, up)
        std::pair<glm::vec3, glm::vec3> ShakeView(glm::vec3 position, glm::vec3 rotation,
                                                  const Components::CameraShake::Offset& shake)
        {
            rotation += shake.rotation;
            const auto axis = MathUtils::AnglesToAxis(rotation);
            position += axis[0] * shake.position.x - axis[1] * shake.position.y + axis[2] * shake.position.z;
            return {position, rotation};
        }

        // where the game's view was shaken this frame, so the second write of the frame doesn't shake it again
        std::optional<glm::vec3> shakenView;

        void WriteView(Structures::refdef_t& refdef, std::uintptr_t cg, glm::vec3 position, glm::vec3 rotation)
        {
            for (int i = 0; i < 3; ++i)
                refdef.vieworg[i] = position[i];

            const auto axis = MathUtils::AnglesToAxis(rotation);
            for (int x = 0; x < 3; ++x)
                for (int y = 0; y < 3; ++y)
                    refdef.viewaxis[x][y] = axis[x][y];

            auto viewAngles = reinterpret_cast<float*>(cg + Structures::CG_REFDEF_VIEW_ANGLES);
            for (int i = 0; i < 3; ++i)
                viewAngles[i] = rotation[i];
        }

        // ---- The game's own sun flare, hidden behind things ----
        //
        // The game draws a flare, a glare and a whiteout of its own for the map's sun (r_sunflare_*, r_sunglare_* and
        // r_sunblind_*; the lens flare of the Camera tab is the editor's, and a different one). How much of them shows
        // is the view's sun visibility, which the game gets from an occlusion query drawn at the sun (see
        // Signatures.hpp' sunVisibilityRead), and in the editor's cameras that didn't hide them behind a wall or the
        // truck in front of the sun: they showed over it. So the editor works out how much of the sun is in the open,
        // sunGate, 0 to 1: the depth buffer's (D3D11's look at it round the sun, props and all, a few frames late), or
        // where that has none (the sun is off the picture, the depth wasn't found) the map's own collision between the
        // camera and the sun. It is put in two places of the game's: the copy of the visibility into the view's state
        // is replaced by a short function that scales it by sunGate (the game eases the flare, the glare and the
        // whiteout towards it over their fades; it covers all three), and the flare's draw is told its alpha scaled by
        // sunFlareGate, the same eased here, so that what the flare draws is what's in the open whatever the game's
        // own check made of it
        volatile float sunGate = 1.0f;
        volatile float sunFlareGate = 1.0f;
        // What the game's functions have seen, for the sun's direction and the log: how many times its copy of the
        // visibility ran, the direction it copied into the entry, what its check gave and the entry it was of (from the
        // entries' start); how many times the flare was drawn, with its alpha (before sunFlareGate) and size
        volatile std::uint32_t sunCopyCalls = 0;
        volatile float sunSeen[3] = {0.0f, 0.0f, 0.0f};
        volatile float sunRaw = -1.0f;
        volatile std::uint32_t sunEntryOffset = 0xFFFFFFFF;
        volatile std::uint32_t sunDraws = 0;
        volatile float sunDrawAlpha = -1.0f;
        volatile float sunDrawSize = -1.0f;
        // the first entry's visibility, where the game keeps them (an entry is 0x2C bytes)
        std::uint32_t sunEntryField = 0;
        bool sunGateInstalled = false;
        bool sunDrawGateInstalled = false;

        // The effects' flares (a sun flare can be an effect's, where the world has no sun on): the game asks for an
        // entry's visibility by its number, and gets it times that entry's flareGates, one for each of the 40 entries
        // (laid out as the entries are, 0x2C bytes, 11 floats, the first the gate, so that the entry's place from the
        // table's start is the gate's too). What the game's function was asked, for the log: the times, the last entry
        // (by its place) and the visibility it gave before the gate
        constexpr int FLARE_ENTRIES = 40;
        volatile float flareGates[FLARE_ENTRIES][11];
        float flareEased[FLARE_ENTRIES];
        volatile std::uint32_t flareReads = 0;
        volatile std::uint32_t flareLastOffset = 0xFFFFFFFF;
        volatile float flareRaw = -1.0f;
        // the first entry, where the game keeps them (0x3A25D70)
        std::uint32_t flareTable = 0;
        bool flareGateInstalled = false;

        // The step an effect's flare is eased by (0x810AF0): the game's is the milliseconds of the frame, which is 0 with
        // the time stopped (the editor's Freeze time), and the flare, eased by the effect's fade times, can't move then: it
        // stays as bright as it was when the time stopped, whatever its visibility is. Where the game's step is 0 it is
        // flareStepMs instead, the frame's real time (0 where the gate is off, which is the game's own). What the game's
        // was the last time it was asked, and how many times it was 0, for the log
        volatile std::uint32_t flareStepMs = 0;
        volatile std::uint32_t flareGameStep = 0xFFFFFFFF;
        volatile std::uint32_t flareSubstituted = 0;
        bool flareStepInstalled = false;

        // the world's sun (rgp's world): on at +0x244, the direction towards it at +0x298
        constexpr std::size_t WORLD_SUN_ON = 0x244, WORLD_SUN_DIRECTION = 0x298;
        // an entry of the sun's point visibility: the place (the sun's direction) at +4, the visibility at +0x14
        constexpr std::size_t SUN_ENTRY_SIZE = 0x2C, SUN_ENTRY_PLACE = 0x04, SUN_ENTRY_VISIBILITY = 0x14;
        // (the trace's surface flags: the sky's, as a brush of it that the sun's ray ends on is no wall)
        constexpr std::uint32_t SURFACE_SKY = 0x4;

        // A function of machine code that the game is made to call, written a byte at a time
        class Stub
        {
           public:
            explicit Stub(std::size_t capacity)
                : capacity(capacity),
                  start(static_cast<std::uint8_t*>(
                      VirtualAlloc(nullptr, capacity, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)))
            {
            }
            bool Ok() const
            {
                return start && !overflowed;
            }
            std::uintptr_t Address() const
            {
                return reinterpret_cast<std::uintptr_t>(start);
            }
            Stub& Byte(std::uint8_t value)
            {
                if (!start || size >= capacity)
                    overflowed = true;
                else
                    start[size++] = value;
                return *this;
            }
            Stub& Word(std::uint32_t value)
            {
                for (int i = 0; i < 4; ++i)
                    Byte(static_cast<std::uint8_t>(value >> (8 * i)));
                return *this;
            }
            // (where a variable is: the stub's instructions name it by its address)
            Stub& At(const volatile void* variable)
            {
                return Word(static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(variable)));
            }
            // a jump to the address, as the code is where it's written
            Stub& Jump(std::uintptr_t target)
            {
                Byte(0xE9);
                return Word(static_cast<std::uint32_t>(target - (Address() + size + 4)));
            }
            void Finish()
            {
                if (start)
                    FlushInstructionCache(GetCurrentProcess(), start, size);
            }

           private:
            std::size_t capacity = 0;
            std::uint8_t* start = nullptr;
            std::size_t size = 0;
            bool overflowed = false;
        };

        // the game's code at an address written (and the processor told)
        bool WriteGameCode(std::uintptr_t at, const std::uint8_t* bytes, std::size_t count)
        {
            DWORD protection = 0;
            if (!VirtualProtect(reinterpret_cast<void*>(at), count, PAGE_EXECUTE_READWRITE, &protection))
                return false;
            std::memcpy(reinterpret_cast<void*>(at), bytes, count);
            VirtualProtect(reinterpret_cast<void*>(at), count, protection, &protection);
            FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(at), count);
            return true;
        }

        // The game's copy of the sun's visibility into the view's state (fld dword ptr [ecx + the entry's visibility] at
        // 0x77146B, ecx the entry's place from the entries' start) becomes a call to a function that does that, and
        // keeps what the game has there for the editor to look at (the number of times it ran, the sun's direction as
        // the game just copied it into the entry, the visibility the game's check made, the entry), and scales the
        // visibility by sunGate: it's left on the FPU's stack for the game's fstp as it was, and the flags the game's
        // own (the count is taken round a pushfd)
        void InstallSunVisibilityGate()
        {
            const std::uintptr_t field = GetGameAddresses().sunVisibilityRead();
            const auto site = field - 2;
            auto* instruction = reinterpret_cast<std::uint8_t*>(site);
            if (IsBadReadPtr(instruction, 6) || instruction[0] != 0xD9 || instruction[1] != 0x81)
            {
                LOG_WARN("T6: the game's sun flare can't be scaled: its copy of the sun's visibility at {:#x} isn't as "
                         "it was found",
                         site);
                return;
            }
            sunEntryField = *reinterpret_cast<const std::uint32_t*>(field);
            const std::uint32_t entries = sunEntryField - static_cast<std::uint32_t>(SUN_ENTRY_VISIBILITY);

            Stub stub(256);
            stub.Byte(0x9C);                                          // pushfd
            stub.Byte(0xFF).Byte(0x05).At(&sunCopyCalls);             // inc dword ptr [sunCopyCalls]
            stub.Byte(0x9D);                                          // popfd
            for (int i = 0; i < 3; ++i)
            {
                stub.Byte(0xD9).Byte(0x81).Word(entries + static_cast<std::uint32_t>(SUN_ENTRY_PLACE + 4 * i));
                stub.Byte(0xD9).Byte(0x1D).At(&sunSeen[i]);           // fld [ecx + the place], fstp [sunSeen]
            }
            stub.Byte(0x89).Byte(0x0D).At(&sunEntryOffset);           // mov [sunEntryOffset], ecx
            stub.Byte(0xD9).Byte(0x81).Word(sunEntryField);           // fld dword ptr [ecx + the visibility]
            stub.Byte(0xD9).Byte(0x15).At(&sunRaw);                   // fst dword ptr [sunRaw]
            stub.Byte(0xD8).Byte(0x0D).At(&sunGate);                  // fmul dword ptr [sunGate]
            stub.Byte(0xC3);                                          // ret
            if (!stub.Ok())
            {
                LOG_WARN("T6: the game's sun flare can't be scaled: no memory for the function that does it");
                return;
            }
            stub.Finish();

            // the game's fld (6 bytes) becomes a call to it and a nop
            const auto relative = static_cast<std::uint32_t>(stub.Address() - (site + 5));
            const std::uint8_t patch[6] = {0xE8,
                                           static_cast<std::uint8_t>(relative),
                                           static_cast<std::uint8_t>(relative >> 8),
                                           static_cast<std::uint8_t>(relative >> 16),
                                           static_cast<std::uint8_t>(relative >> 24),
                                           0x90};
            if (!WriteGameCode(site, patch, sizeof(patch)))
            {
                LOG_WARN("T6: the game's sun flare can't be scaled: the code at {:#x} can't be written", site);
                return;
            }
            sunGateInstalled = true;
            LOG_DEBUG("T6: the game's sun flare is scaled where it copies the sun's visibility ({:#x}, the entries' at "
                      "{:#x})",
                      site, entries);
        }

        // The game's draw of the flare (the call at 0x77113F of the function that eases it, 0x770F00: its alpha on the
        // stack at +4 as it's called, the size after it, its colour in edi) is made to go through a function that counts
        // it, keeps its alpha and size for the log, and scales the alpha by sunFlareGate before it goes on to the
        // game's own, with every register as it was (the alpha through the FPU's stack)
        void InstallSunFlareGate()
        {
            const std::uintptr_t field = GetGameAddresses().sunFlareDraw();
            const auto site = field - 1;
            auto* instruction = reinterpret_cast<std::uint8_t*>(site);
            if (IsBadReadPtr(instruction, 5) || instruction[0] != 0xE8)
            {
                LOG_WARN("T6: the game's sun flare's draw can't be scaled: the call at {:#x} isn't as it was found", site);
                return;
            }
            const auto target = site + 5 + *reinterpret_cast<const std::uint32_t*>(field);

            Stub stub(128);
            stub.Byte(0xFF).Byte(0x05).At(&sunDraws);                 // inc dword ptr [sunDraws]
            stub.Byte(0xD9).Byte(0x44).Byte(0x24).Byte(0x08);         // fld dword ptr [esp + 8]: the size
            stub.Byte(0xD9).Byte(0x1D).At(&sunDrawSize);              // fstp dword ptr [sunDrawSize]
            stub.Byte(0xD9).Byte(0x44).Byte(0x24).Byte(0x04);         // fld dword ptr [esp + 4]: the alpha
            stub.Byte(0xD9).Byte(0x15).At(&sunDrawAlpha);             // fst dword ptr [sunDrawAlpha]
            stub.Byte(0xD8).Byte(0x0D).At(&sunFlareGate);             // fmul dword ptr [sunFlareGate]
            stub.Byte(0xD9).Byte(0x5C).Byte(0x24).Byte(0x04);         // fstp dword ptr [esp + 4]
            stub.Jump(target);                                        // on to the game's
            if (!stub.Ok())
            {
                LOG_WARN("T6: the game's sun flare's draw can't be scaled: no memory for the function that does it");
                return;
            }
            stub.Finish();

            const auto relative = static_cast<std::uint32_t>(stub.Address() - (site + 5));
            const std::uint8_t patch[4] = {static_cast<std::uint8_t>(relative), static_cast<std::uint8_t>(relative >> 8),
                                           static_cast<std::uint8_t>(relative >> 16),
                                           static_cast<std::uint8_t>(relative >> 24)};
            if (!WriteGameCode(field, patch, sizeof(patch)))
            {
                LOG_WARN("T6: the game's sun flare's draw can't be scaled: the code at {:#x} can't be written", site);
                return;
            }
            sunDrawGateInstalled = true;
            LOG_DEBUG("T6: the game's sun flare's draw is scaled (the call at {:#x} to {:#x}, now to {:#x})", site, target,
                      stub.Address());
        }

        // The game's own answer to how much of an entry is in view, for the effects' flares (the function at 0x7532B0:
        // the entry's number on the stack, its visibility from fld dword ptr [eax + the visibility], eax the entry's
        // place from the table's start) has that fld made a call to a function that counts it, keeps the last entry
        // asked for and what it gave, and multiplies it by the entry's flareGates: the number it is given is how much
        // of the flare the game's own easing then takes it to be in view. (An entry past the table's end is as the
        // game has it.)
        void InstallFlareGate()
        {
            const std::uintptr_t field = GetGameAddresses().pointVisibilityRead();
            const auto site = field - 2;
            auto* instruction = reinterpret_cast<std::uint8_t*>(site);
            if (IsBadReadPtr(instruction, 6) || instruction[0] != 0xD9 || instruction[1] != 0x80)
            {
                LOG_WARN("T6: the game's effects' flares can't be scaled: the function at {:#x} isn't as it was found",
                         site);
                return;
            }
            const std::uint32_t visibility = *reinterpret_cast<const std::uint32_t*>(field);
            flareTable = visibility - static_cast<std::uint32_t>(SUN_ENTRY_VISIBILITY);
            for (auto& entry : flareGates)
                entry[0] = 1.0f;
            for (auto& eased : flareEased)
                eased = 1.0f;

            Stub stub(128);
            stub.Byte(0xFF).Byte(0x05).At(&flareReads);               // inc dword ptr [flareReads]
            stub.Byte(0xA3).At(&flareLastOffset);                     // mov [flareLastOffset], eax
            stub.Byte(0xD9).Byte(0x80).Word(visibility);              // fld dword ptr [eax + the visibility]
            stub.Byte(0xD9).Byte(0x15).At(&flareRaw);                 // fst dword ptr [flareRaw]
            stub.Byte(0x3D).Word(FLARE_ENTRIES * static_cast<std::uint32_t>(SUN_ENTRY_SIZE));  // cmp eax, the table's size
            stub.Byte(0x73).Byte(0x06);                               // jae the ret: not an entry of the table
            stub.Byte(0xD8).Byte(0x88).At(&flareGates[0][0]);         // fmul dword ptr [eax + flareGates]
            stub.Byte(0xC3);                                          // ret
            if (!stub.Ok())
            {
                LOG_WARN("T6: the game's effects' flares can't be scaled: no memory for the function that does it");
                return;
            }
            stub.Finish();

            // the game's fld (6 bytes) becomes a call to it and a nop
            const auto relative = static_cast<std::uint32_t>(stub.Address() - (site + 5));
            const std::uint8_t patch[6] = {0xE8,
                                           static_cast<std::uint8_t>(relative),
                                           static_cast<std::uint8_t>(relative >> 8),
                                           static_cast<std::uint8_t>(relative >> 16),
                                           static_cast<std::uint8_t>(relative >> 24),
                                           0x90};
            if (!WriteGameCode(site, patch, sizeof(patch)))
            {
                LOG_WARN("T6: the game's effects' flares can't be scaled: the code at {:#x} can't be written", site);
                return;
            }
            flareGateInstalled = true;
            LOG_DEBUG("T6: the game's effects' flares are scaled where it asks for an entry's visibility ({:#x}, the "
                      "entries' at {:#x})",
                      site, flareTable);
        }

        // The effects' step for an flare's easing (the mov at 0x810B7C: ecx from [ebx + 0x2C8], the effects' system's
        // milliseconds of the frame) becomes a call to a function that keeps what it was and, where it is 0, gives
        // flareStepMs instead (which is 0, the game's own, unless the gate is on)
        void InstallFlareStep()
        {
            const std::uintptr_t field = GetGameAddresses().flareElapsedRead();
            const auto site = field - 2;
            const auto* instruction = reinterpret_cast<const std::uint8_t*>(site);
            constexpr std::uint8_t expected[6] = {0x8B, 0x8B, 0xC8, 0x02, 0x00, 0x00};
            if (IsBadReadPtr(instruction, sizeof(expected)) || std::memcmp(instruction, expected, sizeof(expected)) != 0)
            {
                LOG_WARN("T6: the effects' flares can't be eased in a stopped time: the code at {:#x} isn't as it was found",
                         site);
                return;
            }

            Stub stub(64);
            stub.Byte(0x8B).Byte(0x8B).Word(0x2C8);                   // mov ecx, [ebx + 0x2C8]: the game's own step
            stub.Byte(0x89).Byte(0x0D).At(&flareGameStep);            // mov [flareGameStep], ecx
            stub.Byte(0x85).Byte(0xC9);                               // test ecx, ecx
            stub.Byte(0x7F).Byte(0x0C);                               // jg the ret: the game has a step
            stub.Byte(0xFF).Byte(0x05).At(&flareSubstituted);         // inc dword ptr [flareSubstituted]
            stub.Byte(0x8B).Byte(0x0D).At(&flareStepMs);              // mov ecx, [flareStepMs]
            stub.Byte(0xC3);                                          // ret
            if (!stub.Ok())
            {
                LOG_WARN("T6: the effects' flares can't be eased in a stopped time: no memory for the function that does it");
                return;
            }
            stub.Finish();

            // the game's mov (6 bytes) becomes a call to it and a nop
            const auto relative = static_cast<std::uint32_t>(stub.Address() - (site + 5));
            const std::uint8_t patch[6] = {0xE8,
                                           static_cast<std::uint8_t>(relative),
                                           static_cast<std::uint8_t>(relative >> 8),
                                           static_cast<std::uint8_t>(relative >> 16),
                                           static_cast<std::uint8_t>(relative >> 24),
                                           0x90};
            if (!WriteGameCode(site, patch, sizeof(patch)))
            {
                LOG_WARN("T6: the effects' flares can't be eased in a stopped time: the code at {:#x} can't be written", site);
                return;
            }
            flareStepInstalled = true;
            LOG_DEBUG("T6: the effects' flares are eased by the frame's real time where the game's step is 0 ({:#x})", site);
        }

        void InstallSunGate()
        {
            InstallSunVisibilityGate();
            InstallSunFlareGate();
            InstallFlareGate();
            InstallFlareStep();
        }

        // the effects' flares as the game has them
        void ResetFlareGates()
        {
            for (auto& entry : flareGates)
                entry[0] = 1.0f;
            for (auto& eased : flareEased)
                eased = 1.0f;
        }

        // the sun as the game has it, or the gate's off
        void ResetGameSun()
        {
            sunGate = 1.0f;
            sunFlareGate = 1.0f;
            ResetFlareGates();
            flareStepMs = 0;
            Components::LensFlare::SetGameSunPosition(std::nullopt);
        }

        // a direction as a unit vector, none where it isn't one
        std::optional<glm::vec3> AsUnit(const glm::vec3& direction)
        {
            const float length = glm::length(direction);
            if (!std::isfinite(length) || length < 0.5f || length > 1.5f)
                return std::nullopt;
            return direction / length;
        }

        // An entry of the game's point visibilities: its place, which is a direction at infinity (the sun's: the game
        // puts its quad at the far depth, so that the samples that pass are the sky's) or, where its byte at +2 is set (an
        // effect's flare is), a point of the world (the quad at its depth, a little in front of it). The direction to it
        // from the camera and how far it is, its size, what the game's own check made of how much of it is in view, and
        // whether it has made its occlusion queries
        struct PointEntry
        {
            int index = 0;
            bool point = false;
            glm::vec3 place{0.0f};
            glm::vec3 direction{0.0f, 0.0f, 1.0f};
            float distance = 0.0f;
            float size = 0.0f;
            float visibility = 0.0f;
            bool queried = false;
        };

        // the entries in use that have a place (those the game asks the sky about each frame), in the table's order;
        // how many there are
        int ReadPointEntries(std::array<PointEntry, FLARE_ENTRIES>& entries, const glm::vec3& camera)
        {
            int count = 0;
            if (!flareTable)
                return count;
            const auto* table = reinterpret_cast<const std::uint8_t*>(flareTable);
            if (IsBadReadPtr(table, FLARE_ENTRIES * SUN_ENTRY_SIZE))
                return count;
            for (int i = 0; i < FLARE_ENTRIES; ++i)
            {
                const auto* bytes = table + i * SUN_ENTRY_SIZE;
                if (bytes[0] == 0 || bytes[3] == 0)
                    continue;
                PointEntry entry;
                entry.index = i;
                entry.point = bytes[2] != 0;
                entry.place = glm::make_vec3(reinterpret_cast<const float*>(bytes + SUN_ENTRY_PLACE));
                const glm::vec3 toPlace = entry.point ? entry.place - camera : entry.place;
                entry.distance = glm::length(toPlace);
                if (!std::isfinite(entry.distance) || entry.distance < 0.001f)
                    continue;
                entry.direction = toPlace / entry.distance;
                entry.size = *reinterpret_cast<const float*>(bytes + 0x10);
                entry.visibility = *reinterpret_cast<const float*>(bytes + SUN_ENTRY_VISIBILITY);
                entry.queried = *reinterpret_cast<const std::uint32_t*>(bytes + 0x24) != 0 ||
                                *reinterpret_cast<const std::uint32_t*>(bytes + 0x28) != 0;
                entries[count++] = entry;
            }
            return count;
        }

        // An effect's flare is the sky's where it is a point far off (a lamp's or a muzzle's, near the camera, is left to
        // the game, whose check of a point at its own depth is right for it); a direction at infinity always is
        constexpr float SKY_DISTANCE = 1500.0f;
        constexpr int MAX_SKY_FLARES = 8;

        // Each frame in a film, as the view is written: where the game's sun is on the picture (for the depth buffer's
        // look at it), and from that and the map's collision, what the game's flares are scaled by: the world's sun
        // (sunGate and sunFlareGate), and the effects' flares in the sky (flareGates), which is where the sun is drawn
        // when the world has none on
        void UpdateGameSun(const Structures::refdef_t& refdef)
        {
            if (!sunGateInstalled && !sunDrawGateInstalled && !flareGateInstalled)
                return;
            const auto now = GetTickCount64();

            // whether the game's functions are running, as the counts they keep go up
            static std::uint32_t lastCopyCalls = 0, lastDraws = 0, lastReads = 0;
            static std::uint64_t copyCalledAt = 0, drawnAt = 0, readAt = 0;
            const std::uint32_t copyCalls = sunCopyCalls, draws = sunDraws, reads = flareReads;
            if (copyCalls != lastCopyCalls)
            {
                lastCopyCalls = copyCalls;
                copyCalledAt = now;
            }
            if (draws != lastDraws)
            {
                lastDraws = draws;
                drawnAt = now;
            }
            if (reads != lastReads)
            {
                lastReads = reads;
                readAt = now;
            }
            const bool copyRuns = copyCalledAt != 0 && now - copyCalledAt < 1000;
            const bool flareDrawn = drawnAt != 0 && now - drawnAt < 1000;
            const bool flaresRead = readAt != 0 && now - readAt < 1000;

            // where the world's sun is: as the game's own copy of it has it, else by the dvar its direction is made from
            // (r_sun_fx_position's angles, as 0x761700 makes it), else as the world has it. (Not r_lightTweakSunDirection,
            // the light's: where the sun is drawn isn't always where it shines from)
            const glm::vec3 seen(sunSeen[0], sunSeen[1], sunSeen[2]);
            const auto fromCopy = copyRuns ? AsUnit(seen) : std::nullopt;
            const auto angles = Functions::GetDvarVec3("r_sun_fx_position");
            // (angles of 0 0 0 are the dvar as it is where the map doesn't set it: that's not where the sun is)
            const auto fromDvar =
                angles && glm::length(*angles) > 0.001f ? AsUnit(MathUtils::AnglesToAxis(*angles)[0]) : std::nullopt;
            const auto world = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().rgpWorld());
            const bool worldReadable =
                world && !IsBadReadPtr(world + WORLD_SUN_ON, WORLD_SUN_DIRECTION - WORLD_SUN_ON + 3 * sizeof(float));
            const int worldOn = worldReadable ? world[WORLD_SUN_ON] : -1;
            const glm::vec3 worldDirection =
                worldReadable ? glm::make_vec3(reinterpret_cast<const float*>(world + WORLD_SUN_DIRECTION)) : glm::vec3(0.0f);
            const auto fromWorld = worldOn > 0 ? AsUnit(worldDirection) : std::nullopt;
            const auto toSun = fromCopy ? fromCopy : fromDvar ? fromDvar : fromWorld;
            const char* source = fromCopy ? "the game's copy" : fromDvar ? "r_sun_fx_position" : fromWorld ? "the world" : "none";

            // the effects' flares: the entries with a place, and of them the sky's (not the world sun's own, which are
            // the sun's gate's)
            const auto origin = glm::make_vec3(refdef.vieworg);
            std::array<PointEntry, FLARE_ENTRIES> entries;
            const int entryCount = ReadPointEntries(entries, origin);
            const auto worldSunUnit = fromCopy ? fromCopy : fromWorld;
            std::array<int, MAX_SKY_FLARES> sky{};
            int skyCount = 0;
            for (int i = 0; i < entryCount; ++i)
            {
                const auto& entry = entries[i];
                if (entry.point ? entry.distance < SKY_DISTANCE
                                : worldSunUnit && glm::dot(entry.direction, *worldSunUnit) > 0.9999f)
                    continue;
                if (skyCount < MAX_SKY_FLARES)
                    sky[skyCount++] = i;
            }
            static int probeEntry = -1;

            // the log, now and then: what each of those said and what the game's functions have been doing, with what
            // was worked out from them (the state of it, which the paths below give)
            static std::uint64_t loggedAt = 0;
            const bool logNow = now - loggedAt >= 2000;
            if (logNow)
                loggedAt = now;
            const auto log = [&](const std::string& state) {
                if (!logNow)
                    return;
                std::string entry = "no entry read yet";
                const std::uint32_t offset = sunEntryOffset;
                if (offset != 0xFFFFFFFF && offset % SUN_ENTRY_SIZE == 0)
                {
                    const auto address = sunEntryField - SUN_ENTRY_VISIBILITY + offset;
                    const auto* bytes = reinterpret_cast<const std::uint8_t*>(address);
                    if (!IsBadReadPtr(bytes, SUN_ENTRY_SIZE))
                        entry = std::format("entry {}: queries {}/{}, size {:.1f}", offset / SUN_ENTRY_SIZE,
                                            *reinterpret_cast<const std::uint32_t*>(bytes + 0x24) ? "made" : "none",
                                            *reinterpret_cast<const std::uint32_t*>(bytes + 0x28) ? "made" : "none",
                                            *reinterpret_cast<const float*>(bytes + 0x10));
                }
                LOG_DEBUG("T6: the game's sun flare: {}. The sun from {}{}; the game's copy of the visibility ran {} times{}, "
                          "copied the direction ({:.2f} {:.2f} {:.2f}), its check gave {:.2f} ({}); the flare was drawn {} "
                          "times{}, its alpha {:.3f}, size {:.3f}; r_sun_fx_position {}; the world at {:#x}: on {}, "
                          "direction ({:.2f} {:.2f} {:.2f}); the scales: visibility {:.2f}, flare {:.2f}",
                          state, source,
                          toSun ? std::format(" ({:.2f} {:.2f} {:.2f})", toSun->x, toSun->y, toSun->z) : std::string(),
                          copyCalls, copyRuns ? "" : " (not lately)", seen.x, seen.y, seen.z, static_cast<float>(sunRaw),
                          entry, draws, flareDrawn ? "" : " (not lately)", static_cast<float>(sunDrawAlpha),
                          static_cast<float>(sunDrawSize),
                          angles ? std::format("({:.1f} {:.1f} {:.1f})", angles->x, angles->y, angles->z)
                                 : std::string("not found"),
                          reinterpret_cast<std::uintptr_t>(world), worldOn, worldDirection.x, worldDirection.y,
                          worldDirection.z, static_cast<float>(sunGate), static_cast<float>(sunFlareGate));

                // the effects' flares, the first few of the entries with a place
                std::string listing;
                for (int i = 0; i < entryCount && i < 6; ++i)
                {
                    const auto& e = entries[i];
                    const bool isSky = std::find(sky.begin(), sky.begin() + skyCount, i) != sky.begin() + skyCount;
                    listing += std::format("; entry {}, {} at ({:.2f} {:.2f} {:.2f}) {:.0f} away{}, size {:.1f}, its check "
                                           "{:.2f} (queries {}), the scale {:.2f}{}",
                                           e.index, e.point ? "a point" : "a direction", e.place.x, e.place.y, e.place.z,
                                           e.distance, isSky ? " (the sky's)" : "", e.size, e.visibility,
                                           e.queried ? "made" : "none",
                                           static_cast<float>(flareGates[e.index][0]),
                                           e.index == probeEntry ? ", looked at by the depth buffer" : "");
                }
                const std::uint32_t last = flareLastOffset;
                LOG_DEBUG("T6: the game's flares of the effects: {} entries with a place, {} of them the sky's; the game "
                          "asked for an entry's visibility {} times{}, the last for entry {} (it gave {:.2f}); the step they "
                          "ease by: the game's was {} ms the last time, and 0 {} times, the frame's real {} ms stood in{}",
                          entryCount, skyCount, reads, flaresRead ? "" : " (not lately)",
                          last != 0xFFFFFFFF ? static_cast<int>(last / SUN_ENTRY_SIZE) : -1, static_cast<float>(flareRaw),
                          static_cast<int>(flareGameStep), static_cast<std::uint32_t>(flareSubstituted),
                          static_cast<std::uint32_t>(flareStepMs), listing);
            };

            if (!PreferencesConfiguration::Get().hideGameSunFlare)
            {
                ResetGameSun();
                log("hiding it is off in the Preferences");
                return;
            }

            // the effects' flares ease by the frame's real time where the game's step is 0 (the time stopped)
            static std::chrono::steady_clock::time_point stepAt{};
            const auto tick = std::chrono::steady_clock::now();
            const float stepped = stepAt.time_since_epoch().count() != 0
                                      ? std::chrono::duration<float, std::milli>(tick - stepAt).count()
                                      : 0.0f;
            stepAt = tick;
            flareStepMs = static_cast<std::uint32_t>(std::clamp(std::lround(stepped), 1L, 100L));

            if (!(refdef.tanHalfFovX > 0.0f) || !(refdef.tanHalfFovY > 0.0f))
            {
                ResetGameSun();
                log("the view has no field of view yet");
                return;
            }

            // where a direction is on the picture (as the lens flare's sun is put), none while it's behind the camera
            const auto axis = glm::make_mat3x3(&refdef.viewaxis[0][0]);
            const auto onPicture = [&](const glm::vec3& direction) -> std::optional<glm::vec2> {
                const float forward = glm::dot(direction, axis[0]);
                if (forward <= 0.01f)
                    return std::nullopt;
                const float x = -glm::dot(direction, axis[1]) / forward / refdef.tanHalfFovX;
                const float y = glm::dot(direction, axis[2]) / forward / refdef.tanHalfFovY;
                return glm::vec2(0.5f + 0.5f * x, 0.5f - 0.5f * y);
            };

            // what the depth buffer looks at: the world's sun where the game draws it so; else the effects' flare in
            // the sky that's in front of the camera (the one it had if that still is, else the biggest); else the sun's
            // direction by the dvar or the world
            int probeSky = -1;
            if (!fromCopy)
            {
                for (int s = 0; s < skyCount; ++s)
                {
                    const auto& entry = entries[sky[s]];
                    if (!onPicture(entry.direction))
                        continue;
                    if (entry.index == probeEntry)
                    {
                        probeSky = s;
                        break;
                    }
                    if (probeSky < 0 || entry.size > entries[sky[probeSky]].size)
                        probeSky = s;
                }
            }
            probeEntry = probeSky >= 0 ? entries[sky[probeSky]].index : -1;
            std::optional<glm::vec3> probeDirection = fromCopy;
            if (probeSky >= 0)
                probeDirection = entries[sky[probeSky]].direction;
            else if (!probeDirection)
                probeDirection = toSun;
            const auto uv = probeDirection ? onPicture(*probeDirection) : std::nullopt;
            Components::LensFlare::SetGameSunPosition(uv);
            const auto open = Components::LensFlare::GameSunInTheOpen();

            // the map's collision between the camera and a direction: a wall, a prop or the ground the ray meets within
            // reach (not the sky's brush, which it ends on in the open)
            constexpr float REACH = 5000.0f;
            const auto trace = [&](const glm::vec3& direction, float distance) {
                return Functions::TraceMapSurface(origin, origin + direction * std::min(distance, REACH));
            };
            const auto blockedBy = [](const std::optional<Functions::MapHit>& hit) {
                return hit && (hit->flags & SURFACE_SKY) == 0;
            };

            // the world's sun: the depth buffer's look is what's seen, props and all (more than half of the taps' sky is
            // the sun in the open, as the game's own check of a part of its square is not counted twice); else the
            // collision's
            std::optional<Functions::MapHit> sunHit;
            float gate = 1.0f;
            if (toSun)
            {
                sunHit = trace(*toSun, REACH);
                gate = (probeSky < 0 && open) ? std::clamp(*open * 2.0f, 0.0f, 1.0f) : blockedBy(sunHit) ? 0.0f : 1.0f;
            }
            sunGate = gate;

            // what the flare is drawn with follows it, eased (out in about a tenth of a second, in in a few)
            static std::uint64_t easedAt = 0;
            const float elapsed = easedAt ? std::clamp(static_cast<float>(now - easedAt) / 1000.0f, 0.0f, 0.1f) : 0.0f;
            easedAt = now;
            const auto ease = [&](float current, float target) {
                const float rate = target < current ? 12.0f : 4.0f;
                float eased = std::clamp(current + (target - current) * (1.0f - std::exp(-rate * elapsed)), 0.0f, 1.0f);
                if (target <= 0.0f && eased < 0.01f)
                    eased = 0.0f;
                return eased;
            };
            sunFlareGate = ease(sunFlareGate, gate);

            // the effects' flares in the sky, each the same: by the depth buffer for the one it looks at, by the
            // collision for the others (all the entries are written, those that aren't a sky flare's as the game has them)
            std::array<bool, FLARE_ENTRIES> gated{};
            for (int s = 0; s < skyCount; ++s)
            {
                const auto& entry = entries[sky[s]];
                // (a point of the world is looked for as far as itself, and a little short of it)
                const float target = (s == probeSky && open) ? std::clamp(*open * 2.0f, 0.0f, 1.0f)
                                     : blockedBy(trace(entry.direction, entry.point ? entry.distance - 16.0f : REACH)) ? 0.0f
                                                                                                                      : 1.0f;
                flareEased[entry.index] = ease(flareEased[entry.index], target);
                gated[entry.index] = true;
            }
            for (int i = 0; i < FLARE_ENTRIES; ++i)
            {
                if (!gated[i])
                    flareEased[i] = 1.0f;
                flareGates[i][0] = flareEased[i];
            }

            log(std::format("{}; the depth buffer finds {} of it in the open; the map's collision {}",
                            uv ? std::format("it's at ({:.3f} {:.3f}) on the picture", uv->x, uv->y)
                               : std::string("it's behind the camera or not found"),
                            open ? std::format("{:.0f}%", *open * 100.0f) : std::string("nothing yet"),
                            sunHit ? std::format("has something {:.0f} units away (surface flags {:#x}){}",
                                                 glm::distance(origin, sunHit->point), sunHit->flags,
                                                 blockedBy(sunHit) ? "" : ", the sky's")
                                   : std::string("is clear or not looked at")));
        }

        // For the lens flare, as the view is written: where the sun is on the picture (its direction from
        // r_lightTweakSunDirection's angles, towards the sky: the sun is taken to be above the horizon), and the depth
        // buffer's view ($scene_depth, the 12th render target image) for what's in front of it
        void ReportSun(const Structures::refdef_t& refdef)
        {
            if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_LensFlare))
                return;
            // (looked for again every second until it's found: the images may not be there yet the first time, and the
            // flare can't tell what's in front of the sun without it)
            static ID3D11ShaderResourceView* const* depth = nullptr;
            static std::uint64_t depthLookedAt = 0;
            const auto now = GetTickCount64();
            if (!depth && (depthLookedAt == 0 || now - depthLookedAt >= 1000))
            {
                static int misses = 0;
                depthLookedAt = now;
                const auto image = GetGameAddresses().renderTargetImages() + 11 * 0x50;
                const auto name = *reinterpret_cast<const char* const*>(image + 0x48);
                if (name && !IsBadReadPtr(name, 16) && std::strcmp(name, "$scene_depth") == 0)
                {
                    depth = reinterpret_cast<ID3D11ShaderResourceView* const*>(image);
                    LOG_INFO("T6: the lens flare's depth buffer is the game's $scene_depth image (found after {} "
                             "tries)",
                             misses + 1);
                }
                else if (misses++ % 10 == 0)
                {
                    LOG_WARN("T6: the game's $scene_depth image wasn't found (the 12th render target image is \"{}\"): "
                             "the lens flare can't hide behind things",
                             name && !IsBadReadPtr(name, 16) ? name : "unreadable");
                }
            }
            Components::LensFlare::SetDepthBuffer(depth, Functions::GetDvarNumber("r_znear").value_or(4.0f));

            const auto angles = Functions::GetDvarVec3("r_lightTweakSunDirection");
            if (!angles || refdef.tanHalfFovX <= 0.0f || refdef.tanHalfFovY <= 0.0f)
            {
                Components::LensFlare::SetSunPosition(std::nullopt);
                return;
            }
            auto toSun = MathUtils::AnglesToAxis(*angles)[0];
            if (toSun.z < 0.0f)
                toSun = -toSun;
            const auto axis = glm::make_mat3x3(&refdef.viewaxis[0][0]);
            const float forward = glm::dot(toSun, axis[0]);
            // (what the flare's sun is, now and then, for the log: set it beside the editor's own mark of the sun)
            static std::uint64_t sunLoggedAt = 0;
            const bool logSun = now - sunLoggedAt >= 2000;
            if (logSun)
                sunLoggedAt = now;
            if (forward <= 0.01f)
            {
                if (logSun)
                    LOG_DEBUG("T6: the flare's sun: angles ({:.1f} {:.1f} {:.1f}), toward the sky ({:.2f} {:.2f} {:.2f}), "
                              "behind the camera",
                              angles->x, angles->y, angles->z, toSun.x, toSun.y, toSun.z);
                Components::LensFlare::SetSunPosition(std::nullopt);
                return;
            }
            // (the view's axes: forward, left, up)
            const float x = -glm::dot(toSun, axis[1]) / forward / refdef.tanHalfFovX;
            const float y = glm::dot(toSun, axis[2]) / forward / refdef.tanHalfFovY;
            const glm::vec2 uv(0.5f + 0.5f * x, 0.5f - 0.5f * y);
            if (logSun)
                LOG_DEBUG("T6: the flare's sun: angles ({:.1f} {:.1f} {:.1f}), toward the sky ({:.2f} {:.2f} {:.2f}), "
                          "at ({:.3f} {:.3f}) on the picture (the view looks ({:.2f} {:.2f} {:.2f}), tan {:.3f} {:.3f})",
                          angles->x, angles->y, angles->z, toSun.x, toSun.y, toSun.z, uv.x, uv.y, axis[0].x, axis[0].y,
                          axis[0].z, refdef.tanHalfFovX, refdef.tanHalfFovY);
            Components::LensFlare::SetSunPosition(uv);
        }

        void WriteRefdef()
        {
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto cg = GetCg();
            if (!cg)
                return;

            auto& refdef = *reinterpret_cast<Structures::refdef_t*>(cg + Structures::CG_REFDEF);
            auto& camera = Components::CameraManager::Get().GetActiveCamera();
            if (!camera)
                return;

            const auto& state = frameState;
            if (!state.isModControlled)
            {
                // the game's view: the editor's camera follows it (unless the UI switched to a flown one meanwhile)
                if (camera->IsModControlledCameraMode())
                    return;
                // (the view this frame already shaken: the theater's camera didn't write it again since)
                if (shakenView && glm::make_vec3(refdef.vieworg) == *shakenView)
                    return;
                camera->GetPosition() = glm::make_vec3(refdef.vieworg);
                camera->GetRotation() = MathUtils::AxisToAngles(glm::make_mat3x3(&refdef.viewaxis[0][0]));
                camera->GetFov() = glm::degrees(std::atan(refdef.tanHalfFovX) * 2.0f);

                // the camera shake over the game's view too
                const auto shake = Components::CameraShake::Evaluate(Components::Playback::GetTimelineTick());
                if (shake.rotation != glm::vec3(0.0f) || shake.position != glm::vec3(0.0f))
                {
                    const auto shaken = ShakeView(camera->GetPosition(), camera->GetRotation(), shake);
                    WriteView(refdef, cg, shaken.first, shaken.second);
                    shakenView = shaken.first;
                }
                return;
            }

            // the camera shake, by the film's time (Components::CameraShake)
            const auto shake = Components::CameraShake::Evaluate(Components::Playback::GetTimelineTick());
            const auto [position, rotation] = ShakeView(state.position, state.rotation, shake);
            const auto fov = state.fov;

            WriteView(refdef, cg, position, rotation);

            // the FOV across (the lens's when it sets one: its focal length's, or as wide as a fisheye needs), and the
            // height as the game had it for its own view: the picture's shape stays the game's (the refdef's width and
            // height aren't known to be what they're taken for, and gave the wrong shape)
            if (fov > 1.0f && fov < 179.0f && refdef.tanHalfFovX > 0.0f && refdef.tanHalfFovY > 0.0f)
            {
                const auto aspect = refdef.tanHalfFovY / refdef.tanHalfFovX;
                refdef.tanHalfFovX = std::tan(glm::radians(fov) * 0.5f);
                if (const auto lens = Components::Lens::RenderTanHalfX(aspect))
                    refdef.tanHalfFovX = *lens;
                refdef.tanHalfFovY = refdef.tanHalfFovX * aspect;
            }
        }

        // the editor's view written, then where the sun is in it (each write, the last one of the frame counting)
        void UpdateRefdef()
        {
            WriteRefdef();
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            if (const auto cg = GetCg())
            {
                const auto& refdef = *reinterpret_cast<const Structures::refdef_t*>(cg + Structures::CG_REFDEF);
                // the view, for what screen effects follow (Components::Tracking)
                Components::Tracking::View view;
                view.position = glm::make_vec3(refdef.vieworg);
                view.axis = glm::make_mat3x3(&refdef.viewaxis[0][0]);
                view.tanHalfFovX = refdef.tanHalfFovX;
                view.tanHalfFovY = refdef.tanHalfFovY;
                Components::Tracking::SetView(view);
                auto& exportScene = Components::SceneExport::Get();
                if (exportScene.Active() && std::isfinite(view.tanHalfFovX) && std::isfinite(view.tanHalfFovY) &&
                    view.tanHalfFovX > 0.0f && view.tanHalfFovY > 0.0f)
                {
                    const auto aspect = view.tanHalfFovX / view.tanHalfFovY;
                    if (aspect > 0.1f && aspect < 10.0f)
                    {
                        Components::SceneExport::Frame frame;
                        constexpr auto height = 10000;
                        frame.projection = {view.tanHalfFovX, view.tanHalfFovY,
                                            static_cast<int>(std::lround(height * aspect)), height};
                        const auto rotation = MathUtils::AxisToAngles(view.axis);
                        frame.camera = {static_cast<float>(frame.projection.LegacyDegrees()), view.position.x,
                                        view.position.y, view.position.z, rotation.x, rotation.y, rotation.z};
                        frame.demoTick = Mod::GetGameInterface()->GetDemoInfo().gameTick;
                        frame.povClient = FirstPersonClient().value_or(-1);
                        frame.actorTick = Components::Playback::GetActorTick();
                        std::memcpy(frame.cameraAxes.data(), refdef.viewaxis, sizeof(refdef.viewaxis));
                        exportScene.SetCamera(std::move(frame));
                    }
                }
                ReportSun(refdef);
                UpdateGameSun(refdef);
            }
        }

        void __cdecl CG_CalcViewValues_Hook(int localClientNum)
        {
            if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
            {
                // the bones the UI asked for, looked up here on the client's thread
                Bones::Update();
                frameState = GetCameraState();
                shakenView.reset();
                UpdateTheaterCameraMode(localClientNum);
            }
            else
            {
                frameState = {};
                savedTheaterMode.reset();
                // (the game's own sun flare as it is, outside a film)
                ResetGameSun();
            }

            CG_CalcViewValues_Trampoline(localClientNum);
            UpdateRefdef();
            // the scene's actors and props, then its lights (which can be on the actors' bones, as drawn this frame),
            // as the effects add theirs this frame
            Props::AddToScene();
            if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
                Lights::AddToScene(FirstPersonClient());
        }

        // The theater's camera writes the view again after CG_CalcViewValues (in its third person, free and dolly
        // modes), so the editor's is written after it too: the last writer before the frame copies the refdef out
        // for the renderer (0x4F7E70). With the editor's camera following the game's, it follows the theater's.
        void __cdecl CG_TheaterCamera_Hook(int localClientNum)
        {
            CG_TheaterCamera_Trampoline(localClientNum);
            UpdateRefdef();
        }

        // In the free camera (which the theater is in while the editor flies the camera), the frame runs the theater's
        // free camera after that, which writes the view once more; and another view (0x6D8EF0) can too
        void __cdecl CG_TheaterFreeCamera_Hook(int localClientNum)
        {
            CG_TheaterFreeCamera_Trampoline(localClientNum);
            UpdateRefdef();
        }

        void __cdecl CG_OtherView_Hook(int localClientNum)
        {
            CG_OtherView_Trampoline(localClientNum);
            UpdateRefdef();
        }
    }  // namespace

    void Install()
    {
        Components::SceneExport::Get().SetSupported(
            GetGameAddresses().R_AddDObjToScene() == GR::SceneSampler43::GameBase() + 0x3269c0 &&
            GR::SceneSampler43::SupportsCurrentGame());
        if (Components::SceneExport::Get().Supported())
            GR::FxSprites::Install();
        HookManager::CreateHook(GetGameAddresses().CG_CalcViewValues(),
                                reinterpret_cast<std::uintptr_t>(CG_CalcViewValues_Hook),
                                reinterpret_cast<std::uintptr_t*>(&CG_CalcViewValues_Trampoline));
        HookManager::CreateHook(GetGameAddresses().CG_TheaterCamera(),
                                reinterpret_cast<std::uintptr_t>(CG_TheaterCamera_Hook),
                                reinterpret_cast<std::uintptr_t*>(&CG_TheaterCamera_Trampoline));
        HookManager::CreateHook(GetGameAddresses().CG_TheaterFreeCamera(),
                                reinterpret_cast<std::uintptr_t>(CG_TheaterFreeCamera_Hook),
                                reinterpret_cast<std::uintptr_t*>(&CG_TheaterFreeCamera_Trampoline));
        HookManager::CreateHook(GetGameAddresses().CG_OtherView(), reinterpret_cast<std::uintptr_t>(CG_OtherView_Hook),
                                reinterpret_cast<std::uintptr_t*>(&CG_OtherView_Trampoline));
        InstallSunGate();
        LOG_DEBUG("T6: hooked CG_CalcViewValues at {:#x}, the theater's camera at {:#x}, its free camera at {:#x} and "
                  "the other view at {:#x}",
                  GetGameAddresses().CG_CalcViewValues(), GetGameAddresses().CG_TheaterCamera(),
                  GetGameAddresses().CG_TheaterFreeCamera(), GetGameAddresses().CG_OtherView());
    }
}  // namespace IWXMVM::T6::Camera
