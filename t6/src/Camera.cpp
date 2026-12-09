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
        // truck in front of the sun: they showed over it. So the game's copy of that visibility into the view's state
        // is replaced by a short function of the editor's that scales it by sunGate, 0 to 1: how much of the sun is in
        // the open. That is the depth buffer's (D3D11's look at it round the sun, props and all, a few frames late), or
        // where that has none (the sun is off the picture, the depth wasn't found) the map's own collision between the
        // camera and the sun. The game eases its flare towards the visibility over its fade in and out, so a gate
        // that closes fades it out
        volatile float sunGate = 1.0f;
        // what the game's check gave, and the entry it was of (from the entries' start), as the function last read
        // them, for the log
        volatile float sunRaw = -1.0f;
        volatile std::uint32_t sunEntryOffset = 0xFFFFFFFF;
        // the first entry's visibility, where the game keeps them (an entry is 0x2C bytes)
        std::uint32_t sunEntryField = 0;
        bool sunGateInstalled = false;

        // the world's sun (rgp's world): on at +0x244, the direction towards it at +0x298
        constexpr std::size_t WORLD_SUN_ON = 0x244, WORLD_SUN_DIRECTION = 0x298;
        constexpr std::size_t SUN_ENTRY_SIZE = 0x2C, SUN_ENTRY_VISIBILITY = 0x14;
        // (the trace's surface flags: the sky's, as a brush of it that the sun's ray ends on is no wall)
        constexpr std::uint32_t SURFACE_SKY = 0x4;

        void InstallSunGate()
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

            // the function the copy calls (fld dword ptr [ecx + the entry's visibility]; fst dword ptr [sunRaw]; mov
            // [sunEntryOffset], ecx; fmul dword ptr [sunGate]; ret): the visibility is left on the FPU's stack for the
            // game's fstp as it was, and the flags are the game's own
            auto* stub = static_cast<std::uint8_t*>(
                VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
            if (!stub)
            {
                LOG_WARN("T6: the game's sun flare can't be scaled: no memory for the function that does it");
                return;
            }
            std::size_t size = 0;
            const auto byte = [&](std::uint8_t value) { stub[size++] = value; };
            const auto word = [&](std::uint32_t value) {
                std::memcpy(stub + size, &value, sizeof(value));
                size += sizeof(value);
            };
            const auto where = [](const volatile void* pointer) {
                return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(pointer));
            };
            byte(0xD9), byte(0x81), word(sunEntryField);
            byte(0xD9), byte(0x15), word(where(&sunRaw));
            byte(0x89), byte(0x0D), word(where(&sunEntryOffset));
            byte(0xD8), byte(0x0D), word(where(&sunGate));
            byte(0xC3);
            FlushInstructionCache(GetCurrentProcess(), stub, size);

            // the game's fld (6 bytes) becomes a call to it and a nop
            DWORD protection = 0;
            if (!VirtualProtect(instruction, 6, PAGE_EXECUTE_READWRITE, &protection))
            {
                LOG_WARN("T6: the game's sun flare can't be scaled: the code at {:#x} can't be written", site);
                return;
            }
            const auto relative = static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(stub) - (site + 5));
            instruction[0] = 0xE8;
            std::memcpy(instruction + 1, &relative, sizeof(relative));
            instruction[5] = 0x90;
            VirtualProtect(instruction, 6, protection, &protection);
            FlushInstructionCache(GetCurrentProcess(), instruction, 6);
            sunGateInstalled = true;
            LOG_DEBUG("T6: the game's sun flare is scaled where it copies the sun's visibility ({:#x}, the entries' at "
                      "{:#x})",
                      site, sunEntryField);
        }

        // the sun as the game has it, or the gate's off
        void ResetGameSun()
        {
            sunGate = 1.0f;
            Components::LensFlare::SetGameSunPosition(std::nullopt);
        }

        // Each frame in a film, as the view is written: where the game's sun is on the picture (for the depth buffer's
        // look at it), and from that and the map's collision, what the game's flare is scaled by
        void UpdateGameSun(const Structures::refdef_t& refdef)
        {
            if (!sunGateInstalled)
                return;
            const auto world = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().rgpWorld());
            std::optional<glm::vec3> toSun;
            if (world && !IsBadReadPtr(world + WORLD_SUN_ON, WORLD_SUN_DIRECTION - WORLD_SUN_ON + 3 * sizeof(float)) &&
                world[WORLD_SUN_ON] != 0)
            {
                const auto direction = glm::make_vec3(reinterpret_cast<const float*>(world + WORLD_SUN_DIRECTION));
                const float length = glm::length(direction);
                if (std::isfinite(length) && length > 0.5f && length < 1.5f)
                    toSun = direction / length;
            }
            if (!toSun || !PreferencesConfiguration::Get().hideGameSunFlare || !(refdef.tanHalfFovX > 0.0f) ||
                !(refdef.tanHalfFovY > 0.0f))
            {
                ResetGameSun();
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

            static std::uint64_t loggedAt = 0;
            const auto now = GetTickCount64();
            if (now - loggedAt >= 2000)
            {
                loggedAt = now;
                std::string entry = "no entry read yet";
                const auto offset = sunEntryOffset;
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
                LOG_DEBUG("T6: the game's sun flare: toward the sun ({:.2f} {:.2f} {:.2f}), {}; the game's own check gave "
                          "{:.2f} ({}); the depth buffer finds {} of it in the open; the map's collision {}; scaled by "
                          "{:.2f}",
                          toSun->x, toSun->y, toSun->z,
                          uv ? std::format("at ({:.3f} {:.3f}) on the picture", uv->x, uv->y) : std::string("behind the camera"),
                          static_cast<float>(sunRaw), entry,
                          open ? std::format("{:.0f}%", *open * 100.0f) : std::string("nothing yet"),
                          hit ? std::format("has something {:.0f} units away (surface flags {:#x}){}",
                                            glm::distance(origin, hit->point), hit->flags,
                                            blocked ? "" : ", the sky's")
                              : std::string("is clear"),
                          gate);
            }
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
