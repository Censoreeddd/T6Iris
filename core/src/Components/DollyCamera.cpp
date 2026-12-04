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

        // (the camera the cuts have playing at this tick, else the edited camera's path)
        const auto value = KeyframeManager::Get().EvaluateCampath(Playback::GetTimelineTick());
        if (!value)
            return;

        this->GetPosition() = value->position;
        this->GetRotation() = value->rotation;
        this->GetFov() = value->fov;
    }
}  // namespace IWXMVM::Components
