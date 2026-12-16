#include "StdInclude.hpp"
#include "Utilities/PathUtils.hpp"
#include <atomic>
#include <bitset>
#include <map>
#include <memory>
#include <mutex>
#include <process.h>
#include <set>
#include <shellapi.h>
#include <tuple>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include "UI/Toasts.hpp"
#include "D3D11.hpp"
#include "Graphics/LensRainShader.hpp"
#include "Graphics/WeatherMath.hpp"
#include "Graphics/WeatherShader.hpp"
#include "Graphics/WeatherShaderLegacy.hpp"

#include "MinHook.h"
#include <d3dcompiler.h>
#pragma comment(lib, "d3dcompiler.lib")
#ifdef _MSC_VER
// wincodec.h (the Windows SDK's) has a struct with a D2D1_PIXEL_FORMAT in it, a type the Windows SDK's dcommon.h
// declares. The DirectX SDK (June 2010) has an older dcommon.h, found first, without that type and with the same
// include guard, so the Windows SDK's isn't read: the build stopped at "wincodec.h(1173): 'PixelFormat': unknown
// override specifier". The type is declared here, with the members the Windows SDK gives it; nothing else of this
// file uses it.
struct D2D1_PIXEL_FORMAT
{
    DXGI_FORMAT format;
    UINT alphaMode;  // (a D2D1_ALPHA_MODE there)
};
#endif
#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")

#include "Mod.hpp"
#include "ReShade.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "Components/CaptureManager.hpp"
#include "Components/ExternalPropRenderer.hpp"
#include "Components/Playback.hpp"
#include "Components/LensFlare.hpp"
#include "Components/Tracking.hpp"
#include "Components/SkyReplace.hpp"
#include "Components/LensDirt.hpp"
#include "Components/Lens.hpp"
#include "Components/ApertureImage.hpp"
#include "Components/ApertureSamples.hpp"
#include "Components/LensBand.hpp"
#include "Components/Rendering.hpp"
#include "Utilities/Faults.hpp"
#include "Utilities/HdrImage.hpp"
#include "Utilities/HdrLibrary.hpp"
#include "Utilities/MathUtils.hpp"
#include "UI/UIManager.hpp"
#include "UI/Components/CaptureMenu.hpp"
#include "Utilities/HookManager.hpp"
#ifdef IRIS_RT
// the ray traced lighting, the Ray Tracing addon's part of the plugin (it does nothing until the addon is installed and
// switched on in the Addons tab; see LightingLab.inl)
#include "Graphics/Graphics.hpp"
#include "UI/Components/DemoLoader.hpp"
#include "LightingLabShader.hpp"
#include <intrin.h>
#include "XAudio2Abi.hpp"   // not <xaudio2.h>: see the note in that file
#include <wrl/client.h>
#include <bit>
#include <chrono>
#include <execution>
#include <future>
#include <numeric>
#include <tlhelp32.h>
#endif

namespace IWXMVM::D3D11
{
    namespace
    {
        void ForgetPlaneImages();
        void ForgetThumbnails();
        // IDXGISwapChain's vtable: IUnknown (3), IDXGIObject (4), IDXGIDeviceSubObject (1), then Present and on
        constexpr std::size_t PRESENT_INDEX = 8;
        constexpr std::size_t RESIZE_BUFFERS_INDEX = 13;

        typedef HRESULT(__stdcall* Present_t)(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags);
        Present_t Present = nullptr;
        // DXGI's own Present under a wrapper of the game's swap chain in front of it (ReShade's, whose Present draws
        // its effects and its menu and then calls this one): found as the mod starts (FindInnerPresent), hooked only
        // when the frame's work can't go in ReShade's events (InnerPresent_Hook); null without a wrapper
        void* innerPresentAddress = nullptr;
        Present_t InnerPresent = nullptr;
        bool innerPresentHooked = false;
        // a frame begun in Present_Hook before the wrapper's effects, for InnerPresent_Hook to capture and draw the UI
        // over after them; and whether DXGI's own Present ever failed to come after one (it's drawn in Present then)
        bool frameAwaitsInner = false;
        bool innerPresentMissed = false;
        typedef HRESULT(__stdcall* ResizeBuffers_t)(IDXGISwapChain* swapChain, UINT bufferCount, UINT width,
                                                     UINT height, DXGI_FORMAT format, UINT flags);
        ResizeBuffers_t ResizeBuffers = nullptr;

        // The game's, all touched on its render thread only (Present, ResizeBuffers), once the first frame came
        IDXGISwapChain* gameSwapChain = nullptr;  // not held: the game owns it
        std::atomic<HWND> gameWindow = nullptr;
        ID3D11Device* device = nullptr;          // held
        ID3D11DeviceContext* context = nullptr;  // held
        ID3D11RenderTargetView* backBufferView = nullptr;
        // Borrowed only within BeginFrame. Iris effects can read the world and external geometry together.
        ID3D11ShaderResourceView* externalFrameDepth = nullptr;
        ID3D11ShaderResourceView* externalWorldDepth = nullptr;
        ID3D11BlendState* opaqueBlendState = nullptr;
        // the game view's picture, scaled with a Catmull-Rom filter (sharper than ImGui's bilinear one, as the
        // picture is shown smaller than the game draws it); none if it couldn't be made, and ImGui's is used
        ID3D11PixelShader* gameViewShader = nullptr;
        bool gameViewShaderTried = false;
        // what a capture reads the frame back through
        ID3D11Texture2D* readStaging = nullptr;
        ID3D11Texture2D* readResolved = nullptr;
        D3D11_TEXTURE2D_DESC readDesc{};
        // the swap chain of the frame being drawn, null outside one
        IDXGISwapChain* frameSwapChain = nullptr;

        // The screen blur (SetScreenBlur): its settings, and what draws it, the frame copied into a texture it reads
        std::mutex screenBlurMutex;
        ScreenBlur screenBlur{};
        ScreenBlur pictureBlur{};  // the Blur section's (SetPictureBlur)
        ID3D11VertexShader* blurVertexShader = nullptr;
        ID3D11PixelShader* blurPixelShader = nullptr;
        // the lens's three passes (half size: its colour and blur, then the gather; then the full size), and their
        // two half size textures
        ID3D11PixelShader* lensPixelShader = nullptr;  // the composite
        // a multi-pass capture's Depth and players' passes (DrawStreamPass)
        ID3D11PixelShader* depthPassShader = nullptr;
        ID3D11PixelShader* greenPassShader = nullptr;
        ID3D11PixelShader* normalPassShader = nullptr;
        ID3D11PixelShader* mattePassShader = nullptr;
        // the effects alone (PassType::Effects, EffectsMatte): the particles are drawn into a layer of their own, over
        // nothing, and the stream is that layer over the screen's colour, or its alpha
        ID3D11PixelShader* effectsPassShader = nullptr;
        ID3D11PixelShader* effectsMattePassShader = nullptr;
        // (and the layer laid over a Green screen's or Matte's own picture, as the Effects it keeps)
        ID3D11PixelShader* effectsOverPassShader = nullptr;
        ID3D11PixelShader* effectsMatteOverPassShader = nullptr;
        ID3D11BlendState* effectsOverBlend = nullptr;
        ID3D11Texture2D* effectsTexture = nullptr;
        ID3D11RenderTargetView* effectsTarget = nullptr;
        ID3D11ShaderResourceView* effectsView = nullptr;
        UINT effectsWidth = 0, effectsHeight = 0;
        bool effectsLayerActive = false;  // this frame's effects go to the layer, not the frame
        // a capture's float EXR streams (Depth, Normals): the stream drawn again into a float target and read back
        ID3D11PixelShader* depthDataPassShader = nullptr;
        ID3D11PixelShader* normalDataPassShader = nullptr;
        ID3D11Texture2D* dataTexture = nullptr;
        ID3D11RenderTargetView* dataTarget = nullptr;
        ID3D11Texture2D* dataStaging = nullptr;
        UINT dataWidth = 0;
        UINT dataHeight = 0;
        bool dataFresh = false;  // the frame drawn now was put in dataStaging, and not read yet
        ID3D11PixelShader* wirePassShader = nullptr;
        ID3D11PixelShader* retroPassShader = nullptr;
        ID3D11PixelShader* planePassShader = nullptr;
        ID3D11Buffer* planeConstants = nullptr;
        ID3D11BlendState* planeBlend = nullptr;
        bool planeTried = false;
        bool retroShaderTried = false;
        bool passShadersTried = false;
        std::uint64_t passRetryAt = 0;
        ID3D11PixelShader* lensPrepareShader = nullptr;
        ID3D11PixelShader* lensGatherShader = nullptr;
        ID3D11PixelShader* lensTileMaxShader = nullptr;
        ID3D11PixelShader* lensTileDilateShader = nullptr;
        // the cinematic bokeh's: the prepare that takes the far lights out of the gather, the discs' vertex and pixel
        // shaders and their added blend, and two half size pictures: the lights it took out (their colour and blur) and
        // the discs drawn from them
        ID3D11PixelShader* lensPrepareCinematicShader = nullptr;
        ID3D11VertexShader* bokehVertexShader = nullptr;
        ID3D11PixelShader* bokehPixelShader = nullptr;
        ID3D11BlendState* bokehBlend = nullptr;
        ID3D11Texture2D* bokehTextures[2]{};
        ID3D11RenderTargetView* bokehTargets[2]{};
        ID3D11ShaderResourceView* bokehViews[2]{};
        UINT bokehWidth = 0, bokehHeight = 0;
        bool bokehShadersTried = false;
        std::uint64_t bokehRetryAt = 0;
        // Auto focus's step shader (made when it's first used; Follow Pin's focusStepShader is its fallback)
        ID3D11PixelShader* autoFocusStepShader = nullptr;
        bool autoFocusTried = false;
        std::uint64_t autoFocusRetryAt = 0;
        // what it found (its second target: 1 x 1, the subject's distance, where on the picture, the focus now), copied
        // to a staging texture and read back a few frames late as the probe is (ReadAutoInfo)
        ID3D11Texture2D* autoInfoTexture = nullptr;
        ID3D11RenderTargetView* autoInfoTarget = nullptr;
        ID3D11Texture2D* autoInfoStaging = nullptr;
        bool autoInfoPending = false;
        std::optional<AutoFocusInfo> autoInfo;  // (with probeMutex, and when it was read)
        std::uint64_t autoInfoAt = 0;
        std::uint64_t autoInfoLoggedAt = 0;
        // the players and actors the auto focus looks for (asked again twice a second: the list of actors is a copy of
        // them all), and how many of them it found on the picture last (for the log, when that changes)
        std::vector<Types::BoneCameraTarget> peopleTargets;
        std::uint64_t peopleTargetsAt = 0;
        int peopleFound = -1;
        std::uint64_t peopleLoggedAt = 0;
        ID3D11Texture2D* lensHalfTextures[2]{};
        ID3D11RenderTargetView* lensHalfTargets[2]{};
        ID3D11ShaderResourceView* lensHalfViews[2]{};
        UINT lensHalfWidth = 0, lensHalfHeight = 0;
        // the most blur of each 8 x 8 tile of the half size pixels, and of what reaches each
        ID3D11Texture2D* lensTileTextures[2]{};
        ID3D11RenderTargetView* lensTileTargets[2]{};
        ID3D11ShaderResourceView* lensTileViews[2]{};
        UINT lensTileWidth = 0, lensTileHeight = 0;
        // Follow Pin's smoothed focus: two 1 x 1 textures, each frame's step drawn from one into the other
        ID3D11PixelShader* focusStepShader = nullptr;
        ID3D11Texture2D* focusTextures[2]{};
        ID3D11RenderTargetView* focusTargets[2]{};
        ID3D11ShaderResourceView* focusViews[2]{};
        int focusCurrent = 0;
        bool focusValid = false;
        std::uint32_t focusLastTick = 0;
        std::uint64_t focusLastTime = 0;
        // the depth at the pin (GetPointDepth), the centre and a grid, drawn by the probe shader into an 18 x 1 target and
        // read back a few frames late; which depth the lens reads (BlurConstants::depthMode), decided from it
        constexpr UINT DEPTH_SAMPLES = 18;
        ID3D11PixelShader* probeShader = nullptr;
        ID3D11Texture2D* probeTexture = nullptr;
        ID3D11RenderTargetView* probeTarget = nullptr;
        ID3D11Texture2D* probeStaging = nullptr;
        bool probePending = false;
        int depthMode = -1;  // none decided
        bool hardwareDirectionKnown = false;
        std::uint64_t depthLoggedAt = 0;
        std::atomic<float> centerDepth = 0.0f;
        std::atomic<std::uint64_t> centerDepthAt = 0;
        // the spot the probe drawn last read (pending), and the one of the depth read back (probedAt)
        glm::vec2 probingAt{-1.0f};
        std::mutex probeMutex;
        glm::vec2 probedAt{-1.0f};
        // a spot asked for (RequestDepthAt), none while nothing is
        std::optional<glm::vec2> depthRequest;
        std::uint64_t lastProbeSent = 0;  // when a probe was drawn last (the lens's, a pick's or a look at the depth)
        // the lens's focus following something: where it is on the picture, and its last depth (kept while it's gone)
        std::optional<glm::vec2> trackedFocus;
        float trackedFocusDepth = 0.0f;
        // (and the second sharp point's, the same)
        std::optional<glm::vec2> trackedFocus2;
        float trackedFocus2Depth = 0.0f;
        ID3D11SamplerState* pointSampler = nullptr;

        // The shine (SetShine): the sun's highlights added to what the depth buffer has in front, as every surface
        // were a little glossy. Its shader and what it reads with
        std::atomic<float> shineStrength = 0.0f;
        std::atomic<float> shineGloss = 0.5f;
        bool shineTried = false;
        ID3D11VertexShader* shineVertexShader = nullptr;
        ID3D11PixelShader* shinePixelShader = nullptr;
        ID3D11Buffer* shineConstants = nullptr;

        // The ambient occlusion (SetOcclusion): the dark where surfaces meet, from the depth buffer. Its shaders, the
        // map its first pass draws (made again for a new size) and what it reads with
        std::atomic<float> occlusionStrength = 0.0f;
        std::atomic<float> occlusionRadius = 40.0f;
        bool occlusionTried = false;
        ID3D11VertexShader* occlusionVertexShader = nullptr;
        ID3D11PixelShader* occlusionPixelShader = nullptr;
        ID3D11PixelShader* occlusionApplyShader = nullptr;
        ID3D11Buffer* occlusionConstants = nullptr;
        ID3D11Texture2D* occlusionMap = nullptr;
        ID3D11RenderTargetView* occlusionTarget = nullptr;
        ID3D11ShaderResourceView* occlusionView = nullptr;
        UINT occlusionWidth = 0, occlusionHeight = 0;

        // A shader's compile on a thread of its own (StartShaderJob). The compiler takes seconds over the bigger shaders
        // (the weather's took ten, the rain on the lens's six), and asked on the draw thread the game stands still for as
        // long. The draw thread starts one, goes on drawing without the effect while it runs, and makes the shaders from
        // the code it gives when it is done. The code is kept when the shaders are released, so they are made again
        // without a compile.
        struct ShaderJob
        {
            std::atomic<bool> finished{false};
            // (written by the thread before it says it is finished, and read after)
            bool ok = false;
            bool plainer = false;  // what compiled was not the first source given
            std::uint64_t took = 0;
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* pixelCode = nullptr;

            ShaderJob() = default;
            ShaderJob(const ShaderJob&) = delete;
            ShaderJob& operator=(const ShaderJob&) = delete;
            ~ShaderJob()
            {
                if (vertexCode)
                    vertexCode->Release();
                if (pixelCode)
                    pixelCode->Release();
            }
        };

        // The weather (SetWeather): rain, snow and the like falling through the scene, and the mist of the air it is in
        std::mutex weatherMutex;
        Weather weatherSettings;
        // the people it leaves out of what it lays over the ground (SetWeatherPeople)
        std::mutex weatherPeopleMutex;
        std::vector<glm::vec3> weatherPeople;
        bool weatherViewmodel = false;  // (with them: the view is a first-person one)
        std::uint64_t weatherPeopleAt = 0;
        bool weatherTried = false;
        ID3D11VertexShader* weatherVertexShader = nullptr;
        ID3D11PixelShader* weatherPixelShader = nullptr;
        ID3D11Buffer* weatherConstants = nullptr;
        std::shared_ptr<ShaderJob> weatherJob;
        // The rain on the lens (the Weather's lensRain), a pass of its own drawn whether the rest of the weather is on or not
        bool lensRainTried = false;
        ID3D11VertexShader* lensRainVertexShader = nullptr;
        ID3D11PixelShader* lensRainPixelShader = nullptr;
        ID3D11Buffer* lensRainConstants = nullptr;
        std::shared_ptr<ShaderJob> lensRainJob;

        // The particle emitters (SetParticleSystems): sparks, embers, smoke and the like put out from the scene's emitters,
        // each particle worked out in the vertex shader from the film's time alone
        std::mutex particlesMutex;
        std::vector<ParticleSystem> particleList;
        std::uint64_t particlesAt = 0;
        bool particlesTried = false;
        ID3D11VertexShader* particleVertexShader = nullptr;
        ID3D11PixelShader* particlePixelShader = nullptr;
        ID3D11Buffer* particleConstants = nullptr;
        ID3D11BlendState* particleBlendAdd = nullptr;
        ID3D11BlendState* particleBlendOver = nullptr;
        ID3D11BlendState* particleLayerAdd = nullptr;   // the same into the effects' layer, with the alpha kept
        ID3D11BlendState* particleLayerOver = nullptr;
        // the sprites drawn by hand, as textures: by emitter, made again when the drawing changes
        struct DrawnSprite
        {
            std::uint64_t hash = 0;
            ID3D11ShaderResourceView* view = nullptr;
        };
        std::unordered_map<std::uint32_t, DrawnSprite> drawnSprites;

        // The volumetric light (SetVolumetrics): the sun's shafts through the air, from the depth buffer
        std::atomic<float> volumetricsStrength = 0.0f;  // the sun's shafts
        std::atomic<float> volumetricsLights = 0.0f;    // the scene's lights'
        std::atomic<float> volumetricsGlow = 0.0f;      // bright things'
        std::atomic<float> volumetricsReach = 0.8f;
        std::atomic<float> volumetricsHaze = 1.0f;
        // the fog (SetFog): how thick, how high it reaches, and its level against where the camera first was
        std::atomic<float> fogDensity = 0.0f;
        std::atomic<float> fogHeight = 500.0f;
        std::atomic<float> fogLevel = 0.0f;
        std::optional<float> fogBaseZ;  // (render thread: the height the fog is thickest at, kept once found)
        std::mutex volumeLightsMutex;
        std::vector<VolumeLight> volumeLights;
        bool volumetricsTried = false;
        ID3D11VertexShader* volumetricsVertexShader = nullptr;
        ID3D11PixelShader* volumetricsPixelShader = nullptr;
        ID3D11PixelShader* volumetricsBrightShader = nullptr;
        // The glow's blur: the bright things at half size (the mips of glowDown, each half the one before, made by a
        // wide filter) and, from the smallest back up, each level's blur added to the one wider's (glowUp), so glowUp's
        // first level is all the widths' sum, smooth. A texture with a view to draw into and one to read for each mip
        static constexpr UINT GLOW_LEVELS = 8;
        struct GlowChain
        {
            ID3D11Texture2D* texture = nullptr;
            ID3D11RenderTargetView* targets[GLOW_LEVELS]{};
            ID3D11ShaderResourceView* views[GLOW_LEVELS]{};
            UINT widths[GLOW_LEVELS]{};
            UINT heights[GLOW_LEVELS]{};
            UINT levels = 0;
        };
        GlowChain ambientChain;  // (the picture, blurred wide: the fog's light)
        ID3D11PixelShader* volumetricsAmbientShader = nullptr;
        GlowChain glowDown, glowUp, skyChain;  // (the sky chain: 128 square, down to one pixel)
        ID3D11PixelShader* volumetricsSkyShader = nullptr;
        ID3D11PixelShader* volumetricsSunStateShader = nullptr;
        // the sun's direction kept from frame to frame: two one pixel pictures, each drawn from the other's
        ID3D11Texture2D* sunStateTexture[2]{};
        ID3D11RenderTargetView* sunStateTarget[2]{};
        ID3D11ShaderResourceView* sunStateView[2]{};
        int sunStateCurrent = 0;
        UINT glowWidth = 0, glowHeight = 0;
        ID3D11PixelShader* volumetricsDownShader = nullptr;
        ID3D11PixelShader* volumetricsUpShader = nullptr;
        ID3D11Buffer* glowPassConstants = nullptr;
        ID3D11Buffer* volumetricsConstants = nullptr;

        // The sky (Components::SkyReplace): its shader, and the image loaded (again when its path changes)
        bool skyTried = false;
        ID3D11VertexShader* skyVertexShader = nullptr;
        ID3D11PixelShader* skyPixelShader = nullptr;
        ID3D11Buffer* skyConstants = nullptr;
        ID3D11SamplerState* skyPanoramaSampler = nullptr;  // wrapped across, clamped up and down
        ID3D11SamplerState* skyPhotoSampler = nullptr;     // mirrored across, clamped up and down
        ID3D11Texture2D* skyImage = nullptr;
        ID3D11ShaderResourceView* skyImageView = nullptr;
        std::string skyImagePath;  // the one loaded (or tried)
        UINT skyImageWidth = 0, skyImageHeight = 0;
        bool skyImageHdr = false;  // linear light (an HDRI): exposed and tone mapped

        // The lens (Components::Lens): its shader, drawn last over the frame
        bool lensTried = false;
        ID3D11PixelShader* lensBendShader = nullptr;
        ID3D11Buffer* lensBendConstants = nullptr;

        // The lens dirt (Components::LensDirt): its shader, the frame copied with its mips (blurred, for the light on
        // it) and the image loaded (again when its path changes)
        bool dirtTried = false;
        ID3D11PixelShader* dirtPixelShader = nullptr;
        ID3D11Buffer* dirtConstants = nullptr;
        ID3D11Texture2D* dirtGlow = nullptr;
        ID3D11ShaderResourceView* dirtGlowView = nullptr;
        D3D11_TEXTURE2D_DESC dirtGlowDesc{};
        bool dirtGlowFailed = false;  // the frame's format can't have its mips made: lit by the flare alone
        ID3D11ShaderResourceView* dirtImageView = nullptr;
        std::string dirtImagePath;
        UINT dirtImageWidth = 0, dirtImageHeight = 0;

        // The lens blur's aperture image (Components::ApertureImage): its picture as read (at most 256 across, kept to
        // make the shape again when its turn or Invert changes), the shape made of it as a 128 x 128 picture with its
        // mips (what the shader's apertureImage reads, t9) and the table of its places the gather takes its taps from
        ID3D11ShaderResourceView* apertureView = nullptr;
        std::string aperturePath;
        std::vector<std::uint8_t> apertureSource;
        int apertureSourceWidth = 0, apertureSourceHeight = 0;
        float apertureRotation = 0.0f;
        bool apertureInvert = false;
        bool apertureTried = false;  // the shape was made as of the two just above...
        bool apertureMade = false;   // ...and it is on the card
        std::array<Components::ApertureSamples::Tap, Components::ApertureSamples::TAPS> apertureTaps{};
        // the lens's tilt shift, split diopter and aperture image didn't compile: left out from then on, the lens
        // blur as it was before them
        std::atomic<bool> lensExtrasFailed = false;

        // The lens flare (Components::LensFlare): drawn added to the frame
        bool flareTried = false;
        ID3D11VertexShader* flareVertexShader = nullptr;
        ID3D11PixelShader* flarePixelShader = nullptr;
        ID3D11Buffer* flareConstants = nullptr;
        ID3D11Buffer* flareObjects = nullptr;  // an Optical Flares preset's objects
        ID3D11BlendState* flareBlend = nullptr;  // added
        // Auto's search for bright lights: the frame in a grid of cells, then the brightest apart
        ID3D11PixelShader* flareDetectShader = nullptr;
        ID3D11PixelShader* flarePickShader = nullptr;
        ID3D11Texture2D* flareGridTexture = nullptr;
        ID3D11RenderTargetView* flareGridTarget = nullptr;
        ID3D11ShaderResourceView* flareGridView = nullptr;
        ID3D11Texture2D* flareLightsTexture = nullptr;
        ID3D11RenderTargetView* flareLightsTarget = nullptr;
        ID3D11ShaderResourceView* flareLightsView = nullptr;
        // the lights followed, two in turn: the last frame's read while this frame's is drawn
        ID3D11PixelShader* flareTrackShader = nullptr;
        ID3D11Texture2D* flareTrackedTextures[2]{};
        ID3D11RenderTargetView* flareTrackedTargets[2]{};
        ID3D11ShaderResourceView* flareTrackedViews[2]{};
        int flareTrackedCurrent = 0;
        bool flareTrackedValid = false;
        std::uint32_t flareTrackedTick = 0;
        std::uint64_t flareTrackedTime = 0;
        // The hide-behind's own check, for the log: the flare shader's visibility() of its light and the depth buffer's
        // value there, drawn into one pixel and read back a few frames later (never waited for)
        ID3D11PixelShader* flareProbeShader = nullptr;
        ID3D11Texture2D* flareProbeTexture = nullptr;
        ID3D11RenderTargetView* flareProbeTarget = nullptr;
        ID3D11Texture2D* flareProbeStaging = nullptr;
        bool flareProbePending = false;
        std::uint64_t flareProbeAt = 0;  // when the log last had a line
        std::string flareProbeLine;      // what the check was drawn with
        float flareProbeNear = 0.0f;
        bool flareProbeReversed = true;

        // The game's own sun flare's check (Components::LensFlare::SetGameSunPosition): a square of taps of the depth
        // buffer round the sun, how many of them are the sky, drawn into one pixel and read back a few frames later
        // (never waited for): what the game's flare, glare and blinding are scaled by (T6's Camera.cpp)
        ID3D11PixelShader* gameSunShader = nullptr;
        ID3D11Buffer* gameSunConstants = nullptr;
        ID3D11Texture2D* gameSunTexture = nullptr;
        ID3D11RenderTargetView* gameSunTarget = nullptr;
        ID3D11Texture2D* gameSunStaging = nullptr;
        bool gameSunPending = false;
        bool gameSunTried = false;

        // The shutter (CaptureManager::ShutterSettings): the frames of a recorded frame averaged in linear light into
        // the accumulation (each blended in by 1 / its number), and for a shutter longer than a frame the recorded
        // frames' averages kept in a ring, the last ones blended for the frame recorded; in the editor an estimate
        bool shutterTried = false;
        ID3D11VertexShader* shutterVertexShader = nullptr;
        ID3D11PixelShader* shutterInShader = nullptr;
        ID3D11PixelShader* shutterCopyShader = nullptr;
        ID3D11PixelShader* shutterOutShader = nullptr;
        ID3D11Buffer* shutterConstants = nullptr;
        ID3D11BlendState* shutterBlend = nullptr;  // by the blend factor
        struct ShutterTarget
        {
            ID3D11Texture2D* texture = nullptr;
            ID3D11RenderTargetView* target = nullptr;
            ID3D11ShaderResourceView* view = nullptr;
        };
        ShutterTarget shutterAccumulation;
        std::array<ShutterTarget, Components::MAX_SHUTTER_FRAMES> shutterRing;
        UINT shutterWidth = 0, shutterHeight = 0;
        std::int32_t shutterRingNext = 0, shutterRingCount = 0;
        std::uint32_t shutterPreviewTick = 0;
        bool shutterPreviewValid = false;
        ID3D11Buffer* blurConstants = nullptr;
        ID3D11SamplerState* blurSampler = nullptr;
        ID3D11RasterizerState* blurRasterizer = nullptr;
        ID3D11DepthStencilState* blurDepthState = nullptr;
        bool blurShadersTried = false;
        // (a shader left for want of memory: when to try it again, 0 for not at all)
        std::uint64_t blurRetryAt = 0;
        ID3D11Texture2D* blurFrame = nullptr;
        ID3D11ShaderResourceView* blurFrameView = nullptr;
        D3D11_TEXTURE2D_DESC blurFrameDesc{};
        // a multisampled depth buffer (the game with anti-aliasing on) resolved to a plain one, which what reads the depth
        // takes as it takes any (UsableDepth): its nearest sample of each pixel
        ID3D11PixelShader* depthResolveShader = nullptr;
        bool depthResolveTried = false;
        ID3D11Texture2D* depthResolved = nullptr;
        ID3D11RenderTargetView* depthResolvedTarget = nullptr;
        ID3D11ShaderResourceView* depthResolvedView = nullptr;
        UINT depthResolvedWidth = 0, depthResolvedHeight = 0;

        std::atomic<bool> unloadRequested = false;
        std::atomic<bool> releasedForUnload = false;
        // ReShade, when it's in the game (its DLL exports ReShadeRegisterAddon); looked for at the first frame
        bool reshadeChecked = false;
        std::atomic<bool> reshadePresent = false;

        template <typename T>
        void SafeRelease(T*& object)
        {
            if (object)
            {
                object->Release();
                object = nullptr;
            }
        }

        // ---- What goes wrong in a 32 bit program with little of its address space left ----
        // (two crashes of 2026-12-04 were this: an image read that never finished, and the shader compiler faulting in
        // its own message code with another add-on's crash dump failing for lack of memory in the same moment. Nothing
        // caught either, so the game ended, and then hung in its own teardown for good.)

        // A fault in code that isn't ours (the shader compiler, the image reader): what and where
        struct Fault
        {
            bool happened = false;
            DWORD code = 0;
            std::uintptr_t address = 0;
        };

        LONG NoteFault(EXCEPTION_POINTERS* info, Fault* fault)
        {
            fault->happened = true;
            fault->code = info->ExceptionRecord->ExceptionCode;
            fault->address = reinterpret_cast<std::uintptr_t>(info->ExceptionRecord->ExceptionAddress);
            return EXCEPTION_EXECUTE_HANDLER;
        }

        std::string DescribeFault(const Fault& fault)
        {
            return std::format("exception {:#x} at {}", fault.code, Faults::DescribeAddress(fault.address));
        }

        // The shader compiles that run on a thread of their own (StartShaderJob): how many are running, one at a time
        // among them (the compiler's room in a game's memory is not much), and what they have to tell the person, which
        // the draw thread shows (the toasts are drawn there and are not for other threads)
        std::atomic<int> shaderJobsRunning = 0;
        std::mutex shaderJobMutex;
        thread_local bool onShaderJobThread = false;
        std::mutex deferredToastsMutex;
        std::vector<std::string> deferredToasts;

        // A message at the bottom of the view for what the game's memory can't do, at most every 10 s
        void ToastMemory(const std::string& text)
        {
            if (onShaderJobThread)
            {
                std::lock_guard lock(deferredToastsMutex);
                if (deferredToasts.size() < 8)
                    deferredToasts.push_back(text);
                return;
            }
            static std::uint64_t lastToast = 0;
            const auto now = GetTickCount64();
            if (lastToast && now - lastToast < 10000)
                return;
            lastToast = now;
            UI::Toasts::Show(text);
        }

        // What the compile threads had to tell (on the draw thread, which shows it)
        void ShowDeferredToasts()
        {
            std::vector<std::string> taken;
            {
                std::lock_guard lock(deferredToastsMutex);
                taken.swap(deferredToasts);
            }
            for (const auto& text : taken)
                ToastMemory(text);
        }

        // A failure of the frame's drawing may come every frame: it is logged once in a while, with how many were left out
        void LogDrawFailure(const std::string& what, const std::string& why)
        {
            struct Seen
            {
                std::uint64_t at = 0;
                std::uint32_t skipped = 0;
            };
            static std::map<std::string, Seen> seen;
            auto& entry = seen[what];
            const auto now = GetTickCount64();
            if (entry.at && now - entry.at < 5000)
            {
                ++entry.skipped;
                return;
            }
            entry.at = now;
            if (entry.skipped)
                LOG_ERROR("{} failed: {} ({} more failures since this was last logged)", what, why,
                          std::exchange(entry.skipped, 0u));
            else
                LOG_ERROR("{} failed: {}", what, why);
        }

        // The shader compiler (D3DCOMPILER_43, the SDK's old one) was seen to fault in its own message code, writing
        // through a null pointer, with the game at the end of its address space. So it isn't run with next to no room,
        // and a fault in it is a compile that failed (the effect isn't drawn), not the end of the game. Twice, and it
        // isn't run again: what it faulted in may be left in a state it can't be trusted from.
        // (The room it is left alone for is small: a game with ReShade's every effect loaded lives on a few hundred MB
        // of address space, and the effects have to be compiled there. The first of these limits was a good deal
        // higher, and left the multi-pass capture's shaders, ten of them, uncompiled.)
        // (these are read and counted on the draw thread and on the threads that compile for it: StartShaderJob)
        std::atomic<int> compilerFaults = 0;
        constexpr std::uint64_t COMPILE_MIN_FREE = 64ull << 20;
        constexpr std::uint64_t COMPILE_MIN_BLOCK = 24ull << 20;
        // How many compiles were left alone for want of memory: what asked for one can tell by it that it may ask again
        std::atomic<std::uint32_t> compileRefusals = 0;
        // When a shader left for want of memory is tried again
        constexpr std::uint64_t COMPILE_RETRY_MS = 8000;

        // (a function with __try has no C++ objects to unwind)
        HRESULT CompileCatching(LPCVOID source, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO* defines,
                                ID3DInclude* include, LPCSTR entry, LPCSTR target, UINT flags1, UINT flags2,
                                ID3DBlob** code, ID3DBlob** errors, Fault* fault)
        {
            __try
            {
                return D3DCompile(source, size, name, defines, include, entry, target, flags1, flags2, code, errors);
            }
            __except (NoteFault(GetExceptionInformation(), fault))
            {
                *code = nullptr;
                *errors = nullptr;
                return E_FAIL;
            }
        }

        // D3DCompile, with its arguments, that doesn't crash the game
        HRESULT GuardedCompile(LPCVOID source, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO* defines,
                               ID3DInclude* include, LPCSTR entry, LPCSTR target, UINT flags1, UINT flags2,
                               ID3DBlob** code, ID3DBlob** errors)
        {
            if (!code || !errors)
                return E_INVALIDARG;
            *code = nullptr;
            *errors = nullptr;
            const char* const shader = name ? name : "a shader";
            // (what it faulted in was said then)
            if (compilerFaults >= 2)
                return E_FAIL;
            const auto before = Faults::ReadMemory();
            if (before.freeAddressSpace < COMPILE_MIN_FREE || before.largestFreeBlock < COMPILE_MIN_BLOCK)
            {
                ++compileRefusals;
                // (those that ask again are told once in a while: a row of them is one message. The compile threads
                // ask too, so this is kept to one thread at a time)
                static std::mutex refusalMutex;
                static std::uint64_t lastRefusalLogged = 0;
                static std::uint32_t refusalsQuiet = 0;
                {
                    std::lock_guard lock(refusalMutex);
                    const auto now = GetTickCount64();
                    if (!lastRefusalLogged || now - lastRefusalLogged >= 5000)
                    {
                        LOG_ERROR("Not compiling the {}'s {}: the game is nearly out of memory ({}){}", shader, entry,
                                  Faults::DescribeMemory(before),
                                  refusalsQuiet ? std::format(" ({} more left alone since)", refusalsQuiet)
                                                : std::string());
                        lastRefusalLogged = now;
                        refusalsQuiet = 0;
                    }
                    else
                        ++refusalsQuiet;
                }
                ToastMemory(std::format("T6Iris can't prepare the {} effect: the game is nearly out of memory", shader));
                return E_OUTOFMEMORY;
            }
            const auto started = GetTickCount64();
            Fault fault;
            const auto result = CompileCatching(source, size, name, defines, include, entry, target, flags1, flags2,
                                                code, errors, &fault);
            const auto took = GetTickCount64() - started;
            if (fault.happened)
            {
                ++compilerFaults;
                LOG_ERROR("The shader compiler faulted compiling the {}'s {} after {} ms ({}). Memory before it: {}. "
                          "Now: {}",
                          shader, entry, took, DescribeFault(fault), Faults::DescribeMemory(before),
                          Faults::DescribeMemory());
                ToastMemory(std::format("The shader compiler failed on the {} effect: it isn't drawn. Save your work "
                                        "and restart the game",
                                        shader));
                return E_FAIL;
            }
            // (a slow one is what freezes the game for those seconds: said with the room it had)
            if (took >= 1000 || FAILED(result))
                LOG_INFO("Compiled the {}'s {} in {} ms ({}){}", shader, entry, took, Faults::DescribeMemory(before),
                         FAILED(result) ? ": it failed" : "");
            else
                LOG_DEBUG("Compiled the {}'s {} in {} ms", shader, entry, took);
            return result;
        }

        // ---- Images ----
        constexpr std::uintmax_t MAX_IMAGE_FILE_BYTES = 256ull << 20;
        constexpr UINT MAX_IMAGE_SIDE = 16384;  // the graphics card's own limit
        constexpr UINT DIRT_IMAGE_MAX_SIDE = 4096;

        // How many bytes a pixel of this format takes once D3DX11 has made it a texture (4 where it isn't told)
        std::uint64_t ImageBytesPerPixel(DXGI_FORMAT format)
        {
            const auto value = static_cast<int>(format);
            if (value >= 1 && value <= 4)
                return 16;
            if (value >= 5 && value <= 8)
                return 12;
            if ((value >= 9 && value <= 14) || (value >= 15 && value <= 18))
                return 8;
            if (value >= 48 && value <= 59)  // R8G8, R16
                return 2;
            if (value >= 60 && value <= 65)  // R8, A8
                return 1;
            if (value >= 70 && value <= 84)  // the block compressed ones
                return 1;
            if (value >= 94 && value <= 99)
                return 1;
            return 4;
        }

        // (a function with __try has no C++ objects to unwind)
        HRESULT ImageInfoCatching(const void* data, SIZE_T size, D3DX11_IMAGE_INFO* info, Fault* fault)
        {
            __try
            {
                HRESULT result = S_OK;
                const auto read = D3DX11GetImageInfoFromMemory(data, size, nullptr, info, &result);
                return FAILED(read) ? read : result;
            }
            __except (NoteFault(GetExceptionInformation(), fault))
            {
                return E_FAIL;
            }
        }

        HRESULT ViewCatching(const void* data, SIZE_T size, ID3D11ShaderResourceView** view, Fault* fault)
        {
            __try
            {
                return D3DX11CreateShaderResourceViewFromMemory(device, data, size, nullptr, nullptr, view, nullptr);
            }
            __except (NoteFault(GetExceptionInformation(), fault))
            {
                *view = nullptr;
                return E_FAIL;
            }
        }

        // ---- A picture too big, or the game too short of room for it, read at less ----
        // (a photograph of 24 megapixels is a hundred MB decoded, and several times that at once while it is made a
        // texture: a game on a few hundred MB of address space hasn't it, and a lens dirt overlay or a sky has no use
        // for all of it)

        template <typename T>
        struct ComRef
        {
            T* pointer = nullptr;
            ComRef() = default;
            ComRef(const ComRef&) = delete;
            ComRef& operator=(const ComRef&) = delete;
            ~ComRef()
            {
                if (pointer)
                    pointer->Release();
            }
            T** Put()
            {
                return &pointer;
            }
            T* Get() const
            {
                return pointer;
            }
            T* operator->() const
            {
                return pointer;
            }
        };

        // The first frame of an image file as 8 bit RGBA, width x height pixels (4 bytes each, no padding), in `pixels`.
        // WIC scales it as it decodes it, a few rows at a time, so the picture is never held at its own size. A format
        // the scaler won't take (CMYK, say) is converted before it is scaled instead of after.
        HRESULT DecodeReduced(const void* data, std::size_t size, UINT width, UINT height, std::uint8_t* pixels,
                              bool convertFirst)
        {
            // (a thread that COM was started on another way is used as it is, and not ended here)
            const bool startedHere = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
            HRESULT result = E_FAIL;
            {
                ComRef<IWICImagingFactory> factory;
                ComRef<IWICStream> stream;
                ComRef<IWICBitmapDecoder> decoder;
                ComRef<IWICBitmapFrameDecode> frame;
                ComRef<IWICBitmapScaler> scaler;
                ComRef<IWICFormatConverter> converter;
                result = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_PPV_ARGS(factory.Put()));
                if (SUCCEEDED(result))
                    result = factory->CreateStream(stream.Put());
                if (SUCCEEDED(result))
                    result = stream->InitializeFromMemory(const_cast<BYTE*>(static_cast<const BYTE*>(data)),
                                                          static_cast<DWORD>(size));
                if (SUCCEEDED(result))
                    result = factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                                              decoder.Put());
                if (SUCCEEDED(result))
                    result = decoder->GetFrame(0, frame.Put());
                if (SUCCEEDED(result))
                    result = factory->CreateBitmapScaler(scaler.Put());
                if (SUCCEEDED(result))
                    result = factory->CreateFormatConverter(converter.Put());
                const UINT stride = width * 4;
                const UINT bytes = stride * height;
                if (SUCCEEDED(result) && convertFirst)
                {
                    result = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone,
                                                   nullptr, 0.0, WICBitmapPaletteTypeCustom);
                    if (SUCCEEDED(result))
                        result = scaler->Initialize(converter.Get(), width, height, WICBitmapInterpolationModeFant);
                    if (SUCCEEDED(result))
                        result = scaler->CopyPixels(nullptr, stride, bytes, pixels);
                }
                else if (SUCCEEDED(result))
                {
                    result = scaler->Initialize(frame.Get(), width, height, WICBitmapInterpolationModeFant);
                    if (SUCCEEDED(result))
                        result = converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppRGBA,
                                                       WICBitmapDitherTypeNone, nullptr, 0.0,
                                                       WICBitmapPaletteTypeCustom);
                    if (SUCCEEDED(result))
                        result = converter->CopyPixels(nullptr, stride, bytes, pixels);
                }
            }
            if (startedHere)
                CoUninitialize();
            return result;
        }

        // (a function with __try has no C++ objects to unwind)
        HRESULT DecodeCatching(const void* data, SIZE_T size, UINT width, UINT height, std::uint8_t* pixels,
                               Fault* fault)
        {
            __try
            {
                HRESULT result = DecodeReduced(data, size, width, height, pixels, false);
                if (FAILED(result))
                    result = DecodeReduced(data, size, width, height, pixels, true);
                return result;
            }
            __except (NoteFault(GetExceptionInformation(), fault))
            {
                return E_FAIL;
            }
        }

        // The mip levels after the first of 8 bit RGBA pixels, each the average of the 2x2 of the one before it. `chain`
        // has the first level at its start and room for the rest after it, each level's rows one after the other.
        void FillMips(std::vector<std::uint8_t>& chain, UINT width, UINT height, UINT levels)
        {
            std::size_t sourceAt = 0;
            UINT sourceWidth = width, sourceHeight = height;
            for (UINT level = 1; level < levels; ++level)
            {
                const UINT destWidth = std::max(sourceWidth / 2, 1u), destHeight = std::max(sourceHeight / 2, 1u);
                const std::size_t destAt = sourceAt + static_cast<std::size_t>(sourceWidth) * sourceHeight * 4;
                const std::uint8_t* source = chain.data() + sourceAt;
                std::uint8_t* dest = chain.data() + destAt;
                for (UINT y = 0; y < destHeight; ++y)
                {
                    const UINT y0 = std::min(y * 2, sourceHeight - 1), y1 = std::min(y * 2 + 1, sourceHeight - 1);
                    for (UINT x = 0; x < destWidth; ++x)
                    {
                        const UINT x0 = std::min(x * 2, sourceWidth - 1), x1 = std::min(x * 2 + 1, sourceWidth - 1);
                        const std::uint8_t* a = source + (static_cast<std::size_t>(y0) * sourceWidth + x0) * 4;
                        const std::uint8_t* b = source + (static_cast<std::size_t>(y0) * sourceWidth + x1) * 4;
                        const std::uint8_t* c = source + (static_cast<std::size_t>(y1) * sourceWidth + x0) * 4;
                        const std::uint8_t* d = source + (static_cast<std::size_t>(y1) * sourceWidth + x1) * 4;
                        std::uint8_t* out = dest + (static_cast<std::size_t>(y) * destWidth + x) * 4;
                        for (int channel = 0; channel < 4; ++channel)
                            out[channel] = static_cast<std::uint8_t>(
                                (a[channel] + b[channel] + c[channel] + d[channel] + 2) >> 2);
                    }
                }
                sourceAt = destAt;
                sourceWidth = destWidth;
                sourceHeight = destHeight;
            }
        }

        enum class Reduced
        {
            Made,         // `view` is the texture
            Failed,       // not made, and `problem` says why
            Unavailable,  // WIC doesn't read it: the other reader's to say
        };

        // An image of width x height made a texture of at no more than `maxSide` on its longer side (none: its own) and
        // at less where the room is short: the pixels and their mips are in one piece, and the card is given them in
        // another copy, with 64 MB left over for what the game and ReShade ask for in the meantime.
        Reduced MakeReducedView(const void* data, std::size_t size, UINT width, UINT height, UINT maxSide,
                                ID3D11ShaderResourceView*& view, std::string& problem)
        {
            const auto memory = Faults::ReadMemory();
            const UINT longest = std::max(width, height);
            UINT side = std::min<UINT>(longest, maxSide ? maxSide : MAX_IMAGE_SIDE);
            UINT targetWidth = width, targetHeight = height;
            for (;;)
            {
                const double scale = std::min(1.0, static_cast<double>(side) / longest);
                targetWidth = std::max<UINT>(1, static_cast<UINT>(std::lround(width * scale)));
                targetHeight = std::max<UINT>(1, static_cast<UINT>(std::lround(height * scale)));
                const std::uint64_t bytes = static_cast<std::uint64_t>(targetWidth) * targetHeight * 4;
                if (memory.largestFreeBlock >= bytes + bytes / 2 + (4ull << 20) &&
                    memory.freeAddressSpace >= bytes * 3 + (64ull << 20))
                    break;
                if (side <= 192)
                {
                    problem = std::format("it is {}x{}, and the game has {} MB of memory left (the largest piece {} MB), "
                                          "too little even for a small copy of it: restart the game",
                                          width, height, memory.freeAddressSpace >> 20, memory.largestFreeBlock >> 20);
                    LOG_ERROR("An image of {}x{} isn't read, even much reduced: {}", width, height,
                              Faults::DescribeMemory(memory));
                    ToastMemory("T6Iris can't read that image, the game hasn't the memory for it: restart the game");
                    return Reduced::Failed;
                }
                side = side * 3 / 4;
            }

            UINT levels = 1;
            std::uint64_t total = static_cast<std::uint64_t>(targetWidth) * targetHeight * 4;
            for (UINT w = targetWidth, h = targetHeight; w > 1 || h > 1; ++levels)
            {
                w = std::max(w / 2, 1u);
                h = std::max(h / 2, 1u);
                total += static_cast<std::uint64_t>(w) * h * 4;
            }
            std::vector<std::uint8_t> chain;
            try
            {
                chain.resize(static_cast<std::size_t>(total));
            }
            catch (const std::bad_alloc&)
            {
                problem = "the game is out of memory for it: restart the game";
                LOG_ERROR("Out of memory for a {}x{} copy of an image; {}", targetWidth, targetHeight,
                          Faults::DescribeMemory());
                return Reduced::Failed;
            }
            Fault fault;
            const auto decoded = DecodeCatching(data, size, targetWidth, targetHeight, chain.data(), &fault);
            if (fault.happened)
            {
                problem = "the game's image reader failed on it";
                LOG_ERROR("WIC faulted reading an image of {}x{} ({} bytes): {}; {}", width, height, size,
                          DescribeFault(fault), Faults::DescribeMemory());
                return Reduced::Failed;
            }
            if (FAILED(decoded))
            {
                LOG_DEBUG("WIC doesn't read an image of {}x{} ({:#x})", width, height,
                          static_cast<std::uint32_t>(decoded));
                return Reduced::Unavailable;
            }
            FillMips(chain, targetWidth, targetHeight, levels);

            std::vector<D3D11_SUBRESOURCE_DATA> subresources(levels);
            std::size_t at = 0;
            UINT levelWidth = targetWidth, levelHeight = targetHeight;
            for (UINT level = 0; level < levels; ++level)
            {
                subresources[level].pSysMem = chain.data() + at;
                subresources[level].SysMemPitch = levelWidth * 4;
                at += static_cast<std::size_t>(levelWidth) * levelHeight * 4;
                levelWidth = std::max(levelWidth / 2, 1u);
                levelHeight = std::max(levelHeight / 2, 1u);
            }
            D3D11_TEXTURE2D_DESC description{};
            description.Width = targetWidth;
            description.Height = targetHeight;
            description.MipLevels = levels;
            description.ArraySize = 1;
            description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            description.SampleDesc.Count = 1;
            description.Usage = D3D11_USAGE_IMMUTABLE;
            description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ID3D11Texture2D* texture = nullptr;
            HRESULT made = device->CreateTexture2D(&description, subresources.data(), &texture);
            if (SUCCEEDED(made))
                made = device->CreateShaderResourceView(texture, nullptr, &view);
            SafeRelease(texture);
            if (FAILED(made) || !view)
            {
                problem = std::format("it couldn't be made a texture ({:#x})", static_cast<std::uint32_t>(made));
                SafeRelease(view);
                return Reduced::Failed;
            }
            if (targetWidth != width || targetHeight != height)
                LOG_INFO("An image of {}x{} was read at {}x{}; {}", width, height, targetWidth, targetHeight,
                         Faults::DescribeMemory());
            return Reduced::Made;
        }

        // An image (the bytes of a file) made a texture of by D3DX11, or null and why not (`problem`, for the editor,
        // to follow "Not drawn: "). Nothing is thrown. A picture is read whole, decoded, and made a texture with every
        // mip, several times its size at once and the first of them in one piece: one the game hasn't the room for
        // (the lens dirt's was a photograph that ended the game, with no line in the log after it), or bigger than
        // `maxSide` across (none: no limit), is read at a smaller size by MakeReducedView instead.
        ID3D11ShaderResourceView* MakeImageView(const void* data, std::size_t size, std::string& problem,
                                                UINT maxSide = 0)
        {
            problem.clear();
            if (!device || !data || size == 0)
            {
                problem = "there is nothing in it to read";
                return nullptr;
            }
            Fault fault;
            D3DX11_IMAGE_INFO info{};
            const auto infoResult = ImageInfoCatching(data, size, &info, &fault);
            if (fault.happened)
            {
                problem = "the game's image reader failed on it";
                LOG_ERROR("D3DX11 faulted on the header of an image of {} bytes ({}); {}", size, DescribeFault(fault),
                          Faults::DescribeMemory());
                return nullptr;
            }
            if (FAILED(infoResult))
            {
                problem = std::format("it isn't a picture the game can read ({:#x})",
                                      static_cast<std::uint32_t>(infoResult));
                return nullptr;
            }
            if (info.Width > MAX_IMAGE_SIDE || info.Height > MAX_IMAGE_SIDE)
            {
                problem = std::format("it is {}x{}, and the graphics card takes at most {} pixels across", info.Width,
                                      info.Height, MAX_IMAGE_SIDE);
                return nullptr;
            }
            auto bytesPerPixel = ImageBytesPerPixel(info.Format);
            // (a file that isn't a DDS is decoded to at least 8 bits a channel)
            if (info.ImageFileFormat != D3DX11_IFF_DDS)
                bytesPerPixel = std::max<std::uint64_t>(bytesPerPixel, 4);
            const std::uint64_t picture = static_cast<std::uint64_t>(info.Width) * info.Height *
                                          std::max<UINT>(info.Depth, 1) * std::max<UINT>(info.ArraySize, 1) *
                                          bytesPerPixel;
            const auto memory = Faults::ReadMemory();
            // (the picture in one piece, and room for it a few times over: its mips, and what the driver keeps)
            const bool isDds = info.ImageFileFormat == D3DX11_IFF_DDS;
            const bool tooBig = maxSide && !isDds && std::max(info.Width, info.Height) > maxSide;
            const bool fits = memory.largestFreeBlock >= picture + picture / 2 &&
                              memory.freeAddressSpace >= picture * 3 + (48ull << 20);
            if ((tooBig || !fits) && !isDds)
            {
                ID3D11ShaderResourceView* reduced = nullptr;
                switch (MakeReducedView(data, size, info.Width, info.Height, maxSide, reduced, problem))
                {
                    case Reduced::Made:
                        return reduced;
                    case Reduced::Failed:
                        return nullptr;
                    case Reduced::Unavailable:
                        break;
                }
            }
            if (!fits)
            {
                problem = std::format("it is {}x{}, which needs about {} MB of the game's memory, and {} MB is left "
                                      "(the largest piece {} MB): use a smaller image, or restart the game",
                                      info.Width, info.Height, (picture * 3) >> 20, memory.freeAddressSpace >> 20,
                                      memory.largestFreeBlock >> 20);
                LOG_ERROR("An image of {}x{} ({} bytes) isn't read: {}", info.Width, info.Height, size,
                          Faults::DescribeMemory(memory));
                ToastMemory("T6Iris can't read that image, the game hasn't the memory for it: use a smaller one");
                return nullptr;
            }
            ID3D11ShaderResourceView* view = nullptr;
            const auto result = ViewCatching(data, size, &view, &fault);
            if (fault.happened)
            {
                problem = "the game's image reader failed on it";
                LOG_ERROR("D3DX11 faulted making a texture of an image of {}x{} ({} bytes): {}; {}", info.Width,
                          info.Height, size, DescribeFault(fault), Faults::DescribeMemory());
                return nullptr;
            }
            if (FAILED(result) || !view)
            {
                problem = std::format("it couldn't be made a texture ({:#x})", static_cast<std::uint32_t>(result));
                SafeRelease(view);
                return nullptr;
            }
            LOG_DEBUG("An image of {}x{} (about {} MB of memory) was made a texture; {}", info.Width, info.Height,
                      (picture * 3) >> 20, Faults::DescribeMemory());
            return view;
        }

        // An image file made a texture of, or null and why not (see MakeImageView); the file's size is known before
        // anything is allocated for it
        ID3D11ShaderResourceView* ReadImageView(const std::string& path, std::string& problem, UINT maxSide = 0)
        {
            problem.clear();
            try
            {
                const auto file = PathUtils::FromUtf8(path);
                std::error_code error;
                const auto size = std::filesystem::file_size(file, error);
                if (error)
                {
                    problem = "the file couldn't be opened";
                    return nullptr;
                }
                if (size == 0)
                {
                    problem = "the file is empty";
                    return nullptr;
                }
                if (size > MAX_IMAGE_FILE_BYTES)
                {
                    problem = std::format("the file is {} MB, and the most it takes is {} MB", size >> 20,
                                          MAX_IMAGE_FILE_BYTES >> 20);
                    return nullptr;
                }
                std::ifstream stream(file, std::ios::binary);
                if (!stream)
                {
                    problem = "the file couldn't be opened";
                    return nullptr;
                }
                std::vector<char> bytes(static_cast<std::size_t>(size));
                stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                if (static_cast<std::size_t>(stream.gcount()) != bytes.size())
                {
                    problem = "the file couldn't be read all the way through";
                    return nullptr;
                }
                return MakeImageView(bytes.data(), bytes.size(), problem, maxSide);
            }
            catch (const std::bad_alloc&)
            {
                problem = "the game is out of memory for it: use a smaller image, or restart the game";
                LOG_ERROR("Out of memory reading the image {}; {}", path, Faults::DescribeMemory());
                ToastMemory("T6Iris can't read that image, the game hasn't the memory for it: use a smaller one");
                return nullptr;
            }
            catch (const std::exception& exception)
            {
                problem = std::format("it couldn't be read ({})", exception.what());
                return nullptr;
            }
            catch (...)
            {
                problem = "it couldn't be read";
                LOG_ERROR("The image {} couldn't be read: {}", path, Faults::DescribeLast());
                return nullptr;
            }
        }

        // An image file's first frame as 8 bit RGBA pixels at no more than `maxSide` across (WIC makes it smaller as it
        // decodes it, so a photograph of any size takes room for the small copy), or why not (`problem`, for the editor).
        // Nothing is thrown.
        bool ReadSmallImage(const std::string& path, UINT maxSide, std::vector<std::uint8_t>& pixels, int& width,
                            int& height, std::string& problem)
        {
            problem.clear();
            pixels.clear();
            width = height = 0;
            try
            {
                const auto file = PathUtils::FromUtf8(path);
                std::error_code error;
                const auto size = std::filesystem::file_size(file, error);
                if (error)
                {
                    problem = "the file couldn't be opened";
                    return false;
                }
                if (size == 0)
                {
                    problem = "the file is empty";
                    return false;
                }
                // (a shape for a bokeh is small: a file of many megabytes is no such picture)
                constexpr std::uintmax_t MAX_APERTURE_FILE_BYTES = 64ull << 20;
                if (size > MAX_APERTURE_FILE_BYTES)
                {
                    problem = std::format("the file is {} MB, and the most it takes is {} MB", size >> 20,
                                          MAX_APERTURE_FILE_BYTES >> 20);
                    return false;
                }
                std::ifstream stream(file, std::ios::binary);
                if (!stream)
                {
                    problem = "the file couldn't be opened";
                    return false;
                }
                std::vector<char> bytes(static_cast<std::size_t>(size));
                stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                if (static_cast<std::size_t>(stream.gcount()) != bytes.size())
                {
                    problem = "the file couldn't be read all the way through";
                    return false;
                }
                Fault fault;
                D3DX11_IMAGE_INFO info{};
                const auto infoResult = ImageInfoCatching(bytes.data(), bytes.size(), &info, &fault);
                if (fault.happened)
                {
                    problem = "the game's image reader failed on it";
                    LOG_ERROR("D3DX11 faulted on the header of the aperture image {} ({}); {}", path,
                              DescribeFault(fault), Faults::DescribeMemory());
                    return false;
                }
                if (FAILED(infoResult) || info.Width == 0 || info.Height == 0)
                {
                    problem = std::format("it isn't a picture the game can read ({:#x})",
                                          static_cast<std::uint32_t>(infoResult));
                    return false;
                }
                const double scale = std::min(1.0, static_cast<double>(maxSide) / std::max(info.Width, info.Height));
                const UINT targetWidth = std::max<UINT>(1, static_cast<UINT>(std::lround(info.Width * scale)));
                const UINT targetHeight = std::max<UINT>(1, static_cast<UINT>(std::lround(info.Height * scale)));
                pixels.assign(static_cast<std::size_t>(targetWidth) * targetHeight * 4, 0);
                const auto decoded = DecodeCatching(bytes.data(), bytes.size(), targetWidth, targetHeight, pixels.data(),
                                                    &fault);
                if (fault.happened)
                {
                    pixels.clear();
                    problem = "the game's image reader failed on it";
                    LOG_ERROR("WIC faulted reading the aperture image {} ({}); {}", path, DescribeFault(fault),
                              Faults::DescribeMemory());
                    return false;
                }
                if (FAILED(decoded))
                {
                    pixels.clear();
                    problem = std::format("it isn't a picture the game can read ({:#x})",
                                          static_cast<std::uint32_t>(decoded));
                    return false;
                }
                width = static_cast<int>(targetWidth);
                height = static_cast<int>(targetHeight);
                return true;
            }
            catch (const std::bad_alloc&)
            {
                pixels.clear();
                problem = "the game is out of memory for it: restart the game";
                LOG_ERROR("Out of memory reading the aperture image {}; {}", path, Faults::DescribeMemory());
                ToastMemory("T6Iris can't read that image, the game hasn't the memory for it: restart the game");
                return false;
            }
            catch (const std::exception& exception)
            {
                pixels.clear();
                problem = std::format("it couldn't be read ({})", exception.what());
                return false;
            }
            catch (...)
            {
                pixels.clear();
                problem = "it couldn't be read";
                LOG_ERROR("The aperture image {} couldn't be read: {}", path, Faults::DescribeLast());
                return false;
            }
        }

        // The format a view of a back buffer of this format reads it in: a typeless one has none of its own
        DXGI_FORMAT ViewFormat(DXGI_FORMAT format)
        {
            switch (format)
            {
                case DXGI_FORMAT_R8G8B8A8_TYPELESS:
                    return DXGI_FORMAT_R8G8B8A8_UNORM;
                case DXGI_FORMAT_B8G8R8A8_TYPELESS:
                    return DXGI_FORMAT_B8G8R8A8_UNORM;
                case DXGI_FORMAT_B8G8R8X8_TYPELESS:
                    return DXGI_FORMAT_B8G8R8X8_UNORM;
                case DXGI_FORMAT_R10G10B10A2_TYPELESS:
                    return DXGI_FORMAT_R10G10B10A2_UNORM;
                case DXGI_FORMAT_R16G16B16A16_TYPELESS:
                    return DXGI_FORMAT_R16G16B16A16_FLOAT;
                default:
                    return format;
            }
        }

        void ReleaseBackBufferView()
        {
            externalFrameDepth = externalWorldDepth = nullptr;
            SafeRelease(backBufferView);
        }

        bool CreateBackBufferView(IDXGISwapChain* swapChain)
        {
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return false;

            D3D11_TEXTURE2D_DESC desc{};
            backBuffer->GetDesc(&desc);

            D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};
            viewDesc.Format = ViewFormat(desc.Format);
            viewDesc.ViewDimension =
                desc.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
            const auto result = device->CreateRenderTargetView(backBuffer, &viewDesc, &backBufferView);
            backBuffer->Release();
            if (FAILED(result))
            {
                LOG_ERROR("Couldn't make a render target of the back buffer ({:#x})", static_cast<std::uint32_t>(result));
                return false;
            }
            return true;
        }

        void ReleaseCinematic()
        {
            SafeRelease(lensPrepareCinematicShader);
            SafeRelease(bokehVertexShader);
            SafeRelease(bokehPixelShader);
            SafeRelease(bokehBlend);
            for (int i = 0; i < 2; ++i)
            {
                SafeRelease(bokehViews[i]);
                SafeRelease(bokehTargets[i]);
                SafeRelease(bokehTextures[i]);
            }
            bokehWidth = bokehHeight = 0;
            bokehShadersTried = false;
            bokehRetryAt = 0;
            SafeRelease(autoFocusStepShader);
            autoFocusTried = false;
            autoFocusRetryAt = 0;
            SafeRelease(autoInfoTarget);
            SafeRelease(autoInfoTexture);
            SafeRelease(autoInfoStaging);
            autoInfoPending = false;
            std::lock_guard lock(probeMutex);
            autoInfo.reset();
            autoInfoAt = 0;
        }

        // The aperture image's shape on the card let go (made again from its picture when it is next wanted)
        void ReleaseAperture()
        {
            SafeRelease(apertureView);
            apertureTried = apertureMade = false;
        }

        // and its picture too
        void ForgetAperture()
        {
            ReleaseAperture();
            aperturePath.clear();
            apertureSource = {};
            apertureSourceWidth = apertureSourceHeight = 0;
        }

        void ReleaseScreenBlur()
        {
            ReleaseAperture();
            ReleaseCinematic();
            SafeRelease(blurVertexShader);
            SafeRelease(blurPixelShader);
            SafeRelease(lensPixelShader);
            SafeRelease(lensPrepareShader);
            SafeRelease(lensGatherShader);
            SafeRelease(lensTileMaxShader);
            SafeRelease(lensTileDilateShader);
            for (int i = 0; i < 2; ++i)
            {
                SafeRelease(lensHalfViews[i]);
                SafeRelease(lensHalfTargets[i]);
                SafeRelease(lensHalfTextures[i]);
            }
            lensHalfWidth = lensHalfHeight = 0;
            for (int i = 0; i < 2; ++i)
            {
                SafeRelease(lensTileViews[i]);
                SafeRelease(lensTileTargets[i]);
                SafeRelease(lensTileTextures[i]);
            }
            lensTileWidth = lensTileHeight = 0;
            SafeRelease(focusStepShader);
            for (int i = 0; i < 2; ++i)
            {
                SafeRelease(focusViews[i]);
                SafeRelease(focusTargets[i]);
                SafeRelease(focusTextures[i]);
            }
            focusValid = false;
            SafeRelease(probeShader);
            SafeRelease(depthPassShader);
            SafeRelease(greenPassShader);
            SafeRelease(normalPassShader);
            SafeRelease(mattePassShader);
            SafeRelease(effectsPassShader);
            SafeRelease(effectsMattePassShader);
            SafeRelease(effectsOverPassShader);
            SafeRelease(effectsMatteOverPassShader);
            SafeRelease(effectsOverBlend);
            SafeRelease(effectsView);
            SafeRelease(effectsTarget);
            SafeRelease(effectsTexture);
            effectsWidth = effectsHeight = 0;
            effectsLayerActive = false;
            SafeRelease(depthDataPassShader);
            SafeRelease(normalDataPassShader);
            SafeRelease(dataTarget);
            SafeRelease(dataTexture);
            SafeRelease(dataStaging);
            dataWidth = dataHeight = 0;
            dataFresh = false;
            SafeRelease(wirePassShader);
            SafeRelease(retroPassShader);
            SafeRelease(planePassShader);
            SafeRelease(planeConstants);
            SafeRelease(planeBlend);
            planeTried = false;
            ForgetPlaneImages();
            ForgetThumbnails();
            retroShaderTried = false;
            passShadersTried = false;
            passRetryAt = 0;
            SafeRelease(probeTexture);
            SafeRelease(probeTarget);
            SafeRelease(probeStaging);
            SafeRelease(pointSampler);
            probePending = false;
            depthMode = -1;
            hardwareDirectionKnown = false;
            SafeRelease(blurConstants);
            SafeRelease(blurSampler);
            SafeRelease(blurRasterizer);
            SafeRelease(blurDepthState);
            SafeRelease(blurFrameView);
            SafeRelease(blurFrame);
            blurFrameDesc = {};
            SafeRelease(depthResolveShader);
            SafeRelease(depthResolvedView);
            SafeRelease(depthResolvedTarget);
            SafeRelease(depthResolved);
            depthResolvedWidth = depthResolvedHeight = 0;
            depthResolveTried = false;
            blurShadersTried = false;
            blurRetryAt = 0;
        }

        void ReleaseShutterTarget(ShutterTarget& target)
        {
            SafeRelease(target.view);
            SafeRelease(target.target);
            SafeRelease(target.texture);
        }

        void ReleaseShutterTargets()
        {
            ReleaseShutterTarget(shutterAccumulation);
            for (auto& target : shutterRing)
                ReleaseShutterTarget(target);
            shutterWidth = shutterHeight = 0;
            shutterRingNext = shutterRingCount = 0;
            shutterPreviewValid = false;
        }

        void ReleaseShutter()
        {
            ReleaseShutterTargets();
            SafeRelease(shutterVertexShader);
            SafeRelease(shutterInShader);
            SafeRelease(shutterCopyShader);
            SafeRelease(shutterOutShader);
            SafeRelease(shutterConstants);
            SafeRelease(shutterBlend);
            shutterTried = false;
        }

        void ReleaseShine()
        {
            SafeRelease(shineVertexShader);
            SafeRelease(shinePixelShader);
            SafeRelease(shineConstants);
            shineTried = false;
        }

        void ReleaseOcclusion()
        {
            SafeRelease(occlusionVertexShader);
            SafeRelease(occlusionPixelShader);
            SafeRelease(occlusionApplyShader);
            SafeRelease(occlusionConstants);
            SafeRelease(occlusionView);
            SafeRelease(occlusionTarget);
            SafeRelease(occlusionMap);
            occlusionWidth = occlusionHeight = 0;
            occlusionTried = false;
        }

        void ReleaseWeather()
        {
            SafeRelease(weatherVertexShader);
            SafeRelease(weatherPixelShader);
            SafeRelease(weatherConstants);
            weatherTried = false;
            // (a compile that worked is kept: the shaders are made again from its code. One that failed is tried again)
            if (weatherJob && weatherJob->finished.load() && !weatherJob->ok)
                weatherJob.reset();
        }

        void ReleaseLensRain()
        {
            SafeRelease(lensRainVertexShader);
            SafeRelease(lensRainPixelShader);
            SafeRelease(lensRainConstants);
            lensRainTried = false;
            if (lensRainJob && lensRainJob->finished.load() && !lensRainJob->ok)
                lensRainJob.reset();
        }

        void ReleaseParticles()
        {
            SafeRelease(particleVertexShader);
            SafeRelease(particlePixelShader);
            SafeRelease(particleConstants);
            SafeRelease(particleBlendAdd);
            SafeRelease(particleBlendOver);
            SafeRelease(particleLayerAdd);
            SafeRelease(particleLayerOver);
            for (auto& [id, sprite] : drawnSprites)
                SafeRelease(sprite.view);
            drawnSprites.clear();
            particlesTried = false;
        }

        static void ReleaseGlowChain(GlowChain& chain)
        {
            for (UINT i = 0; i < GLOW_LEVELS; ++i)
            {
                SafeRelease(chain.views[i]);
                SafeRelease(chain.targets[i]);
            }
            SafeRelease(chain.texture);
            chain.levels = 0;
        }

        void ReleaseVolumetrics()
        {
            SafeRelease(volumetricsVertexShader);
            SafeRelease(volumetricsPixelShader);
            SafeRelease(volumetricsBrightShader);
            SafeRelease(volumetricsConstants);
            SafeRelease(volumetricsDownShader);
            SafeRelease(volumetricsUpShader);
            SafeRelease(volumetricsSkyShader);
            SafeRelease(volumetricsAmbientShader);
            ReleaseGlowChain(ambientChain);
            SafeRelease(volumetricsSunStateShader);
            for (int i = 0; i < 2; ++i)
            {
                SafeRelease(sunStateView[i]);
                SafeRelease(sunStateTarget[i]);
                SafeRelease(sunStateTexture[i]);
            }
            sunStateCurrent = 0;
            SafeRelease(glowPassConstants);
            ReleaseGlowChain(skyChain);
            ReleaseGlowChain(glowDown);
            ReleaseGlowChain(glowUp);
            glowWidth = glowHeight = 0;
            volumetricsTried = false;
        }

        void ReleaseSky()
        {
            SafeRelease(skyVertexShader);
            SafeRelease(skyPixelShader);
            SafeRelease(skyConstants);
            SafeRelease(skyPanoramaSampler);
            SafeRelease(skyPhotoSampler);
            SafeRelease(skyImageView);
            SafeRelease(skyImage);
            skyImagePath.clear();
            skyImageWidth = skyImageHeight = 0;
            skyTried = false;
        }

        void ReleaseLens()
        {
            SafeRelease(lensBendShader);
            SafeRelease(lensBendConstants);
            lensTried = false;
        }

        void ReleaseDirt()
        {
            SafeRelease(dirtPixelShader);
            SafeRelease(dirtConstants);
            SafeRelease(dirtGlowView);
            SafeRelease(dirtGlow);
            dirtGlowDesc = {};
            dirtGlowFailed = false;
            SafeRelease(dirtImageView);
            dirtImagePath.clear();
            dirtImageWidth = dirtImageHeight = 0;
            dirtTried = false;
        }

        void ReleaseFlare()
        {
            SafeRelease(flareVertexShader);
            SafeRelease(flarePixelShader);
            SafeRelease(flareConstants);
            SafeRelease(flareObjects);
            SafeRelease(flareBlend);
            SafeRelease(flareDetectShader);
            SafeRelease(flarePickShader);
            SafeRelease(flareGridView);
            SafeRelease(flareGridTarget);
            SafeRelease(flareGridTexture);
            SafeRelease(flareLightsView);
            SafeRelease(flareLightsTarget);
            SafeRelease(flareLightsTexture);
            SafeRelease(flareTrackShader);
            for (int i = 0; i < 2; ++i)
            {
                SafeRelease(flareTrackedViews[i]);
                SafeRelease(flareTrackedTargets[i]);
                SafeRelease(flareTrackedTextures[i]);
            }
            SafeRelease(flareProbeShader);
            SafeRelease(flareProbeTarget);
            SafeRelease(flareProbeTexture);
            SafeRelease(flareProbeStaging);
            flareProbePending = false;
            flareProbeAt = 0;
            flareTrackedValid = false;
            flareTried = false;
        }

        void ReleaseGameSun()
        {
            SafeRelease(gameSunShader);
            SafeRelease(gameSunConstants);
            SafeRelease(gameSunTarget);
            SafeRelease(gameSunTexture);
            SafeRelease(gameSunStaging);
            gameSunPending = false;
            gameSunTried = false;
            Components::LensFlare::SetGameSunInTheOpen(std::nullopt);
        }

        void HookRetro();
        void RetroForget();
#ifdef IRIS_RT
        void ReleaseLightingLab();
#endif

        void ReleaseDevice()
        {
            RetroForget();
#ifdef IRIS_RT
            ReleaseLightingLab();
#endif
            Components::ExternalPropRenderer::ReleaseDevice();
            ReleaseBackBufferView();
            ReleaseScreenBlur();
            ReleaseShutter();
            ReleaseFlare();
            ReleaseGameSun();
            ReleaseSky();
            ReleaseShine();
            ReleaseOcclusion();
            ReleaseVolumetrics();
            ReleaseWeather();
            ReleaseLensRain();
            ReleaseParticles();
            ReleaseDirt();
            ForgetAperture();
            ReleaseLens();
            SafeRelease(opaqueBlendState);
            SafeRelease(gameViewShader);
            gameViewShaderTried = false;
            SafeRelease(readStaging);
            SafeRelease(readResolved);
            SafeRelease(context);
            SafeRelease(device);
        }

        // the swap chains made again and buffers resized (see GetResetCount)
        std::atomic<std::uint32_t> resetCount = 0;
        // see SetBufferSizeOverride
        std::atomic<std::int32_t> overrideWidth = 0;
        std::atomic<std::int32_t> overrideHeight = 0;

        // Whether this swap chain is the game's: the first one to present is, and later one for the same window, which
        // the game makes when it restarts its renderer. Any other (an overlay's own) passes through.
        bool Adopt(IDXGISwapChain* swapChain)
        {
            if (swapChain == gameSwapChain)
                return true;

            DXGI_SWAP_CHAIN_DESC desc{};
            if (FAILED(swapChain->GetDesc(&desc)))
                return false;
            if (gameSwapChain && desc.OutputWindow != gameWindow.load())
                return false;

            ID3D11Device* swapChainDevice = nullptr;
            if (FAILED(swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&swapChainDevice))))
                return false;  // a D3D10 or D3D12 swap chain, not the game's

            if (gameSwapChain)
            {
                ++resetCount;
                LOG_INFO("The game made its swap chain again");
                ReleaseBackBufferView();
                if (swapChainDevice != device)
                {
                    LOG_INFO("...with a new device: the UI starts again on it");
                    if (UI::UIManager::Get().IsInitialized())
                        UI::UIManager::Get().ShutdownImGui();
                    ReleaseDevice();
                }
            }

            if (!device)
            {
                device = swapChainDevice;  // keeps GetDevice's reference
                device->GetImmediateContext(&context);
                HookRetro();
            }
            else
            {
                swapChainDevice->Release();
            }

            gameSwapChain = swapChain;
            gameWindow = desc.OutputWindow;

            char className[256]{};
            GetClassNameA(desc.OutputWindow, className, static_cast<int>(std::size(className)));
            LOG_INFO("Found the game's D3D11 swap chain: {}x{}, format {}, {} sample(s), window class '{}', {}, "
                     "refresh {}/{}, swap effect {}, {} buffer(s)",
                     desc.BufferDesc.Width, desc.BufferDesc.Height, static_cast<int>(desc.BufferDesc.Format),
                     desc.SampleDesc.Count, className, desc.Windowed ? "windowed" : "fullscreen",
                     desc.BufferDesc.RefreshRate.Numerator, desc.BufferDesc.RefreshRate.Denominator,
                     static_cast<int>(desc.SwapEffect), desc.BufferCount);
            return true;
        }

        bool ReleaseIfUnloading()
        {
            if (!unloadRequested)
                return false;
            if (!releasedForUnload)
            {
                // (ReShade lets go of the mod's events)
                if (reshadePresent)
                {
                    ReShade::Shutdown();
                    ReShade::ShutdownForPresent();
                }
                if (UI::UIManager::Get().IsInitialized())
                    UI::UIManager::Get().ShutdownImGui();
                ReleaseDevice();
                // (a compile still running holds what it needs of its own)
                weatherJob.reset();
                lensRainJob.reset();
                gameSwapChain = nullptr;
                releasedForUnload = true;
            }
            return true;
        }

        // when ReShade last presented a frame through its events (OnReShadeStage), which then do the frame's work
        // instead of Present_Hook; and whether this frame was captured already
        std::atomic<std::uint64_t> reshadeFrameAt = 0;
        bool capturedThisFrame = false;
        // when ReShade was found, and how long its events are waited for before Present_Hook does the work instead
        std::uint64_t reshadeFoundAt = 0;
        constexpr std::uint64_t RESHADE_EVENTS_WAIT_MS = 10000;
        bool reshadeEventsMissed = false;

        bool FindReShade()
        {
            HMODULE modules[1024];
            DWORD needed = 0;
            if (!EnumProcessModules(GetCurrentProcess(), modules, sizeof(modules), &needed))
                return false;
            const auto count = std::min<std::size_t>(needed / sizeof(HMODULE), std::size(modules));
            for (std::size_t i = 0; i < count; ++i)
            {
                if (GetProcAddress(modules[i], "ReShadeRegisterAddon"))
                {
                    char path[MAX_PATH]{};
                    GetModuleFileNameA(modules[i], path, MAX_PATH);
                    LOG_INFO("Found ReShade: {}", path);
                    return true;
                }
            }
            return false;
        }

        void OnReShadeStage(ReShade::PresentStage stage, void* swapChain);

        void CheckForReShade()
        {
            if (std::exchange(reshadeChecked, true))
                return;
            if (!FindReShade())
                return;
            reshadePresent = true;
            reshadeFoundAt = GetTickCount64();
            // (its present: the game's frame has its effects, the editor is drawn after them; and its effects, for
            // the ReShade tab and their keys)
            if (ReShade::InitializeForPresent(&OnReShadeStage))
            {
                ReShade::InitializeEffects();
            }
            else
            {
                reshadePresent = false;
                // (an older ReShade, or one without add-on support: the editor is drawn in DXGI's own Present under
                // its, after its effects, see InnerPresent_Hook; without that, its effects are drawn over the editor)
                if (innerPresentAddress)
                    LOG_INFO("ReShade doesn't take T6Iris as an add-on: the editor is drawn after its effects, in "
                             "DXGI's own Present");
                else
                    UI::Toasts::Show("Your ReShade doesn't take T6Iris as an add-on, so its effects cover the editor "
                                     "too. Install the latest ReShade with full add-on support (reshade.me) to fix "
                                     "that");
            }
        }

        // The screen blur: one triangle over the frame, taking many taps along a line through each pixel (centred on it
        // for the directional blur, towards the centre for the radial one), each pixel's taps moved a little by a
        // noise so few taps don't show as copies
        constexpr char SCREEN_BLUR_SHADER_A[] = R"(
cbuffer Blur : register(b0)
{
    float2 direction;  // directional: the smear, in uv
    float2 center;     // radial: in uv
    float strength;
    float clearRadius;
    float type;        // 1 directional, 2 radial
    float aspect;      // width / height
    float focus;       // lens: the focus distance (with followPoint, the depth at the point instead)
    float cocScale;    // pixels a millimetre of blur on the 24 mm tall sensor makes, times the amount
    float maxRadius;   // in pixels
    float blades;      // under 3 round
    float highlights;
    float showFocus;
    float2 pixel;      // a pixel's size in uv
    float2 pin;        // the pin, in uv
    float followPoint;
    float focalLength; // mm
    float fNumber;
    float follow;      // the smoothed focus's step towards what's under the pin, 0 to 1 (1 at once)
    float depthMode;   // 0 the game's linear depth, 1 its depth buffer (1 far), 2 its depth buffer reversed (0 far)
    float zNear;       // the near plane, for the depth buffer's
    float swirl;       // lens: 0 to 1, the discs squeezed to cat's eyes towards the picture's edges
    float ring;        // lens: 0 to 1, the discs brighter at their rims
    float2 bokehScale; // lens: the discs' width and height, 0.1 to 1 of their size (an oval bokeh)
    float focus2;      // lens: a second focus distance, sharp as well (0 for none)
    float bokehMode;       // lens: 1 the cinematic bokeh (its far lights drawn as discs)
    float bokehIntensity;  // cinematic: how bright the discs are, 0 to 4
    float bokehEdge;       // cinematic: 0 crisp edges to 1 soft ones
    float bokehFringe;     // cinematic: 0 to 1, how much chromatic aberration the discs have
    float autoFocus;       // lens: 1 the focus on the subject in frame (its own step, autoFocusStep)
    float autoArea;        // auto focus: how much of the picture's middle it looks at, 0.2 to 1
    float autoSize;        // auto focus: how big a part of that a thing must be to be the subject, 0.02 to 0.4
    float autoSeconds;     // auto focus: the film's time since the last frame, in seconds
    float autoCut;         // auto focus: 1 on its first frame and after a jump in the film (it takes the subject at once)
    float autoRack;        // auto focus: about how long it takes to move to a new subject, in seconds (0 at once)
    float autoPeople;      // auto focus: how many of autoAnchors there are (0: the depth alone finds the subject)
    float4 autoAnchors[16];  // auto focus: the people in frame, a head then a chest each: where on the picture (uv), how far along the view, and half their width across (uv)
    float4 tiltLine;       // lens tilt shift: its band's line (x, y: the way it faces, z: how far along that from the picture's middle, in picture heights) and half its width
    float4 tiltInfo;       // lens tilt shift: x the most it blurs (pixels, 0 none), y how far past the band's edge it takes to get there (picture heights)
    float4 diopterLine;    // lens split diopter: its line (as the tilt shift's) and half its seam's width
    float4 diopterInfo;    // lens split diopter: x 1 on, y its second focus distance
    float4 apertureInfo;   // lens: x 1 the bokeh is the aperture image's (apertureImage, apertureTable)
    float4 apertureTable[128];  // the aperture image's 256 taps, two to a register (x0 y0 x1 y1): places in its unit disc, y down
};
Texture2D frame : register(t0);
Texture2D<float> depth : register(t1);          // linear: each pixel's distance from the camera
Texture2D<float4> smoothedFocus : register(t2);  // the focus (x), 1 x 1: Follow Pin's, or Auto's with its state (autoFocusNext)
Texture2D<float> hardwareDepth : register(t3);  // the depth buffer
Texture2D<float> apertureImage : register(t9);  // the lens's aperture image: how much light each place of its unit disc lets through (128 x 128, with mips)
SamplerState clampSampler : register(s0);
SamplerState pointSampler : register(s1);

// the distance from the camera at uv, in the game's units; far (a million) where nothing's drawn in the depth buffer,
// 0 where the linear depth has nothing
float sceneDepth(float2 uv)
{
    if (depthMode < 0.5f)
        return depth.SampleLevel(pointSampler, uv, 0);
    float z = hardwareDepth.SampleLevel(pointSampler, uv, 0);
    if (depthMode < 1.5f)
        return z >= 1.0f ? 1000000.0f : zNear / max(1.0f - z, 0.0000001f);
    return z <= 0.0f ? 1000000.0f : zNear / max(z, 0.0000001f);
}
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}
float noise(float2 position)
{
    return frac(52.9829189f * frac(dot(position, float2(0.06711056f, 0.00583715f))));
}
float4 ps(VS_OUTPUT input) : SV_Target
{
    static const int TAPS = 48;
    float2 smear;
    float start;
    if (type < 1.5f)
    {
        smear = direction;
        start = -0.5f;
    }
    else
    {
        // out from the centre: nothing inside the clear radius, growing to the full strength beyond it
        float2 offset = input.uv - center;
        float distance = length(offset * float2(aspect, 1.0f));
        float amount = smoothstep(clearRadius, clearRadius + 0.25f, distance);
        smear = -offset * strength * 2.0f * amount;
        start = 0.0f;
    }
    float jitter = noise(input.pos.xy) - 0.5f;
    float3 color = 0.0f;
    [loop] for (int i = 0; i < TAPS; ++i)
    {
        float t = start + (i + 0.5f + jitter) / TAPS;
        color += frame.SampleLevel(clampSampler, input.uv + smear * t, 0).rgb;
    }
    return float4(color / TAPS, 1.0f);
}

)"
                                                R"(// The lens: each pixel's blur from its depth (a circle of confusion), gathered from rings of taps shaped as the
// aperture; a tap counts when its own blur reaches this pixel or it's farther, so a sharp thing in front doesn't
// smear over what's behind it. Highlights spread into discs.
// the radius in pixels of a thin lens's circle of confusion at depth d focused at s: f^2 / (N (S - f)) on the sensor
// (S in mm, the game's units taken as inches) times |d - s| / d
float lensScale(float s)
{
    float focusMm = max(s * 25.4f, focalLength + 1.0f);
    return cocScale * focalLength * focalLength / (fNumber * (focusMm - focalLength));
}
float coc(float d, float s, float scale)
{
    d = max(d, 0.001f);
    return min(scale * abs(d - s) / d, maxRadius);
}
float apertureShape(float angle)
{
    if (blades < 2.5f)
        return 1.0f;
    float side = 6.28318531f / blades;
    float a = fmod(angle + 6.28318531f, side) - side * 0.5f;
    return cos(side * 0.5f) / cos(a);
}
)"
                                                R"(// Auto focus: the subject in frame. A person first, when the editor gave one (autoAnchors: where a player's or an
// actor's head and chest are, from the game's bones): the one nearest the middle with its body drawn there, at the
// distance the bone is (not hidden behind a nearer thing), is the subject. Else the depth at a grid of points over the
// picture (32 x 18), each counted by how
// near the middle it is (a gaussian as wide as autoArea) into bins of depth (each 1.18 times the one before); the sky,
// what has no depth and the ground are left out (a point whose neighbour below is much nearer is a floor running up
// the picture, which would otherwise be the nearest thing there is). The subject is the nearest cluster (a bin and the
// two beside it) of at least autoSize of what's counted; the one the focus is on already needs only 0.6 of that, so the
// focus doesn't hunt between two. Its depth: the mean of the nearer half of the cluster's, the near side of a face or a
// gun, where its eyes or its sights are (the whole mean when the nearer half is only a few stray points). 0 when
// there's nothing to focus on. Where the cluster is on the picture (the middle of its points, uv) comes back too, for
// the editor to show.
static const int AUTO_COLUMNS = 32;
static const int AUTO_ROWS = 18;
static const int AUTO_SAMPLES = 576;
static const int AUTO_BINS = 64;
static const float AUTO_LN_FIRST = 0.6931f;  // ln 2: the first bin starts at a depth of 2
static const float AUTO_PER_LN = 6.1555f;    // bins to a unit of ln depth: the last ends at 65500
static const int AUTO_ANCHORS = 16;
static const float AUTO_PEOPLE_MIN = 0.12f;  // the part of the middle's weight (1 at the middle) a person needs to be looked at
float autoSubject(float previous, out float2 place, out float person)
{
    place = float2(0.5f, 0.5f);
    person = 0.0f;
    float sigma = max(autoArea, 0.1f) * 0.45f;
    // The people: each anchor is on the picture where the game puts a head (the even ones) or a chest, and counts when
    // what is drawn round that point is at its distance (a body's surface is within a hand of its bone, and what is
    // nearer is in front of it, what is farther is not it). The nearest the middle wins, a head before a chest, and the
    // one the focus is on already counts half as much again; the depth is the surface found there.
    float seen = 0.0f;
    float bestScore = 0.0f;
    int people = (int)clamp(autoPeople, 0.0f, (float)AUTO_ANCHORS);
    [loop] for (int a = 0; a < people; ++a)
    {
        float4 anchor = autoAnchors[a];
        float2 offset = (anchor.xy - 0.5f) * float2(aspect, 1.0f);
        float weight = exp(-0.5f * dot(offset, offset) / (sigma * sigma));
        if (anchor.z > 1.0f && weight >= AUTO_PEOPLE_MIN)
        {
            float nearer = 6.0f + 0.06f * anchor.z;
            float farther = 4.0f + 0.03f * anchor.z;
            float spread = max(anchor.w * 0.7f, 0.003f);
            float hit = 0.0f;
            [loop] for (int tap = 0; tap < 25; ++tap)
            {
                float2 tapAt = anchor.xy + float2(tap % 5 - 2, tap / 5 - 2) * float2(spread, spread * aspect);
                float d = sceneDepth(clamp(tapAt, 0.001f, 0.999f));
                if (d >= anchor.z - nearer && d <= anchor.z + farther &&
                    (hit <= 0.0f || abs(d - anchor.z) < abs(hit - anchor.z)))
                    hit = d;
            }
            if (hit > 0.0f)
            {
                bool locked = previous > 0.0f && abs(log(hit / previous)) < 0.3f;
                float score = weight * (a % 2 == 0 ? 1.25f : 1.0f) * (locked ? 1.5f : 1.0f);
                if (score > bestScore)
                {
                    bestScore = score;
                    seen = hit;
                    place = anchor.xy;
                }
            }
        }
    }
    if (seen > 0.0f)
    {
        person = 1.0f;
        return seen;
    }
    place = float2(0.5f, 0.5f);
    float depths[AUTO_SAMPLES];
    float weights[AUTO_SAMPLES];
    float bins[AUTO_BINS];
    [unroll] for (int b = 0; b < AUTO_BINS; ++b)
        bins[b] = 0.0f;
    [loop] for (int s = 0; s < AUTO_SAMPLES; ++s)
        depths[s] = sceneDepth(float2((s % AUTO_COLUMNS + 0.5f) / AUTO_COLUMNS, (s / AUTO_COLUMNS + 0.5f) / AUTO_ROWS));
    float total = 0.0f;
    [loop] for (int i = 0; i < AUTO_SAMPLES; ++i)
    {
        float2 at = float2((i % AUTO_COLUMNS + 0.5f) / AUTO_COLUMNS, (i / AUTO_COLUMNS + 0.5f) / AUTO_ROWS);
        float2 away = (at - 0.5f) * float2(aspect, 1.0f);
        float d = depths[i];
        // (the point below, read before it is itself replaced: the rows go down the picture)
        float under = i + AUTO_COLUMNS < AUTO_SAMPLES ? depths[min(i + AUTO_COLUMNS, AUTO_SAMPLES - 1)] : d;
        float w = exp(-0.5f * dot(away, away) / (sigma * sigma));
        bool ground = under > 0.0f && under < d * 0.92f;
        bool counted = d > 0.0f && d < 900000.0f && w > 0.02f && !ground;
        depths[i] = counted ? d : 0.0f;
        weights[i] = counted ? w : 0.0f;
        if (counted)
        {
            int bin = clamp((int)((log(max(d, 1.0f)) - AUTO_LN_FIRST) * AUTO_PER_LN), 0, AUTO_BINS - 1);
            bins[bin] += w;
            total += w;
        }
    }
    if (total < 0.3f)
        return 0.0f;
    float needed = max(autoSize, 0.02f) * total;
    int found = -1;
    [loop] for (int c = 0; c < AUTO_BINS; ++c)
    {
        float below = c > 0 ? bins[max(c - 1, 0)] : 0.0f;
        float above = c < AUTO_BINS - 1 ? bins[min(c + 1, AUTO_BINS - 1)] : 0.0f;
        float mass = bins[c] + below + above;
        float centre = exp((c + 0.5f) / AUTO_PER_LN + AUTO_LN_FIRST);
        bool current = previous > 0.0f && abs(log(centre / previous)) < 0.2f;
        if (found < 0 && mass >= needed * (current ? 0.6f : 1.0f))
            found = c;
    }
    if (found < 0)
        return 0.0f;
    // (the cluster's thickest bin, of the three: a stray few points in the bin beside it don't pull its middle, and
    // a tie is the nearer)
    int best = found;
    float bestMass = -1.0f;
    [unroll] for (int k = -1; k <= 1; ++k)
    {
        int c = clamp(found + k, 0, AUTO_BINS - 1);
        if (bins[c] > bestMass + 0.0001f)
        {
            bestMass = bins[c];
            best = c;
        }
    }
    float lo = exp((best - 1) / AUTO_PER_LN + AUTO_LN_FIRST);
    float hi = exp((best + 2) / AUTO_PER_LN + AUTO_LN_FIRST);
    float sum = 0.0f;
    float count = 0.0f;
    float2 sumAt = float2(0.0f, 0.0f);
    [loop] for (int j = 0; j < AUTO_SAMPLES; ++j)
    {
        float d = depths[j];
        if (d >= lo && d < hi)
        {
            sum += d * weights[j];
            count += weights[j];
            sumAt += float2((j % AUTO_COLUMNS + 0.5f) / AUTO_COLUMNS, (j / AUTO_COLUMNS + 0.5f) / AUTO_ROWS) * weights[j];
        }
    }
    float mean = sum / max(count, 0.0001f);
    place = sumAt / max(count, 0.0001f);
    float nearSum = 0.0f;
    float nearCount = 0.0f;
    [loop] for (int m = 0; m < AUTO_SAMPLES; ++m)
    {
        float d = depths[m];
        if (d >= lo && d <= mean)
        {
            nearSum += d * weights[m];
            nearCount += weights[m];
        }
    }
    return nearCount > 0.0f && nearCount >= count * 0.3f ? nearSum / nearCount : mean;
}
// Follow Pin's focus, a step towards the depth under the pin each frame (in 1 / depth, as a lens's focus moves); none
// before (0) or a step of 1 takes it at once
float4 focusStep(VS_OUTPUT input) : SV_Target
{
    // (point sampled: a blend across an edge is neither thing; nothing there, 0, keeps the focus)
    float target = sceneDepth(pin);
    float previous = smoothedFocus.Load(int3(0, 0, 0)).x;
    float next = previous > 0.0f ? previous : 100000.0f;
    if (target > 0.0f)
        next = previous <= 0.0f || follow >= 1.0f ? target : 1.0f / lerp(1.0f / previous, 1.0f / target, follow);
    return float4(next, 0.0f, 0.0f, 0.0f);
}
)"
                                                R"(// Auto focus's step, its own shader (Follow Pin's is as it was). The texture's four numbers: the focus (x, for the
// lens), the subject it follows (y, 0 for none yet), the seconds a thing other than the subject has stood (z) and how
// fast the focus is moving to the subject (w, in ln of the distance a second)
static const float AUTO_SAME = 0.3f;     // a target within this (ln 1.35) of the subject is the subject, moved
static const float AUTO_HOLD = 0.15f;    // seconds another thing must stand before it is the subject
static const float AUTO_TRACK = 0.1f;    // seconds a subject that moves is followed in
static const float AUTO_SETTLE = 4.74f;  // the spring's rate times the seconds to within 5% of there (no overshoot)
float4 autoFocusNext(float4 previous, float target, float seconds, float cut, float rack)
{
    float at = previous.x > 0.0f ? min(previous.x, 1000000.0f) : 0.0f;
    float subject = previous.y > 0.0f ? min(previous.y, 1000000.0f) : 0.0f;
    float age = previous.z > 0.0f ? min(previous.z, 1.0f) : 0.0f;
    float speed = abs(previous.w) < 1000.0f ? previous.w : 0.0f;
    float dt = max(seconds, 0.0f);
    // where the focus is from the subject, in ln of the distance
    float away = at > 0.0f && subject > 0.0f ? clamp(log(at / subject), -12.0f, 12.0f) : 0.0f;
    if (target > 0.0f)
    {
        if (cut > 0.5f)
        {
            // the first frame, or after a jump in the film: on it at once
            subject = target;
            away = 0.0f;
            speed = 0.0f;
            age = 0.0f;
        }
        else if (subject <= 0.0f)
        {
            // nothing followed yet: the focus, wherever it was, moves to it
            away = at > 0.0f ? clamp(log(at / target), -12.0f, 12.0f) : 0.0f;
            subject = target;
            speed = 0.0f;
            age = 0.0f;
        }
        else if (abs(log(target / subject)) < AUTO_SAME)
        {
            // the subject, moved: followed closely, the focus keeping where it is from it (a hair's change isn't
            // followed, so the focus doesn't creep)
            float goal = abs(target / subject - 1.0f) < 0.015f ? subject : target;
            float lag = min(AUTO_TRACK, rack);
            float gain = lag > 0.0f ? 1.0f - exp(-dt / lag) : 1.0f;
            subject = 1.0f / lerp(1.0f / subject, 1.0f / goal, gain);
            age = 0.0f;
        }
        else
        {
            // another thing: not the subject until it has stood a moment (what passes in front, or the pick going
            // back and forth between two, doesn't pull the focus about), then the focus moves to it from where it is
            age += dt;
            if (age >= min(AUTO_HOLD, rack))
            {
                away = clamp(log(max(at, 0.001f) / target), -12.0f, 12.0f);
                subject = target;
                speed = 0.0f;
                age = 0.0f;
            }
        }
    }
    else
        age = max(age - dt, 0.0f);
    if (subject <= 0.0f)
        return float4(at > 0.0f ? at : 100000.0f, 0.0f, 0.0f, 0.0f);
    // what is left of the way from the subject, taken out by a spring with no overshoot in about rack seconds: it starts
    // and ends gently, and goes on while the subject moves
    if (rack > 0.0f)
    {
        float rate = AUTO_SETTLE / rack;
        float carried = speed + rate * away;
        float kept = exp(-rate * dt);
        away = (away + carried * dt) * kept;
        speed = (speed - rate * carried * dt) * kept;
    }
    else
    {
        away = 0.0f;
        speed = 0.0f;
    }
    return float4(min(subject * exp(away), 1000000.0f), subject, age, speed);
}
// (the editor's readout, a second target: the subject found now (0 when none), where it is (uv) and the focus now)
struct AUTOFOCUS
{
    float4 focus : SV_Target0;
    float4 info : SV_Target1;
};
AUTOFOCUS autoFocusStep(VS_OUTPUT input)
{
    AUTOFOCUS output;
    float4 previous = smoothedFocus.Load(int3(0, 0, 0));
    float2 place;
    float person;
    float target = autoSubject(previous.y, place, person);
    float4 next = autoFocusNext(previous, target, autoSeconds, autoCut, autoRack);
    output.focus = next;
    // (a person's place is lifted by 2 down the picture, for the editor to tell it from a thing)
    output.info = float4(max(target, 0.0f), place.x, place.y + person * 2.0f, next.x);
    return output;
}

// The depth read at the pin (pixel 0), the centre (1) and a 4 x 4 grid (2 to 17), for the editor and the log: the
// linear depth's raw value, the depth buffer's, and the distance as the lens takes it
float4 probe(VS_OUTPUT input) : SV_Target
{
    int index = (int)input.pos.x;
    float2 uv = index == 0 ? pin : (index == 1 ? float2(0.5f, 0.5f)
                                               : float2(0.125f + 0.25f * ((index - 2) % 4), 0.125f + 0.25f * ((index - 2) / 4)));
    float distance = sceneDepth(uv);
    // the pin's: the nearest thing within a few pixels of it (a click on a thin thing or its edge takes it, not what's
    // behind it)
    if (index == 0)
    {
        float width, height;
        hardwareDepth.GetDimensions(width, height);
        float2 step = 1.5f / max(float2(width, height), 1.0f);
        [unroll] for (int y = -2; y <= 2; ++y)
            [unroll] for (int x = -2; x <= 2; ++x)
            {
                float around = sceneDepth(saturate(uv + float2(x, y) * step));
                if (around > 0.0f)
                    distance = distance > 0.0f ? min(distance, around) : around;
            }
    }
    return float4(depth.SampleLevel(pointSampler, uv, 0), hardwareDepth.SampleLevel(pointSampler, uv, 0), distance, 0.0f);
}

// The lens in five passes, the blur at half the size (a quarter of the pixels): each half size pixel's colour and
// signed blur (nearer than the focus negative); the most blur in each 8 x 8 tile of them, then in reach of each tile
// (how far a blur can come from); the gather; and each full size pixel between itself and the blur by how blurred it
// is and how much of a nearer blur is over it, the blur read from the half size pixels at its own depth (no halo of
// what's sharp round it)
Texture2D<float4> halfSize : register(t4);     // the gather's: the prepared; the composite's: the gathered
Texture2D<float4> preparedHalf : register(t5); // the composite's: the prepared (its blurs)
Texture2D<float> tiles : register(t6);         // the most blur of each tile (the dilate's: before reach)
Texture2D<float4> bokehLayer : register(t7);   // the composite's: the cinematic bokeh's discs, at half size
Texture2D<float4> excessLayer : register(t8);  // the discs' vertex shader's: the half size pixels' spots (rgb) and blur (a)

float focusNow()
{
    return followPoint > 0.5f ? max(smoothedFocus.Load(int3(0, 0, 0)).x, 0.001f) : focus;
}

// the blur's radius (full size pixels), negative nearer than the focus: grows with the depth, so farther is more
float signedCoc(float d, float s, float scale)
{
    d = max(d, 0.001f);
    return clamp(scale * (d - s) / d, -maxRadius, maxRadius);
}

#ifdef IRIS_LENS_EXTRAS
// The tilt shift and the split diopter each have a line across the picture (a unit normal in picture heights, and how far
// its middle is along that from the picture's middle). How far a point is from it, in picture heights: above 0 on the
// side the normal points to
float bandDistance(float2 uv, float3 band)
{
    return (uv.x - 0.5f) * aspect * band.x + (uv.y - 0.5f) * band.y - band.z;
}
// the tilt shift's blur at uv (pixels): none in its band, a smooth step up to the most past its edges, whatever the depth
float tiltBlurAt(float2 uv)
{
    if (tiltInfo.x <= 0.0f)
        return 0.0f;
    float away = max(abs(bandDistance(uv, tiltLine.xyz)) - tiltLine.w, 0.0f);
    float t = saturate(away / tiltInfo.y);
    return tiltInfo.x * t * t * (3.0f - 2.0f * t);
}
// how much of the second focus uv has, 0 to 1: all on the side its line's normal points to, none on the other
float diopterAt(float2 uv)
{
    float t = saturate((bandDistance(uv, diopterLine.xyz) + diopterLine.w) / (2.0f * diopterLine.w));
    return t * t * (3.0f - 2.0f * t);
}
#else
float tiltBlurAt(float2 uv)
{
    return 0.0f;
}
float diopterAt(float2 uv)
{
    return 0.0f;
}
#endif

// the blur at depth d (at uv), the focus being s (scale: lensScale(s)): that of the focus, or of the second focus where
// that is less, so both stay sharp. The split diopter has its second focus distance on its side of its line, and across
// its seam a mix of the two blurs' sizes (a mix of their signs would be sharp where they cross). The tilt shift's blur is
// the least there is, on whichever side of the focus the depth is (the far side at the focus itself)
float lensCocAt(float d, float s, float scale, float2 uv)
{
    float c = signedCoc(d, s, scale);
    if (diopterInfo.x > 0.5f)
    {
        float m = diopterAt(uv);
        if (m > 0.0f)
        {
            float second = signedCoc(d, diopterInfo.y, lensScale(diopterInfo.y));
            float size = lerp(abs(c), abs(second), m);
            c = (m < 0.5f ? c : second) < 0.0f ? -size : size;
        }
    }
    if (focus2 > 0.0f)
    {
        float other = signedCoc(d, focus2, lensScale(focus2));
        if (abs(other) < abs(c))
            c = other;
    }
    float tilt = tiltBlurAt(uv);
    if (tilt > abs(c))
        c = c < 0.0f ? -tilt : tilt;
    return c;
}
float lensCoc(float d, float2 uv)
{
    float s = focusNow();
    return lensCocAt(d, s, lensScale(s), uv);
}

// Highlights: a small bright spot (a light, a glint: brighter than everything a few pixels round it) made brighter for
// the blur, as the scene's light was before the picture clipped it, so it spreads into a bright disc. Only such spots:
// a bright sky or wall is left as it is, so it doesn't swallow the edges of what's in front of it.
float luma(float3 c) { return dot(c, float3(0.2126f, 0.7152f, 0.0722f)); }
// how much of a spot a colour is, 0 to 1: bright, and brighter than everything a few pixels round it (the cinematic
// bokeh looks a little farther, for its larger lights)
float spotOf(float2 uv, float3 color)
{
    float l = luma(color);
    float bright = saturate((l - 0.5f) / 0.5f);
    if (bright <= 0.0f)
        return 0.0f;
    float reach = bokehMode > 0.5f ? 9.0f : 6.0f;
    float around = 0.0f;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float a = i * 0.785398f;
        around = max(around, luma(frame.SampleLevel(pointSampler, uv + float2(cos(a), sin(a)) * reach * pixel, 0).rgb));
    }
    float spot = saturate((l - around) / 0.3f);
    return spot * bright * bright;
}

// The blur is gathered as the scene's light was before the picture clipped it: each colour stretched out towards
// white (its brightest channel v as v / (1 - a v), so white is many times brighter than the rest, as a light is),
// and squeezed back as it's put in the picture (v / (1 + a v)). A small light spread over a disc so stays a bright
// disc, not a faint smudge; a wide bright place comes back as it was. How far by Highlights.
float hdrStretch()
{
    return 0.95f * (1.0f - exp(-highlights * 1.2f));
}
float3 toHdr(float3 c)
{
    float v = max(max(c.r, c.g), c.b);
    float stretched = v / max(1.0f - hdrStretch() * min(v, 1.0f), 0.03f);
    return c * (stretched / max(v, 0.0001f));
}
float3 fromHdr(float3 c)
{
    float v = max(max(c.r, c.g), c.b);
    float squeezed = v / (1.0f + hdrStretch() * v);
    return c * (squeezed / max(v, 0.0001f));
}

)"
                                                R"(// The fringe of something sharp. A hair's soft outer strands, the antialiasing of an outline, a haze drawn round a
// head are in the picture and not in the depth, so beside a head in focus they are far, and were blurred as the far
// background: their dark spread out over its blur's radius, as a smear that ends in a hard cut at the sharp edge. So
// a far pixel near something sharp (within the reach of 6% of the picture's height, and the less of it the farther
// off that is) that looks like a mix of the far field and that sharp thing's own colour is taken for part of the
// thing: it has the thing's blur, less of its own the more it is the thing's. Which means on the line between two
// colours, a good way along it towards the thing's, and joined to the thing unbroken by the same mix, which a cable
// across the sky isn't. Both colours are local: the thing's is that of its rim (the taps beside the nearest one of
// it), the far field's is that on the far side of the pixel from the thing (the taps in a cone pointing away from it),
// so a far object that touches the thing and is as dark, a horizon behind a head, is the far field's own colour and
// not a mix of it. The fringe stays as the game drew it, and the far background about it is blurred without it (a
// pixel with less blur counts only as far as that reaches). Sharp is relative to the pixel's own blur: a tap is the
// thing's under a tenth of it and not from a third, which a head's rim a few pixels soft is whatever the lens, its
// blur being the same part of the far blur
// (48 taps in a spiral evenly over the disc; every sum the test goes by)
struct FRINGE
{
    float3 rim;            // the colours of the thing's taps beside the nearest one, each by how much it is the thing's,
    float rimTaps;         // and those weights summed
    float3 outward;        // the far ones' (neither the thing's nor under half the pixel's own blur) in the cone pointing
    float outwardTaps;     // away from the thing, and the same
    float3 behind;         // and all of the far ones'
    float behindTaps;
};
// where tap i of the 48 is (r: how far out it is, 0 to 1 of the reach; way: which way)
float2 fringeAt(int i, float2 uv, float2 reach, out float r, out float2 way)
{
    r = sqrt((i + 0.5f) / 48.0f);
    float a = i * 2.39996323f;
    way = float2(cos(a), sin(a));
    return uv + way * r * reach;
}
// how much a tap with this blur is the thing's: all of it under low, none from high
float fringeThing(float c, float low, float high)
{
    float t = saturate((c - low) / (high - low));
    return 1.0f - t * t * (3.0f - 2.0f * t);
}
// (nearest: how far the nearest tap of the thing is, direction: which way)
void fringeTap(int i, float2 uv, float2 reach, float s, float scale, float own, float low, float high, float nearest,
               float2 direction, inout FRINGE f)
{
    float r;
    float2 way;
    float2 at = fringeAt(i, uv, reach, r, way);
    float c = abs(lensCocAt(sceneDepth(at), s, scale, at));
    float thing = fringeThing(c, low, high);
    float3 colour = frame.SampleLevel(pointSampler, at, 0).rgb;
    float rimWeight = r <= nearest + 0.25f ? thing : 0.0f;
    f.rim += colour * rimWeight;
    f.rimTaps += rimWeight;
    float behind = c >= 0.5f * own ? 1.0f - thing : 0.0f;
    float outwardWeight = (-dot(way, direction) >= 0.75f && r >= 0.3f) ? behind : 0.0f;
    f.outward += colour * outwardWeight;
    f.outwardTaps += outwardWeight;
    f.behind += colour * behind;
    f.behindTaps += behind;
}
// The blur a far pixel (colour: the pixel's, own: its blur) has once its fringe is taken off: its own, or as much of
// the nearby sharp thing's as the pixel is of that thing
float fringeBlur(float2 uv, float own, float3 colour)
{
    // (a small far blur has no smear worth taking off)
    if (own < 4.0f)
        return own;
    float s = focusNow();
    float scale = lensScale(s);
    float2 reach = float2(0.06f * pixel.x / pixel.y, 0.06f);
    float low = 0.1f * own;
    float high = max(0.3f * own, low + 1.0f);
    // (the thing's taps first, by depth alone: with under a fiftieth of the disc the thing's, which is nearly all of a
    // picture's blur, there is no fringe to look for, and the colours aren't fetched at all. The nearest tap of the
    // thing, which way it is and how blurred, are found on the way)
    float cover = 0.0f;
    float nearest = 9.0f;
    float2 direction = 0.0f;
    float rimBlur = 0.0f;
    [loop] for (int i = 0; i < 48; ++i)
    {
        float r;
        float2 way;
        float2 at = fringeAt(i, uv, reach, r, way);
        float c = abs(lensCocAt(sceneDepth(at), s, scale, at));
        float thing = fringeThing(c, low, high);
        cover += thing;
        if (thing > 0.5f && r < nearest)
        {
            nearest = r;
            direction = way;
            rimBlur = c;
        }
    }
    // (a fringe is beside the thing: from a quarter of the reach off it is less and less of one, none from three fifths)
    float zone = smoothstep(0.02f, 0.1f, cover / 48.0f) * (1.0f - smoothstep(0.25f, 0.6f, nearest));
    if (zone <= 0.0f)
        return own;
    FRINGE f = (FRINGE)0;
    [loop] for (int k = 0; k < 48; ++k)
        fringeTap(k, uv, reach, s, scale, own, low, high, nearest, direction, f);
    if (f.behindTaps <= 3.0f)
        return own;
    // (the thing's colour at its rim and the far field's beyond the pixel: the whole far field's, where that cone has
    // under two taps)
    float3 thingColour = f.rim / max(f.rimTaps, 0.000001f);
    float3 fieldColour = f.outwardTaps >= 2.0f ? f.outward / f.outwardTaps : f.behind / f.behindTaps;
    float3 between = thingColour - fieldColour;
    float spread = dot(between, between);
    if (spread <= 0.0081f)
        return own;
    // (how far along from the far field's colour to the thing's the pixel's is, and how far off that line)
    float along = dot(colour - fieldColour, between) / spread;
    float off = length(colour - (fieldColour + saturate(along) * between)) / sqrt(spread);
    float alpha = smoothstep(0.3f, 0.8f, along) * (1.0f - smoothstep(1.0f, 1.5f, along)) *
                  (1.0f - smoothstep(0.15f, 0.35f, off)) * zone;
    if (alpha <= 0.0f)
        return own;
    // (joined: the same mix goes on, unbroken, along the way to the nearest tap of the thing)
    float joined = 1.0f;
    [unroll] for (int j = 0; j < 4; ++j)
    {
        float3 along3 = frame.SampleLevel(pointSampler, uv + direction * nearest * reach * ((j + 0.5f) / 4.0f), 0).rgb;
        joined = min(joined, saturate(dot(along3 - fieldColour, between) / spread));
    }
    alpha *= smoothstep(0.35f, 0.7f, joined / max(saturate(along), 0.05f));
    // (the blur of the thing's rim, and not under 3.5 pixels: the composite keeps a sharp pixel's detail, below that)
    float thingBlur = min(own, max(rimBlur, 3.5f));
    return own + (thingBlur - own) * alpha;
}

// The four full size pixels of a half size one: their nearest blur (a near thing's edge keeps it), and the colour of
// those of them at that blur (a near thing's colour isn't mixed with what's behind it). The blur out is what that
// is less the fringe of something sharp's (fringeBlur) off a far one; raw is what it was
float3 prepareTaps(float2 uv, out float nearest, out float raw)
{
    float2 half_ = pixel * 0.5f;
    float2 offsets[4] = {float2(-half_.x, -half_.y), float2(half_.x, -half_.y), float2(-half_.x, half_.y),
                         float2(half_.x, half_.y)};
    float cocs[4];
    float3 colors[4];
    nearest = 1000000.0f;
    [unroll] for (int i = 0; i < 4; ++i)
    {
        cocs[i] = lensCoc(sceneDepth(uv + offsets[i]), uv + offsets[i]);
        colors[i] = frame.SampleLevel(pointSampler, uv + offsets[i], 0).rgb;
        nearest = min(nearest, cocs[i]);
    }
    float3 color = 0.0f;
    float total = 0.0f;
    [unroll] for (int j = 0; j < 4; ++j)
    {
        float w = abs(cocs[j] - nearest) <= 1.0f + 0.15f * abs(nearest) ? 1.0f : 0.0f;
        color += colors[j] * w;
        total += w;
    }
    raw = nearest;
    float3 result = color / max(total, 1.0f);
    if (nearest > 1.5f)
        nearest = fringeBlur(uv, nearest, result);
    return result;
}
// the nearest blur of a half size pixel's four full size pixels, as it was before the fringe was taken off (the
// cinematic bokeh's discs go by it: a light behind the edge keeps its whole disc)
float nearestBlur(float2 uv)
{
    float2 half_ = pixel * 0.5f;
    float s = focusNow();
    float scale = lensScale(s);
    float2 corner0 = uv + float2(-half_.x, -half_.y);
    float2 corner1 = uv + float2(half_.x, -half_.y);
    float2 corner2 = uv + float2(-half_.x, half_.y);
    float2 corner3 = uv + float2(half_.x, half_.y);
    float nearest = lensCocAt(sceneDepth(corner0), s, scale, corner0);
    nearest = min(nearest, lensCocAt(sceneDepth(corner1), s, scale, corner1));
    nearest = min(nearest, lensCocAt(sceneDepth(corner2), s, scale, corner2));
    return min(nearest, lensCocAt(sceneDepth(corner3), s, scale, corner3));
}
float4 lensPrepare(VS_OUTPUT input) : SV_Target
{
    float nearest, raw;
    float3 color = prepareTaps(input.uv, nearest, raw);
    // (a light keeps its own blur, so it spreads over all of its disc however near the edge of something sharp it is)
    float spot = spotOf(input.uv, color);
    nearest = lerp(nearest, raw, saturate(spot * 2.0f));
    float gain = highlights > 0.0f ? 1.0f + highlights * 2.0f * spot : 1.0f;
    return float4(toHdr(color) * gain, nearest);
}
// The cinematic bokeh's: the same, but a far light with a wide enough blur (a spot) is taken out of what's gathered and
// kept in the other target (its colour and blur) to be drawn as a disc. A near one stays in the gather: it covers what's
// behind it.
struct PREPARED
{
    float4 gathered : SV_Target0;
    float4 spots : SV_Target1;
};
PREPARED lensPrepareCinematic(VS_OUTPUT input)
{
    float nearest, raw;
    float3 color = prepareTaps(input.uv, nearest, raw);
    float spot = spotOf(input.uv, color);
    // (a light's disc is as wide as its own blur, not less the fringe's: one behind the edge of something sharp
    // keeps all of it)
    float disc = raw > 0.0f ? saturate(spot * 2.0f) * saturate((raw - 2.5f) / 3.0f) : 0.0f;
    float gain = highlights > 0.0f ? 1.0f + highlights * 2.0f * spot : 1.0f;
    PREPARED output;
    output.gathered = float4(toHdr(color) * gain * (1.0f - disc), lerp(nearest, raw, saturate(spot * 2.0f)));
    output.spots = float4(color * disc, raw);
    return output;
}

// the most blur (either way) of a tile's 8 x 8 half size pixels
float lensTileMax(VS_OUTPUT input) : SV_Target
{
    int2 first = int2(input.pos.xy) * 8;
    float most = 0.0f;
    [loop] for (int y = 0; y < 8; ++y)
        [unroll] for (int x = 0; x < 8; ++x)
            most = max(most, abs(halfSize.Load(int3(first + int2(x, y), 0)).w));
    return most;
}

// the most blur that reaches a tile: of the tiles about it, those whose blur comes as far (a tile 16 full size pixels)
float lensTileDilate(VS_OUTPUT input) : SV_Target
{
    int2 tile = int2(input.pos.xy);
    int reach = (int)min(ceil(maxRadius / 16.0f) + 1.0f, 16.0f);
    float most = 0.0f;
    [loop] for (int y = -reach; y <= reach; ++y)
        [loop] for (int x = -reach; x <= reach; ++x)
        {
            float blur = tiles.Load(int3(tile + int2(x, y), 0));
            float away = max(max(abs(x), abs(y)) - 1, 0) * 16.0f;
            most = blur > away ? max(most, blur) : most;
        }
    return most;
}

)";

        // (the shader's second half: a string joined from literals may be 65,535 bytes at most, so the shader is in two
        // and joined when it's compiled: BlurShaderSource)
        constexpr char SCREEN_BLUR_SHADER_B[] = R"(// The gather: rings of taps shaped as the aperture, out to the most blur that can reach this pixel, in three lots.
// Those of this pixel's own layer or behind a far pixel count as much as their blur covers it (softly, at its edge; a
// farther one's no more than twice this pixel's own: what's behind doesn't spread over a sharper thing in front).
// Those nearer than it (a near blur over this pixel) are a layer in front: its colour, and how much of this pixel it
// covers, by the part of its own disc the taps of it are. Those behind a near pixel show through its blurred edge:
// the nearest of them most (what's behind this very pixel, as the pixel just outside the edge sees it), as much as
// the near layer's taps leave of the disc. Each lot is its own average, laid over the one behind by its cover: a tap
// that doesn't count adds nothing (adding the colour so far instead let the few taps of a near blur take the whole
// pixel as soon as any reached it, a dark hard rim round every near thing, cut off by the tiles).
// (Highlights: brightened spots, above.) Its alpha: how much a nearer blur is over this pixel.
// how much a tap counts by where this pixel is in its disc (offset: from this pixel to it, in pixels; its radius):
// inside both discs of its cat's eye (Swirl), each moved half the way from the tap, so the eye stays about it (one
// disc moved the whole way put a blurred thing's picture beside the thing: a ghost of it); and more towards the rim
// of the two (rims: Ring, as much in all; none for a nearer blur's taps or a near pixel's own, whose brighter rims
// drew a hard line round a blurred thing in front)
float bokehShape(float2 offset, float2 eyeAxis, float size, float rims)
{
    if (swirl <= 0.0f && rims <= 0.0f)
        return 1.0f;
    float2 half_ = eyeAxis * size * 0.5f;
    float farthest = max(length(offset + half_), length(offset - half_));
    float inside = saturate((size - farthest) * 0.5f + 0.5f);
    float rim = saturate(farthest / max(size, 1.0f));
    rim *= rim;
    return inside * lerp(1.0f, 0.3f + 2.1f * rim * rim, rims);
}
#ifdef IRIS_LENS_EXTRAS
// The aperture image (Bokeh Shape: Image): the light a place of a disc of this radius lets through, q pixels from its
// middle, 0 to 1 (y down). A smaller mip the smaller the disc, so its edge is soft by about a pixel, as the rings'
float apertureAt(float2 q, float size)
{
    float lod = clamp(log2(64.0f / max(size, 1.0f)), 0.0f, 6.0f);
    return apertureImage.SampleLevel(clampSampler, 0.5f + 0.5f * q / max(size, 0.5f), lod);
}
// tap n of the image's table (of 256, spread over the shape as its light is): a place in its unit disc
float2 apertureTap(int n)
{
    float4 pair = apertureTable[(n & 255) >> 1];
    return (n & 1) != 0 ? pair.zw : pair.xy;
}
// how much a tap counts, from how much of its disc is over this pixel (tapDisc: the disc is the tap's, its middle the
// tap, and this pixel is at minus offset in it; else this pixel's own is, and the tap is at offset in it), against the
// rings' (the ring's radius against the disc's) or the aperture image's (the picture at that place, its cat's eye and
// brighter rim as bokehShape's)
float tapCover(float2 offset, bool tapDisc, float2 eyeAxis, float size, float rims, float ringRadius)
{
    if (apertureInfo.x > 0.5f)
    {
        float2 q = tapDisc ? -offset : offset;
        float2 half_ = eyeAxis * size * 0.5f;
        float inside = apertureAt(q, size);
        if (swirl > 0.0f)
            inside = min(apertureAt(q + half_, size), apertureAt(q - half_, size));
        if (rims <= 0.0f)
            return inside;
        float farthest = max(length(q + half_), length(q - half_));
        float rim = saturate(farthest / max(size, 1.0f));
        rim *= rim;
        return inside * lerp(1.0f, 0.3f + 2.1f * rim * rim, rims);
    }
    return saturate((size - ringRadius) * 0.5f + 0.5f) * bokehShape(offset, eyeAxis, size, rims);
}
float4 lensGather(VS_OUTPUT input) : SV_Target
{
    float4 centre = halfSize.Load(int3(input.pos.xy, 0));
    float own = abs(centre.w);
    float search = max(own, tiles.Load(int3(int2(input.pos.xy) / 8, 0)));
    if (search < 1.5f)
        return float4(centre.rgb, 0.0f);

    // (rings about 2 half size pixels apart, at most 10: 440 taps, on a quarter of the pixels. The aperture image's taps
    // go through the same loops, 7 rings at most: 224 taps, each the next of the image's table from a place of this
    // pixel's own)
    bool image = apertureInfo.x > 0.5f;
    int rings = image ? (int)clamp(ceil(search / 2.5f), 3.0f, 7.0f) : (int)clamp(ceil(search / 4.0f), 2.0f, 10.0f);
    int tapIndex = image ? (int)(noise(input.pos.xy + 31.0f) * 256.0f) : 0;
    float jitter = noise(input.pos.xy) * 6.28318531f;
    float shift = noise(input.pos.yx + 17.0f) - 0.5f;
    bool nearCentre = centre.w < -1.0f;
    float3 back = centre.rgb;
    float backTotal = 1.0f;
    float3 front = 0.0f;
    float frontTotal = 0.0f;
    float3 behind = 0.0f;
    float behindTotal = 0.0f;
    float behindCover = 0.0f;
    float taps = 1.0f;
    float behindReach = own * 0.15f + 3.0f;
    // Swirl: towards the picture's edges a lens's barrel cuts into its aperture, so a blur's disc is what two discs
    // share, the second moved along the line from the picture's middle (a cat's eye lying across that line, which
    // is the swirl); as far as the blur's radius times this, and that much less of a whole disc (as much brighter)
    float2 fromMiddle = (input.uv - 0.5f) / pixel;
    float eyeShift = swirl * 1.7f * saturate(length(fromMiddle) / (0.4f * length(1.0f / pixel)));
    float2 eyeAxis = fromMiddle / max(length(fromMiddle), 0.001f) * eyeShift;
    float eyeArea = max(0.63661977f * (acos(eyeShift * 0.5f) - eyeShift * 0.5f * sqrt(1.0f - eyeShift * eyeShift * 0.25f)), 0.1f);
    [loop] for (int ringIndex = 1; ringIndex <= rings; ++ringIndex)
    {
        int count = ringIndex * 8;
        float ringRadius = search * (ringIndex + shift * 0.5f) / rings;
        [loop] for (int i = 0; i < count; ++i)
        {
            float angle = (i + 0.5f * (ringIndex & 1)) * 6.28318531f / count + jitter;
            float distance = ringRadius * apertureShape(angle);
            float2 offset = float2(cos(angle), sin(angle)) * distance;
            float tapRing = ringRadius;
            if (image)
            {
                // (a tap of the image: a light there has this pixel in its disc where the shape is, so the tap is at
                // minus that place from this pixel. None is turned, which would turn the shape)
                float2 place = apertureTap(tapIndex);
                tapIndex += 1;
                offset = -place * search;
                tapRing = length(place) * search;
            }
            float2 uv = input.uv + offset * bokehScale * pixel;
            // (its colour blended between the pixels about it, so a small light isn't missed between taps; its blur
            // the one pixel's: a blend of two blurs is neither)
            float4 tap = float4(halfSize.SampleLevel(clampSampler, uv, 0).rgb, halfSize.SampleLevel(pointSampler, uv, 0).w);
            float size = abs(tap.w);
            taps += 1.0f;
            // (against the ring's radius, not the tap's distance: the aperture's corners are its own)
            if (tap.w < centre.w - 1.0f && tap.w < -1.0f)
            {
                // (the taps are spread over the search's disc, its blur over its own: so many times a tap each)
                float covers = tapCover(offset, true, eyeAxis, size, 0.0f, tapRing) / eyeArea;
                float w = covers * min(search * search / max(size * size, 1.0f), 16.0f);
                front += tap.rgb * w;
                frontTotal += w;
            }
            else if (nearCentre && tap.w > centre.w + 1.0f)
            {
                float covers = tapCover(offset, false, eyeAxis, own, 0.0f, tapRing);
                float w = covers / (1.0f + ringRadius * ringRadius / (behindReach * behindReach));
                behind += tap.rgb * w;
                behindTotal += w;
                behindCover += covers;
            }
            else
            {
                if (tap.w > centre.w)
                    size = min(size, own * 2.0f);
                float covers = tapCover(offset, true, eyeAxis, size, nearCentre ? 0.0f : ring, tapRing);
                back += tap.rgb * covers;
                backTotal += covers;
            }
        }
    }
    float3 color = back / backTotal;
    if (behindTotal > 0.0f)
        color = lerp(behind / behindTotal, color, backTotal / (backTotal + behindCover));
    float alpha = saturate(frontTotal / taps);
    if (frontTotal > 0.0f)
        color = lerp(color, front / frontTotal, alpha);
    return float4(color, alpha);
}
#else
float4 lensGather(VS_OUTPUT input) : SV_Target
{
    float4 centre = halfSize.Load(int3(input.pos.xy, 0));
    float own = abs(centre.w);
    float search = max(own, tiles.Load(int3(int2(input.pos.xy) / 8, 0)));
    if (search < 1.5f)
        return float4(centre.rgb, 0.0f);

    // (rings about 2 half size pixels apart, at most 10: 440 taps, on a quarter of the pixels)
    int rings = (int)clamp(ceil(search / 4.0f), 2.0f, 10.0f);
    float jitter = noise(input.pos.xy) * 6.28318531f;
    float shift = noise(input.pos.yx + 17.0f) - 0.5f;
    bool nearCentre = centre.w < -1.0f;
    float3 back = centre.rgb;
    float backTotal = 1.0f;
    float3 front = 0.0f;
    float frontTotal = 0.0f;
    float3 behind = 0.0f;
    float behindTotal = 0.0f;
    float behindCover = 0.0f;
    float taps = 1.0f;
    float behindReach = own * 0.15f + 3.0f;
    // Swirl: towards the picture's edges a lens's barrel cuts into its aperture, so a blur's disc is what two discs
    // share, the second moved along the line from the picture's middle (a cat's eye lying across that line, which
    // is the swirl); as far as the blur's radius times this, and that much less of a whole disc (as much brighter)
    float2 fromMiddle = (input.uv - 0.5f) / pixel;
    float eyeShift = swirl * 1.7f * saturate(length(fromMiddle) / (0.4f * length(1.0f / pixel)));
    float2 eyeAxis = fromMiddle / max(length(fromMiddle), 0.001f) * eyeShift;
    float eyeArea = max(0.63661977f * (acos(eyeShift * 0.5f) - eyeShift * 0.5f * sqrt(1.0f - eyeShift * eyeShift * 0.25f)), 0.1f);
    [loop] for (int ringIndex = 1; ringIndex <= rings; ++ringIndex)
    {
        int count = ringIndex * 8;
        float ringRadius = search * (ringIndex + shift * 0.5f) / rings;
        [loop] for (int i = 0; i < count; ++i)
        {
            float angle = (i + 0.5f * (ringIndex & 1)) * 6.28318531f / count + jitter;
            float distance = ringRadius * apertureShape(angle);
            float2 uv = input.uv + float2(cos(angle), sin(angle)) * distance * bokehScale * pixel;
            // (its colour blended between the pixels about it, so a small light isn't missed between taps; its blur
            // the one pixel's: a blend of two blurs is neither)
            float4 tap = float4(halfSize.SampleLevel(clampSampler, uv, 0).rgb, halfSize.SampleLevel(pointSampler, uv, 0).w);
            float size = abs(tap.w);
            taps += 1.0f;
            float2 offset = float2(cos(angle), sin(angle)) * distance;
            // (against the ring's radius, not the tap's distance: the aperture's corners are its own)
            if (tap.w < centre.w - 1.0f && tap.w < -1.0f)
            {
                // (the taps are spread over the search's disc, its blur over its own: so many times a tap each)
                float covers = saturate((size - ringRadius) * 0.5f + 0.5f) * bokehShape(offset, eyeAxis, size, 0.0f) / eyeArea;
                float w = covers * min(search * search / max(size * size, 1.0f), 16.0f);
                front += tap.rgb * w;
                frontTotal += w;
            }
            else if (nearCentre && tap.w > centre.w + 1.0f)
            {
                float covers = saturate((own - ringRadius) * 0.5f + 0.5f) * bokehShape(offset, eyeAxis, own, 0.0f);
                float w = covers / (1.0f + ringRadius * ringRadius / (behindReach * behindReach));
                behind += tap.rgb * w;
                behindTotal += w;
                behindCover += covers;
            }
            else
            {
                if (tap.w > centre.w)
                    size = min(size, own * 2.0f);
                float covers = saturate((size - ringRadius) * 0.5f + 0.5f) *
                               bokehShape(offset, eyeAxis, size, nearCentre ? 0.0f : ring);
                back += tap.rgb * covers;
                backTotal += covers;
            }
        }
    }
    float3 color = back / backTotal;
    if (behindTotal > 0.0f)
        color = lerp(behind / behindTotal, color, backTotal / (backTotal + behindCover));
    float alpha = saturate(frontTotal / taps);
    if (frontTotal > 0.0f)
        color = lerp(color, front / frontTotal, alpha);
    return float4(color, alpha);
}
#endif

)"
                                                R"(float4 lensComposite(VS_OUTPUT input) : SV_Target
{
    float3 sharp = frame.SampleLevel(clampSampler, input.uv, 0).rgb;
    float centreDepth = sceneDepth(input.uv);
    float signedRadius = lensCoc(centreDepth, input.uv);
    float radius = abs(signedRadius);
    if (showFocus > 0.5f)
    {
        // green sharp, blue nearer, red farther, by how blurred
        float amount = saturate(radius / 6.0f);
        float3 tint = amount < 0.15f ? float3(0.2f, 1.0f, 0.2f)
                                     : (signedRadius < 0.0f ? float3(0.25f, 0.45f, 1.0f) : float3(1.0f, 0.3f, 0.2f));
        float grey = dot(sharp, float3(0.2126f, 0.7152f, 0.0722f));
        return float4(lerp(grey.xxx, tint * (0.35f + grey), 0.65f), 1.0f);
    }
    // The half size pixels about this one, each as much as its blur is this pixel's: the gathered colour, the colour
    // it was gathered from, and how much of a nearer blur is over it. A blurred pixel takes a wider, softer spread
    // of them (4 x 4, a tent), which smooths the gather's grain; a sharp one the nearest four. Those whose blur is
    // unlike this pixel's count next to nothing (a sharp thing's edge doesn't leak into the blur round it as a halo).
    float width_, height_;
    halfSize.GetDimensions(width_, height_);
    float2 at = input.uv * float2(width_, height_) - 0.5f;
    int2 base = int2(floor(at));
    float2 f = at - base;
    // (a far pixel has the fringe of something sharp taken off its blur, as much as the prepare pass took off the
    // far half size pixels about it, bilinear: the nearer ones are no part of it, or the sharp thing would be in the
    // ramp's rim. Its own blur, rawRadius, is for the discs)
    float rawRadius = radius;
    if (signedRadius > 1.5f)
    {
        int2 last = int2(width_, height_) - 1;
        float taken = 0.0f;
        float shown = 0.0f;
        [unroll] for (int k = 0; k < 4; ++k)
        {
            int2 o = int2(k & 1, k >> 1);
            float own = nearestBlur((float2(base + o) + 0.5f) / float2(width_, height_));
            if (own > 1.5f)
            {
                float after = max(preparedHalf.Load(int3(clamp(base + o, int2(0, 0), last), 0)).w, 0.0f);
                float weight = (o.x == 0 ? 1.0f - f.x : f.x) * (o.y == 0 ? 1.0f - f.y : f.y);
                taken += weight * (1.0f - saturate(after / own));
                shown += weight;
            }
        }
        if (shown > 0.0f)
            signedRadius *= 1.0f - taken / shown;
        radius = signedRadius;
    }
    bool wide = radius > 3.0f;
    float3 color = 0.0f;
    float3 prepared = 0.0f;
    float nearer = 0.0f;
    float total = 0.0f;
    float tolerance = 1.0f + 0.2f * radius;
    [unroll] for (int i = 0; i < 16; ++i)
    {
        int2 o = int2(i & 3, i >> 2) - 1;
        // (the tent: 1.5 half size pixels each way; the nearest four only, bilinear, for a sharp pixel)
        float2 away = abs(float2(o) - f);
        float spread = wide ? saturate(1.0f - away.x / 1.5f) * saturate(1.0f - away.y / 1.5f)
                            : saturate(1.0f - away.x) * saturate(1.0f - away.y);
        if (spread <= 0.0f)
            continue;
        int2 texel = clamp(base + o, int2(0, 0), int2(width_, height_) - 1);
        float4 before = preparedHalf.Load(int3(texel, 0));
        float4 gathered = halfSize.Load(int3(texel, 0));
        float unlike = max(abs(before.w - signedRadius) - tolerance, 0.0f);
        float w = spread * exp2(-unlike * 1.5f) + 0.00001f;
        color += gathered.rgb * w;
        prepared += before.rgb * w;
        nearer += gathered.a * w;
        total += w;
    }
    float3 gathered = color / total;
    if (bokehMode > 0.5f)
    {
        // the cinematic bokeh's discs, over what's gathered: none on what's sharp (its own blur is under the discs'
        // reach), and less under a nearer blur
        float3 discs = bokehLayer.SampleLevel(clampSampler, input.uv, 0).rgb;
        gathered += discs * saturate((rawRadius - 0.5f) / 2.0f) * (1.0f - saturate(nearer / total));
    }
    color = fromHdr(gathered);
    float3 preparedColor = fromHdr(prepared / total);
    // (a sharp pixel under a nearer blur: the gathered is its half size colour under that blur, so what the full
    // size has over the half size is put back under it; none of it as this pixel's own blur grows)
    float keep = (1.0f - saturate((radius - 0.5f) / 1.5f)) * (1.0f - nearer / total);
    return float4(color + (sharp - preparedColor) * keep, 1.0f);
}
)"
                                                R"(// The cinematic bokeh's discs: each far light the prepare pass took out of the gather (the spots of the half size
// pixels, in blocks of 2 x 2) is a quad of its blur's radius (a vertex shader for each, 6 to a block, off the picture
// where the block has no spot), added into a half size picture of its own: lights overlap brighter. The disc is round,
// or the aperture's blades, squeezed to a cat's eye by where the light is on the picture, brighter at its rim, with a
// soft or crisp edge and a chromatic aberration (red's copy moved out from the picture's middle and blue's in).
// Brighter as the light is, not as its disc is wide (a wide disc is dimmer, but only as its square root). What is
// sharper than the light, so in front of it, takes it no farther than twice its own blur.
struct DISC
{
    float4 pos : SV_POSITION;
    float2 local : TEXCOORD0;                  // across the quad, -1 to 1
    nointerpolation float4 color : TEXCOORD1;  // the light's colour, as bright as its disc is
    nointerpolation float4 info : TEXCOORD2;   // its radius (full size pixels), where it is (uv)
};
// the room a disc's quad has beyond its radius: its soft edge and the chromatic aberration's shift
float discMargin(float radius)
{
    return 2.0f + bokehEdge * radius * 0.3f + bokehFringe * radius * 0.12f;
}
// how far a point is from a disc's middle, the disc a cat's eye: the farther of two discs' (see Swirl)
float discFar(float2 p, float2 eye)
{
    return max(length(p + eye), length(p - eye));
}
DISC discVs(uint id : SV_VertexID)
{
    DISC output;
    output.pos = float4(2.0f, 2.0f, 2.0f, 1.0f);
    output.local = 0.0f;
    output.color = 0.0f;
    output.info = 0.0f;
    float width_, height_;
    excessLayer.GetDimensions(width_, height_);
    uint across = ((uint)width_ + 1u) / 2u;
    uint block = id / 6u;
    uint corner = id - block * 6u;
    int2 first = int2((int)(block % across), (int)(block / across)) * 2;
    float3 light = 0.0f;
    float blur = 0.0f;
    float weight = 0.0f;
    float2 at = 0.0f;
    [unroll] for (int i = 0; i < 4; ++i)
    {
        int2 texel = first + int2(i & 1, i >> 1);
        float4 spot = excessLayer.Load(int3(texel, 0));
        float w = spot.r + spot.g + spot.b;
        light += spot.rgb;
        blur += spot.a * w;
        at += (float2(texel) + 0.5f) * w;
        weight += w;
    }
    if (weight < 0.01f)
        return output;
    float radius = blur / weight;
    if (radius < 1.0f)
        return output;
    float2 where_ = at / weight / float2(width_, height_);
    float margin = discMargin(radius);
    float2 extent = (radius + margin) * bokehScale * pixel;
    float x = (corner == 1u || corner >= 4u) ? 1.0f : -1.0f;
    float y = (corner == 2u || corner == 3u || corner == 5u) ? 1.0f : -1.0f;
    float2 corner_uv = where_ + float2(x, y) * extent;
    float dim = rsqrt(max(radius * pixel.y / 0.015f, 1.0f));
    output.pos = float4(corner_uv.x * 2.0f - 1.0f, 1.0f - corner_uv.y * 2.0f, 0.0f, 1.0f);
    output.local = float2(x, y);
    output.color = float4(light * (0.5f * bokehIntensity * dim), 0.0f);
    output.info = float4(radius, where_, 0.0f);
    return output;
}
#ifdef IRIS_LENS_EXTRAS
// the aperture image's light at p (pixels from a disc's middle) of a disc of this radius, through a cat's eye: the two
// copies of it, each moved by the eye, share what lets light through (lod: the mip, for a soft edge)
float apertureDisc(float2 p, float2 eye, float radius, float lod)
{
    return min(apertureImage.SampleLevel(clampSampler, 0.5f + 0.5f * (p + eye) / radius, lod),
               apertureImage.SampleLevel(clampSampler, 0.5f + 0.5f * (p - eye) / radius, lod));
}
float4 discPs(DISC input) : SV_Target
{
    float radius = input.info.x;
    float2 p = input.local * (radius + discMargin(radius));
    float far_ = length(p);
    float edge = max(1.5f, bokehEdge * radius * 0.5f);
    // (Swirl's cat's eye, from where the light is: two discs, each moved half the way off along the line from the
    // picture's middle, share the disc)
    float2 fromMiddle = (input.info.yz - 0.5f) / pixel;
    float2 outward = fromMiddle / max(length(fromMiddle), 0.001f);
    float towardsEdge = saturate(length(fromMiddle) / (0.4f * length(1.0f / pixel)));
    float2 eye = outward * (swirl * 1.7f * towardsEdge) * radius * 0.5f;
    // (the chromatic aberration, a lens's: red's disc moved out from the picture's middle and blue's in, green's
    // where it is, by a part of the disc's size that grows towards the picture's edges; a light is what its colours
    // reach, so one side of it is edged red and the other blue)
    float2 split = outward * (bokehFringe * radius * 0.12f * (0.3f + 0.7f * towardsEdge));
    float3 farthest = float3(discFar(p - split, eye), discFar(p, eye), discFar(p + split, eye));
    float3 inside;
    if (apertureInfo.x > 0.5f)
    {
        // (the aperture image's shape: the picture through the cat's eye's two copies, for each colour's place, a smaller
        // mip as the edge is softer)
        float lod = clamp(log2(max(64.0f * edge / max(radius, 1.0f), 1.0f)), 0.0f, 6.0f);
        inside = float3(apertureDisc(p - split, eye, radius, lod), apertureDisc(p, eye, radius, lod),
                        apertureDisc(p + split, eye, radius, lod));
    }
    else
    {
        float3 reach = radius * float3(apertureShape(atan2(p.y - split.y, p.x - split.x)), apertureShape(atan2(p.y, p.x)),
                                       apertureShape(atan2(p.y + split.y, p.x + split.x)));
        inside = saturate((reach - farthest) / edge + 0.5f);
    }
    float rim = saturate(farthest.y / max(radius, 1.0f));
    rim *= rim;
    float rims = lerp(1.0f, 0.3f + 2.1f * rim * rim, ring);
    // (the half size pixel here: sharper than the light, so nearer, it takes the disc no farther than twice its blur)
    float halfWidth, halfHeight;
    preparedHalf.GetDimensions(halfWidth, halfHeight);
    float own = abs(nearestBlur((input.pos.xy + 0.5f) / float2(halfWidth, halfHeight)));
    float seen = saturate((own * 2.0f + 1.5f - far_) * 0.5f + 0.5f);
    return float4(input.color.rgb * inside * rims * seen, 1.0f);
}
#else
float4 discPs(DISC input) : SV_Target
{
    float radius = input.info.x;
    float2 p = input.local * (radius + discMargin(radius));
    float far_ = length(p);
    float edge = max(1.5f, bokehEdge * radius * 0.5f);
    // (Swirl's cat's eye, from where the light is: two discs, each moved half the way off along the line from the
    // picture's middle, share the disc)
    float2 fromMiddle = (input.info.yz - 0.5f) / pixel;
    float2 outward = fromMiddle / max(length(fromMiddle), 0.001f);
    float towardsEdge = saturate(length(fromMiddle) / (0.4f * length(1.0f / pixel)));
    float2 eye = outward * (swirl * 1.7f * towardsEdge) * radius * 0.5f;
    // (the chromatic aberration, a lens's: red's disc moved out from the picture's middle and blue's in, green's
    // where it is, by a part of the disc's size that grows towards the picture's edges; a light is what its colours
    // reach, so one side of it is edged red and the other blue)
    float2 split = outward * (bokehFringe * radius * 0.12f * (0.3f + 0.7f * towardsEdge));
    float3 farthest = float3(discFar(p - split, eye), discFar(p, eye), discFar(p + split, eye));
    float3 reach = radius * float3(apertureShape(atan2(p.y - split.y, p.x - split.x)), apertureShape(atan2(p.y, p.x)),
                                   apertureShape(atan2(p.y + split.y, p.x + split.x)));
    float3 inside = saturate((reach - farthest) / edge + 0.5f);
    float rim = saturate(farthest.y / max(radius, 1.0f));
    rim *= rim;
    float rims = lerp(1.0f, 0.3f + 2.1f * rim * rim, ring);
    // (the half size pixel here: sharper than the light, so nearer, it takes the disc no farther than twice its blur)
    float halfWidth, halfHeight;
    preparedHalf.GetDimensions(halfWidth, halfHeight);
    float own = abs(nearestBlur((input.pos.xy + 0.5f) / float2(halfWidth, halfHeight)));
    float seen = saturate((own * 2.0f + 1.5f - far_) * 0.5f + 0.5f);
    return float4(input.color.rgb * inside * rims * seen, 1.0f);
}
#endif
// A multi-pass capture's Depth pass: white near, black at focus (the pass's distance) and beyond, black where nothing is
float4 depthPass(VS_OUTPUT input) : SV_Target
{
    float d = sceneDepth(input.uv);
    float g = d >= 900000.0f ? 0.0f : 1.0f - saturate(d / max(focus, 1.0f));
    return float4(g, g, g, 1.0f);
}
// Its players' pass: the frame where something is drawn in the depth buffer (the world isn't, see the game's), green
// where nothing is
float4 greenPass(VS_OUTPUT input) : SV_Target
{
    float z = hardwareDepth.SampleLevel(pointSampler, input.uv, 0);
    bool nothing = depthMode < 1.5f ? z >= 1.0f : z <= 0.0f;
    if (direction.x < 0.0f)
        return nothing ? float4(0, 0, 0, 1) : float4(1, 1, 1, 1);
    // (the screen's colour: in pin and followPoint, which this pass has no other use for)
    return nothing ? float4(pin, followPoint, 1.0f) : float4(frame.SampleLevel(pointSampler, input.uv, 0).rgb, 1.0f);
}
// Its matte: white where something is drawn in the depth buffer, black where nothing is (a capture rendered larger than
// its output makes the edges soft, by the area each output pixel covers)
float4 mattePass(VS_OUTPUT input) : SV_Target
{
    // (the depth buffer holds only whole pixels, drawn or not: each pixel's coverage is taken from its own and the
    // eight around it, the nearer weighing more, a one pixel tent, so an edge is a soft step and not a stair)
    float covered = 0.0f;
    float total = 0.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float w = (x == 0 ? 2.0f : 1.0f) * (y == 0 ? 2.0f : 1.0f);
            float z = hardwareDepth.SampleLevel(pointSampler, input.uv + float2(x, y) * pixel, 0);
            bool nothing = depthMode < 1.5f ? z >= 1.0f : z <= 0.0f;
            covered += nothing ? 0.0f : w;
            total += w;
        }
    }
    float g = covered / total;
    return float4(g, g, g, 1.0f);
}
// An image plane (a picture of the user's own standing in the world): for each pixel, where the line of sight
// through it meets the plane; the picture there if that is within it and nothing of the scene is in front
cbuffer Plane : register(b1)
{
    float4 planeEye;      // the camera's place
    float4 planeForward;  // and its axes
    float4 planeRight;
    float4 planeUp;
    float4 planeLens;     // tan of half the view's width and height; z: whether the scene's depth is known; w: reach
    float4 planeCentre;
    float4 planeU;        // from its centre to its right edge, and to its top
    float4 planeV;
    float4 planeLook;     // how much of it shows, how bright; z: wrapped on the scene; w: how much of its light
};
Texture2D planeImage : register(t7);
float4 planePass(VS_OUTPUT input) : SV_Target
{
    float2 across = float2(input.uv.x * 2.0f - 1.0f, 1.0f - input.uv.y * 2.0f);
    // (one unit along the view: how far along the line is then how deep it is)
    float3 ray = planeForward.xyz + planeRight.xyz * across.x * planeLens.x + planeUp.xyz * across.y * planeLens.y;
    float3 normal = normalize(cross(planeU.xyz, planeV.xyz));
    float uu = max(dot(planeU.xyz, planeU.xyz), 0.000001f);
    float vv = max(dot(planeV.xyz, planeV.xyz), 0.000001f);
    // where the line of sight meets the flat picture
    float facing = dot(ray, normal);
    float along = dot(planeCentre.xyz - planeEye.xyz, normal) / (abs(facing) < 0.0000001f ? 0.0000001f : facing);
    float3 onFlat = planeEye.xyz + ray * along - planeCentre.xyz;
    float2 flatUv = float2(dot(onFlat, planeU.xyz) / uu, dot(onFlat, planeV.xyz) / vv);
    float depthHere = planeLens.z > 0.5f ? sceneDepth(input.uv) : 1000000.0f;
    // wrapped: where what is drawn there is, seen along the picture's facing (within its reach of the picture)
    float3 onScene = planeEye.xyz + ray * depthHere - planeCentre.xyz;
    float2 wrapUv = float2(dot(onScene, planeU.xyz) / uu, dot(onScene, planeV.xyz) / vv);
    bool wraps = planeLook.z > 0.5f;
    float2 uv = wraps ? wrapUv : flatUv;
    // (how fine the picture is read by the flat one's, which has no jumps at the scene's edges)
    float2 texel = float2(flatUv.x * 0.5f, -flatUv.y * 0.5f);
    float4 color = planeImage.SampleGrad(clampSampler, float2(uv.x * 0.5f + 0.5f, 0.5f - uv.y * 0.5f), ddx(texel),
                                         ddy(texel));
    clip(1.0f - abs(uv.x));
    clip(1.0f - abs(uv.y));
    if (wraps)
    {
        clip(planeLens.z - 0.5f);
        clip(900000.0f - depthHere);
        clip(planeLens.w - abs(dot(onScene, normal)));
    }
    else
    {
        clip(along - 1.0f);
        clip(depthHere * 1.003f + 0.75f - along);
    }
    // the scene's light: how bright what it lies on is there (its shadows, its folds), against a surface in daylight
    float shade = 1.0f;
    if (wraps && planeLook.w > 0.0f)
    {
        float under = dot(frame.SampleLevel(clampSampler, input.uv, 0).rgb, float3(0.299f, 0.587f, 0.114f));
        shade = lerp(1.0f, clamp(under / 0.42f, 0.0f, 2.5f), planeLook.w);
    }
    return float4(color.rgb * planeLook.y * shade, color.a * planeLook.x);
}
// The Retro look's picture: in squares focus of the screen's pixels wide, each the frame at its middle
float4 retroPass(VS_OUTPUT input) : SV_Target
{
    float2 block = pixel * max(focus, 1.0f);
    float2 uv = (floor(input.uv / block) + 0.5f) * block;
    return float4(frame.SampleLevel(pointSampler, uv, 0).rgb, 1.0f);
}
// Its Wireframe pass: the game's lines (white on black) in a colour of their own on another (in pin and followPoint,
// and in focus, focalLength and fNumber), by how bright the frame is
float4 wirePass(VS_OUTPUT input) : SV_Target
{
    float3 drawn = frame.SampleLevel(pointSampler, input.uv, 0).rgb;
    float amount = saturate(max(drawn.r, max(drawn.g, drawn.b)));
    return float4(lerp(float3(focus, focalLength, fNumber), float3(pin, followPoint), amount), 1.0f);
}
)"
                                                R"(// Its Normal pass: which way what's drawn faces the camera, from the depth buffer (X right red, Y up green, towards
// the camera blue, each -1 to 1 as 0 to 1), black where nothing is; direction holds the view's half angle tangents
float3 viewPosition(float2 uv)
{
    float d = sceneDepth(uv);
    return float3((uv.x * 2.0f - 1.0f) * direction.x * d, (1.0f - uv.y * 2.0f) * direction.y * d, d);
}
float3 normalColour(float2 uv)
{
    float d = sceneDepth(uv);
    if (d >= 900000.0f)
        return float3(0.0f, 0.0f, 0.0f);
    float3 p = viewPosition(uv);
    // (each way, the nearer neighbour's side: an edge's other side would bend it)
    float3 right = viewPosition(uv + float2(pixel.x, 0.0f)) - p;
    float3 left = p - viewPosition(uv - float2(pixel.x, 0.0f));
    float3 down = viewPosition(uv + float2(0.0f, pixel.y)) - p;
    float3 up = p - viewPosition(uv - float2(0.0f, pixel.y));
    float3 dx = abs(right.z) < abs(left.z) ? right : left;
    float3 dy = abs(down.z) < abs(up.z) ? down : up;
    float3 n = cross(dx, dy);
    float len = length(n);
    n = len > 0.0f ? n / len : float3(0.0f, 0.0f, -1.0f);
    return float3(n.x * 0.5f + 0.5f, n.y * 0.5f + 0.5f, -n.z * 0.5f + 0.5f);
}
float4 normalPass(VS_OUTPUT input) : SV_Target
{
    return float4(normalColour(input.uv), 1.0f);
}
// The same two streams for a capture's float EXR files: drawn into a 32 bit float target, so nothing is rounded to 8
// bits. The depth is the distance along the view in the game's units, 1000000 where nothing is drawn.
float4 depthDataPass(VS_OUTPUT input) : SV_Target
{
    float d = sceneDepth(input.uv);
    return float4(d, d, d, 1.0f);
}
float4 normalDataPass(VS_OUTPUT input) : SV_Target
{
    return float4(normalColour(input.uv), 1.0f);
}
// A multisampled depth buffer's nearest sample of each pixel (1 far, or 0 far in a reversed one: depthMode 2), written to
// a single sample texture for what reads the depth buffer
Texture2DMS<float> multisampledDepth : register(t6);
float4 depthResolvePass(VS_OUTPUT input) : SV_Target
{
    uint width, height, samples;
    multisampledDepth.GetDimensions(width, height, samples);
    int2 texel = min(int2(input.uv * float2(width, height)), int2(width, height) - 1);
    float z = multisampledDepth.Load(texel, 0);
    for (uint i = 1; i < samples; ++i)
    {
        float other = multisampledDepth.Load(texel, i);
        z = depthMode > 1.5f ? max(z, other) : min(z, other);
    }
    return float4(z, 0.0f, 0.0f, 1.0f);
}
// The effects alone: what they drew into their own layer (DrawParticles), over the screen's colour (in pin and
// followPoint, as the players' green is), or as their alpha. A glow is added, with no alpha of its own: where it is
// bright it is there
Texture2D<float4> effectsLayer : register(t8);
float effectsAlpha(float4 layer)
{
    return saturate(max(layer.a, max(layer.r, max(layer.g, layer.b))));
}
float4 effectsPass(VS_OUTPUT input) : SV_Target
{
    float4 layer = effectsLayer.SampleLevel(pointSampler, input.uv, 0);
    float a = effectsAlpha(layer);
    return float4(saturate(layer.rgb) + float3(pin, followPoint) * (1.0f - a), 1.0f);
}
float4 effectsMattePass(VS_OUTPUT input) : SV_Target
{
    float a = effectsAlpha(effectsLayer.SampleLevel(pointSampler, input.uv, 0));
    return float4(a, a, a, 1.0f);
}
// The layer laid over a stream's own picture (blended as premultiplied): a Green screen's effects over its green,
// a Matte's as white
float4 effectsOverPass(VS_OUTPUT input) : SV_Target
{
    float4 layer = effectsLayer.SampleLevel(pointSampler, input.uv, 0);
    return float4(saturate(layer.rgb), effectsAlpha(layer));
}
float4 effectsMatteOverPass(VS_OUTPUT input) : SV_Target
{
    float a = effectsAlpha(effectsLayer.SampleLevel(pointSampler, input.uv, 0));
    return float4(a, a, a, a);
}
)";

        struct BlurConstants
        {
            float direction[2];
            float center[2];
            float strength;
            float clearRadius;
            float type;
            float aspect;
            float focus;
            float cocScale;
            float maxRadius;
            float blades;
            float highlights;
            float showFocus;
            float pixel[2];
            float point[2];
            float followPoint;
            float focalLength;
            float fNumber;
            float follow;
            float depthMode;
            float zNear;
            float swirl;
            float ring;
            float bokehScale[2];
            float focus2;
            float bokehMode;
            float bokehIntensity;
            float bokehEdge;
            float bokehFringe;
            float autoFocus;
            float autoArea;
            float autoSize;
            float autoSeconds;
            float autoCut;
            float autoRack;
            float autoPeople;
            float autoAnchors[16][4];
            // the lens's tilt shift and split diopter (Components::LensBand: the shader's tiltBlurAt and diopterAt do
            // what it does), and the aperture image's taps, two to a register (x0 y0 x1 y1)
            float tiltLine[4];
            float tiltInfo[4];
            float diopterLine[4];
            float diopterInfo[4];
            float apertureInfo[4];
            float apertureTable[Components::ApertureSamples::TAPS / 2][4];
        };
        static_assert(sizeof(BlurConstants) % 16 == 0);
        static_assert(Components::ApertureSamples::TAPS == 256, "the HLSL's apertureTable and its mask");
        static_assert(sizeof(BlurConstants) == (26 + 5 + 128) * 16,
                      "the HLSL's cbuffer: 10 registers, the 16 anchors, 5 for the tilt shift, split diopter and aperture "
                      "image, and the aperture's 128 of taps");

        // the shader's source, its two halves joined (once)
        const std::string& BlurShaderSource()
        {
            static const std::string source = std::string(SCREEN_BLUR_SHADER_A, sizeof(SCREEN_BLUR_SHADER_A) - 1) +
                                              std::string(SCREEN_BLUR_SHADER_B, sizeof(SCREEN_BLUR_SHADER_B) - 1);
            return source;
        }

        // The lens blur was made before the extras (the tilt shift, the split diopter and the aperture image) didn't
        // compile: it is made again, all of it, without them
        std::atomic<bool> lensExtrasRebuild = false;

        bool CompileBlurShader(const char* entry, const char* target, ID3DBlob*& code)
        {
            const auto& source = BlurShaderSource();
            ID3DBlob* errors = nullptr;
            const auto refusals = compileRefusals.load();
            const auto faults = compilerFaults.load();
            HRESULT result = E_FAIL;
            if (!lensExtrasFailed)
            {
                // (the shader has the lens's tilt shift, split diopter and aperture image where this is defined)
                const D3D_SHADER_MACRO extras[] = {{"IRIS_LENS_EXTRAS", "1"}, {nullptr, nullptr}};
                result = GuardedCompile(source.data(), source.size(), "ScreenBlur", extras, nullptr, entry, target,
                                        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
                // (not one left alone for want of memory, or faulted: the shader itself didn't compile, which the
                // extras may be why. The lens goes on without them, as it was before them)
                if (FAILED(result) && compileRefusals == refusals && compilerFaults == faults)
                {
                    LOG_ERROR("Couldn't compile the screen blur's {} with the lens's tilt shift, split diopter and "
                              "aperture image ({}): the lens is made without them from now on",
                              entry, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
                    lensExtrasFailed = true;
                    lensExtrasRebuild = true;
                    ToastMemory("T6Iris couldn't prepare the lens's tilt shift, split diopter and aperture image: the "
                                "rest of the lens blur works (the log says why)");
                }
            }
            if (lensExtrasFailed)
            {
                SafeRelease(errors);
                result = GuardedCompile(source.data(), source.size(), "ScreenBlur", nullptr, nullptr, entry, target,
                                        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
            }
            // (one left alone for want of memory was said so already)
            if (FAILED(result) && compileRefusals == refusals)
                LOG_ERROR("Couldn't compile the screen blur's {} ({})", entry,
                          errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
            SafeRelease(errors);
            return SUCCEEDED(result);
        }

        bool MakeScreenBlur()
        {
            // (one left for want of memory is made again from nothing in a while: what it made then was let go)
            if (blurShadersTried && !blurPixelShader && blurRetryAt && GetTickCount64() >= blurRetryAt)
            {
                blurRetryAt = 0;
                blurShadersTried = false;
            }
            if (std::exchange(blurShadersTried, true))
                return blurPixelShader != nullptr;
            const auto refusalsBefore = compileRefusals.load();
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* pixelCode = nullptr;
            ID3DBlob* lensCode = nullptr;
            bool made = CompileBlurShader("vs", "vs_4_0", vertexCode) && CompileBlurShader("ps", "ps_4_0", pixelCode);
            // (the lens without its own: the others still work)
            ID3DBlob* prepareCode = nullptr;
            ID3DBlob* gatherCode = nullptr;
            ID3DBlob* tileMaxCode = nullptr;
            ID3DBlob* tileDilateCode = nullptr;
            if (made)
            {
                const bool compiled = CompileBlurShader("lensComposite", "ps_4_0", lensCode) &&
                                      CompileBlurShader("lensPrepare", "ps_4_0", prepareCode) &&
                                      CompileBlurShader("lensGather", "ps_4_0", gatherCode) &&
                                      CompileBlurShader("lensTileMax", "ps_4_0", tileMaxCode) &&
                                      CompileBlurShader("lensTileDilate", "ps_4_0", tileDilateCode);
                if (!compiled ||
                    FAILED(device->CreatePixelShader(lensCode->GetBufferPointer(), lensCode->GetBufferSize(), nullptr,
                                                     &lensPixelShader)) ||
                    FAILED(device->CreatePixelShader(prepareCode->GetBufferPointer(), prepareCode->GetBufferSize(),
                                                     nullptr, &lensPrepareShader)) ||
                    FAILED(device->CreatePixelShader(gatherCode->GetBufferPointer(), gatherCode->GetBufferSize(),
                                                     nullptr, &lensGatherShader)) ||
                    FAILED(device->CreatePixelShader(tileMaxCode->GetBufferPointer(), tileMaxCode->GetBufferSize(),
                                                     nullptr, &lensTileMaxShader)) ||
                    FAILED(device->CreatePixelShader(tileDilateCode->GetBufferPointer(),
                                                     tileDilateCode->GetBufferSize(), nullptr, &lensTileDilateShader)))
                {
                    LOG_ERROR("Couldn't make the lens blur's pixel shaders");
                    SafeRelease(lensPixelShader);
                }
            }
            SafeRelease(lensCode);
            SafeRelease(prepareCode);
            SafeRelease(gatherCode);
            SafeRelease(tileMaxCode);
            SafeRelease(tileDilateCode);
            // (Follow Pin's smoothing: without it the lens focuses on its Focus Distance only)
            ID3DBlob* stepCode = nullptr;
            if (made && CompileBlurShader("focusStep", "ps_4_0", stepCode))
            {
                bool focusMade = SUCCEEDED(device->CreatePixelShader(
                    stepCode->GetBufferPointer(), stepCode->GetBufferSize(), nullptr, &focusStepShader));
                D3D11_TEXTURE2D_DESC focusDesc{};
                focusDesc.Width = focusDesc.Height = 1;
                focusDesc.MipLevels = focusDesc.ArraySize = 1;
                focusDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                focusDesc.SampleDesc.Count = 1;
                focusDesc.Usage = D3D11_USAGE_DEFAULT;
                focusDesc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                for (int i = 0; i < 2 && focusMade; ++i)
                    focusMade = SUCCEEDED(device->CreateTexture2D(&focusDesc, nullptr, &focusTextures[i])) &&
                                SUCCEEDED(device->CreateRenderTargetView(focusTextures[i], nullptr, &focusTargets[i])) &&
                                SUCCEEDED(device->CreateShaderResourceView(focusTextures[i], nullptr, &focusViews[i]));
                if (!focusMade)
                {
                    LOG_ERROR("Couldn't make Follow Pin's focus; the lens focuses at its distance");
                    SafeRelease(focusStepShader);
                }
            }
            SafeRelease(stepCode);
            // the probe of the depth, and a sampler for depth (a blend of two depths is neither)
            ID3DBlob* probeCode = nullptr;
            if (made && CompileBlurShader("probe", "ps_4_0", probeCode))
            {
                D3D11_TEXTURE2D_DESC probeDesc{};
                probeDesc.Width = DEPTH_SAMPLES;
                probeDesc.Height = 1;
                probeDesc.MipLevels = probeDesc.ArraySize = 1;
                probeDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                probeDesc.SampleDesc.Count = 1;
                probeDesc.Usage = D3D11_USAGE_DEFAULT;
                probeDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
                D3D11_TEXTURE2D_DESC stagingDesc = probeDesc;
                stagingDesc.Usage = D3D11_USAGE_STAGING;
                stagingDesc.BindFlags = 0;
                stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                if (FAILED(device->CreatePixelShader(probeCode->GetBufferPointer(), probeCode->GetBufferSize(), nullptr,
                                                     &probeShader)) ||
                    FAILED(device->CreateTexture2D(&probeDesc, nullptr, &probeTexture)) ||
                    FAILED(device->CreateRenderTargetView(probeTexture, nullptr, &probeTarget)) ||
                    FAILED(device->CreateTexture2D(&stagingDesc, nullptr, &probeStaging)))
                {
                    LOG_ERROR("Couldn't make the lens's depth probe");
                    SafeRelease(probeShader);
                }
            }
            SafeRelease(probeCode);
            D3D11_SAMPLER_DESC pointDesc{};
            pointDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            pointDesc.AddressU = pointDesc.AddressV = pointDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            pointDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
            pointDesc.MaxLOD = D3D11_FLOAT32_MAX;
            made = made && SUCCEEDED(device->CreateSamplerState(&pointDesc, &pointSampler));
            made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(),
                                                                vertexCode->GetBufferSize(), nullptr,
                                                                &blurVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(),
                                                               nullptr, &blurPixelShader));
            SafeRelease(vertexCode);
            SafeRelease(pixelCode);

            D3D11_BUFFER_DESC constantsDesc{};
            constantsDesc.ByteWidth = sizeof(BlurConstants);
            constantsDesc.Usage = D3D11_USAGE_DYNAMIC;
            constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            constantsDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &blurConstants));

            D3D11_SAMPLER_DESC samplerDesc{};
            samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
            samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
            made = made && SUCCEEDED(device->CreateSamplerState(&samplerDesc, &blurSampler));

            D3D11_RASTERIZER_DESC rasterizerDesc{};
            rasterizerDesc.FillMode = D3D11_FILL_SOLID;
            rasterizerDesc.CullMode = D3D11_CULL_NONE;
            rasterizerDesc.DepthClipEnable = TRUE;
            made = made && SUCCEEDED(device->CreateRasterizerState(&rasterizerDesc, &blurRasterizer));

            D3D11_DEPTH_STENCIL_DESC depthDesc{};
            depthDesc.DepthEnable = FALSE;
            depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
            made = made && SUCCEEDED(device->CreateDepthStencilState(&depthDesc, &blurDepthState));

            if (!made)
            {
                const bool leftAlone = compileRefusals != refusalsBefore;
                LOG_ERROR("Couldn't make the screen blur; {}",
                          leftAlone ? "it is tried again in a moment" : "it isn't drawn");
                ReleaseScreenBlur();
                blurShadersTried = true;
                if (leftAlone)
                    blurRetryAt = GetTickCount64() + COMPILE_RETRY_MS;
            }
            return made;
        }

        // the lens's half size textures, made again when the frame's size changed
        bool MakeLensHalfSize(UINT width, UINT height)
        {
            const UINT halfWidth = std::max(width / 2, 1u), halfHeight = std::max(height / 2, 1u);
            if (lensHalfViews[0] && lensHalfWidth == halfWidth && lensHalfHeight == halfHeight)
                return true;
            for (int i = 0; i < 2; ++i)
            {
                SafeRelease(lensHalfViews[i]);
                SafeRelease(lensHalfTargets[i]);
                SafeRelease(lensHalfTextures[i]);
            }
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = halfWidth;
            desc.Height = halfHeight;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            for (int i = 0; i < 2; ++i)
            {
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &lensHalfTextures[i])) ||
                    FAILED(device->CreateRenderTargetView(lensHalfTextures[i], nullptr, &lensHalfTargets[i])) ||
                    FAILED(device->CreateShaderResourceView(lensHalfTextures[i], nullptr, &lensHalfViews[i])))
                {
                    LOG_ERROR("Couldn't make the lens blur's {}x{} textures", halfWidth, halfHeight);
                    SafeRelease(lensHalfViews[0]);
                    return false;
                }
            }
            const UINT tileWidth = (halfWidth + 7) / 8, tileHeight = (halfHeight + 7) / 8;
            for (int i = 0; i < 2; ++i)
            {
                SafeRelease(lensTileViews[i]);
                SafeRelease(lensTileTargets[i]);
                SafeRelease(lensTileTextures[i]);
            }
            D3D11_TEXTURE2D_DESC tileDesc = desc;
            tileDesc.Width = tileWidth;
            tileDesc.Height = tileHeight;
            tileDesc.Format = DXGI_FORMAT_R16_FLOAT;
            for (int i = 0; i < 2; ++i)
            {
                if (FAILED(device->CreateTexture2D(&tileDesc, nullptr, &lensTileTextures[i])) ||
                    FAILED(device->CreateRenderTargetView(lensTileTextures[i], nullptr, &lensTileTargets[i])) ||
                    FAILED(device->CreateShaderResourceView(lensTileTextures[i], nullptr, &lensTileViews[i])))
                {
                    LOG_ERROR("Couldn't make the lens blur's {}x{} tiles", tileWidth, tileHeight);
                    SafeRelease(lensHalfViews[0]);
                    return false;
                }
            }
            lensTileWidth = tileWidth;
            lensTileHeight = tileHeight;
            lensHalfWidth = halfWidth;
            lensHalfHeight = halfHeight;
            return true;
        }

        // the cinematic bokeh's shaders and blend, made when it's first used (the plain lens when they can't be made;
        // tried again in a while if the compiler was refused for want of memory)
        bool MakeCinematic()
        {
            if (lensPrepareCinematicShader && bokehVertexShader && bokehPixelShader && bokehBlend)
                return true;
            if (bokehShadersTried && !(bokehRetryAt && GetTickCount64() >= bokehRetryAt))
                return false;
            bokehShadersTried = true;
            bokehRetryAt = 0;
            const auto refusalsBefore = compileRefusals.load();
            ID3DBlob* prepareCode = nullptr;
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* pixelCode = nullptr;
            bool made = CompileBlurShader("lensPrepareCinematic", "ps_4_0", prepareCode) &&
                        CompileBlurShader("discVs", "vs_4_0", vertexCode) &&
                        CompileBlurShader("discPs", "ps_4_0", pixelCode);
            made = made && SUCCEEDED(device->CreatePixelShader(prepareCode->GetBufferPointer(),
                                                               prepareCode->GetBufferSize(), nullptr,
                                                               &lensPrepareCinematicShader));
            made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(),
                                                                vertexCode->GetBufferSize(), nullptr,
                                                                &bokehVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(),
                                                               nullptr, &bokehPixelShader));
            // (the discs added: where they overlap they're brighter)
            D3D11_BLEND_DESC blendDesc{};
            blendDesc.RenderTarget[0].BlendEnable = TRUE;
            blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
            blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
            blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
            blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
            blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            made = made && SUCCEEDED(device->CreateBlendState(&blendDesc, &bokehBlend));
            SafeRelease(prepareCode);
            SafeRelease(vertexCode);
            SafeRelease(pixelCode);
            if (!made)
            {
                const bool leftAlone = compileRefusals != refusalsBefore;
                LOG_ERROR("Couldn't make the cinematic bokeh; the lens is drawn without it{}",
                          leftAlone ? ", and it is tried again in a moment" : "");
                SafeRelease(lensPrepareCinematicShader);
                SafeRelease(bokehVertexShader);
                SafeRelease(bokehPixelShader);
                SafeRelease(bokehBlend);
                if (leftAlone)
                    bokehRetryAt = GetTickCount64() + COMPILE_RETRY_MS;
            }
            return made;
        }

        // Auto focus's step shader, made when it's first used (Follow Pin on the pin if it can't be made; tried again in a
        // while if the compiler was refused for want of memory)
        bool MakeAutoFocus()
        {
            if (autoFocusStepShader)
                return true;
            if (autoFocusTried && !(autoFocusRetryAt && GetTickCount64() >= autoFocusRetryAt))
                return false;
            autoFocusTried = true;
            autoFocusRetryAt = 0;
            const auto refusalsBefore = compileRefusals.load();
            ID3DBlob* code = nullptr;
            const bool made = CompileBlurShader("autoFocusStep", "ps_4_0", code) &&
                              SUCCEEDED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(),
                                                                  nullptr, &autoFocusStepShader));
            SafeRelease(code);
            if (made)
            {
                // (what it found, for the editor to show: without it Auto still focuses)
                D3D11_TEXTURE2D_DESC infoDesc{};
                infoDesc.Width = infoDesc.Height = 1;
                infoDesc.MipLevels = infoDesc.ArraySize = 1;
                infoDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                infoDesc.SampleDesc.Count = 1;
                infoDesc.Usage = D3D11_USAGE_DEFAULT;
                infoDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
                D3D11_TEXTURE2D_DESC infoStagingDesc = infoDesc;
                infoStagingDesc.Usage = D3D11_USAGE_STAGING;
                infoStagingDesc.BindFlags = 0;
                infoStagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                if (FAILED(device->CreateTexture2D(&infoDesc, nullptr, &autoInfoTexture)) ||
                    FAILED(device->CreateRenderTargetView(autoInfoTexture, nullptr, &autoInfoTarget)) ||
                    FAILED(device->CreateTexture2D(&infoStagingDesc, nullptr, &autoInfoStaging)))
                {
                    LOG_ERROR("Couldn't make what the auto focus reads back; it focuses without showing what it found");
                    SafeRelease(autoInfoTarget);
                    SafeRelease(autoInfoTexture);
                    SafeRelease(autoInfoStaging);
                }
            }
            if (!made)
            {
                const bool leftAlone = compileRefusals != refusalsBefore;
                LOG_ERROR("Couldn't make the auto focus; the focus stays on the pin{}",
                          leftAlone ? ", and it is tried again in a moment" : "");
                SafeRelease(autoFocusStepShader);
                if (leftAlone)
                    autoFocusRetryAt = GetTickCount64() + COMPILE_RETRY_MS;
            }
            return made;
        }

        // the cinematic bokeh's two half size pictures (the lens's half size, MakeLensHalfSize), made again when it changed
        bool MakeBokehTextures()
        {
            if (bokehViews[0] && bokehViews[1] && bokehWidth == lensHalfWidth && bokehHeight == lensHalfHeight)
                return true;
            for (int i = 0; i < 2; ++i)
            {
                SafeRelease(bokehViews[i]);
                SafeRelease(bokehTargets[i]);
                SafeRelease(bokehTextures[i]);
            }
            bokehWidth = bokehHeight = 0;
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = lensHalfWidth;
            desc.Height = lensHalfHeight;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            for (int i = 0; i < 2; ++i)
            {
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &bokehTextures[i])) ||
                    FAILED(device->CreateRenderTargetView(bokehTextures[i], nullptr, &bokehTargets[i])) ||
                    FAILED(device->CreateShaderResourceView(bokehTextures[i], nullptr, &bokehViews[i])))
                {
                    LOG_ERROR("Couldn't make the cinematic bokeh's {}x{} textures", lensHalfWidth, lensHalfHeight);
                    for (int k = 0; k < 2; ++k)
                    {
                        SafeRelease(bokehViews[k]);
                        SafeRelease(bokehTargets[k]);
                        SafeRelease(bokehTextures[k]);
                    }
                    return false;
                }
            }
            bokehWidth = lensHalfWidth;
            bokehHeight = lensHalfHeight;
            return true;
        }

        // the frame's copy the blur reads, made again when the back buffer's size or format changed
        bool CopyFrameForBlur(ID3D11Texture2D* backBuffer)
        {
            D3D11_TEXTURE2D_DESC desc{};
            backBuffer->GetDesc(&desc);
            const auto format = ViewFormat(desc.Format);
            if (!blurFrame || blurFrameDesc.Width != desc.Width || blurFrameDesc.Height != desc.Height ||
                blurFrameDesc.Format != format)
            {
                SafeRelease(blurFrameView);
                SafeRelease(blurFrame);
                D3D11_TEXTURE2D_DESC copyDesc{};
                copyDesc.Width = desc.Width;
                copyDesc.Height = desc.Height;
                copyDesc.MipLevels = 1;
                copyDesc.ArraySize = 1;
                copyDesc.Format = format;
                copyDesc.SampleDesc.Count = 1;
                copyDesc.Usage = D3D11_USAGE_DEFAULT;
                copyDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(device->CreateTexture2D(&copyDesc, nullptr, &blurFrame)) ||
                    FAILED(device->CreateShaderResourceView(blurFrame, nullptr, &blurFrameView)))
                {
                    SafeRelease(blurFrame);
                    blurFrameDesc = {};
                    return false;
                }
                blurFrameDesc = copyDesc;
            }
            if (desc.SampleDesc.Count > 1)
                context->ResolveSubresource(blurFrame, 0, backBuffer, 0, format);
            else
                context->CopyResource(blurFrame, backBuffer);
            return true;
        }

        // What the blur sets of the context, as the game had it, put back after (as ImGui's backend does)
        struct ContextState
        {
            UINT scissorCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
            UINT viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
            D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
            D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
            ID3D11RasterizerState* rasterizer = nullptr;
            ID3D11BlendState* blend = nullptr;
            FLOAT blendFactor[4]{};
            UINT sampleMask = 0;
            ID3D11DepthStencilState* depth = nullptr;
            UINT stencilRef = 0;
            ID3D11RenderTargetView* targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
            ID3D11DepthStencilView* depthView = nullptr;
            ID3D11ShaderResourceView* resources[16]{};
            ID3D11SamplerState* samplers[2]{};
            ID3D11PixelShader* pixelShader = nullptr;
            ID3D11VertexShader* vertexShader = nullptr;
            ID3D11GeometryShader* geometryShader = nullptr;
            ID3D11HullShader* hullShader = nullptr;
            ID3D11DomainShader* domainShader = nullptr;
            ID3D11ClassInstance* pixelInstances[256]{};
            ID3D11ClassInstance* vertexInstances[256]{};
            ID3D11ClassInstance* geometryInstances[256]{};
            UINT pixelInstanceCount = 256, vertexInstanceCount = 256, geometryInstanceCount = 256;
            ID3D11Buffer* pixelConstants[2]{};
            ID3D11Buffer* vertexConstants[1]{};
            ID3D11ShaderResourceView* vertexResources[1]{};  // (slot 8: the cinematic bokeh's discs)
            D3D11_PRIMITIVE_TOPOLOGY topology{};
            ID3D11InputLayout* layout = nullptr;

            void Save()
            {
                context->RSGetScissorRects(&scissorCount, scissors);
                context->RSGetViewports(&viewportCount, viewports);
                context->RSGetState(&rasterizer);
                context->OMGetBlendState(&blend, blendFactor, &sampleMask);
                context->OMGetDepthStencilState(&depth, &stencilRef);
                context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, &depthView);
                context->PSGetShaderResources(0, 16, resources);
                context->PSGetSamplers(0, 2, samplers);
                context->PSGetShader(&pixelShader, pixelInstances, &pixelInstanceCount);
                context->VSGetShader(&vertexShader, vertexInstances, &vertexInstanceCount);
                context->GSGetShader(&geometryShader, geometryInstances, &geometryInstanceCount);
                context->HSGetShader(&hullShader, nullptr, nullptr);
                context->DSGetShader(&domainShader, nullptr, nullptr);
                context->PSGetConstantBuffers(0, 2, pixelConstants);
                context->VSGetConstantBuffers(0, 1, vertexConstants);
                context->VSGetShaderResources(8, 1, vertexResources);
                context->IAGetPrimitiveTopology(&topology);
                context->IAGetInputLayout(&layout);
            }

            void Restore()
            {
                context->RSSetScissorRects(scissorCount, scissors);
                context->RSSetViewports(viewportCount, viewports);
                context->RSSetState(rasterizer);
                context->OMSetBlendState(blend, blendFactor, sampleMask);
                context->OMSetDepthStencilState(depth, stencilRef);
                context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, depthView);
                context->PSSetShaderResources(0, 16, resources);
                context->PSSetSamplers(0, 2, samplers);
                context->PSSetShader(pixelShader, pixelInstances, pixelInstanceCount);
                context->VSSetShader(vertexShader, vertexInstances, vertexInstanceCount);
                context->GSSetShader(geometryShader, geometryInstances, geometryInstanceCount);
                context->HSSetShader(hullShader, nullptr, 0);
                context->DSSetShader(domainShader, nullptr, 0);
                context->PSSetConstantBuffers(0, 2, pixelConstants);
                context->VSSetConstantBuffers(0, 1, vertexConstants);
                context->VSSetShaderResources(8, 1, vertexResources);
                context->IASetPrimitiveTopology(topology);
                context->IASetInputLayout(layout);

                SafeRelease(rasterizer);
                SafeRelease(blend);
                SafeRelease(depth);
                for (auto& target : targets)
                    SafeRelease(target);
                SafeRelease(depthView);
                for (auto& resource : resources)
                    SafeRelease(resource);
                for (auto& sampler : samplers)
                    SafeRelease(sampler);
                SafeRelease(pixelShader);
                SafeRelease(vertexShader);
                SafeRelease(geometryShader);
                SafeRelease(hullShader);
                SafeRelease(domainShader);
                for (UINT i = 0; i < pixelInstanceCount; ++i)
                    SafeRelease(pixelInstances[i]);
                for (UINT i = 0; i < vertexInstanceCount; ++i)
                    SafeRelease(vertexInstances[i]);
                for (UINT i = 0; i < geometryInstanceCount; ++i)
                    SafeRelease(geometryInstances[i]);
                for (auto& buffer : pixelConstants)
                    SafeRelease(buffer);
                SafeRelease(vertexConstants[0]);
                SafeRelease(vertexResources[0]);
                SafeRelease(layout);
            }
        };

        void SetOpaqueBlending(const ImDrawList*, const ImDrawCmd*);

        // The probe read back (without waiting): the pin's distance for the editor, which depth the lens reads (the
        // linear depth while it has anything, else the depth buffer, reversed or not by where most of the picture is),
        // and the log every 2 seconds
        void ReadProbe(bool hasLinear, bool hasHardware, float pointX, float pointY)
        {
            if (!probePending)
                return;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(probeStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)))
                return;  // (not there yet)
            std::array<std::array<float, 4>, DEPTH_SAMPLES> samples{};
            std::memcpy(samples.data(), mapped.pData, sizeof(samples));
            context->Unmap(probeStaging, 0);
            probePending = false;

            const auto previousMode = depthMode;
            // the depth buffer whenever there is one: the game fills its linear depth for some things only (those its
            // own effects need, such as what a light lights), and what it leaves empty would read as nearest
            if (!hasHardware)
            {
                depthMode = hasLinear ? 0 : depthMode;
            }
            else
            {
                // reversed or not by what's drawn: a depth buffer's values are near 1 for all but what's a few units
                // from the camera (1 - zNear / d), a reversed one's near 0 (zNear / d), so the middle of the samples
                // that aren't the sky says which; with only the sky in them, by the sky (exactly 1, or exactly 0
                // reversed); else as it was
                int ones = 0, zeros = 0;
                std::vector<float> drawn;
                for (std::size_t i = 0; i < DEPTH_SAMPLES; ++i)
                {
                    const float z = samples[i][1];
                    if (z >= 1.0f)
                        ++ones;
                    else if (z <= 0.0f)
                        ++zeros;
                    else
                        drawn.push_back(z);
                }
                // (not while a pass draws a part of the scene alone, once it is known: with the first person gun and
                // nothing behind it, what is drawn is all a few units away, and a Green screen's screen turned black)
                const bool partial = (depthMode == 1 || depthMode == 2) &&
                                     Components::Rendering::GetRenderingFlags() != Types::RenderingFlags_DrawEverything;
                if (partial)
                {
                }
                else if (!drawn.empty())
                {
                    std::ranges::nth_element(drawn, drawn.begin() + drawn.size() / 2);
                    depthMode = drawn[drawn.size() / 2] > 0.5f ? 1 : 2;
                    hardwareDirectionKnown = true;
                }
                else if (ones != zeros)
                {
                    depthMode = ones > zeros ? 1 : 2;
                    hardwareDirectionKnown = true;
                }
            }
            if (depthMode != previousMode && previousMode != -1)
                LOG_INFO("The lens blur now reads {}", depthMode == 0   ? "the game's linear depth"
                                                       : depthMode == 1 ? "the depth buffer"
                                                                        : "the depth buffer (reversed)");

            // (the pin's distance once the mode it was read with is the one decided)
            const float pinDistance = samples[0][2];
            if (depthMode == previousMode && pinDistance > 0.0f && pinDistance < 900000.0f && std::isfinite(pinDistance))
            {
                centerDepth = pinDistance;
                centerDepthAt = GetTickCount64();
                std::lock_guard lock(probeMutex);
                probedAt = probingAt;
            }

            if (GetTickCount64() - depthLoggedAt >= 2000)
            {
                depthLoggedAt = GetTickCount64();
                std::string grid;
                for (UINT i = 2; i < DEPTH_SAMPLES; ++i)
                    grid += std::format(" {:.0f}", samples[i][2]);
                LOG_DEBUG("Lens depth (mode {}): at the pin ({:.2f} {:.2f}) {:.1f} (linear {:.1f}, buffer {:.6f}), centre "
                          "{:.1f} (linear {:.1f}, buffer {:.6f}), grid{}",
                          depthMode, pointX, pointY, samples[0][2], samples[0][0], samples[0][1], samples[1][2],
                          samples[1][0], samples[1][1], grid);
            }
        }

        // The people in frame, for the auto focus (the shader's autoAnchors): where each one's head and chest are on the
        // picture, from the game's bones (the film's players and the scene's actors). The 8 nearest the picture's middle
        // (weighed as the shader does, by the look area) go in, each as two anchors, the head then the chest (a depth of
        // 0 for a bone that isn't there). How many anchors that is comes back (an even number, 0 for none).
        int GatherPeople(float area, float aspect, float (&anchors)[16][4])
        {
            std::memset(anchors, 0, sizeof(anchors));
            const auto view = Components::Tracking::GetView();
            if (!view)
                return 0;
            const auto now = GetTickCount64();
            if (peopleTargetsAt == 0 || now - peopleTargetsAt >= 500)
            {
                peopleTargets = Components::Tracking::GetTargets();
                peopleTargetsAt = now;
            }

            static const std::string BONES[2] = {"j_head", "j_spine4"};
            // (about how big each is, a head's and a chest's radius in the game's units, which are inches)
            static constexpr float RADII[2] = {5.0f, 9.0f};
            const float sigma = std::max(area, 0.1f) * 0.45f;
            struct Person
            {
                float anchors[2][4]{};
                float weight = 0.0f;
            };
            std::vector<Person> found;
            for (const auto& target : peopleTargets)
            {
                Person person;
                for (int part = 0; part < 2; ++part)
                {
                    const auto bone = Mod::GetGameInterface()->GetTargetBone(target, BONES[part]);
                    if (!bone)
                        continue;
                    const auto projected = Components::Tracking::Project(bone->position, *view);
                    if (!projected || projected->uv.x < 0.0f || projected->uv.x > 1.0f || projected->uv.y < 0.0f ||
                        projected->uv.y > 1.0f)
                        continue;
                    person.anchors[part][0] = projected->uv.x;
                    person.anchors[part][1] = projected->uv.y;
                    person.anchors[part][2] = projected->depth;
                    person.anchors[part][3] =
                        std::clamp(RADII[part] / (projected->depth * 2.0f * view->tanHalfFovX), 0.002f, 0.08f);
                    const float across = (projected->uv.x - 0.5f) * aspect;
                    const float down = projected->uv.y - 0.5f;
                    person.weight = std::max(person.weight, std::exp(-0.5f * (across * across + down * down) /
                                                                     (sigma * sigma)));
                }
                // (a little under the shader's own minimum, for the frame the bones are behind the picture)
                if (person.weight >= 0.08f)
                    found.push_back(person);
            }
            std::ranges::sort(found, [](const Person& a, const Person& b) { return a.weight > b.weight; });
            const int count = static_cast<int>(std::min<std::size_t>(found.size(), 8));
            for (int i = 0; i < count; ++i)
                for (int part = 0; part < 2; ++part)
                    std::memcpy(anchors[i * 2 + part], found[static_cast<std::size_t>(i)].anchors[part],
                                sizeof(float) * 4);
            // (said when it changes, at most every 2 seconds)
            if (count != peopleFound && now - peopleLoggedAt >= 2000)
            {
                peopleFound = count;
                peopleLoggedAt = now;
                LOG_DEBUG("Auto focus: {} of the {} players and actors in the look area (head or chest on the picture)",
                          count, peopleTargets.size());
            }
            return count * 2;
        }

        // What the auto focus found, read back (without waiting) a few frames after it was drawn: kept for the editor
        // (GetAutoFocusInfo), and in the log every 2 seconds with the settings it found it with
        void ReadAutoInfo(float area, float size, float smoothing)
        {
            if (!autoInfoPending)
                return;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(autoInfoStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)))
                return;  // (not there yet)
            std::array<float, 4> values{};
            std::memcpy(values.data(), mapped.pData, sizeof(values));
            context->Unmap(autoInfoStaging, 0);
            autoInfoPending = false;

            const auto distance = [](float value) {
                return std::isfinite(value) && value > 0.0f && value < 900000.0f ? value : 0.0f;
            };
            const auto fraction = [](float value) { return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.5f; };
            AutoFocusInfo found;
            found.subject = distance(values[0]);
            // (a person's place is lifted by 2 down the picture, see autoFocusStep)
            found.person = std::isfinite(values[2]) && values[2] > 1.5f;
            found.at = glm::vec2(fraction(values[1]), fraction(found.person ? values[2] - 2.0f : values[2]));
            found.focus = distance(values[3]);
            {
                std::lock_guard lock(probeMutex);
                autoInfo = found;
                autoInfoAt = GetTickCount64();
            }

            if (GetTickCount64() - autoInfoLoggedAt >= 2000)
            {
                autoInfoLoggedAt = GetTickCount64();
                if (found.subject > 0.0f)
                    LOG_DEBUG("Auto focus (look area {:.2f}, subject size {:.2f}, smoothing {:.2f} s): {} {:.1f} at "
                              "({:.2f} {:.2f}), focused at {:.1f}",
                              area, size, smoothing, found.person ? "person" : "subject", found.subject, found.at.x,
                              found.at.y, found.focus);
                else
                    LOG_DEBUG("Auto focus (look area {:.2f}, subject size {:.2f}, smoothing {:.2f} s): no subject in "
                              "range, focused at {:.1f}",
                              area, size, smoothing, found.focus);
            }
        }

        // A multisampled depth view's samples resolved (to their nearest) into a plain depth texture, whose view comes
        // back; none where it can't be made
        ID3D11ShaderResourceView* ResolveDepth(ID3D11ShaderResourceView* view)
        {
            if (!MakeScreenBlur() || !blurVertexShader)
                return nullptr;
            ID3D11Resource* resource = nullptr;
            ID3D11Texture2D* source = nullptr;
            view->GetResource(&resource);
            if (resource)
                resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&source));
            SafeRelease(resource);
            if (!source)
                return nullptr;
            D3D11_TEXTURE2D_DESC desc{};
            source->GetDesc(&desc);
            SafeRelease(source);
            if (!depthResolveShader && !std::exchange(depthResolveTried, true))
            {
                ID3DBlob* code = nullptr;
                // Shader model 4.1 supports an unsized Texture2DMS and dynamic sample indices.
                if (CompileBlurShader("depthResolvePass", "ps_4_1", code) &&
                    FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                     &depthResolveShader)))
                    depthResolveShader = nullptr;
                SafeRelease(code);
                if (!depthResolveShader)
                    LOG_WARN("Couldn't make the shader that resolves a multisampled depth buffer");
            }
            if (!depthResolveShader)
                return nullptr;
            if (!depthResolved || depthResolvedWidth != desc.Width || depthResolvedHeight != desc.Height)
            {
                SafeRelease(depthResolvedView);
                SafeRelease(depthResolvedTarget);
                SafeRelease(depthResolved);
                D3D11_TEXTURE2D_DESC target{};
                target.Width = desc.Width;
                target.Height = desc.Height;
                target.MipLevels = 1;
                target.ArraySize = 1;
                target.Format = DXGI_FORMAT_R32_FLOAT;
                target.SampleDesc.Count = 1;
                target.Usage = D3D11_USAGE_DEFAULT;
                target.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(device->CreateTexture2D(&target, nullptr, &depthResolved)) ||
                    FAILED(device->CreateRenderTargetView(depthResolved, nullptr, &depthResolvedTarget)) ||
                    FAILED(device->CreateShaderResourceView(depthResolved, nullptr, &depthResolvedView)))
                {
                    SafeRelease(depthResolvedView);
                    SafeRelease(depthResolvedTarget);
                    SafeRelease(depthResolved);
                    depthResolvedWidth = depthResolvedHeight = 0;
                    return nullptr;
                }
                depthResolvedWidth = desc.Width;
                depthResolvedHeight = desc.Height;
            }

            BlurConstants constants{};
            // (the nearest is the largest where the buffer is reversed, as BO2's is: so until it's known)
            constants.depthMode = depthMode == 1 ? 1.0f : 2.0f;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(blurConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return nullptr;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(blurConstants, 0);

            ContextState state;
            state.Save();
            D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(desc.Width), static_cast<float>(desc.Height), 0.0f,
                                    1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            const float factor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, factor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->OMSetRenderTargets(1, &depthResolvedTarget, nullptr);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(blurVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetConstantBuffers(0, 1, &blurConstants);
            context->PSSetShaderResources(6, 1, &view);
            context->PSSetShader(depthResolveShader, nullptr, 0);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[1] = {};
            context->PSSetShaderResources(6, 1, none);
            state.Restore();
            return depthResolvedView;
        }

        // The game's depth view for the lens, when it's one the blur can read: a 2D texture's on this device (each kind
        // logged once), or a multisampled one's (the game with anti-aliasing on), resolved to a 2D one
        ID3D11ShaderResourceView* UsableDepth(ID3D11ShaderResourceView* const* where, const char* kind)
        {
            if (!where || !*where)
                return nullptr;
            ID3D11ShaderResourceView* view = *where;
            if (externalFrameDepth && view == externalWorldDepth)
                return externalFrameDepth;
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            view->GetDesc(&desc);
            ID3D11Device* viewDevice = nullptr;
            view->GetDevice(&viewDevice);
            const bool sameDevice = viewDevice == device;
            SafeRelease(viewDevice);
            // (with ReShade in the game, the device this has is its wrapper of the game's, and the game's views keep
            // the device under it: the same device, so they're used too; without ReShade, another device's isn't)
            const bool reshadeWrapped = !sameDevice && reshadeFoundAt != 0;
            const bool usable = (sameDevice || reshadeWrapped) && desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D;
            const bool multisampled =
                (sameDevice || reshadeWrapped) && desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DMS;
            static std::set<std::string> logged;
            if (logged.insert(kind).second)
                LOG_INFO("The game's {} for the lens blur: format {}, dimension {}, {}", kind,
                         static_cast<int>(desc.Format), static_cast<int>(desc.ViewDimension),
                         usable ? (reshadeWrapped ? "the device under ReShade's: used" : "used")
                         : multisampled ? "multisampled: resolved to a 2D texture, used"
                         : (sameDevice || reshadeWrapped ? "not a 2D texture: not used" : "another device's: not used"));
            if (multisampled)
                return ResolveDepth(view);
            return usable ? view : nullptr;
        }

        // ReShade's effects read the depth buffer as a plain texture, which the game's isn't with its anti-aliasing on
        // (multisampled: ReShade finds none), so they're given the lens blur's resolved one (each pixel's nearest
        // sample) as their DEPTH texture (Preferences), until the frame's end. With a plain depth buffer, it's ReShade's
        // own to find, as it was
        void GiveReShadeDepth()
        {
            ID3D11ShaderResourceView* resolved = nullptr;
            if (PreferencesConfiguration::Get().reshadeAntiAliasedDepth)
            {
                const auto where = Components::LensFlare::GetDepthBuffer().first;
                if (where && *where)
                {
                    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
                    (*where)->GetDesc(&desc);
                    if (desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DMS)
                        resolved = ResolveDepth(*where);
                }
            }
            static bool logged = false;
            if (resolved && !std::exchange(logged, true))
                LOG_INFO("ReShade: the game's depth is multisampled, so its effects read it resolved to one sample");
            ReShade::SetDepthTexture(resolved);
        }

        // A spot asked for (RequestDepthAt) read by the probe from the lens flare's depth buffer, while the probe isn't
        // busy (with the lens's pin): the result read back as the lens's are (ReadProbe)
        void ProbeRequestedDepth()
        {
            std::optional<glm::vec2> request;
            {
                std::lock_guard lock(probeMutex);
                request = depthRequest;
            }
            // with nothing asked for, a look at the depth now and then (when no other probe looked lately), so
            // what reads it without the lens (the flare's distances, a pick) knows which kind it is
            const bool modeOnly = !request;
            if (modeOnly && GetTickCount64() - lastProbeSent < 1000)
                return;
            const auto [where, zNear] = Components::LensFlare::GetDepthBuffer();
            ID3D11ShaderResourceView* hardwareView = UsableDepth(where, "depth buffer");
            if (!hardwareView || !MakeScreenBlur() || !probeShader)
                return;
            ReadProbe(false, true, request ? request->x : 0.5f, request ? request->y : 0.5f);
            if (probePending)
                return;
            if (!request)
                request = glm::vec2(0.5f);
            if (depthMode == -1)
                depthMode = 1;

            BlurConstants constants{};
            constants.point[0] = std::clamp(request->x, 0.0f, 1.0f);
            constants.point[1] = std::clamp(request->y, 0.0f, 1.0f);
            constants.depthMode = static_cast<float>(std::max(depthMode, 1));
            constants.zNear = std::max(zNear, 0.001f);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(blurConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(blurConstants, 0);

            ContextState state;
            state.Save();
            D3D11_VIEWPORT probeViewport{0.0f, 0.0f, static_cast<float>(DEPTH_SAMPLES), 1.0f, 0.0f, 1.0f};
            context->RSSetViewports(1, &probeViewport);
            context->RSSetState(blurRasterizer);
            const float factor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, factor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->OMSetRenderTargets(1, &probeTarget, nullptr);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(blurVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            ID3D11SamplerState* samplers[2] = {blurSampler, pointSampler};
            context->PSSetSamplers(0, 2, samplers);
            context->PSSetConstantBuffers(0, 1, &blurConstants);
            ID3D11ShaderResourceView* views[4] = {nullptr, nullptr, nullptr, hardwareView};
            context->PSSetShaderResources(0, 4, views);
            context->PSSetShader(probeShader, nullptr, 0);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[4] = {};
            context->PSSetShaderResources(0, 4, none);
            context->CopyResource(probeStaging, probeTexture);
            probePending = true;
            // (a look at the depth's kind is no spot's distance)
            probingAt = modeOnly ? glm::vec2(-1.0f) : *request;
            lastProbeSent = GetTickCount64();
            state.Restore();
        }

        // The stream of the effects alone being recorded, or looked at in the Record tab: 1 for the one on the screen's
        // colour, 2 for the one that is their alpha, 0 for neither
        int EffectsPassKind()
        {
            auto& capture = Components::CaptureManager::Get();
            std::optional<Components::PassType> type;
            if (capture.IsCapturing())
            {
                if (capture.MultiPassEnabled())
                    type = capture.GetCurrentPass().type;
            }
            else
            {
                const auto menu =
                    UI::UIManager::Get().GetUIComponent<UI::CaptureMenu>(UI::Component::Component::CaptureMenu);
                const auto& settings = capture.GetCaptureSettings();
                if (const auto index = menu ? menu->GetDisplayPassIndex() : std::nullopt;
                    index && *index >= 0 && static_cast<std::size_t>(*index) < settings.passes.size())
                    type = settings.passes[*index].type;
            }
            return type == Components::PassType::Effects ? 1 : type == Components::PassType::EffectsMatte ? 2 : 0;
        }

        // The layer the effects are drawn into while one of those streams is on, as big as the frame and empty: made
        // when the frame begins, so that what draws effects (DrawParticles) finds it
        void PrepareEffectsLayer(IDXGISwapChain* swapChain)
        {
            effectsLayerActive = false;
            if (!device || !context || Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            // (the Effects stream, or a Green screen or Matte that keeps the effects: they are drawn into the layer)
            const bool kept = Components::Rendering::GetRenderingFlags() == Types::RenderingFlags_DrawPlayers &&
                              !Components::Rendering::IsWireframe() &&
                              (Components::Rendering::GetGreenScreenKeeps() & Components::Rendering::GreenScreen_Effects);
            if (EffectsPassKind() == 0 && !kept)
                return;
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            D3D11_TEXTURE2D_DESC backDesc{};
            backBuffer->GetDesc(&backDesc);
            backBuffer->Release();
            if (backDesc.Width < 1 || backDesc.Height < 1)
                return;
            if (!effectsTarget || effectsWidth != backDesc.Width || effectsHeight != backDesc.Height)
            {
                SafeRelease(effectsView);
                SafeRelease(effectsTarget);
                SafeRelease(effectsTexture);
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = backDesc.Width;
                desc.Height = backDesc.Height;
                desc.MipLevels = 1;
                desc.ArraySize = 1;
                desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                desc.SampleDesc.Count = 1;
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &effectsTexture)) ||
                    FAILED(device->CreateRenderTargetView(effectsTexture, nullptr, &effectsTarget)) ||
                    FAILED(device->CreateShaderResourceView(effectsTexture, nullptr, &effectsView)))
                {
                    static bool told = false;
                    if (!std::exchange(told, true))
                        LOG_WARN("Couldn't make the layer for the effects stream ({}x{}); it shows nothing",
                                 backDesc.Width, backDesc.Height);
                    SafeRelease(effectsView);
                    SafeRelease(effectsTarget);
                    SafeRelease(effectsTexture);
                    effectsWidth = effectsHeight = 0;
                    return;
                }
                effectsWidth = backDesc.Width;
                effectsHeight = backDesc.Height;
            }
            const float clear[4]{};
            context->ClearRenderTargetView(effectsTarget, clear);
            effectsLayerActive = true;
        }

        // A multi-pass capture's pass drawn over the frame before it's recorded: Depth (white near, black from the
        // pass distance on) from the depth buffer, or the players' green behind what's drawn (the game leaves the
        // world out of that pass's frames, see Components::Rendering's flags); also while a players' pass is looked
        // at in the Record tab
        void DrawStreamPass(IDXGISwapChain* swapChain)
        {
            auto& capture = Components::CaptureManager::Get();
            const bool passes = capture.IsCapturing() && capture.MultiPassEnabled();
            // (or the pass looked at with its eye in the Record tab, while not recording)
            std::optional<Components::PassType> previewed;
            if (!capture.IsCapturing())
            {
                const auto menu =
                    UI::UIManager::Get().GetUIComponent<UI::CaptureMenu>(UI::Component::Component::CaptureMenu);
                const auto& settings = capture.GetCaptureSettings();
                if (const auto index = menu ? menu->GetDisplayPassIndex() : std::nullopt;
                    index && *index >= 0 && static_cast<std::size_t>(*index) < settings.passes.size())
                    previewed = settings.passes[*index].type;
            }
            const bool depthPass = (passes && capture.GetCurrentPass().type == Components::PassType::Depth) ||
                                   previewed == Components::PassType::Depth;
            const bool normalPass = !depthPass &&
                                    ((passes && capture.GetCurrentPass().type == Components::PassType::Normal) ||
                                     previewed == Components::PassType::Normal);
            const bool matte = (passes && capture.GetCurrentPass().type == Components::PassType::LumaMatte) ||
                               previewed == Components::PassType::LumaMatte;
            const bool mattePass = !depthPass && !normalPass &&
                                   ((passes && capture.GetCurrentPass().type == Components::PassType::Matte) ||
                                    previewed == Components::PassType::Matte);
            // (the effects alone: their layer over the screen's colour, or its alpha)
            const int effectsKind = depthPass || normalPass || mattePass ? 0 : EffectsPassKind();
            const bool effectsPass = effectsKind == 1;
            const bool effectsMattePass = effectsKind == 2;
            // (not a Wireframe that shows only some of the scene, which is drawn on black as it is)
            const bool greenPass = !depthPass && !normalPass && !mattePass && !Components::Rendering::IsWireframe() &&
                                   Components::Rendering::GetRenderingFlags() == Types::RenderingFlags_DrawPlayers;
            // (a Wireframe's lines in colours of their own: white on black, as the game draws them, needs nothing)
            const auto wire = !depthPass && !normalPass && !mattePass && !greenPass ? Components::Rendering::GetWireColors()
                                                                      : std::nullopt;
            const bool wirePass = wire && (wire->line != glm::vec3(1.0f) || wire->background != glm::vec3(0.0f));
            if (!depthPass && !greenPass && !normalPass && !wirePass && !mattePass && !effectsPass && !effectsMattePass)
                return;
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur())
                return;
            // (passes left for want of memory are made in a while: those that were made are kept)
            if (passShadersTried && passRetryAt && GetTickCount64() >= passRetryAt)
            {
                passRetryAt = 0;
                passShadersTried = false;
            }
            if (!std::exchange(passShadersTried, true))
            {
                const auto refusalsBefore = compileRefusals.load();
                ID3DBlob* depthCode = nullptr;
                ID3DBlob* greenCode = nullptr;
                ID3DBlob* normalCode = nullptr;
                if (!normalPassShader && CompileBlurShader("normalPass", "ps_4_0", normalCode) &&
                    FAILED(device->CreatePixelShader(normalCode->GetBufferPointer(), normalCode->GetBufferSize(),
                                                     nullptr, &normalPassShader)))
                    normalPassShader = nullptr;
                SafeRelease(normalCode);
                ID3DBlob* matteCode = nullptr;
                if (!mattePassShader && CompileBlurShader("mattePass", "ps_4_0", matteCode) &&
                    FAILED(device->CreatePixelShader(matteCode->GetBufferPointer(), matteCode->GetBufferSize(), nullptr,
                                                     &mattePassShader)))
                    mattePassShader = nullptr;
                SafeRelease(matteCode);
                ID3DBlob* effectsCode = nullptr;
                if (!effectsPassShader && CompileBlurShader("effectsPass", "ps_4_0", effectsCode) &&
                    FAILED(device->CreatePixelShader(effectsCode->GetBufferPointer(), effectsCode->GetBufferSize(),
                                                     nullptr, &effectsPassShader)))
                    effectsPassShader = nullptr;
                SafeRelease(effectsCode);
                ID3DBlob* effectsMatteCode = nullptr;
                if (!effectsMattePassShader && CompileBlurShader("effectsMattePass", "ps_4_0", effectsMatteCode) &&
                    FAILED(device->CreatePixelShader(effectsMatteCode->GetBufferPointer(),
                                                     effectsMatteCode->GetBufferSize(), nullptr,
                                                     &effectsMattePassShader)))
                    effectsMattePassShader = nullptr;
                SafeRelease(effectsMatteCode);
                ID3DBlob* overCode = nullptr;
                if (!effectsOverPassShader && CompileBlurShader("effectsOverPass", "ps_4_0", overCode) &&
                    FAILED(device->CreatePixelShader(overCode->GetBufferPointer(), overCode->GetBufferSize(), nullptr,
                                                     &effectsOverPassShader)))
                    effectsOverPassShader = nullptr;
                SafeRelease(overCode);
                ID3DBlob* matteOverCode = nullptr;
                if (!effectsMatteOverPassShader && CompileBlurShader("effectsMatteOverPass", "ps_4_0", matteOverCode) &&
                    FAILED(device->CreatePixelShader(matteOverCode->GetBufferPointer(),
                                                     matteOverCode->GetBufferSize(), nullptr,
                                                     &effectsMatteOverPassShader)))
                    effectsMatteOverPassShader = nullptr;
                SafeRelease(matteOverCode);
                if (!effectsOverBlend)
                {
                    // (premultiplied, over what is there)
                    D3D11_BLEND_DESC blendDesc{};
                    blendDesc.RenderTarget[0].BlendEnable = TRUE;
                    blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
                    blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
                    blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
                    blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
                    blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
                    blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
                    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                    if (FAILED(device->CreateBlendState(&blendDesc, &effectsOverBlend)))
                        effectsOverBlend = nullptr;
                }
                ID3DBlob* depthDataCode = nullptr;
                if (!depthDataPassShader && CompileBlurShader("depthDataPass", "ps_4_0", depthDataCode) &&
                    FAILED(device->CreatePixelShader(depthDataCode->GetBufferPointer(),
                                                     depthDataCode->GetBufferSize(), nullptr, &depthDataPassShader)))
                    depthDataPassShader = nullptr;
                SafeRelease(depthDataCode);
                ID3DBlob* normalDataCode = nullptr;
                if (!normalDataPassShader && CompileBlurShader("normalDataPass", "ps_4_0", normalDataCode) &&
                    FAILED(device->CreatePixelShader(normalDataCode->GetBufferPointer(),
                                                     normalDataCode->GetBufferSize(), nullptr,
                                                     &normalDataPassShader)))
                    normalDataPassShader = nullptr;
                SafeRelease(normalDataCode);
                ID3DBlob* wireCode = nullptr;
                if (!wirePassShader && CompileBlurShader("wirePass", "ps_4_0", wireCode) &&
                    FAILED(device->CreatePixelShader(wireCode->GetBufferPointer(), wireCode->GetBufferSize(), nullptr,
                                                     &wirePassShader)))
                    wirePassShader = nullptr;
                SafeRelease(wireCode);
                if (!depthPassShader || !greenPassShader)
                {
                    // (the two are made together: one of them left is made again with the other)
                    SafeRelease(depthPassShader);
                    SafeRelease(greenPassShader);
                    if (!CompileBlurShader("depthPass", "ps_4_0", depthCode) ||
                        !CompileBlurShader("greenPass", "ps_4_0", greenCode) ||
                        FAILED(device->CreatePixelShader(depthCode->GetBufferPointer(), depthCode->GetBufferSize(),
                                                         nullptr, &depthPassShader)) ||
                        FAILED(device->CreatePixelShader(greenCode->GetBufferPointer(), greenCode->GetBufferSize(),
                                                         nullptr, &greenPassShader)))
                    {
                        LOG_ERROR("Couldn't make the multi-pass capture's Depth and players' shaders{}",
                                  compileRefusals != refusalsBefore ? "; they are tried again in a moment" : "");
                        SafeRelease(depthPassShader);
                        SafeRelease(greenPassShader);
                    }
                    SafeRelease(depthCode);
                    SafeRelease(greenCode);
                }
                // (a pass that could be made, and was left alone only for want of memory, is asked for again)
                if (compileRefusals != refusalsBefore)
                    passRetryAt = GetTickCount64() + COMPILE_RETRY_MS;
            }
            const auto shader = effectsMattePass ? effectsMattePassShader
                                : effectsPass    ? effectsPassShader
                                : depthPass      ? depthPassShader
                                : normalPass ? normalPassShader
                                : mattePass  ? mattePassShader
                                : wirePass   ? wirePassShader
                                             : greenPassShader;
            if (!shader)
                return;
            // (the Normal pass's view: its half angles)
            const auto view = normalPass ? Components::Tracking::GetView() : std::nullopt;
            if (normalPass && !view)
            {
                static bool told = false;
                if (!std::exchange(told, true))
                    LOG_WARN("A multi-pass capture's Normal pass has no view to work from; left as drawn");
                return;
            }
            const auto [where, zNear] = Components::LensFlare::GetDepthBuffer();
            // (a Wireframe's needs none, nor do the effects, which were hidden by it when drawn)
            const bool needsDepth = !wirePass && !effectsPass && !effectsMattePass;
            const auto hardwareView = needsDepth ? UsableDepth(where, "depth buffer") : nullptr;
            if (!hardwareView && needsDepth)
            {
                static bool told = false;
                if (!std::exchange(told, true))
                    LOG_WARN("A multi-pass capture's Depth or players' pass has no depth buffer to read; left as drawn");
                return;
            }

            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;

            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(blurFrameDesc.Height);
            BlurConstants constants{};
            constants.direction[0] = matte ? -1.0f : 0.0f; // greenPass uses the sign to request a solid matte
            constants.focus = std::max(capture.GetCaptureSettings().depthDistance, 1.0f);
            if (wirePass)
            {
                constants.point[0] = wire->line.r;
                constants.point[1] = wire->line.g;
                constants.followPoint = wire->line.b;
                constants.focus = wire->background.r;
                constants.focalLength = wire->background.g;
                constants.fNumber = wire->background.b;
            }
            if (greenPass || effectsPass)
            {
                const auto key = Components::Rendering::GetKeyColor();
                constants.point[0] = key.r;
                constants.point[1] = key.g;
                constants.followPoint = key.b;
            }
            constants.pixel[0] = 1.0f / std::max(width, 1.0f);
            constants.pixel[1] = 1.0f / std::max(height, 1.0f);
            // (the depth buffer's way round as the lens found it; BO2's is reversed, 0 far)
            constants.depthMode = depthMode == 1 ? 1.0f : 2.0f;
            constants.zNear = std::max(zNear, 0.001f);
            if (view)
            {
                constants.direction[0] = std::max(view->tanHalfFovX, 0.001f);
                constants.direction[1] = std::max(view->tanHalfFovY, 0.001f);
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(blurConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(blurConstants, 0);

            ContextState state;
            state.Save();
            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            context->OMSetRenderTargets(1, &backBufferView, nullptr);
            const float blendFactor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, blendFactor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(blurVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            ID3D11SamplerState* samplers[2] = {blurSampler, pointSampler};
            context->PSSetSamplers(0, 2, samplers);
            context->PSSetConstantBuffers(0, 1, &blurConstants);
            ID3D11ShaderResourceView* views[4] = {blurFrameView, nullptr, nullptr, hardwareView};
            context->PSSetShaderResources(0, 4, views);
            // (nothing in the layer where it failed to be made: the screen's colour alone)
            ID3D11ShaderResourceView* layerView = effectsLayerActive ? effectsView : nullptr;
            context->PSSetShaderResources(8, 1, &layerView);
            context->PSSetShader(shader, nullptr, 0);
            context->Draw(3, 0);
            // (a Green screen's or Matte's effects, over its own picture: the green, or the matte's black)
            if (layerView && (greenPass || mattePass))
            {
                const auto over = mattePass ? effectsMatteOverPassShader : effectsOverPassShader;
                if (over && effectsOverBlend)
                {
                    context->OMSetBlendState(effectsOverBlend, blendFactor, 0xFFFFFFFF);
                    context->PSSetShader(over, nullptr, 0);
                    context->Draw(3, 0);
                    context->OMSetBlendState(opaqueBlendState, blendFactor, 0xFFFFFFFF);
                }
            }
            // (a capture's float EXR files: the Depth or Normals stream drawn again with its numbers whole, into a float
            // target, and copied to be read back by ReadDataFrame, see there)
            dataFresh = false;
            const auto dataShader = depthPass ? depthDataPassShader : normalPass ? normalDataPassShader : nullptr;
            if (passes && capture.IsExrCapture() && dataShader)
            {
                const auto frameWidth = blurFrameDesc.Width;
                const auto frameHeight = blurFrameDesc.Height;
                if (!dataTarget || dataWidth != frameWidth || dataHeight != frameHeight)
                {
                    SafeRelease(dataTarget);
                    SafeRelease(dataTexture);
                    SafeRelease(dataStaging);
                    D3D11_TEXTURE2D_DESC desc{};
                    desc.Width = frameWidth;
                    desc.Height = frameHeight;
                    desc.MipLevels = 1;
                    desc.ArraySize = 1;
                    desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                    desc.SampleDesc.Count = 1;
                    desc.Usage = D3D11_USAGE_DEFAULT;
                    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
                    auto staging = desc;
                    staging.Usage = D3D11_USAGE_STAGING;
                    staging.BindFlags = 0;
                    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    if (SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &dataTexture)) &&
                        SUCCEEDED(device->CreateRenderTargetView(dataTexture, nullptr, &dataTarget)) &&
                        SUCCEEDED(device->CreateTexture2D(&staging, nullptr, &dataStaging)))
                    {
                        dataWidth = frameWidth;
                        dataHeight = frameHeight;
                    }
                    else
                    {
                        static bool told = false;
                        if (!std::exchange(told, true))
                            LOG_WARN("Couldn't make the float target for the Depth and Normals EXR files ({}x{}); "
                                     "they're written from the 8 bit picture",
                                     frameWidth, frameHeight);
                        SafeRelease(dataTarget);
                        SafeRelease(dataTexture);
                        SafeRelease(dataStaging);
                        dataWidth = dataHeight = 0;
                    }
                }
                if (dataTarget && dataStaging)
                {
                    context->OMSetRenderTargets(1, &dataTarget, nullptr);
                    context->PSSetShader(dataShader, nullptr, 0);
                    context->Draw(3, 0);
                    context->OMSetRenderTargets(0, nullptr, nullptr);
                    context->CopyResource(dataStaging, dataTexture);
                    dataFresh = true;
                }
            }
            ID3D11ShaderResourceView* none[4] = {};
            context->PSSetShaderResources(0, 4, none);
            ID3D11ShaderResourceView* noLayer = nullptr;
            context->PSSetShaderResources(8, 1, &noLayer);
            state.Restore();
        }

        // ---- Retro -------------------------------------------------------------------------------------------------
        //
        // An old console's look. The picture is drawn again in big pixels (retroPass). The scene's textures are
        // drawn unfiltered, each texel a square, and from a smaller copy of themselves (a mip further down): the
        // sampler a draw reads a texture with says both, so while the look is on each sampler the game sets that
        // tiles its texture (the scene's materials do; the game's full-screen steps clamp theirs) is swapped for a
        // copy that doesn't filter and reads further down. The contexts' PSSetSamplers is hooked for it: the
        // device's own context's and the deferred ones' (a thread's, to record drawing with), which are different
        // functions, each hooked with a hook of its own that calls only what it replaced. Not for what the editor
        // and ReShade draw, on the thread that presents the frame while it does (retroOwnDrawing).
        std::atomic<int> retroPixelSize = 1;
        std::atomic<int> retroTextures = 0;  // 0 as they are; else 1 + the times halved, unfiltered
        thread_local bool retroOwnDrawing = false;
        std::shared_mutex retroMutex;
        int retroSamplersFor = 0;  // the retroTextures the copies were made for
        // (for the log: samplers set, of them swapped, contexts settled at a draw)
        std::atomic<std::uint32_t> retroCounts[4] = {};
        std::unordered_map<ID3D11SamplerState*, ID3D11SamplerState*> retroSamplers;    // (both held)
        std::unordered_map<ID3D11SamplerState*, ID3D11SamplerState*> retroSamplersOf;  // a copy's own
        // The copies for a texture too small to be read that far down (the blood's, a mark's, a spray's): a texture's
        // smaller copies get small fast, and a 64 pixels wide one read at the 1/16 is four pixels, which the game's
        // blending turns to a faint haze instead of squares. Those read no further down than where the copy is still
        // RETRO_SMALLEST_SIDE_LOG2 squared texels wide, by the sampler it came from and the mip it reads.
        // (the copies are held by retroSamplers' entries of their originals' likeness, and in retroSamplersOf)
        std::map<std::pair<ID3D11SamplerState*, int>, ID3D11SamplerState*> retroCapped;
        constexpr int RETRO_NO_LIMIT = 15;
        constexpr int RETRO_SMALLEST_SIDE_LOG2 = 4;  // 16 texels
        // (the same for what is read through a sampler that clamps, the particles' and the decals': blood, smoke,
        // sparks. Those keep far more of their texels, or their shapes are lost to squares the size of their pieces)
        constexpr int RETRO_CLAMP_SIDE_LOG2 = 5;  // 32 texels

        void RetroForget()
        {
            std::unique_lock lock(retroMutex);
            for (const auto& [sampler, copy] : retroSamplers)
            {
                if (copy != sampler)
                    copy->Release();
                sampler->Release();
            }
            for (const auto& [key, copy] : retroCapped)
                if (copy != key.first)
                    copy->Release();
            retroSamplers.clear();
            retroSamplersOf.clear();
            retroCapped.clear();
        }

        // the sampler a draw reads with in place of one the game set, for the look as it is now
        ID3D11SamplerState* RetroSampler(ID3D11DeviceContext* of, ID3D11SamplerState* sampler, int textures)
        {
            if (!sampler)
                return sampler;
            {
                std::shared_lock lock(retroMutex);
                if (retroSamplersFor == textures)
                {
                    // (one of the copies, read back from the context and set again: as it is)
                    if (retroSamplersOf.contains(sampler))
                        return sampler;
                    if (const auto found = retroSamplers.find(sampler); found != retroSamplers.end())
                        return found->second;
                }
            }
            D3D11_SAMPLER_DESC desc{};
            sampler->GetDesc(&desc);
            ID3D11SamplerState* made = nullptr;
            const bool tiles = desc.AddressU == D3D11_TEXTURE_ADDRESS_WRAP || desc.AddressU == D3D11_TEXTURE_ADDRESS_MIRROR;
            // (not one that compares, a shadow map's)
            if (tiles && desc.Filter < D3D11_FILTER_COMPARISON_MIN_MAG_MIP_POINT)
            {
                desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
                desc.MaxAnisotropy = 1;
                // (one of the texture's smaller copies, the same one at any distance: read a copy further down for
                // what is farther away, as the game does, and its squares changed size as the camera moved)
                desc.MipLODBias = 0.0f;
                desc.MinLOD = desc.MaxLOD = static_cast<float>(textures - 1);
                ID3D11Device* owner = nullptr;
                of->GetDevice(&owner);
                if (!owner || FAILED(owner->CreateSamplerState(&desc, &made)))
                    made = nullptr;
                SafeRelease(owner);
            }
            std::unique_lock lock(retroMutex);
            if (retroSamplersFor != textures)
            {
                // (the look changed: the copies made for it as it was are let go once nothing reads with them, which
                // isn't known here, so they are kept; few are made)
                retroSamplers.clear();
                retroSamplersOf.clear();
                retroCapped.clear();
                retroSamplersFor = textures;
            }
            if (const auto found = retroSamplers.find(sampler); found != retroSamplers.end())
            {
                SafeRelease(made);
                return found->second;
            }
            sampler->AddRef();
            if (made)
                retroSamplersOf[made] = sampler;
            return retroSamplers[sampler] = made ? made : sampler;
        }

        // The sampler for a texture of a given size: `limit` the furthest down its copies are read (RETRO_NO_LIMIT:
        // as far as the look says). `fine`: for a texture with copies of its own and not a big one, the furthest
        // down it is read through a sampler that clamps (the particles', the decals': the game's full-screen steps
        // read pictures with one copy, and bigger ones), -1 for any other. `original` gets the game's own sampler, when what was given was
        // one of our copies. (A sampler that has no copy for its texture is its own entry in retroCapped.)
        ID3D11SamplerState* RetroSamplerFor(ID3D11DeviceContext* of, ID3D11SamplerState* sampler, int textures,
                                            int limit, int fine, ID3D11SamplerState** original = nullptr)
        {
            if (original)
                *original = sampler;
            if (!sampler)
                return sampler;
            const int lod = std::min(textures - 1, limit);
            const int fineLod = fine < 0 ? -1 : std::min(textures - 1, fine);
            {
                std::shared_lock lock(retroMutex);
                if (retroSamplersFor == textures)
                {
                    if (const auto mapped = retroSamplersOf.find(sampler); mapped != retroSamplersOf.end())
                    {
                        sampler = mapped->second;
                        if (original)
                            *original = sampler;
                    }
                    if (const auto found = retroSamplers.find(sampler); found != retroSamplers.end())
                    {
                        const bool swapped = found->second != sampler;
                        if (swapped ? lod >= textures - 1 : fineLod < 0)
                            return found->second;
                        if (const auto capped = retroCapped.find({sampler, swapped ? lod : fineLod});
                            capped != retroCapped.end())
                            return capped->second;
                    }
                }
            }
            const auto base = RetroSampler(of, sampler, textures);
            const bool swapped = base != sampler;
            if (swapped ? lod >= textures - 1 : fineLod < 0)
                return base;
            const int reads = swapped ? lod : fineLod;
            D3D11_SAMPLER_DESC desc{};
            ID3D11SamplerState* made = nullptr;
            bool copies = swapped;
            if (swapped)
                base->GetDesc(&desc);
            else
            {
                sampler->GetDesc(&desc);
                // (not one that compares, a shadow map's)
                copies = desc.AddressU == D3D11_TEXTURE_ADDRESS_CLAMP &&
                         desc.Filter < D3D11_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
                // (filtered, not squares: what a particle is, blood and smoke, comes out as soft shapes of a low
                // resolution picture, as a liquid does on the old consoles, and not as a mosaic)
                desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
                desc.MaxAnisotropy = 1;
                desc.MipLODBias = 0.0f;
            }
            if (copies)
            {
                desc.MinLOD = desc.MaxLOD = static_cast<float>(reads);
                ID3D11Device* owner = nullptr;
                of->GetDevice(&owner);
                if (!owner || FAILED(owner->CreateSamplerState(&desc, &made)))
                    made = nullptr;
                SafeRelease(owner);
            }
            if (swapped && !made)
                return base;
            std::unique_lock lock(retroMutex);
            if (retroSamplersFor != textures)
            {
                SafeRelease(made);
                return base;
            }
            if (const auto capped = retroCapped.find({sampler, reads}); capped != retroCapped.end())
            {
                SafeRelease(made);
                return capped->second;
            }
            if (made)
                retroSamplersOf[made] = sampler;
            return retroCapped[{sampler, reads}] = made ? made : base;
        }

        // What each context of a thread has set at the first sampler slots (a texture is read with the sampler of the
        // slot it sits in, as the game's shaders pair them): the game's sampler and the one set in its place, and how
        // far down the texture in the same slot may be read. Only touched by the thread that owns the context's
        // calls.
        constexpr UINT RETRO_SLOTS = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
        struct RetroSlots
        {
            ID3D11DeviceContext* of = nullptr;
            ID3D11SamplerState* original[RETRO_SLOTS] = {};
            ID3D11SamplerState* set[RETRO_SLOTS] = {};
            int limit[RETRO_SLOTS];
            int fine[RETRO_SLOTS];
            RetroSlots()
            {
                std::fill(std::begin(limit), std::end(limit), RETRO_NO_LIMIT);
                std::fill(std::begin(fine), std::end(fine), -1);
            }
        };
        RetroSlots& RetroSlotsOf(ID3D11DeviceContext* of)
        {
            thread_local RetroSlots records[4];
            thread_local unsigned next = 0;
            thread_local RetroSlots* last = nullptr;
            if (last && last->of == of)
                return *last;
            for (auto& record : records)
                if (record.of == of)
                    return *(last = &record);
            auto& record = records[next++ % 4];
            record = RetroSlots{};
            record.of = of;
            return *(last = &record);
        }

        // How far down a texture may be read: where its copies are RETRO_SMALLEST_SIDE_LOG2 squared texels, the
        // same however it is bound (so an actor's, a wall's, are as before). `fine` is set (else -1) for a texture that
        // has copies and isn't wider than RETRO_SMALL_SIDE: how far down it is read through a sampler that clamps. Remembered a while by the view.
        constexpr UINT RETRO_SMALL_SIDE = 512;
        int RetroViewLimit(ID3D11ShaderResourceView* view, int& fine)
        {
            fine = -1;
            if (!view)
                return RETRO_NO_LIMIT;
            struct Known
            {
                int limit;
                int fine;
            };
            thread_local std::unordered_map<ID3D11ShaderResourceView*, Known> known;
            thread_local std::uint64_t cleared = 0;
            const auto now = GetTickCount64();
            if (now - cleared > 2000 || known.size() > 16384)
            {
                known.clear();
                cleared = now;
            }
            if (const auto found = known.find(view); found != known.end())
            {
                fine = found->second.fine;
                return found->second.limit;
            }
            int limit = RETRO_NO_LIMIT;
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            view->GetDesc(&desc);
            if (desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D ||
                desc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY)
            {
                ID3D11Resource* resource = nullptr;
                view->GetResource(&resource);
                ID3D11Texture2D* texture = nullptr;
                if (resource && SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&texture))))
                {
                    D3D11_TEXTURE2D_DESC size{};
                    texture->GetDesc(&size);
                    if (size.MipLevels > 1)
                    {
                        // (the view's own top: the texture's mips below it)
                        UINT side = std::min(size.Width, size.Height) >> std::min(desc.Texture2D.MostDetailedMip, 31u);
                        int levels = 0;
                        for (UINT s = side; s > 1; s >>= 1)
                            ++levels;
                        limit = std::clamp(levels - RETRO_SMALLEST_SIDE_LOG2, 0, RETRO_NO_LIMIT);
                        if (side <= RETRO_SMALL_SIDE && !(size.BindFlags & D3D11_BIND_RENDER_TARGET))
                            fine = std::clamp(levels - RETRO_CLAMP_SIDE_LOG2, 0, RETRO_NO_LIMIT);
                    }
                    // (what the look meets, told once each, for finding what a thing is drawn with)
                    static std::mutex toldMutex;
                    static std::set<std::tuple<UINT, UINT, UINT, int, UINT>> told;
                    std::lock_guard lock(toldMutex);
                    if (told.size() < 160 &&
                        told.insert({size.Width, size.Height, size.MipLevels, static_cast<int>(size.Format), size.BindFlags}).second)
                        LOG_DEBUG("D3D11: the Retro look meets a texture {}x{}, {} mips, format {}, bind {:#x}{}", size.Width,
                                  size.Height, size.MipLevels, static_cast<int>(size.Format), size.BindFlags,
                                  fine >= 0 ? " (small)" : "");
                }
                SafeRelease(texture);
                SafeRelease(resource);
            }
            known[view] = {limit, fine};
            return limit;
        }

        typedef void(__stdcall * PSSetSamplers_t)(ID3D11DeviceContext* context, UINT start, UINT count,
                                                  ID3D11SamplerState* const* samplers);
        template <std::size_t N> struct RetroHook
        {
            static inline PSSetSamplers_t original = nullptr;
            static void __stdcall Hook(ID3D11DeviceContext* of, UINT start, UINT count,
                                       ID3D11SamplerState* const* samplers)
            {
                const auto textures = retroTextures.load(std::memory_order_relaxed);
                constexpr UINT MOST = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
                if (!textures || retroOwnDrawing || !samplers || count == 0 || count > MOST)
                {
                    original(of, start, count, samplers);
                    return;
                }
                ID3D11SamplerState* swapped[MOST];
                auto& slots = RetroSlotsOf(of);
                for (UINT i = 0; i < count; ++i)
                {
                    const UINT slot = start + i;
                    const bool tracked = slot < RETRO_SLOTS;
                    ID3D11SamplerState* game = samplers[i];
                    swapped[i] = RetroSamplerFor(of, samplers[i], textures, tracked ? slots.limit[slot] : RETRO_NO_LIMIT,
                                                 tracked ? slots.fine[slot] : -1, &game);
                    if (tracked)
                    {
                        slots.original[slot] = game;
                        slots.set[slot] = swapped[i];
                    }
                    ++retroCounts[0];
                    if (swapped[i] != samplers[i])
                        ++retroCounts[1];
                }
                original(of, start, count, swapped);
            }
        };

        // The PSSetSamplers functions hooked, each with a hook of its own (RetroHook<N>): a context met at a draw
        // whose own isn't among them gets it hooked then. (The game's contexts turned out to be of another kind than
        // the device's own and a deferred one made to look at: their PSSetSamplers was never the hooked ones.)
        std::mutex retroHookMutex;
        std::vector<void*> retroHooked;
        constexpr std::size_t RETRO_PS_SET_SAMPLERS = 10;

        void RetroHookSamplers(ID3D11DeviceContext* of)
        {
            thread_local void* seen = nullptr;
            const auto function = (*reinterpret_cast<void***>(of))[RETRO_PS_SET_SAMPLERS];
            if (seen == function)
                return;
            seen = function;
            std::lock_guard lock(retroHookMutex);
            if (std::ranges::find(retroHooked, function) != retroHooked.end())
                return;
            const auto instance = retroHooked.size();
            // (told once, hooked or not)
            retroHooked.push_back(function);
            char module[MAX_PATH] = "?";
            HMODULE owner = nullptr;
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   static_cast<LPCSTR>(function), &owner))
                GetModuleFileNameA(owner, module, MAX_PATH);
            try
            {
                const auto install = [&](std::uintptr_t hook, std::uintptr_t* original) {
                    HookManager::CreateHook(reinterpret_cast<std::uintptr_t>(function), hook, original);
                };
                switch (instance)
                {
                    case 0: install(reinterpret_cast<std::uintptr_t>(&RetroHook<0>::Hook),
                                    reinterpret_cast<std::uintptr_t*>(&RetroHook<0>::original)); break;
                    case 1: install(reinterpret_cast<std::uintptr_t>(&RetroHook<1>::Hook),
                                    reinterpret_cast<std::uintptr_t*>(&RetroHook<1>::original)); break;
                    case 2: install(reinterpret_cast<std::uintptr_t>(&RetroHook<2>::Hook),
                                    reinterpret_cast<std::uintptr_t*>(&RetroHook<2>::original)); break;
                    case 3: install(reinterpret_cast<std::uintptr_t>(&RetroHook<3>::Hook),
                                    reinterpret_cast<std::uintptr_t*>(&RetroHook<3>::original)); break;
                    case 4: install(reinterpret_cast<std::uintptr_t>(&RetroHook<4>::Hook),
                                    reinterpret_cast<std::uintptr_t*>(&RetroHook<4>::original)); break;
                    case 5: install(reinterpret_cast<std::uintptr_t>(&RetroHook<5>::Hook),
                                    reinterpret_cast<std::uintptr_t*>(&RetroHook<5>::original)); break;
                    default:
                        LOG_ERROR("D3D11: more kinds of context than hooks, for the Retro look");
                        return;
                }
                LOG_DEBUG("D3D11: a context's PSSetSamplers at {:#x} ({}) is hooked, for the Retro look (hook {})",
                          reinterpret_cast<std::uintptr_t>(function), module, instance);
            }
            catch (const std::exception& e)
            {
                LOG_ERROR("D3D11: couldn't hook a context's PSSetSamplers at {:#x} ({}): {}",
                          reinterpret_cast<std::uintptr_t>(function), module, e.what());
            }
        }

        // The textures a context sets (PSSetShaderResources, slot 8 of its functions): the sampler of each slot set
        // again when the texture now there is one the look may not read as far down as it says (RetroViewLimit).
        // After the game's own call; hooked the way PSSetSamplers is, a function a hook of its own.
        typedef void(__stdcall * PSSetShaderResources_t)(ID3D11DeviceContext* context, UINT start, UINT count,
                                                         ID3D11ShaderResourceView* const* views);
        void RetroViews(ID3D11DeviceContext* of, UINT start, UINT count, ID3D11ShaderResourceView* const* views)
        {
            const auto textures = retroTextures.load(std::memory_order_relaxed);
            auto& slots = RetroSlotsOf(of);
            for (UINT k = 0; k < count; ++k)
            {
                const UINT slot = start + k;
                if (slot >= RETRO_SLOTS)
                    break;
                int fine = -1;
                const int limit = RetroViewLimit(views[k], fine);
                if (limit == slots.limit[slot] && fine == slots.fine[slot])
                    continue;
                slots.limit[slot] = limit;
                slots.fine[slot] = fine;
                if (!slots.original[slot] || !slots.set[slot])
                    continue;
                ID3D11SamplerState* wanted = RetroSamplerFor(of, slots.original[slot], textures, limit, fine);
                if (wanted == slots.set[slot])
                    continue;
                // (only while the context still has what was set: a context cleared, or one that's another's now,
                // has other samplers than what was recorded)
                ID3D11SamplerState* has = nullptr;
                of->PSGetSamplers(slot, 1, &has);
                const bool same = has == slots.set[slot];
                SafeRelease(has);
                if (!same)
                    continue;
                slots.set[slot] = wanted;
                const bool was = std::exchange(retroOwnDrawing, true);
                of->PSSetSamplers(slot, 1, &wanted);
                retroOwnDrawing = was;
                ++retroCounts[3];
            }
        }
        template <std::size_t N> struct RetroViewsHook
        {
            static inline PSSetShaderResources_t original = nullptr;
            static void __stdcall Hook(ID3D11DeviceContext* of, UINT start, UINT count,
                                       ID3D11ShaderResourceView* const* views)
            {
                original(of, start, count, views);
                if (retroTextures.load(std::memory_order_relaxed) && !retroOwnDrawing && views && count > 0 &&
                    start < RETRO_SLOTS)
                    RetroViews(of, start, std::min<UINT>(count, RETRO_SLOTS - start), views);
            }
        };
        constexpr std::size_t RETRO_PS_SET_SHADER_RESOURCES = 8;
        std::vector<void*> retroViewsHooked;  // (under retroHookMutex)

        template <std::size_t... I>
        bool RetroInstallViews(std::size_t instance, void* function, std::index_sequence<I...>)
        {
            return ((instance == I
                         ? (HookManager::CreateHook(reinterpret_cast<std::uintptr_t>(function),
                                                    reinterpret_cast<std::uintptr_t>(&RetroViewsHook<I>::Hook),
                                                    reinterpret_cast<std::uintptr_t*>(&RetroViewsHook<I>::original)),
                            true)
                         : false) ||
                    ...);
        }

        void RetroHookViews(ID3D11DeviceContext* of)
        {
            thread_local void* seen = nullptr;
            const auto function = (*reinterpret_cast<void***>(of))[RETRO_PS_SET_SHADER_RESOURCES];
            if (seen == function)
                return;
            seen = function;
            std::lock_guard lock(retroHookMutex);
            if (std::ranges::find(retroViewsHooked, function) != retroViewsHooked.end())
                return;
            const auto instance = retroViewsHooked.size();
            retroViewsHooked.push_back(function);
            try
            {
                if (RetroInstallViews(instance, function, std::make_index_sequence<6>{}))
                    LOG_DEBUG("D3D11: a context's PSSetShaderResources at {:#x} is hooked, for the Retro look's small "
                              "textures (hook {})",
                              reinterpret_cast<std::uintptr_t>(function), instance);
                else
                    LOG_ERROR("D3D11: more kinds of context than hooks, for the Retro look's small textures");
            }
            catch (const std::exception& e)
            {
                LOG_ERROR("D3D11: couldn't hook a context's PSSetShaderResources at {:#x}: {}",
                          reinterpret_cast<std::uintptr_t>(function), e.what());
            }
        }

        // A context's samplers set again when they aren't the look's as it is now: the game sets a sampler only when
        // it changes (and its threads' contexts keep theirs from one frame to the next), so it would go on reading
        // with the ones set before. Through the context's own PSSetSamplers, which is hooked and swaps them.
        void RetroSettle(ID3D11DeviceContext* of)
        {
            const auto textures = retroTextures.load();
            constexpr UINT MOST = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
            auto& slots = RetroSlotsOf(of);
            // (the textures bound now: how far down each may be read)
            ID3D11ShaderResourceView* views[MOST]{};
            of->PSGetShaderResources(0, MOST, views);
            for (UINT i = 0; i < MOST; ++i)
            {
                int fine = -1;
                slots.limit[i] = textures ? RetroViewLimit(views[i], fine) : RETRO_NO_LIMIT;
                slots.fine[i] = fine;
                SafeRelease(views[i]);
            }
            ID3D11SamplerState* has[MOST]{};
            of->PSGetSamplers(0, MOST, has);
            ID3D11SamplerState* own[MOST]{};
            ID3D11SamplerState* wanted[MOST]{};
            bool differs = false;
            for (UINT i = 0; i < MOST; ++i)
            {
                {
                    std::shared_lock lock(retroMutex);
                    const auto found = retroSamplersOf.find(has[i]);
                    own[i] = found != retroSamplersOf.end() ? found->second : has[i];
                }
                wanted[i] = textures ? RetroSamplerFor(of, own[i], textures, slots.limit[i], slots.fine[i]) : own[i];
                differs = differs || wanted[i] != has[i];
                slots.original[i] = own[i];
                slots.set[i] = wanted[i];
            }
            if (differs)
            {
                const bool was = std::exchange(retroOwnDrawing, true);
                of->PSSetSamplers(0, MOST, wanted);
                retroOwnDrawing = was;
                ++retroCounts[2];
            }
            for (auto& sampler : has)
                SafeRelease(sampler);
        }

        // A context about to draw: settled once by each thread after the look changed (and when the thread draws with
        // another context than its last)
        void RetroSettleDraw(ID3D11DeviceContext* of)
        {
            thread_local ID3D11DeviceContext* seen = nullptr;
            thread_local int seenTextures = 0;
            const auto textures = retroTextures.load(std::memory_order_relaxed);
            if ((seen == of && seenTextures == textures) || retroOwnDrawing)
                return;
            seen = of;
            seenTextures = textures;
            RetroHookSamplers(of);
            RetroHookViews(of);
            RetroSettle(of);
            static std::atomic<std::uint64_t> told = 0;
            const auto now = GetTickCount64();
            auto last = told.load();
            if (textures && now - last > 3000 && told.compare_exchange_strong(last, now))
                LOG_DEBUG("D3D11: the Retro look, since the last: {} samplers set, {} of them swapped, {} contexts "
                          "settled at a draw, {} set again for a small texture",
                          retroCounts[0].exchange(0), retroCounts[1].exchange(0), retroCounts[2].exchange(0),
                          retroCounts[3].exchange(0));
        }
        // ---- Surfaces' views ---------------------------------------------------------------------------------------
        //
        // (SetSurfaceViews) The draws of surfaces whose buffers the caller made: found by the index buffer bound, and
        // for each, the views bound for the draw looked at, and put back for the surface's own where they're another
        // material's (see the header). Looked at only where the draw's index count is one of the surfaces' (a bitmap,
        // so the thousands of other draws a frame cost a test), and a few others now and then for the views of the
        // surfaces' pictures, to find where the surfaces are drawn if not as expected.
        constexpr std::size_t SURFACE_COUNTS = 3u * 65536u;  // the most an index count is: three a triangle, 16 bits of them
        constexpr UINT SURFACE_SLOTS = 32;
        constexpr std::size_t SURFACE_SIGNATURES = 6;  // the ways of binding each surface keeps to report
        constexpr int SURFACE_LOOKS = 400;             // draws looked at that aren't a surface's, between two takes
        constexpr int SURFACE_OTHERS = 40;             // those reported, in all
        struct SurfaceTable
        {
            std::vector<SurfaceViews> surfaces;
            std::unordered_map<void*, std::uint32_t> byBuffer;  // index buffer -> surface
            std::unordered_map<void*, std::uint32_t> kinds;     // view -> sampler's name hash (0: more than one)
            std::unique_ptr<std::atomic<std::uint32_t>[]> draws;
            std::unique_ptr<std::atomic<std::uint32_t>[]> swapped;
            std::unique_ptr<std::atomic<std::uint64_t>[]> signatures;  // SURFACE_SIGNATURES a surface
            std::mutex mutex;                                          // (the lists below, and `seen`)
            std::vector<SurfaceBinding> bindings;
            std::vector<SurfaceBinding> others;
            std::unordered_set<std::uint64_t> seen;
            std::atomic<int> othersLeft = SURFACE_OTHERS;
            std::atomic<int> looksLeft = SURFACE_LOOKS;
            std::atomic<std::uint32_t> looked = 0;
        };
        std::atomic<bool> surfacesActive = false;
        std::shared_mutex surfaceLock;  // (surfaceTable: replaced whole, read by whichever thread draws one)
        std::shared_ptr<SurfaceTable> surfaceTable;
        // The index counts of the surfaces' draws, a byte each: read by every indexed draw of every thread, with no
        // lock (while the table is being replaced a draw may see the old ones or the new: it's looked at again under
        // the lock). Set by SetSurfaceViews.
        std::array<std::atomic<std::uint8_t>, SURFACE_COUNTS> surfaceCounts{};

        BoundView DescribeView(UINT slot, ID3D11ShaderResourceView* view)
        {
            BoundView bound;
            bound.slot = slot;
            bound.view = view;
            D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
            view->GetDesc(&viewDesc);
            bound.format = static_cast<std::uint32_t>(viewDesc.Format);
            ID3D11Resource* resource = nullptr;
            view->GetResource(&resource);
            if (resource)
            {
                ID3D11Texture2D* texture = nullptr;
                if (SUCCEEDED(resource->QueryInterface(IID_PPV_ARGS(&texture))) && texture)
                {
                    D3D11_TEXTURE2D_DESC desc{};
                    texture->GetDesc(&desc);
                    bound.width = desc.Width;
                    bound.height = desc.Height;
                    if (!bound.format)
                        bound.format = static_cast<std::uint32_t>(desc.Format);
                    texture->Release();
                }
                resource->Release();
            }
            return bound;
        }

        // A draw of a surface, around the game's call: the views put back for the surface's own are set as they were
        // when it ends (the game keeps its own record of what it has bound, and wouldn't set them again)
        struct SurfaceDrawGuard
        {
            ID3D11DeviceContext* of;
            ID3D11ShaderResourceView* held[SURFACE_SLOTS] = {};  // what was bound (references kept to the end)
            std::uint32_t put = 0;                               // the slots set to something else
            explicit SurfaceDrawGuard(ID3D11DeviceContext* context) : of(context) {}
            SurfaceDrawGuard(const SurfaceDrawGuard&) = delete;
            SurfaceDrawGuard& operator=(const SurfaceDrawGuard&) = delete;
            ~SurfaceDrawGuard()
            {
                if (put)
                {
                    const bool was = std::exchange(retroOwnDrawing, true);
                    for (UINT slot = 0; slot < SURFACE_SLOTS; ++slot)
                        if (put & (1u << slot))
                            of->PSSetShaderResources(slot, 1, &held[slot]);
                    retroOwnDrawing = was;
                }
                for (auto& view : held)
                    SafeRelease(view);
            }
        };

        // (the first of a draw's arguments: its index count)
        template <typename First, typename... Rest> UINT SurfaceIndexCount(First first, Rest...)
        {
            return static_cast<UINT>(first);
        }

        // Before a draw of a context with `indexCount` indices: looks at what it draws, and sets the views right
        void SurfaceBefore(ID3D11DeviceContext* of, UINT indexCount, SurfaceDrawGuard& guard)
        {
            const bool counted = indexCount < SURFACE_COUNTS && surfaceCounts[indexCount].load(std::memory_order_relaxed);
            thread_local std::uint32_t drawsSeen = 0;
            const bool sampled = !counted && (++drawsSeen & 63u) == 0;
            if (!counted && !sampled)
                return;
            std::shared_ptr<SurfaceTable> table;
            {
                std::shared_lock lock(surfaceLock);
                table = surfaceTable;
            }
            if (!table)
                return;
            ID3D11Buffer* indices = nullptr;
            std::uint32_t surface = ~0u;
            if (counted)
            {
                DXGI_FORMAT format{};
                UINT offset = 0;
                of->IAGetIndexBuffer(&indices, &format, &offset);
                if (indices)
                    if (const auto found = table->byBuffer.find(indices); found != table->byBuffer.end())
                        surface = found->second;
                table->looked.fetch_add(1, std::memory_order_relaxed);
            }
            else
            {
                // (a draw looked at in passing: whose index buffer it is is read only if it binds one of the pictures)
            }
            const bool ours = surface != ~0u;
            if (!ours && table->looksLeft.fetch_sub(1, std::memory_order_relaxed) <= 0)
            {
                SafeRelease(indices);
                return;
            }
            const bool was = std::exchange(retroOwnDrawing, true);
            of->PSGetShaderResources(0, SURFACE_SLOTS, guard.held);
            retroOwnDrawing = was;

            if (!ours)
            {
                // a draw that isn't a surface's, with one of the surfaces' pictures bound: reported (once for each way)
                bool any = false;
                std::uint64_t signature = 1469598103934665603ull;
                for (UINT slot = 0; slot < SURFACE_SLOTS; ++slot)
                    if (guard.held[slot] && table->kinds.contains(guard.held[slot]))
                        any = true;
                if (any && table->othersLeft.load(std::memory_order_relaxed) > 0)
                {
                    if (!indices)
                    {
                        DXGI_FORMAT format{};
                        UINT offset = 0;
                        of->IAGetIndexBuffer(&indices, &format, &offset);
                    }
                    ID3D11Buffer* vertices = nullptr;
                    UINT stride = 0, offset = 0;
                    of->IAGetVertexBuffers(0, 1, &vertices, &stride, &offset);
                    signature = (signature ^ reinterpret_cast<std::uintptr_t>(indices)) * 1099511628211ull;
                    signature = (signature ^ reinterpret_cast<std::uintptr_t>(vertices)) * 1099511628211ull;
                    signature = (signature ^ indexCount) * 1099511628211ull;
                    for (UINT slot = 0; slot < SURFACE_SLOTS; ++slot)
                        if (guard.held[slot])
                        {
                            signature = (signature ^ slot) * 1099511628211ull;
                            signature = (signature ^ reinterpret_cast<std::uintptr_t>(guard.held[slot])) * 1099511628211ull;
                        }
                    bool added = false;
                    {
                        std::lock_guard lock(table->mutex);
                        added = table->seen.insert(signature).second;
                    }
                    if (added && table->othersLeft.fetch_sub(1, std::memory_order_relaxed) > 0)
                    {
                        SurfaceBinding binding;
                        binding.tag = ~0u;
                        binding.indexCount = indexCount;
                        binding.indexBuffer = indices;
                        binding.vertexBuffer = vertices;
                        for (UINT slot = 0; slot < SURFACE_SLOTS; ++slot)
                            if (guard.held[slot])
                                binding.views.push_back(DescribeView(slot, guard.held[slot]));
                        std::lock_guard lock(table->mutex);
                        table->others.push_back(std::move(binding));
                    }
                    SafeRelease(vertices);
                }
                SafeRelease(indices);
                return;
            }
            SafeRelease(indices);

            // a surface's draw: the pictures of other materials put back for its own
            const auto& surfaceViews = table->surfaces[surface];
            table->draws[surface].fetch_add(1, std::memory_order_relaxed);
            std::uint64_t signature = 1469598103934665603ull;
            std::uint32_t changed = 0;
            for (UINT slot = 0; slot < SURFACE_SLOTS; ++slot)
            {
                auto* view = guard.held[slot];
                if (!view)
                    continue;
                signature = (signature ^ slot) * 1099511628211ull;
                signature = (signature ^ reinterpret_cast<std::uintptr_t>(view)) * 1099511628211ull;
                const auto kind = table->kinds.find(view);
                if (kind == table->kinds.end() || !kind->second)
                    continue;
                for (const auto& [name, place] : surfaceViews.own)
                {
                    if (name != kind->second)
                        continue;
                    void* const mine = place ? *place : nullptr;
                    if (mine && mine != view)
                    {
                        auto* wanted = static_cast<ID3D11ShaderResourceView*>(mine);
                        const bool before = std::exchange(retroOwnDrawing, true);
                        of->PSSetShaderResources(slot, 1, &wanted);
                        retroOwnDrawing = before;
                        guard.put |= 1u << slot;
                        changed |= 1u << slot;
                    }
                    break;
                }
            }
            if (changed)
                table->swapped[surface].fetch_add(1, std::memory_order_relaxed);
            // the way it was bound, kept if it's a new one of the surface's first few
            signature |= 1;
            auto* known = &table->signatures[static_cast<std::size_t>(surface) * SURFACE_SIGNATURES];
            bool isNew = false;
            for (std::size_t k = 0; k < SURFACE_SIGNATURES && !isNew; ++k)
            {
                const auto have = known[k].load(std::memory_order_relaxed);
                if (have == signature)
                    break;
                std::uint64_t empty = 0;
                if (have == 0 && known[k].compare_exchange_strong(empty, signature))
                    isNew = true;
                else if (have == 0 && empty == signature)
                    break;
            }
            if (isNew)
            {
                SurfaceBinding binding;
                binding.tag = surfaceViews.tag;
                binding.indexCount = indexCount;
                binding.indexBuffer = surfaceViews.indexBuffer;
                for (UINT slot = 0; slot < SURFACE_SLOTS; ++slot)
                    if (guard.held[slot])
                    {
                        auto described = DescribeView(slot, guard.held[slot]);
                        described.swapped = (changed & (1u << slot)) != 0;
                        binding.views.push_back(described);
                    }
                std::lock_guard lock(table->mutex);
                table->bindings.push_back(std::move(binding));
            }
        }

#ifdef IRIS_RT
        template <class Draw> void RunEffectDraw(ID3D11DeviceContext* ctx, Draw draw);
#endif
        // A draw of a context, hooked: Slot its place in the context's functions, N 0 the device's context's and 1 the
        // deferred ones' (each calls only what it replaced)
        template <std::size_t Slot, std::size_t N, typename... Args> struct RetroDraw
        {
            static inline void(__stdcall* original)(ID3D11DeviceContext*, Args...) = nullptr;
            static void __stdcall Hook(ID3D11DeviceContext* of, Args... args)
            {
                RetroSettleDraw(of);
                if constexpr (Slot == 12 || Slot == 20)  // DrawIndexed, DrawIndexedInstanced
                {
                    if (surfacesActive.load(std::memory_order_relaxed) && !retroOwnDrawing)
                    {
                        SurfaceDrawGuard guard(of);
                        SurfaceBefore(of, SurfaceIndexCount(args...), guard);
                        original(of, args...);
                        return;
                    }
                }
#ifdef IRIS_RT
                // (the game's effects drawn again for the ray traced picture's effect layer)
                if (of == context && !retroOwnDrawing)
                    RunEffectDraw(of, [&] { original(of, args...); });
                else
#endif
                    original(of, args...);
            }
            static void Install(void** vtable, void** other)
            {
                // (the same function as the other kind's: hooked already)
                if (other && other[Slot] == vtable[Slot])
                    return;
                HookManager::CreateHook(reinterpret_cast<std::uintptr_t>(vtable[Slot]),
                                        reinterpret_cast<std::uintptr_t>(&Hook),
                                        reinterpret_cast<std::uintptr_t*>(&original));
            }
        };
        template <std::size_t N> void RetroDrawsInstall(void** vtable, void** other)
        {
            RetroDraw<12, N, UINT, UINT, INT>::Install(vtable, other);              // DrawIndexed
            RetroDraw<13, N, UINT, UINT>::Install(vtable, other);                   // Draw
            RetroDraw<20, N, UINT, UINT, UINT, INT, UINT>::Install(vtable, other);  // DrawIndexedInstanced
            RetroDraw<21, N, UINT, UINT, UINT, UINT>::Install(vtable, other);       // DrawInstanced
        }

        // Hooks the game's context's and a deferred context's, once
        void HookRetro()
        {
            static bool tried = false;
            if (std::exchange(tried, true) || !context || !device)
                return;
            try
            {
                const auto ownTable = *reinterpret_cast<void***>(context);
                RetroHookSamplers(context);
                RetroHookViews(context);
                RetroDrawsInstall<0>(ownTable, nullptr);
                ID3D11DeviceContext* deferred = nullptr;
                if (SUCCEEDED(device->CreateDeferredContext(0, &deferred)) && deferred)
                {
                    RetroHookSamplers(deferred);
                    RetroHookViews(deferred);
                    RetroDrawsInstall<1>(*reinterpret_cast<void***>(deferred), ownTable);
                    deferred->Release();
                }
                LOG_DEBUG("D3D11: the contexts' samplers and draws are hooked, for the Retro look");
            }
            catch (const std::exception& e)
            {
                LOG_ERROR("D3D11: couldn't hook the contexts' draws, the Retro look's textures stay as they are: {}",
                          e.what());
            }
        }

        // ---- Pictures of models -----------------------------------------------------------------------------------
        //
        // The prop browser's tiles: each model drawn on its own into a small picture of ours (with four samples a
        // pixel, then made one), from in front, a little to its side and above, its triangles lit by a light from
        // over the camera's shoulder, both sides, with its colour map where the game has it loaded (else grey). Its
        // shape is the game's (GetModelMesh); a few are drawn a frame, the rest asked for again the next. Kept by
        // name, the least lately shown let go past MAX_THUMBNAILS.
        constexpr UINT THUMBNAIL_SIZE = 160;
        constexpr std::size_t MAX_THUMBNAILS = 600;
        constexpr int THUMBNAILS_PER_FRAME = 3;
        constexpr char THUMBNAIL_SHADER[] = R"(
cbuffer Thumbnail : register(b0)
{
    float4x4 viewProjection;
    float4 light;   // towards the light
    float4 look;    // x: whether it has its texture
};
struct VS_IN { float3 pos : POSITION; float3 normal : NORMAL; float2 uv : TEXCOORD0; };
struct VS_OUT { float4 pos : SV_POSITION; float3 normal : NORMAL; float2 uv : TEXCOORD0; };
VS_OUT vs(VS_IN input)
{
    VS_OUT output;
    output.pos = mul(viewProjection, float4(input.pos, 1.0f));
    output.normal = input.normal;
    output.uv = input.uv;
    return output;
}
Texture2D colorMap : register(t0);
SamplerState wrapSampler : register(s0);
float4 ps(VS_OUT input) : SV_Target
{
    float4 color = look.x > 0.5f ? colorMap.Sample(wrapSampler, input.uv) : float4(0.62f, 0.62f, 0.62f, 1.0f);
    clip(color.a - 0.25f);
    float facing = abs(dot(normalize(input.normal), light.xyz));
    return float4(color.rgb * (0.38f + 0.72f * facing), 1.0f);
}
)";
        struct Thumbnail
        {
            ID3D11Texture2D* texture = nullptr;
            ID3D11ShaderResourceView* view = nullptr;
            ULONGLONG shown = 0;
        };
        std::unordered_map<std::string, Thumbnail> thumbnails;
        std::set<std::string> thumbnailsFailed;  // (no shape: not asked again)
        ID3D11VertexShader* thumbnailVertexShader = nullptr;
        ID3D11PixelShader* thumbnailPixelShader = nullptr;
        ID3D11InputLayout* thumbnailLayout = nullptr;
        ID3D11Buffer* thumbnailConstants = nullptr;
        ID3D11SamplerState* thumbnailSampler = nullptr;
        ID3D11RasterizerState* thumbnailRasterizer = nullptr;
        ID3D11DepthStencilState* thumbnailDepthState = nullptr;
        ID3D11BlendState* thumbnailBlend = nullptr;
        ID3D11Texture2D* thumbnailTarget = nullptr;  // four samples a pixel
        ID3D11RenderTargetView* thumbnailTargetView = nullptr;
        ID3D11Texture2D* thumbnailDepth = nullptr;
        ID3D11DepthStencilView* thumbnailDepthView = nullptr;
        bool thumbnailTried = false;
        int thumbnailFrame = -1, thumbnailsThisFrame = 0;

        void ForgetThumbnails()
        {
            for (auto& [name, thumbnail] : thumbnails)
            {
                SafeRelease(thumbnail.view);
                SafeRelease(thumbnail.texture);
            }
            thumbnails.clear();
            thumbnailsFailed.clear();
            SafeRelease(thumbnailVertexShader);
            SafeRelease(thumbnailPixelShader);
            SafeRelease(thumbnailLayout);
            SafeRelease(thumbnailConstants);
            SafeRelease(thumbnailSampler);
            SafeRelease(thumbnailRasterizer);
            SafeRelease(thumbnailDepthState);
            SafeRelease(thumbnailBlend);
            SafeRelease(thumbnailTargetView);
            SafeRelease(thumbnailTarget);
            SafeRelease(thumbnailDepthView);
            SafeRelease(thumbnailDepth);
            thumbnailTried = false;
        }

        bool MakeThumbnailRenderer()
        {
            if (std::exchange(thumbnailTried, true))
                return thumbnailPixelShader != nullptr;
            const auto compile = [](const char* entry, const char* target, ID3DBlob*& code) {
                ID3DBlob* errors = nullptr;
                const auto result = GuardedCompile(THUMBNAIL_SHADER, sizeof(THUMBNAIL_SHADER) - 1, "Thumbnail", nullptr,
                                                    nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
                if (FAILED(result))
                    LOG_ERROR("Couldn't compile the models' pictures' {} ({})", entry,
                              errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
                SafeRelease(errors);
                return SUCCEEDED(result);
            };
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* pixelCode = nullptr;
            bool made = compile("vs", "vs_4_0", vertexCode) && compile("ps", "ps_4_0", pixelCode);
            made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(),
                                                                vertexCode->GetBufferSize(), nullptr,
                                                                &thumbnailVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(),
                                                               nullptr, &thumbnailPixelShader));
            const D3D11_INPUT_ELEMENT_DESC elements[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            };
            made = made && SUCCEEDED(device->CreateInputLayout(elements, 3, vertexCode->GetBufferPointer(),
                                                               vertexCode->GetBufferSize(), &thumbnailLayout));
            SafeRelease(vertexCode);
            SafeRelease(pixelCode);
            D3D11_BUFFER_DESC constantsDesc{};
            constantsDesc.ByteWidth = sizeof(float) * 24;
            constantsDesc.Usage = D3D11_USAGE_DYNAMIC;
            constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            constantsDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &thumbnailConstants));
            D3D11_SAMPLER_DESC samplerDesc{};
            samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
            samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
            made = made && SUCCEEDED(device->CreateSamplerState(&samplerDesc, &thumbnailSampler));
            D3D11_RASTERIZER_DESC rasterizerDesc{};
            rasterizerDesc.FillMode = D3D11_FILL_SOLID;
            rasterizerDesc.CullMode = D3D11_CULL_NONE;
            rasterizerDesc.DepthClipEnable = TRUE;
            rasterizerDesc.MultisampleEnable = TRUE;
            made = made && SUCCEEDED(device->CreateRasterizerState(&rasterizerDesc, &thumbnailRasterizer));
            D3D11_DEPTH_STENCIL_DESC depthDesc{};
            depthDesc.DepthEnable = TRUE;
            depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
            depthDesc.DepthFunc = D3D11_COMPARISON_LESS;
            made = made && SUCCEEDED(device->CreateDepthStencilState(&depthDesc, &thumbnailDepthState));
            D3D11_BLEND_DESC blendDesc{};
            blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            made = made && SUCCEEDED(device->CreateBlendState(&blendDesc, &thumbnailBlend));
            D3D11_TEXTURE2D_DESC targetDesc{};
            targetDesc.Width = targetDesc.Height = THUMBNAIL_SIZE;
            targetDesc.MipLevels = 1;
            targetDesc.ArraySize = 1;
            targetDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            targetDesc.SampleDesc.Count = 4;
            targetDesc.Usage = D3D11_USAGE_DEFAULT;
            targetDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
            made = made && SUCCEEDED(device->CreateTexture2D(&targetDesc, nullptr, &thumbnailTarget)) &&
                   SUCCEEDED(device->CreateRenderTargetView(thumbnailTarget, nullptr, &thumbnailTargetView));
            targetDesc.Format = DXGI_FORMAT_D32_FLOAT;
            targetDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
            made = made && SUCCEEDED(device->CreateTexture2D(&targetDesc, nullptr, &thumbnailDepth)) &&
                   SUCCEEDED(device->CreateDepthStencilView(thumbnailDepth, nullptr, &thumbnailDepthView));
            if (!made)
            {
                LOG_ERROR("Couldn't make what the models' pictures are drawn with: the prop browser has none");
                ForgetThumbnails();
                thumbnailTried = true;
                return false;
            }
            return true;
        }

        // the game's texture as one to draw with (a reference of our own): none while it isn't one, or is going
        // (its streaming swaps textures on its own thread)
        ID3D11ShaderResourceView* TakeGameTexture(void* const* where)
        {
            __try
            {
                if (!where || IsBadReadPtr(where, sizeof(void*)))
                    return nullptr;
                const auto unknown = static_cast<IUnknown*>(*where);
                if (!unknown || IsBadReadPtr(unknown, sizeof(void*)))
                    return nullptr;
                ID3D11ShaderResourceView* view = nullptr;
                if (FAILED(unknown->QueryInterface(__uuidof(ID3D11ShaderResourceView), reinterpret_cast<void**>(&view))) ||
                    !view)
                    return nullptr;
                D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
                view->GetDesc(&desc);
                if (desc.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
                {
                    view->Release();
                    return nullptr;
                }
                return view;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return nullptr;
            }
        }

        // draws a model's picture; false if it can't be
        bool DrawThumbnail(const Types::ModelMesh& mesh, Thumbnail& made)
        {
            // its triangles, each corner with the triangle's facing
            struct Vertex
            {
                glm::vec3 position, normal;
                glm::vec2 uv;
            };
            std::vector<Vertex> vertices;
            std::vector<std::pair<UINT, UINT>> ranges;  // each surface's: first, count
            glm::vec3 mins(FLT_MAX), maxs(-FLT_MAX);
            for (const auto& surface : mesh.surfaces)
            {
                const auto first = static_cast<UINT>(vertices.size());
                for (std::size_t i = 0; i + 2 < surface.positions.size(); i += 3)
                {
                    const auto& a = surface.positions[i];
                    const auto& b = surface.positions[i + 1];
                    const auto& c = surface.positions[i + 2];
                    auto normal = glm::cross(b - a, c - a);
                    const auto length = glm::length(normal);
                    normal = length > 1e-8f ? normal / length : glm::vec3(0.0f, 0.0f, 1.0f);
                    for (int k = 0; k < 3; ++k)
                    {
                        const auto& p = surface.positions[i + k];
                        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                            return false;
                        auto uv = surface.uvs[i + k];
                        if (!std::isfinite(uv.x) || !std::isfinite(uv.y))
                            uv = glm::vec2(0.0f);
                        vertices.push_back({p, normal, uv});
                        mins = glm::min(mins, p);
                        maxs = glm::max(maxs, p);
                    }
                }
                ranges.emplace_back(first, static_cast<UINT>(vertices.size()) - first);
            }
            if (vertices.empty() || !std::isfinite(mins.x))
                return false;

            D3D11_BUFFER_DESC bufferDesc{};
            bufferDesc.ByteWidth = static_cast<UINT>(vertices.size() * sizeof(Vertex));
            bufferDesc.Usage = D3D11_USAGE_IMMUTABLE;
            bufferDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA data{vertices.data(), 0, 0};
            ID3D11Buffer* buffer = nullptr;
            if (FAILED(device->CreateBuffer(&bufferDesc, &data, &buffer)))
                return false;

            // from in front of it (its +x), a little to its side and above, all of it in the picture
            const auto centre = (mins + maxs) * 0.5f;
            float radius = 0.0f;
            for (const auto& vertex : vertices)
                radius = std::max(radius, glm::distance(vertex.position, centre));
            radius = std::max(radius, 0.5f);
            const float yaw = glm::radians(35.0f), pitch = glm::radians(22.0f);
            const glm::vec3 toward(std::cos(yaw) * std::cos(pitch), std::sin(yaw) * std::cos(pitch), std::sin(pitch));
            const float fov = glm::radians(30.0f);
            const float distance = radius / std::sin(fov * 0.5f) * 1.02f;
            const auto eye = centre + toward * distance;
            const auto viewMatrix = glm::lookAtRH(eye, centre, glm::vec3(0.0f, 0.0f, 1.0f));
            const auto projection = glm::perspectiveRH_ZO(fov, 1.0f, std::max(distance - radius * 1.5f, 0.1f),
                                                          distance + radius * 1.5f);
            const auto viewProjection = projection * viewMatrix;
            const auto light = glm::normalize(toward + glm::vec3(0.0f, 0.0f, 0.8f) +
                                              glm::cross(glm::vec3(0.0f, 0.0f, 1.0f), toward) * 0.5f);

            // the picture it's kept in
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = THUMBNAIL_SIZE;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &made.texture)) ||
                FAILED(device->CreateShaderResourceView(made.texture, nullptr, &made.view)))
            {
                SafeRelease(made.view);
                SafeRelease(made.texture);
                buffer->Release();
                return false;
            }

            ContextState state;
            state.Save();
            ID3D11Buffer* savedVertexConstants = nullptr;
            context->VSGetConstantBuffers(0, 1, &savedVertexConstants);
            ID3D11Buffer* savedVertexBuffer = nullptr;
            UINT savedStride = 0, savedOffset = 0;
            context->IAGetVertexBuffers(0, 1, &savedVertexBuffer, &savedStride, &savedOffset);

            const float clear[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            context->ClearRenderTargetView(thumbnailTargetView, clear);
            context->ClearDepthStencilView(thumbnailDepthView, D3D11_CLEAR_DEPTH, 1.0f, 0);
            context->OMSetRenderTargets(1, &thumbnailTargetView, thumbnailDepthView);
            const float blendFactor[4]{};
            context->OMSetBlendState(thumbnailBlend, blendFactor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(thumbnailDepthState, 0);
            D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(THUMBNAIL_SIZE), static_cast<float>(THUMBNAIL_SIZE),
                                    0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(thumbnailRasterizer);
            context->IASetInputLayout(thumbnailLayout);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            const UINT stride = sizeof(Vertex), offset = 0;
            context->IASetVertexBuffers(0, 1, &buffer, &stride, &offset);
            context->VSSetShader(thumbnailVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(thumbnailPixelShader, nullptr, 0);
            context->VSSetConstantBuffers(0, 1, &thumbnailConstants);
            context->PSSetConstantBuffers(0, 1, &thumbnailConstants);
            context->PSSetSamplers(0, 1, &thumbnailSampler);
            for (std::size_t s = 0; s < mesh.surfaces.size() && s < ranges.size(); ++s)
            {
                if (ranges[s].second == 0)
                    continue;
                auto texture = TakeGameTexture(mesh.surfaces[s].texture);
                float values[24]{};
                std::memcpy(values, &viewProjection[0][0], sizeof(float) * 16);
                values[16] = light.x;
                values[17] = light.y;
                values[18] = light.z;
                values[20] = texture ? 1.0f : 0.0f;
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(context->Map(thumbnailConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                {
                    std::memcpy(mapped.pData, values, sizeof(values));
                    context->Unmap(thumbnailConstants, 0);
                    ID3D11ShaderResourceView* views[1] = {texture};
                    context->PSSetShaderResources(0, 1, views);
                    context->Draw(ranges[s].second, ranges[s].first);
                }
                SafeRelease(texture);
            }
            ID3D11ShaderResourceView* none[1] = {};
            context->PSSetShaderResources(0, 1, none);
            context->ResolveSubresource(made.texture, 0, thumbnailTarget, 0, DXGI_FORMAT_R8G8B8A8_UNORM);

            context->VSSetConstantBuffers(0, 1, &savedVertexConstants);
            SafeRelease(savedVertexConstants);
            context->IASetVertexBuffers(0, 1, &savedVertexBuffer, &savedStride, &savedOffset);
            SafeRelease(savedVertexBuffer);
            state.Restore();
            buffer->Release();
            return true;
        }

        void* ModelThumbnail(const std::string& model)
        {
            if (!device || !context)
                return nullptr;
            if (const auto found = thumbnails.find(model); found != thumbnails.end())
            {
                found->second.shown = GetTickCount64();
                return found->second.view;
            }
            if (thumbnailsFailed.contains(model))
                return nullptr;
            // (a few a frame)
            if (const auto frame = ImGui::GetFrameCount(); frame != thumbnailFrame)
            {
                thumbnailFrame = frame;
                thumbnailsThisFrame = 0;
            }
            if (thumbnailsThisFrame >= THUMBNAILS_PER_FRAME || !MakeThumbnailRenderer())
                return nullptr;
            ++thumbnailsThisFrame;
            const auto mesh = Mod::GetGameInterface()->GetModelMesh(model);
            Thumbnail made;
            if (!mesh || !DrawThumbnail(*mesh, made))
            {
                thumbnailsFailed.insert(model);
                return nullptr;
            }
            // (past the most kept, the one shown least lately goes)
            if (thumbnails.size() >= MAX_THUMBNAILS)
            {
                const auto oldest = std::ranges::min_element(
                    thumbnails, [](const auto& a, const auto& b) { return a.second.shown < b.second.shown; });
                SafeRelease(oldest->second.view);
                SafeRelease(oldest->second.texture);
                thumbnails.erase(oldest);
            }
            made.shown = GetTickCount64();
            return thumbnails.emplace(model, made).first->second.view;
        }

        // ---- Image planes ------------------------------------------------------------------------------------------
        //
        // Pictures of the user's own standing in the world (Types::ActorPlacedProp::image): the game hands over where
        // each is this frame (SetImagePlanes), and each is drawn over the frame from the view the frame was drawn
        // from, behind what the depth buffer has in front of it. Their files are read once each, kept by path.
        std::mutex planesMutex;
        std::vector<ImagePlane> planes;
        std::uint64_t planesAt = 0;
        struct PlaneImage
        {
            ID3D11ShaderResourceView* view = nullptr;  // none: it couldn't be read
            float shape = 1.0f;                        // its height over its width
        };
        std::unordered_map<std::string, PlaneImage> planeImages;

        void ForgetPlaneImages()
        {
            for (auto& [path, image] : planeImages)
                SafeRelease(image.view);
            planeImages.clear();
        }

        PlaneImage& GetPlaneImage(const std::string& path)
        {
            if (const auto found = planeImages.find(path); found != planeImages.end())
                return found->second;
            // (the least used aren't told apart: all go, and those still drawn are read again)
            if (planeImages.size() >= 64)
                ForgetPlaneImages();
            auto& image = planeImages[path];
            std::string problem;
            image.view = ReadImageView(path, problem);
            if (!image.view)
            {
                LOG_ERROR("Couldn't read the image {}: {}; it isn't drawn", path, problem);
                return image;
            }
            ID3D11Resource* resource = nullptr;
            image.view->GetResource(&resource);
            ID3D11Texture2D* texture = nullptr;
            if (resource)
                resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
            SafeRelease(resource);
            if (texture)
            {
                D3D11_TEXTURE2D_DESC desc{};
                texture->GetDesc(&desc);
                image.shape = desc.Width ? static_cast<float>(desc.Height) / static_cast<float>(desc.Width) : 1.0f;
                LOG_INFO("Read the image {} ({}x{})", path, desc.Width, desc.Height);
                texture->Release();
            }
            return image;
        }

        void DrawImagePlanes(IDXGISwapChain* swapChain)
        {
            std::vector<ImagePlane> drawn;
            {
                std::lock_guard lock(planesMutex);
                // (the game stopped handing them over: out of a film)
                if (planes.empty() || GetTickCount64() - planesAt > 1000)
                    return;
                drawn = planes;
            }
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            // (not in a stream that is a picture of its own: the depth, the players on green, the lines)
            if (Components::Rendering::GetRenderingFlags() != Types::RenderingFlags_DrawEverything ||
                Components::Rendering::IsWireframe())
                return;
            {
                auto& capture = Components::CaptureManager::Get();
                if (capture.IsCapturing() && capture.MultiPassEnabled() &&
                    capture.GetCurrentPass().type != Components::PassType::Default)
                    return;
                if (!capture.IsCapturing())
                {
                    const auto menu =
                        UI::UIManager::Get().GetUIComponent<UI::CaptureMenu>(UI::Component::Component::CaptureMenu);
                    const auto& settings = capture.GetCaptureSettings();
                    if (const auto index = menu ? menu->GetDisplayPassIndex() : std::nullopt;
                        index && *index >= 0 && static_cast<std::size_t>(*index) < settings.passes.size() &&
                        settings.passes[*index].type != Components::PassType::Default)
                        return;
                }
            }
            const auto view = Mod::GetGameInterface()->GetDrawnView();
            if (!view)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur())
                return;
            if (!std::exchange(planeTried, true))
            {
                ID3DBlob* code = nullptr;
                bool made = CompileBlurShader("planePass", "ps_4_0", code) &&
                            SUCCEEDED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(),
                                                                nullptr, &planePassShader));
                SafeRelease(code);
                D3D11_BUFFER_DESC constantsDesc{};
                constantsDesc.ByteWidth = sizeof(float) * 4 * 9;
                constantsDesc.Usage = D3D11_USAGE_DYNAMIC;
                constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                constantsDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &planeConstants));
                D3D11_BLEND_DESC blendDesc{};
                blendDesc.RenderTarget[0].BlendEnable = TRUE;
                blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
                blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
                blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
                blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
                blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
                blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
                blendDesc.RenderTarget[0].RenderTargetWriteMask =
                    D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
                made = made && SUCCEEDED(device->CreateBlendState(&blendDesc, &planeBlend));
                if (!made)
                {
                    LOG_ERROR("Couldn't make what image planes are drawn with; they aren't drawn");
                    SafeRelease(planePassShader);
                    SafeRelease(planeConstants);
                    SafeRelease(planeBlend);
                }
            }
            if (!planePassShader || !planeConstants || !planeBlend)
                return;

            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            D3D11_TEXTURE2D_DESC backDesc{};
            backBuffer->GetDesc(&backDesc);
            backBuffer->Release();
            const float width = static_cast<float>(backDesc.Width);
            const float height = static_cast<float>(backDesc.Height);
            if (width < 1.0f || height < 1.0f)
                return;
            // (the frame as it is, for the light of what a wrapped one lies on)
            const bool wantsFrame =
                std::ranges::any_of(drawn, [](const ImagePlane& plane) { return plane.wraps && plane.sceneLight > 0.0f; });
            bool hasFrame = false;
            if (wantsFrame)
            {
                ID3D11Texture2D* source = nullptr;
                if (SUCCEEDED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&source))))
                {
                    hasFrame = CopyFrameForBlur(source);
                    source->Release();
                }
            }

            // the view the frame was drawn from: forward, to the right and up, and how wide it sees
            const auto forward = glm::normalize(view->forward);
            const auto up = glm::normalize(view->up);
            const auto right = glm::normalize(glm::cross(forward, up));
            const float tanX = std::tan(glm::radians(std::clamp(view->fov, 1.0f, 179.0f)) * 0.5f);
            const float tanY = view->tanHalfFovY > 0.0f ? view->tanHalfFovY : tanX * height / width;

            // the scene's depth, for what is in front of a plane (none: drawn over everything)
            const auto [where, zNear] = Components::LensFlare::GetDepthBuffer();
            const auto hardwareView = (depthMode == 1 || depthMode == 2) ? UsableDepth(where, "depth buffer") : nullptr;
            BlurConstants constants{};
            constants.pixel[0] = 1.0f / width;
            constants.pixel[1] = 1.0f / height;
            constants.depthMode = depthMode == 1 ? 1.0f : 2.0f;
            constants.zNear = std::max(zNear, 0.001f);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(blurConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(blurConstants, 0);

            // the farthest first, so a nearer one is drawn over it
            std::ranges::sort(drawn, [&](const ImagePlane& a, const ImagePlane& b) {
                return glm::distance2(a.centre, view->position) > glm::distance2(b.centre, view->position);
            });

            ContextState state;
            state.Save();
            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            context->OMSetRenderTargets(1, &backBufferView, nullptr);
            const float blendFactor[4]{};
            context->OMSetBlendState(planeBlend, blendFactor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(blurVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            ID3D11SamplerState* samplers[2] = {blurSampler, pointSampler};
            context->PSSetSamplers(0, 2, samplers);
            ID3D11Buffer* buffers[2] = {blurConstants, planeConstants};
            context->PSSetConstantBuffers(0, 2, buffers);
            context->PSSetShader(planePassShader, nullptr, 0);
            for (const auto& plane : drawn)
            {
                auto& image = GetPlaneImage(plane.file);
                if (!image.view || plane.width <= 0.0f || plane.opacity <= 0.0f)
                    continue;
                // its two edges from the centre: as it stands, or turned to the camera
                auto across = plane.facesCamera ? right : glm::normalize(plane.right);
                auto upward = plane.facesCamera ? up : glm::normalize(plane.up);
                if (!std::isfinite(across.x) || !std::isfinite(upward.x))
                    continue;
                across *= plane.width * 0.5f;
                upward *= plane.width * 0.5f * image.shape * std::clamp(plane.stretch, 0.001f, 1000.0f);
                const auto four = [](const glm::vec3& v, float w = 0.0f) { return glm::vec4(v, w); };
                const glm::vec4 values[9] = {four(view->position),
                                             four(forward),
                                             four(right),
                                             four(up),
                                             glm::vec4(tanX, tanY, hardwareView ? 1.0f : 0.0f,
                                                       std::max(plane.reach, 0.1f)),
                                             four(plane.centre),
                                             four(across),
                                             four(upward),
                                             glm::vec4(std::clamp(plane.opacity, 0.0f, 1.0f),
                                                       std::max(plane.brightness, 0.0f), plane.wraps ? 1.0f : 0.0f,
                                                       hasFrame ? std::clamp(plane.sceneLight, 0.0f, 1.0f) : 0.0f)};
                if (FAILED(context->Map(planeConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                    continue;
                std::memcpy(mapped.pData, values, sizeof(values));
                context->Unmap(planeConstants, 0);
                // (the picture where the shader reads it: planeImage's register, t7)
                ID3D11ShaderResourceView* views[8] = {hasFrame ? blurFrameView : nullptr, nullptr, nullptr, hardwareView,
                                                      nullptr, nullptr, nullptr, image.view};
                context->PSSetShaderResources(0, 8, views);
                context->Draw(3, 0);
            }
            ID3D11ShaderResourceView* none[8] = {};
            context->PSSetShaderResources(0, 8, none);
            state.Restore();
        }

        // the picture in big pixels, into the frame's back buffer
        void DrawRetro(IDXGISwapChain* swapChain)
        {
            const auto size = retroPixelSize.load();
            if (size <= 1)
                return;
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur())
                return;
            if (!std::exchange(retroShaderTried, true))
            {
                ID3DBlob* code = nullptr;
                if (!CompileBlurShader("retroPass", "ps_4_0", code) ||
                    FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                     &retroPassShader)))
                {
                    LOG_ERROR("Couldn't make the Retro look's shader");
                    retroPassShader = nullptr;
                }
                SafeRelease(code);
            }
            if (!retroPassShader)
                return;
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;
            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(blurFrameDesc.Height);
            BlurConstants constants{};
            // (as big on a larger picture: sized for one 1080 high)
            constants.focus = std::max(static_cast<float>(size) * height / 1080.0f, 1.0f);
            constants.pixel[0] = 1.0f / std::max(width, 1.0f);
            constants.pixel[1] = 1.0f / std::max(height, 1.0f);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(blurConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(blurConstants, 0);

            ContextState state;
            state.Save();
            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            context->OMSetRenderTargets(1, &backBufferView, nullptr);
            const float blendFactor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, blendFactor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(blurVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            ID3D11SamplerState* samplers[2] = {blurSampler, pointSampler};
            context->PSSetSamplers(0, 2, samplers);
            context->PSSetConstantBuffers(0, 1, &blurConstants);
            ID3D11ShaderResourceView* views[1] = {blurFrameView};
            context->PSSetShaderResources(0, 1, views);
            context->PSSetShader(retroPassShader, nullptr, 0);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[1] = {};
            context->PSSetShaderResources(0, 1, none);
            state.Restore();
        }

        // The aperture image ready to draw with: its picture read (again when its file changes) and made a shape (again
        // when its turn or Invert does) and put on the card. False when there is none to use, and why is said in the
        // editor: the bokeh is round then.
        bool PrepareAperture()
        {
            namespace Samples = Components::ApertureSamples;
            const auto wanted = Components::ApertureImage::GetSettings();
            if (wanted.imagePath.empty())
            {
                // (none chosen: nothing to say, and nothing kept)
                if (!aperturePath.empty())
                    ForgetAperture();
                return false;
            }
            if (wanted.imagePath != aperturePath)
            {
                ForgetAperture();
                aperturePath = wanted.imagePath;
                Components::ApertureImage::SetImageError(wanted.imagePath, std::string());
                std::string problem;
                if (!ReadSmallImage(wanted.imagePath, Samples::MAX_SOURCE_SIDE, apertureSource, apertureSourceWidth,
                                    apertureSourceHeight, problem))
                {
                    LOG_ERROR("Couldn't read the aperture image {}: {}", wanted.imagePath, problem);
                    Components::ApertureImage::SetImageError(wanted.imagePath, problem);
                    return false;
                }
                LOG_INFO("Read the aperture image {} ({}x{})", wanted.imagePath, apertureSourceWidth,
                         apertureSourceHeight);
            }
            // (one that couldn't be read is said so, and not tried again until another is chosen)
            if (apertureSource.empty())
                return false;
            if (apertureTried && apertureRotation == wanted.rotation && apertureInvert == wanted.invert)
                return apertureMade && apertureView;

            SafeRelease(apertureView);
            apertureTried = true;
            apertureMade = false;
            apertureRotation = wanted.rotation;
            apertureInvert = wanted.invert;
            std::string problem;
            const auto shape = Samples::Make(apertureSource.data(), apertureSourceWidth, apertureSourceHeight,
                                             wanted.rotation, wanted.invert, problem);
            if (!shape)
            {
                LOG_ERROR("The aperture image {} makes no shape: {}", wanted.imagePath, problem);
                Components::ApertureImage::SetImageError(wanted.imagePath, problem);
                return false;
            }
            Components::ApertureImage::SetImageError(wanted.imagePath, std::string());
            const auto mips = Samples::MakeMips(shape->picture);
            static_assert((Samples::SIDE >> (Samples::MIP_LEVELS - 1)) == 1, "the mips go down to one texel");
            D3D11_SUBRESOURCE_DATA data[Samples::MIP_LEVELS]{};
            UINT side = Samples::SIDE;
            for (std::size_t level = 0; level < mips.size() && level < std::size(data); ++level)
            {
                data[level].pSysMem = mips[level].data();
                data[level].SysMemPitch = side;
                side = std::max(side / 2, 1u);
            }
            D3D11_TEXTURE2D_DESC description{};
            description.Width = description.Height = Samples::SIDE;
            description.MipLevels = Samples::MIP_LEVELS;
            description.ArraySize = 1;
            description.Format = DXGI_FORMAT_R8_UNORM;
            description.SampleDesc.Count = 1;
            description.Usage = D3D11_USAGE_IMMUTABLE;
            description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ID3D11Texture2D* texture = nullptr;
            HRESULT result = device->CreateTexture2D(&description, data, &texture);
            if (SUCCEEDED(result))
                result = device->CreateShaderResourceView(texture, nullptr, &apertureView);
            SafeRelease(texture);
            if (FAILED(result) || !apertureView)
            {
                SafeRelease(apertureView);
                const auto text = std::format("it couldn't be made a texture ({:#x})", static_cast<std::uint32_t>(result));
                LOG_ERROR("The aperture image {}: {}", wanted.imagePath, text);
                Components::ApertureImage::SetImageError(wanted.imagePath, text);
                return false;
            }
            apertureTaps = shape->taps;
            apertureMade = true;
            LOG_INFO("Made the aperture image {} a bokeh shape ({:.0f}% of the disc lets light through, turned {:.0f} degrees{})",
                     wanted.imagePath, shape->lightFraction * 100.0f, wanted.rotation, wanted.invert ? ", inverted" : "");
            return true;
        }

        // The screen blur drawn into the frame's back buffer, when it's on
        void DrawScreenBlur(IDXGISwapChain* swapChain, bool picture = false)
        {
            // (the lens blur made again, all of it, once its extras didn't compile: none of it with them and the rest
            // without)
            if (lensExtrasRebuild.exchange(false))
                ReleaseScreenBlur();
            ScreenBlur blur;
            {
                std::lock_guard lock(screenBlurMutex);
                blur = picture ? pictureBlur : screenBlur;
            }
            // (the Blur section's is never the Lens, which reads back the depth)
            if (picture && blur.type == ScreenBlur::LENS)
                return;
            if (blur.type == ScreenBlur::NONE || (blur.type != ScreenBlur::LENS && blur.strength <= 0.0f))
                return;
            // (only over a demo: not the menus after one)
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur())
                return;
            ID3D11ShaderResourceView* depthView = nullptr;
            ID3D11ShaderResourceView* hardwareView = nullptr;
            if (blur.type == ScreenBlur::LENS)
            {
                depthView = UsableDepth(blur.depth, "linear depth");
                hardwareView = UsableDepth(blur.hardwareDepth, "depth buffer");
                if ((!depthView && !hardwareView) || !lensPixelShader)
                    return;
                // the focus on what it follows: its distance along the view, the pin on it (its last distance while
                // it's out of view)
                const auto focusTrack =
                    blur.trackFocus ? Components::Tracking::GetFocusTrack() : Types::ScreenTrack{};
                if (focusTrack.kind != Types::TrackKind::None)
                {
                    const auto projected = Components::Tracking::Project(focusTrack);
                    if (projected)
                    {
                        trackedFocusDepth = projected->depth;
                        blur.pointX = std::clamp(projected->uv.x, 0.0f, 1.0f);
                        blur.pointY = std::clamp(projected->uv.y, 0.0f, 1.0f);
                    }
                    {
                        std::lock_guard lock(probeMutex);
                        trackedFocus = projected ? std::optional(projected->uv) : std::nullopt;
                    }
                    if (trackedFocusDepth > 0.0f)
                        blur.focusDistance = trackedFocusDepth;
                    blur.followPoint = false;
                }
                else
                {
                    std::lock_guard lock(probeMutex);
                    trackedFocus.reset();
                }
                // the second sharp point, on what its track follows: its distance along the view (its last distance
                // while it's out of view), and where it is on the picture
                const auto focusTrack2 = Components::Tracking::GetFocusTrack2();
                if (focusTrack2.kind != Types::TrackKind::None)
                {
                    const auto projected = Components::Tracking::Project(focusTrack2);
                    if (projected)
                        trackedFocus2Depth = projected->depth;
                    std::lock_guard lock(probeMutex);
                    trackedFocus2 = projected ? std::optional(projected->uv) : std::nullopt;
                }
                else
                {
                    trackedFocus2Depth = 0.0f;
                    std::lock_guard lock(probeMutex);
                    trackedFocus2.reset();
                }
                ReadProbe(depthView != nullptr, hardwareView != nullptr, blur.pointX, blur.pointY);
                ReadAutoInfo(blur.autoArea, blur.autoSize, blur.smoothing);
                if (depthMode == -1)
                    depthMode = hardwareView ? 1 : 0;
                // (a recording never has the focus tint)
                if (Components::CaptureManager::Get().IsCapturing())
                    blur.showFocus = false;
            }

            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;
            if (blur.type == ScreenBlur::LENS && !MakeLensHalfSize(blurFrameDesc.Width, blurFrameDesc.Height))
                return;
            // the cinematic bokeh (the plain lens when it can't be made, and under the focus tint)
            // (with the discs at no brightness it is the plain lens too, the lights not taken out of it)
            const bool cinematic = blur.type == ScreenBlur::LENS && blur.cinematic && !blur.showFocus &&
                                   blur.bokehIntensity > 0.001f && MakeCinematic() && MakeBokehTextures();
            // Auto focus (Follow Pin's on the pin when its shader can't be made)
            const bool autoFocus = blur.type == ScreenBlur::LENS && blur.autoFocus && focusStepShader && MakeAutoFocus();

            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(blurFrameDesc.Height);
            const float aspect = width / std::max(height, 1.0f);
            BlurConstants constants{};
            bool apertureReady = false;
            // (the smear's length as a part of the height, in uv: across is shorter by the aspect)
            const float angle = blur.angle * 3.14159265f / 180.0f;
            constants.direction[0] = std::cos(angle) * blur.strength / aspect;
            constants.direction[1] = -std::sin(angle) * blur.strength;
            constants.center[0] = blur.centerX;
            constants.center[1] = blur.centerY;
            constants.strength = blur.strength;
            constants.clearRadius = blur.clearRadius;
            constants.type = static_cast<float>(blur.type);
            constants.aspect = aspect;
            // the lens's circle of confusion (the shader's lensScale and coc), as a radius in pixels of a 24 mm tall
            // full frame
            {
                // (the lens's, when it's on and the depth of field takes it)
                if (const auto lens = Components::Lens::GetSettings(); lens.enabled && lens.depthOfField)
                    blur.focalLength = Components::Lens::EquivalentFocalLength(lens);
                constants.focalLength = std::clamp(blur.focalLength, 1.0f, 2000.0f);
                constants.fNumber = std::max(blur.aperture, 0.5f);
                constants.focus = std::max(blur.focusDistance, 0.001f);
                constants.focus2 = blur.type == ScreenBlur::LENS && trackedFocus2Depth > 0.0f ? trackedFocus2Depth : 0.0f;
                constants.cocScale = 0.5f / 24.0f * height * std::max(blur.amount, 0.0f);
                constants.point[0] = std::clamp(blur.pointX, 0.0f, 1.0f);
                constants.point[1] = std::clamp(blur.pointY, 0.0f, 1.0f);
                constants.followPoint = blur.followPoint && focusStepShader ? 1.0f : 0.0f;
                // the step this frame: 1 - e^(-dt / smoothing) for the film's time since the last (the wall's while it
                // stands still, so a moved pin still gets there); at once after a jump in the film or the first time
                const auto tick = Components::Playback::GetTimelineTick();
                const auto now = GetTickCount64();
                float seconds = 0.0f;
                bool jumped = !focusValid || !blur.followPoint;
                if (tick != focusLastTick)
                {
                    const auto delta = static_cast<std::int64_t>(tick) - static_cast<std::int64_t>(focusLastTick);
                    jumped = jumped || delta < 0 || delta > 500;
                    seconds = static_cast<float>(delta) / 1000.0f;
                }
                else
                {
                    seconds = static_cast<float>(std::min<std::uint64_t>(now - focusLastTime, 100)) / 1000.0f;
                }
                focusLastTick = tick;
                focusLastTime = now;
                constants.follow = jumped || blur.smoothing <= 0.0f
                                       ? 1.0f
                                       : 1.0f - std::exp(-std::max(seconds, 0.0f) / blur.smoothing);
                constants.maxRadius = height * std::clamp(blur.maxSize, 0.001f, 0.2f);
                // (the aperture image's shape, Bokeh Shape: Image, when it can be made: else a round bokeh)
                const bool imageShape = blur.type == ScreenBlur::LENS && std::lround(blur.blades) >= 10;
                apertureReady = imageShape && PrepareAperture();
                constants.blades = imageShape ? 0.0f : std::round(blur.blades);
                if (apertureReady)
                {
                    constants.apertureInfo[0] = 1.0f;
                    for (std::size_t i = 0; i < apertureTaps.size(); ++i)
                    {
                        constants.apertureTable[i / 2][(i % 2) * 2] = apertureTaps[i].x;
                        constants.apertureTable[i / 2][(i % 2) * 2 + 1] = apertureTaps[i].y;
                    }
                }
                // the tilt shift and the split diopter (LensBand's maths, which the shader's is the twin of)
                if (blur.type == ScreenBlur::LENS)
                {
                    const auto tilt = Components::LensBand::MakeTilt(blur.tiltBlur, blur.tiltPosition, blur.tiltAngle,
                                                                     blur.tiltWidth, blur.tiltSoftness,
                                                                     constants.maxRadius, aspect);
                    if (tilt.blur > 0.0f)
                    {
                        constants.tiltLine[0] = tilt.line.x;
                        constants.tiltLine[1] = tilt.line.y;
                        constants.tiltLine[2] = tilt.line.offset;
                        constants.tiltLine[3] = tilt.halfWidth;
                        constants.tiltInfo[0] = tilt.blur;
                        constants.tiltInfo[1] = tilt.softness;
                    }
                    const auto diopter = Components::LensBand::MakeDiopter(
                        blur.diopter, blur.diopterPosition, blur.diopterAngle, blur.diopterSoftness,
                        blur.diopterDistance, aspect);
                    if (diopter.on)
                    {
                        constants.diopterLine[0] = diopter.line.x;
                        constants.diopterLine[1] = diopter.line.y;
                        constants.diopterLine[2] = diopter.line.offset;
                        constants.diopterLine[3] = diopter.halfSeam;
                        constants.diopterInfo[0] = 1.0f;
                        constants.diopterInfo[1] = diopter.distance;
                    }
                }
                constants.swirl = std::clamp(blur.swirl, 0.0f, 1.0f);
                constants.ring = std::clamp(blur.ring, 0.0f, 1.0f);
                constants.bokehScale[0] = std::clamp(blur.bokehScaleX, 0.1f, 1.0f);
                constants.bokehScale[1] = std::clamp(blur.bokehScaleY, 0.1f, 1.0f);
                constants.highlights = std::max(blur.highlights, 0.0f);
                constants.showFocus = blur.showFocus ? 1.0f : 0.0f;
                constants.pixel[0] = 1.0f / width;
                constants.pixel[1] = 1.0f / std::max(height, 1.0f);
                constants.depthMode = static_cast<float>(std::max(depthMode, 0));
                constants.zNear = std::max(blur.zNear, 0.001f);
                constants.bokehMode = cinematic ? 1.0f : 0.0f;
                constants.bokehIntensity = std::clamp(blur.bokehIntensity, 0.0f, 4.0f);
                constants.bokehEdge = std::clamp(blur.bokehEdge, 0.0f, 1.0f);
                constants.bokehFringe = std::clamp(blur.bokehFringe, 0.0f, 1.0f);
                constants.autoFocus = autoFocus ? 1.0f : 0.0f;
                constants.autoArea = std::clamp(blur.autoArea, 0.2f, 1.0f);
                constants.autoSize = std::clamp(blur.autoSize, 0.02f, 0.4f);
                // (Auto's own: the film's time of this frame, whether it took the subject at once, and its Smoothing as
                // the time a move to a new subject takes; a subject that moves is followed closely whatever that is)
                constants.autoSeconds = std::clamp(seconds, 0.0f, 1.0f);
                constants.autoCut = jumped ? 1.0f : 0.0f;
                constants.autoRack = std::clamp(blur.smoothing, 0.0f, 10.0f);
                // (the people in frame, whose head or chest is the subject while one is there to see; none with Prefer
                // People off)
                constants.autoPeople =
                    autoFocus && blur.autoPeople
                        ? static_cast<float>(GatherPeople(constants.autoArea, constants.aspect, constants.autoAnchors))
                        : 0.0f;
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(blurConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(blurConstants, 0);

            ContextState state;
            state.Save();

            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            context->OMSetRenderTargets(1, &backBufferView, nullptr);
            const float blendFactor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, blendFactor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(blurVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            ID3D11SamplerState* samplers[2] = {blurSampler, pointSampler};
            context->PSSetSamplers(0, 2, samplers);
            context->PSSetConstantBuffers(0, 1, &blurConstants);
            // Follow Pin's focus stepped first, into the other of its two textures
            ID3D11ShaderResourceView* focusView = nullptr;
            if (blur.type == ScreenBlur::LENS && constants.followPoint > 0.5f)
            {
                const int next = 1 - focusCurrent;
                D3D11_VIEWPORT focusViewport{0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
                context->RSSetViewports(1, &focusViewport);
                // (Auto's also draws what it found, into a second target, while the last of that has been read)
                const bool readingAuto = autoFocus && autoInfoTarget && autoInfoStaging && !autoInfoPending;
                ID3D11RenderTargetView* stepTargets[2] = {focusTargets[next], readingAuto ? autoInfoTarget : nullptr};
                context->OMSetRenderTargets(readingAuto ? 2 : 1, stepTargets, nullptr);
                ID3D11ShaderResourceView* stepViews[4] = {nullptr, depthView, focusViews[focusCurrent], hardwareView};
                context->PSSetShaderResources(0, 4, stepViews);
                context->PSSetShader(autoFocus ? autoFocusStepShader : focusStepShader, nullptr, 0);
                context->Draw(3, 0);
                ID3D11RenderTargetView* noTarget = nullptr;
                context->OMSetRenderTargets(1, &noTarget, nullptr);
                if (readingAuto)
                {
                    context->CopyResource(autoInfoStaging, autoInfoTexture);
                    autoInfoPending = true;
                }
                focusCurrent = next;
                focusValid = true;
                focusView = focusViews[focusCurrent];
                context->RSSetViewports(1, &viewport);
                context->OMSetRenderTargets(1, &backBufferView, nullptr);
            }
            else if (blur.type == ScreenBlur::LENS)
            {
                focusValid = false;
            }

            // the depth probe: the pin's, the centre's and a grid's, read back a few frames later (ReadProbe)
            if (blur.type == ScreenBlur::LENS && probeShader && !probePending)
            {
                D3D11_VIEWPORT probeViewport{0.0f, 0.0f, static_cast<float>(DEPTH_SAMPLES), 1.0f, 0.0f, 1.0f};
                context->RSSetViewports(1, &probeViewport);
                context->OMSetRenderTargets(1, &probeTarget, nullptr);
                ID3D11ShaderResourceView* probeViews[4] = {nullptr, depthView, nullptr, hardwareView};
                context->PSSetShaderResources(0, 4, probeViews);
                context->PSSetShader(probeShader, nullptr, 0);
                context->Draw(3, 0);
                ID3D11RenderTargetView* noTarget = nullptr;
                context->OMSetRenderTargets(1, &noTarget, nullptr);
                context->CopyResource(probeStaging, probeTexture);
                probePending = true;
                probingAt = glm::vec2(blur.pointX, blur.pointY);
                lastProbeSent = GetTickCount64();
                context->RSSetViewports(1, &viewport);
                context->OMSetRenderTargets(1, &backBufferView, nullptr);
            }

            ID3D11ShaderResourceView* none[8] = {};
            ID3D11ShaderResourceView* views[8] = {blurFrameView, depthView, focusView, hardwareView, nullptr, nullptr,
                                                  nullptr,       nullptr};
            // the lens: its colour and blur at half the size, the most blur of each tile and what reaches it, then the
            // gather (not for Show Focus's tint)
            if (blur.type == ScreenBlur::LENS && !blur.showFocus)
            {
                // (the aperture image's shape, where the gather and the discs read it: t9, left bound to the end)
                if (apertureReady)
                    context->PSSetShaderResources(9, 1, &apertureView);
                D3D11_VIEWPORT halfViewport{0.0f, 0.0f, static_cast<float>(lensHalfWidth),
                                            static_cast<float>(lensHalfHeight), 0.0f, 1.0f};
                D3D11_VIEWPORT tileViewport{0.0f, 0.0f, static_cast<float>(lensTileWidth),
                                            static_cast<float>(lensTileHeight), 0.0f, 1.0f};
                ID3D11RenderTargetView* noTarget = nullptr;
                context->RSSetViewports(1, &halfViewport);
                if (cinematic)
                {
                    // (the far lights' spots in the second target, out of the first)
                    ID3D11RenderTargetView* prepared[2] = {lensHalfTargets[0], bokehTargets[0]};
                    context->OMSetRenderTargets(2, prepared, nullptr);
                    context->PSSetShader(lensPrepareCinematicShader, nullptr, 0);
                }
                else
                {
                    context->OMSetRenderTargets(1, &lensHalfTargets[0], nullptr);
                    context->PSSetShader(lensPrepareShader, nullptr, 0);
                }
                context->PSSetShaderResources(0, 7, views);
                context->Draw(3, 0);

                context->OMSetRenderTargets(1, &noTarget, nullptr);
                views[4] = lensHalfViews[0];
                context->RSSetViewports(1, &tileViewport);
                context->OMSetRenderTargets(1, &lensTileTargets[0], nullptr);
                context->PSSetShaderResources(0, 7, views);
                context->PSSetShader(lensTileMaxShader, nullptr, 0);
                context->Draw(3, 0);

                context->OMSetRenderTargets(1, &noTarget, nullptr);
                views[6] = lensTileViews[0];
                context->OMSetRenderTargets(1, &lensTileTargets[1], nullptr);
                context->PSSetShaderResources(0, 7, views);
                context->PSSetShader(lensTileDilateShader, nullptr, 0);
                context->Draw(3, 0);

                context->OMSetRenderTargets(1, &noTarget, nullptr);
                views[6] = lensTileViews[1];
                context->RSSetViewports(1, &halfViewport);
                context->OMSetRenderTargets(1, &lensHalfTargets[1], nullptr);
                context->PSSetShaderResources(0, 7, views);
                context->PSSetShader(lensGatherShader, nullptr, 0);
                context->Draw(3, 0);
                context->PSSetShaderResources(0, 7, none);

                if (cinematic)
                {
                    // the discs: a quad for each block of 2 x 2 half size pixels, added into the cleared half size
                    // picture (a block with no spot is off the picture), each from the spots and under the sharper
                    // pixels of the prepared
                    const float clear[4]{};
                    context->OMSetRenderTargets(1, &noTarget, nullptr);
                    context->ClearRenderTargetView(bokehTargets[1], clear);
                    context->OMSetRenderTargets(1, &bokehTargets[1], nullptr);
                    context->OMSetBlendState(bokehBlend, blendFactor, 0xFFFFFFFF);
                    context->VSSetShader(bokehVertexShader, nullptr, 0);
                    context->VSSetConstantBuffers(0, 1, &blurConstants);
                    context->VSSetShaderResources(8, 1, &bokehViews[0]);
                    // (each disc pixel's own blur, from the depth: the focus and both depths bound)
                    ID3D11ShaderResourceView* discViews[7] = {};
                    discViews[1] = views[1];
                    discViews[2] = views[2];
                    discViews[3] = views[3];
                    discViews[5] = lensHalfViews[0];
                    context->PSSetShaderResources(0, 7, discViews);
                    context->PSSetShader(bokehPixelShader, nullptr, 0);
                    context->Draw(((lensHalfWidth + 1) / 2) * ((lensHalfHeight + 1) / 2) * 6, 0);
                    ID3D11ShaderResourceView* noView = nullptr;
                    context->VSSetShaderResources(8, 1, &noView);
                    context->PSSetShaderResources(0, 7, none);
                    context->OMSetRenderTargets(1, &noTarget, nullptr);
                    context->OMSetBlendState(opaqueBlendState, blendFactor, 0xFFFFFFFF);
                    context->VSSetShader(blurVertexShader, nullptr, 0);
                    views[7] = bokehViews[1];
                }

                context->RSSetViewports(1, &viewport);
                context->OMSetRenderTargets(1, &backBufferView, nullptr);
                views[4] = lensHalfViews[1];
                views[5] = lensHalfViews[0];
                views[6] = nullptr;
            }

            context->PSSetShader(blur.type == ScreenBlur::LENS ? lensPixelShader : blurPixelShader, nullptr, 0);
            context->PSSetShaderResources(0, 8, views);
            context->Draw(3, 0);

            // (the copy isn't left bound, which the game's next frame could otherwise find)
            context->PSSetShaderResources(0, 8, none);
            if (apertureReady)
            {
                ID3D11ShaderResourceView* noAperture = nullptr;
                context->PSSetShaderResources(9, 1, &noAperture);
            }
            state.Restore();
        }

#ifdef IRIS_RT
        #include "RtViewmodel.inl"
        #include "EffectLayer.inl"
        #include "LightingLab.inl"
#endif

        // The sky: each pixel's direction from the view, the image's place for it (a panorama's, or a photo's from the
        // horizon up) or the gradient's colour, where the depth buffer has nothing; softly at the edges (the part of a
        // few taps around that are the sky)
        constexpr char SKY_SHADER[] = R"(
cbuffer Sky : register(b0)
{
    float3 forward; float tanX;
    float3 left; float tanY;
    float3 up; float kind;          // 0 the image, 1 the gradient
    float mapping; float rotation; float horizon; float photoWidth;   // 0 panorama, 1 photo; radians
    float3 tint; float brightness;
    float saturation; float opacity; float feather; float imageAspect;  // feather in pixels; width / height
    float2 pixel; float lod; float softness;
    float3 top; float hasImage;
    float3 horizonColor; float hdr;     // the image is linear light (an HDRI)
    float3 bottom; float exposure;      // its exposure (stops)
    float lightColor; float lightBrightness; float haze; float hazeDistance;  // the map lit to match it
    float hazeStart; float zNear; float depthMode; float ambientLod;        // depthMode: 1 the buffer, 2 reversed
    float farAsSky; float farUnused0; float farUnused1; float farUnused2;   // farther, with sky beside it, is sky
};
Texture2D frame : register(t0);
Texture2D<float> depthBuffer : register(t1);
Texture2D image : register(t2);
SamplerState pointSampler : register(s0);
SamplerState panoramaSampler : register(s1);
SamplerState photoSampler : register(s2);
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}
float isBare(float2 uv)
{
    float z = depthBuffer.SampleLevel(pointSampler, saturate(uv), 0);
    return (z >= 1.0f || z <= 0.0f) ? 1.0f : 0.0f;
}
float farOf(float z)
{
    return depthMode > 1.5f ? zNear / max(z, 0.000001f) : zNear / max(1.0f - z, 0.000001f);
}
// the sky: what has no depth, and what is far and has some of that beside it (the marks the game's blood leaves on the
// far walls of the sky: specks and splatters with the bare sky between and round them; a far building is solid, and
// keeps all but its edge)
float isSky(float2 uv)
{
    float z = depthBuffer.SampleLevel(pointSampler, saturate(uv), 0);
    if (z >= 1.0f || z <= 0.0f)
        return 1.0f;
    if (farAsSky <= 0.0f || farOf(z) <= farAsSky)
        return 0.0f;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float a = i * 0.785398f;
        float2 way = float2(cos(a), sin(a)) * pixel;
        if (isBare(uv + way * 2.0f) > 0.5f || isBare(uv + way * 4.0f) > 0.5f)
            return 1.0f;
    }
    return 0.0f;
}
// the sky's colour (graded as it's drawn) toward a direction, from the image's mip lod
float3 skyColor(float3 direction, float mip)
{
    float yaw = atan2(direction.y, direction.x) + rotation;
    float pitch = asin(clamp(direction.z, -1.0f, 1.0f)) - horizon;
    float3 color;
    if (kind > 0.5f || hasImage < 0.5f)
    {
        // the gradient: the horizon's colour, to the top's above and the bottom's below
        float rise = pitch / 1.5707963f;
        float blendUp = pow(saturate(rise / max(softness, 0.01f) * 0.35f), 0.6f);
        float blendDown = saturate(-rise / max(softness, 0.01f));
        color = rise >= 0.0f ? lerp(horizonColor, top, blendUp) : lerp(horizonColor, bottom, blendDown);
    }
    else if (mapping < 0.5f)
    {
        float2 uv = float2(frac(0.5f - yaw / 6.28318531f), 0.5f - pitch / 3.14159265f);
        color = image.SampleLevel(panoramaSampler, uv, mip).rgb;
    }
    else
    {
        float across = yaw / max(photoWidth, 0.01f) + 0.5f;
        float upward = pitch / max(photoWidth / max(imageAspect, 0.01f), 0.01f);
        color = image.SampleLevel(photoSampler, float2(across, 1.0f - upward), mip).rgb;
    }
    // an HDRI: exposed, tone mapped (ACES, fitted) and to the picture's gamma
    if (hdr > 0.5f && kind < 0.5f)
    {
        float3 x = max(color, 0.0f) * exp2(exposure);
        x = saturate((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f));
        color = pow(x, 1.0f / 2.2f);
    }
    float grey = dot(color, float3(0.2126f, 0.7152f, 0.0722f));
    return lerp(grey.xxx, color, saturation) * tint * brightness;
}
float luma(float3 color) { return dot(color, float3(0.2126f, 0.7152f, 0.0722f)); }
// the light the sky gives: its upper half's colour, averaged (a ring of it up high, a ring low, and the top)
float3 skyLight()
{
    float3 light = skyColor(float3(0.0f, 0.0f, 1.0f), ambientLod) * 2.0f;
    [unroll] for (int i = 0; i < 8; ++i)
    {
        float a = i * 0.785398f;
        light += skyColor(float3(cos(a) * 0.82f, sin(a) * 0.82f, 0.57f), ambientLod);
        light += skyColor(float3(cos(a + 0.39f) * 0.97f, sin(a + 0.39f) * 0.97f, 0.24f), ambientLod);
    }
    return light / 18.0f;
}
float4 sky(VS_OUTPUT input) : SV_Target
{
    float3 original = frame.SampleLevel(pointSampler, input.uv, 0).rgb;
    float mask = 0.0f;
    [unroll] for (int y = -1; y <= 1; ++y)
        [unroll] for (int x = -1; x <= 1; ++x)
            mask += isSky(input.uv + float2(x, y) * pixel * feather);
    mask /= 9.0f;
    float3 direction = normalize(forward - (input.uv.x * 2.0f - 1.0f) * tanX * left + (1.0f - input.uv.y * 2.0f) * tanY * up);

    // the map lit to match: the colour of the sky's light (its hue, the brightness kept), its brightness (to a
    // daylight sky's), and haze of the sky behind toward what's far
    float3 lit = original;
    if (mask < 1.0f && (lightColor > 0.0f || lightBrightness > 0.0f || haze > 0.0f))
    {
        float3 light = max(skyLight(), 0.0001f);
        float level = max(luma(light), 0.0001f);
        float3 hue = light / level;
        hue *= min(1.6f / max(hue.r, max(hue.g, hue.b)), 1.0f);  // (not too strong a colour)
        lit *= lerp(1.0f.xxx, hue, lightColor * opacity);
        lit *= lerp(1.0f, clamp(level / 0.45f, 0.15f, 1.6f), lightBrightness * opacity);
        if (haze > 0.0f)
        {
            float z = depthBuffer.SampleLevel(pointSampler, input.uv, 0);
            float distance = depthMode > 1.5f ? zNear / max(z, 0.000001f) : zNear / max(1.0f - z, 0.000001f);
            float amount = 1.0f - exp(-max(distance - hazeStart, 0.0f) / max(hazeDistance, 1.0f));
            float3 behind = skyColor(direction, ambientLod - 2.0f);
            lit = lerp(lit, behind, saturate(amount) * haze * opacity);
        }
    }
    if (mask <= 0.0f)
        return float4(lit, 1.0f);
    float3 color = skyColor(direction, lod);
    return float4(lerp(lit, color, mask * opacity), 1.0f);
}
)";

        struct SkyConstants
        {
            float forward[3];
            float tanX;
            float left[3];
            float tanY;
            float up[3];
            float kind;
            float mapping;
            float rotation;
            float horizon;
            float photoWidth;
            float tint[3];
            float brightness;
            float saturation;
            float opacity;
            float feather;
            float imageAspect;
            float pixel[2];
            float lod;
            float softness;
            float top[3];
            float hasImage;
            float horizonColor[3];
            float hdr;
            float bottom[3];
            float exposure;
            float lightColor;
            float lightBrightness;
            float haze;
            float hazeDistance;
            float hazeStart;
            float zNear;
            float depthMode;
            float ambientLod;
            float farAsSky;
            float farUnused[3];
        };
        static_assert(sizeof(SkyConstants) % 16 == 0);

        bool MakeSky()
        {
            if (std::exchange(skyTried, true))
                return skyPixelShader != nullptr;
            const auto compile = [](const char* entry, const char* target, ID3DBlob*& code) {
                ID3DBlob* errors = nullptr;
                const auto result = GuardedCompile(SKY_SHADER, sizeof(SKY_SHADER) - 1, "Sky", nullptr, nullptr, entry,
                                                    target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
                if (FAILED(result))
                    LOG_ERROR("Couldn't compile the sky's {} ({})", entry,
                              errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
                SafeRelease(errors);
                return SUCCEEDED(result);
            };
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* pixelCode = nullptr;
            bool made = compile("vs", "vs_4_0", vertexCode) && compile("sky", "ps_4_0", pixelCode);
            made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(),
                                                                vertexCode->GetBufferSize(), nullptr,
                                                                &skyVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(),
                                                               nullptr, &skyPixelShader));
            SafeRelease(vertexCode);
            SafeRelease(pixelCode);
            D3D11_BUFFER_DESC constantsDesc{};
            constantsDesc.ByteWidth = sizeof(SkyConstants);
            constantsDesc.Usage = D3D11_USAGE_DYNAMIC;
            constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            constantsDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &skyConstants));
            D3D11_SAMPLER_DESC samplerDesc{};
            samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
            samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
            samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
            made = made && SUCCEEDED(device->CreateSamplerState(&samplerDesc, &skyPanoramaSampler));
            samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_MIRROR;
            made = made && SUCCEEDED(device->CreateSamplerState(&samplerDesc, &skyPhotoSampler));
            if (!made)
            {
                LOG_ERROR("Couldn't make the sky; it isn't drawn");
                ReleaseSky();
                skyTried = true;
            }
            return made;
        }

        // The sky's image read with D3DX11 (PNG, JPEG, BMP, TIFF, DDS...) into a texture with its mips, again when its
        // path changes; none when it can't be
        void LoadSkyImageUnchecked(const std::string& path)
        {
            if (path == skyImagePath)
                return;
            skyImagePath = path;
            SafeRelease(skyImageView);
            SafeRelease(skyImage);
            skyImageWidth = skyImageHeight = 0;
            skyImageHdr = false;
            if (path.empty())
                return;
            // an HDRI (.hdr, .exr): read here into a 16 bit float texture, at most 8192 across, with its mips
            if (HdrImage::IsHdr(path))
            {
                std::string error;
                // (at most 4096 across: the game is a 32 bit program with little room, and the sky is soft anyway)
                auto image = HdrImage::Load(PathUtils::FromUtf8(path), 4096, error);
                if (!image)
                {
                    LOG_ERROR("Couldn't read the sky's image {}: {}", path, error);
                    Components::SkyReplace::SetImageError(path, error);
                    return;
                }
                const auto read = std::make_pair(image->width, image->height);
                HdrImage::ShrinkTo(*image, 8192);
                std::vector<std::uint16_t> halves(image->rgba.size());
                for (std::size_t i = 0; i < halves.size(); ++i)
                    halves[i] = HdrImage::ToHalf(image->rgba[i]);
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = image->width;
                desc.Height = image->height;
                desc.MipLevels = 0;
                desc.ArraySize = 1;
                desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
                desc.SampleDesc.Count = 1;
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &skyImage)) ||
                    FAILED(device->CreateShaderResourceView(skyImage, nullptr, &skyImageView)))
                {
                    LOG_ERROR("Couldn't make a {}x{} texture for the sky", image->width, image->height);
                    Components::SkyReplace::SetImageError(path, "the graphics card couldn't make a texture of it");
                    SafeRelease(skyImageView);
                    SafeRelease(skyImage);
                    return;
                }
                context->UpdateSubresource(skyImage, 0, nullptr, halves.data(), image->width * 8, 0);
                context->GenerateMips(skyImageView);
                skyImageWidth = image->width;
                skyImageHeight = image->height;
                skyImageHdr = true;
                LOG_INFO("Loaded the sky's HDR image {} ({}x{}, used at {}x{})", path, read.first, read.second,
                         skyImageWidth, skyImageHeight);
                return;
            }
            // (the file's bytes to D3DX, as the texture pack's are: its defaults make every mip)
            std::string problem;
            skyImageView = ReadImageView(path, problem);
            if (!skyImageView)
            {
                LOG_ERROR("Couldn't read the sky's image {}: {}", path, problem);
                Components::SkyReplace::SetImageError(path, problem);
                return;
            }
            ID3D11Resource* resource = nullptr;
            skyImageView->GetResource(&resource);
            if (resource)
                resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&skyImage));
            SafeRelease(resource);
            if (skyImage)
            {
                D3D11_TEXTURE2D_DESC desc{};
                skyImage->GetDesc(&desc);
                skyImageWidth = desc.Width;
                skyImageHeight = desc.Height;
            }
            LOG_INFO("Loaded the sky's image {} ({}x{})", path, skyImageWidth, skyImageHeight);
        }

        // (the image loaded; where it can't be, it's said why, and the game goes on without it: it is a 32 bit program, and
        // a big image that doesn't fit must not take it down)
        void LoadSkyImage(const std::string& path)
        {
            if (path == skyImagePath)
                return;
            Components::SkyReplace::SetImageError(path, std::string());
            try
            {
                LoadSkyImageUnchecked(path);
            }
            catch (const std::exception& exception)
            {
                LOG_ERROR("Couldn't load the sky's image {}: {}", path, exception.what());
                Components::SkyReplace::SetImageError(path, "the game ran out of memory loading it; use a smaller image");
                SafeRelease(skyImageView);
                SafeRelease(skyImage);
                skyImageWidth = skyImageHeight = 0;
                skyImageHdr = false;
            }
        }

        ID3D11ShaderResourceView* UsableDepth(ID3D11ShaderResourceView* const* where, const char* kind);

        // The sky drawn into the frame's back buffer, while it's on and the view and the depth buffer are known
        void DrawSky(IDXGISwapChain* swapChain)
        {
            if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_SkyReplace) ||
                Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto s = Components::SkyReplace::GetSettings();
            if (!s.enabled || s.opacity <= 0.0f)
                return;
            const auto view = Components::Tracking::GetView();
            const auto [depthWhere, zNear] = Components::LensFlare::GetDepthBuffer();
            ID3D11ShaderResourceView* depthView = UsableDepth(depthWhere, "depth buffer");
            if (!view || !depthView)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeSky())
                return;
            LoadSkyImage(s.kind == Components::SkyReplace::Kind::Image ? s.imagePath : std::string());
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;
            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(std::max(blurFrameDesc.Height, 1u));

            SkyConstants constants{};
            for (int i = 0; i < 3; ++i)
            {
                constants.forward[i] = view->axis[0][i];
                constants.left[i] = view->axis[1][i];
                constants.up[i] = view->axis[2][i];
                constants.tint[i] = s.tint[i];
                constants.top[i] = s.top[i];
                constants.horizonColor[i] = s.horizonColor[i];
                constants.bottom[i] = s.bottom[i];
            }
            constants.tanX = view->tanHalfFovX;
            constants.tanY = view->tanHalfFovY;
            constants.kind = s.kind == Components::SkyReplace::Kind::Gradient ? 1.0f : 0.0f;
            constants.mapping = s.mapping == Components::SkyReplace::Mapping::Photo ? 1.0f : 0.0f;
            const float seconds = static_cast<float>(Components::Playback::GetTimelineTick()) / 1000.0f;
            constants.rotation = (s.rotation + s.drift * seconds) * 3.14159265f / 180.0f;
            constants.horizon = s.horizon * 3.14159265f / 180.0f;
            constants.photoWidth = std::max(s.photoWidth, 1.0f) * 3.14159265f / 180.0f;
            constants.brightness = std::max(s.brightness, 0.0f);
            constants.saturation = std::max(s.saturation, 0.0f);
            constants.opacity = std::clamp(s.opacity, 0.0f, 1.0f);
            constants.feather = std::max(s.feather, 0.0f);
            constants.hasImage = skyImageView ? 1.0f : 0.0f;
            constants.imageAspect =
                skyImageHeight ? static_cast<float>(skyImageWidth) / static_cast<float>(skyImageHeight) : 1.0f;
            constants.pixel[0] = 1.0f / width;
            constants.pixel[1] = 1.0f / height;
            constants.softness = std::max(s.horizonSoftness, 0.01f);
            constants.hdr = skyImageHdr ? 1.0f : 0.0f;
            constants.exposure = s.exposure;
            if (s.matchLighting)
            {
                constants.lightColor = std::clamp(s.lightColor, 0.0f, 1.0f);
                constants.lightBrightness = std::clamp(s.lightBrightness, 0.0f, 1.0f);
                constants.haze = std::clamp(s.haze, 0.0f, 1.0f);
            }
            constants.hazeDistance = std::max(s.hazeDistance, 1.0f);
            constants.hazeStart = std::max(s.hazeStart, 0.0f);
            constants.farAsSky = std::max(s.farAsSky, 0.0f);
            constants.zNear = std::max(zNear, 0.001f);
            constants.depthMode = depthMode == 2 ? 2.0f : 1.0f;
            // the sky's light from a mip of it some 16 texels across (the whole of a gradient's worked out)
            constants.ambientLod =
                skyImageWidth ? std::max(std::log2(static_cast<float>(skyImageWidth) / 16.0f), 0.0f) : 0.0f;
            // the image's mip for a screen pixel's share of it (across the view)
            if (skyImageWidth)
            {
                const float viewAngle = 2.0f * std::atan(view->tanHalfFovX);
                const float imageAngle = s.mapping == Components::SkyReplace::Mapping::Photo
                                             ? constants.photoWidth
                                             : 6.28318531f;
                const float texelsPerPixel = static_cast<float>(skyImageWidth) * viewAngle / imageAngle / width;
                constants.lod = std::max(std::log2(std::max(texelsPerPixel, 1e-6f)), 0.0f);
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(skyConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(skyConstants, 0);

            ContextState state;
            state.Save();
            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            const float factor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, factor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->OMSetRenderTargets(1, &backBufferView, nullptr);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(skyVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(skyPixelShader, nullptr, 0);
            ID3D11SamplerState* samplers[3] = {pointSampler, skyPanoramaSampler, skyPhotoSampler};
            context->PSSetSamplers(0, 3, samplers);
            context->PSSetConstantBuffers(0, 1, &skyConstants);
            ID3D11ShaderResourceView* views[3] = {blurFrameView, depthView, skyImageView};
            context->PSSetShaderResources(0, 3, views);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[3] = {};
            context->PSSetShaderResources(0, 3, none);
            state.Restore();
        }

        // The shine: the sun's highlight (Blinn-Phong, from a normal worked out of the depth buffer) added to the
        // frame where something is in front of the sky, more the brighter the picture is there (so the shadows stay
        // shadows), a little of the surface's own colour in it (a metal's tint)
        constexpr char SHINE_SHADER[] = R"(
cbuffer Shine : register(b0)
{
    float3 forward; float tanX;
    float3 left; float tanY;
    float3 up; float strength;
    float3 toSun; float power;
    float3 sunColor; float zNear;
    float2 pixel; float depthMode; float spread;   // spread: pixels between the normals averaged
    float unused0; float unused1; float unused2; float unused3;
};
Texture2D frame : register(t0);
Texture2D<float> depthBuffer : register(t1);
SamplerState pointSampler : register(s0);
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}
// how far along the view a pixel's surface is, 0 for the sky
float viewDepth(float2 uv)
{
    float z = depthBuffer.SampleLevel(pointSampler, saturate(uv), 0);
    if (z >= 1.0f || z <= 0.0f)
        return 0.0f;
    return depthMode > 1.5f ? zNear / z : zNear / max(1.0f - z, 0.000001f);
}
float3 rayOf(float2 uv)
{
    return forward - (uv.x * 2.0f - 1.0f) * tanX * left + (1.0f - uv.y * 2.0f) * tanY * up;
}
// the surface's normal at a pixel from the pixel to its right and below it, none across an edge (a depth that jumps)
bool normalAt(float2 uv, float d, out float3 n)
{
    n = float3(0.0f, 0.0f, 1.0f);
    float2 right = uv + float2(pixel.x, 0.0f);
    float2 below = uv + float2(0.0f, pixel.y);
    float dr = viewDepth(right);
    float dd = viewDepth(below);
    if (dr <= 0.0f || dd <= 0.0f || abs(dr - d) > 0.05f * d || abs(dd - d) > 0.05f * d)
        return false;
    float3 p = rayOf(uv) * d;
    float3 tx = rayOf(right) * dr - p;
    float3 ty = rayOf(below) * dd - p;
    n = normalize(cross(ty, tx));
    if (dot(n, -p) < 0.0f)
        n = -n;
    return true;
}
float luma(float3 c) { return dot(c, float3(0.2126f, 0.7152f, 0.0722f)); }
float4 shine(VS_OUTPUT input) : SV_Target
{
    float3 original = frame.SampleLevel(pointSampler, input.uv, 0).rgb;
    float3 picture = original;
    float d = viewDepth(input.uv);

    if (d <= 0.0f)
        return float4(picture, 1.0f);

    // the sun's shine: the normal averaged over the pixels round it (a disc some 10 pixels across at 1080: the flat
    // faces of a model run into one another and the highlight is smooth, not a patch to a face), not over an edge
    float3 sum = 0.0f.xxx;
    float total = 0.0f;
    [unroll] for (int y = -2; y <= 2; ++y)
    {
        [unroll] for (int x = -2; x <= 2; ++x)
        {
            if (abs(x) == 2 && abs(y) == 2)
                continue;
            float2 at = input.uv + float2(x, y) * pixel * spread;
            float dt = viewDepth(at);
            float3 n;
            if (dt > 0.0f && normalAt(at, dt, n))
            {
                float w = exp(-abs(dt - d) / (0.04f * d));
                sum += n * w;
                total += w;
            }
        }
    }
    if (total <= 0.0f)
        return float4(saturate(picture), 1.0f);
    float3 normal = normalize(sum);
    float3 p = rayOf(input.uv) * d;
    float3 toEye = normalize(-p);
    float3 halfway = normalize(toSun + toEye);
    float facing = saturate(dot(normal, toSun));
    float highlight = pow(saturate(dot(normal, halfway)), power) * facing;
    float level = luma(original);
    float gate = smoothstep(0.06f, 0.55f, level);
    float3 surface = saturate(original / max(level, 0.05f));
    float3 color = lerp(sunColor, surface, 0.55f);
    float3 added = saturate(highlight * gate * strength) * color;
    picture = saturate(picture);
    // (screen blended, so a bright picture isn't clipped)
    return float4(1.0f - (1.0f - picture) * (1.0f - added), 1.0f);
}
)";

        struct ShineConstants
        {
            float forward[3];
            float tanX;
            float left[3];
            float tanY;
            float up[3];
            float strength;
            float toSun[3];
            float power;
            float sunColor[3];
            float zNear;
            float pixel[2];
            float depthMode;
            float spread;
            float unused0;
            float unused1;
            float unused2;
            float unused3;
        };
        static_assert(sizeof(ShineConstants) % 16 == 0);

        bool MakeShine()
        {
            if (std::exchange(shineTried, true))
                return shinePixelShader != nullptr;
            const auto compile = [](const char* entry, const char* target, ID3DBlob*& code) {
                ID3DBlob* errors = nullptr;
                const auto result = GuardedCompile(SHINE_SHADER, sizeof(SHINE_SHADER) - 1, "Shine", nullptr, nullptr, entry,
                                                    target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
                if (FAILED(result))
                    LOG_ERROR("Couldn't compile the shine's {} ({})", entry,
                              errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
                SafeRelease(errors);
                return SUCCEEDED(result);
            };
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* pixelCode = nullptr;
            bool made = compile("vs", "vs_4_0", vertexCode) && compile("shine", "ps_4_0", pixelCode);
            made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(),
                                                                vertexCode->GetBufferSize(), nullptr,
                                                                &shineVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(),
                                                               nullptr, &shinePixelShader));
            SafeRelease(vertexCode);
            SafeRelease(pixelCode);
            D3D11_BUFFER_DESC constantsDesc{};
            constantsDesc.ByteWidth = sizeof(ShineConstants);
            constantsDesc.Usage = D3D11_USAGE_DYNAMIC;
            constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            constantsDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &shineConstants));
            if (!made)
            {
                LOG_ERROR("Couldn't make the shine; it isn't drawn");
                ReleaseShine();
                shineTried = true;
                return false;
            }
            LOG_DEBUG("D3D11: the shine's shader is made");
            return true;
        }

        void DrawShine(IDXGISwapChain* swapChain)
        {
            const auto strength = shineStrength.load();
            if (strength <= 0.0f ||
                Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto view = Components::Tracking::GetView();
            const auto [depthWhere, zNear] = Components::LensFlare::GetDepthBuffer();
            ID3D11ShaderResourceView* depthView = UsableDepth(depthWhere, "depth buffer");
            if (!view || !depthView)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeShine())
                return;
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;
            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(std::max(blurFrameDesc.Height, 1u));

            // (the sun as the game has it: its angles, the way to it above the horizon)
            const auto sun = Mod::GetGameInterface()->GetSun();
            auto toSun = MathUtils::AnglesToAxis(sun.direction)[0];
            if (toSun.z < 0.0f)
                toSun = -toSun;
            auto color = glm::max(sun.color, glm::vec3(0.0f));
            const float brightest = std::max({color.x, color.y, color.z, 0.0001f});
            color = glm::mix(color / brightest, glm::vec3(1.0f), 0.3f);

            ShineConstants constants{};
            for (int i = 0; i < 3; ++i)
            {
                constants.forward[i] = view->axis[0][i];
                constants.left[i] = view->axis[1][i];
                constants.up[i] = view->axis[2][i];
                constants.toSun[i] = toSun[i];
                constants.sunColor[i] = color[i];
            }
            constants.tanX = view->tanHalfFovX;
            constants.tanY = view->tanHalfFovY;
            constants.strength = strength * 0.6f;
            // (the gloss as a tightness: a broad highlight to a pin point's)
            constants.power =
                std::exp(glm::mix(std::log(4.0f), std::log(120.0f), std::clamp(shineGloss.load(), 0.0f, 1.0f)));
            constants.zNear = std::max(zNear, 0.001f);
            constants.pixel[0] = 1.0f / width;
            constants.pixel[1] = 1.0f / height;
            constants.depthMode = depthMode == 2 ? 2.0f : 1.0f;
            constants.spread = std::max(3.0f, height / 200.0f);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(shineConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(shineConstants, 0);

            ContextState state;
            state.Save();
            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            const float factor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, factor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->OMSetRenderTargets(1, &backBufferView, nullptr);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(shineVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(shinePixelShader, nullptr, 0);
            context->PSSetSamplers(0, 1, &pointSampler);
            context->PSSetConstantBuffers(0, 1, &shineConstants);
            ID3D11ShaderResourceView* views[2] = {blurFrameView, depthView};
            context->PSSetShaderResources(0, 2, views);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[2] = {};
            context->PSSetShaderResources(0, 2, none);
            state.Restore();
        }

        // The ambient occlusion (SetOcclusion): the dark where surfaces meet, worked out of the depth buffer. A first
        // pass finds, for each pixel, how much of the space round it (a half ball above its surface, a few of the
        // game's units across) the surfaces in front of it fill; a second blurs that across a surface (not over an
        // edge) and darkens the frame with it
        constexpr char OCCLUSION_SHADER[] = R"(
cbuffer Occlusion : register(b0)
{
    float3 forward; float tanX;
    float3 left; float tanY;
    float3 up; float strength;
    float2 pixel; float radius; float zNear;
    float depthMode; float unused0; float unused1; float unused2;
};
Texture2D frame : register(t0);
Texture2D<float> depthBuffer : register(t1);
Texture2D<float> occlusionMap : register(t2);
SamplerState pointSampler : register(s0);
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}
float viewDepth(float2 uv)
{
    float z = depthBuffer.SampleLevel(pointSampler, saturate(uv), 0);
    if (z >= 1.0f || z <= 0.0f)
        return 0.0f;
    return depthMode > 1.5f ? zNear / z : zNear / max(1.0f - z, 0.000001f);
}
float3 rayOf(float2 uv)
{
    return forward - (uv.x * 2.0f - 1.0f) * tanX * left + (1.0f - uv.y * 2.0f) * tanY * up;
}
// the surface's normal at a pixel: along each way the neighbour (of the two) that is nearer in depth, so a pixel
// at an edge takes its normal from its own surface; a view facing one where neither is
bool normalAt(float2 uv, float d, out float3 n)
{
    n = float3(0.0f, 0.0f, 1.0f);
    float dl = viewDepth(uv - float2(pixel.x, 0.0f));
    float dr = viewDepth(uv + float2(pixel.x, 0.0f));
    float du = viewDepth(uv - float2(0.0f, pixel.y));
    float dd = viewDepth(uv + float2(0.0f, pixel.y));
    bool useRight = dl <= 0.0f || (dr > 0.0f && abs(dr - d) < abs(dl - d));
    bool useDown = du <= 0.0f || (dd > 0.0f && abs(dd - d) < abs(du - d));
    float dx = useRight ? dr : dl;
    float dy = useDown ? dd : du;
    if (dx <= 0.0f || dy <= 0.0f || abs(dx - d) > 0.1f * d || abs(dy - d) > 0.1f * d)
        return false;
    float3 p = rayOf(uv) * d;
    float3 px = rayOf(uv + float2(useRight ? pixel.x : -pixel.x, 0.0f)) * dx;
    float3 py = rayOf(uv + float2(0.0f, useDown ? pixel.y : -pixel.y)) * dy;
    float3 tx = useRight ? px - p : p - px;
    float3 ty = useDown ? py - p : p - py;
    n = normalize(cross(ty, tx));
    if (dot(n, -p) < 0.0f)
        n = -n;
    return true;
}
// the order the 16 pixels of a 4x4 tile turn their samples in (the blur takes the whole tile, so the turns cancel
// and the picture holds still as the view moves, where noise that is the same on the screen would swim over it)
static const float tileOrder[16] = {0.0f, 8.0f, 2.0f, 10.0f, 12.0f, 4.0f, 14.0f, 6.0f,
                                    3.0f, 11.0f, 1.0f, 9.0f, 15.0f, 7.0f, 13.0f, 5.0f};
// as the picture's own axes: right, up, and along the view
float3 toView(float3 v)
{
    return float3(-dot(v, left), dot(v, up), dot(v, forward));
}
float3 viewPosAt(float2 uv, float z)
{
    return toView(rayOf(uv) * z);
}
// Horizon based ambient occlusion (ground truth AO's way): each pixel looks along a few lines over the picture, both
// ways, and finds on each how high the surface rises above its own plane (the horizon), within the radius; the part
// of the hemisphere above the horizons, weighted by the cosine of the angle to the normal (what ambient light there
// is would fall from), is how open the pixel is: 1 where nothing is near, down to 0 where the space round it is full
float4 occlusion(VS_OUTPUT input) : SV_Target
{
    const float PI = 3.14159265f;
    float d = viewDepth(input.uv);
    if (d <= 0.0f)
        return float4(1.0f, 1.0f, 1.0f, 1.0f);
    float3 p = rayOf(input.uv) * d;
    float3 n;
    if (!normalAt(input.uv, d, n))
        n = normalize(-p);
    float3 pv = toView(p);
    float3 nv = toView(n);
    float3 viewVec = normalize(-pv);
    // (the radius on the picture, in pixels: none too small to see, none too big to look through)
    float radiusPixels = radius / (2.0f * d * tanY) / pixel.y;
    radiusPixels = min(radiusPixels, 0.3f / pixel.y);
    if (radiusPixels < 1.5f)
        return float4(1.0f, 1.0f, 1.0f, 1.0f);
    // (the 16 pixels of a 4x4 tile each turn their lines, and step along them, differently: the blur takes the whole
    // tile, so the turns cancel and the picture holds still as the view moves, where noise that is the same on the
    // screen would swim over it)
    int2 cell = int2(input.pos.xy) & 3;
    float turn = tileOrder[cell.y * 4 + cell.x] / 16.0f;
    float jitter = tileOrder[cell.x * 4 + cell.y] / 16.0f + 0.03125f;
    // (the weight of a sample falls from 1 to 0 over the last part of the radius: a far thing isn't this one's neighbour)
    float falloffRange = 0.6f * radius;
    float falloffMul = -1.0f / falloffRange;
    float falloffAdd = (radius - falloffRange) / falloffRange + 1.0f;
    float visibility = 0.0f;
    [loop] for (int slice = 0; slice < 3; ++slice)
    {
        float phi = (slice + turn) / 3.0f * PI;
        float2 omega = float2(cos(phi), sin(phi));
        float3 directionVec = float3(omega.x, -omega.y, 0.0f);
        float3 orthoDirection = directionVec - dot(directionVec, viewVec) * viewVec;
        float3 axisVec = normalize(cross(orthoDirection, viewVec));
        float3 projectedNormal = nv - axisVec * dot(nv, axisVec);
        float projectedLength = max(length(projectedNormal), 0.0001f);
        float signNorm = dot(orthoDirection, projectedNormal) < 0.0f ? -1.0f : 1.0f;
        float cosNorm = saturate(dot(projectedNormal, viewVec) / projectedLength);
        float angleNorm = signNorm * acos(cosNorm);
        float lowCos0 = cos(angleNorm + PI * 0.5f);
        float lowCos1 = cos(angleNorm - PI * 0.5f);
        float horizon0 = lowCos0;
        float horizon1 = lowCos1;
        [unroll] for (int stepIndex = 0; stepIndex < 8; ++stepIndex)
        {
            float s = (stepIndex + jitter) / 8.0f;
            float offset = s * s * radiusPixels + 1.0f;
            float2 delta = omega * pixel * offset;
            // (at the centres of the pixels the depths are of: a position worked out of the spot between would stand
            // off its surface and darken a flat floor)
            float2 uv0 = (floor((input.uv + delta) / pixel) + 0.5f) * pixel;
            float2 uv1 = (floor((input.uv - delta) / pixel) + 0.5f) * pixel;
            float z0 = viewDepth(uv0);
            float z1 = viewDepth(uv1);
            if (z0 > 0.0f && uv0.x > 0.0f && uv0.x < 1.0f && uv0.y > 0.0f && uv0.y < 1.0f)
            {
                float3 toSample = viewPosAt(uv0, z0) - pv;
                float dist = max(length(toSample), 0.0001f);
                float hc = lerp(lowCos0, dot(toSample, viewVec) / dist, saturate(dist * falloffMul + falloffAdd));
                horizon0 = max(horizon0, hc);
            }
            if (z1 > 0.0f && uv1.x > 0.0f && uv1.x < 1.0f && uv1.y > 0.0f && uv1.y < 1.0f)
            {
                float3 toSample = viewPosAt(uv1, z1) - pv;
                float dist = max(length(toSample), 0.0001f);
                float hc = lerp(lowCos1, dot(toSample, viewVec) / dist, saturate(dist * falloffMul + falloffAdd));
                horizon1 = max(horizon1, hc);
            }
        }
        projectedLength = lerp(projectedLength, 1.0f, 0.05f);
        float h0 = -acos(clamp(horizon1, -1.0f, 1.0f));
        float h1 = acos(clamp(horizon0, -1.0f, 1.0f));
        h0 = angleNorm + clamp(h0 - angleNorm, -PI * 0.5f, PI * 0.5f);
        h1 = angleNorm + clamp(h1 - angleNorm, -PI * 0.5f, PI * 0.5f);
        float sinNorm = sin(angleNorm);
        float arc0 = (cosNorm + 2.0f * h0 * sinNorm - cos(2.0f * h0 - angleNorm)) * 0.25f;
        float arc1 = (cosNorm + 2.0f * h1 * sinNorm - cos(2.0f * h1 - angleNorm)) * 0.25f;
        visibility += projectedLength * (arc0 + arc1);
    }
    // (and the little the sampling takes off a plane with nothing near it)
    visibility = saturate(visibility / 3.0f * 1.03f);
    return float4(visibility, visibility, visibility, 1.0f);
}
float4 apply(VS_OUTPUT input) : SV_Target
{
    float3 picture = frame.SampleLevel(pointSampler, input.uv, 0).rgb;
    float d = viewDepth(input.uv);
    if (d <= 0.0f)
        return float4(picture, 1.0f);
    // the occlusion averaged over the 4x4 pixels round this one (one of each turn of the samples), those at its depth
    float sum = 0.0f;
    float total = 0.0f;
    [unroll] for (int y = -2; y <= 1; ++y)
    {
        [unroll] for (int x = -2; x <= 1; ++x)
        {
            float2 at = input.uv + float2(x, y) * pixel;
            float dt = viewDepth(at);
            if (dt <= 0.0f)
                continue;
            float w = exp(-abs(dt - d) / (0.02f * d + 1.0f));
            sum += occlusionMap.SampleLevel(pointSampler, saturate(at), 0) * w;
            total += w;
        }
    }
    float visible = total > 0.0f ? sum / total : 1.0f;
    // (far things take none: a pixel there holds more than the sample's radius)
    float fade = 1.0f - smoothstep(4000.0f, 9000.0f, d);
    return float4(picture * pow(saturate(visible), strength * fade * 1.5f), 1.0f);
}
)";

        // The volumetric light (SetVolumetrics): shafts of the sun through gaps in what stands before it, as dust in
        // the air shows them. Each pixel looks along the picture towards the sun's place and counts how much of the
        // way is open sky (the depth buffer's far end); that, the more where the view looks towards the sun and
        // the more air there is between the eye and the surface, is added to the frame in the sun's colour
        constexpr char VOLUMETRIC_SHADER[] = R"(
cbuffer Volumetric : register(b0)
{
    float3 forward; float tanX;
    float3 left; float tanY;
    float3 up; float sunStrength;
    float3 toSun; float reach;
    float3 sunColor; float haze;
    float2 sunUV; float zNear; float depthMode;
    float2 pixel; float facing; float lightCount;
    float lightsStrength; float glowStrength; float hazeAmount; float fogDensity;
    float4 lightA[8];   // where it is from the camera, its radius
    float4 lightB[8];   // its colour (as the picture's), how bright
    float4 lightC[8];   // which way a spot points, the cosine of its cone's half angle (2: no cone)
    float4 lightD[8];   // the cosine of its cone's solid half
    float4 fogParams;   // 1 over the height it thins over, the height it is thickest at, the camera's height
    float4 camPos;      // where the camera is
};
Texture2D frame : register(t0);
Texture2D<float> depthBuffer : register(t1);
Texture2D glowMap : register(t2);
Texture2D glowMap2 : register(t3);
Texture2D ambientMap : register(t4);  // the picture, blurred wide and small: the light the fog is lit by
cbuffer GlowPass : register(b1)
{
    float2 texel; float weight; float useCoarse;
}
SamplerState pointSampler : register(s0);
SamplerState linearSampler : register(s1);
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}
float viewDepth(float2 uv)
{
    float z = depthBuffer.SampleLevel(pointSampler, saturate(uv), 0);
    if (z >= 1.0f || z <= 0.0f)
        return 0.0f;
    return depthMode > 1.5f ? zNear / z : zNear / max(1.0f - z, 0.000001f);
}
float3 rayOf(float2 uv)
{
    return forward - (uv.x * 2.0f - 1.0f) * tanX * left + (1.0f - uv.y * 2.0f) * tanY * up;
}
float noise(float2 p) { return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f)))); }

// the bright things of the frame alone, at half size: what is bright against its surroundings (a lamp, a flash, a
// lit window; not a wide lit wall or deck, which would only be a blob) and not sky. The colour is in rgb and, in alpha,
// the source's depth times its brightness (so the mips' average, divided by the brightness, is the depth they came
// from). This is drawn into a picture that is then given its mips, which the glow reads blurred
float4 brightPass(VS_OUTPUT input) : SV_Target
{
    // (the brightness of the surroundings: a ring of samples, a few pixels out, and one further)
    float localSum = 0.0f;
    [unroll] for (int j = 0; j < 8; ++j)
    {
        float a = j * 0.78539816f;
        float2 inner = float2(cos(a), sin(a)) * pixel * 14.0f;
        float2 outer = inner * 2.4f;
        float2 pickAt = (j & 1) ? outer : inner;
        float3 around = frame.SampleLevel(pointSampler, saturate(input.uv + pickAt), 0).rgb;
        localSum += max(around.r, max(around.g, around.b));
    }
    float local = localSum / 8.0f;
    // (what is above its surroundings, and above a level that holds out lit surfaces and their glints, only the lights
    // themselves reach: by how much, not whether, so a lamp too small to fill a pixel gives the light it has and not a
    // flicker of on and off as it moves)
    // (by the strongest channel, not the brightness: a neon strip, orange or blue, is as lit as a white lamp)
    float threshold = max(0.72f, local + 0.2f);
    float2 o = pixel * 0.5f;
    float3 sum = 0.0f.xxx;
    float depthSum = 0.0f;
    [unroll] for (int i = 0; i < 4; ++i)
    {
        float2 at = input.uv + float2((i & 1) ? o.x : -o.x, (i & 2) ? o.y : -o.y);
        float3 color = frame.SampleLevel(pointSampler, saturate(at), 0).rgb;
        float peak = max(color.r, max(color.g, color.b));
        float source = min(max(peak - threshold, 0.0f) * 4.0f, 1.0f);
        float seen = viewDepth(at);
        if (seen <= 0.0f)
            source = 0.0f;
        // (the light in the colour it is, at the strength of the brightest channel: a coloured one glows as much as
        // a white one)
        // (a little more of the colour than it has: light that blurs and adds over a lit surface goes towards white
        // as it is, and a coloured one should stay its colour. White stays white)
        float3 lit = pow(color / max(peak, 0.001f), 1.4f) * source;
        sum += lit;
        depthSum += min(seen, 20000.0f) * source;
    }
    // (the depth in thousands of units: the sums of the blur chain stay in the half floats' range)
    return float4(sum * 0.25f, depthSum * 0.00025f);
}

// the sun's shafts: how much of the way along the picture towards the sun is open sky, where the view looks towards the
// sun, in the air between the eye and the surface
float3 sunShafts(float2 uv, float d, float3 view, float jitter, float2 sunAt, float3 sunDir, float sunFacing)
{
    // (the sky itself already has the sun's glow in it: what is added there stays near the sun and is slight, and
    // the light in the air shows over what is drawn before the sky)
    float towardSun = saturate(dot(view, sunDir));
    float phase = d <= 0.0f ? 0.35f * pow(towardSun, 24.0f) : lerp(0.1f, 1.0f, pow(towardSun, 5.0f));
    if (phase <= 0.001f)
        return 0.0f.xxx;
    float2 toward = sunAt - uv;
    float gap = length(toward);
    float2 dir = toward / max(gap, 0.0001f);
    float2 stride = dir * min(gap, reach) / 40.0f;
    float2 at = uv + stride * jitter;
    float lit = 0.0f;
    float weight = 1.0f;
    float total = 0.0f;
    [loop] for (int i = 0; i < 40; ++i)
    {
        lit += (viewDepth(at) <= 0.0f ? 1.0f : 0.0f) * weight;
        total += weight;
        weight *= 0.96f;
        at += stride;
    }
    lit /= total;
    float air = d <= 0.0f ? 1.0f : 1.0f - exp(-d * haze * 0.0006f);
    return sunColor * (lit * phase * air * sunStrength * sunFacing * 0.5f);
}

// the scene's lights (the ones set in the Actors tab): the light on the air along the view ray, from where the ray
// enters the light's reach to where it ends on a surface; each step with the light's fall off, a spot's cone, how much
// of the light scatters towards the eye, and whether the picture has something between that point and the light.
// Two parts, so a light stays a light and doesn't fill the room: a soft halo that is the light's reach and doesn't
// change with how bright it is, and a bright core close round the light that is what its brightness (and the strength
// asked) raises. Each light is then held under what the picture can show, so asking for more makes the core wider and
// whiter, and not the whole frame the light's colour
float3 lightShafts(float d, float3 ray, float jitter, float gain)
{
    float3 sum = 0.0f.xxx;
    float tMax = d > 0.0f ? d : 3000.0f;
    float3 toEye = -normalize(ray);
    int count = (int)(lightCount + 0.5f);
    [loop] for (int l = 0; l < 8; ++l)
    {
        if (l >= count)
            break;
        float3 center = lightA[l].xyz;
        float radius = lightA[l].w;
        // (where the ray is within the radius of the light)
        float a = dot(ray, ray);
        float b = dot(ray, center);
        float c = dot(center, center) - radius * radius;
        float disc = b * b - a * c;
        if (disc <= 0.0f)
            continue;
        float root = sqrt(disc);
        float t0 = max((b - root) / a, 0.0f);
        float t1 = min((b + root) / a, tMax);
        if (t1 <= t0)
            continue;
        float bright = sqrt(max(lightB[l].w, 0.0f));
        float coreRadius = radius * (0.05f + 0.02f * bright);
        float dt = (t1 - t0) / 12.0f;
        float halo = 0.0f;
        float core = 0.0f;
        [loop] for (int i = 0; i < 12; ++i)
        {
            float3 point3 = ray * (t0 + dt * (i + jitter));
            float3 toLight = center - point3;
            float dist = max(length(toLight), 0.001f);
            float reachFall = saturate(1.0f - dist / radius);
            float fall = reachFall * reachFall;
            float3 travel = -toLight / dist;
            float cone = 1.0f;
            if (lightC[l].w < 1.5f)
                cone = smoothstep(lightC[l].w, lightD[l].x, dot(travel, lightC[l].xyz));
            if (fall * cone <= 0.0f)
                continue;
            float cosTheta = dot(travel, toEye);
            float phase = 0.5f * 0.84f / pow(1.16f - 0.8f * cosTheta, 1.5f);
            // (three points on the way to the light: in the picture, in front of the surface seen there, they're in shade)
            float visible = 1.0f;
            [unroll] for (int k = 1; k <= 3; ++k)
            {
                float3 q = point3 + toLight * (k * 0.22f);
                float f = dot(q, forward);
                if (f <= 0.01f)
                    continue;
                float2 quv = float2(0.5f - 0.5f * dot(q, left) / (f * tanX), 0.5f - 0.5f * dot(q, up) / (f * tanY));
                if (quv.x <= 0.0f || quv.x >= 1.0f || quv.y <= 0.0f || quv.y >= 1.0f)
                    continue;
                float seen = viewDepth(quv);
                if (seen > 0.0f && seen < f - (4.0f + 0.01f * f))
                    visible *= 0.3f;
            }
            float lit = cone * visible;
            halo += fall * lit * phase;
            float q2 = dist / coreRadius;
            core += reachFall * lit * (0.6f + 0.4f * phase) / (1.0f + q2 * q2);
        }
        float3 v = lightB[l].rgb * (halo * 0.3f * dt / radius + core * 0.35f * bright * dt / coreRadius) * gain;
        // (held under what the picture can show, by its strongest channel so the colour stays what it is)
        float m = max(v.r, max(v.g, v.b));
        v *= m > 0.0001f ? (1.0f - exp(-m)) / m : 1.0f;
        sum += v;
    }
    return sum;
}

)"
                                                R"(// The glow's blur chain. Down: each level from the one before with a wide filter of 13 samples (it holds the small
// bright points from flickering as the view moves). Up: the coarser level's sum, spread with a tent filter, added to
// this level's own times its weight (the wider the more: the halo falls off as the distance, as a glow does, and not
// as its square). The first level of that is the glow
float4 downPass(VS_OUTPUT input) : SV_Target
{
    float2 uv = input.uv;
    float4 e = glowMap.SampleLevel(linearSampler, uv, 0);
    float4 a = glowMap.SampleLevel(linearSampler, uv + texel * float2(-2, -2), 0);
    float4 b = glowMap.SampleLevel(linearSampler, uv + texel * float2(0, -2), 0);
    float4 c = glowMap.SampleLevel(linearSampler, uv + texel * float2(2, -2), 0);
    float4 d = glowMap.SampleLevel(linearSampler, uv + texel * float2(-2, 0), 0);
    float4 f = glowMap.SampleLevel(linearSampler, uv + texel * float2(2, 0), 0);
    float4 g = glowMap.SampleLevel(linearSampler, uv + texel * float2(-2, 2), 0);
    float4 h = glowMap.SampleLevel(linearSampler, uv + texel * float2(0, 2), 0);
    float4 i = glowMap.SampleLevel(linearSampler, uv + texel * float2(2, 2), 0);
    float4 j = glowMap.SampleLevel(linearSampler, uv + texel * float2(-1, -1), 0);
    float4 k = glowMap.SampleLevel(linearSampler, uv + texel * float2(1, -1), 0);
    float4 l = glowMap.SampleLevel(linearSampler, uv + texel * float2(-1, 1), 0);
    float4 m = glowMap.SampleLevel(linearSampler, uv + texel * float2(1, 1), 0);
    return e * 0.125f + (a + c + g + i) * 0.03125f + (b + d + f + h) * 0.0625f + (j + k + l + m) * 0.125f;
}
float4 upPass(VS_OUTPUT input) : SV_Target
{
    float2 uv = input.uv;
    float4 own = glowMap2.SampleLevel(linearSampler, uv, 0) * weight;
    if (useCoarse < 0.5f)
        return own;
    float4 tent = glowMap.SampleLevel(linearSampler, uv, 0) * 0.25f;
    tent += glowMap.SampleLevel(linearSampler, uv + texel * float2(-1, 0), 0) * 0.125f;
    tent += glowMap.SampleLevel(linearSampler, uv + texel * float2(1, 0), 0) * 0.125f;
    tent += glowMap.SampleLevel(linearSampler, uv + texel * float2(0, -1), 0) * 0.125f;
    tent += glowMap.SampleLevel(linearSampler, uv + texel * float2(0, 1), 0) * 0.125f;
    tent += glowMap.SampleLevel(linearSampler, uv + texel * float2(-1, -1), 0) * 0.0625f;
    tent += glowMap.SampleLevel(linearSampler, uv + texel * float2(1, -1), 0) * 0.0625f;
    tent += glowMap.SampleLevel(linearSampler, uv + texel * float2(-1, 1), 0) * 0.0625f;
    tent += glowMap.SampleLevel(linearSampler, uv + texel * float2(1, 1), 0) * 0.0625f;
    return own + tent;
}

// the picture at 128 by 72, each pixel from 16 samples (the fog's light, once blurred further by the chain)
float4 ambientPass(VS_OUTPUT input) : SV_Target
{
    float2 footprint = float2(1.0f, 1.0f) / float2(128.0f, 72.0f);
    float3 sum = 0.0f.xxx;
    [unroll] for (int j = 0; j < 4; ++j)
    {
        [unroll] for (int i = 0; i < 4; ++i)
        {
            float2 at = input.uv + (float2(i + 0.5f, j + 0.5f) / 4.0f - 0.5f) * footprint;
            sum += frame.SampleLevel(pointSampler, saturate(at), 0).rgb;
        }
    }
    return float4(sum / 16.0f, 1.0f);
}

// the sky's bright part for finding the sun the game draws: over the sky only, how bright each pixel is (a plateau of
// the sky's brightest, the sun and its glow, and not what's dimmer) times where it is; the averages of these over the
// picture, which the chain's last level holds as one pixel, give the sun's place as their ratio
float4 skyPass(VS_OUTPUT input) : SV_Target
{
    float2 footprint = float2(1.0f, 1.0f) / 128.0f;
    float3 sum = 0.0f.xxx;
    float lumaSum = 0.0f;
    [unroll] for (int j = 0; j < 4; ++j)
    {
        [unroll] for (int i = 0; i < 4; ++i)
        {
            float2 at = input.uv + (float2(i + 0.5f, j + 0.5f) / 4.0f - 0.5f) * footprint;
            float luma = dot(frame.SampleLevel(pointSampler, saturate(at), 0).rgb, float3(0.2126f, 0.7152f, 0.0722f));
            lumaSum += luma;
            if (viewDepth(at) > 0.0f)
                continue;
            float w = saturate((luma - 0.8f) / 0.2f);
            w *= w;
            sum += float3(at * w, w);
        }
    }
    // (the alpha: how bright the whole picture is, for the fog's own brightness)
    return float4(sum / 16.0f, lumaSum / 16.0f);
}

// the sun's direction as the game's sky has it, kept between frames (the sky doesn't move with the camera): this
// frame's find, where the sky has a bright enough part in view, moved towards from the last frame's by a part (all the
// way the first time, or when it is somewhere else now), and the last frame's where it hasn't. In xyz, the world
// direction; w is 1 once it has one. One pixel, drawn from the pixel before it and the sky chain's one
float4 sunStatePass(VS_OUTPUT input) : SV_Target
{
    // (the second pixel keeps how bright the picture is, eased frame to frame so the fog's brightness doesn't pump)
    if (input.pos.x > 1.0f)
    {
        float4 lumaBefore = glowMap.Load(int3(1, 0, 0));
        float measured = glowMap2.Load(int3(0, 0, 0)).a;
        return float4(lumaBefore.w > 0.5f ? lerp(lumaBefore.x, measured, 0.06f) : measured, 0.0f, 0.0f, 1.0f);
    }
    float4 before = glowMap.Load(int3(0, 0, 0));
    float4 sky = glowMap2.Load(int3(0, 0, 0));
    float sure = smoothstep(0.0001f, 0.001f, sky.b);
    if (sure <= 0.05f)
        return before;
    float2 at = sky.rg / max(sky.b, 0.000001f);
    float3 found = normalize(rayOf(at));
    float3 held = before.w > 0.5f ? before.xyz : found;
    float rate = before.w > 0.5f ? (dot(held, found) > 0.97f ? 0.12f : 0.5f) : 1.0f;
    return float4(normalize(lerp(held, found, rate * sure)), 1.0f);
}

// bright things (a lamp, a screen, a muzzle flash, a lit window) glowing into the air round them, on what is behind
// them and not over what is in front: the blur chain's sum, shown on surfaces at or behind the (brightness weighted)
// depth its light came from
float3 glowOf(float2 uv, float d)
{
    float4 tap = glowMap.SampleLevel(linearSampler, uv, 0);
    float lit = max(tap.r, max(tap.g, tap.b));
    if (lit <= 0.0001f)
        return 0.0f.xxx;
    float from = tap.a / lit * 1000.0f;
    float behind = d <= 0.0f ? 1.0f : smoothstep(from * 0.6f, from * 0.97f, d);
    return tap.rgb * behind;
}

// the light added to the picture, held below 1 softly: the way up to it as it was, then bending over, so a very bright
// source (or a strong setting) goes to white at its core and not to a flat blob
float3 softClip(float3 x)
{
    // (by the strongest channel, the others with it: the colour is kept as it goes towards 1)
    float strongest = max(x.r, max(x.g, x.b));
    if (strongest <= 0.6f)
        return x;
    float held = 0.6f + 0.4f * (1.0f - exp(-(strongest - 0.6f) / 0.4f));
    return x * (held / strongest);
}

// The fog: thickest at a height and thinning above it as an exponential; how much of the way to a surface (or, for the
// sky, a far way) it covers, from the integral of its density along the line of sight
float hash3(float3 p)
{
    p = frac(p * 0.3183099f + 0.1f);
    p *= 17.0f;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float valueNoise(float3 x)
{
    float3 i = floor(x);
    float3 f = frac(x);
    f = f * f * (3.0f - 2.0f * f);
    float a = lerp(lerp(hash3(i), hash3(i + float3(1, 0, 0)), f.x), lerp(hash3(i + float3(0, 1, 0)), hash3(i + float3(1, 1, 0)), f.x), f.y);
    float b = lerp(lerp(hash3(i + float3(0, 0, 1)), hash3(i + float3(1, 0, 1)), f.x), lerp(hash3(i + float3(0, 1, 1)), hash3(i + float3(1, 1, 1)), f.x), f.y);
    return lerp(a, b, f.z);
}
// the fog's thickness is not the same everywhere: patches of thicker and thinner air, fixed in the world, found at
// three points along the way and averaged
float fogPatches(float3 ray, float along)
{
    float sum = 0.0f;
    [unroll] for (int i = 0; i < 3; ++i)
    {
        float3 at = (camPos.xyz + ray * (along * (0.25f + 0.25f * i))) * 0.0035f;
        sum += 0.65f * valueNoise(at) + 0.35f * valueNoise(at * 2.3f + 7.1f);
    }
    return lerp(0.55f, 1.45f, sum / 3.0f);
}

float fogAmountOf(float d, float3 ray)
{
    float along = d <= 0.0f ? 7000.0f : d;
    float k = fogParams.x;
    float dz = ray.z * along;
    float aboveBase = fogParams.z - fogParams.y;
    float atCamera = min(exp(-k * aboveBase), 6.0f);
    float kd = k * dz;
    float shape = abs(kd) < 0.001f ? 1.0f : (1.0f - exp(-kd)) / kd;
    float patches = d <= 0.0f ? 1.0f : fogPatches(ray, along);
    float tau = fogDensity * 0.00012f * length(ray) * along * atCamera * shape * patches;
    return (1.0f - exp(-max(tau, 0.0f))) * (d <= 0.0f ? 0.7f : 1.0f);
}

// What the fog is made of, to the eye: the light of the day (as bright as the picture is, tinted by the sun's colour),
// the sun's own scattered in it (most looking towards the sun), and nothing of what isn't lit: the lights' and the
// glow's, in the air, are added over it
float3 fogColorOf(float3 view, float3 sunDir, float3 around, float sunFacing)
{
    // (what lights fog is what lights the room: the picture's own light, blurred wide, is the nearest to that there is
    // here. Dark where the scene is dark, bright where lamps or windows are, and the colour of what they light; with
    // a little of the day's sky for the floor of it)
    float3 base = around * 0.9f + lerp(float3(0.62f, 0.68f, 0.78f), sunColor, 0.4f) * 0.02f;
    float towards = pow(saturate(dot(view, sunDir)), 3.0f);
    float3 fromSun = sunColor * (min(sunStrength, 1.5f) * sunFacing * (0.1f + 0.5f * towards) * 0.5f);
    return base + fromSun;
}

// the air itself: the light of the sun scattered towards the eye along the way to a surface, a lift in the distance
// that grows with the haze, strongest looking towards the sun. The amount is what the other lights' strengths ask
float3 hazeOf(float d, float3 view, float3 sunDir)
{
    if (d <= 0.0f)
        return 0.0f.xxx;
    float air = 1.0f - exp(-d * haze * 0.00004f);
    float towards = pow(saturate(dot(view, sunDir)), 4.0f);
    return sunColor * (air * (0.12f + 0.5f * towards) * hazeAmount);
}

float4 volumetric(VS_OUTPUT input) : SV_Target
{
    float3 picture = saturate(frame.SampleLevel(pointSampler, input.uv, 0).rgb);
    float d = viewDepth(input.uv);
    float3 ray = rayOf(input.uv);
    float jitter = noise(input.pos.xy);
    float3 added = 0.0f.xxx;
    // (the sun in the sky the game draws, as kept from the frames it was in view; the editor's sun before it has been)
    float4 sunState = glowMap2.Load(int3(0, 0, 0));
    float3 sunDir = sunState.w > 0.5f ? normalize(sunState.xyz) : toSun;
    float along = dot(sunDir, forward);
    float2 sunAt = float2(0.5f - 0.5f * dot(sunDir, left) / (max(along, 0.05f) * tanX),
                          0.5f - 0.5f * dot(sunDir, up) / (max(along, 0.05f) * tanY));
    float sunFacing = smoothstep(-0.5f, 0.2f, along);
    float fog = fogDensity > 0.0f ? fogAmountOf(d, ray) : 0.0f;
    if (fog > 0.0f)
    {
        float3 around = ambientMap.SampleLevel(linearSampler, input.uv, 0).rgb;
        picture = lerp(picture, saturate(fogColorOf(normalize(ray), sunDir, around, sunFacing)), fog);
    }
    if (sunStrength > 0.0f && sunFacing > 0.0f)
        added += sunShafts(input.uv, d, normalize(ray), jitter, sunAt, sunDir, sunFacing);
    if (lightsStrength > 0.0f && lightCount > 0.5f)
        added += lightShafts(d, ray, jitter, lightsStrength * (0.6f + 0.4f * sqrt(haze + 2.0f * fogDensity)));
    if (glowStrength > 0.0f)
    {
        // (the glow shows in the air: more haze, more of it; held under 1 on its own, so turning it up gives more of
        // the glow round a lamp and not a washed out frame)
        float3 g = glowOf(input.uv, d) * (glowStrength * 0.25f * max(sqrt(haze + 2.0f * fogDensity), 0.3f) * (1.0f + 1.5f * fog));
        // (held down by its strongest channel, all the channels together: a coloured glow stays its colour, where each
        // held by itself would turn it to white as the strong one flattens)
        added += g / (1.0f + max(g.r, max(g.g, g.b)));
    }
    if (haze > 0.0f)
        added += hazeOf(d, normalize(ray), sunDir);
    added = softClip(max(added, 0.0f.xxx));
    return float4(1.0f - (1.0f - picture) * (1.0f - added), 1.0f);
}
)";

        struct OcclusionConstants
        {
            float forward[3];
            float tanX;
            float left[3];
            float tanY;
            float up[3];
            float strength;
            float pixel[2];
            float radius;
            float zNear;
            float depthMode;
            float unused0;
            float unused1;
            float unused2;
        };
        static_assert(sizeof(OcclusionConstants) % 16 == 0);

        struct VolumetricConstants
        {
            float forward[3];
            float tanX;
            float left[3];
            float tanY;
            float up[3];
            float sunStrength;
            float toSun[3];
            float reach;
            float sunColor[3];
            float haze;
            float sunUV[2];
            float zNear;
            float depthMode;
            float pixel[2];
            float facing;
            float lightCount;
            float lightsStrength;
            float glowStrength;
            float hazeAmount;
            float fogDensity;
            float lightA[8][4];
            float lightB[8][4];
            float lightC[8][4];
            float lightD[8][4];
            float fogParams[4];
            float camPos[4];
        };
        static_assert(sizeof(VolumetricConstants) % 16 == 0);

        // Compiles one of these shaders' entries
        bool CompileScreenShader(const char* source, size_t size, const char* name, const char* entry,
                                 const char* target, ID3DBlob*& code)
        {
            ID3DBlob* errors = nullptr;
            const auto result = GuardedCompile(source, size, name, nullptr, nullptr, entry, target,
                                                D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
            if (FAILED(result))
                LOG_ERROR("Couldn't compile the {}'s {} ({})", name, entry,
                          errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
            SafeRelease(errors);
            return SUCCEEDED(result);
        }

        struct ShaderJobStart
        {
            std::shared_ptr<ShaderJob> job;
            // tried in turn: the first that compiles is the one used
            std::vector<std::string> sources;
            std::string name;
            std::string entry;
        };

        void RunShaderJob(std::unique_ptr<ShaderJobStart> start)
        {
            const auto job = start->job;
            try
            {
                std::lock_guard lock(shaderJobMutex);
                const auto began = GetTickCount64();
                for (std::size_t i = 0; i < start->sources.size() && !job->ok; ++i)
                {
                    const std::string& source = start->sources[i];
                    ID3DBlob* vertexCode = nullptr;
                    ID3DBlob* pixelCode = nullptr;
                    if (CompileScreenShader(source.data(), source.size(), start->name.c_str(), "vs", "vs_4_0",
                                            vertexCode) &&
                        CompileScreenShader(source.data(), source.size(), start->name.c_str(), start->entry.c_str(),
                                            "ps_4_0", pixelCode))
                    {
                        job->vertexCode = vertexCode;
                        job->pixelCode = pixelCode;
                        job->plainer = i > 0;
                        job->ok = true;
                    }
                    else
                    {
                        if (vertexCode)
                            vertexCode->Release();
                        if (pixelCode)
                            pixelCode->Release();
                        if (i + 1 < start->sources.size())
                            LOG_ERROR("The {}'s shader wouldn't compile; trying the plainer one", start->name);
                    }
                }
                job->took = GetTickCount64() - began;
            }
            catch (...)
            {
                // (it is finished, and failed: what is left to say is said by whoever asked)
            }
            job->finished.store(true, std::memory_order_release);
        }

        unsigned __stdcall ShaderJobThread(void* argument)
        {
            onShaderJobThread = true;
            RunShaderJob(std::unique_ptr<ShaderJobStart>(static_cast<ShaderJobStart*>(argument)));
            --shaderJobsRunning;
            return 0;
        }

        // Starts a compile of the shader's sources (each with a vertex shader "vs" and a pixel shader of this entry) on a
        // thread of its own, with room on its stack for what the compiler does with a long shader (the stack is only set
        // aside: it is not used unless the compiler uses it). Where no thread is to be had it is compiled here, as it
        // was before.
        std::shared_ptr<ShaderJob> StartShaderJob(std::vector<std::string> sources, std::string name, std::string entry)
        {
            auto job = std::make_shared<ShaderJob>();
            auto* start = new ShaderJobStart{job, std::move(sources), std::move(name), std::move(entry)};
            ++shaderJobsRunning;
            const auto thread = reinterpret_cast<HANDLE>(
                _beginthreadex(nullptr, 8u << 20, ShaderJobThread, start, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
            if (thread)
                CloseHandle(thread);
            else
            {
                LOG_ERROR("No thread for the {}'s shader compile; it is compiled on the draw thread", start->name);
                --shaderJobsRunning;
                RunShaderJob(std::unique_ptr<ShaderJobStart>(start));
            }
            return job;
        }

        bool MakeConstantBuffer(UINT size, ID3D11Buffer*& buffer)
        {
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = size;
            desc.Usage = D3D11_USAGE_DYNAMIC;
            desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            return SUCCEEDED(device->CreateBuffer(&desc, nullptr, &buffer));
        }

        template <typename T>
        bool WriteConstants(ID3D11Buffer* buffer, const T& constants)
        {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return false;
            std::memcpy(mapped.pData, &constants, sizeof(T));
            context->Unmap(buffer, 0);
            return true;
        }

        // The state a full screen triangle over the back buffer needs (the caller saved the game's, and puts it back)
        void BeginScreenTriangle(ID3D11RenderTargetView* target, float width, float height, ID3D11VertexShader* vertex,
                                 ID3D11PixelShader* pixel)
        {
            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            const float factor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, factor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->OMSetRenderTargets(1, &target, nullptr);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(vertex, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(pixel, nullptr, 0);
            context->PSSetSamplers(0, 1, &pointSampler);
        }

        // ---- Particles ---------------------------------------------------------------------------------------------
        //
        // The scene's emitters (Types::ParticleEmitter), drawn over the frame behind what the depth buffer has in front of
        // them. Nothing is kept from one frame to the next: the vertex shader works out where every particle (and every
        // piece of its trail) is from its number and the film's time, so a rewind, a scrub and a capture see the same.
        // Each particle is a quad from two ends on the picture (a streak, or a piece of ribbon), six vertices of a draw
        // that has no vertex buffer.
        constexpr char PARTICLE_SHADER[] = R"(
cbuffer Particles : register(b0)
{
    float3 camPos; float tanX;
    float3 forward; float tanY;
    float3 left; float zNear;
    float3 up; float depthMode;
    float2 viewport; float time; float history;  // history: seconds the path covers, ending now
    uint4 counts;      // the first particle's number, pieces for each (1 and its trail's), the seed, the sprite
    float4 timing;     // particles a second, how long it puts them out, a life, how far a life may differ
    float4 launch;     // speed, how far it may differ, half the spread (radians; below 0 for every way), the shape
    float4 sizing;     // size, how far it may differ, its size at the end of its life (times), the place's radius
    float4 force;      // gravity (down), drag, how far they wander, over how many units
    float4 windTw;     // the wind, how much each twinkles
    float4 look;       // opacity, how much of a life it takes to appear, and to go, brightness
    float4 streak;     // seconds of streak behind it, the trail's seconds, how much it fades, how wide it is
    float4 bounceP;    // how much it keeps of its speed, how much of its slide, the floor's height, 1 when there is one
    float4 tail;       // pieces of trail, how soft against what it meets (units), 1 when it is laid over (not added)
    float4 color0;
    float4 color1;
    float4 imageP;     // a picture's height over its width, how fast it turns (turns a second), 1 when black is clear, 1 for its own colours
    float4 pathPos[33];
    float4 pathAim[33];
    float4 birthA[33];  // what a particle is born with, as it was when it was (the same samples): life, how far it may differ, speed, how far it may differ
    float4 birthB[33];  // size, how far it may differ, the share of the particles put out, half the spread (radians)
    float4 birthC[33];  // the place's radius
};
Texture2D<float> depthBuffer : register(t0);
Texture2D<float4> spriteImage : register(t1);
SamplerState pointSampler : register(s0);
SamplerState linearSampler : register(s1);
struct VS_OUTPUT
{
    float4 pos : SV_POSITION;
    nointerpolation float4 seg : TEXCOORD0;   // the piece's two ends on the picture, in pixels
    nointerpolation float4 info : TEXCOORD1;  // their radii (pixels) and their distances along the view
    nointerpolation float4 colA : TEXCOORD2;  // colour and opacity at each end
    nointerpolation float4 colB : TEXCOORD3;
    nointerpolation float4 misc : TEXCOORD4;  // a number of its own, its age, 1 when its ends are round
};
uint4 pcg4d(uint4 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    v ^= v >> 16u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    return v;
}
float4 unit4(uint4 h)
{
    return float4(h >> 8u) * (1.0f / 16777216.0f);
}
float sq(float x) { return x * x; }
// where a particle is after t seconds: thrown from x0 at v0, pulled down, slowed by the air that moves with the wind
float3 flyTo(float t, float3 x0, float3 v0, out float3 vel)
{
    float k = force.y;
    float3 g = float3(0.0f, 0.0f, -force.x);
    float3 w = windTw.xyz;
    float3 u0 = v0 - w;
    float kt = k * t;
    float e = exp(-kt);
    float f; float h;
    if (kt < 0.05f)
    {
        f = t * (1.0f - kt * 0.5f + kt * kt / 6.0f - kt * kt * kt / 24.0f);
        h = t * t * (0.5f - kt / 6.0f + kt * kt / 24.0f - kt * kt * kt / 120.0f);
    }
    else
    {
        f = (1.0f - e) / k;
        h = (t - f) / k;
    }
    vel = w + u0 * e + g * f;
    return x0 + w * t + u0 * f + g * h;
}
// the same off a floor: up to three bounces, each keeping some of its speed, a particle still when it has little left
float3 trace(float t, float3 x0, float3 v0, out float3 vel)
{
    float floorZ = bounceP.z;
    if (bounceP.w < 0.5f || x0.z < floorZ)
        return flyTo(t, x0, v0, vel);
    float3 x = x0;
    float3 v = v0;
    float remain = t;
    [loop] for (int b = 0; b < 3; ++b)
    {
        float3 ve;
        float3 xe = flyTo(remain, x, v, ve);
        if (xe.z >= floorZ)
        {
            vel = ve;
            return xe;
        }
        float lo = 0.0f;
        float hi = remain;
        [loop] for (int i = 0; i < 12; ++i)
        {
            float mid = 0.5f * (lo + hi);
            float3 vm;
            float3 xm = flyTo(mid, x, v, vm);
            if (xm.z >= floorZ)
                lo = mid;
            else
                hi = mid;
        }
        float3 vi;
        float3 xi = flyTo(hi, x, v, vi);
        xi.z = floorZ;
        remain -= hi;
        float vz = -vi.z * bounceP.x;
        if (vz < 15.0f)
        {
            vel = float3(0.0f, 0.0f, 0.0f);
            return xi;
        }
        v = float3(vi.xy * (1.0f - bounceP.y), vz);
        x = xi;
    }
    float3 ve;
    float3 xe = flyTo(remain, x, v, ve);
    xe.z = max(xe.z, floorZ);
    vel = ve;
    return xe;
}
// how far the air carries one off its way by a moment: what it is then, less what it was when it started
float3 wobble(float t, float3 ph)
{
    return force.z * float3(sin(t * 1.7f + ph.x) + 0.5f * sin(t * 3.1f + ph.y * 1.3f),
                            sin(t * 1.3f + ph.y) + 0.5f * sin(t * 2.7f + ph.z * 1.7f),
                            0.6f * (sin(t * 1.9f + ph.z) + 0.5f * sin(t * 3.3f + ph.x * 1.1f)));
}
bool project(float3 p, out float2 px, out float z)
{
    float3 d = p - camPos;
    z = dot(d, forward);
    px = float2(0.0f, 0.0f);
    if (z < 4.0f)
        return false;
    float xs = -dot(d, left) / (z * tanX);
    float ys = dot(d, up) / (z * tanY);
    px = float2(0.5f + 0.5f * xs, 0.5f - 0.5f * ys) * viewport;
    return true;
}
)"
                                             R"(// one end of a piece, as the particle is at an age: where it is on the picture, how big, how far, its colour
struct Point
{
    float2 px; float z; float radius; float4 color;
};
bool pointAt(float age, float life, float3 ph, float3 p0, float3 v0, float tb, float size, float4 rnd, float fade,
             float width, out Point o)
{
    float3 vel;
    float3 p = trace(age, p0, v0, vel);
    if (force.z > 0.0f)
        p += wobble(tb + age, ph) - wobble(tb, ph);
    if (bounceP.w > 0.5f && p0.z >= bounceP.z)
        p.z = max(p.z, bounceP.z);
    o.px = float2(0.0f, 0.0f); o.z = 0.0f; o.radius = 0.0f; o.color = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (!project(p, o.px, o.z))
        return false;
    float lt = saturate(age / life);
    float grow = lerp(1.0f, sizing.z, lt);
    float rTrue = 0.5f * size * grow * width * viewport.y * 0.5f / (o.z * tanY);
    o.radius = max(rTrue, 0.7f);
    float env = smoothstep(0.0f, max(look.y, 0.0001f), lt) * (1.0f - smoothstep(1.0f - look.z - 0.0001f, 1.0f, lt));
    float tw = 1.0f - windTw.w * (0.5f + 0.5f * sin(age * (9.0f + rnd.z * 14.0f) + rnd.w * 6.2832f));
    float alpha = env * look.x * tw * fade * min(1.0f, sq(rTrue / 0.7f));
    o.color = float4(lerp(color0.rgb, color1.rgb, lt) * look.w, alpha);
    return true;
}
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT o = (VS_OUTPUT)0;
    o.pos = float4(2.0f, 2.0f, 0.5f, 1.0f);
    uint inst = id / 6u;
    uint corner = id % 6u;
    uint n = counts.x + inst / counts.y;
    uint seg = inst % counts.y;
    float4 r = unit4(pcg4d(uint4(n, counts.z, 11u, 5u)));
    float4 r2 = unit4(pcg4d(uint4(n, counts.z, 29u, 8u)));
    float4 r3 = unit4(pcg4d(uint4(n, counts.z, 53u, 3u)));
    float tb = (float)n / timing.x;
    if (tb > timing.y)
        return o;
    float age = time - tb;
    if (age < 0.0f)
        return o;

    // what it was born with, and where it started: as the emitter's keys and path were then
    float f = saturate((tb - (time - history)) / max(history, 0.0001f)) * 32.0f;
    int i0 = min((int)f, 31);
    float fr = f - (float)i0;
    float4 bA = lerp(birthA[i0], birthA[i0 + 1], fr);
    float4 bB = lerp(birthB[i0], birthB[i0 + 1], fr);
    float radius = lerp(birthC[i0].x, birthC[i0 + 1].x, fr);
    float life = max(bA.x * (1.0f + bA.y * (2.0f * r.x - 1.0f)), 0.05f);
    if (age > life)
        return o;
    // (a rate below its most puts out only some of them)
    if (unit4(pcg4d(uint4(n, counts.z, 71u, 2u))).x > bB.z)
        return o;
    float3 p0 = lerp(pathPos[i0].xyz, pathPos[i0 + 1].xyz, fr);
    float3 aim = lerp(pathAim[i0].xyz, pathAim[i0 + 1].xyz, fr);
    aim = dot(aim, aim) > 0.0001f ? normalize(aim) : float3(0.0f, 0.0f, 1.0f);
    float3 side = normalize(cross(aim, abs(aim.z) < 0.99f ? float3(0.0f, 0.0f, 1.0f) : float3(1.0f, 0.0f, 0.0f)));
    float3 top = cross(side, aim);
    int shape = (int)(launch.w + 0.5f);
    float3 offset = float3(0.0f, 0.0f, 0.0f);
    if (shape == 1)
    {
        float cz = 2.0f * r2.x - 1.0f;
        float a = 6.2832f * r2.y;
        float sz = sqrt(max(1.0f - cz * cz, 0.0f));
        offset = float3(sz * cos(a), sz * sin(a), cz) * radius * pow(r2.z, 0.3333f);
    }
    else if (shape == 2)
    {
        float a = 6.2832f * r2.x;
        offset = (side * cos(a) + top * sin(a)) * radius * sqrt(r2.y);
    }
    else if (shape == 3)
        offset = side * radius * (2.0f * r2.x - 1.0f);
    p0 += offset;

    // which way and how fast
    float3 dir;
    if (launch.z < 0.0f)
    {
        float cz = 2.0f * r3.x - 1.0f;
        float a = 6.2832f * r3.y;
        float sz = sqrt(max(1.0f - cz * cz, 0.0f));
        dir = float3(sz * cos(a), sz * sin(a), cz);
    }
    else
    {
        float cs = 1.0f - r3.x * (1.0f - cos(bB.w));
        float sn = sqrt(max(1.0f - cs * cs, 0.0f));
        float a = 6.2832f * r3.y;
        dir = aim * cs + (side * cos(a) + top * sin(a)) * sn;
    }
    float3 v0 = dir * max(bA.z * (1.0f + bA.w * (2.0f * r3.z - 1.0f)), 0.0f);
    float size = bB.x * (1.0f + bB.y * (2.0f * r.y - 1.0f));
    float3 ph = p0.yzx / force.w + r2.xyz * 0.8f;
    float4 rnd = float4(r.z, r.w, r2.w, r3.w);

    // its two ends: itself (with a streak behind it, when it has one), or a piece of the trail it leaves
    Point a;
    Point b;
    float capped = 0.0f;
    if (seg == 0)
    {
        if (!pointAt(age, life, ph, p0, v0, tb, size, rnd, 1.0f, 1.0f, b))
            return o;
        a = b;
        if (streak.x > 0.0f && counts.w != 4u)
        {
            if (!pointAt(max(age - streak.x, 0.0f), life, ph, p0, v0, tb, size, rnd, 0.4f, 0.5f, a))
                return o;
        }
        capped = 1.0f;
    }
    else
    {
        float segs = tail.x;
        float j = (float)(seg - 1u);
        float ageB = age - streak.y * j / segs;
        float ageA = max(age - streak.y * (j + 1.0f) / segs, 0.0f);
        if (ageB <= 0.0f)
            return o;
        float fadeB = 1.0f - streak.z * j / segs;
        float fadeA = 1.0f - streak.z * (j + 1.0f) / segs;
        float widthB = streak.w * (1.0f - 0.85f * j / segs);
        float widthA = streak.w * (1.0f - 0.85f * (j + 1.0f) / segs);
        if (!pointAt(ageB, life, ph, p0, v0, tb, size, rnd, fadeB, widthB, b) ||
            !pointAt(ageA, life, ph, p0, v0, tb, size, rnd, fadeA, widthA, a))
            return o;
    }
    float2 axis = b.px - a.px;
    float len = length(axis);
    float2 u = len > 0.001f ? axis / len : float2(1.0f, 0.0f);
    float2 vv = float2(-u.y, u.x);
    float margin = 1.5f;
    float2 cs = float2((corner == 1u || corner == 4u || corner == 5u) ? 1.0f : 0.0f,
                       (corner == 2u || corner == 3u || corner == 5u) ? 1.0f : 0.0f);
    // (a picture turned has corners: room for them)
    float reach = counts.w == 4u ? 1.4143f : 1.0f;
    float2 end = cs.x < 0.5f ? a.px - u * ((capped > 0.5f ? a.radius * reach : 0.0f) + margin)
                             : b.px + u * ((capped > 0.5f ? b.radius * reach : 0.0f) + margin);
    float2 pixel = end + vv * (cs.y * 2.0f - 1.0f) * (max(a.radius, b.radius) * reach + margin);
    o.pos = float4(pixel.x / viewport.x * 2.0f - 1.0f, 1.0f - pixel.y / viewport.y * 2.0f, 0.5f, 1.0f);
    o.seg = float4(a.px, b.px);
    o.info = float4(a.radius, b.radius, a.z, b.z);
    o.colA = a.color;
    o.colB = b.color;
    o.misc = float4(r3.w, age, capped, 0.0f);
    return o;
}
// how far along the view a pixel's surface is (a big number for the sky)
float sceneDepth(float2 uv)
{
    float z = depthBuffer.SampleLevel(pointSampler, saturate(uv), 0);
    if (z >= 1.0f || z <= 0.0f)
        return 1000000.0f;
    return depthMode > 1.5f ? zNear / z : zNear / max(1.0f - z, 0.000001f);
}
float hash21(int2 c)
{
    return (float)(pcg4d(uint4((uint)c.x, (uint)c.y, 91u, 77u)).x >> 8u) * (1.0f / 16777216.0f);
}
float valueNoise(float2 p)
{
    int2 c = (int2)floor(p);
    float2 f = p - floor(p);
    f = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(hash21(c), hash21(c + int2(1, 0)), f.x), lerp(hash21(c + int2(0, 1)), hash21(c + int2(1, 1)), f.x), f.y);
}
float4 ps(VS_OUTPUT input) : SV_Target
{
    float2 p = input.pos.xy;
    float2 a = input.seg.xy;
    float2 b = input.seg.zw;
    float2 axis = b - a;
    float len = length(axis);
    float2 u = len > 0.001f ? axis / len : float2(1.0f, 0.0f);
    float2 ap = p - a;
    float s = dot(ap, u);
    float perp = ap.x * -u.y + ap.y * u.x;
    float t = len > 0.001f ? saturate(s / len) : 0.0f;
    float w = max(lerp(input.info.x, input.info.y, t), 0.5f);
    float2 q;
    if (input.misc.z > 0.5f)
        q = float2(s - clamp(s, 0.0f, len), perp) / w;
    else
    {
        if (s < -0.5f || s > len + 0.5f)
            return float4(0.0f, 0.0f, 0.0f, 0.0f);
        q = float2(0.0f, perp / w);
    }
    float r = length(q);
    uint sprite = counts.w;
    bool image = sprite == 4u && input.misc.z > 0.5f;
    if (!image && r >= 1.0f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    float shade = 0.0f;
    float white = 0.0f;
    float3 own = float3(1.0f, 1.0f, 1.0f);
    if (image)
    {
        float turn = input.misc.x * 6.2832f + input.misc.y * imageP.y * 6.2832f * (frac(input.misc.x * 7.31f) > 0.5f ? 1.0f : -1.0f);
        float2 rq = float2(q.x * cos(turn) - q.y * sin(turn), q.x * sin(turn) + q.y * cos(turn));
        float2 ext = imageP.x <= 1.0f ? float2(1.0f, imageP.x) : float2(1.0f / imageP.x, 1.0f);
        if (abs(rq.x) >= ext.x || abs(rq.y) >= ext.y)
            return float4(0.0f, 0.0f, 0.0f, 0.0f);
        float4 tex = spriteImage.SampleLevel(linearSampler, rq / ext * 0.5f + 0.5f, 0.0f);
        shade = imageP.z > 0.5f ? max(tex.r, max(tex.g, tex.b)) * tex.a : tex.a;
        own = lerp(float3(1.0f, 1.0f, 1.0f), tex.rgb, imageP.w);
    }
    else if (sprite == 1u)
    {
        float core = exp(-r * r * 18.0f);
        shade = core + sq(saturate(1.0f - r)) * 0.4f;
        white = core * 0.6f;
    }
    else if (sprite == 2u)
    {
        float ang = input.misc.x * 6.2832f + input.misc.y * 0.15f;
        float2 rq = float2(q.x * cos(ang) - q.y * sin(ang), q.x * sin(ang) + q.y * cos(ang));
        float noise = valueNoise(rq * 1.8f + input.misc.x * 53.0f) * 0.65f + valueNoise(rq * 4.1f + input.misc.x * 17.0f) * 0.35f;
        shade = sq(saturate(1.0f - r)) * saturate(0.2f + 1.5f * noise);
    }
    else if (sprite == 3u)
    {
        float ang = input.misc.x * 1.5708f;
        float2 rq = float2(q.x * cos(ang) - q.y * sin(ang), q.x * sin(ang) + q.y * cos(ang));
        float2 ar = abs(rq);
        float star = exp(-min(ar.x, ar.y) * 12.0f) * saturate(1.0f - max(ar.x, ar.y));
        float core = exp(-r * r * 14.0f);
        shade = saturate(star * 0.95f + core);
        white = core * 0.5f;
    }
    else
        shade = sq(saturate(1.0f - r * r));
    float2 uv = p / viewport;
    float sceneZ = sceneDepth(uv);
    float pz = lerp(input.info.z, input.info.w, t);
    float gap = sceneZ - pz;
    float soft = tail.y;
    // (a picture's middle on a surface is all there, not half: a splat of blood on a body or the ground was thin)
    float seen = soft > 0.01f ? saturate((image ? 1.0f : 0.5f) + gap / soft) : step(-1.0f, gap);
    float4 c = lerp(input.colA, input.colB, t);
    float alpha = saturate(c.a * shade * seen);
    float3 rgb = lerp(c.rgb, float3(1.0f, 1.0f, 1.0f), white) * own;
    // added (a glow can be brighter than 1), or laid over what is there
    if (tail.z < 0.5f)
        return float4(rgb * c.a * shade * seen, 0.0f);
    return float4(rgb * alpha, alpha);
}
)";

        struct ParticleConstants
        {
            float camPos[3]; float tanX;
            float forward[3]; float tanY;
            float left[3]; float zNear;
            float up[3]; float depthMode;
            float viewport[2]; float time; float history;
            std::uint32_t counts[4];
            float timing[4];
            float launch[4];
            float sizing[4];
            float force[4];
            float windTw[4];
            float look[4];
            float streak[4];
            float bounce[4];
            float tail[4];
            float color0[4];
            float color1[4];
            float imageP[4];
            float pathPos[PARTICLE_PATH_SAMPLES][4];
            float pathAim[PARTICLE_PATH_SAMPLES][4];
            float birthA[PARTICLE_PATH_SAMPLES][4];  // life, how far it may differ, speed, how far it may differ
            float birthB[PARTICLE_PATH_SAMPLES][4];  // size, how far it may differ, the share put out, half the spread (radians)
            float birthC[PARTICLE_PATH_SAMPLES][4];  // the place's radius
        };
        static_assert(sizeof(ParticleConstants) % 16 == 0);

        // (the most pieces of one emitter's drawn: its oldest particles go past that)
        constexpr std::uint64_t MAX_PARTICLE_PIECES = 150000;

        // The texture of an emitter's drawing (its cells as the sprite's see-through-ness, white), kept until it changes
        ID3D11ShaderResourceView* GetDrawnSprite(std::uint32_t emitter, const std::vector<std::uint8_t>& cells)
        {
            constexpr std::size_t CELLS =
                static_cast<std::size_t>(Types::PARTICLE_DRAWING_SIZE) * Types::PARTICLE_DRAWING_SIZE;
            if (cells.size() != CELLS)
                return nullptr;
            std::uint64_t hash = 1469598103934665603ull;
            for (const auto cell : cells)
                hash = (hash ^ cell) * 1099511628211ull;
            auto& sprite = drawnSprites[emitter];
            if (sprite.view && sprite.hash == hash)
                return sprite.view;
            SafeRelease(sprite.view);
            if (drawnSprites.size() > 64)
            {
                for (auto it = drawnSprites.begin(); it != drawnSprites.end();)
                {
                    if (it->first != emitter)
                    {
                        SafeRelease(it->second.view);
                        it = drawnSprites.erase(it);
                    }
                    else
                        ++it;
                }
            }
            std::vector<std::uint32_t> texels(CELLS);
            for (std::size_t i = 0; i < CELLS; ++i)
                texels[i] = 0x00FFFFFFu | (static_cast<std::uint32_t>(cells[i]) << 24);
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = Types::PARTICLE_DRAWING_SIZE;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA data{texels.data(), Types::PARTICLE_DRAWING_SIZE * 4u, 0};
            ID3D11Texture2D* texture = nullptr;
            if (SUCCEEDED(device->CreateTexture2D(&desc, &data, &texture)))
            {
                device->CreateShaderResourceView(texture, nullptr, &sprite.view);
                texture->Release();
            }
            sprite.hash = hash;
            return sprite.view;
        }

        bool MakeParticles()
        {
            if (std::exchange(particlesTried, true))
                return particlePixelShader != nullptr;
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* pixelCode = nullptr;
            const auto size = sizeof(PARTICLE_SHADER) - 1;
            bool made = CompileScreenShader(PARTICLE_SHADER, size, "particles", "vs", "vs_4_0", vertexCode) &&
                        CompileScreenShader(PARTICLE_SHADER, size, "particles", "ps", "ps_4_0", pixelCode);
            made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(),
                                                                vertexCode->GetBufferSize(), nullptr,
                                                                &particleVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(pixelCode->GetBufferPointer(),
                                                               pixelCode->GetBufferSize(), nullptr,
                                                               &particlePixelShader));
            SafeRelease(vertexCode);
            SafeRelease(pixelCode);
            made = made && MakeConstantBuffer(sizeof(ParticleConstants), particleConstants);
            // (the shader's colour is already as much as it is to be: added, or over what is there, premultiplied)
            for (const bool layer : {false, true})
            for (const bool over : {false, true})
            {
                D3D11_BLEND_DESC blendDesc{};
                blendDesc.RenderTarget[0].BlendEnable = TRUE;
                blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
                blendDesc.RenderTarget[0].DestBlend = over ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_ONE;
                blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
                // (the layer for the effects alone keeps the alpha too: laid over as the colour is, and what is added
                // has none)
                blendDesc.RenderTarget[0].SrcBlendAlpha = layer ? D3D11_BLEND_ONE : D3D11_BLEND_ZERO;
                blendDesc.RenderTarget[0].DestBlendAlpha = layer && over ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_ONE;
                blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
                blendDesc.RenderTarget[0].RenderTargetWriteMask =
                    layer ? D3D11_COLOR_WRITE_ENABLE_ALL
                          : (D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE);
                made = made && SUCCEEDED(device->CreateBlendState(&blendDesc, layer ? (over ? &particleLayerOver : &particleLayerAdd)
                                                                                   : (over ? &particleBlendOver : &particleBlendAdd)));
            }
            if (!made)
            {
                LOG_ERROR("Couldn't make what particles are drawn with; they aren't drawn");
                ReleaseParticles();
                particlesTried = true;
                return false;
            }
            LOG_DEBUG("D3D11: the particles' shader is made");
            return true;
        }

        void DrawParticles(IDXGISwapChain* swapChain)
        {
            std::vector<ParticleSystem> drawn;
            {
                std::lock_guard lock(particlesMutex);
                // (the game stopped handing them over: out of a film)
                if (particleList.empty() || GetTickCount64() - particlesAt > 1000)
                    return;
                drawn = particleList;
            }
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            // (in the stream of the effects alone, and a Green screen's or Matte's that keeps them, they are drawn into
            // a layer of their own, the frame left as it is)
            const bool layer = effectsLayerActive;
            // (not in a stream that is a picture of its own: the depth, the players on green, the lines)
            if (!layer && (Components::Rendering::GetRenderingFlags() != Types::RenderingFlags_DrawEverything ||
                           Components::Rendering::IsWireframe()))
                return;
            if (!layer)
            {
                auto& capture = Components::CaptureManager::Get();
                if (capture.IsCapturing() && capture.MultiPassEnabled() &&
                    capture.GetCurrentPass().type != Components::PassType::Default)
                    return;
                if (!capture.IsCapturing())
                {
                    const auto menu =
                        UI::UIManager::Get().GetUIComponent<UI::CaptureMenu>(UI::Component::Component::CaptureMenu);
                    const auto& settings = capture.GetCaptureSettings();
                    if (const auto index = menu ? menu->GetDisplayPassIndex() : std::nullopt;
                        index && *index >= 0 && static_cast<std::size_t>(*index) < settings.passes.size() &&
                        settings.passes[*index].type != Components::PassType::Default)
                        return;
                }
            }
            // the view the frame was drawn from, as the image planes have it
            const auto view = Mod::GetGameInterface()->GetDrawnView();
            if (!view)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeParticles())
                return;
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            D3D11_TEXTURE2D_DESC backDesc{};
            backBuffer->GetDesc(&backDesc);
            backBuffer->Release();
            const float width = static_cast<float>(backDesc.Width);
            const float height = static_cast<float>(backDesc.Height);
            if (width < 1.0f || height < 1.0f)
                return;

            const auto forward = glm::normalize(view->forward);
            const auto upward = glm::normalize(view->up);
            const auto leftward = -glm::normalize(glm::cross(forward, upward));
            const float tanX = std::tan(glm::radians(std::clamp(view->fov, 1.0f, 179.0f)) * 0.5f);
            const float tanY = view->tanHalfFovY > 0.0f ? view->tanHalfFovY : tanX * height / width;
            const auto [depthWhere, zNear] = Components::LensFlare::GetDepthBuffer();
            ID3D11ShaderResourceView* depthView =
                (depthMode == 1 || depthMode == 2) ? UsableDepth(depthWhere, "depth buffer") : nullptr;

            // the farthest first, for those laid over the picture
            std::ranges::sort(drawn, [&](const ParticleSystem& a, const ParticleSystem& b) {
                return glm::distance2(a.path.back(), view->position) > glm::distance2(b.path.back(), view->position);
            });

            ContextState state;
            state.Save();
            ID3D11Buffer* vertexConstants = nullptr;
            context->VSGetConstantBuffers(0, 1, &vertexConstants);
            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            ID3D11RenderTargetView* particleTarget = layer ? effectsTarget : backBufferView;
            context->OMSetRenderTargets(1, &particleTarget, nullptr);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(particleVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(particlePixelShader, nullptr, 0);
            context->VSSetConstantBuffers(0, 1, &particleConstants);
            context->PSSetConstantBuffers(0, 1, &particleConstants);
            ID3D11SamplerState* samplers[2] = {pointSampler, blurSampler};
            context->PSSetSamplers(0, 2, samplers);
            const float blendFactor[4]{};

            for (const auto& system : drawn)
            {
                const auto& e = system.emitter;
                if (system.time < 0.0 || system.maxRate <= 0.0f || system.brightness <= 0.0f)
                    continue;
                // (a picture or a drawing as the sprite: its texture; one that can't be had draws nothing)
                ID3D11ShaderResourceView* sprite = nullptr;
                float shape = 1.0f;
                if (e.sprite == Types::ParticleSprite::Image)
                {
                    if (e.image.empty())
                        continue;
                    const auto& picture = GetPlaneImage(e.image);
                    if (!picture.view)
                        continue;
                    sprite = picture.view;
                    shape = picture.shape;
                }
                else if (e.sprite == Types::ParticleSprite::Drawing)
                {
                    sprite = GetDrawnSprite(system.id, e.drawing);
                    if (!sprite)
                        continue;
                }
                const int segments = std::clamp(e.trailSegments, 0, Types::MAX_PARTICLE_TRAIL_SEGMENTS);
                const std::uint64_t pieces = static_cast<std::uint64_t>(segments) + 1;
                // the numbers of the particles that are in the air: the last put out and the first still alive
                const double maxLife = system.maxLife;
                const double last = std::floor(std::min(system.time, system.emitSeconds) * system.maxRate);
                double first = std::max(0.0, std::ceil((system.time - maxLife) * system.maxRate));
                if (last < first)
                    continue;
                if (static_cast<std::uint64_t>(last - first + 1.0) * pieces > MAX_PARTICLE_PIECES)
                    first = std::max(0.0, last - static_cast<double>(MAX_PARTICLE_PIECES / pieces) + 1.0);
                const auto count = static_cast<std::uint64_t>(last - first + 1.0);

                ParticleConstants c{};
                for (int i = 0; i < 3; ++i)
                {
                    c.camPos[i] = view->position[i];
                    c.forward[i] = forward[i];
                    c.left[i] = leftward[i];
                    c.up[i] = upward[i];
                }
                c.tanX = tanX;
                c.tanY = tanY;
                c.zNear = std::max(zNear, 0.001f);
                c.depthMode = depthMode == 2 ? 2.0f : 1.0f;
                c.viewport[0] = width;
                c.viewport[1] = height;
                c.time = static_cast<float>(system.time);
                c.history = std::max(system.history, 0.0001f);
                c.counts[0] = static_cast<std::uint32_t>(first);
                c.counts[1] = static_cast<std::uint32_t>(pieces);
                c.counts[2] = e.seed;
                c.counts[3] = static_cast<std::uint32_t>(
                    e.sprite == Types::ParticleSprite::Drawing ? Types::ParticleSprite::Image : e.sprite);
                c.timing[0] = system.maxRate;
                c.timing[1] = static_cast<float>(system.emitSeconds);
                c.timing[2] = e.lifetime;
                c.timing[3] = e.lifetimeVariation;
                c.launch[0] = e.speed;
                c.launch[1] = e.speedVariation;
                // (below 0 for every way: the spread of each is its birth's)
                c.launch[2] = e.allDirections ? -1.0f : 1.0f;
                c.launch[3] = static_cast<float>(e.shape);
                c.sizing[0] = e.size;
                c.sizing[1] = e.sizeVariation;
                c.sizing[2] = e.sizeEnd;
                c.sizing[3] = system.radius;
                c.force[0] = e.gravity;
                c.force[1] = e.drag;
                c.force[2] = e.turbulence;
                c.force[3] = std::max(e.turbulenceScale, 1.0f);
                c.windTw[0] = e.wind.x;
                c.windTw[1] = e.wind.y;
                c.windTw[2] = e.wind.z;
                c.windTw[3] = e.twinkle;
                c.look[0] = e.opacity;
                c.look[1] = e.fadeIn;
                c.look[2] = e.fadeOut;
                c.look[3] = system.brightness;
                c.streak[0] = e.stretch;
                c.streak[1] = e.trailLength;
                c.streak[2] = e.trailFade;
                c.streak[3] = e.trailWidth;
                c.bounce[0] = e.bounciness;
                c.bounce[1] = e.friction;
                c.bounce[2] = system.floorZ.value_or(0.0f);
                c.bounce[3] = e.bounce && system.floorZ ? 1.0f : 0.0f;
                c.tail[0] = static_cast<float>(std::max(segments, 1));
                c.tail[1] = e.softness;
                c.tail[2] = e.blend == Types::ParticleBlend::Normal ? 1.0f : 0.0f;
                for (int i = 0; i < 3; ++i)
                {
                    c.color0[i] = std::clamp(system.color[i], 0.0f, 1.0f);
                    c.color1[i] = std::clamp(e.endColor[i], 0.0f, 1.0f);
                }
                c.imageP[0] = std::clamp(shape, 0.05f, 20.0f);
                c.imageP[1] = e.spin;
                c.imageP[2] = e.sprite == Types::ParticleSprite::Image && e.imageBlackIsClear ? 1.0f : 0.0f;
                c.imageP[3] = e.sprite == Types::ParticleSprite::Image && e.imageColors ? 1.0f : 0.0f;
                for (int i = 0; i < PARTICLE_PATH_SAMPLES; ++i)
                {
                    for (int k = 0; k < 3; ++k)
                    {
                        c.pathPos[i][k] = system.path[i][k];
                        c.pathAim[i][k] = system.aim[i][k];
                    }
                    const auto& birth = system.birth[i];
                    c.birthA[i][0] = birth.life;
                    c.birthA[i][1] = birth.lifeVariation;
                    c.birthA[i][2] = birth.speed;
                    c.birthA[i][3] = birth.speedVariation;
                    c.birthB[i][0] = birth.size;
                    c.birthB[i][1] = birth.sizeVariation;
                    c.birthB[i][2] = std::clamp(birth.rate, 0.0f, 1.0f);
                    c.birthB[i][3] = glm::radians(std::clamp(birth.spread, 0.0f, 360.0f) * 0.5f);
                    c.birthC[i][0] = birth.radius;
                }
                if (!WriteConstants(particleConstants, c))
                    continue;
                ID3D11ShaderResourceView* views[2] = {depthView, sprite};
                context->PSSetShaderResources(0, 2, views);
                const bool over = e.blend == Types::ParticleBlend::Normal;
                context->OMSetBlendState(layer ? (over ? particleLayerOver : particleLayerAdd)
                                               : (over ? particleBlendOver : particleBlendAdd),
                                         blendFactor, 0xFFFFFFFF);
                context->Draw(static_cast<UINT>(count * pieces * 6), 0);
            }
            ID3D11ShaderResourceView* none[2] = {};
            context->PSSetShaderResources(0, 2, none);
            context->VSSetConstantBuffers(0, 1, &vertexConstants);
            SafeRelease(vertexConstants);
            state.Restore();
        }

        bool MakeOcclusion()
        {
            if (std::exchange(occlusionTried, true))
                return occlusionApplyShader != nullptr;
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* occlusionCode = nullptr;
            ID3DBlob* applyCode = nullptr;
            const auto size = sizeof(OCCLUSION_SHADER) - 1;
            bool made = CompileScreenShader(OCCLUSION_SHADER, size, "ambient occlusion", "vs", "vs_4_0", vertexCode) &&
                        CompileScreenShader(OCCLUSION_SHADER, size, "ambient occlusion", "occlusion", "ps_4_0",
                                            occlusionCode) &&
                        CompileScreenShader(OCCLUSION_SHADER, size, "ambient occlusion", "apply", "ps_4_0", applyCode);
            made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(),
                                                                vertexCode->GetBufferSize(), nullptr,
                                                                &occlusionVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(occlusionCode->GetBufferPointer(),
                                                               occlusionCode->GetBufferSize(), nullptr,
                                                               &occlusionPixelShader));
            made = made && SUCCEEDED(device->CreatePixelShader(applyCode->GetBufferPointer(),
                                                               applyCode->GetBufferSize(), nullptr,
                                                               &occlusionApplyShader));
            SafeRelease(vertexCode);
            SafeRelease(occlusionCode);
            SafeRelease(applyCode);
            made = made && MakeConstantBuffer(sizeof(OcclusionConstants), occlusionConstants);
            if (!made)
            {
                LOG_ERROR("Couldn't make the ambient occlusion; it isn't drawn");
                ReleaseOcclusion();
                occlusionTried = true;
                return false;
            }
            LOG_DEBUG("D3D11: the ambient occlusion's shaders are made");
            return true;
        }

        // the map the first pass draws, made again when the frame's size changes
        bool MakeOcclusionMap(UINT width, UINT height)
        {
            if (occlusionMap && occlusionWidth == width && occlusionHeight == height)
                return true;
            SafeRelease(occlusionView);
            SafeRelease(occlusionTarget);
            SafeRelease(occlusionMap);
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &occlusionMap)) ||
                FAILED(device->CreateRenderTargetView(occlusionMap, nullptr, &occlusionTarget)) ||
                FAILED(device->CreateShaderResourceView(occlusionMap, nullptr, &occlusionView)))
            {
                LOG_ERROR("Couldn't make the ambient occlusion's {}x{} map", width, height);
                SafeRelease(occlusionView);
                SafeRelease(occlusionTarget);
                SafeRelease(occlusionMap);
                return false;
            }
            occlusionWidth = width;
            occlusionHeight = height;
            return true;
        }

        void DrawOcclusion(IDXGISwapChain* swapChain)
        {
            const auto strength = occlusionStrength.load();
            if (strength <= 0.0f || Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto view = Components::Tracking::GetView();
            const auto [depthWhere, zNear] = Components::LensFlare::GetDepthBuffer();
            ID3D11ShaderResourceView* depthView = UsableDepth(depthWhere, "depth buffer");
            if (!view || !depthView)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeOcclusion())
                return;
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied || !MakeOcclusionMap(blurFrameDesc.Width, std::max(blurFrameDesc.Height, 1u)))
                return;
            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(std::max(blurFrameDesc.Height, 1u));

            OcclusionConstants constants{};
            for (int i = 0; i < 3; ++i)
            {
                constants.forward[i] = view->axis[0][i];
                constants.left[i] = view->axis[1][i];
                constants.up[i] = view->axis[2][i];
            }
            constants.tanX = view->tanHalfFovX;
            constants.tanY = view->tanHalfFovY;
            constants.strength = strength;
            constants.pixel[0] = 1.0f / width;
            constants.pixel[1] = 1.0f / height;
            constants.radius = std::max(occlusionRadius.load(), 1.0f);
            constants.zNear = std::max(zNear, 0.001f);
            constants.depthMode = depthMode == 2 ? 2.0f : 1.0f;
            if (!WriteConstants(occlusionConstants, constants))
                return;

            ContextState state;
            state.Save();
            // the map: the space round each pixel that is free
            BeginScreenTriangle(occlusionTarget, width, height, occlusionVertexShader, occlusionPixelShader);
            context->PSSetConstantBuffers(0, 1, &occlusionConstants);
            ID3D11ShaderResourceView* views[3] = {blurFrameView, depthView, nullptr};
            context->PSSetShaderResources(0, 3, views);
            context->Draw(3, 0);
            // the frame darkened by it
            BeginScreenTriangle(backBufferView, width, height, occlusionVertexShader, occlusionApplyShader);
            context->PSSetConstantBuffers(0, 1, &occlusionConstants);
            views[2] = occlusionView;
            context->PSSetShaderResources(0, 3, views);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[3] = {};
            context->PSSetShaderResources(0, 3, none);
            state.Restore();
        }

        bool MakeVolumetrics()
        {
            if (std::exchange(volumetricsTried, true))
                return volumetricsPixelShader != nullptr;
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* pixelCode = nullptr;
            ID3DBlob* brightCode = nullptr;
            ID3DBlob* downCode = nullptr;
            ID3DBlob* upCode = nullptr;
            ID3DBlob* skyCode = nullptr;
            ID3DBlob* stateCode = nullptr;
            ID3DBlob* ambientCode = nullptr;
            const auto size = sizeof(VOLUMETRIC_SHADER) - 1;
            bool made = CompileScreenShader(VOLUMETRIC_SHADER, size, "volumetric light", "vs", "vs_4_0", vertexCode) &&
                        CompileScreenShader(VOLUMETRIC_SHADER, size, "volumetric light", "volumetric", "ps_4_0",
                                            pixelCode) &&
                        CompileScreenShader(VOLUMETRIC_SHADER, size, "volumetric light", "brightPass", "ps_4_0",
                                            brightCode) &&
                        CompileScreenShader(VOLUMETRIC_SHADER, size, "volumetric light", "downPass", "ps_4_0",
                                            downCode) &&
                        CompileScreenShader(VOLUMETRIC_SHADER, size, "volumetric light", "upPass", "ps_4_0", upCode) &&
                        CompileScreenShader(VOLUMETRIC_SHADER, size, "volumetric light", "skyPass", "ps_4_0", skyCode) &&
                        CompileScreenShader(VOLUMETRIC_SHADER, size, "volumetric light", "sunStatePass", "ps_4_0",
                                            stateCode) &&
                        CompileScreenShader(VOLUMETRIC_SHADER, size, "volumetric light", "ambientPass", "ps_4_0",
                                            ambientCode);
            made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(),
                                                                vertexCode->GetBufferSize(), nullptr,
                                                                &volumetricsVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(pixelCode->GetBufferPointer(),
                                                               pixelCode->GetBufferSize(), nullptr,
                                                               &volumetricsPixelShader));
            made = made && SUCCEEDED(device->CreatePixelShader(brightCode->GetBufferPointer(),
                                                               brightCode->GetBufferSize(), nullptr,
                                                               &volumetricsBrightShader));
            made = made && SUCCEEDED(device->CreatePixelShader(downCode->GetBufferPointer(),
                                                               downCode->GetBufferSize(), nullptr,
                                                               &volumetricsDownShader));
            made = made && SUCCEEDED(device->CreatePixelShader(upCode->GetBufferPointer(), upCode->GetBufferSize(),
                                                               nullptr, &volumetricsUpShader));
            made = made && SUCCEEDED(device->CreatePixelShader(skyCode->GetBufferPointer(), skyCode->GetBufferSize(),
                                                               nullptr, &volumetricsSkyShader));
            made = made && SUCCEEDED(device->CreatePixelShader(stateCode->GetBufferPointer(),
                                                               stateCode->GetBufferSize(), nullptr,
                                                               &volumetricsSunStateShader));
            made = made && SUCCEEDED(device->CreatePixelShader(ambientCode->GetBufferPointer(),
                                                               ambientCode->GetBufferSize(), nullptr,
                                                               &volumetricsAmbientShader));
            SafeRelease(ambientCode);
            SafeRelease(stateCode);
            SafeRelease(skyCode);
            SafeRelease(vertexCode);
            SafeRelease(pixelCode);
            SafeRelease(brightCode);
            SafeRelease(downCode);
            SafeRelease(upCode);
            made = made && MakeConstantBuffer(sizeof(VolumetricConstants), volumetricsConstants) &&
                   MakeConstantBuffer(16, glowPassConstants);
            if (!made)
            {
                LOG_ERROR("Couldn't make the volumetric light; it isn't drawn");
                ReleaseVolumetrics();
                volumetricsTried = true;
                return false;
            }
            LOG_DEBUG("D3D11: the volumetric light's shader is made");
            return true;
        }

        // a chain of pictures, each half the one before, to draw into and read; RGBA in half floats (the fourth channel
        // holds the depth the light came from)
        bool MakeGlowChain(GlowChain& chain, UINT width, UINT height)
        {
            UINT levels = 1;
            while (levels < GLOW_LEVELS && (width >> levels) >= 1 && (height >> levels) >= 1)
                ++levels;
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = levels;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &chain.texture)))
                return false;
            chain.levels = levels;
            for (UINT i = 0; i < levels; ++i)
            {
                chain.widths[i] = std::max(width >> i, 1u);
                chain.heights[i] = std::max(height >> i, 1u);
                D3D11_RENDER_TARGET_VIEW_DESC targetDesc{};
                targetDesc.Format = desc.Format;
                targetDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                targetDesc.Texture2D.MipSlice = i;
                D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
                viewDesc.Format = desc.Format;
                viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                viewDesc.Texture2D.MostDetailedMip = i;
                viewDesc.Texture2D.MipLevels = 1;
                if (FAILED(device->CreateRenderTargetView(chain.texture, &targetDesc, &chain.targets[i])) ||
                    FAILED(device->CreateShaderResourceView(chain.texture, &viewDesc, &chain.views[i])))
                    return false;
            }
            return true;
        }

        // the pictures the bright things are drawn into and blurred in, the first half the frame's size, made again
        // when that changes
        bool MakeGlowTexture(UINT width, UINT height)
        {
            if (glowDown.texture && glowUp.texture && glowWidth == width && glowHeight == height)
                return true;
            ReleaseGlowChain(glowDown);
            ReleaseGlowChain(glowUp);
            if (!MakeGlowChain(glowDown, width, height) || !MakeGlowChain(glowUp, width, height))
            {
                LOG_ERROR("Couldn't make the volumetric light's {}x{} glow pictures", width, height);
                ReleaseGlowChain(glowDown);
                ReleaseGlowChain(glowUp);
                return false;
            }
            glowWidth = width;
            glowHeight = height;
            return true;
        }

        // the two pictures the sun's direction is kept in (four floats each; nothing in them yet: no direction)
        bool MakeSunState()
        {
            if (sunStateTexture[0] && sunStateTexture[1])
                return true;
            for (int i = 0; i < 2; ++i)
            {
                SafeRelease(sunStateView[i]);
                SafeRelease(sunStateTarget[i]);
                SafeRelease(sunStateTexture[i]);
                D3D11_TEXTURE2D_DESC desc{};
                desc.Width = 2;  // (the sun's direction, and how bright the picture is)
                desc.Height = 1;
                desc.MipLevels = 1;
                desc.ArraySize = 1;
                desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                desc.SampleDesc.Count = 1;
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                const float zero[8]{};
                D3D11_SUBRESOURCE_DATA initial{zero, 32, 32};
                if (FAILED(device->CreateTexture2D(&desc, &initial, &sunStateTexture[i])) ||
                    FAILED(device->CreateRenderTargetView(sunStateTexture[i], nullptr, &sunStateTarget[i])) ||
                    FAILED(device->CreateShaderResourceView(sunStateTexture[i], nullptr, &sunStateView[i])))
                {
                    for (int j = 0; j < 2; ++j)
                    {
                        SafeRelease(sunStateView[j]);
                        SafeRelease(sunStateTarget[j]);
                        SafeRelease(sunStateTexture[j]);
                    }
                    return false;
                }
            }
            sunStateCurrent = 0;
            return true;
        }

        void DrawVolumetrics(IDXGISwapChain* swapChain)
        {
            const auto sunStrength = volumetricsStrength.load();
            const auto lightsStrength = volumetricsLights.load();
            const auto glowStrength = volumetricsGlow.load();
            const auto fogThickness = fogDensity.load();
            if ((sunStrength <= 0.0f && lightsStrength <= 0.0f && glowStrength <= 0.0f && fogThickness <= 0.0f) ||
                Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto view = Components::Tracking::GetView();
            const auto [depthWhere, zNear] = Components::LensFlare::GetDepthBuffer();
            ID3D11ShaderResourceView* depthView = UsableDepth(depthWhere, "depth buffer");
            if (!view || !depthView)
                return;

            // (the sun as the game has it, and where it is on the picture: off it, or behind the camera, it still
            // lights the air in front of the lens, fading as it turns away)
            const auto sun = Mod::GetGameInterface()->GetSun();
            auto toSun = MathUtils::AnglesToAxis(sun.direction)[0];
            if (toSun.z < 0.0f)
                toSun = -toSun;
            const float ahead = glm::dot(toSun, view->axis[0]);
            const float facing = sunStrength > 0.0f ? glm::smoothstep(-0.1f, 0.35f, ahead) : 0.0f;

            // the scene's lights, the nearest eight (a light's reach counted): where they are from the camera
            std::vector<VolumeLight> lights;
            if (lightsStrength > 0.0f)
            {
                {
                    std::lock_guard lock(volumeLightsMutex);
                    lights = volumeLights;
                }
                std::erase_if(lights, [&](const VolumeLight& light) {
                    return light.radius <= 0.0f || glm::length(light.position - view->position) > light.radius + 6000.0f;
                });
                std::ranges::sort(lights, [&](const VolumeLight& a, const VolumeLight& b) {
                    return glm::length(a.position - view->position) - a.radius <
                           glm::length(b.position - view->position) - b.radius;
                });
                if (lights.size() > 8)
                    lights.resize(8);
            }
            // (the sun as the game's sky has it may be in front where the editor's is behind: its own check is in the shader)
            if (sunStrength <= 0.0f && lights.empty() && glowStrength <= 0.0f && fogThickness <= 0.0f)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeVolumetrics())
                return;
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;
            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(std::max(blurFrameDesc.Height, 1u));

            auto color = glm::max(sun.color, glm::vec3(0.0f));
            const float brightest = std::max({color.x, color.y, color.z, 0.0001f});
            color = glm::mix(color / brightest, glm::vec3(1.0f), 0.3f);

            VolumetricConstants constants{};
            for (int i = 0; i < 3; ++i)
            {
                constants.forward[i] = view->axis[0][i];
                constants.left[i] = view->axis[1][i];
                constants.up[i] = view->axis[2][i];
                constants.toSun[i] = toSun[i];
                constants.sunColor[i] = color[i];
            }
            constants.tanX = view->tanHalfFovX;
            constants.tanY = view->tanHalfFovY;
            constants.sunStrength = sunStrength;
            constants.reach = std::clamp(volumetricsReach.load(), 0.05f, 2.0f);
            constants.haze = std::max(volumetricsHaze.load(), 0.0f);
            const float along = std::max(ahead, 0.05f);
            constants.sunUV[0] = 0.5f - 0.5f * glm::dot(toSun, view->axis[1]) / (along * view->tanHalfFovX);
            constants.sunUV[1] = 0.5f - 0.5f * glm::dot(toSun, view->axis[2]) / (along * view->tanHalfFovY);
            constants.zNear = std::max(zNear, 0.001f);
            constants.depthMode = depthMode == 2 ? 2.0f : 1.0f;
            constants.pixel[0] = 1.0f / width;
            constants.pixel[1] = 1.0f / height;
            constants.facing = facing;
            constants.lightCount = static_cast<float>(lights.size());
            constants.lightsStrength = lightsStrength;
            // (the glow needs its picture: without it, the rest still draws)
            const bool glowReady = glowStrength > 0.0f &&
                                   MakeGlowTexture(std::max(blurFrameDesc.Width / 2, 1u),
                                                   std::max(blurFrameDesc.Height / 2, 1u));
            constants.glowStrength = glowReady ? glowStrength : 0.0f;
            constants.hazeAmount = std::min(sunStrength, 1.0f);  // (the sun's air: other lights have theirs)
            // the fog: thickest at the height the camera was when it was turned on (a little below it, and moved by
            // the level), thinning over its height above that
            if (fogThickness > 0.0f)
            {
                if (!fogBaseZ)
                    fogBaseZ = view->position.z - 80.0f;
            }
            else
                fogBaseZ.reset();
            constants.fogDensity = fogThickness;
            constants.fogParams[0] = 1.0f / std::clamp(fogHeight.load(), 20.0f, 20000.0f);
            constants.fogParams[1] = fogBaseZ.value_or(0.0f) + fogLevel.load();
            constants.fogParams[2] = view->position.z;
            for (int i = 0; i < 3; ++i)
                constants.camPos[i] = view->position[i];
            for (size_t i = 0; i < lights.size(); ++i)
            {
                const auto& light = lights[i];
                const auto from = light.position - view->position;
                constants.lightA[i][0] = from.x;
                constants.lightA[i][1] = from.y;
                constants.lightA[i][2] = from.z;
                constants.lightA[i][3] = light.radius;
                // (the colour as the picture has it, the strength that comes of how bright the light is)
                const auto hue = glm::pow(glm::clamp(light.color, glm::vec3(0.0f), glm::vec3(1.0f)),
                                          glm::vec3(1.0f / 2.2f));
                constants.lightB[i][0] = hue.x;
                constants.lightB[i][1] = hue.y;
                constants.lightB[i][2] = hue.z;
                constants.lightB[i][3] = std::sqrt(std::clamp(light.intensity, 0.0f, 9.0f));
                const bool spot = light.cone > 0.0f && glm::length(light.direction) > 0.001f;
                const auto aim = spot ? glm::normalize(light.direction) : glm::vec3(0.0f, 0.0f, 1.0f);
                const float half = glm::radians(std::clamp(light.cone, 2.0f, 170.0f) * 0.5f);
                constants.lightC[i][0] = aim.x;
                constants.lightC[i][1] = aim.y;
                constants.lightC[i][2] = aim.z;
                constants.lightC[i][3] = spot ? std::cos(half) : 2.0f;
                constants.lightD[i][0] = spot ? std::cos(half * (1.0f - std::clamp(light.softness, 0.0f, 0.99f))) : 1.0f;
            }
            if (!WriteConstants(volumetricsConstants, constants))
                return;

            ContextState state;
            state.Save();
            ID3D11ShaderResourceView* views[5] = {blurFrameView, depthView, nullptr, nullptr, nullptr};
            // the sky, to find the sun the game draws in it: its bright part at 128 square, averaged down to a pixel
            if ((sunStrength > 0.0f || fogThickness > 0.0f) && (skyChain.texture || MakeGlowChain(skyChain, 128, 128)) &&
                skyChain.levels == GLOW_LEVELS)
            {
                BeginScreenTriangle(skyChain.targets[0], static_cast<float>(skyChain.widths[0]),
                                    static_cast<float>(skyChain.heights[0]), volumetricsVertexShader,
                                    volumetricsSkyShader);
                context->PSSetConstantBuffers(0, 1, &volumetricsConstants);
                context->PSSetShaderResources(0, 2, views);
                context->Draw(3, 0);
                ID3D11ShaderResourceView* skyOff[2] = {};
                context->PSSetShaderResources(0, 2, skyOff);
                context->PSSetSamplers(1, 1, &blurSampler);
                context->PSSetConstantBuffers(1, 1, &glowPassConstants);
                for (UINT k = 1; k < skyChain.levels; ++k)
                {
                    struct
                    {
                        float texel[2];
                        float weight;
                        float useCoarse;
                    } pass{{1.0f / skyChain.widths[k - 1], 1.0f / skyChain.heights[k - 1]}, 0.0f, 0.0f};
                    WriteConstants(glowPassConstants, pass);
                    context->OMSetRenderTargets(1, &skyChain.targets[k], nullptr);
                    D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(skyChain.widths[k]),
                                            static_cast<float>(skyChain.heights[k]), 0.0f, 1.0f};
                    context->RSSetViewports(1, &viewport);
                    context->PSSetShader(volumetricsDownShader, nullptr, 0);
                    context->PSSetShaderResources(2, 1, &skyChain.views[k - 1]);
                    context->Draw(3, 0);
                    ID3D11ShaderResourceView* one[1] = {};
                    context->PSSetShaderResources(2, 1, one);
                }
                context->OMSetRenderTargets(0, nullptr, nullptr);
                // the sun's direction, from the sky's find and the last frame's
                if (MakeSunState())
                {
                    const int next = 1 - sunStateCurrent;
                    BeginScreenTriangle(sunStateTarget[next], 2.0f, 1.0f, volumetricsVertexShader,
                                        volumetricsSunStateShader);
                    context->PSSetConstantBuffers(0, 1, &volumetricsConstants);
                    ID3D11ShaderResourceView* inputs[2] = {sunStateView[sunStateCurrent],
                                                           skyChain.views[skyChain.levels - 1]};
                    context->PSSetShaderResources(2, 2, inputs);
                    context->Draw(3, 0);
                    ID3D11ShaderResourceView* gone[2] = {};
                    context->PSSetShaderResources(2, 2, gone);
                    context->OMSetRenderTargets(0, nullptr, nullptr);
                    sunStateCurrent = next;
                    views[3] = sunStateView[sunStateCurrent];
                }
            }
            // the picture at a small size and blurred, for the fog to be lit by what is round it
            if (fogThickness > 0.0f && (ambientChain.texture || MakeGlowChain(ambientChain, 128, 72)) &&
                ambientChain.levels >= 4)
            {
                BeginScreenTriangle(ambientChain.targets[0], static_cast<float>(ambientChain.widths[0]),
                                    static_cast<float>(ambientChain.heights[0]), volumetricsVertexShader,
                                    volumetricsAmbientShader);
                context->PSSetConstantBuffers(0, 1, &volumetricsConstants);
                context->PSSetShaderResources(0, 2, views);
                context->Draw(3, 0);
                ID3D11ShaderResourceView* ambientOff[2] = {};
                context->PSSetShaderResources(0, 2, ambientOff);
                context->PSSetSamplers(1, 1, &blurSampler);
                context->PSSetConstantBuffers(1, 1, &glowPassConstants);
                for (UINT k = 1; k <= 3; ++k)
                {
                    struct
                    {
                        float texel[2];
                        float weight;
                        float useCoarse;
                    } pass{{1.0f / ambientChain.widths[k - 1], 1.0f / ambientChain.heights[k - 1]}, 0.0f, 0.0f};
                    WriteConstants(glowPassConstants, pass);
                    context->OMSetRenderTargets(1, &ambientChain.targets[k], nullptr);
                    D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(ambientChain.widths[k]),
                                            static_cast<float>(ambientChain.heights[k]), 0.0f, 1.0f};
                    context->RSSetViewports(1, &viewport);
                    context->PSSetShader(volumetricsDownShader, nullptr, 0);
                    context->PSSetShaderResources(2, 1, &ambientChain.views[k - 1]);
                    context->Draw(3, 0);
                    ID3D11ShaderResourceView* one[1] = {};
                    context->PSSetShaderResources(2, 1, one);
                }
                context->OMSetRenderTargets(0, nullptr, nullptr);
                views[4] = ambientChain.views[3];
            }
            if (glowReady)
            {
                // the bright things at half size
                BeginScreenTriangle(glowDown.targets[0], static_cast<float>(glowWidth), static_cast<float>(glowHeight),
                                    volumetricsVertexShader, volumetricsBrightShader);
                context->PSSetConstantBuffers(0, 1, &volumetricsConstants);
                context->PSSetShaderResources(0, 2, views);
                context->Draw(3, 0);
                ID3D11ShaderResourceView* off[4] = {};
                context->PSSetShaderResources(0, 2, off);

                // the widths wanted (each of the glow's levels, the wider the stronger, the widest fading in as the
                // reach grows): the reach in half size pixels, as the level whose texels are that wide
                const float reachPixels = 0.25f * constants.reach * static_cast<float>(blurFrameDesc.Height);
                const float widest = std::log2(std::max(reachPixels * 0.5f, 1.0f));
                const UINT levels = std::clamp(static_cast<UINT>(std::ceil(widest + 1.0f)), 1u, glowDown.levels);
                context->PSSetSamplers(1, 1, &blurSampler);
                context->PSSetConstantBuffers(1, 1, &glowPassConstants);
                // down: each level from the one before
                for (UINT k = 1; k < levels; ++k)
                {
                    struct
                    {
                        float texel[2];
                        float weight;
                        float useCoarse;
                    } pass{{1.0f / glowDown.widths[k - 1], 1.0f / glowDown.heights[k - 1]}, 0.0f, 0.0f};
                    WriteConstants(glowPassConstants, pass);
                    context->OMSetRenderTargets(1, &glowDown.targets[k], nullptr);
                    D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(glowDown.widths[k]),
                                            static_cast<float>(glowDown.heights[k]), 0.0f, 1.0f};
                    context->RSSetViewports(1, &viewport);
                    context->PSSetShader(volumetricsDownShader, nullptr, 0);
                    context->PSSetShaderResources(2, 1, &glowDown.views[k - 1]);
                    context->Draw(3, 0);
                    context->PSSetShaderResources(2, 1, off);
                }
                // up: from the smallest, its own level's picture times its weight and the coarser level's sum
                for (UINT k = levels; k-- > 0;)
                {
                    const float level = std::clamp(widest + 1.0f - static_cast<float>(k), 0.0f, 1.0f);
                    struct
                    {
                        float texel[2];
                        float weight;
                        float useCoarse;
                    } pass{{k + 1 < levels ? 1.0f / glowUp.widths[k + 1] : 0.0f,
                            k + 1 < levels ? 1.0f / glowUp.heights[k + 1] : 0.0f},
                           level * std::exp2(0.7f * static_cast<float>(k)),
                           k + 1 < levels ? 1.0f : 0.0f};
                    WriteConstants(glowPassConstants, pass);
                    context->OMSetRenderTargets(1, &glowUp.targets[k], nullptr);
                    D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(glowUp.widths[k]),
                                            static_cast<float>(glowUp.heights[k]), 0.0f, 1.0f};
                    context->RSSetViewports(1, &viewport);
                    context->PSSetShader(volumetricsUpShader, nullptr, 0);
                    ID3D11ShaderResourceView* both[2] = {k + 1 < levels ? glowUp.views[k + 1] : nullptr,
                                                         glowDown.views[k]};
                    context->PSSetShaderResources(2, 2, both);
                    context->Draw(3, 0);
                    context->PSSetShaderResources(2, 2, off);
                }
                context->OMSetRenderTargets(0, nullptr, nullptr);
                views[2] = glowUp.views[0];
            }
            BeginScreenTriangle(backBufferView, width, height, volumetricsVertexShader, volumetricsPixelShader);
            context->PSSetSamplers(1, 1, &blurSampler);
            context->PSSetConstantBuffers(0, 1, &volumetricsConstants);
            context->PSSetShaderResources(0, 5, views);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[5] = {};
            context->PSSetShaderResources(0, 5, none);
            state.Restore();
        }

        // "Preparing" said for a compile that goes on a thread of its own, once in a while: the effect shows when it is done
        void SayShaderIsPreparing(const char* what)
        {
            static std::uint64_t lastSaid = 0;
            const auto now = GetTickCount64();
            if (lastSaid && now - lastSaid < 20000)
                return;
            lastSaid = now;
            UI::Toasts::Show(std::format("Preparing the {}: the first time it takes a few seconds to build, and the game "
                                         "carries on meanwhile",
                                         what));
        }

        // The weather's shader, compiled on a thread of its own: false until it is made (nothing is drawn till then)
        bool MakeWeather()
        {
            if (weatherPixelShader)
                return true;
            if (weatherTried)
                return false;
            ShowDeferredToasts();
            if (!weatherJob)
            {
                // (the shader as it is now; and if this machine's compiler won't take it, the plainer one before it, so the
                // weather is not lost: its constants are the start of the new one's)
                weatherJob =
                    StartShaderJob({WeatherShader::Source(), WeatherShader::LegacySource()}, "weather", "weather");
                LOG_INFO("The weather's shader is being compiled on a thread of its own; the weather shows when it is "
                         "ready");
                SayShaderIsPreparing("weather");
            }
            if (!weatherJob->finished.load(std::memory_order_acquire))
                return false;
            bool made = weatherJob->ok;
            made = made && SUCCEEDED(device->CreateVertexShader(weatherJob->vertexCode->GetBufferPointer(),
                                                                weatherJob->vertexCode->GetBufferSize(), nullptr,
                                                                &weatherVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(weatherJob->pixelCode->GetBufferPointer(),
                                                               weatherJob->pixelCode->GetBufferSize(), nullptr,
                                                               &weatherPixelShader));
            made = made && MakeConstantBuffer(sizeof(WeatherMath::Constants), weatherConstants);
            if (!made)
            {
                LOG_ERROR("Couldn't make the weather; it isn't drawn");
                SafeRelease(weatherVertexShader);
                SafeRelease(weatherPixelShader);
                SafeRelease(weatherConstants);
                weatherTried = true;
                return false;
            }
            LOG_DEBUG("D3D11: the weather's shader is made (compiled in {} ms{})", weatherJob->took,
                      weatherJob->plainer ? ", the plainer one" : "");
            return true;
        }

        void DrawWeather(IDXGISwapChain* swapChain)
        {
            Weather weather;
            {
                std::lock_guard lock(weatherMutex);
                weather = weatherSettings;
            }
            if (!WeatherMath::Active(weather) || Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto view = Components::Tracking::GetView();
            const auto [depthWhere, zNear] = Components::LensFlare::GetDepthBuffer();
            ID3D11ShaderResourceView* depthView = UsableDepth(depthWhere, "depth buffer");
            if (!view || !depthView)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeWeather())
                return;
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;
            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(std::max(blurFrameDesc.Height, 1u));

            std::vector<glm::vec3> people;
            bool viewmodel = false;
            {
                std::lock_guard lock(weatherPeopleMutex);
                // (the game stopped handing them over: out of a film)
                if (GetTickCount64() - weatherPeopleAt < 1000)
                {
                    people = weatherPeople;
                    viewmodel = weatherViewmodel;
                }
            }
            // (for the log: what the ground's effects are told, when it changes)
            static std::size_t peopleLogged = 9999;
            static bool viewmodelLogged = false;
            if (people.size() != peopleLogged || viewmodel != viewmodelLogged)
            {
                peopleLogged = people.size();
                viewmodelLogged = viewmodel;
                LOG_DEBUG("D3D11: the weather is told of {} {} in the scene, the {} nearest the camera are left without snow or "
                          "wetness (the view is {})",
                          people.size(), people.size() == 1 ? "person" : "people",
                          std::min(people.size(), WeatherMath::MAX_PEOPLE),
                          viewmodel ? "a first-person one: nothing within a metre or two is covered" : "not a first-person one");
            }
            WeatherMath::Camera camera;
            camera.position = view->position;
            camera.axis = view->axis;
            camera.tanHalfFovX = view->tanHalfFovX;
            camera.tanHalfFovY = view->tanHalfFovY;
            WeatherMath::Frame frame;
            frame.width = width;
            frame.height = height;
            frame.zNear = zNear;
            frame.depthMode = depthMode == 2 ? 2 : 1;
            frame.viewmodel = viewmodel;
            // the film's time, so the weather stands still when the film does and a capture has the same each time
            frame.seconds = static_cast<double>(Components::Playback::GetTimelineTick()) / 1000.0;
            const auto constants = WeatherMath::Build(weather, camera, frame, people);
            if (!WriteConstants(weatherConstants, constants))
                return;

            ContextState state;
            state.Save();
            BeginScreenTriangle(backBufferView, width, height, weatherVertexShader, weatherPixelShader);
            context->PSSetConstantBuffers(0, 1, &weatherConstants);
            ID3D11ShaderResourceView* views[2] = {blurFrameView, depthView};
            context->PSSetShaderResources(0, 2, views);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[2] = {};
            context->PSSetShaderResources(0, 2, none);
            state.Restore();
        }

        // The lens dirt: the dirt (made here, from a few layers of scattered soft specks and of noise, or the image's),
        // times the light on it (the blurred frame's bright parts, and the flare's light around where it is unless
        // something's in front of it), added to the frame
        constexpr char DIRT_SHADER[] = R"(
cbuffer Dirt : register(b0)
{
    float aspect; float amount; float threshold; float glowLod;
    float3 tint; float style;           // 0 dust, 1 smudges, 2 both, 3 water drops, 4 the image
    float density; float size; float seed; float hasImage;
    float2 light; float flareOn; float flareStrength;  // light: uv
    float3 flareColor; float flareSpread;
    float hide; float lightDepth; float zNear; float depthMode;
    float imageAspect; float softness; float hasGlow; float hasDepth;
    float blendMode; float imageRotation; float imageScale; float unused0;  // the image's: radians, times
};
Texture2D frame : register(t0);
Texture2D glow : register(t1);
Texture2D image : register(t2);
Texture2D<float> depthBuffer : register(t3);
SamplerState pointSampler : register(s0);
SamplerState linearSampler : register(s1);
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };

float hash(float2 p) { return frac(sin(dot(p, float2(127.1f, 311.7f))) * 43758.5453f); }
float2 hash2(float2 p) { return frac(sin(float2(dot(p, float2(127.1f, 311.7f)), dot(p, float2(269.5f, 183.3f)))) * 43758.5453f); }
float noise(float2 p)
{
    float2 i = floor(p), f = frac(p);
    float2 u = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(hash(i), hash(i + float2(1, 0)), u.x), lerp(hash(i + float2(0, 1)), hash(i + float2(1, 1)), u.x), u.y);
}
float fbm(float2 p)
{
    float sum = 0.0f, weight = 0.5f;
    [unroll] for (int i = 0; i < 4; ++i)
    {
        sum += noise(p) * weight;
        p = p * 2.03f + 17.0f;
        weight *= 0.5f;
    }
    return sum;
}
// soft round specks scattered on a grid of cells (one at most in each, some cells empty): their brightness, with a
// brighter rim (rim 0 to 1)
float specks(float2 p, float cells, float radius, float present, float rim, float layer)
{
    p *= cells;
    float2 cell = floor(p);
    float result = 0.0f;
    [unroll] for (int y = -1; y <= 1; ++y)
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            float2 c = cell + float2(x, y);
            float2 key = c + seed * 7.31f + layer * 31.7f;
            float2 center = c + hash2(key);
            float r = radius * lerp(0.35f, 1.0f, hash(key + 9.7f));
            float d = length(p - center) / r;
            float edge = lerp(0.04f, 0.5f, softness);
            float disc = 1.0f - smoothstep(1.0f - edge, 1.0f, d);
            float ring = disc * smoothstep(0.3f, 1.0f, d);
            float shown = hash(key + 3.1f) <= present ? 1.0f : 0.0f;
            result += shown * lerp(disc, ring * 1.6f, rim) * lerp(0.25f, 1.0f, hash(key + 5.3f));
        }
    return result;
}
float3 dirt(float2 uv)
{
    if (style > 3.5f)
    {
        if (hasImage < 0.5f)
            return 0.0f.xxx;
        // the image covering the picture (cropped, not stretched), turned and scaled about its centre; black beyond it
        float2 a = (uv - 0.5f) * float2(aspect, 1.0f);
        float c = cos(imageRotation), s = sin(imageRotation);
        a = float2(a.x * c - a.y * s, a.x * s + a.y * c) / max(imageScale, 0.05f);
        float2 cover = imageAspect > aspect ? float2(imageAspect, 1.0f) : float2(aspect, aspect / imageAspect);
        float2 at = a / cover + 0.5f;
        float inside = all(at >= 0.0f) && all(at <= 1.0f) ? 1.0f : 0.0f;
        return image.SampleLevel(linearSampler, at, softness * 3.0f).rgb * inside;
    }
    float2 p = (uv - 0.5f) * float2(aspect, 1.0f) + seed * 0.137f;
    float scale = 1.0f / max(size, 0.05f);
    float result = 0.0f;
    if (style < 0.5f || (style > 1.5f && style < 2.5f))
    {
        float present = lerp(0.08f, 0.6f, density);
        result += specks(p, 5.0f * scale, 0.45f, present * 0.6f, 0.25f, 0.0f) * 0.9f;
        result += specks(p, 11.0f * scale, 0.4f, present, 0.15f, 1.0f) * 0.6f;
        result += specks(p, 26.0f * scale, 0.35f, present, 0.0f, 2.0f) * 0.35f;
    }
    if (style > 0.5f && style < 2.5f)
    {
        // smudges: patches of noise, and streaks of it (as a wiped lens's), thinned by the density
        float patches = smoothstep(lerp(0.75f, 0.4f, density), 0.85f, fbm(p * 2.2f + 4.0f));
        float2 wipe = float2(p.x * 0.6f + p.y * 0.8f, p.y * 0.6f - p.x * 0.8f);
        float streaks = smoothstep(lerp(0.7f, 0.45f, density), 0.9f, fbm(wipe * float2(1.5f, 9.0f) + 11.0f));
        float detail = lerp(0.6f, 1.0f, noise(p * 40.0f));
        result += (patches * 0.8f + streaks * 0.5f) * detail * (style > 1.5f ? 0.7f : 1.0f);
    }
    if (style > 2.5f)
    {
        // drops: their rims brighter, the light bent round them
        float present = lerp(0.1f, 0.65f, density);
        result += specks(p, 4.0f * scale, 0.42f, present * 0.7f, 0.75f, 3.0f) * 0.9f;
        result += specks(p, 9.0f * scale, 0.38f, present, 0.6f, 4.0f) * 0.6f;
        result += specks(p, 20.0f * scale, 0.3f, present, 0.3f, 5.0f) * 0.3f;
    }
    return result.xxx;
}
float isSky(float z) { return (z >= 1.0f || z <= 0.0f) ? 1.0f : 0.0f; }
// how much of the flare's light is seen (a few taps of the depth buffer about it)
float flareSeen()
{
    if (hide < 0.5f || hasDepth < 0.5f)
        return 1.0f;
    float seen = 0.0f;
    [unroll] for (int i = 0; i < 5; ++i)
    {
        float2 offset = i == 0 ? 0.0f.xx : float2(cos(i * 1.5708f), sin(i * 1.5708f)) * 0.004f;
        float z = depthBuffer.SampleLevel(pointSampler, saturate(light + offset), 0);
        float distance = depthMode > 1.5f ? zNear / max(z, 0.000001f) : zNear / max(1.0f - z, 0.000001f);
        seen += lightDepth > 900000.0f ? isSky(z) : (isSky(z) > 0.5f || distance >= lightDepth * 0.9f ? 1.0f : 0.0f);
    }
    return seen / 5.0f;
}
float4 lensDirt(VS_OUTPUT input) : SV_Target
{
    float3 original = frame.SampleLevel(pointSampler, input.uv, 0).rgb;
    float3 lit = 0.0f.xxx;
    if (hasGlow > 0.5f)
    {
        // the bright parts, blurred twice as wide again, and the whole picture's a little
        float3 near = glow.SampleLevel(linearSampler, input.uv, glowLod).rgb;
        float3 wide = glow.SampleLevel(linearSampler, input.uv, glowLod + 1.5f).rgb;
        float3 all = glow.SampleLevel(linearSampler, float2(0.5f, 0.5f), 16.0f).rgb;
        float3 bright = near * 0.5f + wide * 0.4f + all * 0.25f;
        lit += max(bright - threshold, 0.0f) / max(1.0f - threshold, 0.05f);
    }
    if (flareOn > 0.5f)
    {
        float2 d = (input.uv - light) * float2(aspect, 1.0f);
        float falloff = exp(-dot(d, d) / max(flareSpread * flareSpread, 0.0001f));
        lit += flareColor * flareStrength * falloff * flareSeen();
    }
    float3 layer = max(dirt(input.uv) * lit * tint * amount, 0.0f);
    float3 o = saturate(original);
    float3 l = saturate(layer);
    float3 color;
    if (blendMode < 0.5f)
        color = original + layer;                                   // Add
    else if (blendMode < 1.5f)
        color = 1.0f - (1.0f - o) * (1.0f - l);                     // Screen
    else if (blendMode < 2.5f)
        color = max(original, layer);                               // Lighten
    else if (blendMode < 3.5f)
    {
        // Overlay: the dirt lightening the picture's contrast (none where it isn't lit)
        float3 b = 0.5f + 0.5f * l;
        color = o < 0.5f ? 2.0f * o * b : 1.0f - 2.0f * (1.0f - o) * (1.0f - b);
    }
    else if (blendMode < 4.5f)
    {
        // Soft Light (as Photoshop's), the same
        float3 b = 0.5f + 0.5f * l;
        color = b < 0.5f ? o - (1.0f - 2.0f * b) * o * (1.0f - o)
                         : o + (2.0f * b - 1.0f) * ((o < 0.25f ? ((16.0f * o - 12.0f) * o + 4.0f) * o : sqrt(o)) - o);
    }
    else if (blendMode < 5.5f)
        color = o / max(1.0f - l * 0.95f, 0.05f);                   // Color Dodge
    else
        color = original * (1.0f - l);                              // Multiply: the dirt dark where it's lit
    return float4(color, 1.0f);
}
)";

        struct DirtConstants
        {
            float aspect;
            float amount;
            float threshold;
            float glowLod;
            float tint[3];
            float style;
            float density;
            float size;
            float seed;
            float hasImage;
            float light[2];
            float flareOn;
            float flareStrength;
            float flareColor[3];
            float flareSpread;
            float hide;
            float lightDepth;
            float zNear;
            float depthMode;
            float imageAspect;
            float softness;
            float hasGlow;
            float hasDepth;
            float blendMode;
            float imageRotation;
            float imageScale;
            float unused0;
        };
        static_assert(sizeof(DirtConstants) % 16 == 0);

        bool MakeDirt()
        {
            if (std::exchange(dirtTried, true))
                return dirtPixelShader != nullptr;
            ID3DBlob* code = nullptr;
            ID3DBlob* errors = nullptr;
            bool made = SUCCEEDED(GuardedCompile(DIRT_SHADER, sizeof(DIRT_SHADER) - 1, "LensDirt", nullptr, nullptr,
                                                  "lensDirt", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors));
            if (!made)
                LOG_ERROR("Couldn't compile the lens dirt ({})",
                          errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
            SafeRelease(errors);
            made = made && SUCCEEDED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                               &dirtPixelShader));
            SafeRelease(code);
            D3D11_BUFFER_DESC constantsDesc{};
            constantsDesc.ByteWidth = sizeof(DirtConstants);
            constantsDesc.Usage = D3D11_USAGE_DYNAMIC;
            constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            constantsDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &dirtConstants));
            if (!made)
            {
                LOG_ERROR("Couldn't make the lens dirt; it isn't drawn");
                ReleaseDirt();
                dirtTried = true;
            }
            return made;
        }

        // The dirt's image read with D3DX11 (with its mips, for its softness), again when its path changes
        void LoadDirtImage(const std::string& path)
        {
            if (path == dirtImagePath)
                return;
            dirtImagePath = path;
            SafeRelease(dirtImageView);
            dirtImageWidth = dirtImageHeight = 0;
            Components::LensDirt::SetImageError(path, std::string());
            if (path.empty())
                return;
            // (a picture the game hasn't the memory for, or a file that isn't one, is said so in the editor and left
            // out: this once ended the game, with nothing in the log after it)
            std::string problem;
            // (a photograph of 24 megapixels is much more than a smudge on a lens needs: read at most 4096 across, less if
            // the game has no room for that)
            dirtImageView = ReadImageView(path, problem, DIRT_IMAGE_MAX_SIDE);
            if (!dirtImageView)
            {
                LOG_ERROR("Couldn't read the lens dirt's image {}: {}", path, problem);
                Components::LensDirt::SetImageError(path, problem);
                return;
            }
            ID3D11Resource* resource = nullptr;
            dirtImageView->GetResource(&resource);
            ID3D11Texture2D* texture = nullptr;
            if (resource)
                resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
            SafeRelease(resource);
            if (texture)
            {
                D3D11_TEXTURE2D_DESC desc{};
                texture->GetDesc(&desc);
                dirtImageWidth = desc.Width;
                dirtImageHeight = desc.Height;
                texture->Release();
            }
            LOG_INFO("Loaded the lens dirt's image {} ({}x{})", path, dirtImageWidth, dirtImageHeight);
        }

        // The frame (already copied for the blur) copied again into a texture with its mips made: the blurred picture
        // the dirt's light is read from
        bool CopyDirtGlow()
        {
            if (dirtGlowFailed)
                return false;
            if (!dirtGlow || dirtGlowDesc.Width != blurFrameDesc.Width || dirtGlowDesc.Height != blurFrameDesc.Height ||
                dirtGlowDesc.Format != blurFrameDesc.Format)
            {
                SafeRelease(dirtGlowView);
                SafeRelease(dirtGlow);
                UINT support = 0;
                if (FAILED(device->CheckFormatSupport(blurFrameDesc.Format, &support)) ||
                    !(support & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN))
                {
                    LOG_INFO("The frame's format ({}) can't have mips made: the lens dirt is lit by the flare alone",
                             static_cast<int>(blurFrameDesc.Format));
                    dirtGlowFailed = true;
                    return false;
                }
                D3D11_TEXTURE2D_DESC desc = blurFrameDesc;
                desc.MipLevels = 0;
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
                if (FAILED(device->CreateTexture2D(&desc, nullptr, &dirtGlow)) ||
                    FAILED(device->CreateShaderResourceView(dirtGlow, nullptr, &dirtGlowView)))
                {
                    LOG_ERROR("Couldn't make the lens dirt's blurred frame: it's lit by the flare alone");
                    SafeRelease(dirtGlowView);
                    SafeRelease(dirtGlow);
                    dirtGlowFailed = true;
                    return false;
                }
                dirtGlowDesc = blurFrameDesc;
            }
            context->CopySubresourceRegion(dirtGlow, 0, 0, 0, 0, blurFrame, 0, nullptr);
            context->GenerateMips(dirtGlowView);
            return true;
        }

        // The lens dirt drawn into the frame's back buffer, while it's on
        void DrawLensDirt(IDXGISwapChain* swapChain)
        {
            if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_LensFlare) ||
                Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto s = Components::LensDirt::GetSettings();
            if (!s.enabled || s.amount <= 0.0f)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeDirt())
                return;
            LoadDirtImage(s.style == Components::LensDirt::Style::Image ? s.imagePath : std::string());
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;
            const bool hasGlow = CopyDirtGlow();
            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(std::max(blurFrameDesc.Height, 1u));

            DirtConstants constants{};
            constants.aspect = width / height;
            constants.amount = std::max(s.amount, 0.0f);
            constants.threshold = std::clamp(s.threshold, 0.0f, 0.98f);
            // the light read from a mip some 6 (spread 1) to 48 (spread 0) texels high
            constants.glowLod = std::max(std::log2(height / (48.0f * std::pow(0.125f, std::clamp(s.spread, 0.0f, 1.0f)))), 0.0f);
            for (int i = 0; i < 3; ++i)
                constants.tint[i] = s.tint[i];
            constants.style = static_cast<float>(static_cast<int>(s.style));
            constants.density = std::clamp(s.density, 0.0f, 1.0f);
            constants.size = std::max(s.size, 0.05f);
            constants.seed = static_cast<float>(s.seed % 1000);
            constants.hasImage = dirtImageView ? 1.0f : 0.0f;
            constants.imageAspect =
                dirtImageHeight ? static_cast<float>(dirtImageWidth) / static_cast<float>(dirtImageHeight) : 1.0f;
            constants.softness = std::clamp(s.softness, 0.0f, 1.0f);
            constants.hasGlow = hasGlow ? 1.0f : 0.0f;
            constants.blendMode = static_cast<float>(static_cast<int>(s.blend));
            constants.imageRotation = s.imageRotation * 3.14159265f / 180.0f;
            constants.imageScale = std::max(s.imageScale, 0.05f);

            // the lens flare's light, while there's a flare
            ID3D11ShaderResourceView* depthView = nullptr;
            if (s.flareLight > 0.0f)
                if (const auto flare = Components::LensFlare::GetFrame(Components::Playback::GetTimelineTick());
                    flare && flare->light && flare->settings.source != Components::LensFlare::Source::Auto)
                {
                    // (Auto's lights are found on the picture: the bright parts light the dirt about them already)
                    constants.flareOn = 1.0f;
                    constants.light[0] = flare->light->x;
                    constants.light[1] = flare->light->y;
                    constants.flareStrength = s.flareLight * std::max(flare->settings.intensity, 0.0f);
                    for (int i = 0; i < 3; ++i)
                        constants.flareColor[i] = flare->settings.color[i];
                    constants.flareSpread = std::max(s.flareSpread, 0.02f);
                    constants.hide = flare->settings.hideBehind ? 1.0f : 0.0f;
                    constants.lightDepth = flare->lightDepth;
                    depthView = UsableDepth(flare->depth, "depth buffer");
                }
            constants.hasDepth = depthView ? 1.0f : 0.0f;
            constants.zNear = std::max(Components::LensFlare::GetDepthBuffer().second, 0.001f);
            // (reversed, as BO2's is, until the probe has found which: as the flare reads it)
            constants.depthMode = depthMode == 1 ? 1.0f : 2.0f;
            if (!hasGlow && constants.flareOn < 0.5f)
                return;

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(dirtConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(dirtConstants, 0);

            ContextState state;
            state.Save();
            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            const float factor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, factor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->OMSetRenderTargets(1, &backBufferView, nullptr);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(blurVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(dirtPixelShader, nullptr, 0);
            ID3D11SamplerState* samplers[2] = {pointSampler, blurSampler};
            context->PSSetSamplers(0, 2, samplers);
            context->PSSetConstantBuffers(0, 1, &dirtConstants);
            ID3D11ShaderResourceView* views[4] = {blurFrameView, hasGlow ? dirtGlowView : nullptr, dirtImageView,
                                                  depthView};
            context->PSSetShaderResources(0, 4, views);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[4] = {};
            context->PSSetShaderResources(0, 4, none);
            state.Restore();
        }

        // The rain on the lens (the Weather's lensRain): drops on the glass over the picture as the depth of field left it,
        // each a little lens that shows the picture upside down, the big ones running down. A pass of its own, drawn whether
        // the rest of the weather is on or not; the lens dirt and the lens's bend come after it, as the glass is in front
        // of the dirt's light
        // The lens rain's shader, compiled on a thread of its own as the weather's is: false until it is made
        bool MakeLensRain()
        {
            if (lensRainPixelShader)
                return true;
            if (lensRainTried)
                return false;
            ShowDeferredToasts();
            if (!lensRainJob)
            {
                lensRainJob = StartShaderJob({LensRainShader::Source()}, "rain on the lens", "lensRain");
                LOG_INFO("The rain on the lens's shader is being compiled on a thread of its own; the drops show when it "
                         "is ready");
                SayShaderIsPreparing("rain on the lens");
            }
            if (!lensRainJob->finished.load(std::memory_order_acquire))
                return false;
            bool made = lensRainJob->ok;
            made = made && SUCCEEDED(device->CreateVertexShader(lensRainJob->vertexCode->GetBufferPointer(),
                                                                lensRainJob->vertexCode->GetBufferSize(), nullptr,
                                                                &lensRainVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(lensRainJob->pixelCode->GetBufferPointer(),
                                                               lensRainJob->pixelCode->GetBufferSize(), nullptr,
                                                               &lensRainPixelShader));
            made = made && MakeConstantBuffer(sizeof(WeatherMath::LensRainConstants), lensRainConstants);
            if (!made)
            {
                LOG_ERROR("Couldn't make the rain on the lens; it isn't drawn");
                SafeRelease(lensRainVertexShader);
                SafeRelease(lensRainPixelShader);
                SafeRelease(lensRainConstants);
                lensRainTried = true;
                return false;
            }
            LOG_DEBUG("D3D11: the rain on the lens's shader is made (compiled in {} ms)", lensRainJob->took);
            return true;
        }

        void DrawLensRain(IDXGISwapChain* swapChain)
        {
            Weather weather;
            {
                std::lock_guard lock(weatherMutex);
                weather = weatherSettings;
            }
            if (!WeatherMath::LensRainActive(weather) ||
                Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeLensRain())
                return;
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;
            // (the frame again with its mips made, so what a drop shows can be blurred; without them the drops show it sharp)
            const bool hasMips = CopyDirtGlow();
            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(std::max(blurFrameDesc.Height, 1u));
            // the film's time, so the drops stand still when the film does and a capture has the same each time
            const double seconds = static_cast<double>(Components::Playback::GetTimelineTick()) / 1000.0;
            const auto constants = WeatherMath::BuildLensRain(weather, width, height, seconds, hasMips);
            if (!WriteConstants(lensRainConstants, constants))
                return;

            ContextState state;
            state.Save();
            BeginScreenTriangle(backBufferView, width, height, lensRainVertexShader, lensRainPixelShader);
            context->PSSetSamplers(0, 1, &blurSampler);
            context->PSSetConstantBuffers(0, 1, &lensRainConstants);
            ID3D11ShaderResourceView* views[2] = {blurFrameView, hasMips ? dirtGlowView : nullptr};
            context->PSSetShaderResources(0, 2, views);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[2] = {};
            context->PSSetShaderResources(0, 2, none);
            state.Restore();
        }

        // The lens: each pixel's place in the frame as the game drew it (rectilinear, at the view the lens set): a
        // rectilinear lens's bend (r (1 + k r^2), scaled so the picture stays filled), or a fisheye's (equisolid: the
        // angle off the middle from the distance, then where that angle is in the game's view); the picture read well
        // where the lens makes it bigger (a Catmull-Rom curve) and smaller (averaged); and the chromatic aberration,
        // the colours read a little apart toward the edges
        constexpr char LENS_SHADER[] = R"(
cbuffer Lens : register(b0)
{
    float aspect;      // height / width
    float projection;  // 0 rectilinear, 1 fisheye
    float bend;        // rectilinear: k
    float fit;         // rectilinear: what the bend is divided by, so the picture stays filled
    float halfView;    // fisheye: half its view across (or the circle's), radians
    float renderTan;   // fisheye: tan(half the view across) the game drew
    float circular;
    float chromatic;   // chromatic aberration, 0 to 1
    float2 pixel;      // 1 / the picture's width, 1 / its height
    float2 unused0;
};
Texture2D frame : register(t0);
SamplerState linearSampler : register(s0);
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };

// where a point of the picture (half widths from the middle, y the same units) reads the game's picture, how much of
// it is there (0 beyond), and how many pixels of the game's picture one pixel here covers, along the way out from the
// middle and round it (under 1 it is made bigger, over 1 smaller)
struct Source
{
    float2 uv;
    float shown;
    float along;
    float across;
};

Source source(float2 p)
{
    Source result;
    float r = length(p);
    float2 q;
    if (projection < 0.5f)
    {
        float k = 1.0f + bend * r * r;
        q = p * (k / fit);
        result.shown = 1.0f;
        result.along = abs((1.0f + 3.0f * bend * r * r) / fit);
        result.across = abs(k / fit);
    }
    else
    {
        float unit = circular > 0.5f ? aspect : 1.0f;
        float root = sin(halfView * 0.5f);
        float s = min(r / unit * root, 0.9999f);
        float lean = tan(min(2.0f * asin(s), 1.5533f));
        float2 direction = r > 0.0f ? p / r : float2(0.0f, 0.0f);
        q = direction * (lean / renderTan);
        // (a circular fisheye's picture ends at the circle, a little soft)
        result.shown = circular > 0.5f ? 1.0f - smoothstep(unit - 3.0f * pixel.x, unit, r) : 1.0f;
        result.along = (1.0f + lean * lean) * 2.0f * root / unit / sqrt(1.0f - s * s) / renderTan;
        result.across = r > 0.0001f ? length(q) / r : result.along;
    }
    result.uv = float2(0.5f + 0.5f * q.x, 0.5f + 0.5f * q.y / aspect);
    return result;
}

float3 tap(float2 uv)
{
    float4 c = frame.SampleLevel(linearSampler, uv, 0);
    return float3(c.r, c.g, c.b);
}

// the game's picture at a point, made bigger: a Catmull-Rom curve through the four by four texels about it, in nine
// reads between the texels (the hardware's blending gives each its weight)
float3 enlarged(float2 uv)
{
    float2 size = float2(1.0f / pixel.x, 1.0f / pixel.y);
    float2 at = uv * size;
    float2 first = floor(at - 0.5f) + 0.5f;
    float2 f = at - first;
    float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
    float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
    float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
    float2 w3 = f * f * (-0.5f + 0.5f * f);
    float2 w12 = w1 + w2;
    float2 lo = (first - 1.0f) * pixel;
    float2 hi = (first + 2.0f) * pixel;
    float2 mid = (first + w2 / w12) * pixel;
    float3 sum = tap(float2(lo.x, lo.y)) * (w0.x * w0.y);
    sum += tap(float2(mid.x, lo.y)) * (w12.x * w0.y);
    sum += tap(float2(hi.x, lo.y)) * (w3.x * w0.y);
    sum += tap(float2(lo.x, mid.y)) * (w0.x * w12.y);
    sum += tap(float2(mid.x, mid.y)) * (w12.x * w12.y);
    sum += tap(float2(hi.x, mid.y)) * (w3.x * w12.y);
    sum += tap(float2(lo.x, hi.y)) * (w0.x * w3.y);
    sum += tap(float2(mid.x, hi.y)) * (w12.x * w3.y);
    sum += tap(float2(hi.x, hi.y)) * (w3.x * w3.y);
    return sum;
}

// the game's picture at a point, made smaller: what one pixel here covers of it, averaged in reads a pixel of it
// apart along the way out from the middle (and round it, for the little that is of that)
float3 reduced(float2 uv, float2 outward, float along, float across)
{
    int n = (int)clamp(ceil(along - 0.2f), 1.0f, 12.0f);
    int m = (int)clamp(ceil(across - 0.2f), 1.0f, 3.0f);
    float2 sideways = float2(-outward.y, outward.x);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    [loop]
    for (int i = 0; i < n; ++i)
    {
        float a = ((i + 0.5f) / n - 0.5f) * max(along, 1.0f);
        [loop]
        for (int j = 0; j < m; ++j)
        {
            float b = ((j + 0.5f) / m - 0.5f) * max(across, 1.0f);
            sum += tap(uv + (outward * a + sideways * b) * pixel);
        }
    }
    return sum / (float)(n * m);
}

// the game's picture for a pixel here: made bigger where the lens does, smaller where it does, the one blended into
// the other about where it does neither
float3 resample(Source s, float2 outward)
{
    float bigger = saturate((1.2f - max(s.along, s.across)) / 0.4f);
    float3 color = float3(0.0f, 0.0f, 0.0f);
    [branch]
    if (bigger > 0.0f)
        color += enlarged(s.uv) * bigger;
    [branch]
    if (bigger < 1.0f)
        color += reduced(s.uv, outward, s.along, s.across) * (1.0f - bigger);
    return color;
}

// the colours of a point of the picture, each read where it lands: red a little farther out from the middle and blue
// a little nearer (more toward the edges), the colours between spread over the way, as a lens's chromatic aberration
// does
float3 colors(float2 p)
{
    float r = length(p);
    float2 outward = r > 0.0f ? p / r : float2(0.0f, 0.0f);
    float spread = chromatic * 0.012f;
    // (the pixels from where the red is read to where the blue is: none worth a read of their own near the middle)
    float apart = spread * r / pixel.x;
    if (apart < 0.25f)
    {
        Source s = source(p);
        return resample(s, outward) * s.shown;
    }
    int taps = (int)clamp(ceil(apart / 2.0f), 3.0f, 9.0f);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float3 weights = float3(0.0f, 0.0f, 0.0f);
    [loop]
    for (int k = 0; k < taps; ++k)
    {
        // (0 red to 1 blue; each colour's weight is its own peak, falling to none a half of the way off)
        float u = k / (taps - 1.0f);
        float3 w = float3(max(1.0f - 2.0f * u, 0.0f), max(1.0f - abs(2.0f * u - 1.0f), 0.0f), max(2.0f * u - 1.0f, 0.0f));
        Source s = source(p * (1.0f + spread * (1.0f - 2.0f * u)));
        sum += w * (resample(s, outward) * s.shown);
        weights += w;
    }
    return sum / weights;
}

float4 lensBend(VS_OUTPUT input) : SV_Target
{
    float2 p = (input.uv * 2.0f - 1.0f) * float2(1.0f, aspect);
    return float4(saturate(colors(p)), 1.0f);
}
)";

        struct LensConstants
        {
            float aspect;
            float projection;
            float bend;
            float fit;
            float halfView;
            float renderTan;
            float circular;
            float chromatic;
            float pixel[2];
            float unused0[2];
        };
        static_assert(sizeof(LensConstants) % 16 == 0);

        bool MakeLens()
        {
            if (std::exchange(lensTried, true))
                return lensBendShader != nullptr;
            ID3DBlob* code = nullptr;
            ID3DBlob* errors = nullptr;
            bool made = SUCCEEDED(GuardedCompile(LENS_SHADER, sizeof(LENS_SHADER) - 1, "Lens", nullptr, nullptr, "lensBend",
                                                  "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors));
            if (!made)
                LOG_ERROR("Couldn't compile the lens ({})",
                          errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
            SafeRelease(errors);
            made = made && SUCCEEDED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                               &lensBendShader));
            SafeRelease(code);
            D3D11_BUFFER_DESC constantsDesc{};
            constantsDesc.ByteWidth = sizeof(LensConstants);
            constantsDesc.Usage = D3D11_USAGE_DYNAMIC;
            constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            constantsDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &lensBendConstants));
            if (!made)
            {
                LOG_ERROR("Couldn't make the lens; it isn't drawn");
                ReleaseLens();
                lensTried = true;
            }
            return made;
        }

        // The lens drawn over the frame's back buffer, while it's on and bends the picture or splits its colours
        void DrawLens(IDXGISwapChain* swapChain)
        {
            if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_LensFlare) ||
                Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto s = Components::Lens::GetSettings();
            if (!s.enabled)
                return;
            const bool fisheye = s.projection == Components::Lens::Projection::Fisheye;
            if (!fisheye && std::abs(s.distortion) < 0.001f && s.chromatic <= 0.0f)
                return;
            // (the fisheye's bend needs the view the game drew for it)
            const auto view = Components::Tracking::GetView();
            if (fisheye && !view)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeLens())
                return;
            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;
            const float width = static_cast<float>(blurFrameDesc.Width);
            const float height = static_cast<float>(std::max(blurFrameDesc.Height, 1u));

            LensConstants constants{};
            constants.aspect = height / width;
            constants.projection = fisheye ? 1.0f : 0.0f;
            // (a quarter of the bend at the slider's end: k up to 0.25 barrel, down to -0.25 pincushion)
            constants.bend = std::clamp(s.distortion, -1.0f, 1.0f) * 0.25f;
            const float a2 = constants.aspect * constants.aspect;
            constants.fit = std::max({1.0f + constants.bend, 1.0f + constants.bend * a2,
                                      1.0f + constants.bend * (1.0f + a2), 0.05f});
            // (the fisheye shows what the picture the game drew holds: no wider than that fills the picture, so no edge
            // is left with nothing to show)
            constants.renderTan = view ? std::max(view->tanHalfFovX, 0.01f) : 1.0f;
            const float shownFov = Components::Lens::Fit::ShownFov(s.fisheyeFov, constants.aspect, s.circular,
                                                                   constants.renderTan);
            constants.halfView = glm::radians(shownFov) * 0.5f;
            constants.circular = s.circular ? 1.0f : 0.0f;
            constants.chromatic = std::clamp(s.chromatic, 0.0f, 1.0f);
            constants.pixel[0] = 1.0f / width;
            constants.pixel[1] = 1.0f / height;
            // (now and then, for a log: what the fisheye was asked for and shows, and the picture the game drew for it)
            static std::uint64_t lensLoggedAt = 0;
            if (fisheye && GetTickCount64() - lensLoggedAt >= 3000)
            {
                lensLoggedAt = GetTickCount64();
                const auto drawn = Mod::GetGameInterface()->GetDrawnView();
                LOG_DEBUG("Lens fisheye: asked for {:.0f} degrees across{}, shows {:.0f}; the picture the game was set to "
                          "draw is {:.0f} degrees across (tan {:.3f}), the one it drew {}",
                          s.fisheyeFov, s.circular ? " (circular)" : "", shownFov,
                          glm::degrees(std::atan(constants.renderTan)) * 2.0f, constants.renderTan,
                          drawn ? std::format("{:.0f} degrees across", drawn->fov) : std::string("isn't known"));
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(lensBendConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(lensBendConstants, 0);

            ContextState state;
            state.Save();
            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            const float factor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, factor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->OMSetRenderTargets(1, &backBufferView, nullptr);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(blurVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(lensBendShader, nullptr, 0);
            context->PSSetSamplers(0, 1, &blurSampler);
            context->PSSetConstantBuffers(0, 1, &lensBendConstants);
            context->PSSetShaderResources(0, 1, &blurFrameView);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none = nullptr;
            context->PSSetShaderResources(0, 1, &none);
            state.Restore();
        }

        // The lens flare, everything of it worked out for each pixel from where the light is: in the picture's height
        // units, from its centre (x across times the aspect). (Two literals: MSVC takes at most 16 KB in one.)
        constexpr char FLARE_SHADER[] = R"(
cbuffer Flare : register(b0)
{
    float2 light;  // uv
    float aspect;
    float intensity;
    float3 color;
    float glow;
    float glowSize;
    float rays;
    float rayAmount;
    float rayLength;
    float rayRotation;  // radians
    float raySharpness;
    float streak;
    float streakLength;
    float3 streakColor;
    float ghosts;
    float ghostAmount;
    float ghostSize;
    float ghostSpacing;
    float ghostShape;  // 0 round, else its sides
    float ghostRainbow;
    float halo;
    float haloRadius;
    float haloCenter;
    float haloRainbow;
    float hideBehind;
    float2 pixel;
    float autoLights;  // Auto: how many lights at most (0: the one light)
    float threshold;   // how bright a light is (0 to 1)
    float2 grid;       // the search's cells across and down
    float separation;  // how far apart two lights are at least (the picture's height)
    float follow;      // the lights followed: how far their brightness goes to the ones found this frame (1 at once)
    float matchRadius; // how far a light can have moved to be the same one
    float objectCount; // an Optical Flares preset's objects (0: the flare's own parts)
    float lightDepth;      // the one light's distance (the sun's far)
    float depthMode;       // the depth buffer: 2 reversed, else not
    float zNear;
    float maxDistance;     // lights beyond it fade out (0: none do)
    float sizeByDistance;  // 0 to 1: how much farther lights' flares are smaller
    float rotation;        // radians: the whole flare turned about its light (with the spin by now)
    float flicker;         // 0 to 1: how much it flickers
    float flickerSpeed;    // Hz
    float time;            // the film's, seconds
    float rayRainbow;      // 0 to 1: each ray its own hue
    float ghostRing;       // 0 a ghost filled, 1 only its rim
    float arcs;            // how many arcs (crescents beyond the centre)
    float arcAmount;
    float arcSize;
    float2 unused3;
    float3 recolor;     // an Optical Flares preset's colours changed (see recolorMode)
    float recolorMode;  // 0 as they are, 1 hue turned, 2 tinted, 3 all one colour
    float hueShift;     // radians
    float3 unused4;
};
cbuffer Objects : register(b1)
{
    float4 objectData[2304];  // up to 384 objects, 6 float4 each (see OpticalFlaresPreset.hpp)
};
Texture2D<float> depthBuffer : register(t0);
Texture2D<float4> lights : register(t1);     // Auto: the lights found (brightness, uv)
Texture2D frame : register(t2);              // Auto's search: the frame
Texture2D<float4> gridCells : register(t3);  // and its cells
SamplerState pointSampler : register(s0);
SamplerState linearSampler : register(s1);
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}
float3 hue(float h)
{
    return saturate(abs(frac(h + float3(0.0f, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f);
}
float hash(float n)
{
    return frac(sin(n * 12.9898f) * 43758.5453f);
}
// how much of the light shows: the part of a few taps around it where the depth buffer has nothing (the sky: its far
// value, 1, or 0 when reversed); off the picture, all of it
float visibility()
{
    if (hideBehind < 0.5f)
        return 1.0f;
    float seen = 0.0f;
    [unroll] for (int y = -2; y <= 2; ++y)
    {
        [unroll] for (int x = -2; x <= 2; ++x)
        {
            float2 uv = light + float2(x, y) * pixel * 4.0f;
            if (any(uv < 0.0f) || any(uv > 1.0f))
            {
                seen += 1.0f;
                continue;
            }
            float z = depthBuffer.SampleLevel(pointSampler, uv, 0);
            bool sky = z >= 1.0f || z <= 0.0f;
            // a spot of the map (not the sun): seen where nothing is nearer than it (a little give, for the surface
            // it's on)
            float distance = depthMode > 1.5f ? zNear / max(z, 0.0000001f) : zNear / max(1.0f - z, 0.0000001f);
            bool behind = lightDepth < 900000.0f && distance >= lightDepth * 0.95f - 4.0f;
            seen += (sky || behind) ? 1.0f : 0.0f;
        }
    }
    return seen / 25.0f;
}
// (for the log: what visibility() finds at the light, and the depth buffer's value there, in one pixel)
float4 probeLight(VS_OUTPUT input) : SV_Target
{
    return float4(visibility(), depthBuffer.SampleLevel(pointSampler, saturate(light), 0), 0.0f, 0.0f);
}
// how far from a shape's centre, as a part of its size (round, or a polygon of so many sides)
float shapeDistance(float2 q, float sides)
{
    float r = length(q);
    if (sides < 2.5f)
        return r;
    float side = 6.28318531f / sides;
    float a = fmod(atan2(q.y, q.x) + 6.28318531f + side * 0.25f, side) - side * 0.5f;
    return r * cos(a) / cos(side * 0.5f);
}
// the flare of a light at lightUV, at the pixel at uv
float2 turn(float2 v, float angle)
{
    float c = cos(angle), s = sin(angle);
    return float2(v.x * c - v.y * s, v.x * s + v.y * c);
}

)"
                                     R"(// An Optical Flares preset's objects, each on its own: p the pixel, l the light, axis from the light to the
// picture's centre (turned), k the size by distance. Each is 6 float4: (shape, along, across, down), (offset x, y,
// turn, brightness), (radius x, y, p0, p1), (colour, how), (colour 2, p2), (p3, p4, hue range, hue offset).
float3 recoloured(float3 c)
{
    if (recolorMode < 0.5f)
        return c;
    if (recolorMode < 1.5f)
    {
        // turned about the grey axis (1, 1, 1)
        float3 axis = float3(0.57735027f, 0.57735027f, 0.57735027f);
        float cs = cos(hueShift);
        float sn = sin(hueShift);
        return c * cs + cross(axis, c) * sn + axis * dot(axis, c) * (1.0f - cs);
    }
    if (recolorMode < 2.5f)
        return c * recolor;
    return recolor * max(c.r, max(c.g, c.b));
}
float3 objectsAt(float2 p, float2 l, float2 axis, float k)
{
    float3 total = 0.0f;
    int count = min((int)objectCount, 384);
    [loop] for (int n = 0; n < count; ++n)
    {
        float4 A = objectData[n * 6];
        float4 B = objectData[n * 6 + 1];
        float4 C = objectData[n * 6 + 2];
        float4 D = objectData[n * 6 + 3];
        float4 E = objectData[n * 6 + 4];
        float4 F = objectData[n * 6 + 5];
        float2 centre = l + float2(axis.x * A.z, axis.y * A.w) * A.y + B.xy * k;
        float2 d = p - centre;
        float2 q = turn(d, -(B.z + rotation));
        float amount = 0.0f;
        float t = 0.0f;
        if (A.x < 0.5f)
        {
            // a glow: bright in the middle and falling off slowly
            float2 u = q / max(C.xy * k, 0.0001f);
            float r = length(u);
            amount = 1.0f / (1.0f + pow(r, 1.7f));
            t = r;
        }
        else if (A.x < 1.5f)
        {
            // a polygon (or a circle, or a soft disc when it is smooth)
            float2 u = q / max(C.xy * k, 0.0001f);
            float r = length(u);
            if (r >= 1.0f)
                continue;
            float dist = r;
            if (C.z >= 3.0f)
            {
                float side = 6.28318531f / C.z;
                float a = atan2(u.y, u.x) + F.x;
                float within = fmod(a + 12.5663706f + side * 0.5f, side) - side * 0.5f;
                float poly = r * cos(within) / cos(side * 0.5f);
                dist = lerp(poly, r, C.w);
            }
            float alpha = saturate((1.0f - dist) / max(E.w, 0.01f));
            alpha = alpha * alpha * (3.0f - 2.0f * alpha);
            amount = alpha * (F.y > 0.5f ? 1.0f : 0.6f + 0.4f * saturate(dist) * saturate(dist));
            t = dist;
        }
        else if (A.x < 2.5f)
        {
            // a streak: a bright thin line and a soft one, fading along
            float along = abs(q.x);
            float across = abs(q.y);
            amount = exp(-along / max(C.w * k, 0.0001f)) *
                     (exp(-across / max(C.z * k, 0.0001f)) + E.w * exp(-across / max(F.x * k, 0.0001f)));
            t = saturate(along / max(C.w * 4.0f * k, 0.0001f));
        }
        else if (A.x < 3.5f)
        {
            // a ring or a hoop
            float r = length(q);
            float x = (r - C.x * k) / max(C.y * k, 0.0001f);
            if (abs(x) > 6.0f)
                continue;
            amount = exp(-x * x);
            t = r / max(C.x * k, 0.0001f);
        }
        else
        {
            // spikes (a spike ball, glint or sparkle): thin rays and a core
            float r = length(d);
            float a = atan2(q.y, q.x);
            float ray = pow(abs(cos(a * C.z * 0.5f)), 60.0f);
            amount = ray * exp(-r / max(C.y * k, 0.0001f)) + C.w * exp(-r / max(C.x * k, 0.0001f));
            t = saturate(r / max(E.w * k, 0.0001f));
        }
        float3 tint;
        if (D.w < 0.5f)
            tint = D.rgb;
        else if (D.w < 1.5f)
            tint = hue(F.w + saturate(t) * F.z);
        else if (D.w < 2.5f)
            tint = lerp(D.rgb, E.rgb, saturate(t));
        else
            tint = color;
        total += max(recoloured(tint), 0.0f) * (amount * B.w);
    }
    return total;
}

float3 flareAt(float2 uv, float2 lightUV, float k)
{
    float2 scale = float2(aspect, 1.0f);
    float2 p = (uv - 0.5f) * scale;
    float2 l = (lightUV - 0.5f) * scale;
    float2 d = p - l;
    float r = length(d);
    float3 c = 0.0f;
    // (the line the ghosts, halo and arcs are on: from the light through the picture's centre, turned by the rotation)
    float2 toCentre = turn(-l, rotation);
    // (an Optical Flares preset: only its objects)
    if (objectCount > 0.5f)
        return objectsAt(p, l, toCentre, k);

    // the glow: a soft one and a hot core
    float size = max(glowSize * k, 0.001f);
    c += color * glow * (exp(-r * r / (size * size) * 2.0f) + 0.5f * exp(-r / (size * 0.12f)));

    // the rays: a star of so many, thinner as sharper
    if (rays >= 1.0f)
    {
        float a = atan2(d.y, d.x) + rayRotation + rotation;
        float sharp = lerp(4.0f, 400.0f, raySharpness * raySharpness);
        float ray = pow(abs(cos(a * rays * 0.5f)), sharp);
        // (each ray its own length, and with Ray Rainbow its own hue)
        float which = floor((a / 6.28318531f + 1.0f) * rays + 0.5f);
        float reach = rayLength * k * (0.6f + 0.4f * hash(which));
        float3 rayColor = lerp(color, lerp(1.0f, hue(frac(which * 0.137f + a * 0.08f)), 0.8f), rayRainbow);
        c += rayColor * rayAmount * ray * exp(-r / max(reach * 0.35f, 0.001f));
    }

    // the anamorphic streak, across
    if (streak > 0.0f)
    {
        float2 across = turn(d, -rotation);
        float along = exp(-abs(across.x) / max(streakLength * k * 0.4f, 0.001f));
        c += streakColor * streak * along * (exp(-abs(across.y) / 0.003f) + 0.25f * exp(-abs(across.y) / 0.02f));
    }

    // the ghosts, along the line from the light through the picture's centre
    [loop] for (int i = 0; i < 16; ++i)
    {
        if (i >= (int)ghosts)
            break;
        float along = 0.4f + i * ghostSpacing;
        float2 g = l + toCentre * along;
        float ghostRadius = max(ghostSize * k * (0.4f + 1.2f * hash(i + 3.0f)), 0.001f);
        float dist = shapeDistance(p - g, ghostShape) / ghostRadius;
        float filled = smoothstep(1.0f, 0.85f, dist) * (0.65f + 0.35f * smoothstep(0.5f, 1.0f, dist));
        // (Ghost Rings: only the rim, as a thin ring)
        float rim = exp(-pow((dist - 0.93f) / 0.06f, 2.0f));
        float disc = lerp(filled, rim * 1.3f, ghostRing);
        float3 tint = lerp(color, lerp(1.0f, hue(frac(i * 0.17f + 0.05f)), 0.65f), ghostRainbow);
        c += tint * ghostAmount * disc * (0.4f + 0.6f * hash(i + 11.0f));
    }

    // the halo: a ring, rainbow coloured across its width
    if (halo > 0.0f)
    {
        float2 h = l + toCentre * haloCenter;
        float offset = (length(p - h) - haloRadius * k) / (0.03f * k);
        float ring = exp(-offset * offset);
        float3 rainbow = hue(saturate(offset * 0.35f + 0.5f) * 0.8f);
        c += lerp(color, rainbow, haloRainbow) * halo * ring;
    }

    // the arcs: crescents of big rings beyond the picture's centre, the side away from the light lit
    [loop] for (int j = 0; j < 6; ++j)
    {
        if (j >= (int)arcs)
            break;
        float2 centre = l + toCentre * (1.05f + 0.22f * j);
        float radius = arcSize * k * (0.8f + 0.45f * hash(j + 31.0f));
        float2 fromCentre = p - centre;
        float offset = (length(fromCentre) - radius) / (0.012f * k);
        float side = dot(normalize(fromCentre + 0.0001f), normalize(toCentre + 0.0001f));
        float crescent = exp(-offset * offset) * smoothstep(0.1f, 0.8f, side);
        float3 tint = lerp(color, lerp(1.0f, hue(frac(j * 0.23f + 0.6f)), 0.5f), 0.5f);
        c += tint * arcAmount * crescent * (0.6f + 0.4f * hash(j + 41.0f));
    }

    return c;
}

)"
                                     R"(// how much a light shows by the flicker now: smooth noise of the film's time (each light its own)
float flickerNow(float seed)
{
    if (flicker <= 0.0f)
        return 1.0f;
    float t = time * flickerSpeed + seed * 17.31f;
    float i = floor(t);
    float f = t - i;
    float n = lerp(hash(i + seed * 3.7f), hash(i + 1.0f + seed * 3.7f), f * f * (3.0f - 2.0f * f));
    float fast = hash(floor(t * 3.0f) + seed * 5.1f);
    return 1.0f - flicker * saturate(0.7f * n + 0.3f * fast);
}

// The distance of what's at uv, in the game's units: from the depth buffer by its near plane (reversed or not, as
// the lens's probe found); far (a million) where nothing is drawn there, the sky
float lightDistance(float2 uv)
{
    float z = depthBuffer.SampleLevel(pointSampler, saturate(uv), 0);
    if (depthMode > 1.5f)
        return z <= 0.0f ? 1000000.0f : zNear / max(z, 0.0000001f);
    return z >= 1.0f ? 1000000.0f : zNear / max(1.0f - z, 0.0000001f);
}

// what a light's distance does to its flare: x how much shows (faded out beyond Max Distance), y how big it is
// (smaller farther, as much as Size by Distance says, 500 units the flare's own size)
float2 byDistance(float distance)
{
    float fade = maxDistance > 0.0f ? 1.0f - smoothstep(maxDistance * 0.7f, maxDistance, distance) : 1.0f;
    float size = lerp(1.0f, clamp(500.0f / max(distance, 1.0f), 0.25f, 2.0f), sizeByDistance);
    return float2(fade, size);
}

// how much a light at uv shows by where it is: faded as it leaves the picture
float onPicture(float2 uv)
{
    float2 edge = abs(uv - 0.5f);
    return saturate((0.75f - max(edge.x, edge.y)) / 0.25f);
}

float4 flare(VS_OUTPUT input) : SV_Target
{
    // Auto: a flare on each of the bright lights found (lights: their brightness over the threshold and where)
    if (autoLights > 0.5f)
    {
        float3 c = 0.0f;
        [loop] for (int i = 0; i < (int)autoLights; ++i)
        {
            float4 found = lights.Load(int3(i, 0, 0));
            if (found.x <= 0.0f)
                break;
            float2 depthEffect = byDistance(lightDistance(found.yz));
            c += flareAt(input.uv, found.yz, depthEffect.y) * found.x * onPicture(found.yz) * depthEffect.x *
                 flickerNow(i + 1.0f);
        }
        return float4(c * intensity, 0.0f);
    }

    float strength = intensity * onPicture(light);
    if (strength <= 0.0001f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    strength *= visibility();
    if (strength <= 0.0001f)
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    float2 depthEffect = byDistance(lightDepth);
    return float4(flareAt(input.uv, light, depthEffect.y) * strength * depthEffect.x * flickerNow(0.0f), 0.0f);
}

// Auto's search, first: the picture in a grid of cells, each with how far over the threshold its brightest of 36
// taps is (0 to 1), and where its light is: the taps over the threshold, weighed by how much (steadier than the
// brightest tap, which jumps from tap to tap as the picture moves)
float4 detect(VS_OUTPUT input) : SV_Target
{
    float2 cell = floor(input.pos.xy);
    float brightest = 0.0f;
    float weight = 0.0f;
    float2 centre = 0.0f;
    [unroll] for (int y = 0; y < 6; ++y)
    {
        [unroll] for (int x = 0; x < 6; ++x)
        {
            float2 uv = (cell + (float2(x, y) + 0.5f) / 6.0f) / grid;
            float3 color = frame.SampleLevel(pointSampler, uv, 0).rgb;
            float bright = max(color.r, max(color.g, color.b)) * 0.7f + dot(color, float3(0.2126f, 0.7152f, 0.0722f)) * 0.3f;
            float over = saturate((bright - threshold) / max(1.0f - threshold, 0.02f));
            brightest = max(brightest, over);
            weight += over;
            centre += uv * over;
        }
    }
    return weight > 0.0f ? float4(brightest, centre / weight, weight) : 0.0f;
}

// A light's place, exactly: the brightness over the threshold in a box of 2 cells around where it was found, its
// weighted centre, twice (the second box on the first's centre), from the frame's own pixels; so a flare moves as its
// light does, not in the grid's steps
float2 refine(float2 uv)
{
    float2 box = 2.0f / grid;
    [loop] for (int iteration = 0; iteration < 2; ++iteration)
    {
        float weight = 0.0f;
        float2 centre = 0.0f;
        [loop] for (int y = 0; y < 12; ++y)
        {
            [loop] for (int x = 0; x < 12; ++x)
            {
                float2 at = uv + ((float2(x, y) + 0.5f) / 12.0f - 0.5f) * box;
                float3 color = frame.SampleLevel(linearSampler, at, 0).rgb;
                float bright =
                    max(color.r, max(color.g, color.b)) * 0.7f + dot(color, float3(0.2126f, 0.7152f, 0.0722f)) * 0.3f;
                float over = saturate((bright - threshold) / max(1.0f - threshold, 0.02f));
                weight += over * over;
                centre += at * over * over;
            }
        }
        if (weight <= 0.0f)
            break;
        uv = centre / weight;
    }
    return uv;
}

// then the lights: pixel k the k-th brightest cell, apart from the ones before it (so one light isn't found twice)
float4 pickLights(VS_OUTPUT input) : SV_Target
{
    int k = (int)input.pos.x;
    float2 found[8];
    float4 result = 0.0f;
    [loop] for (int j = 0; j <= k; ++j)
    {
        float4 best = 0.0f;
        int2 bestCell = 0;
        [loop] for (int y = 0; y < (int)grid.y; ++y)
        {
            [loop] for (int x = 0; x < (int)grid.x; ++x)
            {
                float4 cellValue = gridCells.Load(int3(x, y, 0));
                if (cellValue.x <= best.x)
                    continue;
                bool tooClose = false;
                [loop] for (int m = 0; m < j; ++m)
                    tooClose = tooClose || length((cellValue.yz - found[m]) * float2(aspect, 1.0f)) < separation;
                if (!tooClose)
                {
                    best = cellValue;
                    bestCell = int2(x, y);
                }
            }
        }
        if (best.x <= 0.0f)
        {
            result = 0.0f;
            break;
        }
        // where the light is: its cells and the ones around, by how much of each is over the threshold (a light
        // across two cells isn't pulled to one)
        float weight = 0.0f;
        float2 centre = 0.0f;
        [unroll] for (int dy = -1; dy <= 1; ++dy)
        {
            [unroll] for (int dx = -1; dx <= 1; ++dx)
            {
                int2 at = clamp(bestCell + int2(dx, dy), int2(0, 0), int2(grid) - 1);
                float4 around = gridCells.Load(int3(at, 0));
                weight += around.w;
                centre += around.yz * around.w;
            }
        }
        best.yz = weight > 0.0f ? centre / weight : best.yz;
        best.yz = refine(best.yz);
        found[j] = best.yz;
        result = float4(best.x, best.yz, 0.0f);
    }
    return result;
}

// Last, the lights followed from frame to frame (pixel k the k-th): each light of the last frame takes the nearest
// light found now, if one is near, and is where it is (its brightness eased a little, so it doesn't flicker); one
// with none fades out; a light found that none took fades in where a light has gone. Every pixel works all of it out
// alike and keeps its own.
// (the lights found, at t3 where the search's cells are while it searches)
float4 trackLights(VS_OUTPUT input) : SV_Target
{
    int k = (int)input.pos.x;
    int count = (int)autoLights;
    float4 tracked[8];
    bool taken[8];
    [loop] for (int i = 0; i < 8; ++i)
    {
        tracked[i] = i < count ? lights.Load(int3(i, 0, 0)) : 0.0f;
        taken[i] = false;
    }
    // the lights there were: each to its nearest light now
    [loop] for (int i = 0; i < count; ++i)
    {
        if (tracked[i].x <= 0.001f)
            continue;
        int match = -1;
        float nearest = matchRadius;
        [loop] for (int j = 0; j < count; ++j)
        {
            float4 candidate = gridCells.Load(int3(j, 0, 0));
            if (taken[j] || candidate.x <= 0.0f)
                continue;
            float distance = length((candidate.yz - tracked[i].yz) * float2(aspect, 1.0f));
            if (distance < nearest)
            {
                nearest = distance;
                match = j;
            }
        }
        if (match >= 0)
        {
            taken[match] = true;
            float4 candidate = gridCells.Load(int3(match, 0, 0));
            tracked[i].yz = candidate.yz;
            tracked[i].x = lerp(tracked[i].x, candidate.x, follow);
        }
        else
        {
            tracked[i].x = lerp(tracked[i].x, 0.0f, follow);
        }
    }
    // the lights now no light took: where a light has gone, from nothing
    [loop] for (int j = 0; j < count; ++j)
    {
        float4 candidate = gridCells.Load(int3(j, 0, 0));
        if (taken[j] || candidate.x <= 0.0f)
            continue;
        [loop] for (int i = 0; i < count; ++i)
        {
            if (tracked[i].x > 0.001f)
                continue;
            tracked[i] = float4(candidate.x * follow, candidate.yz, 0.0f);
            taken[j] = true;
            break;
        }
    }
    return k < count ? tracked[k] : 0.0f;
}
)";

        struct FlareConstants
        {
            float light[2];
            float aspect;
            float intensity;
            float color[3];
            float glow;
            float glowSize;
            float rays;
            float rayAmount;
            float rayLength;
            float rayRotation;
            float raySharpness;
            float streak;
            float streakLength;
            float streakColor[3];
            float ghosts;
            float ghostAmount;
            float ghostSize;
            float ghostSpacing;
            float ghostShape;
            float ghostRainbow;
            float halo;
            float haloRadius;
            float haloCenter;
            float haloRainbow;
            float hideBehind;
            float pixel[2];
            float autoLights;
            float threshold;
            float grid[2];
            float separation;
            float follow;
            float matchRadius;
            float objectCount;
            float lightDepth;
            float depthMode;
            float zNear;
            float maxDistance;
            float sizeByDistance;
            float rotation;
            float flicker;
            float flickerSpeed;
            float time;
            float rayRainbow;
            float ghostRing;
            float arcs;
            float arcAmount;
            float arcSize;
            float unused3[2];
            float recolor[3];
            float recolorMode;
            float hueShift;
            float unused4[3];
        };
        static_assert(sizeof(FlareConstants) % 16 == 0);
        constexpr UINT FLARE_GRID_WIDTH = 64, FLARE_GRID_HEIGHT = 36, FLARE_MAX_LIGHTS = 8;

        bool MakeFlare()
        {
            if (std::exchange(flareTried, true))
                return flarePixelShader != nullptr;
            const auto compile = [](const char* entry, const char* target, ID3DBlob*& code) {
                ID3DBlob* errors = nullptr;
                const auto result = GuardedCompile(FLARE_SHADER, sizeof(FLARE_SHADER) - 1, "LensFlare", nullptr, nullptr,
                                                    entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
                if (FAILED(result))
                    LOG_ERROR("Couldn't compile the lens flare's {} ({})", entry,
                              errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
                SafeRelease(errors);
                return SUCCEEDED(result);
            };
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* pixelCode = nullptr;
            bool made = compile("vs", "vs_4_0", vertexCode) && compile("flare", "ps_4_0", pixelCode);
            made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(),
                                                                vertexCode->GetBufferSize(), nullptr,
                                                                &flareVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(),
                                                               nullptr, &flarePixelShader));
            SafeRelease(vertexCode);
            SafeRelease(pixelCode);
            D3D11_BUFFER_DESC constantsDesc{};
            constantsDesc.ByteWidth = sizeof(FlareConstants);
            constantsDesc.Usage = D3D11_USAGE_DYNAMIC;
            constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            constantsDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &flareConstants));
            // (the objects of an Optical Flares preset: up to MaxObjects of 6 float4)
            constantsDesc.ByteWidth = static_cast<UINT>(Components::LensFlare::MaxObjects * 6 * 16);
            made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &flareObjects));
            D3D11_BLEND_DESC blendDesc{};
            blendDesc.RenderTarget[0].BlendEnable = TRUE;
            blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
            blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
            blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
            blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
            blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            blendDesc.RenderTarget[0].RenderTargetWriteMask =
                D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
            made = made && SUCCEEDED(device->CreateBlendState(&blendDesc, &flareBlend));

            // (Auto's search: without it, Auto draws nothing and the others still work)
            ID3DBlob* detectCode = nullptr;
            ID3DBlob* pickCode = nullptr;
            ID3DBlob* trackCode = nullptr;
            if (made && compile("detect", "ps_4_0", detectCode) && compile("pickLights", "ps_4_0", pickCode) &&
                compile("trackLights", "ps_4_0", trackCode))
            {
                const auto target = [&](UINT width, UINT height, ID3D11Texture2D*& texture,
                                        ID3D11RenderTargetView*& view, ID3D11ShaderResourceView*& resource) {
                    D3D11_TEXTURE2D_DESC desc{};
                    desc.Width = width;
                    desc.Height = height;
                    desc.MipLevels = desc.ArraySize = 1;
                    desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                    desc.SampleDesc.Count = 1;
                    desc.Usage = D3D11_USAGE_DEFAULT;
                    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
                    return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture)) &&
                           SUCCEEDED(device->CreateRenderTargetView(texture, nullptr, &view)) &&
                           SUCCEEDED(device->CreateShaderResourceView(texture, nullptr, &resource));
                };
                if (FAILED(device->CreatePixelShader(detectCode->GetBufferPointer(), detectCode->GetBufferSize(),
                                                     nullptr, &flareDetectShader)) ||
                    FAILED(device->CreatePixelShader(pickCode->GetBufferPointer(), pickCode->GetBufferSize(), nullptr,
                                                     &flarePickShader)) ||
                    !target(FLARE_GRID_WIDTH, FLARE_GRID_HEIGHT, flareGridTexture, flareGridTarget, flareGridView) ||
                    !target(FLARE_MAX_LIGHTS, 1, flareLightsTexture, flareLightsTarget, flareLightsView) ||
                    FAILED(device->CreatePixelShader(trackCode->GetBufferPointer(), trackCode->GetBufferSize(), nullptr,
                                                     &flareTrackShader)) ||
                    !target(FLARE_MAX_LIGHTS, 1, flareTrackedTextures[0], flareTrackedTargets[0],
                            flareTrackedViews[0]) ||
                    !target(FLARE_MAX_LIGHTS, 1, flareTrackedTextures[1], flareTrackedTargets[1],
                            flareTrackedViews[1]))
                {
                    LOG_ERROR("Couldn't make the lens flare's search for lights");
                    SafeRelease(flareDetectShader);
                }
            }
            SafeRelease(detectCode);
            SafeRelease(pickCode);
            SafeRelease(trackCode);

            // (the log's check of the hide-behind: without it the flare is drawn all the same)
            ID3DBlob* probeCode = nullptr;
            if (made && compile("probeLight", "ps_4_0", probeCode))
            {
                D3D11_TEXTURE2D_DESC probeDesc{};
                probeDesc.Width = probeDesc.Height = 1;
                probeDesc.MipLevels = probeDesc.ArraySize = 1;
                probeDesc.Format = DXGI_FORMAT_R32G32_FLOAT;
                probeDesc.SampleDesc.Count = 1;
                probeDesc.Usage = D3D11_USAGE_DEFAULT;
                probeDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
                auto stagingDesc = probeDesc;
                stagingDesc.Usage = D3D11_USAGE_STAGING;
                stagingDesc.BindFlags = 0;
                stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                if (FAILED(device->CreatePixelShader(probeCode->GetBufferPointer(), probeCode->GetBufferSize(), nullptr,
                                                     &flareProbeShader)) ||
                    FAILED(device->CreateTexture2D(&probeDesc, nullptr, &flareProbeTexture)) ||
                    FAILED(device->CreateRenderTargetView(flareProbeTexture, nullptr, &flareProbeTarget)) ||
                    FAILED(device->CreateTexture2D(&stagingDesc, nullptr, &flareProbeStaging)))
                {
                    LOG_WARN("Couldn't make the lens flare's check of its hide-behind (for the log only)");
                    SafeRelease(flareProbeShader);
                    SafeRelease(flareProbeTarget);
                    SafeRelease(flareProbeTexture);
                    SafeRelease(flareProbeStaging);
                }
            }
            SafeRelease(probeCode);

            if (!made)
            {
                LOG_ERROR("Couldn't make the lens flare; it isn't drawn");
                ReleaseFlare();
                flareTried = true;
            }
            return made;
        }

        ID3D11ShaderResourceView* UsableDepth(ID3D11ShaderResourceView* const* where, const char* kind);

        // What the flare's depth is, for the log
        const char* FlareDepthKind(ID3D11ShaderResourceView* const* where, ID3D11ShaderResourceView* view)
        {
            if (!where)
                return "none: the game's depth image wasn't found";
            if (!*where)
                return "none: the game's depth image has no view yet";
            if (!view)
                return "none: the game's depth is one the flare can't read";
            if (view == externalFrameDepth)
                return "the game's, with the props";
            if (view == depthResolvedView)
                return "the game's multisampled depth, resolved to one sample";
            return "the game's";
        }

        // The hide-behind's check read back, if it's there (the log line it was drawn for, with what the flare's own
        // shader found of its light: how much of it is in the open, and the depth buffer's value there)
        void ReadFlareProbe()
        {
            if (!flareProbePending || !flareProbeStaging)
                return;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(flareProbeStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)))
                return;  // (not there yet)
            float found[2]{};
            std::memcpy(found, mapped.pData, sizeof(found));
            context->Unmap(flareProbeStaging, 0);
            flareProbePending = false;
            Components::LensFlare::SetLightInTheOpen(found[0]);
            const float z = found[1];
            const float distance = flareProbeReversed ? (z <= 0.0f ? 1000000.0f : flareProbeNear / z)
                                                      : (z >= 1.0f ? 1000000.0f : flareProbeNear / (1.0f - z));
            LOG_DEBUG("{}; its shader finds {:.0f}% of the light in the open, the depth there {:.6f} ({})", flareProbeLine,
                      found[0] * 100.0f, z,
                      distance >= 900000.0f ? std::string("the sky") : std::format("{:.0f} units", distance));
        }

        // The flare shader's visibility() of its light and the depth there, drawn into one pixel (with the flare's
        // constants and its depth, as the flare itself was) for ReadFlareProbe to read a few frames later
        void DrawFlareProbe(ID3D11ShaderResourceView* depthView)
        {
            D3D11_VIEWPORT viewport{0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            const float factor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, factor, 0xFFFFFFFF);
            context->OMSetRenderTargets(1, &flareProbeTarget, nullptr);
            context->PSSetShader(flareProbeShader, nullptr, 0);
            context->PSSetShaderResources(0, 1, &depthView);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[1]{};
            context->PSSetShaderResources(0, 1, none);
            context->CopyResource(flareProbeStaging, flareProbeTexture);
            flareProbePending = true;
        }

        // How much of the game's own sun is in the open: a square of 7 by 7 taps of the depth buffer round it (about the
        // 16 pixels of the game's own check), the part of them where it has nothing (the sky: its far value, 1, or 0
        // when reversed); off the picture, seen
        constexpr char GAME_SUN_SHADER[] = R"(
cbuffer GameSun : register(b0)
{
    float2 sun;      // uv
    float2 pixel;    // one pixel, in uv
    float spacing;   // between the taps, in pixels
    float3 padding;
};
Texture2D depthBuffer : register(t0);
SamplerState pointSampler : register(s0);
float4 gameSun(float4 position : SV_POSITION) : SV_Target
{
    float seen = 0.0f;
    [unroll] for (int y = -3; y <= 3; ++y)
    {
        [unroll] for (int x = -3; x <= 3; ++x)
        {
            float2 uv = sun + float2(x, y) * pixel * spacing;
            if (any(uv < 0.0f) || any(uv > 1.0f))
            {
                seen += 1.0f;
                continue;
            }
            float z = depthBuffer.SampleLevel(pointSampler, uv, 0).x;
            seen += (z >= 1.0f || z <= 0.0f) ? 1.0f : 0.0f;
        }
    }
    return float4(seen / 49.0f, 0.0f, 0.0f, 0.0f);
}
)";

        struct GameSunConstants
        {
            float sun[2];
            float pixel[2];
            float spacing;
            float padding[3];
        };

        bool MakeGameSun()
        {
            if (std::exchange(gameSunTried, true))
                return gameSunShader != nullptr;
            ID3DBlob* code = nullptr;
            ID3DBlob* errors = nullptr;
            const auto compiled = GuardedCompile(GAME_SUN_SHADER, sizeof(GAME_SUN_SHADER) - 1, "GameSun", nullptr, nullptr,
                                                 "gameSun", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
            if (FAILED(compiled))
                LOG_ERROR("Couldn't compile the check of the game's sun flare ({})",
                          errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
            SafeRelease(errors);
            bool made = SUCCEEDED(compiled) && SUCCEEDED(device->CreatePixelShader(
                                                   code->GetBufferPointer(), code->GetBufferSize(), nullptr, &gameSunShader));
            SafeRelease(code);
            D3D11_BUFFER_DESC bufferDesc{};
            bufferDesc.ByteWidth = sizeof(GameSunConstants);
            bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
            bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = 1;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R32_FLOAT;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET;
            auto stagingDesc = desc;
            stagingDesc.Usage = D3D11_USAGE_STAGING;
            stagingDesc.BindFlags = 0;
            stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            made = made && SUCCEEDED(device->CreateBuffer(&bufferDesc, nullptr, &gameSunConstants)) &&
                   SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &gameSunTexture)) &&
                   SUCCEEDED(device->CreateRenderTargetView(gameSunTexture, nullptr, &gameSunTarget)) &&
                   SUCCEEDED(device->CreateTexture2D(&stagingDesc, nullptr, &gameSunStaging));
            if (!made)
            {
                LOG_WARN("Couldn't make the check of the game's sun flare: the editor can't tell what's in front of it by "
                         "the depth buffer");
                ReleaseGameSun();
                gameSunTried = true;
            }
            return made;
        }

        // The game's own sun flare's check, once a frame in a film (after the props are drawn into the depth, as the
        // flare's own is): what the depth buffer shows of the sun is drawn into one pixel and read back a few frames
        // later, for Components::LensFlare::GameSunInTheOpen (T6's Camera.cpp scales the game's flare by it)
        void UpdateGameSunProbe(IDXGISwapChain* swapChain)
        {
            const auto sun = Components::LensFlare::GetGameSunPosition();
            // (not on the picture, with the taps' reach to spare: no depth there to look at, and the map's walls tell)
            if (!sun || Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo || sun->x < 0.0f ||
                sun->x > 1.0f || sun->y < 0.0f || sun->y > 1.0f)
            {
                Components::LensFlare::SetGameSunInTheOpen(std::nullopt);
                return;
            }
            // the one drawn a few frames ago, if it's there
            if (gameSunPending && gameSunStaging)
            {
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(context->Map(gameSunStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped)))
                {
                    float open = 0.0f;
                    std::memcpy(&open, mapped.pData, sizeof(open));
                    context->Unmap(gameSunStaging, 0);
                    gameSunPending = false;
                    Components::LensFlare::SetGameSunInTheOpen(
                        std::isfinite(open) ? std::optional<float>(std::clamp(open, 0.0f, 1.0f)) : std::nullopt);
                }
            }
            if (gameSunPending)
                return;
            ID3D11ShaderResourceView* depthView = UsableDepth(Components::LensFlare::GetDepthBuffer().first, "depth buffer");
            if (!depthView || !MakeScreenBlur() || !MakeGameSun())
            {
                Components::LensFlare::SetGameSunInTheOpen(std::nullopt);
                return;
            }
            DXGI_SWAP_CHAIN_DESC swapDesc{};
            if (FAILED(swapChain->GetDesc(&swapDesc)))
                return;
            GameSunConstants constants{};
            constants.sun[0] = sun->x;
            constants.sun[1] = sun->y;
            constants.pixel[0] = 1.0f / static_cast<float>(std::max(swapDesc.BufferDesc.Width, 1u));
            constants.pixel[1] = 1.0f / static_cast<float>(std::max(swapDesc.BufferDesc.Height, 1u));
            constants.spacing = 2.5f;
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(gameSunConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(gameSunConstants, 0);

            ContextState state;
            state.Save();
            D3D11_VIEWPORT viewport{0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            const float factor[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            context->OMSetBlendState(opaqueBlendState, factor, 0xFFFFFFFF);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->OMSetRenderTargets(1, &gameSunTarget, nullptr);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(blurVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetSamplers(0, 1, &pointSampler);
            context->PSSetConstantBuffers(0, 1, &gameSunConstants);
            context->PSSetShaderResources(0, 1, &depthView);
            context->PSSetShader(gameSunShader, nullptr, 0);
            context->Draw(3, 0);
            ID3D11ShaderResourceView* none[1]{};
            context->PSSetShaderResources(0, 1, none);
            context->CopyResource(gameSunStaging, gameSunTexture);
            gameSunPending = true;
            state.Restore();
        }

        // The lens flare added to the frame's back buffer, while it's on and its light is known
        void DrawLensFlare(IDXGISwapChain* swapChain)
        {
            if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_LensFlare) ||
                Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto frame = Components::LensFlare::GetFrame(Components::Playback::GetTimelineTick());
            if (!frame)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeFlare())
                return;
            DXGI_SWAP_CHAIN_DESC desc{};
            if (FAILED(swapChain->GetDesc(&desc)))
                return;
            const float width = static_cast<float>(desc.BufferDesc.Width);
            const float height = static_cast<float>(std::max(desc.BufferDesc.Height, 1u));
            const auto& s = frame->settings;
            ID3D11ShaderResourceView* depthView = UsableDepth(frame->depth, "depth buffer");
            // (what hides it is the depth buffer: the Camera tab says so beside Hide behind things when there's none,
            // and the log, once)
            Components::LensFlare::SetHideBehindWorks(depthView != nullptr);
            const bool hideBehindAsked = s.hideBehind && s.source != Components::LensFlare::Source::Auto;
            if (!hideBehindAsked || !depthView)
                Components::LensFlare::SetLightInTheOpen(std::nullopt);
            if (hideBehindAsked && !depthView)
            {
                static bool warned = false;
                if (!std::exchange(warned, true))
                    LOG_WARN("The lens flare can't hide behind things: {}", FlareDepthKind(frame->depth, depthView));
            }
            ReadFlareProbe();

            FlareConstants constants{};
            constants.light[0] = frame->light->x;
            constants.light[1] = frame->light->y;
            constants.aspect = width / height;
            constants.intensity = std::max(s.intensity, 0.0f);
            for (int i = 0; i < 3; ++i)
            {
                constants.color[i] = s.color[i];
                constants.streakColor[i] = s.streakColor[i];
            }
            constants.glow = s.glow;
            constants.glowSize = s.glowSize;
            constants.rays = static_cast<float>(std::clamp(s.rays, 0, 32));
            constants.rayAmount = s.rayAmount;
            constants.rayLength = s.rayLength;
            constants.rayRotation = s.rayRotation * 3.14159265f / 180.0f;
            constants.raySharpness = std::clamp(s.raySharpness, 0.0f, 1.0f);
            constants.streak = s.streak;
            constants.streakLength = s.streakLength;
            constants.ghosts = static_cast<float>(std::clamp(s.ghosts, 0, 16));
            constants.ghostAmount = s.ghostAmount;
            constants.ghostSize = s.ghostSize;
            constants.ghostSpacing = s.ghostSpacing;
            constants.ghostShape = s.ghostShape == Components::LensFlare::GhostShape::Hexagon   ? 6.0f
                                   : s.ghostShape == Components::LensFlare::GhostShape::Octagon ? 8.0f
                                                                                                : 0.0f;
            constants.ghostRainbow = s.ghostRainbow;
            constants.halo = s.halo;
            constants.haloRadius = s.haloRadius;
            constants.haloCenter = s.haloCenter;
            constants.haloRainbow = s.haloRainbow;
            constants.hideBehind = depthView && s.hideBehind ? 1.0f : 0.0f;
            constants.pixel[0] = 1.0f / width;
            constants.pixel[1] = 1.0f / height;
            const bool autoLights = s.source == Components::LensFlare::Source::Auto;
            if (autoLights && !flareDetectShader)
                return;
            constants.autoLights =
                autoLights ? static_cast<float>(std::clamp(s.autoLights, 1, static_cast<int>(FLARE_MAX_LIGHTS))) : 0.0f;
            constants.threshold = std::clamp(s.autoThreshold, 0.0f, 0.99f);
            constants.grid[0] = static_cast<float>(FLARE_GRID_WIDTH);
            constants.grid[1] = static_cast<float>(FLARE_GRID_HEIGHT);
            constants.separation = std::max(s.autoSeparation, 0.0f);
            // by distance: the one light's (the sun far), the depth buffer's for the lights found
            constants.lightDepth = frame->lightDepth;
            // (reversed, as BO2's is, until the probe has found which: as the lens's own reads of it)
            constants.depthMode = depthMode == 1 ? 1.0f : 2.0f;
            constants.zNear = std::max(Components::LensFlare::GetDepthBuffer().second, 0.001f);
            // (under 10 units is no limit: the slider's low end is a drag from "No limit", not a flare that is gone past an arm's reach)
            constants.maxDistance = s.maxDistance < 10.0f ? 0.0f : s.maxDistance;
            constants.sizeByDistance = std::clamp(s.sizeByDistance, 0.0f, 1.0f);
            // the look's newer parts: the rotation (with the spin by the film's time), flicker, rainbow rays, rings
            // and arcs
            constants.time = static_cast<float>(Components::Playback::GetTimelineTick()) / 1000.0f;
            constants.rotation = (s.rotation + s.spin * constants.time) * 3.14159265f / 180.0f;
            constants.flicker = std::clamp(s.flicker, 0.0f, 1.0f);
            constants.flickerSpeed = std::max(s.flickerSpeed, 0.0f);
            constants.rayRainbow = std::clamp(s.rayRainbow, 0.0f, 1.0f);
            constants.ghostRing = std::clamp(s.ghostRing, 0.0f, 1.0f);
            constants.arcs = static_cast<float>(std::clamp(s.arcs, 0, 6));
            constants.arcAmount = s.arcAmount;
            constants.arcSize = s.arcSize;
            constants.recolorMode = static_cast<float>(std::clamp(s.recolorMode, 0, 3));
            constants.hueShift = s.hueShift * 3.14159265f / 180.0f;
            for (int i = 0; i < 3; ++i)
                constants.recolor[i] = std::max(s.recolor[i], 0.0f);
            const std::size_t objectCount =
                std::min(s.objects.size() / Components::LensFlare::ObjectFloats, Components::LensFlare::MaxObjects);
            constants.objectCount = static_cast<float>(objectCount);
            // the lights followed: their brightness eased by 1 - e^(-dt / 60 ms) for the film's time since the last frame
            // (the wall's while it stands still); at once after a jump or the first time
            if (autoLights)
            {
                const auto tick = Components::Playback::GetTimelineTick();
                const auto now = GetTickCount64();
                float seconds;
                bool jumped = !flareTrackedValid;
                if (tick != flareTrackedTick)
                {
                    const auto delta = static_cast<std::int64_t>(tick) - static_cast<std::int64_t>(flareTrackedTick);
                    jumped = jumped || delta < 0 || delta > 500;
                    seconds = static_cast<float>(delta) / 1000.0f;
                }
                else
                {
                    seconds = static_cast<float>(std::min<std::uint64_t>(now - flareTrackedTime, 100)) / 1000.0f;
                }
                flareTrackedTick = tick;
                flareTrackedTime = now;
                // (only a light's brightness is eased, over about 60 ms: where it is follows it at once)
                constexpr float FADE_SECONDS = 0.06f;
                constants.follow = jumped ? 1.0f : 1.0f - std::exp(-std::max(seconds, 0.0f) / FADE_SECONDS);
                constants.matchRadius = std::max(0.15f, s.autoSeparation);
            }
            else
            {
                flareTrackedValid = false;
            }
            // (Auto's search reads the frame as it is, before the flares)
            if (autoLights)
            {
                ID3D11Texture2D* backBuffer = nullptr;
                if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                    return;
                const bool copied = CopyFrameForBlur(backBuffer);
                backBuffer->Release();
                if (!copied)
                    return;
            }
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(flareConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return;
            std::memcpy(mapped.pData, &constants, sizeof(constants));
            context->Unmap(flareConstants, 0);
            if (objectCount > 0)
            {
                D3D11_MAPPED_SUBRESOURCE objectsMapped{};
                if (FAILED(context->Map(flareObjects, 0, D3D11_MAP_WRITE_DISCARD, 0, &objectsMapped)))
                    return;
                std::memcpy(objectsMapped.pData, s.objects.data(),
                            objectCount * Components::LensFlare::ObjectFloats * sizeof(float));
                context->Unmap(flareObjects, 0);
            }

            ContextState state;
            state.Save();
            context->RSSetState(blurRasterizer);
            context->OMSetDepthStencilState(blurDepthState, 0);
            const float factor[4]{};
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(flareVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            ID3D11SamplerState* flareSamplers[2] = {pointSampler, blurSampler};
            context->PSSetSamplers(0, 2, flareSamplers);
            context->PSSetConstantBuffers(0, 1, &flareConstants);
            ID3D11Buffer* objectsBuffer = objectCount > 0 ? flareObjects : nullptr;
            context->PSSetConstantBuffers(1, 1, &objectsBuffer);
            std::array<ID3D11ShaderResourceView*, 4> unbound{};

            // Auto: the bright cells, then the lights among them
            if (autoLights)
            {
                SetOpaqueBlending(nullptr, nullptr);
                context->OMSetBlendState(opaqueBlendState, factor, 0xFFFFFFFF);
                D3D11_VIEWPORT gridViewport{0.0f, 0.0f, static_cast<float>(FLARE_GRID_WIDTH),
                                            static_cast<float>(FLARE_GRID_HEIGHT), 0.0f, 1.0f};
                context->RSSetViewports(1, &gridViewport);
                context->OMSetRenderTargets(1, &flareGridTarget, nullptr);
                ID3D11ShaderResourceView* detectViews[3] = {nullptr, nullptr, blurFrameView};
                context->PSSetShaderResources(0, 3, detectViews);
                context->PSSetShader(flareDetectShader, nullptr, 0);
                context->Draw(3, 0);
                context->PSSetShaderResources(0, 4, unbound.data());

                D3D11_VIEWPORT lightsViewport{0.0f, 0.0f, constants.autoLights, 1.0f, 0.0f, 1.0f};
                context->RSSetViewports(1, &lightsViewport);
                context->OMSetRenderTargets(1, &flareLightsTarget, nullptr);
                ID3D11ShaderResourceView* pickViews[4] = {nullptr, nullptr, blurFrameView, flareGridView};
                context->PSSetShaderResources(0, 4, pickViews);
                context->PSSetShader(flarePickShader, nullptr, 0);
                context->Draw(3, 0);
                context->PSSetShaderResources(0, 4, unbound.data());

                // the lights followed: the last frame's (none the first time) eased towards those found
                const int next = 1 - flareTrackedCurrent;
                if (!flareTrackedValid)
                {
                    const float zero[4]{};
                    context->ClearRenderTargetView(flareTrackedTargets[flareTrackedCurrent], zero);
                }
                context->OMSetRenderTargets(1, &flareTrackedTargets[next], nullptr);
                ID3D11ShaderResourceView* trackViews[4] = {nullptr, flareTrackedViews[flareTrackedCurrent], nullptr,
                                                           flareLightsView};
                context->PSSetShaderResources(0, 4, trackViews);
                context->PSSetShader(flareTrackShader, nullptr, 0);
                context->Draw(3, 0);
                context->PSSetShaderResources(0, 4, unbound.data());
                flareTrackedCurrent = next;
                flareTrackedValid = true;
            }

            D3D11_VIEWPORT viewport{0.0f, 0.0f, width, height, 0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->OMSetBlendState(flareBlend, factor, 0xFFFFFFFF);
            context->OMSetRenderTargets(1, &backBufferView, nullptr);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(flareVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetShader(flarePixelShader, nullptr, 0);
            ID3D11ShaderResourceView* flareViews[2] = {depthView,
                                                       autoLights ? flareTrackedViews[flareTrackedCurrent] : nullptr};
            context->PSSetShaderResources(0, 2, flareViews);
            context->Draw(3, 0);
            context->PSSetShaderResources(0, 4, unbound.data());
            // The log, every 2 seconds, of what hides the light: where it is, whether Hide behind things is on and what
            // the depth is, and (with the flare's own shader, one pixel of it) how much of the light that finds in the
            // open
            if (GetTickCount64() - flareProbeAt >= 2000 && !flareProbePending)
            {
                flareProbeAt = GetTickCount64();
                using Source = Components::LensFlare::Source;
                const bool automatic = s.source == Source::Auto;
                const std::string where =
                    automatic ? std::format("the brightest lights of the picture, up to {}", s.autoLights)
                              : std::format("{} at ({:.3f} {:.3f}), {}", s.source == Source::Sun ? "the sun" : "a spot",
                                            constants.light[0], constants.light[1],
                                            frame->lightDepth >= 900000.0f
                                                ? std::string("far")
                                                : std::format("{:.0f} units away", frame->lightDepth));
                const char* hide = automatic         ? "doesn't apply (the lights are found on the picture)"
                                   : !s.hideBehind   ? "off"
                                   : depthView       ? "on"
                                                     : "on, but there's no depth to tell by";
                flareProbeNear = constants.zNear;
                flareProbeReversed = constants.depthMode > 1.5f;
                flareProbeLine = std::format(
                    "Lens flare: {}; hide behind things {}; the depth: {} (mode {}, near plane {:.2f}); the picture {:.0f}x{:.0f}",
                    where, hide, FlareDepthKind(frame->depth, depthView), depthMode, constants.zNear, width, height);
                if (hideBehindAsked && depthView && flareProbeShader && flareProbeStaging)
                    DrawFlareProbe(depthView);
                else
                    LOG_DEBUG("{}", flareProbeLine);
            }
            ID3D11Buffer* noBuffer = nullptr;
            context->PSSetConstantBuffers(1, 1, &noBuffer);
            state.Restore();
        }

        constexpr char SHUTTER_SHADER[] = R"(
cbuffer Shutter : register(b0)
{
    float4 weights[4];  // out: the ring's frames' weights, the newest first (summing to 1)
};
Texture2D frames[16] : register(t0);
SamplerState pointSampler : register(s0);
struct VS_OUTPUT { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
VS_OUTPUT vs(uint id : SV_VertexID)
{
    VS_OUTPUT output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}
// the frame in linear light, to blend in
float4 shutterIn(VS_OUTPUT input) : SV_Target
{
    return float4(pow(max(frames[0].SampleLevel(pointSampler, input.uv, 0).rgb, 0.0f), 2.2f), 1.0f);
}
// a copy (the accumulation into the ring)
float4 shutterCopy(VS_OUTPUT input) : SV_Target
{
    return frames[0].SampleLevel(pointSampler, input.uv, 0);
}
// the weighted frames, back from linear light
float4 shutterOut(VS_OUTPUT input) : SV_Target
{
    float3 color = 0.0f;
    [unroll] for (int i = 0; i < 16; ++i)
    {
        float weight = weights[i / 4][i % 4];
        if (weight > 0.0f)
            color += frames[i].SampleLevel(pointSampler, input.uv, 0).rgb * weight;
    }
    return float4(pow(max(color, 0.0f), 1.0f / 2.2f), 1.0f);
}
)";

        bool MakeShutter()
        {
            if (std::exchange(shutterTried, true))
                return shutterOutShader != nullptr;
            const auto compile = [](const char* entry, const char* target, ID3DBlob*& code) {
                ID3DBlob* errors = nullptr;
                const auto result = GuardedCompile(SHUTTER_SHADER, sizeof(SHUTTER_SHADER) - 1, "Shutter", nullptr, nullptr,
                                                    entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
                if (FAILED(result))
                    LOG_ERROR("Couldn't compile the shutter's {} ({})", entry,
                              errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
                SafeRelease(errors);
                return SUCCEEDED(result);
            };
            ID3DBlob* vertexCode = nullptr;
            ID3DBlob* inCode = nullptr;
            ID3DBlob* copyCode = nullptr;
            ID3DBlob* outCode = nullptr;
            bool made = compile("vs", "vs_4_0", vertexCode) && compile("shutterIn", "ps_4_0", inCode) &&
                        compile("shutterCopy", "ps_4_0", copyCode) && compile("shutterOut", "ps_4_0", outCode);
            made = made && SUCCEEDED(device->CreateVertexShader(vertexCode->GetBufferPointer(),
                                                                vertexCode->GetBufferSize(), nullptr,
                                                                &shutterVertexShader));
            made = made && SUCCEEDED(device->CreatePixelShader(inCode->GetBufferPointer(), inCode->GetBufferSize(),
                                                               nullptr, &shutterInShader));
            made = made && SUCCEEDED(device->CreatePixelShader(copyCode->GetBufferPointer(), copyCode->GetBufferSize(),
                                                               nullptr, &shutterCopyShader));
            made = made && SUCCEEDED(device->CreatePixelShader(outCode->GetBufferPointer(), outCode->GetBufferSize(),
                                                               nullptr, &shutterOutShader));
            SafeRelease(vertexCode);
            SafeRelease(inCode);
            SafeRelease(copyCode);
            SafeRelease(outCode);

            D3D11_BUFFER_DESC constantsDesc{};
            constantsDesc.ByteWidth = sizeof(float) * 16;
            constantsDesc.Usage = D3D11_USAGE_DYNAMIC;
            constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            constantsDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            made = made && SUCCEEDED(device->CreateBuffer(&constantsDesc, nullptr, &shutterConstants));

            D3D11_BLEND_DESC blendDesc{};
            blendDesc.RenderTarget[0].BlendEnable = TRUE;
            blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_BLEND_FACTOR;
            blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_INV_BLEND_FACTOR;
            blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
            blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
            blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
            blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
            blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            made = made && SUCCEEDED(device->CreateBlendState(&blendDesc, &shutterBlend));

            if (!made)
            {
                LOG_ERROR("Couldn't make the shutter; motion blur isn't drawn");
                ReleaseShutter();
                shutterTried = true;
            }
            return made;
        }

        bool MakeShutterTarget(ShutterTarget& target, DXGI_FORMAT format)
        {
            if (target.view)
                return true;
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = shutterWidth;
            desc.Height = shutterHeight;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = format;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, &target.texture)) ||
                FAILED(device->CreateRenderTargetView(target.texture, nullptr, &target.target)) ||
                FAILED(device->CreateShaderResourceView(target.texture, nullptr, &target.view)))
            {
                ReleaseShutterTarget(target);
                LOG_ERROR("Couldn't make a {}x{} texture for the shutter", shutterWidth, shutterHeight);
                return false;
            }
            return true;
        }

        // The shutter drawn into the frame's back buffer: while a capture renders its frames, each is blended into the
        // accumulation, and the accumulation (with the frames before it, for a shutter longer than a frame) is what
        // the back buffer shows; in the editor, while the film plays, each frame blended in by how much of the
        // shutter's time it moved on
        void DrawShutter(IDXGISwapChain* swapChain)
        {
            auto& captureManager = Components::CaptureManager::Get();
            const auto& shutter = captureManager.GetCaptureSettings().shutter;
            const auto role = captureManager.GetShutterRole();
            const bool preview = !captureManager.IsCapturing() && shutter.enabled && shutter.preview &&
                                 (Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_Shutter);
            if (!role && !preview)
            {
                shutterPreviewValid = false;
                return;
            }
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            if (!MakeScreenBlur() || !MakeShutter())
                return;

            ID3D11Texture2D* backBuffer = nullptr;
            if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
                return;
            const bool copied = CopyFrameForBlur(backBuffer);
            backBuffer->Release();
            if (!copied)
                return;
            if (shutterWidth != blurFrameDesc.Width || shutterHeight != blurFrameDesc.Height)
            {
                ReleaseShutterTargets();
                shutterWidth = blurFrameDesc.Width;
                shutterHeight = blurFrameDesc.Height;
            }
            if (!MakeShutterTarget(shutterAccumulation, DXGI_FORMAT_R16G16B16A16_FLOAT))
                return;

            // how much of this frame goes into the accumulation, and the frames blended for the picture
            float blend = 1.0f;
            std::array<float, 16> weights{};
            weights[0] = 1.0f;
            std::array<ID3D11ShaderResourceView*, 16> sources{};
            sources[0] = shutterAccumulation.view;
            bool toRing = false;
            if (role)
            {
                // (a capture's first frame starts the ring again)
                if (role->recordedFrame == 0 && role->subframe == 0)
                    shutterRingNext = shutterRingCount = 0;
                blend = 1.0f / static_cast<float>(role->subframe + 1);
                toRing = role->last && role->exposureFrames > 1.0f;
            }
            else
            {
                // the film's time since the last frame, as a part of the shutter's (none while it stands still or
                // jumps: the frame as it is)
                const auto tick = Components::Playback::GetTimelineTick();
                const auto delta = static_cast<std::int64_t>(tick) - static_cast<std::int64_t>(shutterPreviewTick);
                const float exposure = std::max(shutter.seconds * 1000.0f, 1.0f);
                blend = !shutterPreviewValid || delta <= 0 || delta > 500
                            ? 1.0f
                            : std::clamp(static_cast<float>(delta) / exposure, 0.05f, 1.0f);
                shutterPreviewTick = tick;
                shutterPreviewValid = true;
            }

            ContextState state;
            state.Save();
            D3D11_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(shutterWidth), static_cast<float>(shutterHeight),
                                    0.0f, 1.0f};
            context->RSSetViewports(1, &viewport);
            context->RSSetState(blurRasterizer);
            context->OMSetDepthStencilState(blurDepthState, 0);
            context->IASetInputLayout(nullptr);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(shutterVertexShader, nullptr, 0);
            context->GSSetShader(nullptr, nullptr, 0);
            context->HSSetShader(nullptr, nullptr, 0);
            context->DSSetShader(nullptr, nullptr, 0);
            context->PSSetSamplers(0, 1, &pointSampler);
            std::array<ID3D11ShaderResourceView*, 16> none{};

            // the frame blended into the accumulation
            const float factor[4] = {blend, blend, blend, blend};
            context->OMSetBlendState(shutterBlend, factor, 0xFFFFFFFF);
            context->OMSetRenderTargets(1, &shutterAccumulation.target, nullptr);
            context->PSSetShaderResources(0, 1, &blurFrameView);
            context->PSSetShader(shutterInShader, nullptr, 0);
            context->Draw(3, 0);
            context->PSSetShaderResources(0, 16, none.data());

            const float opaque[4]{};
            SetOpaqueBlending(nullptr, nullptr);
            // a recorded frame's average kept in the ring, and the picture blended from the last ones: the newest
            // whole, those before as far as the shutter reaches back, the oldest by the part of it that's left
            if (toRing && MakeShutterTarget(shutterRing[static_cast<std::size_t>(shutterRingNext)],
                                            DXGI_FORMAT_R11G11B10_FLOAT))
            {
                auto& slot = shutterRing[static_cast<std::size_t>(shutterRingNext)];
                context->OMSetBlendState(opaqueBlendState, opaque, 0xFFFFFFFF);
                context->OMSetRenderTargets(1, &slot.target, nullptr);
                context->PSSetShaderResources(0, 1, &shutterAccumulation.view);
                context->PSSetShader(shutterCopyShader, nullptr, 0);
                context->Draw(3, 0);
                context->PSSetShaderResources(0, 16, none.data());
                shutterRingNext = (shutterRingNext + 1) % Components::MAX_SHUTTER_FRAMES;
                shutterRingCount = std::min(shutterRingCount + 1, Components::MAX_SHUTTER_FRAMES);

                const float reach = std::min(role->exposureFrames, static_cast<float>(shutterRingCount));
                float total = 0.0f;
                weights.fill(0.0f);
                for (std::int32_t i = 0; i < shutterRingCount && static_cast<float>(i) < reach; ++i)
                {
                    const auto index = (shutterRingNext - 1 - i + Components::MAX_SHUTTER_FRAMES) %
                                       Components::MAX_SHUTTER_FRAMES;
                    sources[static_cast<std::size_t>(i)] = shutterRing[static_cast<std::size_t>(index)].view;
                    weights[static_cast<std::size_t>(i)] = std::min(reach - static_cast<float>(i), 1.0f);
                    total += weights[static_cast<std::size_t>(i)];
                }
                for (auto& weight : weights)
                    weight /= std::max(total, 0.0001f);
            }

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(context->Map(shutterConstants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            {
                std::memcpy(mapped.pData, weights.data(), sizeof(float) * weights.size());
                context->Unmap(shutterConstants, 0);
                context->OMSetBlendState(opaqueBlendState, opaque, 0xFFFFFFFF);
                context->OMSetRenderTargets(1, &backBufferView, nullptr);
                context->PSSetConstantBuffers(0, 1, &shutterConstants);
                context->PSSetShaderResources(0, 16, sources.data());
                context->PSSetShader(shutterOutShader, nullptr, 0);
                context->Draw(3, 0);
                context->PSSetShaderResources(0, 16, none.data());
            }
            state.Restore();
        }

        void DrawExternalProps(IDXGISwapChain* swapChain)
        {
            using namespace Components;
            if (!ExternalPropRenderer::HasInstances())
                return;
            const auto flags = Rendering::GetRenderingFlags();
            if (flags == Types::RenderingFlags_DrawWorld || flags == Types::RenderingFlags_Nothing ||
                (flags == Types::RenderingFlags_DrawPlayers && !(Rendering::GetGreenScreenKeeps() & Rendering::GreenScreen_Props)))
                return;
            if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto view = Tracking::GetView();
            if (!view || (!backBufferView && !CreateBackBufferView(swapChain)))
                return;
            const auto [where, nearPlane] = LensFlare::GetDepthBuffer();
            externalWorldDepth = where ? *where : nullptr;
            // T6 uses reversed Z. The normal depth probe can subsequently confirm the direction
            // or detect a different mode. A multisample source may have no probe result yet.
            if (externalWorldDepth && !hardwareDirectionKnown)
                depthMode = 2;
            externalFrameDepth = ExternalPropRenderer::Draw(device, context, backBufferView, externalWorldDepth,
                {view->position, view->axis, view->tanHalfFovX, view->tanHalfFovY, nearPlane, depthMode == 2});
        }

        // The frame's work, in turn: the UI made the first time, the game told of the frame, the frame captured (before
        // the UI is drawn over it, as D3D9's EndScene does: the frame prepared last time is the one in the back buffer
        // now), and the UI drawn
        // The mod's own effects over the frame: the blurs, the flare, the dirt, the lens, the shutter and a stream's
        // pass. Before ReShade's effects, or after them (Preferences: an effect of ReShade's that reads the depth, as
        // its ambient occlusion does, draws sharp shadows over a picture the lens has blurred otherwise).
        bool effectsPending = false;  // put off till ReShade's effects have drawn this frame
        void DrawEffects(IDXGISwapChain* swapChain)
        {
            effectsPending = false;
            frameSwapChain = swapChain;
            externalFrameDepth = externalWorldDepth = nullptr;
            Components::ExternalPropRenderer::NewFrame();
            if (!UI::UIManager::Get().IsInitialized())
                UI::UIManager::Get().Initialize(nullptr, gameWindow.load());
            capturedThisFrame = false;
            try
            {
                if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
                    ProbeRequestedDepth();
                DrawExternalProps(swapChain);
                // (the game's own sun flare's check, with the props in the depth)
                UpdateGameSunProbe(swapChain);
                // (the image planes first, as parts of the scene: the lens and the rest work on the picture with them)
                DrawImagePlanes(swapChain);
                DrawParticles(swapChain);
                // (the Retro look's big pixels: the lens and the rest work on that picture)
                DrawRetro(swapChain);
                // (the flare first when the depth of field blurs it too)
                const bool flareBlurred = Components::LensFlare::GetSettings().blurredByDepthOfField;
                // (the editor's own Lens Flare and Lens Dirt are drawn with the ray tracing on too: they have their own
                // switches in the Camera tab. The clean picture only takes the game's own flares and glare off)
                if (flareBlurred)
                    DrawLensFlare(swapChain);
                DrawScreenBlur(swapChain);
                if (!flareBlurred)
                    DrawLensFlare(swapChain);
                DrawScreenBlur(swapChain, true);
                DrawLensRain(swapChain);
                DrawLensDirt(swapChain);
                DrawLens(swapChain);
                DrawShutter(swapChain);
                DrawStreamPass(swapChain);
#ifdef IRIS_RT
                CaptureLightingLabFrame();
#endif
            }
            catch (const std::exception& e)
            {
                LogDrawFailure("Drawing the scene effects", e.what());
            }
            catch (...)
            {
                // (not one of C++'s: a fault in the drawing, or in what it called. It isn't left to end the game; the
                // frame's other drawing goes on)
                LogDrawFailure("Drawing the scene effects", Faults::DescribeLast());
            }
            externalFrameDepth = externalWorldDepth = nullptr;
        }

        void BeginFrame(IDXGISwapChain* swapChain, bool beforeReShade = false)
        {
            frameSwapChain = swapChain;
            if (!UI::UIManager::Get().IsInitialized())
                UI::UIManager::Get().Initialize(nullptr, gameWindow.load());
            capturedThisFrame = false;
            try
            {
                // (the layer for the stream of the effects alone, empty for this frame's)
                PrepareEffectsLayer(swapChain);
#ifdef IRIS_RT
                PollLightingLabRequest();
#endif
                if (Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo)
                    ProbeRequestedDepth();
                DrawSky(swapChain);
#ifdef IRIS_RT
                try { DrawLightingLab(swapChain); }
                catch (const std::bad_alloc&) { RtSwitchOff("the game ran out of memory"); }   // (not every frame again: it is a 32-bit game)
                DrawLabFilmtweaks(swapChain);   // (the Filmtweaks over the traced picture: the game's grade, which has them, is put aside for it)
#endif
                DrawOcclusion(swapChain);
                DrawShine(swapChain);
                DrawVolumetrics(swapChain);
                DrawWeather(swapChain);
            }
            catch (const std::exception& e)
            {
                LogDrawFailure("Drawing the sky, the occlusion, the shine, the volumetric light or the weather",
                               e.what());
            }
            catch (...)
            {
                LogDrawFailure("Drawing the sky, the occlusion, the shine, the volumetric light or the weather",
                               Faults::DescribeLast());
            }
            // (after ReShade's effects only while it draws them: its stage after them doesn't come otherwise)
            effectsPending = beforeReShade && PreferencesConfiguration::Get().effectsAfterReShade &&
                             ReShade::IsDrawingEffects();
            if (!effectsPending)
                DrawEffects(swapChain);
        }

        void CaptureThisFrame()
        {
            if (std::exchange(capturedThisFrame, true))
                return;
            auto& capture = Components::CaptureManager::Get();
            if (capture.IsCapturing())
            {
                if (capture.IsFramePrepared())
                    capture.CaptureFrame();
                capture.PrepareFrame();
            }
        }

        void DrawUI(IDXGISwapChain* swapChain)
        {
            if (!backBufferView && !CreateBackBufferView(swapChain))
                return;
            // the game's targets back as they were after the UI, which ImGui's backend doesn't do itself
            ID3D11RenderTargetView* gameTargets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
            ID3D11DepthStencilView* gameDepth = nullptr;
            context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, gameTargets, &gameDepth);

            context->OMSetRenderTargets(1, &backBufferView, nullptr);
            UI::UIManager::Get().RunImGuiFrame();

            context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, gameTargets, gameDepth);
            for (auto& target : gameTargets)
                SafeRelease(target);
            SafeRelease(gameDepth);
        }

        // With ReShade the frame's work goes in its present: the frame taken before its effects; captured after them
        // (or after its overlay when they didn't draw: off or loading), so a recording has them; the UI after its
        // overlay, over everything and without them
        void OnReShadeStage(ReShade::PresentStage stage, void* swapChain)
        {
            if (unloadRequested)
                return;
            try
            {
                switch (stage)
                {
                    case ReShade::PresentStage::BeforeEffects:
                    {
                        // (from here to the end of its present, what is drawn is the editor's and ReShade's)
                        retroOwnDrawing = true;
                        const auto chain = static_cast<IDXGISwapChain*>(swapChain);
                        if (!chain || !Adopt(chain))
                        {
                            frameSwapChain = nullptr;
                            ReShade::SetDepthTexture(nullptr);
                            return;
                        }
                        reshadeFrameAt = GetTickCount64();
                        BeginFrame(chain, true);
                        // (the frame's ReShade values, after the UI's changes and before it draws its effects)
                        ReShade::BeforePresent();
                        // (and the depth its effects read, when the game's is one it can't)
                        GiveReShadeDepth();
                        // (a stream recorded without ReShade's effects, and those that are a picture of the
                        // editor's own, its depth and such: captured before them, with the editor's own drawn)
                        if (auto& capture = Components::CaptureManager::Get();
                            capture.IsCapturing() && capture.MultiPassEnabled())
                        {
                            const auto& pass = capture.GetCurrentPass();
                            if (pass.type != Components::PassType::Default || !pass.useReshade)
                            {
                                if (std::exchange(effectsPending, false))
                                    DrawEffects(chain);
                                CaptureThisFrame();
                            }
                        }
                        break;
                    }
                    case ReShade::PresentStage::AfterEffects:
                        // (its effects have read the depth: none is kept past them)
                        ReShade::SetDepthTexture(nullptr);
                        if (frameSwapChain)
                        {
                            if (effectsPending)
                                DrawEffects(frameSwapChain);
                            CaptureThisFrame();
                        }
                        break;
                    case ReShade::PresentStage::AfterOverlay:
                        ReShade::SetDepthTexture(nullptr);
                        if (!frameSwapChain)
                            return;
                        // (its effects didn't draw after all: the mod's now, late for a frame)
                        if (effectsPending)
                            DrawEffects(frameSwapChain);
                        CaptureThisFrame();
                        DrawUI(frameSwapChain);
                        frameSwapChain = nullptr;
                        retroOwnDrawing = false;
                        break;
                }
            }
            catch (const std::exception& e)
            {
                LogDrawFailure("Drawing the UI over the D3D11 frame in ReShade's present", e.what());
                frameSwapChain = nullptr;
            }
            catch (...)
            {
                LogDrawFailure("Drawing the UI over the D3D11 frame in ReShade's present", Faults::DescribeLast());
                frameSwapChain = nullptr;
            }
        }

        bool HookInnerPresent();

        HRESULT __stdcall Present_Hook(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags)
        {
            // (what is drawn in the present is the editor's and ReShade's, not the scene: its samplers as they are)
            struct OwnDrawing
            {
                OwnDrawing()
                {
                    retroOwnDrawing = true;
                }
                ~OwnDrawing()
                {
                    retroOwnDrawing = false;
                }
            } ownDrawing;
            if (ReleaseIfUnloading() || (flags & DXGI_PRESENT_TEST))
                return Present(swapChain, syncInterval, flags);
            // With ReShade its present does the frame's work (OnReShadeStage), always: the swap chain this sees is
            // ReShade's, with ReShade's device, and taking turns with the game's own in ReShade's events made the UI
            // start again on the other device each time (and the game froze). Only when its events never come does
            // this do it.
            CheckForReShade();
            if (reshadePresent)
            {
                if (reshadeFrameAt.load() || GetTickCount64() - reshadeFoundAt < RESHADE_EVENTS_WAIT_MS)
                    return Present(swapChain, syncInterval, flags);
                if (!std::exchange(reshadeEventsMissed, true))
                    LOG_WARN("ReShade's present events didn't come: the UI is drawn in Present, under its effects");
            }
            if (!Adopt(swapChain))
                return Present(swapChain, syncInterval, flags);

            // (the last frame's left for DXGI's own Present, which didn't come: drawn here from now on)
            if (std::exchange(frameAwaitsInner, false) && !std::exchange(innerPresentMissed, true))
                LOG_WARN("DXGI's own Present didn't come under the wrapper's: the UI is drawn in Present, under the "
                         "wrapper's effects");

            try
            {
                BeginFrame(swapChain);
                // With a wrapper of the swap chain in front of DXGI's own Present (ReShade without its events), what it
                // draws comes between: the frame's begun here, before its effects, and captured with the UI drawn over
                // it in DXGI's own Present, after them and its menu
                if (!innerPresentMissed && HookInnerPresent())
                {
                    frameAwaitsInner = true;
                    return Present(swapChain, syncInterval, flags);
                }
                CaptureThisFrame();
                DrawUI(swapChain);
            }
            catch (const std::exception& e)
            {
                LogDrawFailure("Drawing the UI over the D3D11 frame", e.what());
            }
            catch (...)
            {
                LogDrawFailure("Drawing the UI over the D3D11 frame", Faults::DescribeLast());
            }
            frameSwapChain = nullptr;
            frameAwaitsInner = false;

            return Present(swapChain, syncInterval, flags);
        }

        // (the game's own, under the wrapper's: of the game's window)
        bool IsOfGameWindow(IDXGISwapChain* swapChain)
        {
            DXGI_SWAP_CHAIN_DESC desc{};
            return SUCCEEDED(swapChain->GetDesc(&desc)) && desc.OutputWindow == gameWindow.load();
        }

        HRESULT __stdcall InnerPresent_Hook(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags)
        {
            if (frameAwaitsInner && !(flags & DXGI_PRESENT_TEST) && !unloadRequested && frameSwapChain &&
                IsOfGameWindow(swapChain))
            {
                frameAwaitsInner = false;
                try
                {
                    CaptureThisFrame();
                    DrawUI(frameSwapChain);
                }
                catch (const std::exception& e)
                {
                    LogDrawFailure("Drawing the UI over the D3D11 frame after the wrapper's effects", e.what());
                }
                catch (...)
                {
                    LogDrawFailure("Drawing the UI over the D3D11 frame after the wrapper's effects",
                                   Faults::DescribeLast());
                }
                frameSwapChain = nullptr;
            }
            return InnerPresent(swapChain, syncInterval, flags);
        }

        // (render thread, in Present_Hook: before the wrapper's Present calls it this frame) hooks DXGI's own Present
        // once; false without one, or when it can't be hooked
        bool HookInnerPresent()
        {
            if (innerPresentHooked)
                return true;
            if (!innerPresentAddress)
                return false;
            try
            {
                HookManager::CreateHook(reinterpret_cast<std::uintptr_t>(innerPresentAddress),
                                        reinterpret_cast<std::uintptr_t>(InnerPresent_Hook),
                                        reinterpret_cast<std::uintptr_t*>(&InnerPresent));
            }
            catch (const std::exception& e)
            {
                LOG_ERROR("Couldn't hook DXGI's own Present ({}): the UI is drawn under the wrapper's effects",
                          e.what());
                innerPresentAddress = nullptr;
                return false;
            }
            innerPresentHooked = true;
            LOG_INFO("The UI is drawn in DXGI's own Present (at {}), after the effects of the wrapper in front of it",
                     innerPresentAddress);
            return true;
        }

        // The back buffers can't be resized while anything holds them
        HRESULT __stdcall ResizeBuffers_Hook(IDXGISwapChain* swapChain, UINT bufferCount, UINT width, UINT height,
                                             DXGI_FORMAT format, UINT flags)
        {
            // (whichever it's called on: with ReShade the game's is ReShade's, and this may be either)
            ReleaseBackBufferView();
            ++resetCount;
            // (ReShade makes its runtime again with the buffers and loads its effects again, at a new size compiled
            // anew: a capture waits for them, see RestartLogic)
            ReShade::OnDeviceReset();
            // (a capture's render size: the window can't be that large, so the buffers are, whatever it asks)
            if (const auto w = overrideWidth.load(), h = overrideHeight.load(); w > 0 && h > 0)
            {
                LOG_DEBUG("The game resizes its buffers to {}x{}: {}x{} instead, for the capture", width, height, w,
                          h);
                width = static_cast<UINT>(w);
                height = static_cast<UINT>(h);
            }
            return ResizeBuffers(swapChain, bufferCount, width, height, format, flags);
        }

        void SetOpaqueBlending(const ImDrawList*, const ImDrawCmd*)
        {
            if (!opaqueBlendState)
            {
                D3D11_BLEND_DESC desc{};
                desc.RenderTarget[0].BlendEnable = FALSE;
                desc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
                if (FAILED(device->CreateBlendState(&desc, &opaqueBlendState)))
                    return;
            }
            context->OMSetBlendState(opaqueBlendState, nullptr, 0xFFFFFFFF);
        }

        // Catmull-Rom in five bilinear taps (the corners' weights are left out), as ImGui's vertex shader passes it
        // the position, colour and uv; opaque
        constexpr char GAME_VIEW_SHADER[] = R"(
Texture2D picture : register(t0);
SamplerState linearSampler : register(s0);
struct PS_INPUT { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };
float4 main(PS_INPUT input) : SV_Target
{
    float width, height;
    picture.GetDimensions(width, height);
    float2 size = float2(width, height);
    float2 position = input.uv * size;
    float2 texel1 = floor(position - 0.5f) + 0.5f;
    float2 f = position - texel1;
    float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
    float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
    float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
    float2 w3 = f * f * (-0.5f + 0.5f * f);
    float2 w12 = w1 + w2;
    float2 uv0 = (texel1 - 1.0f) / size;
    float2 uv3 = (texel1 + 2.0f) / size;
    float2 uv12 = (texel1 + w2 / w12) / size;
    float3 color = picture.SampleLevel(linearSampler, float2(uv0.x, uv12.y), 0).rgb * (w0.x * w12.y)
                 + picture.SampleLevel(linearSampler, float2(uv12.x, uv0.y), 0).rgb * (w12.x * w0.y)
                 + picture.SampleLevel(linearSampler, uv12, 0).rgb * (w12.x * w12.y)
                 + picture.SampleLevel(linearSampler, float2(uv3.x, uv12.y), 0).rgb * (w3.x * w12.y)
                 + picture.SampleLevel(linearSampler, float2(uv12.x, uv3.y), 0).rgb * (w12.x * w3.y);
    float weight = w0.x * w12.y + w12.x * w0.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return float4(saturate(color / weight), 1.0f) * float4(input.col.rgb, 1.0f);
}
)";

        void SetGameViewDrawing(const ImDrawList* drawList, const ImDrawCmd* command)
        {
            SetOpaqueBlending(drawList, command);
            if (!gameViewShaderTried)
            {
                gameViewShaderTried = true;
                ID3DBlob* code = nullptr;
                ID3DBlob* errors = nullptr;
                if (SUCCEEDED(GuardedCompile(GAME_VIEW_SHADER, sizeof(GAME_VIEW_SHADER) - 1, "GameView", nullptr, nullptr,
                                              "main", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)))
                {
                    if (FAILED(device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr,
                                                         &gameViewShader)))
                        LOG_ERROR("Couldn't make the game view's pixel shader; it's drawn bilinear");
                }
                else
                {
                    LOG_ERROR("Couldn't compile the game view's pixel shader ({}); it's drawn bilinear",
                              errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no message");
                }
                SafeRelease(code);
                SafeRelease(errors);
            }
            if (gameViewShader)
                context->PSSetShader(gameViewShader, nullptr, 0);
        }

        // A swap chain of our own for a moment, for the addresses of IDXGISwapChain's functions in dxgi.dll
        bool FindSwapChainFunctions(void*& present, void*& resizeBuffers)
        {
            WNDCLASSEXA windowClass{sizeof(windowClass)};
            windowClass.lpfnWndProc = DefWindowProcA;
            windowClass.hInstance = GetModuleHandleA(nullptr);
            windowClass.lpszClassName = "IrisD3D11Probe";
            RegisterClassExA(&windowClass);
            const HWND window = CreateWindowExA(0, windowClass.lpszClassName, "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                                                nullptr, nullptr, windowClass.hInstance, nullptr);
            if (!window)
                throw std::runtime_error("Couldn't make a window for the D3D11 probe");

            DXGI_SWAP_CHAIN_DESC desc{};
            desc.BufferCount = 1;
            desc.BufferDesc.Width = 64;
            desc.BufferDesc.Height = 64;
            desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.OutputWindow = window;
            desc.SampleDesc.Count = 1;
            desc.Windowed = TRUE;
            desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

            IDXGISwapChain* swapChain = nullptr;
            ID3D11Device* probeDevice = nullptr;
            ID3D11DeviceContext* probeContext = nullptr;
            HRESULT result = E_FAIL;
            for (const auto driverType : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
            {
                result = D3D11CreateDeviceAndSwapChain(nullptr, driverType, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                                       &desc, &swapChain, &probeDevice, nullptr, &probeContext);
                if (SUCCEEDED(result))
                    break;
            }

            if (SUCCEEDED(result))
            {
                const auto vtable = *reinterpret_cast<void***>(swapChain);
                present = vtable[PRESENT_INDEX];
                resizeBuffers = vtable[RESIZE_BUFFERS_INDEX];
            }
            SafeRelease(swapChain);
            SafeRelease(probeContext);
            SafeRelease(probeDevice);
            DestroyWindow(window);
            UnregisterClassA(windowClass.lpszClassName, windowClass.hInstance);

            if (FAILED(result))
                LOG_ERROR("Couldn't make a D3D11 swap chain to find Present ({:#x})", static_cast<std::uint32_t>(result));
            return SUCCEEDED(result);
        }

        // (as UTF-8, which any path is: a narrow string of the code page's can't have every name)
        std::string Utf8(const std::wstring& text)
        {
            if (text.empty())
                return {};
            const auto size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                                  nullptr, nullptr);
            std::string out(static_cast<std::size_t>(std::max(size, 0)), '\0');
            WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr,
                                nullptr);
            return out;
        }

        std::wstring ModuleOf(const void* address)
        {
            HMODULE module = nullptr;
            wchar_t path[MAX_PATH]{};
            constexpr DWORD FLAGS =
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
            if (!GetModuleHandleExW(FLAGS, static_cast<LPCWSTR>(address), &module) ||
                !GetModuleFileNameW(module, path, MAX_PATH))
                return {};
            return path;
        }

        // whether code is Windows' own (a DLL in its folder): DXGI's Present is, a wrapper's in the game's folder isn't
        bool IsWindowsCode(const void* address)
        {
            wchar_t windows[MAX_PATH]{};
            const auto length = GetWindowsDirectoryW(windows, MAX_PATH);
            const auto module = ModuleOf(address);
            if (length == 0 || length >= MAX_PATH || module.size() <= length)
                return false;
            return _wcsnicmp(module.c_str(), windows, length) == 0 && module[length] == L'\\';
        }

        // DXGI's own Present, where the one found above is a wrapper's: a swap chain of a WARP device's for a moment,
        // which ReShade leaves as it is (it wraps neither software devices nor the swap chains of devices it didn't
        // wrap), so its Present is dxgi.dll's. None when it's the same (nothing in front of DXGI's), or isn't
        // dxgi.dll's
        void* FindInnerPresent(void* present)
        {
            WNDCLASSEXA windowClass{sizeof(windowClass)};
            windowClass.lpfnWndProc = DefWindowProcA;
            windowClass.hInstance = GetModuleHandleA(nullptr);
            windowClass.lpszClassName = "IrisD3D11InnerProbe";
            RegisterClassExA(&windowClass);
            const HWND window = CreateWindowExA(0, windowClass.lpszClassName, "", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                                                nullptr, nullptr, windowClass.hInstance, nullptr);
            if (!window)
                return nullptr;

            DXGI_SWAP_CHAIN_DESC desc{};
            desc.BufferCount = 1;
            desc.BufferDesc.Width = 64;
            desc.BufferDesc.Height = 64;
            desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.OutputWindow = window;
            desc.SampleDesc.Count = 1;
            desc.Windowed = TRUE;
            desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

            IDXGISwapChain* swapChain = nullptr;
            ID3D11Device* probeDevice = nullptr;
            ID3D11DeviceContext* probeContext = nullptr;
            void* inner = nullptr;
            if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                                        D3D11_SDK_VERSION, &desc, &swapChain, &probeDevice, nullptr,
                                                        &probeContext)))
                inner = (*reinterpret_cast<void***>(swapChain))[PRESENT_INDEX];
            SafeRelease(swapChain);
            SafeRelease(probeContext);
            SafeRelease(probeDevice);
            DestroyWindow(window);
            UnregisterClassA(windowClass.lpszClassName, windowClass.hInstance);

            if (!inner || inner == present)
                return nullptr;
            const auto outer = ModuleOf(present);
            const auto own = ModuleOf(inner);
            const auto name = std::filesystem::path(own).filename().wstring();
            if (_wcsicmp(name.c_str(), L"dxgi.dll") != 0 || _wcsicmp(own.c_str(), outer.c_str()) == 0)
            {
                LOG_WARN("The swap chain's Present is {}'s, and a software device's isn't dxgi.dll's either ({}): "
                         "nothing's drawn under it",
                         Utf8(outer), Utf8(own));
                return nullptr;
            }
            LOG_INFO("The swap chain's Present is {}'s, in front of DXGI's own ({})", Utf8(outer), Utf8(own));
            return inner;
        }
    }  // namespace

    void Initialize()
    {
        // (what is raised from here on is noted as it is, so a catch (...) in the drawing can say what it caught)
        Faults::InstallRecorder();
        void* present = nullptr;
        void* resizeBuffers = nullptr;
        if (!FindSwapChainFunctions(present, resizeBuffers))
            throw std::runtime_error("Failed to find the D3D11 swap chain's functions");

        // (D3D9::Hook initializes MinHook in a D3D9 game)
        if (const auto status = MH_Initialize(); status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
            throw std::runtime_error("Failed to initialize MinHook");

        HookManager::CreateHook(reinterpret_cast<std::uintptr_t>(present), reinterpret_cast<std::uintptr_t>(Present_Hook),
                                reinterpret_cast<std::uintptr_t*>(&Present));
        HookManager::CreateHook(reinterpret_cast<std::uintptr_t>(resizeBuffers),
                                reinterpret_cast<std::uintptr_t>(ResizeBuffers_Hook),
                                reinterpret_cast<std::uintptr_t*>(&ResizeBuffers));
        LOG_DEBUG("Hooked D3D11 (Present at {}, ResizeBuffers at {})", present, resizeBuffers);
        // (a wrapper's in front of DXGI's, as ReShade's is: DXGI's own, for when its events can't take the frame's
        // work)
        if (!IsWindowsCode(present))
        {
            try
            {
                innerPresentAddress = FindInnerPresent(present);
            }
            catch (const std::exception& e)
            {
                LOG_WARN("Couldn't look for DXGI's own Present: {}", e.what());
            }
        }
    }

    HWND FindWindowHandle()
    {
        return gameWindow.load();
    }

    ID3D11Device* GetDevice()
    {
        return device;
    }

    void* GetModelThumbnail(const std::string& model)
    {
        return ModelThumbnail(model);
    }

    void SetImagePlanes(std::vector<ImagePlane> list)
    {
        std::lock_guard lock(planesMutex);
        planes = std::move(list);
        planesAt = GetTickCount64();
    }

    void SetParticleSystems(std::vector<ParticleSystem> systems)
    {
        std::lock_guard lock(particlesMutex);
        particleList = std::move(systems);
        particlesAt = GetTickCount64();
    }

    void SetRetro(const Retro& retro)
    {
        retroPixelSize = std::clamp(retro.pixelSize, 1, 16);
        retroTextures = retro.blockyTextures ? 1 + std::clamp(retro.textureDetail, 0, 6) : 0;
    }

#ifdef IRIS_RT
    namespace
    {
        std::mutex sceneObjectsMutex;
        std::vector<SceneObject> sceneObjects;
        std::optional<std::vector<SceneObject>> sealedObjects;
        std::vector<EffectLight> effectLights, sealedLights;
        // (nothing is noted while ray tracing is off, or the addon: the game's frames go on as they did)
        bool RtNoting()
        {
            return rtAddonOn.load(std::memory_order_relaxed) && labSettings.enabled && rtSettings.enabled;
        }
    }

    bool RayTracingWanted()
    {
        return RtNoting();
    }

    void SetRayTracingAddon(const std::optional<std::filesystem::path>& folder)
    {
        {
            std::lock_guard lock(rtAddonMutex);
            rtAddonWanted = folder;
        }
        rtAddonChanged.store(true);
    }

    bool RayTracingAddonActive()
    {
        // (still active while it is being switched off: its helper program is closed then)
        return rtAddonOn.load() || rtAddonClosing.load();
    }

    void DrawRayTracingPanels()
    {
        if (!rtAddonOn.load())
            return;
        DrawLightingLabControls();
        DrawLedScreenEditor();
        DrawMapMaterialEditor();
        DrawActorMaterialEditor();
    }

    void NoteEffectLight(const EffectLight& light)
    {
        if (!RtNoting())
            return;
        std::lock_guard lock(sceneObjectsMutex);
        if (effectLights.size() < 64)
            effectLights.push_back(light);
    }

    std::vector<EffectLight> GetEffectLights()
    {
        std::lock_guard lock(sceneObjectsMutex);
        return sealedLights;
    }

    bool PlayerViewGuns()
    {
        return rtAddonOn.load(std::memory_order_relaxed) && rtSettings.playerViewGuns;
    }

    bool RtHidesGameFlares()
    {
        return rtGameFlaresHidden;
    }

    RtSkySun GetRtSkySun()
    {
        RtSkySun sun;
        // (fresh: the picture uploads its lighting every frame it is drawn; a stale one means ray tracing has stopped)
        const auto at = rtSkySunState.at.load(std::memory_order_acquire);
        if (!at || GetTickCount64() - at > 500 || !rtAddonOn.load(std::memory_order_relaxed))
            return sun;
        sun.replaced = true;
        sun.visible = rtSkySunState.visible.load(std::memory_order_relaxed);
        sun.direction = glm::vec3(rtSkySunState.x.load(std::memory_order_relaxed), rtSkySunState.y.load(std::memory_order_relaxed),
                                  rtSkySunState.z.load(std::memory_order_relaxed));
        return sun;
    }

    void NoteSceneObject(const void* object, int kind, int entity, std::span<const SceneOverrides::Override> overrides)
    {
        if (!RtNoting())
            return;
        std::lock_guard lock(sceneObjectsMutex);
        const auto known = std::find_if(sceneObjects.begin(), sceneObjects.end(), [object](const SceneObject& o) { return !o.rigid && o.object == object; });
        if (known != sceneObjects.end())
        {
            // (an object handed over twice in a frame: the camo is kept from whichever call had it)
            if (known->overrides.empty() && !overrides.empty())
                known->overrides.assign(overrides.begin(), overrides.end());
            return;
        }
        if (sceneObjects.size() >= 512)
            return;
        sceneObjects.push_back({object, kind, entity, {}, {}, {}, {overrides.begin(), overrides.end()}});
    }

    void NoteRigidSceneModel(const void* model, const RigidScenePlacement& placement)
    {
        if (!RtNoting())
            return;
        std::lock_guard lock(sceneObjectsMutex);
        if (sceneObjects.size() >= 512)
            return;
        const auto same = [&](const SceneObject& noted) {
            return noted.object == model && noted.rigid && noted.rigid->origin == placement.origin &&
                   noted.rigid->rotation == placement.rotation && noted.rigid->scale == placement.scale;
        };
        if (std::none_of(sceneObjects.begin(), sceneObjects.end(), same))
            sceneObjects.push_back({model, 0, -1, placement, {}, {}, {}});
    }

    void SealSceneObjects()
    {
        if (!RtNoting())
            return;
        std::lock_guard lock(sceneObjectsMutex);
        sealedLights = std::move(effectLights);
        effectLights.clear();
        for (auto& noted : sceneObjects)
        {
            if (noted.rigid)
                continue;
            const auto* object = static_cast<const std::uint8_t*>(noted.object);
            if (IsBadReadPtr(object, 0x7c))
                continue;
            noted.header.assign(object, object + 0x7c);
            const std::size_t bytes = noted.header[10] * 32u;
            std::uint32_t address = 0;
            std::memcpy(&address, noted.header.data() + 0x54, 4);
            const auto* poses = reinterpret_cast<const std::uint8_t*>(static_cast<std::uintptr_t>(address));
            if (bytes && poses && !IsBadReadPtr(poses, bytes))
                noted.poses.assign(poses, poses + bytes);
        }
        sealedObjects = std::move(sceneObjects);
        sceneObjects.clear();
    }

    std::optional<std::vector<SceneObject>> TakeSceneObjects()
    {
        std::lock_guard lock(sceneObjectsMutex);
        return std::exchange(sealedObjects, std::nullopt);
    }

    bool ShouldSuppressNativeLights()
    {
        return labSuppressesNativeLights.load(std::memory_order_relaxed);
    }

    bool RayTracingOwnsCustomLights()
    {
        return labOwnsCustomLights.load(std::memory_order_relaxed);
    }

    void SetLabLights(std::span<const LabLight> lights)
    {
        std::lock_guard lock(labMutex);
        labLights.assign(lights.begin(), lights.begin() + std::min<std::size_t>(lights.size(), 8));
    }

    void SetLabGeometry(std::shared_ptr<const LabGeometry> geometry)
    {
        std::lock_guard lock(labMutex);
        if (geometry != labGeometry)
            labOwnsFilmGrade.store(false);
        labGeometry=std::move(geometry);
    }

    bool ShouldBypassNativeFilmGrade()
    {
        return labOwnsFilmGrade.load();
    }

    void SetLabFilmtweaks(const float* values)
    {
        std::lock_guard lock(labFilmtweaksMutex);
        labFilmtweaksOn = values != nullptr;
        if (values)
            std::memcpy(labFilmtweaksRows, values, sizeof(labFilmtweaksRows));
        labFilmtweaksAt = GetTickCount64();
    }

    bool IsLedScreenPicking() { return rtLedPicking; }
    void CancelLedScreenPicking() { CancelRtLedPicking(); }
    void PickLedScreen(float u, float v) { SelectRtLedFromView({u, v}); }
    void DrawLedScreenEditor() { DrawRtLedEditor(rtOpenEditor == RtSurfaceEditor::Screen); }
    bool IsMapMaterialPicking() { return rtWorldPicking; }
    void CancelMapMaterialPicking() { rtWorldPicking = false; }
    void PickMapMaterial(float u, float v) { SelectRtWorldMaterial({u, v}); }
    void DrawMapMaterialEditor() { DrawRtWorldMaterialEditor(rtOpenEditor == RtSurfaceEditor::Map); }
    bool IsActorPicking() { return rtActorPicking; }
    void CancelActorPicking() { rtActorPicking = false; rtActorMessage.clear(); }
    void PickActorPart(float u, float v) { RtActorPickFromView({u, v}); }
    void DrawActorMaterialEditor() { DrawRtActorEditor(rtOpenEditor == RtSurfaceEditor::Actor); rtOpenEditor = RtSurfaceEditor::None; }

    bool IsSurfacePicking() { return rtSurfacePicking; }
    void CancelSurfacePicking() { rtSurfacePicking = false; rtSurfaceMessage.clear(); }
    void PickSurface(float u, float v) { SelectRtSurface({u, v}); }

    void DrawSurfaceSelection(float x, float y, float width, float height)
    {
        const auto now = GetTickCount64();
        if (now < rtScreenPreviewUntil && rtLedSelected) {
            auto* draw = ImGui::GetWindowDrawList();
            draw->PushClipRect({x, y}, {x + width, y + height}, true);
            const auto line = [&](glm::vec3 a, glm::vec3 b) {
                const auto p = GFX::WorldToScreen(a), q = GFX::WorldToScreen(b);
                if (p && q) draw->AddLine({p->x,p->y}, {q->x,q->y}, IM_COL32(255,190,64,220), 2.f);
            };
            const auto& panel = *rtLedSelected;
            if (panel.curve.size() >= 2) {
                for (std::size_t i = 1; i < panel.curve.size(); ++i) {
                    const auto a = panel.curve[i-1], b = panel.curve[i];
                    line({a.x,a.y,panel.top}, {b.x,b.y,panel.top});
                    line({a.x,a.y,panel.bottom}, {b.x,b.y,panel.bottom});
                }
                for (const auto p : {panel.curve.front(), panel.curve.back()})
                    line({p.x,p.y,panel.top}, {p.x,p.y,panel.bottom});
            } else {
                const auto toPlane = glm::transpose(glm::mat3(glm::vec3(panel.u), glm::vec3(panel.v), panel.normal));
                if (std::abs(glm::determinant(toPlane)) > 1e-10f) {
                    const auto fromPlane = glm::inverse(toPlane);
                    const float height = glm::dot(panel.center, panel.normal);
                    const auto corner = [&](float u, float v) { return fromPlane * glm::vec3(u-panel.u.w,v-panel.v.w,height); };
                    line(corner(0,0),corner(1,0)); line(corner(1,0),corner(1,1));
                    line(corner(1,1),corner(0,1)); line(corner(0,1),corner(0,0));
                }
            }
            draw->PopClipRect();
        }
        if (now > rtSurfaceMarkedUntil) return;
        const auto mesh = rtWorldPickedMesh.lock();
        if (!mesh) return;
        { std::lock_guard lock(labMutex); if (mesh != labGeometry) return; }
        const auto& part = mesh->materialRanges[rtWorldPickedRange];
        auto* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect({x, y}, {x + width, y + height}, true);
        const auto end = std::min<std::size_t>(mesh->triangles.size(), part.first + std::min(part.count, 3072u));
        for (std::size_t i = part.first; i + 2 < end; i += 3) {
            const auto a = GFX::WorldToScreen(mesh->triangles[i]);
            const auto b = GFX::WorldToScreen(mesh->triangles[i + 1]);
            const auto c = GFX::WorldToScreen(mesh->triangles[i + 2]);
            if (a && b && c) draw->AddTriangle({a->x,a->y}, {b->x,b->y}, {c->x,c->y}, IM_COL32(255,190,64,180), 1.0f);
        }
        draw->PopClipRect();
    }

    void DrawLightingLabControls()
    {
        DrawRtSceneControls();
        if (ImGui::Button(rtSurfacePicking ? "Cancel surface picking" : "Pick surface")) {
            rtSurfacePicking = !rtSurfacePicking;
            rtSurfaceMessage.clear();
            if (rtSurfacePicking) {
                CancelRtLedPicking();
                rtWorldPicking = false;
                rtActorPicking = false;
            }
        }
        if (rtSurfacePicking) ImGui::TextWrapped("Click a visible map part, character, weapon, or screen. Esc cancels.");
        if (!rtSurfaceMessage.empty()) ImGui::TextWrapped("%s", rtSurfaceMessage.c_str());
        if (!ImGui::TreeNode("Legacy Lighting Lab")) return;
        ImGui::Checkbox("Enable legacy lighting controls", &labSettings.enabled);
        ImGui::TextWrapped("Compatibility controls for the original fog, shadow maps, and SSR.");
        ImGui::Checkbox("Two test spotlights (orange / blue)", &labSettings.fixtures);
        ImGui::Checkbox("Custom world shadows", &labSettings.shadows);
        ImGui::Checkbox("Depth diagnostic", &labSettings.diagnostic);
        ImGui::Checkbox("Light 1 shadow-map diagnostic", &labSettings.shadowDiagnostic);
        ImGui::Combo("Depth interpretation", &labSettings.depthSource, "Linear distance\0Normal Z\0Reversed Z\0");
        ImGui::SetItemTooltip("How the game's depth buffer is read. Black Ops 2 uses Reversed Z; the other two are for other games.");
        // (v725) The fog. These sliders only ever fed the old composite below, which is not what is on screen while ray tracing draws
        // the picture: the picture's fog is the ray tracer's own volumetric fog (Atmosphere > Volumetric fog). So with ray tracing
        // drawing, the same sliders set that fog, the one thing on screen they can change.
        const bool tracedFog = labSettings.enabled && rtSettings.enabled && RtLitView(rtSettings.debugView);
        if (tracedFog) {
            auto& r = rtSettings;
            bool changed = false;
            ImGui::TextWrapped("Ray tracing is drawing the picture, so these set the ray-traced fog: the same settings as Atmosphere > Volumetric fog above.");
            if (!rtHelperActive) ImGui::TextDisabled("The DXR helper draws that fog and is not running right now.");
            changed |= ImGui::Checkbox("Fog on", &r.fogEnabled);
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset fog")) {
                // (v726) every fog setting back to what the ray tracer starts with: a fog pushed far enough to white the picture out is undone in one click
                const RtSettings fresh{};
                r.fogEnabled = fresh.fogEnabled; r.fogDensity = fresh.fogDensity; r.fogBrightness = fresh.fogBrightness;
                r.fogDistance = fresh.fogDistance; r.fogAnisotropy = fresh.fogAnisotropy;
                for (int i = 0; i < 3; ++i) r.fogColor[i] = fresh.fogColor[i];
                r.fogSunAmount = fresh.fogSunAmount; r.fogSun = fresh.fogSun; r.fogLamps = fresh.fogLamps; r.fogLights = fresh.fogLights; r.fogAmbient = fresh.fogAmbient;   // (v731: the sun shafts slider in Atmosphere too: it lights the fog now)
                r.fogHeight = fresh.fogHeight; r.fogFalloff = fresh.fogFalloff;
                r.fogNoise = fresh.fogNoise; r.fogNoiseSize = fresh.fogNoiseSize; r.fogWind = fresh.fogWind; r.fogSky = fresh.fogSky;
                changed = true;
            }
            ImGui::SetItemTooltip("Puts every fog setting back to what the ray tracer starts with, here and in Atmosphere > Volumetric fog.");
            ImGui::BeginDisabled(!r.fogEnabled);
            // (v726) finer where the fog is thin: the useful densities are a small part of 0 to 0.004, which a straight slider crammed into its first few pixels
            changed |= ImGui::SliderFloat("Fog density", &r.fogDensity, 0.0f, 0.004f, "%.5f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_NoRoundToFormat);
            ImGui::SetItemTooltip("How thick the fog is. A light haze is around 0.0001 to 0.0005, so the slider is finer at the thin end. Ctrl-click it to type a number.");
            changed |= ImGui::SliderFloat("Scattering gain", &r.fogBrightness, 0.0f, 6.0f, "%.2f");
            ImGui::SetItemTooltip("How brightly the light in the fog shows: it multiplies every light that lights the fog. If the picture is whited out, lower this, the glow of your lights or the density.");
            changed |= ImGui::SliderFloat("Glow of your lights", &r.fogLights, 0.0f, RT_FOG_LIGHTS_MAX, "%.2f", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("How much the lights you place (Add > Light) light the fog: a point light's glow, a spot's beam. With no sun, sky or lamps in the fog they are all the light it has, so this is the control of how bright it gets. 0.5 is a soft glow and 2 a strong one; higher would cover the whole picture in the light's colour, so for more raise Scattering gain. Needs the Ray Tracing addon of this version (the DXR helper draws it).");
            changed |= ImGui::SliderFloat("Fog distance", &r.fogDistance, 300.0f, 10000.0f, "%.0f");
            ImGui::SetItemTooltip("How far from the camera the fog is worked out, in game units. Everything past it has the same fog as at this distance, so keep it beyond the farthest wall: a short distance covers the whole background with one flat veil.");
            changed |= ImGui::SliderFloat("Ambient haze", &r.fogAmbient, 0.0f, 4.0f, "%.2f");
            ImGui::SetItemTooltip("How much of the sky's light the fog scatters. 1 is the normal amount.");
            changed |= ImGui::SliderFloat("Forward scattering", &r.fogAnisotropy, -0.7f, 0.8f, "%.2f");
            ImGui::SetItemTooltip("Above 0 the fog glows when you look towards a light; below 0 it glows when the light is behind you.");
            changed |= ImGui::SliderFloat("Fog turbulence", &r.fogNoise, 0.0f, 1.0f, "%.2f");
            ImGui::SetItemTooltip("How patchy the fog is. 0 is an even fog.");
            changed |= ImGui::SliderFloat("Turbulence patch size", &r.fogNoiseSize, 40.0f, 900.0f, "%.0f");
            ImGui::SetItemTooltip("Size of the patches in game units: a bigger number makes bigger patches (the original Turbulence scale was the other way round). Does nothing at turbulence 0.");
            changed |= ImGui::SliderFloat("Height falloff", &r.fogFalloff, 0.0f, 0.05f, "%.4f");
            ImGui::SetItemTooltip("How quickly the fog thins above the reference height. 0 is the same fog at every height.");
            changed |= ImGui::DragFloat("Fog reference height", &r.fogHeight, 1.0f, -10000.0f, 10000.0f, "%.0f");
            ImGui::SetItemTooltip("The height, in game units, where the thinning starts. Does nothing while Height falloff is 0.");
            ImGui::EndDisabled();
            static bool unsaved = false; unsaved |= changed;   // (kept for the next start, once the slider is let go, as in the Ray Tracing panel)
            if (unsaved && !ImGui::IsAnyItemActive()) { SaveRtLookSettings(); unsaved = false; }
        } else {
            if (!labSettings.enabled) ImGui::TextDisabled("Off: tick \"Enable legacy lighting controls\" and these show on the picture.");
            ImGui::SliderFloat("Fog density", &labSettings.density, 0.0f, 0.004f, "%.5f");
            ImGui::SetItemTooltip("How thick the fog is. It darkens what lies far away.");
            ImGui::SliderFloat("Scattering gain", &labSettings.gain, 0.0f, 10.0f);
            ImGui::SetItemTooltip("How brightly the lights shine through the fog (the test spotlights and the lights you place). With no light on there is nothing for it to show.");
            ImGui::SliderFloat("Fog distance", &labSettings.distance, 100.0f, 10000.0f);
            ImGui::SetItemTooltip("How far from the camera the fog is worked out, in game units.");
            ImGui::SliderFloat("Ambient haze", &labSettings.ambient, 0.0f, 0.5f);
            ImGui::SetItemTooltip("A flat glow through the fog, so it shows where no light reaches.");
            ImGui::SliderFloat("Forward scattering", &labSettings.anisotropy, -0.75f, 0.75f);
            ImGui::SetItemTooltip("Above 0 the fog glows when you look towards a light; below 0 it glows when the light is behind you. Needs a light.");
            ImGui::SliderInt("Ray samples", &labSettings.steps, 16, 128);
            ImGui::SetItemTooltip("Steps along each ray through the fog: more is smoother and slower.");
            ImGui::SliderFloat("Fog turbulence", &labSettings.noise, 0.0f, 1.0f);
            ImGui::SetItemTooltip("How patchy the fog is. 0 is an even fog.");
            ImGui::SliderFloat("Turbulence scale", &labSettings.noiseScale, 0.001f, 0.05f, "%.3f");
            ImGui::SetItemTooltip("Size of the patches: a smaller number makes bigger patches. Does nothing at turbulence 0.");
            ImGui::SliderFloat("Height falloff", &labSettings.heightFalloff, 0.0f, 0.02f, "%.4f");
            ImGui::SetItemTooltip("How quickly the fog thins above the reference height. 0 is the same fog at every height.");
            ImGui::DragFloat("Fog reference height", &labSettings.fogHeight, 1.0f);
            ImGui::SetItemTooltip("The height, in game units, where the thinning starts. Does nothing while Height falloff is 0.");
        }
        ImGui::TextWrapped("SSR receivers use explicitly selected material names on static map and opaque props, at any orientation. Unselected materials receive no custom SSR. Native specular textures and animated/transparent receivers are not integrated yet.");
        ImGui::SliderFloat("Material SSR strength", &labSettings.reflectionStrength, 0.0f, 1.0f);
        ImGui::Checkbox("Reflection receiver mask", &labSettings.materialDiagnostic);
        if(ImGui::TreeNode("Reflective material selection")) {
            if(ImGui::Button("Select static material at view center")) {
                const auto name=PickLabMaterial({0.5f,0.5f});
                if(!name.empty())labReflectiveMaterials[name]={0.5f,0.4f,0.0f};
            }
            static char filter[128]{};ImGui::InputText("Find material",filter,sizeof(filter));
            if(ImGui::Button("Clear reflective materials"))labReflectiveMaterials.clear();
            std::shared_ptr<const LabGeometry> mesh;{std::lock_guard lock(labMutex);mesh=labGeometry;}
            std::set<std::string> names;if(mesh)for(const auto& range:mesh->materialRanges)if(!range.material.empty())names.insert(range.material);
            ImGui::BeginChild("receiver_materials",ImVec2(0,240),true);
            for(const auto& name:names) {
                if(filter[0] && name.find(filter)==std::string::npos)continue;
                ImGui::PushID(name.c_str());
                bool selected=labReflectiveMaterials.contains(name);
                if(ImGui::Checkbox(name.c_str(),&selected)) {
                    if(selected)labReflectiveMaterials[name]={0.5f,0.4f,0.0f};else labReflectiveMaterials.erase(name);
                }
                if(selected) {
                    auto& value=labReflectiveMaterials.at(name);
                    ImGui::SliderFloat("Reflectivity",&value.x,0,1);
                    ImGui::SliderFloat("Roughness",&value.y,0,1);
                    ImGui::SliderFloat("Wet patch variation",&value.z,0,1);
                }
                ImGui::PopID();
            }
            ImGui::EndChild();ImGui::TreePop();
        }
        ImGui::SliderFloat("Debug diffuse overlay", &labSettings.surface, 0.0f, 1.0f);
        ImGui::TextWrapped("%s", labStatus.c_str());
        ImGui::TreePop();
    }

#endif  // IRIS_RT

    void SetSurfaceViews(std::vector<SurfaceViews> surfaces, std::vector<std::pair<void*, std::uint32_t>> kinds)
    {
        std::shared_ptr<SurfaceTable> table;
        if (!surfaces.empty())
        {
            table = std::make_shared<SurfaceTable>();
            table->surfaces = std::move(surfaces);
            const auto count = table->surfaces.size();
            table->draws = std::make_unique<std::atomic<std::uint32_t>[]>(count);
            table->swapped = std::make_unique<std::atomic<std::uint32_t>[]>(count);
            table->signatures = std::make_unique<std::atomic<std::uint64_t>[]>(count * SURFACE_SIGNATURES);
            for (std::size_t i = 0; i < count; ++i)
            {
                table->draws[i].store(0);
                table->swapped[i].store(0);
                for (std::size_t k = 0; k < SURFACE_SIGNATURES; ++k)
                    table->signatures[i * SURFACE_SIGNATURES + k].store(0);
                const auto& surface = table->surfaces[i];
                if (surface.indexBuffer)
                    table->byBuffer[surface.indexBuffer] = static_cast<std::uint32_t>(i);
            }
            for (const auto& [view, kind] : kinds)
            {
                if (!view)
                    continue;
                const auto [at, added] = table->kinds.try_emplace(view, kind);
                if (!added && at->second != kind)
                    at->second = 0;  // (one view for two samplers: it can't be told what it is)
            }
        }
        std::unique_lock lock(surfaceLock);
        // (the flags of the index counts: the old ones cleared, the new ones set)
        if (surfaceTable)
            for (const auto& before : surfaceTable->surfaces)
                if (before.indexCount < SURFACE_COUNTS)
                    surfaceCounts[before.indexCount].store(0, std::memory_order_relaxed);
        if (table)
            for (const auto& surface : table->surfaces)
                if (surface.indexCount < SURFACE_COUNTS)
                    surfaceCounts[surface.indexCount].store(1, std::memory_order_relaxed);
        surfaceTable = std::move(table);
        surfacesActive.store(surfaceTable != nullptr, std::memory_order_relaxed);
    }

    SurfaceDraws TakeSurfaceDraws()
    {
        SurfaceDraws taken;
        std::shared_ptr<SurfaceTable> table;
        {
            std::shared_lock lock(surfaceLock);
            table = surfaceTable;
        }
        if (!table)
            return taken;
        for (std::size_t i = 0; i < table->surfaces.size(); ++i)
        {
            const auto draws = table->draws[i].exchange(0);
            const auto swapped = table->swapped[i].exchange(0);
            if (draws)
                taken.counts.push_back({table->surfaces[i].tag, draws, swapped});
        }
        taken.looked = table->looked.exchange(0);
        {
            std::lock_guard lock(table->mutex);
            taken.bindings = std::move(table->bindings);
            taken.others = std::move(table->others);
            table->bindings.clear();
            table->others.clear();
        }
        table->looksLeft.store(SURFACE_LOOKS);
        return taken;
    }

    void SetShine(float strength, float gloss)
    {
        shineStrength = std::max(strength, 0.0f);
        shineGloss = std::clamp(gloss, 0.0f, 1.0f);
    }

    void SetOcclusion(float strength, float radius)
    {
        occlusionStrength = std::clamp(strength, 0.0f, 4.0f);
        occlusionRadius = std::clamp(radius, 1.0f, 500.0f);
    }

    void SetVolumetrics(float sun, float lights, float glow, float reach, float haze)
    {
        volumetricsStrength = std::clamp(sun, 0.0f, 4.0f);
        volumetricsLights = std::clamp(lights, 0.0f, 4.0f);
        volumetricsGlow = std::clamp(glow, 0.0f, 4.0f);
        volumetricsReach = std::clamp(reach, 0.05f, 2.0f);
        volumetricsHaze = std::clamp(haze, 0.0f, 10.0f);
    }

    void SetFog(float density, float height, float level)
    {
        fogDensity = std::clamp(density, 0.0f, 10.0f);
        fogHeight = std::clamp(height, 20.0f, 20000.0f);
        fogLevel = std::clamp(level, -20000.0f, 20000.0f);
    }

    void SetWeather(const Weather& weather)
    {
        std::lock_guard lock(weatherMutex);
        weatherSettings = weather;
    }

    void SetWeatherPeople(std::vector<glm::vec3> centres, bool viewmodel)
    {
        std::lock_guard lock(weatherPeopleMutex);
        weatherPeople = std::move(centres);
        weatherViewmodel = viewmodel;
        weatherPeopleAt = GetTickCount64();
    }

    bool WeatherNeedsPeople()
    {
        std::lock_guard lock(weatherMutex);
        return weatherSettings.wetness > 0.0f || weatherSettings.puddles > 0.0f || weatherSettings.cover > 0.0f;
    }

    void SetVolumeLights(std::vector<VolumeLight> lights)
    {
        std::lock_guard lock(volumeLightsMutex);
        volumeLights = std::move(lights);
    }

    void SetScreenBlur(const ScreenBlur& blur)
    {
        std::lock_guard lock(screenBlurMutex);
        // (the depth read at the old pin isn't the new one's)
        if (blur.pointX != screenBlur.pointX || blur.pointY != screenBlur.pointY)
            centerDepthAt = 0;
        screenBlur = blur;
    }

    void SetPictureBlur(const ScreenBlur& blur)
    {
        std::lock_guard lock(screenBlurMutex);
        pictureBlur = blur;
    }

    std::optional<float> GetPointDepth()
    {
        glm::vec2 pin;
        bool tracking = false;
        {
            std::lock_guard lock(screenBlurMutex);
            if (screenBlur.type != ScreenBlur::LENS)
                return std::nullopt;
            pin = glm::vec2(screenBlur.pointX, screenBlur.pointY);
            tracking = screenBlur.trackFocus;
        }
        const auto at = centerDepthAt.load();
        if (!at || GetTickCount64() - at > 1000)
            return std::nullopt;
        // (a reading of another spot, one asked for, isn't the pin's)
        {
            std::lock_guard lock(probeMutex);
            if (!tracking && glm::distance(probedAt, pin) > 0.002f)
                return std::nullopt;
        }
        return centerDepth.load();
    }

    std::optional<glm::vec2> GetTrackedFocus()
    {
        std::lock_guard lock(probeMutex);
        return trackedFocus;
    }

    std::optional<glm::vec2> GetTrackedFocus2()
    {
        std::lock_guard lock(probeMutex);
        return trackedFocus2;
    }

    std::optional<AutoFocusInfo> GetAutoFocusInfo()
    {
        std::lock_guard lock(probeMutex);
        if (!autoInfoAt || GetTickCount64() - autoInfoAt > 1000)
            return std::nullopt;
        return autoInfo;
    }

    void RequestDepthAt(glm::vec2 uv)
    {
        std::lock_guard lock(probeMutex);
        if (depthRequest && glm::distance(*depthRequest, uv) < 0.0001f)
            return;
        depthRequest = uv;
        probedAt = glm::vec2(-1.0f);
    }

    std::optional<float> GetDepthAt(glm::vec2 uv)
    {
        std::lock_guard lock(probeMutex);
        const auto at = centerDepthAt.load();
        if (!at || GetTickCount64() - at > 1000 || glm::distance(probedAt, uv) > 0.0001f)
            return std::nullopt;
        // (got: no longer asked for)
        if (depthRequest && glm::distance(*depthRequest, uv) < 0.0001f)
            depthRequest.reset();
        return centerDepth.load();
    }

    ID3D11DeviceContext* GetContext()
    {
        return context;
    }

    std::uint32_t GetResetCount()
    {
        return resetCount.load();
    }

    void SetBufferSizeOverride(std::optional<std::pair<std::int32_t, std::int32_t>> size)
    {
        overrideWidth = size ? size->first : 0;
        overrideHeight = size ? size->second : 0;
    }

    std::optional<ImVec2> GetBackBufferSize()
    {
        DXGI_SWAP_CHAIN_DESC desc{};
        if (!frameSwapChain || FAILED(frameSwapChain->GetDesc(&desc)))
            return std::nullopt;
        return ImVec2(static_cast<float>(desc.BufferDesc.Width), static_cast<float>(desc.BufferDesc.Height));
    }

    bool CaptureBackBuffer(GameViewTexture& target)
    {
        if (!frameSwapChain || !device)
            return false;

        ID3D11Texture2D* backBuffer = nullptr;
        if (FAILED(frameSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
            return false;

        D3D11_TEXTURE2D_DESC backBufferDesc{};
        backBuffer->GetDesc(&backBufferDesc);

        if (!target.texture || target.width != backBufferDesc.Width || target.height != backBufferDesc.Height ||
            target.format != backBufferDesc.Format)
        {
            Release(target);

            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = backBufferDesc.Width;
            desc.Height = backBufferDesc.Height;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = backBufferDesc.Format;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

            D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
            viewDesc.Format = ViewFormat(backBufferDesc.Format);
            viewDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            viewDesc.Texture2D.MipLevels = 1;

            if (FAILED(device->CreateTexture2D(&desc, nullptr, &target.texture)) ||
                FAILED(device->CreateShaderResourceView(target.texture, &viewDesc, &target.view)))
            {
                LOG_ERROR("Couldn't make the game view's texture ({}x{}, format {})", desc.Width, desc.Height,
                          static_cast<int>(desc.Format));
                Release(target);
                backBuffer->Release();
                return false;
            }
            target.width = desc.Width;
            target.height = desc.Height;
            target.format = desc.Format;
        }

        if (backBufferDesc.SampleDesc.Count > 1)
            context->ResolveSubresource(target.texture, 0, backBuffer, 0, ViewFormat(backBufferDesc.Format));
        else
            context->CopyResource(target.texture, backBuffer);

        backBuffer->Release();
        return true;
    }

    void Release(GameViewTexture& target)
    {
        SafeRelease(target.view);
        SafeRelease(target.texture);
        target.width = target.height = 0;
        target.format = DXGI_FORMAT_UNKNOWN;
    }

    void DrawOpaqueImage(ImTextureID texture, ImVec2 size)
    {
        auto drawList = ImGui::GetWindowDrawList();
        drawList->AddCallback(SetGameViewDrawing, nullptr);
        ImGui::Image(texture, size);
        drawList->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
    }

    bool CreateTextureFromMemory(const std::uint8_t* data, std::uint32_t size, ImTextureID& texture,
                                 ImVec2& dimensions)
    {
        if (!device)
            return false;

        std::string problem;
        ID3D11ShaderResourceView* view = MakeImageView(data, size, problem);
        if (!view)
        {
            LOG_WARN("Couldn't make a texture of {} bytes of an image: {}", size, problem);
            return false;
        }

        ID3D11Resource* resource = nullptr;
        view->GetResource(&resource);
        ID3D11Texture2D* texture2D = nullptr;
        if (resource &&
            SUCCEEDED(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture2D))))
        {
            D3D11_TEXTURE2D_DESC desc{};
            texture2D->GetDesc(&desc);
            dimensions = ImVec2(static_cast<float>(desc.Width), static_cast<float>(desc.Height));
            texture2D->Release();
        }
        SafeRelease(resource);

        texture = view;
        return true;
    }

    void ReleaseTexture(ImTextureID texture)
    {
        if (texture)
            static_cast<ID3D11ShaderResourceView*>(texture)->Release();
    }

    bool ReadFrame(const std::function<void(const std::uint8_t* pixels, std::uint32_t rowPitch, std::uint32_t width,
                                            std::uint32_t height)>& use)
    {
        if (!frameSwapChain || !device || !context)
            return false;

        ID3D11Texture2D* backBuffer = nullptr;
        if (FAILED(frameSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))))
            return false;
        D3D11_TEXTURE2D_DESC desc{};
        backBuffer->GetDesc(&desc);

        const auto format = ViewFormat(desc.Format);
        if (format != DXGI_FORMAT_R8G8B8A8_UNORM && format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB &&
            format != DXGI_FORMAT_B8G8R8A8_UNORM && format != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB &&
            format != DXGI_FORMAT_B8G8R8X8_UNORM)
        {
            LOG_ERROR("Can't capture a back buffer of format {}", static_cast<int>(desc.Format));
            backBuffer->Release();
            return false;
        }

        if (!readStaging || readDesc.Width != desc.Width || readDesc.Height != desc.Height ||
            readDesc.Format != desc.Format || readDesc.SampleDesc.Count != desc.SampleDesc.Count)
        {
            ReleaseFrameReading();
            D3D11_TEXTURE2D_DESC staging{};
            staging.Width = desc.Width;
            staging.Height = desc.Height;
            staging.MipLevels = 1;
            staging.ArraySize = 1;
            staging.Format = desc.Format;
            staging.SampleDesc.Count = 1;
            staging.Usage = D3D11_USAGE_STAGING;
            staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&staging, nullptr, &readStaging)))
            {
                LOG_ERROR("Couldn't make the capture's staging texture ({}x{})", desc.Width, desc.Height);
                backBuffer->Release();
                return false;
            }
            if (desc.SampleDesc.Count > 1)
            {
                D3D11_TEXTURE2D_DESC resolved = staging;
                resolved.Usage = D3D11_USAGE_DEFAULT;
                resolved.CPUAccessFlags = 0;
                if (FAILED(device->CreateTexture2D(&resolved, nullptr, &readResolved)))
                {
                    LOG_ERROR("Couldn't make the capture's resolve texture");
                    ReleaseFrameReading();
                    backBuffer->Release();
                    return false;
                }
            }
            readDesc = desc;
        }

        if (readResolved)
        {
            context->ResolveSubresource(readResolved, 0, backBuffer, 0, format);
            context->CopyResource(readStaging, readResolved);
        }
        else
        {
            context->CopyResource(readStaging, backBuffer);
        }
        backBuffer->Release();

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(readStaging, 0, D3D11_MAP_READ, 0, &mapped)))
        {
            LOG_ERROR("Couldn't read the frame back");
            return false;
        }
        use(static_cast<const std::uint8_t*>(mapped.pData), mapped.RowPitch, desc.Width, desc.Height);
        context->Unmap(readStaging, 0);
        return true;
    }

    bool ReadDataFrame(const std::function<void(const float* pixels, std::uint32_t rowPitch, std::uint32_t width,
                                                std::uint32_t height)>& use)
    {
        if (!dataFresh || !dataStaging || !context)
            return false;
        dataFresh = false;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(dataStaging, 0, D3D11_MAP_READ, 0, &mapped)))
            return false;
        use(static_cast<const float*>(mapped.pData), mapped.RowPitch, dataWidth, dataHeight);
        context->Unmap(dataStaging, 0);
        return true;
    }

    void ReleaseFrameReading()
    {
        SafeRelease(readStaging);
        SafeRelease(readResolved);
        readDesc = {};
    }

    std::string_view GetFramePixelFormat()
    {
        DXGI_SWAP_CHAIN_DESC desc{};
        const auto swapChain = frameSwapChain ? frameSwapChain : gameSwapChain;
        if (!swapChain || FAILED(swapChain->GetDesc(&desc)))
            return "bgra";
        const auto format = ViewFormat(desc.BufferDesc.Format);
        return format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? "rgba" : "bgra";
    }

    bool ReleaseForUnload(std::chrono::milliseconds timeout)
    {
        unloadRequested = true;
        const auto until = std::chrono::steady_clock::now() + timeout;
        // (and for the shader compiles that are running on their own threads: the code they run is the one unloading)
        while ((!releasedForUnload || shaderJobsRunning > 0) && std::chrono::steady_clock::now() < until)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return releasedForUnload;
    }
}  // namespace IWXMVM::D3D11
