#pragma once

namespace IWXMVM::Types
{
    struct DoF
    {
        bool enabled;
        float farBlur;
        float farStart;
        float farEnd;
        float nearBlur;
        float nearStart;
        float nearEnd;
        float bias;

        // The kind of blur, for games that offer the others (Features_ScreenBlur): the game's depth of field, or the
        // mod's own over the whole picture. A number so it keys like the rest (held from key to key).
        enum BlurType
        {
            BLUR_DEPTH = 0,
            BLUR_DIRECTIONAL = 1,  // smeared along a direction, as if moving fast
            BLUR_RADIAL = 2,       // streaked out from a point, as if zooming
        };
        float blurType = static_cast<float>(BLUR_DEPTH);
        float blurStrength = 0.05f;    // how far it smears, as a part of the picture's height
        float blurAngle = 0.0f;        // directional: degrees, 0 to the right, 90 up
        float blurCenterX = 0.5f;      // radial: where it streaks out from, 0 to 1 across
        float blurCenterY = 0.5f;      // and down
        float blurClearRadius = 0.1f;  // radial: how far out from the centre stays sharp, as a part of the height
    };
}  // namespace IWXMVM::Types