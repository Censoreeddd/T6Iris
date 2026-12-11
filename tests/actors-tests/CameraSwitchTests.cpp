#include "StdInclude.hpp"
#include "Test.hpp"

#include "UI/CameraSwitch.hpp"

using namespace IWXMVM::UI;

// The tool strip's camera button, which switches between the free and the dolly camera as Blender's camera icon does
// (UI/CameraSwitch.hpp)

TEST("a click takes the free camera to the dolly one, and the dolly camera or any other to the free one")
{
    using Kind = CameraSwitch::Kind;
    CHECK(CameraSwitch::Next(Kind::Free) == Kind::Dolly);
    CHECK(CameraSwitch::Next(Kind::Dolly) == Kind::Free);
    // (first person, third person and the bone camera: the free camera is where editing starts)
    CHECK(CameraSwitch::Next(Kind::Other) == Kind::Free);

    // clicking again and again goes back and forth between the two, from wherever it starts
    for (const auto start : {Kind::Free, Kind::Dolly, Kind::Other})
    {
        auto camera = CameraSwitch::Next(start);
        for (int click = 0; click < 6; ++click)
        {
            CHECK(camera == Kind::Free || camera == Kind::Dolly);
            CHECK(CameraSwitch::Next(camera) != camera);
            camera = CameraSwitch::Next(camera);
        }
    }
}

TEST("the button is lit in the dolly camera alone, as Blender's is while the view is the camera's")
{
    using Kind = CameraSwitch::Kind;
    CHECK(CameraSwitch::IsLit(Kind::Dolly));
    CHECK(!CameraSwitch::IsLit(Kind::Free));
    CHECK(!CameraSwitch::IsLit(Kind::Other));
}

TEST("its tooltip says the camera in use and where a click goes, then the key")
{
    using Kind = CameraSwitch::Kind;
    const auto free = CameraSwitch::Tooltip(Kind::Free, "Free Camera", "Num 0");
    CHECK(free.starts_with("Free camera"));
    CHECK(free.find("dolly camera") != std::string::npos);
    CHECK(free.ends_with(" (Num 0)"));

    const auto dolly = CameraSwitch::Tooltip(Kind::Dolly, "Dolly Camera", "Num 0");
    CHECK(dolly.starts_with("Dolly camera"));
    CHECK(dolly.find("Click for the free camera") != std::string::npos);
    CHECK(dolly.ends_with(" (Num 0)"));

    // any other camera is named as the editor names it
    const auto other = CameraSwitch::Tooltip(Kind::Other, "First Person Camera", "Num 0");
    CHECK(other.starts_with("First Person Camera. Click for the free camera"));
    CHECK(other.ends_with(" (Num 0)"));

    // a command without a key has no brackets, and a camera without a name no stray full stop
    CHECK(CameraSwitch::Tooltip(Kind::Free, "Free Camera", "").find('(') == std::string::npos);
    CHECK(CameraSwitch::Tooltip(Kind::Dolly, "Dolly Camera", "").find('(') == std::string::npos);
    CHECK(CameraSwitch::Tooltip(Kind::Other, "", "") == "Click for the free camera");
    CHECK(CameraSwitch::Tooltip(Kind::Other, "", "3") == "Click for the free camera (3)");
}
