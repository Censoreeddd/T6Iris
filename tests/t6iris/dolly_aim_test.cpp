#include "Components/DollyAim.hpp"
#include <cassert>
#include <limits>

int main()
{
    const auto check = [](double x, double y, double z, float pitch, float yaw,
                          float expectedPitch, float expectedYaw) {
        IWXMVM::Components::AimDollyAt(x, y, z, pitch, yaw);
        assert(std::abs(pitch - expectedPitch) < 0.001f);
        assert(std::abs(yaw - expectedYaw) < 0.001f);
    };
    check(1, 0, 0, -22, 7, 0, 0);
    check(0, 4, 4, 0, 0, -45, 90);
    check(0, -4, -4, 0, 0, 45, -90);
    check(-1, 0, 0, 12, 170, 0, 180);
    check(0, 1, 0, 0, 450, 0, 450);
    check(0, 1, 0, 0, -270, 0, -270);
    check(0, 0, 25, 10, 72, -90, 72);
    check(0, 0, -25, -4, 61, 90, 61);
    check(1e-8, 0, 1, 4, 27, -90, 27);
    check(0, 0, 0, -44, 37, -44, 37);
    check(1e-7, 1e-7, 0, 32, 18, 32, 18);
    check(std::numeric_limits<double>::infinity(), 0, 0, -2, 21, -2, 21);
    check(0, std::numeric_limits<double>::quiet_NaN(), 0, 4, 22, 4, 22);
}
