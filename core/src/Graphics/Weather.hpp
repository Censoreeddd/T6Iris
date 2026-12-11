#pragma once

// The weather's settings: what falls through the scene and the air it falls in, as the Weather section of the Look tab
// sets them. The renderer's pass (D3D11.cpp's DrawWeather, with the shader of WeatherShader.hpp) draws them; what it
// reads of them is worked out in WeatherMath.cpp, apart from Direct3D so it can be tested.
namespace IWXMVM::D3D11
{
    // The weather: rain, snow, dust or embers falling through the scene, in front of what the depth buffer says is behind
    // them and hidden by what is in front of them, and the air it is in (mist, an overcast light). The particles are
    // fixed in the world's air (which moves as the wind and the fall do) so a moving camera passes them as it should.
    // Speeds are in the game's units a second (negative: rising); amount 0 is none (the mist and the overcast still
    // draw). After the volumetric light. Any thread.
    struct Weather
    {
        float amount = 0.0f;       // how many, 0 to 4
        float speed = 400.0f;      // how fast they fall (negative: rise)
        float wind = 0.0f;         // how fast the wind takes them sideways
        float windYaw = 0.0f;      // which way, degrees round from the map's x axis
        float size = 0.14f;        // a particle's radius at the nearest, in the game's units
        float streak = 0.6f;       // how long a streak a particle's motion makes of it (1: what a 24th of a second is)
        float sway = 0.0f;         // how far it wanders from its path, in the game's units
        float opacity = 0.5f;
        glm::vec3 color{0.8f, 0.85f, 0.95f};
        float glow = 0.0f;         // 0 lit by the scene's light, 1 shining by its own (embers)
        bool round = false;        // flakes and grains instead of streaks
        float dim = 0.5f;          // how dim the dimmest are, of the brightest
        float lift = 0.0f;         // 1: never darker than what is behind it
        float mist = 0.0f;         // how thick the distance's mist is, 0 to 5
        glm::vec3 mistColor{0.6f, 0.65f, 0.7f};
        float overcast = 0.0f;     // the colour drawn out and the light lowered, 0 to 1
        float shelter = 0.0f;      // 1: none falls under a roof
        // lightning, with rain only (it is ignored for anything else): how bright the flashes are (0 none), the seconds
        // between strikes on average, and where bolts show in the sky: which way round, in degrees from the map's x
        // axis, and how wide an arc of it
        float lightning = 0.0f;
        float lightningEvery = 10.0f;
        float boltYaw = 0.0f;
        float boltSpread = 70.0f;
        // the ground, where it faces up and is in the open: how wet it is, how much of it is puddles, how many splashes
        // and rings the rain makes (0 to 1 each), and how much of it is covered and by what (snow, ash, sand)
        float wetness = 0.0f;
        float puddles = 0.0f;
        float splashes = 0.0f;
        float cover = 0.0f;
        glm::vec3 coverColor{0.92f, 0.95f, 1.0f};
        // the sky: how much of it is cloud (0 clear, 1 overcast, the clouds drifting with the wind), and how dark and
        // heavy they are (0 a bright grey, 1 a storm's); the mist's colour is the cloud's
        float clouds = 0.0f;
        float cloudDark = 0.0f;
        // how much the air's thickness varies as the wind carries it (0 even, 1 in billows and walls of dust or smoke),
        // for the mist
        float turbulence = 0.0f;
        // how much the wet ground and the puddles mirror what is above and round them (0 as they were, 1 a mirror's
        // worth): buildings, the people and the sky, as far as the picture shows them
        float reflections = 0.0f;
        // rain on the lens, drawn over the picture on its own (it needs none of the rest): how wet the glass is (0 dry,
        // 1 streaming), how big the drops are and how fast the big ones run (1 each as it usually is)
        float lensRain = 0.0f;
        float lensSize = 1.0f;
        float lensSpeed = 1.0f;
    };
}  // namespace IWXMVM::D3D11
