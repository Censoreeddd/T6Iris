#include "StdInclude.hpp"
#include "Camera.hpp"

#include "Addresses.hpp"
#include "Mod.hpp"
#include "Structures.hpp"
#include "Functions.hpp"
#include "Components/CameraManager.hpp"
#include "Components/KeyframeManager.hpp"
#include "Components/Playback.hpp"
#include "Utilities/HookManager.hpp"
#include "Utilities/MathUtils.hpp"

namespace IWXMVM::T6::Camera
{
    namespace
    {
        typedef void(__cdecl* CG_ViewFunction_t)(int localClientNum);
        CG_ViewFunction_t CG_CalcViewValues_Trampoline = nullptr;
        CG_ViewFunction_t CG_TheaterCamera_Trampoline = nullptr;

        std::uintptr_t GetCg()
        {
            return *reinterpret_cast<const std::uintptr_t*>(GetGameAddresses().cgViewPointer());
        }

        // The camera for this frame, taken once before the game builds its view, as T5iris does
        struct CameraState
        {
            bool isModControlled = false;
            glm::vec3 position{};
            glm::vec3 rotation{};
            float fov = 0.0f;
        };
        CameraState frameState;
        std::optional<bool> frameThirdPerson;

        // The dolly camera: the campath at the timeline's tick. The keyframes are copied first, as the UI may be
        // editing them on the render thread. TODO(T6): copy them at the render thread's sync, as T5iris does.
        void ApplyDollyCamera(CameraState& state)
        {
            auto& keyframeManager = Components::KeyframeManager::Get();
            const auto& property = keyframeManager.GetProperty(Types::KeyframeablePropertyType::CampathCamera);
            const auto keyframes = keyframeManager.GetKeyframes(property);
            if (keyframes.empty())
                return;

            const auto value =
                keyframeManager.Interpolate(property, keyframes, Components::Playback::GetTimelineTick());
            state.position = value.cameraData.position;
            state.rotation = value.cameraData.rotation;
            state.fov = value.cameraData.fov;
        }

        CameraState GetCameraState()
        {
            CameraState state;
            auto& camera = Components::CameraManager::Get().GetActiveCamera();
            if (!camera)
                return state;
            state = {camera->IsModControlledCameraMode(), camera->GetPosition(), camera->GetRotation(),
                     camera->GetFov()};
            if (camera->GetMode() == Components::Camera::Mode::Dolly)
                ApplyDollyCamera(state);
            return state;
        }

        // While the editor flies the camera, the game draws the view as from a third person: the player's own body and
        // what the first-person view leaves out. As T5iris does; cg_thirdPerson is set back once it doesn't.
        void UpdateThirdPerson()
        {
            const bool thirdPerson = frameState.isModControlled;
            static auto cg_thirdPerson = Functions::FindDvar("cg_thirdPerson");
            if (!cg_thirdPerson || (!thirdPerson && frameThirdPerson == thirdPerson))
            {
                frameThirdPerson = thirdPerson;
                return;
            }
            if (cg_thirdPerson->type == Structures::DVAR_TYPE_BOOL)
                cg_thirdPerson->current.enabled = thirdPerson;
            else
                cg_thirdPerson->current.integer = thirdPerson ? 1 : 0;
            if (frameThirdPerson != thirdPerson)
                LOG_DEBUG("T6: cg_thirdPerson (type {}) {}", cg_thirdPerson->type, thirdPerson ? "on" : "off");
            frameThirdPerson = thirdPerson;
        }

        void UpdateRefdef()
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
                camera->GetPosition() = glm::make_vec3(refdef.vieworg);
                camera->GetRotation() = MathUtils::AxisToAngles(glm::make_mat3x3(&refdef.viewaxis[0][0]));
                camera->GetFov() = glm::degrees(std::atan(refdef.tanHalfFovX) * 2.0f);
                return;
            }

            const auto position = state.position;
            const auto rotation = state.rotation;
            const auto fov = state.fov;

            for (int i = 0; i < 3; ++i)
                refdef.vieworg[i] = position[i];

            const auto axis = MathUtils::AnglesToAxis(rotation);
            for (int x = 0; x < 3; ++x)
                for (int y = 0; y < 3; ++y)
                    refdef.viewaxis[x][y] = axis[x][y];

            auto viewAngles = reinterpret_cast<float*>(cg + Structures::CG_REFDEF_VIEW_ANGLES);
            for (int i = 0; i < 3; ++i)
                viewAngles[i] = rotation[i];

            if (fov > 1.0f && fov < 179.0f && refdef.width > 0 && refdef.height > 0)
            {
                refdef.tanHalfFovX = std::tan(glm::radians(fov) * 0.5f);
                refdef.tanHalfFovY =
                    refdef.tanHalfFovX * (static_cast<float>(refdef.height) / static_cast<float>(refdef.width));
            }
        }

        void __cdecl CG_CalcViewValues_Hook(int localClientNum)
        {
            if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
            {
                frameState = GetCameraState();
                UpdateThirdPerson();
            }
            else
            {
                frameState = {};
                frameThirdPerson.reset();
            }

            CG_CalcViewValues_Trampoline(localClientNum);
            UpdateRefdef();
        }

        // The theater's camera writes the view again after CG_CalcViewValues (in its third person, free and dolly
        // modes), so the editor's is written after it too: the last writer before the frame copies the refdef out
        // for the renderer (0x4F7E70). With the editor's camera following the game's, it follows the theater's.
        void __cdecl CG_TheaterCamera_Hook(int localClientNum)
        {
            CG_TheaterCamera_Trampoline(localClientNum);
            UpdateRefdef();
        }
    }  // namespace

    void Install()
    {
        HookManager::CreateHook(GetGameAddresses().CG_CalcViewValues(),
                                reinterpret_cast<std::uintptr_t>(CG_CalcViewValues_Hook),
                                reinterpret_cast<std::uintptr_t*>(&CG_CalcViewValues_Trampoline));
        HookManager::CreateHook(GetGameAddresses().CG_TheaterCamera(),
                                reinterpret_cast<std::uintptr_t>(CG_TheaterCamera_Hook),
                                reinterpret_cast<std::uintptr_t*>(&CG_TheaterCamera_Trampoline));
        LOG_DEBUG("T6: hooked CG_CalcViewValues at {:#x} and the theater's camera at {:#x}",
                  GetGameAddresses().CG_CalcViewValues(), GetGameAddresses().CG_TheaterCamera());
    }
}  // namespace IWXMVM::T6::Camera
