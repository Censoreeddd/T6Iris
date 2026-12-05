#pragma once
#include <cmath>
#include <numbers>

namespace IWXMVM::Components
{
    // dx, dy and dz point from the evaluated camera to its independently keyed target, in game units.
    // Pitch and yaw enter with their authored node values. Roll, FOV and position stay on the campath.
    inline void AimDollyAt(double dx, double dy, double dz, float& pitch, float& yaw)
    {
        const double horizontal = std::hypot(dx, dy);
        const double distance = std::hypot(horizontal, dz);
        if (!std::isfinite(distance) || distance < 0.0001)
            return;

        constexpr double toDegrees = 180.0 / std::numbers::pi;
        pitch = static_cast<float>(std::atan2(-dz, horizontal) * toDegrees);
        // At a vertical target yaw is undefined. Keep the authored yaw there.
        if (horizontal > distance * 1e-6)
        {
            const double targetYaw = std::atan2(dy, dx) * toDegrees;
            yaw += static_cast<float>(std::remainder(targetYaw - yaw, 360.0));
        }
    }
}  // namespace IWXMVM::Components
