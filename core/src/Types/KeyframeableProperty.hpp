#pragma once

namespace IWXMVM::Types
{
    enum class KeyframeablePropertyType
    {
        CampathCamera,
        SunLightColor,
        SunLightBrightness,
        SunLightDirection,
        FilmtweakBrightness,
        FilmtweakContrast,
        FilmtweakDesaturation,
        FilmtweakTintLight,
        FilmtweakTintDark,
        DepthOfFieldFarBlur,
        DepthOfFieldFarStart,
        DepthOfFieldFarEnd,
        DepthOfFieldNearBlur,
        DepthOfFieldNearStart,
        DepthOfFieldNearEnd,
        DepthOfFieldBias,

        // Added with keys for the rest of the Visuals tab (the user's list of 2026-10-24, F8); keyframe files name
        // properties, so where they are in this list doesn't matter. Switches, which a key holds on (1) or off (0)
        // until the next (KeyframeLogic::IsStepped):
        FilmtweakEnabled,
        FilmtweakInvert,
        DepthOfFieldEnabled,
        // Black Ops' filmtweaks per range (Features_FilmtweakRanges): the dark, mid and light range's in x, y and z
        FilmtweakContrastRanges,
        FilmtweakSaturationRanges,
        FilmtweakHueRanges,
        FilmtweakTemperatureRanges,
        FilmtweakBleachRanges,
        FilmtweakTintMid,
        FilmtweakMidStart,
        FilmtweakMidEnd,
        FilmtweakDarkFeather,
        FilmtweakLightFeather,

        // The Look tab's Quality section (Features_ShadowQuality): how far the sun's shadows
        // reach, in units
        ShadowDistance,
        // and Surface depth's (Features_SurfaceDepth): how deep, in inches, and the normal
        // maps' Bump strength
        SurfaceDepth,
        BumpStrength,

        // The bone camera's offset (forward, left, up), rotation (pitch, yaw, roll) and field of view
        // (Components::BoneCameraLogic::Keys)
        BoneCameraOffset,
        BoneCameraRotation,
        BoneCameraFov,

        // the sky's rotation about the up axis, degrees (Features_SkyRotation)
        SunSkyRotation,

        // how much light the world has, in stops from the map's (Features_GlobalLighting). Named for the Sun section
        // it is in: a Sun property is one the sun's settings carry to the game (VisualsMenu::UpdateSun)
        SunGlobalLighting,

        // The Depth of Field section's type (held from key to key: 0 the game's depth of field, 3 the Lens, 4 the cinematic bokeh; 1
        // directional and 2 radial in projects from before the Blur section had them, Types::DoF::GetScreenBlur); and
        // the Blur section's strength, direction, centre and the sharp middle's size (Features_ScreenBlur)
        DepthOfFieldBlurType,
        DepthOfFieldBlurStrength,
        DepthOfFieldBlurAngle,
        DepthOfFieldBlurCenterX,
        DepthOfFieldBlurCenterY,
        DepthOfFieldBlurClearRadius,
        // the Lens blur's (Features_LensBlur): focus distance, focal length, aperture, bokeh blades (whole numbers,
        // held from key to key) and highlights
        DepthOfFieldFocusDistance,
        DepthOfFieldFocalLength,
        DepthOfFieldAperture,
        DepthOfFieldBokehBlades,
        DepthOfFieldBokehHighlights,
        // and how much it blurs (times the lens's) and how big the bokeh may grow
        DepthOfFieldBlurAmount,
        DepthOfFieldBokehSize,
        // the bokeh's look: its discs squeezed towards the picture's edges so they swirl round its middle, and
        // brighter at their rims
        DepthOfFieldBokehSwirl,
        DepthOfFieldBokehRing,
        // and their width and height (an oval bokeh)
        DepthOfFieldBokehScaleX,
        DepthOfFieldBokehScaleY,
        // where the lens focuses: by distance, on the pin, on a track or on the subject in frame (held from key to key,
        // 0 distance, 1 the pin, 2 the track, 3 auto), and the pin, 0 to 1 across and down
        DepthOfFieldFocusMode,
        DepthOfFieldFocusPointX,
        DepthOfFieldFocusPointY,
        // how slowly Follow Pin's focus follows, seconds
        DepthOfFieldFocusSmoothing,

        // the Camera tab's Camera Shake (Components::CameraShake): its intensity, and how much it turns and moves
        CameraShakeIntensity,
        CameraShakeRotation,
        CameraShakePosition,

        // the Camera tab's Lens Flare (Components::LensFlare): its intensity
        LensFlareIntensity,

        // the Look tab's Blur section (Features_ScreenBlur, Types::DoF::screenBlur): which of the mod's blurs over the
        // whole picture, held from key to key (0 none, 1 directional, 2 radial); its strength, direction, centre and
        // clear middle are the DepthOfFieldBlur... ones above
        ScreenBlurType,

        // the filmtweaks' exposure of the dark, mid and light range, in stops (T6; with the ranges above)
        FilmtweakExposureRanges,

        // The cuts between the numbered cameras (Components::KeyframeManager's cameras): each key is a camera's number
        // (1 to MAX_CAMERAS), held until the next key, so the dolly camera plays that camera's campath from there
        CameraCut,
        // Independent world coordinates for a dolly camera to look at.
        DollyAimTarget,

        // the Lens blur's Auto focus (how much of the picture's middle it looks at, how big a part of it a subject must
        // be) and the cinematic bokeh's discs (their brightness, edge softness and chromatic aberration)
        DepthOfFieldAutoFocusArea,
        DepthOfFieldAutoFocusSize,
        DepthOfFieldCinematicIntensity,
        DepthOfFieldCinematicEdge,
        DepthOfFieldCinematicFringe,

        // the lens blur's tilt shift (how much it blurs away from its band, where the band is, its angle, its width and
        // how softly the blur grows) and split diopter (on or off, where its line is, its angle, how soft the seam is
        // and the second focus distance)
        DepthOfFieldTiltBlur,
        DepthOfFieldTiltPosition,
        DepthOfFieldTiltAngle,
        DepthOfFieldTiltWidth,
        DepthOfFieldTiltSoftness,
        DepthOfFieldDiopterEnabled,
        DepthOfFieldDiopterPosition,
        DepthOfFieldDiopterAngle,
        DepthOfFieldDiopterSoftness,
        DepthOfFieldDiopterDistance,

        // Properties made at run time (Components::RuntimeProperties): ReShade's values and
        // effects, ReShade and up, one type each. Past magic_enum's range, so they have no enum name and aren't among
        // its values; keyframe files name them by their id.
        ReShade = 0x10000,
    };

    enum class KeyframeValueType
    {
        FloatingPoint,
        Vector3,
        CameraData
    };

    struct KeyframeableProperty
    {
        Types::KeyframeablePropertyType type;
        std::string_view name;
        KeyframeValueType valueType;
        std::tuple<float, float> defaultValueRange;
        // what a Vector3's three values are called in the graph ("R", "Shadows"), X, Y and Z when not given
        std::array<std::string_view, 3> valueNames{};

        KeyframeableProperty(Types::KeyframeablePropertyType type, std::string_view name, KeyframeValueType valueType,
                             float defaultValueRangeMin, float defaultValueRangeMax,
                             std::array<std::string_view, 3> valueNames = {})
            : type(type),
              name(name),
              valueType(valueType),
              defaultValueRange(std::make_tuple(defaultValueRangeMin, defaultValueRangeMax)),
              valueNames(valueNames)
        {
        }

        bool operator<(const KeyframeableProperty& other) const
        {
            return name < other.name;
        }

       public:
        int32_t GetValueCount() const
        {
            // I dont really like the way this is done, I just cant really think of a better solution right now
            switch (valueType)
            {
                case Types::KeyframeValueType::FloatingPoint:
                    return 1;
                case Types::KeyframeValueType::CameraData:
                    return 7;
                case Types::KeyframeValueType::Vector3:
                    return 3;
                default:
                    throw std::runtime_error("Not implemented");
            }
        };
    };
}