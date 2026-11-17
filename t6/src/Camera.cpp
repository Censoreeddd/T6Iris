#include "StdInclude.hpp"
#include "Camera.hpp"

#include "Addresses.hpp"
#include "Mod.hpp"
#include "Structures.hpp"
#include "Components/CameraManager.hpp"
#include "Utilities/HookManager.hpp"
#include "Utilities/MathUtils.hpp"

namespace IWXMVM::T6::Camera
{
    namespace
    {
        typedef void(__cdecl* CG_CalcViewValues_t)(int localClientNum);
        CG_CalcViewValues_t CG_CalcViewValues_Trampoline = nullptr;

        std::uintptr_t GetCg()
        {
            return *reinterpret_cast<const std::uintptr_t*>(GetGameAddresses().cgViewPointer());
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

            if (!camera->IsModControlledCameraMode())
            {
                // the game's view: the editor's camera follows it
                camera->GetPosition() = glm::make_vec3(refdef.vieworg);
                camera->GetRotation() = MathUtils::AxisToAngles(glm::make_mat3x3(&refdef.viewaxis[0][0]));
                camera->GetFov() = glm::degrees(std::atan(refdef.tanHalfFovX) * 2.0f);
                return;
            }

            const auto position = camera->GetPosition();
            const auto rotation = camera->GetRotation();
            const auto fov = camera->GetFov();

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
            CG_CalcViewValues_Trampoline(localClientNum);
            UpdateRefdef();
        }
    }  // namespace

    void Install()
    {
        HookManager::CreateHook(GetGameAddresses().CG_CalcViewValues(),
                                reinterpret_cast<std::uintptr_t>(CG_CalcViewValues_Hook),
                                reinterpret_cast<std::uintptr_t*>(&CG_CalcViewValues_Trampoline));
        LOG_DEBUG("T6: hooked CG_CalcViewValues at {:#x}", GetGameAddresses().CG_CalcViewValues());
    }
}  // namespace IWXMVM::T6::Camera
