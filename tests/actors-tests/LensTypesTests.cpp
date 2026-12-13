#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/LensTypes.hpp"

using namespace IWXMVM;
namespace Types_ = IWXMVM::Components::LensTypes;
namespace Lens = IWXMVM::Components::Lens;

namespace
{
    Types::DoF FreshDof()
    {
        Types::DoF dof{};
        return dof;
    }

    Lens::Settings FreshLens()
    {
        return Lens::Settings{};
    }
}  // namespace

TEST("every lens type has a name and a description, and the names are different")
{
    for (std::size_t i = 0; i < Types_::TYPES.size(); ++i)
    {
        CHECK(Types_::TYPES[i].name != nullptr && Types_::TYPES[i].name[0] != '\0');
        CHECK(Types_::TYPES[i].about != nullptr && Types_::TYPES[i].about[0] != '\0');
        for (std::size_t j = i + 1; j < Types_::TYPES.size(); ++j)
            CHECK(std::string(Types_::TYPES[i].name) != std::string(Types_::TYPES[j].name));
    }
    // (made names: none of a make's)
    for (const auto& type : Types_::TYPES)
    {
        const std::string text = std::string(type.name) + " " + type.about;
        for (const char* brand : {"Canon", "Nikon", "Sigma", "Zeiss", "Leica", "Sony", "Helios", "Cooke", "Arri",
                                  "Panavision", "Lensbaby", "Tamron", "Fujifilm", "Petzval", "Cinestill"})
            CHECK(text.find(brand) == std::string::npos);
    }
}

TEST("every lens type's numbers are within the ranges of the sliders and the bokeh presets")
{
    for (const auto& type : Types_::TYPES)
    {
        Types::DoF dof = FreshDof();
        Types_::ApplyToDof(dof, type);
        for (const auto& entry : Components::BokehPresets::ENTRIES)
        {
            const float value = dof.*entry.setting;
            if (!(value >= entry.min && value <= entry.max))
                Test::Fail(__FILE__, __LINE__, std::string(type.name) + ": " + entry.name + " is " + std::to_string(value));
        }
        // the blades: none or 3 to 9 (10 is the picture's), whole
        CHECK(dof.bokehBlades == std::round(dof.bokehBlades));
        CHECK(dof.bokehBlades == 0.0f || (dof.bokehBlades >= 3.0f && dof.bokehBlades <= 9.0f));
        // the lens
        CHECK(type.focalLength >= 8.0f && type.focalLength <= 300.0f);
        CHECK(type.distortion >= -1.0f && type.distortion <= 1.0f);
        CHECK(type.chromatic >= 0.0f && type.chromatic <= 1.0f);
        CHECK(type.vignette >= 0.0f && type.vignette <= 1.0f);
        // the tilt shift's
        CHECK(type.tilt >= 0.0f && type.tilt <= 1.0f);
        CHECK(type.tiltPosition >= 0.0f && type.tiltPosition <= 1.0f);
        CHECK(type.tiltAngle >= -90.0f && type.tiltAngle <= 90.0f);
        CHECK(type.tiltWidth >= 0.0f && type.tiltWidth <= 1.0f);
        CHECK(type.tiltSoftness >= 0.01f && type.tiltSoftness <= 1.0f);
        // what the combo and the sliders show is what the type gave
        CHECK(Types_::Matches(Types_::ApplyToLens(FreshLens(), type), dof, type));
    }
}

TEST("a lens type turns the lens on with its focal length, bend, fringes and corners, and keeps the rest")
{
    Lens::Settings lens = FreshLens();
    lens.enabled = false;
    lens.setsFov = !lens.setsFov;
    lens.depthOfField = !lens.depthOfField;
    const auto before = lens;
    const auto& wide = Types_::TYPES[2];  // Wide Angle
    const auto applied = Types_::ApplyToLens(lens, wide);
    CHECK(applied.enabled);
    CHECK(applied.projection == Lens::Projection::Rectilinear);
    CHECK(applied.focalLength == wide.focalLength);
    CHECK(applied.distortion == wide.distortion);
    CHECK(applied.chromatic == wide.chromatic);
    CHECK(applied.vignette == wide.vignette);
    CHECK(applied.setsFov == before.setsFov);
    CHECK(applied.depthOfField == before.depthOfField);
    CHECK(applied.circular == before.circular);
    CHECK(applied.fisheyeFov == before.fisheyeFov);

    // a fisheye is a fisheye projection and keeps the field of view it had; a rectilinear one after it is rectilinear
    const auto fisheye = Types_::ApplyToLens(lens, Types_::TYPES[0]);
    CHECK(fisheye.projection == Lens::Projection::Fisheye);
    CHECK(fisheye.focalLength == lens.focalLength);
    CHECK(fisheye.fisheyeFov == lens.fisheyeFov);
    const auto back = Types_::ApplyToLens(fisheye, wide);
    CHECK(back.projection == Lens::Projection::Rectilinear);
    CHECK(back.focalLength == wide.focalLength);
}

TEST("a lens type sets the bokeh and the lens blur's kind but not the focus, the switch or the split diopter")
{
    Types::DoF dof = FreshDof();
    dof.enabled = true;
    dof.focusMode = static_cast<float>(Types::DoF::FOCUS_FOLLOW_POINT);
    dof.focusDistance = 777.0f;
    dof.focusPointX = 0.3f;
    dof.focusPointY = 0.7f;
    dof.focusSmoothing = 0.9f;
    dof.autoFocusArea = 0.7f;
    dof.diopter = true;
    dof.diopterDistance = 33.0f;
    dof.diopterAngle = -45.0f;
    dof.screenBlur = static_cast<float>(Types::DoF::BLUR_RADIAL);
    dof.blurStrength = 0.2f;
    for (const bool enabled : {false, true})
    {
        for (const auto& type : Types_::TYPES)
        {
            auto before = dof;
            before.enabled = enabled;
            auto after = before;
            Types_::ApplyToDof(after, type);
            CHECK(after.enabled == before.enabled);
            CHECK(after.focusMode == before.focusMode);
            CHECK(after.focusDistance == before.focusDistance);
            CHECK(after.focusPointX == before.focusPointX);
            CHECK(after.focusPointY == before.focusPointY);
            CHECK(after.focusSmoothing == before.focusSmoothing);
            CHECK(after.autoFocusArea == before.autoFocusArea);
            CHECK(after.diopter == before.diopter);
            CHECK(after.diopterDistance == before.diopterDistance);
            CHECK(after.diopterAngle == before.diopterAngle);
            CHECK(after.screenBlur == before.screenBlur);
            CHECK(after.blurStrength == before.blurStrength);
            CHECK(after.IsCinematic() == type.cinematic);
            CHECK(after.GetDepthBlur() == Types::DoF::BLUR_LENS);
            CHECK(after.aperture == type.aperture);
            CHECK(after.bokehSize == type.size);
        }
    }
}

TEST("only the tilt shift type has a tilt shift, and the others turn it off but keep its band")
{
    Types::DoF dof = FreshDof();
    dof.tiltPosition = 0.2f;
    dof.tiltAngle = 12.0f;
    dof.tiltWidth = 0.33f;
    dof.tiltSoftness = 0.6f;
    int tiltTypes = 0;
    for (const auto& type : Types_::TYPES)
    {
        auto after = dof;
        after.tiltBlur = 0.5f;
        Types_::ApplyToDof(after, type);
        if (type.tilt > 0.0f)
        {
            ++tiltTypes;
            CHECK(after.tiltBlur == type.tilt);
            CHECK(after.tiltPosition == type.tiltPosition);
            CHECK(after.tiltAngle == type.tiltAngle);
            CHECK(after.tiltWidth == type.tiltWidth);
            CHECK(after.tiltSoftness == type.tiltSoftness);
            // its own blur is off: the band blurs, the depth does not
            CHECK(after.blurAmount == 0.0f);
        }
        else
        {
            CHECK(after.tiltBlur == 0.0f);
            CHECK(after.tiltPosition == dof.tiltPosition);
            CHECK(after.tiltAngle == dof.tiltAngle);
            CHECK(after.tiltWidth == dof.tiltWidth);
            CHECK(after.tiltSoftness == dof.tiltSoftness);
            CHECK(after.blurAmount > 0.0f);
        }
    }
    CHECK(tiltTypes == 1);
}

TEST("a lens type is found from the lens and bokeh it made, and not after the lens or the bokeh moved")
{
    for (const auto& type : Types_::TYPES)
    {
        Types::DoF dof = FreshDof();
        Types_::ApplyToDof(dof, type);
        const auto lens = Types_::ApplyToLens(FreshLens(), type);
        const auto* found = Types_::Find(lens, dof);
        CHECK(found != nullptr);
        if (found)
            CHECK(std::string(found->name) == std::string(type.name));

        // a nudge out of it, and it is none (a lens off is no type, either)
        auto moved = dof;
        moved.aperture += 0.5f;
        CHECK(Types_::Find(lens, moved) == nullptr);
        auto bent = lens;
        bent.vignette += 0.1f;
        CHECK(Types_::Find(bent, dof) == nullptr);
        auto off = lens;
        off.enabled = false;
        CHECK(Types_::Find(off, dof) == nullptr);
        auto other = dof;
        other.blurType = static_cast<float>(type.cinematic ? Types::DoF::BLUR_LENS : Types::DoF::BLUR_CINEMATIC);
        CHECK(Types_::Find(lens, other) == nullptr);
        // a change of the focus or the split diopter is not (the types do not set them)
        auto refocused = dof;
        refocused.focusDistance = 1234.0f;
        refocused.diopter = true;
        CHECK(Types_::Find(lens, refocused) != nullptr);
        // a tilt shift added to a type that has none, or taken from the one that has it, is none of them
        auto tilted = dof;
        tilted.tiltBlur = type.tilt > 0.0f ? 0.0f : 0.5f;
        CHECK(Types_::Find(lens, tilted) == nullptr);
    }
    // the tilt shift: its band moved is no longer the type, a band moved on another type is still that type
    Types::DoF tilt = FreshDof();
    const auto& type = Types_::TYPES[11];
    Types_::ApplyToDof(tilt, type);
    const auto lens = Types_::ApplyToLens(FreshLens(), type);
    CHECK(Types_::Find(lens, tilt) != nullptr);
    tilt.tiltAngle = 15.0f;
    CHECK(Types_::Find(lens, tilt) == nullptr);
    Types::DoF portrait = FreshDof();
    Types_::ApplyToDof(portrait, Types_::TYPES[4]);
    portrait.tiltPosition = 0.1f;
    CHECK(Types_::Find(Types_::ApplyToLens(FreshLens(), Types_::TYPES[4]), portrait) != nullptr);
    // a fresh lens and depth of field are no type of these
    CHECK(Types_::Find(FreshLens(), FreshDof()) == nullptr);
}

TEST("lens types are told apart: no two make the same lens and bokeh")
{
    for (std::size_t i = 0; i < Types_::TYPES.size(); ++i)
        for (std::size_t j = 0; j < Types_::TYPES.size(); ++j)
        {
            if (i == j)
                continue;
            Types::DoF dof = FreshDof();
            Types_::ApplyToDof(dof, Types_::TYPES[i]);
            CHECK(!Types_::Matches(Types_::ApplyToLens(FreshLens(), Types_::TYPES[i]), dof, Types_::TYPES[j]));
        }
}
