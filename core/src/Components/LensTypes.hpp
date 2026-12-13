#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include "BokehPresets.hpp"
#include "Lens.hpp"
#include "Types/Dof.hpp"

// Kinds of lens, each the lens (Components::Lens: its focal length, bend, fringes and corners) and the bokeh the
// Depth of Field gives (Types::DoF: the aperture, the discs' shape and size and look) put together, as that kind of
// lens has them: a wide lens that bends and has little blur, a portrait lens with big soft discs, an old one that
// swirls its blur, an anamorphic one with tall oval discs. Names of a kind, not of a make: the numbers are the
// editor's own. A type leaves the focus (what the lens is on), the depth of field's switch and the split diopter
// alone, as a bokeh preset does; the tilt shift it has or turns off.
namespace IWXMVM::Components::LensTypes
{
    struct Type
    {
        const char* name;
        const char* about;
        // the lens
        Lens::Projection projection = Lens::Projection::Rectilinear;
        float focalLength = 50.0f;  // mm
        float distortion = 0.0f;
        float chromatic = 0.05f;
        float vignette = 0.1f;
        // the bokeh
        float aperture = 2.8f;
        float blades = 0.0f;  // 0 round
        float size = 0.04f;   // the largest blur, as a part of the picture's height
        float highlights = 1.0f;
        float amount = 1.0f;  // times what the lens blurs
        float swirl = 0.0f;
        float ring = 0.0f;
        float scaleX = 1.0f;
        float scaleY = 1.0f;
        // the cinematic bokeh's discs, when it is that
        bool cinematic = false;
        float discBrightness = 1.0f;
        float discEdge = 0.2f;
        float discFringe = 0.4f;
        // the tilt shift: how much it blurs away from its band (0: off), and the band
        float tilt = 0.0f;
        float tiltPosition = 0.5f;
        float tiltAngle = 0.0f;
        float tiltWidth = 0.2f;
        float tiltSoftness = 0.3f;
    };

    inline constexpr std::array<Type, 12> TYPES{{
        {.name = "Fisheye",
         .about = "An 8 mm fisheye: the whole view bent round, with strong colour fringes and dark corners, and "
                  "little blur",
         .projection = Lens::Projection::Fisheye,
         .focalLength = 8.0f,
         .chromatic = 0.35f,
         .vignette = 0.3f,
         .aperture = 8.0f,
         .size = 0.03f},
        {.name = "Ultra Wide",
         .about = "14 mm: a very wide view that bulges at the middle, with fringes and dark corners, and little blur",
         .focalLength = 14.0f,
         .distortion = 0.25f,
         .chromatic = 0.25f,
         .vignette = 0.3f,
         .aperture = 5.6f,
         .blades = 7.0f,
         .size = 0.03f},
        {.name = "Wide Angle",
         .about = "24 mm: a wide view with a little barrel bend and not much blur",
         .focalLength = 24.0f,
         .distortion = 0.08f,
         .chromatic = 0.15f,
         .vignette = 0.2f,
         .aperture = 4.0f,
         .blades = 7.0f,
         .size = 0.035f},
        {.name = "Standard",
         .about = "50 mm f/2.8: what the eye sees, round soft discs",
         .focalLength = 50.0f},
        {.name = "Portrait",
         .about = "85 mm f/1.8: a flat, close view with big soft round discs behind the subject",
         .focalLength = 85.0f,
         .distortion = -0.04f,
         .vignette = 0.1f,
         .aperture = 1.8f,
         .size = 0.05f,
         .highlights = 1.2f},
        {.name = "Telephoto",
         .about = "135 mm f/2.8: a far view pulled in, with the background melted into large discs",
         .focalLength = 135.0f,
         .distortion = -0.06f,
         .chromatic = 0.03f,
         .vignette = 0.08f,
         .size = 0.06f,
         .highlights = 1.1f},
        {.name = "Macro",
         .about = "100 mm with a very thin sharp slice: the blur grows fast away from the focus",
         .focalLength = 100.0f,
         .chromatic = 0.02f,
         .vignette = 0.06f,
         .size = 0.07f,
         .amount = 1.8f},
        {.name = "Vintage Swirl",
         .about = "58 mm f/2 of an old portrait lens: the blur swirls round the middle of the picture, in cat's eye "
                  "discs with bright rims, with soft colour fringes and dark corners",
         .focalLength = 58.0f,
         .distortion = 0.02f,
         .chromatic = 0.2f,
         .vignette = 0.3f,
         .aperture = 2.0f,
         .size = 0.05f,
         .highlights = 1.4f,
         .swirl = 0.85f,
         .ring = 0.15f},
        {.name = "Vintage Bubble",
         .about = "85 mm f/2 of an old lens whose discs have bright rims, like soap bubbles",
         .focalLength = 85.0f,
         .distortion = 0.01f,
         .chromatic = 0.2f,
         .vignette = 0.25f,
         .aperture = 2.0f,
         .size = 0.05f,
         .highlights = 1.5f,
         .swirl = 0.1f,
         .ring = 0.9f},
        {.name = "Anamorphic",
         .about = "40 mm f/2.2 of an anamorphic cinema lens: tall oval discs, streaky fringes, a little barrel bend; "
                  "the cinematic bokeh draws each bright light as its disc",
         .focalLength = 40.0f,
         .distortion = 0.05f,
         .chromatic = 0.2f,
         .vignette = 0.2f,
         .aperture = 2.2f,
         .size = 0.05f,
         .highlights = 1.3f,
         .scaleX = 0.5f,
         .cinematic = true,
         .discBrightness = 1.1f,
         .discEdge = 0.25f,
         .discFringe = 0.5f},
        {.name = "Cinema Prime",
         .about = "35 mm f/2 of a cinema lens: rounded discs with a little swirl, each bright light its own crisp "
                  "disc (the cinematic bokeh)",
         .focalLength = 35.0f,
         .distortion = 0.02f,
         .chromatic = 0.1f,
         .vignette = 0.2f,
         .aperture = 2.0f,
         .blades = 9.0f,
         .size = 0.045f,
         .highlights = 1.3f,
         .swirl = 0.2f,
         .ring = 0.1f,
         .cinematic = true,
         .discBrightness = 1.2f,
         .discEdge = 0.2f,
         .discFringe = 0.3f},
        {.name = "Tilt Shift",
         .about = "A tilt shift lens: a band across the picture stays sharp and the rest blurs, as a miniature "
                  "model's does (the depth of field's own blur is off)",
         .focalLength = 45.0f,
         .aperture = 4.0f,
         .size = 0.05f,
         .amount = 0.0f,
         .tilt = 0.9f,
         .tiltWidth = 0.18f,
         .tiltSoftness = 0.35f},
    }};

    // The lens as the type has it: on, with its focal length (a fisheye keeps its field of view), bend, fringes and
    // corners; the rest as it was
    inline Lens::Settings ApplyToLens(Lens::Settings lens, const Type& type)
    {
        lens.enabled = true;
        lens.projection = type.projection;
        if (type.projection == Lens::Projection::Rectilinear)
            lens.focalLength = type.focalLength;
        lens.distortion = type.distortion;
        lens.chromatic = type.chromatic;
        lens.vignette = type.vignette;
        return lens;
    }

    // The depth of field's lens and bokeh as the type has them (the lens, or the cinematic bokeh), the tilt shift as
    // it has it or off; not the focus, the switch or the split diopter
    inline void ApplyToDof(Types::DoF& dof, const Type& type)
    {
        dof.blurType = static_cast<float>(type.cinematic ? Types::DoF::BLUR_CINEMATIC : Types::DoF::BLUR_LENS);
        dof.focalLength = std::clamp(type.focalLength, 10.0f, 300.0f);
        dof.aperture = type.aperture;
        dof.bokehBlades = type.blades;
        dof.bokehSize = type.size;
        dof.bokehHighlights = type.highlights;
        dof.blurAmount = type.amount;
        dof.bokehSwirl = type.swirl;
        dof.bokehRing = type.ring;
        dof.bokehScaleX = type.scaleX;
        dof.bokehScaleY = type.scaleY;
        dof.cinematicIntensity = type.discBrightness;
        dof.cinematicEdge = type.discEdge;
        dof.cinematicFringe = type.discFringe;
        dof.tiltBlur = type.tilt;
        if (type.tilt > 0.0f)
        {
            dof.tiltPosition = type.tiltPosition;
            dof.tiltAngle = type.tiltAngle;
            dof.tiltWidth = type.tiltWidth;
            dof.tiltSoftness = type.tiltSoftness;
        }
    }

    // Whether the lens and the depth of field are the type's already, to what the combo shows
    inline bool Matches(const Lens::Settings& lens, const Types::DoF& dof, const Type& type)
    {
        const auto within = [](float a, float b, float tolerance) { return std::abs(a - b) <= tolerance; };
        if (!lens.enabled || lens.projection != type.projection)
            return false;
        if (type.projection == Lens::Projection::Rectilinear && !within(lens.focalLength, type.focalLength, 0.5f))
            return false;
        if (!within(lens.distortion, type.distortion, 0.005f) || !within(lens.chromatic, type.chromatic, 0.005f) ||
            !within(lens.vignette, type.vignette, 0.005f))
            return false;
        auto applied = dof;
        ApplyToDof(applied, type);
        for (const auto& entry : BokehPresets::ENTRIES)
            if (!within(applied.*entry.setting, dof.*entry.setting, 0.0001f))
                return false;
        if (std::lround(applied.blurType) != std::lround(dof.blurType) || !within(applied.tiltBlur, dof.tiltBlur, 0.0001f))
            return false;
        return type.tilt <= 0.0f || (within(applied.tiltPosition, dof.tiltPosition, 0.0001f) &&
                                     within(applied.tiltAngle, dof.tiltAngle, 0.0001f) &&
                                     within(applied.tiltWidth, dof.tiltWidth, 0.0001f) &&
                                     within(applied.tiltSoftness, dof.tiltSoftness, 0.0001f));
    }

    // the type the lens and the depth of field are, or none
    inline const Type* Find(const Lens::Settings& lens, const Types::DoF& dof)
    {
        for (const auto& type : TYPES)
            if (Matches(lens, dof, type))
                return &type;
        return nullptr;
    }
}  // namespace IWXMVM::Components::LensTypes
