#pragma once
#include <cmath>
#include "Types/ScreenTrack.hpp"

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
            BLUR_LENS = 3,         // a camera lens's: sharp at the focus distance, bokeh elsewhere (Features_LensBlur)
            BLUR_CINEMATIC = 4,    // the lens with a cinema lens's bokeh: each bright light its own crisp disc
        };
        float blurType = static_cast<float>(BLUR_DEPTH);
        // The Blur section's: none, or the directional or radial (BLUR_DIRECTIONAL, BLUR_RADIAL) over the whole
        // picture, on whether the depth of field is or not, and drawn over it
        float screenBlur = 0.0f;

        // the depth of field's kind, BLUR_DEPTH or BLUR_LENS (the cinematic bokeh is the lens, with IsCinematic; a
        // project's older directional or radial blurType is the Blur section's now, the game's depth of field off with
        // it as it was)
        int GetDepthBlur() const
        {
            const auto type = static_cast<int>(std::round(blurType));
            return type == BLUR_LENS || type == BLUR_CINEMATIC ? BLUR_LENS : BLUR_DEPTH;
        }
        // whether the lens is the cinematic bokeh's
        bool IsCinematic() const
        {
            return static_cast<int>(std::round(blurType)) == BLUR_CINEMATIC;
        }
        // the Blur section's kind, 0 none: its own, else an older project's directional or radial blurType (while the
        // depth of field is on, as it was then)
        int GetScreenBlur() const
        {
            const auto own = static_cast<int>(std::round(screenBlur));
            if (own == BLUR_DIRECTIONAL || own == BLUR_RADIAL)
                return own;
            const auto type = static_cast<int>(std::round(blurType));
            return enabled && (type == BLUR_DIRECTIONAL || type == BLUR_RADIAL) ? type : 0;
        }
        // whether the depth of field's blurType is an older project's directional or radial one
        bool HasOlderBlurType() const
        {
            const auto type = static_cast<int>(std::round(blurType));
            return type == BLUR_DIRECTIONAL || type == BLUR_RADIAL;
        }
        float blurStrength = 0.05f;    // how far it smears, as a part of the picture's height
        float blurAngle = 0.0f;        // directional: degrees, 0 to the right, 90 up
        float blurCenterX = 0.5f;      // radial: where it streaks out from, 0 to 1 across
        float blurCenterY = 0.5f;      // and down
        float blurClearRadius = 0.1f;  // radial: how far out from the centre stays sharp, as a part of the height

        // the lens: what's sharp, in the game's units; the lens's focal length in mm (on a full frame camera) and
        // its aperture's f-number, which say how fast the blur grows away from the focus; the bokeh's shape (0 round,
        // else the number of aperture blades, 10 for the shape of the picture the Aperture Image has) and how much
        // bright spots stand out in it
        float focusDistance = 300.0f;
        float focalLength = 50.0f;
        float aperture = 2.8f;
        float bokehBlades = 0.0f;
        float bokehHighlights = 1.0f;
        // how much it blurs (times the lens's own) and how big the blur and its discs may grow, as a part of the
        // picture's height
        float blurAmount = 1.0f;
        float bokehSize = 0.04f;
        // the bokeh's look, 0 to 1: its discs squeezed to cat's eyes towards the picture's edges, which swirls the
        // blur round its middle (an old portrait lens's), and brighter at their rims (soap bubbles)
        float bokehSwirl = 0.0f;
        float bokehRing = 0.0f;
        // the discs' width and height, 0.1 to 1 of their size: an oval bokeh (as an anamorphic lens's, tall)
        float bokehScaleX = 1.0f;
        float bokehScaleY = 1.0f;
        // the pin on the picture (0 to 1 across and down): with Follow Point the focus is whatever is under it each
        // frame, else a pick there sets the Focus Distance once
        enum FocusMode
        {
            FOCUS_DISTANCE = 0,
            FOCUS_FOLLOW_POINT = 1,
            FOCUS_TRACK = 2,  // on what Components::Tracking's focus track follows, as far away as it is
            FOCUS_AUTO = 3,   // on the subject in frame: the nearest sizeable thing about the picture's middle
        };
        float focusMode = static_cast<float>(FOCUS_DISTANCE);
        float focusPointX = 0.5f;
        float focusPointY = 0.5f;
        // Follow Pin: about how many seconds of the film the focus takes to get to what's under the pin (0 at once).
        // Auto: how long a move to a new subject takes (a subject that moves is followed closely whatever it is)
        float focusSmoothing = 0.3f;
        // Auto focus: how much of the picture's middle it looks at, 0.2 (a small middle) to 1 (all of it), and how big a
        // part of that a thing must be to count as the subject, 0.02 to 0.4 (smaller finds smaller things)
        float autoFocusArea = 0.5f;
        float autoFocusSize = 0.06f;
        // Auto focus: a player or an actor in that middle (found by where its head and chest are) is the subject before
        // the nearest sizeable thing is (not kept with the keys)
        bool autoFocusPeople = true;
        // The cinematic bokeh's: how bright its discs are (0 to 4), how soft their edges (0 crisp, 1 soft) and how much
        // chromatic aberration they have (0 none, 1 much: red's disc moved out from the picture's middle and blue's in)
        float cinematicIntensity = 1.0f;
        float cinematicEdge = 0.2f;
        float cinematicFringe = 0.4f;
        // The lens's tilt shift: a band across the picture kept sharp, the blur growing away from it up to tiltBlur of
        // the most the lens blurs (Bokeh Size), whatever the depth (0: none). The band's middle is at tiltPosition (0 to
        // 1 across the picture, 0.5 the middle) and turned tiltAngle degrees (0 level, above 0 rising to the right); it
        // is tiltWidth wide, and the blur takes tiltSoftness to grow to its most past its edges, both as a part of the
        // picture's height
        float tiltBlur = 0.0f;
        float tiltPosition = 0.5f;
        float tiltAngle = 0.0f;
        float tiltWidth = 0.2f;
        float tiltSoftness = 0.3f;
        // The lens's split diopter: a second focus distance on one side of a line across the picture, as a half lens
        // held in front of the lens gives, with a soft seam between the two. The line is at diopterPosition (0 to 1
        // across the picture) and diopterAngle degrees: 0 it is level and the lower side has the second focus, 90 it is
        // upright and the right side has it, -90 the left side, 180 the upper. The seam is diopterSoftness of the
        // picture's height wide
        bool diopter = false;
        float diopterPosition = 0.5f;
        float diopterAngle = 90.0f;
        float diopterSoftness = 0.1f;
        float diopterDistance = 80.0f;
        // (not a setting: the picture shows what's in focus while the section is open with it on)
        bool showFocus = false;
    };
}  // namespace IWXMVM::Types