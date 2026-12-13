#pragma once
#include "Components/CameraRecording.hpp"
#include "Camera.hpp"
#include "CaptureWatch.hpp"
#include "AddressSpaceLogic.hpp"
#include "RestartLogic.hpp"
#include "SceneExport.hpp"
#include "T6GR/BlenderBuild.h"
#include "Types/RenderingFlags.hpp"

namespace IWXMVM::Components
{
    enum class OutputFormat
    {
        Video,
        CameraData,
        ImageSequence,
        ExrSequence,  // OpenEXR images, 16 bit float (a D3D11 game's)
        T6Recording,
        PngSequence,

        Count
    };

    enum class PassType
    {
        Default,
        Depth,
        Normal,
        Wireframe,
        Matte,  // white where the chosen elements are drawn, black elsewhere: their alpha
        Effects,       // the scene's particle effects alone, on the screen's colour (a D3D11 game's)
        EffectsMatte,  // and their alpha, white on black
        LumaMatte,
        Count
    };

    enum class VisibleElements
    {
        Everything,
        WorldAndPlayers,
        OnlyGun,
        OnlyWorld,
        OnlyPlayers,
        Count
    };

    struct PassData
    {
        PassType type;
        VisibleElements elements;
        FILE* pipe = nullptr;
        bool useReshade = true;
        // a Green screen's: what stays over the green (the demo's players, the scene's actors, its props)
        bool keepPlayers = true;
        bool keepActors = true;
        bool keepProps = false;
        bool keepGuns = true;    // the guns the players and actors hold (and the first person gun)
        bool keepWorld = false;  // the map itself, behind them (the green then only where the sky is)
        bool keepEffects = true;  // the particle emitters, over the green (hidden by what is kept in front of them)
        glm::vec3 keyColor{0.0f, 1.0f, 0.0f};  // the colour of the screen itself (a D3D11 game's)
        // a Wireframe's: the colour of its lines and of what is behind them
        glm::vec3 wireColor{1.0f, 1.0f, 1.0f};
        glm::vec3 wireBackground{0.0f, 0.0f, 0.0f};
        // and what its lines show (a D3D11 game's, as a Green screen's keeps are: the rest is left out of the stream,
        // for streams of each to be combined in an editor): the map, the demo's players, the actors and props added,
        // the guns
        bool wireWorld = true;
        bool wirePlayers = true;
        bool wireActors = true;
        bool wireProps = true;
        bool wireGuns = true;

        bool WireShowsAll() const
        {
            return wireWorld && wirePlayers && wireActors && wireProps && wireGuns;
        }
        // what a Wireframe that shows only some is of ("Map, Players")
        std::string WireShows() const
        {
            std::string shown;
            const auto add = [&](bool on, const char* name) {
                if (!on)
                    return;
                shown += shown.empty() ? "" : ", ";
                shown += name;
            };
            add(wireWorld, "Map");
            add(wirePlayers, "Players");
            add(wireActors, "Actors");
            add(wireProps, "Props");
            add(wireGuns, "Guns");
            return shown.empty() ? "Nothing" : shown;
        }
    };

    // The streams a multi-pass capture offers, each a pass's kind and what it draws, by name
    struct PassPreset
    {
        const char* name;
        const char* description;
        PassType type;
        VisibleElements elements;
    };
    inline constexpr PassPreset PASS_PRESETS[] = {
        {"Full frame", "Everything as the game draws it", PassType::Default, VisibleElements::Everything},
        {"Green screen", "Players and props on a green background, for keying", PassType::Default,
         VisibleElements::OnlyPlayers},
        {"Luma matte", "Selected geometry in white on black", PassType::LumaMatte, VisibleElements::OnlyPlayers},
        {"World only", "The map without players or props", PassType::Default, VisibleElements::OnlyWorld},
        {"No gun", "Everything but the first person gun", PassType::Default, VisibleElements::WorldAndPlayers},
        {"Gun only", "The first person gun alone", PassType::Default, VisibleElements::OnlyGun},
        {"Matte", "The alpha of the players and props kept, white on black (as a Green screen keeps them)", PassType::Matte,
         VisibleElements::OnlyPlayers},
        {"Effects", "The particle effects alone on a green background, for keying", PassType::Effects,
         VisibleElements::Everything},
        {"Effects matte", "The alpha of the particle effects, white on black", PassType::EffectsMatte,
         VisibleElements::Everything},
        {"Depth", "White near, fading to black far away: for fog, focus and depth effects", PassType::Depth,
         VisibleElements::Everything},
        {"Normals", "Which way surfaces face, as colours: for relighting", PassType::Normal,
         VisibleElements::Everything},
        {"Wireframe", "The game's picture with its triangles drawn as lines", PassType::Wireframe,
         VisibleElements::Everything},
    };
    // a pass's name: its stream's, or its kind's and what it draws for one that's none
    inline std::string GetPassName(const PassData& pass)
    {
        for (const auto& preset : PASS_PRESETS)
            if (preset.type == pass.type && preset.elements == pass.elements)
                return pass.type == PassType::Wireframe && !pass.WireShowsAll()
                           ? std::string(preset.name) + " (" + pass.WireShows() + ")"
                           : std::string(preset.name);
        const char* kind = pass.type == PassType::Matte       ? "Matte"
                           : pass.type == PassType::Effects   ? "Effects"
                           : pass.type == PassType::EffectsMatte ? "Effects matte"
                           : pass.type == PassType::Depth     ? "Depth"
                           : pass.type == PassType::Normal    ? "Normals"
                           : pass.type == PassType::Wireframe ? "Wireframe"
                                                              : "Frame";
        for (const auto& preset : PASS_PRESETS)
            if (preset.type == PassType::Default && preset.elements == pass.elements)
                return std::string(kind) + " (" + preset.name + ")";
        return kind;
    }

    struct Resolution
    {
        int32_t width, height;

        bool operator==(const Resolution& other) const
        {
            return width == other.width && height == other.height;
        }

        std::string ToString() const
        {
            return std::format("{0}x{1}", width, height);
        }
    };

    enum class VideoCodec
    {
        Prores4444XQ,
        Prores4444,
        Prores422HQ,
        Prores422,
        Prores422LT,

        Count
    };

    // A camera's shutter (Features_Shutter): each frame recorded is the average of samples frames the game renders
    // across the time the shutter is open, so what moves smears as in a photo; longer than a frame, frames before it
    // are blended in too (up to MAX_SHUTTER_FRAMES). preview: an estimate while the film plays in the editor.
    struct ShutterSettings
    {
        bool enabled = false;
        float seconds = 1.0f / 60.0f;
        std::int32_t samples = 16;
        bool preview = true;
    };
    constexpr std::int32_t MAX_SHUTTER_FRAMES = 16;

    struct CaptureSettings
    {
        uint32_t startTick, endTick;
        
        OutputFormat outputFormat;
        std::optional<VideoCodec> videoCodec;

        Resolution resolution;
        int32_t framerate;

        std::vector<PassData> passes;
        // a Depth pass's distance (the game's units) at which it's black, where a D3D11 game draws it (D3D11.cpp)
        float depthDistance = 4000.0f;

        // the size the game renders at while capturing, when it isn't the window's; see Features_RenderSize
        std::optional<Resolution> renderResolution;

        ShutterSettings shutter;

        // an EXR sequence's channels: 32 bit float (128 bit pixels), or 16 bit half (64 bit pixels)
        bool exrFloat32 = false;

        // for the After Effects tools of HLAE (hlae-ae-tool, relighting): the capture goes in a folder of its own, a
        // take (take0000, ...), each EXR stream in a folder of its own in it (1fullframeEXR, 6depthEXR, ...), with the
        // camera of every frame as a .cam file (camera.cam)
        bool hlaeTake = false;
        SceneExportSettings sceneExport;
        BlenderBuildSettings blenderBuild;
        bool customOutputSize = false;
        bool saveCameraRecording = false;
        bool recordImportedCharacters = false;

        // what the files of the capture are called, as typed (CaptureFileName.hpp makes it fit, and joins it with each
        // pass's own name); nothing typed leaves them as they were named before there was a name to type. Not kept in
        // a take's recipe, which re-records its streams by their own names.
        std::string fileName;
    };

    // The name of the first file a capture with these settings writes with the name typed (the settings' own, or one
    // being typed), before a file that is there makes it different: "Pass 0.mov", "Kitchen.mov", "Kitchen - Pass 1 - Full
    // frame.mov", or an image sequence's first frame. Empty where the files don't take the name typed (a camera
    // recording, or an HLAE take's folders).
    std::string GetFirstCaptureFileName(const CaptureSettings& settings, std::string_view name);
    // and that one's stem alone (with no name typed: what a name is typed in place of)
    std::string GetFirstCaptureFileStem(const CaptureSettings& settings, std::string_view name);

    // the FFmpeg captures are written with (Setup::FFmpegPlaces)
    std::filesystem::path GetFFmpegPath();

    struct TakeRecipe;

    class CaptureManager
    {
       public:
        static CaptureManager& Get()
        {
            static CaptureManager instance;
            return instance;
        }

        CaptureManager(CaptureManager const&) = delete;
        void operator=(CaptureManager const&) = delete;

        void Initialize();
        void ToggleCapture();
        void StartCapture();
        void StopCapture();
        // Uses the current film and camera. Throws if the film changed or a capture cannot start.
        void StartTakeStream(const TakeRecipe& recipe, std::size_t index);
        std::optional<std::string> GetTakeStreamBlockReason(const TakeRecipe& recipe, std::size_t index) const;
        std::string GetT6RecordingResult() const
        {
            std::lock_guard lock(recordingResultMutex);
            return recordingResult;
        }
        std::filesystem::path GetLastTakeRecipe() const { return lastTakeFile; }
        bool IsRerendering() const { return priorSettings.has_value(); }
        // A capture at another size than the window's is held back when the game hasn't the memory left for ReShade to
        // make its effects again at it (AddressSpaceLogic::GetRenderNeed), which crashed the game: what to tell the
        // person (why, and what to do) while the render size selected is the one held back, until it lapses. The next
        // press of Capture goes ahead.
        std::optional<std::string> GetMemoryWarning() const;
        void CaptureFrame();
        void PrepareFrame();

        std::string_view GetOutputFormatLabel(OutputFormat outputFormat);
        std::string_view GetVideoCodecLabel(VideoCodec codec);
        
        CaptureSettings& GetCaptureSettings()
        {
            return captureSettings;
        }

        std::array<Components::Camera::Mode, 3> GetRecordableCameras() 
        {
            return 
            {
                Components::Camera::Mode::FirstPerson, 
                Components::Camera::Mode::Dolly,
                Components::Camera::Mode::Bone
            };
        }

        // the output sizes: the render size and fractions of it, which supersample it; two thirds is the step between
        // (2,560 x 1,440 of 3,840 x 2,160)
        std::array<Resolution, 5> GetSupportedResolutions() const
        {
            const auto base = captureSettings.renderResolution.value_or(gameResolution);
            constexpr std::array<std::pair<std::int32_t, std::int32_t>, 5> fractions = {
                {{1, 1}, {2, 3}, {1, 2}, {1, 3}, {1, 4}}};
            std::array<Resolution, 5> resolutions;
            for (std::size_t i = 0; i < fractions.size(); i++)
            {
                const auto [numerator, denominator] = fractions[i];
                resolutions[i] = {base.width * numerator / denominator, base.height * numerator / denominator};
            }
            return resolutions;
        }

        // the sizes the game can render at for a capture, larger than its window
        std::vector<Resolution> GetRenderResolutions() const;

        Resolution GetGameResolution() const
        {
            return gameResolution;
        }

        // The restarts of the game's renderer the editor waits for, with the game view's loading screen
        // (RestartLogic): a capture's render size and the switch back after it, and
        // the Look tab's Shadow quality. Each lasts until ReShade has loaded its effects again and Pack and Surface depth
        // are back, when they're on. IsSwitchingRenderSize: a capture's, also while switching back after it
        bool IsSwitchingRenderSize() const
        {
            return switchingRenderSize || switchingBack;
        }
        bool IsRestarting() const
        {
            return IsSwitchingRenderSize() || switchingShadows;
        }
        // what the loading screen says, and what is under it for what is waited for now
        std::string GetRestartLabel() const;
        RestartLogic::Screen GetRestartScreen() const;
        // (the game view's) the loading screen was drawn this frame
        void OnRestartScreenDrawn();
        // the Look tab's Shadow quality: the sun's shadow map at size, through a restart (name: "High")
        void RestartForShadows(std::int32_t size, std::string_view name);

        // the restarts that ended, the last one last (up to 8), for the log and the harness
        struct RestartRecord
        {
            RestartLogic::Kind kind;
            std::string label;
            RestartLogic::Step end;  // Done, or a timeout
            std::uint32_t heldMs = 0;  // held back while ReShade loaded
            std::uint32_t gameMs = 0;
            std::uint32_t reshadeMs = 0;
            std::uint32_t packMs = 0;
            std::uint32_t surfaceMs = 0;
            bool waitedForReShade = false;
            bool waitedForPack = false;
            bool waitedForSurface = false;
            bool reshadeTimedOut = false;
            bool packTimedOut = false;
            bool surfaceTimedOut = false;
            std::uint32_t screenFrames = 0;
        };
        std::vector<RestartRecord> GetRestarts() const;
        // (the harness's) how long ReShade is waited for, and a restart held back for it (none: RestartLogic's)
        void SetRestartTimeouts(std::optional<std::uint64_t> reshadeMs, std::optional<std::uint64_t> holdMs);

        // what the last capture's first frame had, for the harness: Pack's textures swapped in and those still drawn
        // without theirs, and the surfaces that drew with Surface depth's shaders and what it had left
        struct FirstFrame
        {
            std::uint32_t packSwaps = 0;
            std::uint32_t packLeft = 0;
            std::uint32_t surfaceDraws = 0;
            std::uint32_t surfaceLeft = 0;
        };
        FirstFrame GetFirstFrame() const
        {
            return firstFrame;
        }

        // the frames of the last capture drawn without ReShade's effects while it was expected (ReShade loading)
        std::uint32_t GetFramesWithoutReShade() const
        {
            return framesWithoutReShade;
        }

        std::array<int32_t, 6> GetSupportedFramerates()
        {
            return { 50, 100, 125, 250, 500, 1000 };
        }

        // whether the capture under way writes EXR files
        bool IsExrCapture() const
        {
            return exrActive;
        }

        bool IsCapturing() const
        {
            return isCapturing;
        }

        bool IsFramePrepared() const
        {
            return framePrepared;
        }

        bool IsFFmpegPresent() const
        {
            return !ffmpegNotFound;
        }

        std::int32_t GetCapturedFrameCount() const
		{
			return capturedFrameCount;
		}

        // For a game holding its film's time itself (T6's fixedtime): whether the frame it builds now is the one in a
        // multi-pass capture's set of frames that moves the film on (its first pass's first); true outside one
        bool PassTimeAdvances() const;
        // the frames of a multi-pass set (the passes, each with its settle frames)
        std::int32_t GetPassSetFrames() const;

        bool MultiPassEnabled() const
        {
            return captureSettings.outputFormat != OutputFormat::T6Recording && !(captureSettings.sceneExport.enabled && captureSettings.sceneExport.only) &&
                   !captureSettings.passes.empty();
        }

        const PassData& GetCurrentPass() const
        {
            return captureSettings.passes[GetCurrentPassIndex()];
        }

        int32_t OnGameFrame();

        // The shutter's plan for the capture's settings: the game frames rendered for each frame recorded, the time
        // (ms) the first of them moves on and the others, and how many recorded frames' time the shutter is open
        struct ShutterPlan
        {
            std::int32_t count = 1;
            std::int32_t firstStep = 0;
            std::int32_t step = 0;
            float exposureFrames = 1.0f;
        };
        ShutterPlan GetShutterPlan() const;
        // whether the capture running renders the shutter's frames (it's on, one pass, a game with a render thread)
        bool IsShutterCapturing() const;
        // On the render thread, for the frame drawn now while the shutter captures: which of its recorded frame's
        // frames it is (the last one is recorded, the others only blended in)
        struct ShutterRole
        {
            std::int32_t subframe = 0;
            std::int32_t count = 1;
            bool last = true;
            std::int32_t recordedFrame = 0;
            float exposureFrames = 1.0f;
        };
        std::optional<ShutterRole> GetShutterRole() const;

        // For games that draw on a render thread of their own, a frame or two behind the game: called on the game's
        // thread when the render thread waits for the frame the game built, and on the render thread once it drew
        // it (in EndScene). The frames built while capturing are numbered on the game's thread, the number follows
        // the frame to the render thread, and the pass of a frame follows from it: whether time moves on and the gun
        // is drawn as the game builds it, what the render thread skips as it draws it, and which file it goes to.
        // Reading the number of captured frames on the game's thread instead raced the render thread, so passes
        // came a frame apart for stretches of a capture.
        void OnFrameHandedOver();
        void OnFrameDrawn();
        // The timeline's tick of the frame drawn last, which the frame's ReShade values are keyed at:
        // the frame's tick as the game built it, followed to the render thread as its number is; the timeline's
        // tick for games without a render thread of their own
        std::uint32_t GetDrawnTick() const;

        // On the game's thread as the demo reads its end (and rewinds a second): a capture stops there, see
        // CaptureWatch
        void OnDemoEnd();

       private:
        CaptureManager()
        {
        }

        // StartCapture once the game renders at the capture's size
        void BeginCapture();
        // whether StartCapture holds a capture at `target` back for the memory (and says so), see GetMemoryWarning
        bool HoldForMemory(const Resolution& target);
        void OpenCapture();
        void PublishRecordingResult(std::string message);
        void RestoreTakeSettings();
        bool TakeFilmChanged() const;

        void OnRenderFrame();
        // a frame of the restart waited for, and its end
        void AdvanceRestart();
        void StartRestart(RestartLogic::Kind kind);
        // asks the game for it (RestartLogic::Step::Ask); false if it can't
        bool AskForRestart(RestartLogic::Kind kind);
        void CancelRestart();
        void RecordRestart(const RestartLogic::Wait& wait, RestartLogic::Step end);

        // the pass of the frame captured next
        std::size_t GetCurrentPassIndex() const;

        // a capture that can't reach its end tick stops, saying why (CaptureWatch)
        void StopEarly(CaptureWatch::Stop stop);

        // an EXR capture's frames written for each pass so far (their numbers in the files' names)
        std::vector<std::int32_t> exrFrames;
        bool exrActive = false;

        // a take's folder (where the capture's files go: the output folder, or a take in it), and the camera of each
        // recorded frame: time, position, roll, pitch, yaw, fov (see WriteCamFile)
        std::filesystem::path captureDirectory;
        bool takeActive = false;
        std::vector<std::array<double, 8>> camSamples;

        bool initialized = false;
        Resolution gameResolution = Resolution(0, 0);
        CaptureSettings captureSettings;
        // The editor's settings are put back immediately after closing the temporary stream's pipes.
        std::optional<CaptureSettings> priorSettings;
        std::size_t replayStreamIndex = 0;
        std::string replayFilmPath;
        Camera::Mode replayCamera = Camera::Mode::Count;
        std::shared_ptr<TakeRecipe> recordingRecipe;
        std::filesystem::path recordingRecipeFile;
        std::filesystem::path cameraRecordingFile;
        std::vector<RecordedCameraFrame> cameraFrames;
        mutable std::mutex recordingResultMutex;
        std::string recordingResult;
        std::filesystem::path lastTakeFile;
        bool reachedCaptureEnd = false;

        // a capture that renders at another size waits for the game to switch to it, and switches back when it ends;
        // Shadow quality waits likewise (see IsRestarting)
        std::atomic_bool switchingRenderSize = false;
        std::atomic_bool switchingBack = false;
        std::atomic_bool switchingShadows = false;
        // a capture's frames begin at the start tick, and time holds there until what draws them is back (RestartLogic)
        std::atomic_bool holdingStart = false;
        Resolution switchTarget = Resolution(0, 0);
        bool renderSizeChanged = false;
        // a capture held back for the memory: its size and when, what the person is told, and (for a take's stream,
        // which throws) why the last StartCapture didn't begin
        mutable std::mutex memoryWarningMutex;
        std::optional<AddressSpaceLogic::Warning> memoryWarned;
        std::string memoryWarning;
        std::string startRefusal;
        // The view in the shape the capture renders at, while not capturing (a D3D11 game's, which resizes its
        // buffers in place): the size the game renders at for it now, the render size's shape fitted into the
        // window's size, and none while the shape is the window's own. The game's size (gameResolution) stays the
        // window's while it is set.
        std::optional<Resolution> previewSize;
        void UpdatePreviewSize();
        std::int32_t shadowSize = 0;
        std::string shadowName;
        std::optional<RestartLogic::Wait> restart;  // the render thread's
        std::optional<std::uint64_t> reshadeTimeout;
        std::optional<std::uint64_t> holdTimeout;
        mutable std::mutex restartsMutex;
        std::vector<RestartRecord> restarts;
        RestartLogic::Screen restartScreen;
        // ReShade's effects expected in the capture's frames (it drew them as the capture began, or was waited for),
        // and the frames captured without them
        bool expectsReShade = false;
        std::atomic<std::uint32_t> framesWithoutReShade = 0;
        FirstFrame firstFrame;

        IDirect3DSurface9* depthSurface = nullptr;
        IDirect3DPixelShader9* depthShader = nullptr;

        // internal capture state
        Resolution screenDimensions = Resolution(0, 0);
        IDirect3DSurface9* backBuffer = nullptr;
        IDirect3DSurface9* downsampledRenderTarget = nullptr;
        IDirect3DSurface9* tempSurface = nullptr;
        std::atomic_bool isCapturing = false;
        std::int32_t capturedFrameCount = 0;
        // the film's time at the first and the last frame written, and when the capture began (for the log: whether
        // the frames cover the film's time as the framerate says)
        std::int32_t firstFrameTick = -1, lastFrameTick = -1;
        std::chrono::steady_clock::time_point captureBegan{};
        // a multi-pass capture's frames with the game's settle frames (GameInterface::GetPassSettleFrames): each
        // frame drawn since the capture began, recorded or not, and how many each pass settles
        std::atomic<std::int64_t> passSlot = 0;
        std::int32_t passSettle = 0;
        // the frames drawn since the capture's seek ended without one written yet, for a BO2 capture that plays on
        // to its start tick (CaptureWatch::JudgeStart): a film that doesn't get there ends the capture
        std::uint32_t startFrames = 0;
        CaptureWatch::Watch watch;
        std::atomic_bool demoEnded = false;

        // see OnFrameHandedOver; -1 for frames that aren't captured
        bool reportsFrameHandOver = false;
        std::atomic<std::int32_t> captureGeneration = 0;
        std::int32_t builtFrameGeneration = 0;  // the game's thread
        std::int32_t nextBuiltFrame = 0;        // the game's thread
        std::int32_t builtFrame = -1;           // the game's thread
        std::atomic<std::int32_t> handedOverFrame = -1;
        std::int32_t drawnFrame = -1;           // the render thread
        std::atomic<std::uint32_t> handedOverTick = 0;
        std::atomic<std::uint32_t> drawnTick = 0;
        bool ffmpegNotFound = false;
        bool framePrepared = false;
        FILE* pipe = nullptr;
    };
}  // namespace IWXMVM::Components
