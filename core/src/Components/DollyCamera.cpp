#include "StdInclude.hpp"
#include "DollyCamera.hpp"

#include "Mod.hpp"
#include "Components/Rewinding.hpp"
#include "Components/Playback.hpp"

namespace IWXMVM::Components
{
    void DollyCamera::Initialize()
    {
    }

    void DollyCamera::Update()
    {
        if (Rewinding::IsRewinding() )
            return;

        const auto tick = Playback::GetTimelineTick();
        // (the camera the cuts have playing at this tick, else the edited camera's path)
        const auto value = KeyframeManager::Get().EvaluateCampath(tick);
        if (!value)
            return;

        // (looking at its target when the dolly has one: the angles of the nodes otherwise)
        auto pose = *value;
        KeyframeManager::Get().ApplyDollyAim(pose, tick);

        this->GetPosition() = pose.position;
        this->GetRotation() = pose.rotation;
        this->GetFov() = pose.fov;
    }
}  // namespace IWXMVM::Components
