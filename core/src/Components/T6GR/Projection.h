#pragma once
#include <cmath>
#include <stdexcept>

namespace workbench::capture
{
    struct Projection
    {
        double tanHalfHorizontal;
        double tanHalfVertical;
        int width;
        int height;

        bool Valid() const
        {
            return width > 0 && height > 0 && std::isfinite(tanHalfHorizontal) &&
                std::isfinite(tanHalfVertical) && tanHalfHorizontal > 0 && tanHalfVertical > 0;
        }

        double HorizontalDegrees() const
        {
            if (!Valid()) throw std::invalid_argument("Invalid rendered camera projection.");
            return 2.0 * std::atan(tanHalfHorizontal) * 180.0 / 3.14159265358979323846;
        }

        // Older T6GR readers expand a 4:3 reference FOV to the output aspect.
        // Keep that contract in the legacy field; metadata stores both actual tangents.
        double LegacyDegrees() const
        {
            if (!Valid()) throw std::invalid_argument("Invalid rendered camera projection.");
            const double referenceTangent = tanHalfHorizontal * (4.0 / 3.0) * height / width;
            return 2.0 * std::atan(referenceTangent) * 180.0 / 3.14159265358979323846;
        }
    };
}
