#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "Graphics/Weather.hpp"

// What the weather pass reads, worked out from the settings, the camera's view and the film's time: the shader's
// constants (WeatherShader.hpp has the shader), and the lightning's strikes. Apart from Direct3D so it can be tested.
namespace IWXMVM::D3D11::WeatherMath
{
    // how many people (the middle of each) the pass leaves out of what it lays over the ground
    inline constexpr std::size_t MAX_PEOPLE = 16;

    // The lightning bolt as lines: a main channel from the cloud down to the ground and four branches, each a few straight
    // segments (x0, y0, x1, y1) in the plane across the way the strike lies (x to the left, y up, 1 unit from the viewer,
    // so 0.1 is a little under 6 degrees)
    inline constexpr int BOLT_MAIN = 24;
    inline constexpr int BOLT_BRANCHES = 4;
    inline constexpr int BOLT_BRANCH_STEPS = 8;
    inline constexpr int BOLT_SEGMENTS = BOLT_MAIN + BOLT_BRANCHES * BOLT_BRANCH_STEPS;
    using BoltSegments = std::array<std::array<float, 4>, BOLT_SEGMENTS>;
    // The same bolt for the same seed (0 to 1)
    BoltSegments MakeBolt(float seed);

    // The pass's constant buffer, field for field as the shader's cbuffer has it
    struct Constants
    {
        float forward[3];
        float tanX;
        float left[3];
        float tanY;
        float up[3];
        float zNear;
        float pixel[2];
        float depthMode;
        float time;
        float bandOrigin[3][4];
        std::int32_t bandBase[3][4];
        float bandInfo[3][4];
        float bandFade[3][4];
        float bandShape[3][4];
        float particle[4];
        float motion[4];
        float tint[4];
        float mist[4];
        float grade[4];
        float cover[4];
        float camPos[4];
        float flash[4];
        float flashColor[4];
        float bolt[4];
        float ground[4];
        float coverColor[4];
        float wetTint[4];
        float peopleInfo[4];
        float people[MAX_PEOPLE][4];
        float clouds[4];
        float dust[4];
        float flashDir[4];
        float boltPlane[4];
        float boltSeg[BOLT_SEGMENTS][4];
    };
    static_assert(sizeof(Constants) % 16 == 0);

    // The camera as the game wrote it: where it is, its forward, left and up, and the tangents of half its field
    struct Camera
    {
        glm::vec3 position{0.0f};
        glm::mat3 axis{1.0f};
        float tanHalfFovX = 1.0f;
        float tanHalfFovY = 1.0f;
    };

    // The frame being drawn: its size, the depth buffer's near plane and whether it is reversed (2) or not (1), and the
    // film's time in seconds; viewmodel: the view is a first-person one, with the player's hands and gun close in front
    // of it (the ground's cover and wetness are kept off what is that near, whose faces they would take as patches;
    // in any other view they go as near as there is a surface to read)
    struct Frame
    {
        float width = 1920.0f;
        float height = 1080.0f;
        float zNear = 1.0f;
        int depthMode = 2;
        double seconds = 0.0;
        bool viewmodel = false;
    };

    // drops that fall as streaks (not flakes, grains or embers): what lightning and the rings of rain go with
    bool IsRain(const Weather& weather);
    // whether there is anything to draw: something falling, the mist, the overcast or the ground's wetness or cover
    bool Active(const Weather& weather);

    Constants Build(const Weather& weather, const Camera& camera, const Frame& frame,
                    std::span<const glm::vec3> people);

    // The rain on the lens (LensRainShader.hpp has the shader): its constant buffer, field for field as the shader's cbuffer
    // has it. The pass draws over the picture on its own, whether the rest of the weather is on or not
    struct LensRainConstants
    {
        float pixel[2];
        float aspect;
        float time;
        float amount;
        float size;
        float speed;
        float blur;
        float hasMips;
        float unused[3];
    };
    static_assert(sizeof(LensRainConstants) == 48);

    // whether the glass has any rain on it
    bool LensRainActive(const Weather& weather);
    // The lens rain's constants for a frame of this size at this moment of the film; hasMips: the frame is there with its
    // mips made too, so what a drop shows can be blurred
    LensRainConstants BuildLensRain(const Weather& weather, float width, float height, double seconds, bool hasMips);

    // The lightning at a moment of the film: strikes come at random through it (one in a slot of the interval, some
    // slots none), each a few flickers of light of different heights over about half a second. The flash is how bright
    // the picture is lit now, the bolt how bright the line in the sky is (the first flickers only) and which way
    struct LightningNow
    {
        float flash = 0.0f;
        float bolt = 0.0f;
        float azimuth = 0.0f;
        float seed = 0.0f;
    };
    LightningNow LightningAt(double seconds, float every, float yawDegrees, float spreadDegrees);
}  // namespace IWXMVM::D3D11::WeatherMath
