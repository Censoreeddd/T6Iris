#pragma once

#include <format>
#include <string>
#include <string_view>

// The camera button of the tool strip, which does what the camera icon in Blender's navigation gizmo does: it switches
// between the free camera, which is yours to fly, and the dolly camera, which follows the campath. Free of the game, so
// the tests build it.
namespace IWXMVM::UI::CameraSwitch
{
    // the camera in use, as the button sees it: the free camera, the dolly camera, or any other (first person, third
    // person, bone)
    enum class Kind
    {
        Free,
        Dolly,
        Other,
    };

    // The camera a click takes it to: the dolly camera from the free one, and the free camera from the dolly one or any
    // other (the free camera is where editing starts), so clicking again and again goes back and forth between the two
    constexpr Kind Next(Kind inUse)
    {
        return inUse == Kind::Free ? Kind::Dolly : Kind::Free;
    }

    // The button is lit while the dolly camera is in use, as Blender's is while the view is the camera's
    constexpr bool IsLit(Kind inUse)
    {
        return inUse == Kind::Dolly;
    }

    // Its tooltip: the camera in use and where a click takes it, then the key (if the command has one). name is what
    // the editor calls the camera in use ("First Person Camera"), said for any but the two the button is for.
    inline std::string Tooltip(Kind inUse, std::string_view name, std::string_view key)
    {
        std::string text;
        switch (inUse)
        {
            case Kind::Free:
                text = "Free camera. Click for the dolly camera, which follows the campath";
                break;
            case Kind::Dolly:
                text = "Dolly camera, which follows the campath. Click for the free camera";
                break;
            default:
                text = name.empty() ? std::string("Click for the free camera")
                                    : std::format("{}. Click for the free camera", name);
                break;
        }
        if (!key.empty())
            text += std::format(" ({})", key);
        return text;
    }
}  // namespace IWXMVM::UI::CameraSwitch
