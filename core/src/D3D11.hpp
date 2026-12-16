#pragma once
#include "Graphics/Weather.hpp"
#include "Types/Particles.hpp"
#include "Types/ScreenTrack.hpp"
#include "Utilities/SceneOverrides.hpp"

// The editor over a game that renders with Direct3D 11 (T6). Core's D3D9 module hooks the device's EndScene; a D3D11
// game has none, so this hooks the swap chain's Present and ResizeBuffers, found through a swap chain of its own made
// for a moment (whose functions in dxgi.dll the game's swap chain shares). The game's device, context and window come
// from its swap chain the first time it presents.
//
// What this covers so far: the editor's UI, the game view (the game's frame copied into a texture the editor shows),
// images and capture's reading of the frame. Not yet: the 3D drawing of gizmos (GFX), the depth buffer, ReShade.
namespace IWXMVM::D3D11
{
#ifdef IRIS_RT
    // Experimental renderer input, published as one snapshot from the game thread.
    struct LabLight
    {
        glm::vec3 position{};
        float radius = 0.0f;
        glm::vec3 direction{1, 0, 0};
        float outerCos = -1.0f; // -1: point light
        glm::vec3 color{};
        float innerCos = 1.0f;
    };
    void SetLabLights(std::span<const LabLight> lights);
    bool RayTracingOwnsCustomLights();
    // The Ray Tracing addon (the Addons tab): the folder it is in (its helper program and shaders) once it is installed,
    // checked and switched on, none when it isn't. Without it nothing of the ray tracing runs: the game goes on as it did.
    // Any thread; the render thread takes it up at its next frame (and closes the helper first, when it is turned off).
    void SetRayTracingAddon(const std::optional<std::filesystem::path>& folder);
    // whether the render thread has taken the addon up (false once it has let go of it, the helper closed): what the
    // Addons tab waits for before it replaces or removes the addon's files
    bool RayTracingAddonActive();
    // the Ray Tracing addon's settings: the panels of the ray tracing, for the Addons tab (the render thread)
    void DrawRayTracingPanels();
    // whether Enable ray tracing is ticked (and the addon is on): until it is, the plugin notes and captures nothing for it
    bool RayTracingWanted();
    bool ShouldSuppressNativeLights();
    // Every animated object the game hands to its renderer: players, bodies, the editor's actors and props. The ray tracer
    // takes players and actors from this list, as it is what is really drawn. kind: 0 the game's own, 1 an editor actor,
    // 2 an editor prop.
    struct RigidScenePlacement
    {
        glm::vec4 rotation;
        glm::vec3 origin;
        float scale;
    };
    static_assert(sizeof(RigidScenePlacement) == 32);
    struct SceneObject
    {
        const void* object;
        int kind, entity;
        std::optional<RigidScenePlacement> rigid;
        std::vector<std::uint8_t> header, poses;   // the object (0x7C bytes) and its bones, copied by SealSceneObjects
        std::vector<SceneOverrides::Override> overrides;   // what the game swaps as it draws the object's models: a weapon's camo
    };
    // 'overrides': the game's image and material overrides the object was handed with (SceneOverrides.hpp; T6's Props.cpp reads them
    // from the renderer's table as the object is added). A weapon's camo is made of them.
    void NoteSceneObject(const void* object, int kind, int entity, std::span<const SceneOverrides::Override> overrides = {});
    // whether players hold the first-person gun models (the Ray Tracing panel's "Players hold the first-person gun
    // models", "rt_player_view_guns"); T6 swaps them as a player's DObj is built. Any thread.
    bool PlayerViewGuns();
    // whether the map's own lens flare effects are hidden: the ray-traced picture is shown with its clean picture on and the
    // game's flares not kept (RtCleanPicture; Ray Tracing panel, "Keep the game's own sun flare"). Any thread.
    bool RtHidesGameFlares();
    // The sky of the traced picture when it draws one of its own (an HDRI's, the time of day's) in the place of the map's: where
    // its sun is, for the editor's Lens Flare (T6's Camera.cpp puts the flare there). replaced: the picture has such a sky;
    // visible: it has a sun (or a moon) above the horizon; direction: toward it, in the world. Not replaced while the map's own
    // sky is the one seen (the map's sun is the sun then). Any thread.
    struct RtSkySun
    {
        bool replaced = false, visible = false;
        glm::vec3 direction{0.0f, 0.0f, 1.0f};
    };
    RtSkySun GetRtSkySun();
    void NoteRigidSceneModel(const void* model, const RigidScenePlacement& placement);
    // Called on the game's thread as it starts its next frame: copies the bones of the objects of the frame just handed
    // to the renderer, complete and still in place. (The bones live in memory the game fills anew every frame.)
    void SealSceneObjects();
    std::optional<std::vector<SceneObject>> TakeSceneObjects();   // the last sealed frame's, once
    // A light the game's own effects add to its scene (muzzle flashes, explosions): linear colour times intensity, fading
    // out at radius. Noted as the game adds them, handed over frame by frame with the scene objects.
    struct EffectLight
    {
        glm::vec3 position{};
        float radius = 0.0f;
        glm::vec3 color{};
    };
    void NoteEffectLight(const EffectLight& light);
    std::vector<EffectLight> GetEffectLights();   // the last sealed frame's
    struct LabStaticLight
    {
        glm::vec4 positionRadius;
        glm::vec4 directionOuter;
        glm::vec4 colorInner;
        std::uint32_t assetIndex;
        float sourceRadius;
    };
    struct LabGeometry
    {
        std::string world;
        std::vector<LabStaticLight> staticLights;
        std::vector<glm::vec3> triangles; // world-space triangle list, independent of camera visibility
        std::vector<glm::vec2> uvs; // texture coordinates, parallel to triangles (empty if unavailable)
        std::vector<std::uint32_t> normals; // the game's smooth vertex normals, 10:10:10 as (n * 0.5 + 0.5), parallel to triangles; (512,512,512) = none
        // colorSrv: the game's own ID3D11ShaderResourceView* for the material's colour map (same device), null if none found
        // region = the material's camera region byte (0 opaque, 1/4 decal, 3 emissive, 10 shadow-only caulk)
        struct MaterialRange { std::string material; std::uint32_t first, count; void* colorSrv = nullptr; std::uint8_t region = 0; std::uint8_t blend = 0x65; /* state bits: src blend nibble | dst blend nibble << 4 (0x65 = alpha over) */ void* specSrv = nullptr; /* the material's specular map (semantic 8): colour = F0, alpha = gloss */ void* normalSrv = nullptr; /* the material's normal map (semantic 5), null when it only has the identity one */ float cutout = 0.0f; /* alpha-tested material (foliage, grates): texels below this alpha are holes; 0 = solid */ std::uint8_t layerOrder = 0; /* generated layer index, 0 for standalone draws */ char layerMode = 0; std::size_t layerWeightStart = 0; std::string part; };
        std::vector<MaterialRange> materialRanges;
        std::vector<std::shared_ptr<void>> textureViews; // one owning reference for each view in the snapshot
        std::vector<std::uint8_t> layerWeights; // per-corner weights of generated material layers
        std::uint32_t skippedSurfaces = 0;
        std::uint32_t staticProps = 0;
    };
    void SetLabGeometry(std::shared_ptr<const LabGeometry> geometry);
    void DrawLightingLabControls();
    bool IsSurfacePicking();
    void CancelSurfacePicking();
    void PickSurface(float u, float v);
    void DrawSurfaceSelection(float x, float y, float width, float height);
    void CancelLedScreenPicking();
    bool IsLedScreenPicking();
    void PickLedScreen(float u, float v);
    void DrawLedScreenEditor();
    bool IsMapMaterialPicking();
    void CancelMapMaterialPicking();
    void PickMapMaterial(float u, float v);
    void DrawMapMaterialEditor();
    // Player and weapon materials: a click in the game view picks the part to edit.
    bool IsActorPicking();
    void CancelActorPicking();
    void PickActorPart(float u, float v);
    void DrawActorMaterialEditor();
    // Called by the game thread when preparing a demo frame's film constants.
    bool ShouldBypassNativeFilmGrade();
    // The editor's Filmtweaks for the picture the ray tracing grades itself: the game's grade is put aside then (above), so they
    // are applied to the finished picture. values: 40 floats, the shadows', midtones' and highlights' matrices (each three rows of
    // (weights, offset)), then where the shadows end and the highlights start and how far each edge softens; null says the
    // Filmtweaks are off. The game thread, each frame it puts the game's grade aside.
    void SetLabFilmtweaks(const float* values);
#endif  // IRIS_RT
    // Hooks Present and ResizeBuffers. Any thread, before or after the game made its swap chain.
    void Initialize();

    // The game's window and device, null before its first frame
    HWND FindWindowHandle();
    ID3D11Device* GetDevice();
    ID3D11DeviceContext* GetContext();
    // the size of the back buffer of the frame being drawn; none outside a frame
    std::optional<ImVec2> GetBackBufferSize();
    // how often the game has made its swap chain again or resized its buffers (a vid_restart's), as D3D9's resets
    std::uint32_t GetResetCount();
    // the size the game's back buffers are resized to whatever it asks (a capture's render size, larger than the
    // window Windows lets it have: the picture is scaled into it); none for the game's own
    void SetBufferSizeOverride(std::optional<std::pair<std::int32_t, std::int32_t>> size);

    // A copy of the game's frame for the game view, sized from the back buffer (ImGui scales it when it draws)
    struct GameViewTexture
    {
        ID3D11Texture2D* texture = nullptr;
        ID3D11ShaderResourceView* view = nullptr;
        UINT width = 0;
        UINT height = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    };
    // Render thread, inside the frame: copies the back buffer into the texture, made again when the back buffer's
    // size or format changed (multisampled back buffers are resolved)
    bool CaptureBackBuffer(GameViewTexture& target);
    void Release(GameViewTexture& target);

    // ImGui::Image without blending: the game's frame has whatever alpha it was drawn with, which the image would
    // otherwise be see-through by
    void DrawOpaqueImage(ImTextureID texture, ImVec2 size);

    // An image file (PNG and the like) in memory as a texture ImGui can draw; render thread
    bool CreateTextureFromMemory(const std::uint8_t* data, std::uint32_t size, ImTextureID& texture,
                                 ImVec2& dimensions);
    void ReleaseTexture(ImTextureID texture);

    // For a capture, render thread, inside the frame: the back buffer read back to memory (resolved when multisampled,
    // through a staging texture kept until ReleaseFrameReading), handed to use as rows of 4 bytes a pixel, rowPitch
    // apart. False when it couldn't be read, or isn't 8 bits a channel.
    bool ReadFrame(const std::function<void(const std::uint8_t* pixels, std::uint32_t rowPitch, std::uint32_t width,
                                            std::uint32_t height)>& use);
    // The frame's Depth or Normals stream as it was worked out, four floats a pixel (rows rowPitch bytes apart), for a
    // capture's EXR files: drawn along with the stream in DrawStreamPass, so only the frame just drawn, and once. False
    // when there isn't one (the stream isn't drawn, or no float target): then the frame is read as ReadFrame does.
    bool ReadDataFrame(const std::function<void(const float* pixels, std::uint32_t rowPitch, std::uint32_t width,
                                                std::uint32_t height)>& use);
    void ReleaseFrameReading();
    // the channels' order in what ReadFrame hands over, as ffmpeg names it ("rgba" or "bgra"); the frame's back buffer's
    std::string_view GetFramePixelFormat();

    // A blur of the mod's over the game's whole frame (Features_ScreenBlur), drawn into the back buffer before the
    // frame is captured or the editor drawn (and before ReShade's effects), so recordings have it and the editor's UI
    // doesn't. Any thread.
    struct ScreenBlur
    {
        enum Type
        {
            NONE = 0,
            DIRECTIONAL = 1,
            RADIAL = 2,
            LENS = 3,  // by depth, as a camera lens: needs depth
        };
        Type type = NONE;
        float strength = 0.0f;     // how far it smears, as a part of the frame's height
        float angle = 0.0f;        // directional: degrees, 0 to the right, 90 up
        float centerX = 0.5f;      // radial: where it streaks out from, 0 to 1 across and down
        float centerY = 0.5f;
        float clearRadius = 0.0f;  // radial: how far out stays sharp, as a part of the frame's height

        // lens: what's sharp, in the depth's units; the focal length (mm, full frame) and f-number; the bokeh's blades
        // (under 3 round, 10 the shape of Components::ApertureImage's picture) and how much bright spots stand out;
        // the picture tinted by focus instead (not while a capture runs)
        float focusDistance = 300.0f;
        float focalLength = 50.0f;
        float aperture = 2.8f;
        float blades = 0.0f;
        float highlights = 1.0f;
        float amount = 1.0f;     // times the lens's blur
        float maxSize = 0.04f;   // the largest blur radius, as a part of the frame's height
        float swirl = 0.0f;      // 0 to 1: the discs squeezed to cat's eyes towards the edges
        float ring = 0.0f;       // 0 to 1: the discs brighter at their rims
        float bokehScaleX = 1.0f;  // 0.1 to 1: the discs' width and height (an oval bokeh)
        float bokehScaleY = 1.0f;
        // the pin (0 to 1 across and down), where the depth is read back (GetPointDepth); with followPoint the focus
        // is the depth there each frame instead of focusDistance
        float pointX = 0.5f;
        float pointY = 0.5f;
        bool followPoint = false;
        // followPoint: seconds of the film the focus takes to follow (0 at once); with autoFocus, how long a move to
        // a new subject takes (a subject that moves is followed closely whatever it is)
        float smoothing = 0.0f;
        bool showFocus = false;
        // lens: the focus on what Components::Tracking's focus track follows: its distance along the view each frame,
        // the pin on it
        bool trackFocus = false;
        // lens: the focus on the subject in frame each frame (with followPoint, smoothed as it): autoArea of the
        // picture's middle looked at, a subject at least autoSize of it
        bool autoFocus = false;
        float autoArea = 0.5f;
        float autoSize = 0.06f;
        // auto focus: a player or an actor in the look area (by where its head and chest are on the picture, from the
        // game's bones) is the subject before the nearest sizeable thing is
        bool autoPeople = true;
        // lens: the cinematic bokeh, its far lights drawn as discs: how bright they are (0 to 4), how soft their edges
        // (0 crisp to 1) and how much chromatic aberration they have (0 to 1)
        bool cinematic = false;
        float bokehIntensity = 1.0f;
        float bokehEdge = 0.2f;
        float bokehFringe = 0.4f;
        // lens: the tilt shift (Types::DoF's: tiltBlur 0 none to 1 as much as the lens may blur, its band across the
        // picture) and the split diopter (a second focus distance, in the depth's units, on one side of a line across
        // the picture, with a soft seam)
        float tiltBlur = 0.0f;
        float tiltPosition = 0.5f;
        float tiltAngle = 0.0f;
        float tiltWidth = 0.2f;
        float tiltSoftness = 0.3f;
        bool diopter = false;
        float diopterPosition = 0.5f;
        float diopterAngle = 90.0f;
        float diopterSoftness = 0.1f;
        float diopterDistance = 80.0f;
        // where the game keeps the view of its linear depth (each pixel's distance from the camera, in its units),
        // read each frame (the game makes it again with its renderer)
        ID3D11ShaderResourceView* const* depth = nullptr;
        // and of its depth buffer, read when the linear depth has nothing (as zNear / (1 - z), or zNear / z when
        // reversed, found from where most of the picture is)
        ID3D11ShaderResourceView* const* hardwareDepth = nullptr;
        float zNear = 4.0f;
    };
    // The shine: the sun's highlights added to every surface the depth buffer has in front of the sky (0 strength: none),
    // the gloss 0 (broad) to 1 (tight). Before the depth of field and the rest. Any thread.
    void SetShine(float strength, float gloss);
    // The ambient occlusion: the dark where surfaces meet (a corner, under a prop, a foot on the floor), worked out of
    // the depth buffer and darkening the frame (0 strength: none, 1 the ordinary, up to 4); the radius, in the game's
    // units, of the space round each point it looks at. Before the shine. Any thread.
    void SetOcclusion(float strength, float radius);
    // The volumetric light, seen in the air: the sun's shafts through gaps in what stands before it (sun), the scene's
    // own lights' (lights: the Actors tab's, point and spot, 0 none) and the glow of bright things (glow: a lamp, a
    // screen, a flash). Each 0 for none, 1 the ordinary, up to 4; reach (0.05 to 2: how far along the picture the sun's
    // shafts and the glow are looked for, in pictures) and haze (0 to 10: how much air the light shows in). After the
    // shine. Any thread.
    void SetVolumetrics(float sun, float lights, float glow, float reach, float haze);
    // The fog: air thick enough to see, thickest at the height the camera was when it was turned on (moved by level, in
    // the game's units) and thinning over height (the distance up it takes to thin by a factor of 2.7), lit by the
    // sun, by the lights and by what glows (their strengths above) so it shows them. 0 density is none, up to 10.
    // Before the shine's and the rest's. Any thread.
    void SetFog(float density, float height, float level);
    void SetWeather(const Weather& weather);
    // The people of the scene (the demo's players and the actors) as the weather leaves them out of what it lays over the
    // ground (snow, wetness, puddles): the middle of each (its pelvis), the 16 nearest the camera. Their depth is a low
    // poly mesh, whose flat faces took the cover as patches. viewmodel: the view is a first-person one, with the player's
    // hands and gun close in front of it (what the cover and the wetness keep off). Handed over each frame of a film while
    // WeatherNeedsPeople says so. Any thread.
    void SetWeatherPeople(std::vector<glm::vec3> centres, bool viewmodel);
    bool WeatherNeedsPeople();

    // A particle emitter of the scene (Types::ParticleEmitter) as the renderer draws it: its values as its keys have
    // them at this moment, and where it was (and which way it pointed) over the last stretch of time its particles
    // live, so those put out as it moved start from where it was. Handed over each frame of a film by the game, with
    // every emitter of the scene (none to clear them). Any thread.
    inline constexpr int PARTICLE_PATH_SAMPLES = 33;
    inline constexpr int MAX_PARTICLE_SYSTEMS = 8;
    struct ParticleSystem
    {
        std::uint32_t id = 0;
        Types::ParticleEmitter emitter;
        glm::vec3 color{1.0f};  // gamma: what the particles start as
        float brightness = 1.0f;
        float radius = 0.0f;  // how big the place they start from is
        float spread = 0.0f;  // degrees across
        // seconds into its bar, and how long its bar is: it puts none out after that, those it has go on
        double time = 0.0;
        double emitSeconds = 0.0;
        // the stretch of time the path covers, ending now: the sample i is at time - history * (1 - i / (n - 1))
        float history = 0.0f;
        std::array<glm::vec3, PARTICLE_PATH_SAMPLES> path{};
        std::array<glm::vec3, PARTICLE_PATH_SAMPLES> aim{};
        // what a particle is born with is what its keys had then: the values at each of those moments (the same
        // sample i). The numbering of the particles goes by the most rate there is, a rate below that putting out
        // only the share of them it is of it (rate is that share, 0 to 1), and the look back for those alive by the
        // longest life.
        struct Birth
        {
            float life = 2.0f, lifeVariation = 0.0f;
            float speed = 0.0f, speedVariation = 0.0f;
            float size = 2.0f, sizeVariation = 0.0f;
            float rate = 1.0f;
            float spread = 0.0f;  // degrees across
            float radius = 0.0f;
        };
        std::array<Birth, PARTICLE_PATH_SAMPLES> birth{};
        float maxRate = 40.0f;
        double maxLife = 2.0;  // with its variation
        // the world's height they bounce off, when they bounce and there is a floor
        std::optional<float> floorZ;
    };
    void SetParticleSystems(std::vector<ParticleSystem> systems);
    // A light of the scene as the volumetric light sees it: where it is, how far it reaches, its colour (linear, at its
    // brightest channel 1) and how bright, and for a spot which way it points, its cone (the whole angle in degrees; 0
    // for a point light) and how soft its edge is (0 to 1). Handed over each frame of a film by the game, with every
    // light of the scene (none to clear them). Any thread.
    struct VolumeLight
    {
        glm::vec3 position{0.0f};
        float radius = 0.0f;
        glm::vec3 color{1.0f};
        float intensity = 1.0f;
        glm::vec3 direction{0.0f, 0.0f, 1.0f};
        float cone = 0.0f;
        float softness = 0.0f;
    };
    void SetVolumeLights(std::vector<VolumeLight> lights);
    void SetScreenBlur(const ScreenBlur& blur);
    // Pictures of the user's own standing in the world this frame (a prop that is an image): each one's file, where
    // its centre is, the way its right edge and its top are from there, how wide it is (as high as the picture's
    // shape makes it), how much of it shows and how bright, and whether it turns to the camera. Handed over each
    // frame by the game while a film plays; drawn over the frame, behind what is in front of them. Any thread.
    struct ImagePlane
    {
        std::string file;
        glm::vec3 centre{0.0f};
        glm::vec3 right{0.0f, -1.0f, 0.0f};
        glm::vec3 up{0.0f, 0.0f, 1.0f};
        float width = 64.0f;
        float opacity = 1.0f;
        float brightness = 1.0f;
        bool facesCamera = false;
        // laid on what is drawn there (within reach of it, either side) instead of standing flat: it follows a
        // wall's shape or a flag's folds; and how much of that surface's light it takes (its shadows)
        bool wraps = false;
        float reach = 16.0f;
        float sceneLight = 0.0f;
        // its height against what the picture's shape makes it (1: its own shape)
        float stretch = 1.0f;
    };
    void SetImagePlanes(std::vector<ImagePlane> planes);

    // A picture of a loaded model, for the prop browser's tiles (an ImTextureID, kept here): none while it's being
    // made (a few a frame: asked again, it comes) or can't be. The render thread's, as the editor's windows are drawn.
    void* GetModelThumbnail(const std::string& model);
    // An old console's look (the Look tab's Low Poly): the picture in pixels this many of the screen's wide (1 as it
    // is), and the scene's textures unfiltered (each texel a square) and halved textureDetail times. Any thread.
    struct Retro
    {
        int pixelSize = 1;
        bool blockyTextures = false;
        int textureDetail = 0;
    };
    void SetRetro(const Retro& retro);

    // Surfaces the game draws that the caller made buffers for (the multiplayer game's extra characters: one index
    // buffer a surface), found by their index buffer when the game draws them, and the textures they are read with.
    // The game may bind another material's pictures for such a surface (the one its sort key names, or the one drawn
    // before it): for a draw of one, each bound view that is a picture of some kind (`kinds`: a view and the name hash
    // of the sampler it is read through, 0 where it is more than one) other than the surface's own of that kind
    // (`own`) is put back for the surface's own, and as it was after the draw.
    // Replaces what was set; nothing set (no surfaces) leaves the game's draws alone. Any thread.
    struct SurfaceViews
    {
        void* indexBuffer = nullptr;
        std::uint32_t indexCount = 0;  // of a draw of all of it
        std::uint32_t tag = 0;         // the caller's, given back
        // a sampler's name hash, and the place the surface's view for it is kept (a picture's first field), read each
        // time it's put back: the game makes its pictures' views again as it streams them, and lets the old go
        std::vector<std::pair<std::uint32_t, void* const*>> own;
    };
    void SetSurfaceViews(std::vector<SurfaceViews> surfaces, std::vector<std::pair<void*, std::uint32_t>> kinds);
    // What the game bound for a draw of a surface (a view of a texture 2D: its size and DXGI format)
    struct BoundView
    {
        std::uint32_t slot = 0;
        void* view = nullptr;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t format = 0;
        bool swapped = false;  // put back for the surface's own
    };
    struct SurfaceBinding
    {
        std::uint32_t tag = 0;
        std::uint32_t indexCount = 0;
        void* indexBuffer = nullptr;
        void* vertexBuffer = nullptr;  // the first slot's
        std::vector<BoundView> views;
    };
    struct SurfaceDraws
    {
        struct Count
        {
            std::uint32_t tag = 0;
            std::uint32_t draws = 0;
            std::uint32_t swapped = 0;  // of them with a view put back
        };
        // the surfaces drawn since the last call, and how often
        std::vector<Count> counts;
        // each new way a surface was bound (a few of each), and the draws that bound a view of the surfaces' pictures
        // from an index buffer that isn't theirs (their tag is unset)
        std::vector<SurfaceBinding> bindings;
        std::vector<SurfaceBinding> others;
        std::uint32_t looked = 0;  // indexed draws with an index count of a surface's
    };
    SurfaceDraws TakeSurfaceDraws();

    // The Blur section's directional or radial blur (its type NONE, DIRECTIONAL or RADIAL), drawn after the screen
    // blur (the depth of field's Lens) and the flare, so it smears both
    void SetPictureBlur(const ScreenBlur& blur);
    // the depth at the pin while the lens blur is on, a few frames old; none otherwise
    std::optional<float> GetPointDepth();
    // where the lens's focus follows something, the pin on the picture it's at (none while nothing or not in view)
    std::optional<glm::vec2> GetTrackedFocus();
    // and where the lens's second sharp point (Components::Tracking's second focus track) is on the picture
    std::optional<glm::vec2> GetTrackedFocus2();
    // What the lens's Auto focus found, a few frames old: the distance of the subject it picked (none while it found
    // nothing in range) with where that is on the picture (0 to 1), and the distance the lens is focused at now
    // (smoothed). Read back each frame while Auto is on; none otherwise or when it's older than a second.
    struct AutoFocusInfo
    {
        float subject = 0.0f;
        glm::vec2 at{0.5f, 0.5f};
        float focus = 0.0f;
        bool person = false;  // the subject is a player or an actor, found by its bones
    };
    std::optional<AutoFocusInfo> GetAutoFocusInfo();
    // The depth (the game's units, along the view) at a spot of the picture, read from the depth buffer the lens flare
    // has (Components::LensFlare::GetDepthBuffer): asked for, then there a few frames later (none until then, or
    // where nothing is drawn). Any thread.
    void RequestDepthAt(glm::vec2 uv);
    std::optional<float> GetDepthAt(glm::vec2 uv);

    // As D3D9::ReleaseForUnload: the render thread lets go of the UI at its next Present, after which the hooks only
    // pass through
    bool ReleaseForUnload(std::chrono::milliseconds timeout);
}  // namespace IWXMVM::D3D11
