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

        void InstallSunGate()
        {
            InstallSunVisibilityGate();
            InstallSunFlareGate();
        }

        // the sun as the game has it, or the gate's off
        void ResetGameSun()
        {
            sunGate = 1.0f;
            sunFlareGate = 1.0f;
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

        // Each frame in a film, as the view is written: where the game's sun is on the picture (for the depth buffer's
        // look at it), and from that and the map's collision, what the game's flare is scaled by
        void UpdateGameSun(const Structures::refdef_t& refdef)
        {
            if (!sunGateInstalled && !sunDrawGateInstalled)
                return;
            const auto now = GetTickCount64();

            // whether the game's functions are running, as the counts they keep go up
            static std::uint32_t lastCopyCalls = 0, lastDraws = 0;
            static std::uint64_t copyCalledAt = 0, drawnAt = 0;
            const std::uint32_t copyCalls = sunCopyCalls, draws = sunDraws;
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
            const bool copyRuns = copyCalledAt != 0 && now - copyCalledAt < 1000;
            const bool flareDrawn = drawnAt != 0 && now - drawnAt < 1000;

            // where the sun is: as the game's own copy of it has it, else by the dvar its direction is made from
            // (r_sun_fx_position's angles, as 0x761700 makes it), else as the world has it. (Not r_lightTweakSunDirection,
            // the light's: where the sun is drawn isn't always where it shines from)
            const glm::vec3 seen(sunSeen[0], sunSeen[1], sunSeen[2]);
            const auto fromCopy = copyRuns ? AsUnit(seen) : std::nullopt;
            const auto angles = Functions::GetDvarVec3("r_sun_fx_position");
            const auto fromDvar = angles ? AsUnit(MathUtils::AnglesToAxis(*angles)[0]) : std::nullopt;
            const auto world = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().rgpWorld());
            const bool worldReadable =
                world && !IsBadReadPtr(world + WORLD_SUN_ON, WORLD_SUN_DIRECTION - WORLD_SUN_ON + 3 * sizeof(float));
            const int worldOn = worldReadable ? world[WORLD_SUN_ON] : -1;
            const glm::vec3 worldDirection =
                worldReadable ? glm::make_vec3(reinterpret_cast<const float*>(world + WORLD_SUN_DIRECTION)) : glm::vec3(0.0f);
            const auto fromWorld = worldOn > 0 ? AsUnit(worldDirection) : std::nullopt;
            const auto toSun = fromCopy ? fromCopy : fromDvar ? fromDvar : fromWorld;
            const char* source = fromCopy ? "the game's copy" : fromDvar ? "r_sun_fx_position" : fromWorld ? "the world" : "none";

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
            };

            if (!toSun)
            {
                ResetGameSun();
                log("no sun to be found, so the game's flare is as it is");
                return;
            }
            if (!PreferencesConfiguration::Get().hideGameSunFlare)
            {
                ResetGameSun();
                log("hiding it is off in the Preferences");
                return;
            }
            if (!(refdef.tanHalfFovX > 0.0f) || !(refdef.tanHalfFovY > 0.0f))
            {
                ResetGameSun();
                log("the view has no field of view yet");
                return;
            }

            // where it is on the picture (as the lens flare's sun is put), none while it's behind the camera
            const auto axis = glm::make_mat3x3(&refdef.viewaxis[0][0]);
            const float forward = glm::dot(*toSun, axis[0]);
            std::optional<glm::vec2> uv;
            if (forward > 0.01f)
            {
                const float x = -glm::dot(*toSun, axis[1]) / forward / refdef.tanHalfFovX;
                const float y = glm::dot(*toSun, axis[2]) / forward / refdef.tanHalfFovY;
                uv = glm::vec2(0.5f + 0.5f * x, 0.5f - 0.5f * y);
            }
            Components::LensFlare::SetGameSunPosition(uv);

            // the map's collision between the camera and the sun: a wall, a prop or the ground the sun's ray meets
            // within reach (not the sky's brush, which it ends on in the open)
            constexpr float REACH = 5000.0f;
            const auto origin = glm::make_vec3(refdef.vieworg);
            const auto hit = Functions::TraceMapSurface(origin, origin + *toSun * REACH);
            const bool blocked = hit && (hit->flags & SURFACE_SKY) == 0;

            // the depth buffer's look is what's seen, props and all (more than half of the taps' sky is the sun in the
            // open, as the game's own check of a part of its square is not counted twice); else the collision's
            const auto open = Components::LensFlare::GameSunInTheOpen();
            const float gate = open ? std::clamp(*open * 2.0f, 0.0f, 1.0f) : blocked ? 0.0f : 1.0f;
            sunGate = gate;

            // what the flare is drawn with follows it, eased (out in about a tenth of a second, in in a few)
            static std::uint64_t easedAt = 0;
            const float elapsed = easedAt ? std::clamp(static_cast<float>(now - easedAt) / 1000.0f, 0.0f, 0.1f) : 0.0f;
            easedAt = now;
            const float current = sunFlareGate;
            const float rate = gate < current ? 12.0f : 4.0f;
            float eased = std::clamp(current + (gate - current) * (1.0f - std::exp(-rate * elapsed)), 0.0f, 1.0f);
            if (gate <= 0.0f && eased < 0.01f)
                eased = 0.0f;
            sunFlareGate = eased;

            log(std::format("{}; the depth buffer finds {} of it in the open; the map's collision {}",
                            uv ? std::format("it's at ({:.3f} {:.3f}) on the picture", uv->x, uv->y)
                               : std::string("it's behind the camera"),
                            open ? std::format("{:.0f}%", *open * 100.0f) : std::string("nothing yet"),
                            hit ? std::format("has something {:.0f} units away (surface flags {:#x}){}",
                                              glm::distance(origin, hit->point), hit->flags,
                                              blocked ? "" : ", the sky's")
                                : std::string("is clear")));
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
