#include "StdInclude.hpp"
#include "CaptureManager.hpp"
#include "ExrSequence.hpp"

#include "Mod.hpp"
#include "Components/Tracking.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#include "Components/QualityLogic.hpp"
#include "Components/Rewinding.hpp"
#include "Components/Playback.hpp"
#include "Components/SurfaceDepth.hpp"
#include "Components/TexturePack.hpp"
#include "Graphics/Graphics.hpp"
#include "Utilities/PathUtils.hpp"
#include "Setup/Folders.hpp"
#include "UI/Toasts.hpp"
#include "D3D9.hpp"
#include "D3D11.hpp"
#include "Renderer.hpp"
#include "Events.hpp"
#include "ReShade.hpp"

namespace IWXMVM::Components
{
    namespace
    {
        // A D3D11 game's frame is read back by D3D11::ReadFrame, in Present, instead of the D3D9 surfaces below
        bool IsD3D11()
        {
            return Renderer::GetApi() == Types::GraphicsApi::D3D11;
        }

        // the order of the channels the frames are piped to ffmpeg in
        std::string_view GetInputPixelFormat()
        {
            return IsD3D11() ? D3D11::GetFramePixelFormat() : "bgra";
        }
    }  // namespace

    // (a pass's files' name, below)
    std::string PassFileStem(const Components::CaptureSettings& captureSettings, std::size_t passIndex,
                             const char* separator);


    namespace
    {
        // The next take's folder: take0000, take0001, ... the first that isn't there
        std::filesystem::path NextTakeDirectory(const std::filesystem::path& base)
        {
            std::error_code error;
            for (int number = 0; number < 100000; ++number)
            {
                auto take = base / std::format("take{:04}", number);
                if (!std::filesystem::exists(take, error))
                    return take;
            }
            return base / "take";
        }

        // An EXR stream's folder in a take: its number and name (1fullframeEXR, 6depthEXR), the number being its place in
        // the list of streams, as hlae-ae-tool's "6depthEXR" is the sixth of its author's
        std::string TakeStreamName(const Components::CaptureSettings& settings, std::size_t passIndex)
        {
            std::string plain = "fullframe";
            if (!settings.passes.empty() && passIndex < settings.passes.size())
            {
                plain.clear();
                for (const char c : Components::GetPassName(settings.passes[passIndex]))
                    if (std::isalnum(static_cast<unsigned char>(c)))
                        plain += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            return std::format("{}{}EXR", passIndex + 1, plain);
        }

        // A view as a row of the camera file, in HLAE's: the game's own units and axes (BO2's are Source's: x forward,
        // y left, z up, angles in degrees), the rotations as pitch about y, yaw about z and roll about x
        // (HLAE's yRotation, zRotation and xRotation), and the field of view as the horizontal angle of the picture
        // itself (the After Effects tool turns it into a zoom with the composition's width, 960 / tan(fov / 2) for 1920)
        std::array<double, 8> CameraRow(double time, const Components::Tracking::View& view)
        {
            const double radians = 57.29577951308232;
            const glm::dvec3 forward(view.axis[0]);
            const glm::dvec3 up(view.axis[2]);
            const double yaw = std::atan2(forward.y, forward.x);
            const double pitch = std::asin(std::clamp(-forward.z, -1.0, 1.0));
            // (the up of a view that isn't rolled, and the left of it)
            const glm::dvec3 plainLeft(-std::sin(yaw), std::cos(yaw), 0.0);
            const glm::dvec3 plainUp(std::sin(pitch) * std::cos(yaw), std::sin(pitch) * std::sin(yaw), std::cos(pitch));
            const double roll = std::atan2(-glm::dot(up, plainLeft), glm::dot(up, plainUp));
            const double fov = 2.0 * std::atan(static_cast<double>(view.tanHalfFovX)) * radians;
            return {time,
                    static_cast<double>(view.position.x),
                    static_cast<double>(view.position.y),
                    static_cast<double>(view.position.z),
                    roll * radians,
                    pitch * radians,
                    yaw * radians,
                    fov};
        }

        // HLAE's camera motion data (what mirv_camio writes, version 2): a header, then a row a frame. The header is
        // four lines and the rows follow at once, which is what the After Effects tool reads (it skips four lines, and
        // would take a fifth "DATA" line for a row and stop on it)
        bool WriteCamFile(const std::filesystem::path& path, const std::vector<std::array<double, 8>>& rows)
        {
            std::ofstream file(path, std::ios::trunc);
            if (!file)
                return false;
            file << "advancedfx Cam\nversion 2\nscaleFov none\n"
                    "channels time xPosition yPosition zPosition xRotation yRotation zRotation fov\n";
            for (const auto& row : rows)
                file << std::format("{:.6f} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f} {:.6f}\n", row[0], row[1], row[2],
                                    row[3], row[4], row[5], row[6], row[7]);
            return static_cast<bool>(file);
        }
    }  // namespace

    std::string_view CaptureManager::GetOutputFormatLabel(OutputFormat outputFormat)
    {
        switch (outputFormat)
        {
            case OutputFormat::Video:
                return "Video";
            case OutputFormat::CameraData:
                return "Camera Data";
            case OutputFormat::ImageSequence:
                return "Image Sequence";
            case OutputFormat::ExrSequence:
                return "EXR Sequence";
            default:
                return "Unknown Output Format";
        }
    }

    std::string_view CaptureManager::GetVideoCodecLabel(VideoCodec codec)
    {
        switch (codec)
        {
            case VideoCodec::Prores4444XQ:
                return "Prores 4444 XQ";
            case VideoCodec::Prores4444:
                return "Prores 4444";
            case VideoCodec::Prores422HQ:
                return "Prores 422 HQ";
            case VideoCodec::Prores422:
                return "Prores 422";
            case VideoCodec::Prores422LT:
                return "Prores 422 LT";
            default:
                return "Unknown Video Codec";
        }
    }

    void CaptureManager::Initialize()
    {
        // Set r_smp_backend to 0. 
        // This should ensure that there are no separate threads for game logic and rendering
        // which frees us from having to do synchronizations for our recording code.
        auto r_smp_backend = Mod::GetGameInterface()->GetDvar("r_smp_backend");
        if (!r_smp_backend.has_value())
        {
            LOG_ERROR("Could not set r_smp_backend; dvar not found");
        }
        else
        {
            r_smp_backend.value().value->int32 = false;
        }

        D3DSURFACE_DESC bbDesc = {};
        if (IsD3D11())
        {
            // (the UI initializes inside the game's first Present, where the back buffer is known)
            const auto size = D3D11::GetBackBufferSize();
            if (!size)
            {
                LOG_ERROR("The back buffer's size isn't known. Capture resolution not found.");
                return;
            }
            bbDesc.Width = static_cast<UINT>(size->x);
            bbDesc.Height = static_cast<UINT>(size->y);
        }
        else
        {
            IDirect3DDevice9* device = D3D9::GetDevice();

            if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
            {
                LOG_ERROR("Failed to capture backbuffer. Capture resolution not found.");
                return;
            }

            if (FAILED(backBuffer->GetDesc(&bbDesc)))
            {
                LOG_ERROR("Failed to get backbuffer description. Capture resolution not found.");
                return;
            }

            backBuffer->Release();
            backBuffer = nullptr;
        }

        const Resolution backBufferResolution = {
            static_cast<std::int32_t>(bbDesc.Width),
            static_cast<std::int32_t>(bbDesc.Height),
        };

        // The UI initializes again whenever the game resets its device, as it does when switching render sizes
        // for a capture, so the settings are kept from then on. The back buffer only is the window's size when no
        // capture renders at another one.
        if (initialized)
        {
            // (nor while the view is drawn in the capture's shape, see UpdatePreviewSize)
            if (!switchingRenderSize && !switchingBack && !renderSizeChanged && !previewSize &&
                backBufferResolution != gameResolution)
            {
                if (!captureSettings.renderResolution && captureSettings.resolution == gameResolution)
                    captureSettings.resolution = backBufferResolution;
                gameResolution = backBufferResolution;
            }
            return;
        }
        initialized = true;
        gameResolution = backBufferResolution;

        captureSettings = {
            0,
            0,
            OutputFormat::Video, 
            VideoCodec::Prores4444,
            gameResolution,
            250
        };

        auto& outputDirectory = PreferencesConfiguration::Get().captureOutputDirectory;
        if (outputDirectory.empty())
        {
            outputDirectory = PathUtils::GetModPath() / "recordings";
        }

        Events::RegisterListener(EventType::OnDemoBoundsDetermined, [&]() {
            if (captureSettings.startTick == 0 || captureSettings.endTick == 0)
            {
                auto endTick = Mod::GetGameInterface()->GetDemoInfo().endTick;
                captureSettings.startTick = static_cast<int32_t>(endTick * 0.1);
                captureSettings.endTick = static_cast<int32_t>(endTick * 0.9);
            }
        });

        Events::RegisterListener(EventType::OnFrame, [&]() { OnRenderFrame(); });
    }

    void CaptureManager::CaptureFrame()
    {
        framePrepared = false;

        // before the frames of the rewind it starts, which would be followed by the last second again
        if (demoEnded.exchange(false))
        {
            StopEarly(CaptureWatch::Stop::DemoEnded);
            return;
        }

        // the frames of a rewind or a skip, like the one to the start tick, aren't captured, and with a render thread
        // neither are the frames the game built before the capture or during the rewind (see OnFrameHandedOver)
        if (reportsFrameHandOver ? drawnFrame < 0 : Rewinding::IsRewinding() || holdingStart)
            return;
        // nor those of a game's own seek (T6's theater plays on fast to the start tick)
        if (Mod::GetGameInterface()->IsDemoSeeking())
            return;
        // with the shutter, only the last of a recorded frame's frames (the others are blended into it, see D3D11)
        if (const auto role = GetShutterRole(); role && !role->last)
            return;

        const auto passIndex = GetCurrentPassIndex();
        // (a pass's settle frames are drawn, not recorded: the next frame's pass follows from the count)
        const bool settling = MultiPassEnabled() && !reportsFrameHandOver && passSettle > 0;
        if (settling && passSlot.load() % (passSettle + 1) != passSettle)
        {
            ++passSlot;
            return;
        }
        // (whether ReShade drew its effects in the frame captured now: not while it loads them, see RestartLogic)
        const auto drewEffects = ReShade::TakeDrewEffects();
        if (expectsReShade && !drewEffects && (!MultiPassEnabled() || captureSettings.passes[passIndex].useReshade))
            ++framesWithoutReShade;

        FILE* outputPipe = pipe;
        if (MultiPassEnabled())
        {
            GFX::GraphicsManager::Get().DrawShaderForPassIndex(passIndex);

            outputPipe = captureSettings.passes[passIndex].pipe;
        }

        if (exrActive)
        {
            // an EXR capture: the frame is handed to the thread that writes the files, not piped to ffmpeg
            const auto type = MultiPassEnabled() ? captureSettings.passes[passIndex].type : PassType::Default;
            const auto kind = (type == PassType::Matte || type == PassType::EffectsMatte) ? ExrSequence::Kind::Matte
                              : (type == PassType::Depth || type == PassType::Normal) ? ExrSequence::Kind::Data
                                                                                      : ExrSequence::Kind::Colour;
            // (a take's streams have a folder each, and numbers from 0 as HLAE's do; else one folder, a stream's files by name)
            const auto nextPath = [&]() {
                if (exrFrames.size() <= passIndex)
                    exrFrames.resize(passIndex + 1, 0);
                const auto number = exrFrames[passIndex]++;
                return takeActive ? captureDirectory / TakeStreamName(captureSettings, passIndex) /
                                        std::format("{:05}.exr", number)
                                  : captureDirectory / std::format("{}_{:06}.exr",
                                                                   PassFileStem(captureSettings, passIndex, "_"),
                                                                   number + 1);
            };
            // (Depth and Normals as the GPU worked them out, floats: when D3D11 has them, else from the picture)
            bool written = false;
            if (type == PassType::Depth || type == PassType::Normal)
                written = D3D11::ReadDataFrame([&](const float* pixels, std::uint32_t rowPitch, std::uint32_t width,
                                                   std::uint32_t height) {
                    ExrSequence::Frame frame;
                    const auto rowFloats = static_cast<std::size_t>(width) * 4;
                    frame.floats.resize(rowFloats * height);
                    for (std::uint32_t row = 0; row < height; ++row)
                        std::memcpy(frame.floats.data() + static_cast<std::size_t>(row) * rowFloats,
                                    reinterpret_cast<const std::uint8_t*>(pixels) + static_cast<std::size_t>(row) * rowPitch,
                                    rowFloats * sizeof(float));
                    frame.width = static_cast<std::int32_t>(width);
                    frame.height = static_cast<std::int32_t>(height);
                    frame.outWidth = captureSettings.resolution.width;
                    frame.outHeight = captureSettings.resolution.height;
                    frame.kind = type == PassType::Depth ? ExrSequence::Kind::DepthFloat : ExrSequence::Kind::NormalFloat;
                    frame.fullFloat = true;
                    frame.path = nextPath();
                    ExrSequence::Write(std::move(frame));
                });
            if (!written)
                written = D3D11::ReadFrame([&](const std::uint8_t* pixels, std::uint32_t rowPitch, std::uint32_t width,
                                               std::uint32_t height) {
                    ExrSequence::Frame frame;
                    const auto rowBytes = static_cast<std::size_t>(width) * 4;
                    frame.bytes.resize(rowBytes * height);
                    for (std::uint32_t row = 0; row < height; ++row)
                        std::memcpy(frame.bytes.data() + static_cast<std::size_t>(row) * rowBytes,
                                    pixels + static_cast<std::size_t>(row) * rowPitch, rowBytes);
                    frame.width = static_cast<std::int32_t>(width);
                    frame.height = static_cast<std::int32_t>(height);
                    frame.bgra = GetInputPixelFormat() == "bgra";
                    frame.outWidth = captureSettings.resolution.width;
                    frame.outHeight = captureSettings.resolution.height;
                    frame.kind = kind;
                    frame.fullFloat = captureSettings.exrFloat32;
                    frame.path = nextPath();
                    ExrSequence::Write(std::move(frame));
                });
            if (!written)
            {
                LOG_ERROR("Failed to read the frame back");
                StopCapture();
                return;
            }
        }
        else if (IsD3D11())
        {
            const auto written = D3D11::ReadFrame([&](const std::uint8_t* pixels, std::uint32_t rowPitch,
                                                       std::uint32_t width, std::uint32_t height) {
                const auto rowBytes = static_cast<std::size_t>(width) * 4;
                if (rowPitch == rowBytes)
                {
                    std::fwrite(pixels, rowBytes * height, 1, outputPipe);
                    return;
                }
                for (std::uint32_t row = 0; row < height; ++row)
                    std::fwrite(pixels + static_cast<std::size_t>(row) * rowPitch, rowBytes, 1, outputPipe);
            });
            if (!written)
            {
                LOG_ERROR("Failed to read the frame back");
                StopCapture();
                return;
            }
        }
        else
        {
        IDirect3DDevice9* device = D3D9::GetDevice();

        if (FAILED(device->StretchRect(backBuffer, NULL, downsampledRenderTarget, NULL, D3DTEXF_NONE)))
        {
            LOG_ERROR("Failed to copy data from backbuffer to render target");
            StopCapture();
            return;
        }

        if (FAILED(device->GetRenderTargetData(downsampledRenderTarget, tempSurface)))
        {
            LOG_ERROR("Failed copy render target data to surface");
            StopCapture();
            return;
        }

        D3DLOCKED_RECT lockedRect = {};
        if (FAILED(tempSurface->LockRect(&lockedRect, nullptr, 0)))
        {
            LOG_ERROR("Failed to lock surface");
            StopCapture();
            return;
        }

        const auto surfaceByteSize = screenDimensions.width * screenDimensions.height * 4;
        std::fwrite(lockedRect.pBits, surfaceByteSize, 1, outputPipe);

        if (FAILED(tempSurface->UnlockRect()))
        {
            LOG_ERROR("Failed to unlock surface");
            StopCapture();
            return;
        }
        }

        // a take's camera: the view of each frame recorded, once (by the first of its passes)
        if (takeActive && passIndex == 0)
        {
            if (const auto view = Tracking::GetView())
                camSamples.push_back(CameraRow(static_cast<double>(camSamples.size()) /
                                                   std::max(captureSettings.framerate, 1),
                                               *view));
            else
            {
                static bool told = false;
                if (!std::exchange(told, true))
                    LOG_WARN("A take's camera: the game gave no view for a frame; the camera file skips such frames");
            }
        }

        if (capturedFrameCount == 0)
        {
            const auto pack = TexturePack::GetStats();
            firstFrame = {.packSwaps = pack.swaps,
                          .packLeft = pack.drawnLeft,
                          .surfaceDraws = SurfaceDepth::GetStats().mapDraws,
                          .surfaceLeft = SurfaceDepth::GetLoad().drawn};
        }
        if (passIndex == 0)
        {
            const auto tick = Playback::GetTimelineTick();
            if (firstFrameTick < 0)
                firstFrameTick = tick;
            lastFrameTick = tick;
        }
        capturedFrameCount++;
        if (settling)
            ++passSlot;

        // a multi-pass capture ends after its last pass, so that every pass gets the same frames
        const auto wroteAllPasses = !MultiPassEnabled() || passIndex == captureSettings.passes.size() - 1;
        const auto currentTick = Playback::GetTimelineTick();
        if (!Rewinding::IsRewinding() && currentTick > captureSettings.endTick && wroteAllPasses)
        {
            StopCapture();
            return;
        }

        const auto stallFrames = CaptureWatch::GetStallFrames(
            captureSettings.framerate, captureSettings.passes.size() * static_cast<std::size_t>(passSettle + 1));
        if (const auto stop = CaptureWatch::Advance(watch, currentTick, Playback::GetTimelineEnd(), stallFrames);
            stop != CaptureWatch::Stop::None)
            StopEarly(stop);
    }

    void CaptureManager::StopEarly(CaptureWatch::Stop stop)
    {
        const auto reason = CaptureWatch::Describe(stop, UI::Toasts::FormatTime(Playback::GetTimelineTick()));
        LOG_WARN("{0} (end tick {1})", reason, captureSettings.endTick);
        StopCapture();
        UI::Toasts::Show(reason);
    }

    void CaptureManager::OnDemoEnd()
    {
        if (isCapturing)
            demoEnded = true;
    }

    void CaptureManager::PrepareFrame()
    {
        if (!isCapturing.load())
        	return;

        // with a render thread the passes are set when a frame is built and handed over, see OnFrameHandedOver
        if (MultiPassEnabled() && !reportsFrameHandOver)
            Rendering::SetVisiblePass(captureSettings.passes[GetCurrentPassIndex()]);

        framePrepared = true;
    }

    std::size_t CaptureManager::GetCurrentPassIndex() const
    {
        if (!MultiPassEnabled())
            return 0;

        if (!reportsFrameHandOver && passSettle > 0)
            return static_cast<std::size_t>(passSlot.load() / (passSettle + 1)) % captureSettings.passes.size();
        const auto frame = reportsFrameHandOver ? std::max(drawnFrame, 0) : capturedFrameCount;
        return static_cast<std::size_t>(frame) % captureSettings.passes.size();
    }

    std::int32_t CaptureManager::GetPassSetFrames() const
    {
        if (!MultiPassEnabled())
            return 1;
        return static_cast<std::int32_t>(captureSettings.passes.size()) * (passSettle + 1);
    }

    bool CaptureManager::PassTimeAdvances() const
    {
        if (!isCapturing || !MultiPassEnabled() || reportsFrameHandOver)
            return true;
        return passSlot.load() % GetPassSetFrames() == 0;
    }

    void CaptureManager::OnFrameHandedOver()
    {
        reportsFrameHandOver = true;

        const auto frame = isCapturing && builtFrameGeneration == captureGeneration ? builtFrame : -1;
        handedOverFrame = frame;
        handedOverTick = Playback::GetTimelineTick();

        // the render thread waits for this frame now, so what only it reads, like the materials it skips, is set for
        // the frame's pass
        if (frame >= 0 && MultiPassEnabled())
            Rendering::SetVisiblePass(
                captureSettings.passes[static_cast<std::size_t>(frame) % captureSettings.passes.size()]);
    }

    CaptureManager::ShutterPlan CaptureManager::GetShutterPlan() const
    {
        // the game moves on in whole milliseconds: a frame's time (as OnGameFrame), the shutter's, and the part of a
        // frame its samples step through, at least 1 ms apart
        const auto& shutter = captureSettings.shutter;
        const auto frameTime = std::max(1000 / std::max(captureSettings.framerate, 1), 1);
        const auto exposure =
            std::clamp(static_cast<std::int32_t>(std::lround(shutter.seconds * 1000.0f)), 1, frameTime * MAX_SHUTTER_FRAMES);
        const auto window = std::min(exposure, frameTime);
        ShutterPlan plan;
        plan.count = std::clamp(shutter.samples, 1, window);
        plan.step = window / plan.count;
        plan.firstStep = frameTime - (plan.count - 1) * plan.step;
        plan.exposureFrames = static_cast<float>(exposure) / static_cast<float>(frameTime);
        return plan;
    }

    bool CaptureManager::IsShutterCapturing() const
    {
        return isCapturing && captureSettings.shutter.enabled && !MultiPassEnabled() && reportsFrameHandOver &&
               (Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_Shutter);
    }

    std::optional<CaptureManager::ShutterRole> CaptureManager::GetShutterRole() const
    {
        const auto frame = drawnFrame;
        if (!IsShutterCapturing() || frame < 0)
            return std::nullopt;
        const auto plan = GetShutterPlan();
        ShutterRole role;
        role.count = plan.count;
        role.subframe = frame % plan.count;
        role.last = role.subframe == plan.count - 1;
        role.recordedFrame = frame / plan.count;
        role.exposureFrames = plan.exposureFrames;
        return role;
    }

    void CaptureManager::OnFrameDrawn()
    {
        drawnFrame = handedOverFrame;
        drawnTick = handedOverTick.load();
    }

    std::uint32_t CaptureManager::GetDrawnTick() const
    {
        return reportsFrameHandOver ? drawnTick.load() : Playback::GetTimelineTick();
    }

    std::optional<Resolution> GetBackBufferSize()
    {
        if (IsD3D11())
        {
            const auto size = D3D11::GetBackBufferSize();
            if (!size)
                return std::nullopt;
            return Resolution{static_cast<std::int32_t>(size->x), static_cast<std::int32_t>(size->y)};
        }
        IDirect3DSurface9* surface = nullptr;
        if (FAILED(D3D9::GetDevice()->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &surface)))
            return std::nullopt;

        D3DSURFACE_DESC desc = {};
        const auto result = surface->GetDesc(&desc);
        surface->Release();
        if (FAILED(result))
            return std::nullopt;
        return Resolution{static_cast<std::int32_t>(desc.Width), static_cast<std::int32_t>(desc.Height)};
    }

    std::vector<Resolution> CaptureManager::GetRenderResolutions() const
    {
        std::vector<Resolution> resolutions;
        if (!(Mod::GetGameInterface()->GetSupportedFeatures() & Types::Features_RenderSize))
            return resolutions;

        // 16:9 from 1080p to 4K, the wide ones (21:9, and cinema's 2K and 4K, flat and scope), and a phone's upright;
        // any size of them, whatever the screen is (the game renders at it, its window scaled into the screen's)
        for (const auto resolution :
             {Resolution{1920, 1080}, Resolution{2560, 1440}, Resolution{3840, 2160}, Resolution{2560, 1080},
              Resolution{3440, 1440}, Resolution{3840, 1600}, Resolution{5120, 2160}, Resolution{2048, 1080},
              Resolution{2048, 858}, Resolution{4096, 2160}, Resolution{4096, 1716}, Resolution{1080, 1920},
              Resolution{2160, 3840}})
        {
            if (!(resolution == gameResolution))
                resolutions.push_back(resolution);
        }
        return resolutions;
    }

    void CaptureManager::OnRenderFrame()
    {
        if (restart)
            AdvanceRestart();
        else
            UpdatePreviewSize();
    }

    void CaptureManager::UpdatePreviewSize()
    {
        if (!IsD3D11() || !initialized || IsCapturing() || switchingRenderSize || switchingBack || renderSizeChanged ||
            gameResolution.width <= 0 || gameResolution.height <= 0)
            return;
        const auto game = Mod::GetGameInterface();
        if (!game)
            return;
        std::optional<Resolution> wanted;
        if (const auto& render = captureSettings.renderResolution;
            render && render->width > 0 && render->height > 0 && game->GetGameState() == Types::GameState::InDemo)
        {
            const auto shape = static_cast<float>(render->width) / static_cast<float>(render->height);
            const auto own = static_cast<float>(gameResolution.width) / static_cast<float>(gameResolution.height);
            // (another shape than the window's: as wide or as high as the window, whichever fits)
            if (std::abs(shape - own) > 0.01f)
            {
                Resolution fitted{gameResolution.width,
                                  static_cast<std::int32_t>(std::lround(gameResolution.width / shape))};
                if (fitted.height > gameResolution.height)
                    fitted = {static_cast<std::int32_t>(std::lround(gameResolution.height * shape)),
                              gameResolution.height};
                fitted.width = std::max(fitted.width & ~1, 2);
                fitted.height = std::max(fitted.height & ~1, 2);
                wanted = fitted;
            }
        }
        if (wanted == previewSize)
            return;
        if (!game->SetRenderSize(wanted ? std::optional(std::make_pair(wanted->width, wanted->height)) : std::nullopt))
        {
            // (it can't: not asked again for this size)
            previewSize = wanted;
            return;
        }
        LOG_INFO("The view is drawn at {} now, the shape the capture renders at",
                 wanted ? wanted->ToString() : gameResolution.ToString() + " (the window's own)");
        previewSize = wanted;
    }

    void CaptureManager::StartRestart(RestartLogic::Kind kind)
    {
        restart = RestartLogic::Start(kind, GetTickCount64(), (IsD3D11() ? D3D11::GetResetCount() : D3D9::GetResetCount()));
        restart->reshadeTimeout = reshadeTimeout.value_or(RestartLogic::RESHADE_TIMEOUT_MS);
        restart->holdTimeout = holdTimeout.value_or(RestartLogic::HOLD_TIMEOUT_MS);
        std::lock_guard lock(restartsMutex);
        restartScreen = RestartLogic::GetScreen(*restart, RestartLogic::Step::Held, restart->created);
    }

    bool CaptureManager::AskForRestart(RestartLogic::Kind kind)
    {
        switch (kind)
        {
            case RestartLogic::Kind::Capture:
                if (!Mod::GetGameInterface()->SetRenderSize(std::make_pair(switchTarget.width, switchTarget.height)))
                {
                    LOG_ERROR("The game can't render at {0}", switchTarget.ToString());
                    return false;
                }
                LOG_INFO("Switching to {0} for the capture", switchTarget.ToString());
                return true;
            case RestartLogic::Kind::Back:
                return Mod::GetGameInterface()->SetRenderSize(std::nullopt);
            default:
                return Mod::GetGameInterface()->SetSunShadowMapSize(shadowSize, true);
        }
    }

    void CaptureManager::CancelRestart()
    {
        restart.reset();
        D3D9::ReleaseWindowPicture();
        switchingRenderSize = false;
        switchingBack = false;
        switchingShadows = false;
        renderSizeChanged = false;
    }

    void CaptureManager::AdvanceRestart()
    {
        using RestartLogic::Kind;
        using RestartLogic::Step;
        const auto kind = restart->kind;
        const auto changed = kind == Kind::Shadows ? Mod::GetGameInterface()->GetSunShadowMapSize() == shadowSize
                                                   : GetBackBufferSize() == switchTarget;
        const auto reload = ReShade::GetReload();
        const auto now = GetTickCount64();
        const auto step = RestartLogic::Advance(*restart, now,
                                                {.resets = (IsD3D11() ? D3D11::GetResetCount() : D3D9::GetResetCount()),
                                                 .changed = changed,
                                                 .moving = Rewinding::IsRewinding(),
                                                 .reshade = {.present = reload.present,
                                                             .effectsOn = reload.effectsOn,
                                                             .loading = reload.loading,
                                                             .framesSince = reload.framesSince},
                                                 .pack = TexturePack::GetLoad(),
                                                 .surface = SurfaceDepth::GetLoad()});
        {
            std::lock_guard lock(restartsMutex);
            restartScreen = RestartLogic::GetScreen(*restart, step, now);
        }
        if (step == Step::Ask)
        {
            if (restart->heldMs)
                LOG_INFO("ReShade loaded its effects: the renderer restarts after {} ms", restart->heldMs);
            // (the loading screen has been drawn by now, so the picture has it)
            D3D9::KeepWindowPicture();
            if (!AskForRestart(kind))
                CancelRestart();
            return;
        }
        if (restart->gameDone)
            D3D9::OnWindowPictureOutOfDate();
        if (step == Step::AtStart)
        {
            // what the first frame draws is what Pack and Surface depth have to have, so the capture goes to its start
            // tick now; still switching until they do. (A file that won't open ends it here and switches back.)
            expectsReShade = ReShade::IsDrawingEffects();
            holdingStart = true;
            BeginCapture();
            return;
        }
        if (step != Step::Done && step != Step::GameTimedOut)
            return;

        const auto ended = *restart;
        restart.reset();
        D3D9::ReleaseWindowPicture();
        RecordRestart(ended, step);
        switch (kind)
        {
            case Kind::Capture:
                if (step == Step::GameTimedOut)
                {
                    LOG_ERROR("The game didn't switch to {0} for the capture", switchTarget.ToString());
                    switchingRenderSize = false;
                    StopCapture();
                    break;
                }
                holdingStart = false;
                // still switching until the capture has started, for whoever waits for it on another thread
                switchingRenderSize = false;
                for (const auto& [load, name] : {std::pair(ended.pack, "Pack"), std::pair(ended.surface, "Surface depth")})
                    if (load.timedOut)
                        UI::Toasts::Show(RestartLogic::DescribeNotReady(name));
                break;
            case Kind::Back:
                switchingBack = false;
                break;
            case Kind::Shadows:
                switchingShadows = false;
                break;
        }
    }

    void CaptureManager::RecordRestart(const RestartLogic::Wait& wait, RestartLogic::Step end)
    {
        using RestartLogic::Step;
        const auto now = GetTickCount64();
        const auto gameDone = wait.gameDone.value_or(now);
        const auto took = [](const RestartLogic::LoadWait& load) {
            return load.on && load.started && load.done ? static_cast<std::uint32_t>(*load.done - *load.started) : 0;
        };
        RestartRecord record{
            .kind = wait.kind,
            .label = GetRestartLabel(),
            .end = end,
            .heldMs = wait.heldMs,
            .gameMs = static_cast<std::uint32_t>(gameDone - wait.started),
            .reshadeMs = static_cast<std::uint32_t>(wait.reshadeDone.value_or(gameDone) - gameDone),
            .packMs = took(wait.pack),
            .surfaceMs = took(wait.surface),
            .waitedForReShade = wait.waitsForReShade,
            .waitedForPack = wait.pack.on,
            .waitedForSurface = wait.surface.on,
            .reshadeTimedOut = wait.reshadeTimedOut,
            .packTimedOut = wait.pack.timedOut,
            .surfaceTimedOut = wait.surface.timedOut,
            .screenFrames = wait.screenFrames,
        };
        const auto describe = [](bool waited, bool timedOut, std::string_view name, std::uint32_t ms) {
            return !waited    ? std::string{}
                   : timedOut ? std::format(", {} out of time after {} ms", name, ms)
                              : std::format(", {} {} ms", name, ms);
        };
        const auto waits = describe(wait.waitsForReShade, wait.reshadeTimedOut, "ReShade", record.reshadeMs) +
                           describe(wait.pack.on, wait.pack.timedOut, "Pack", record.packMs) +
                           describe(wait.surface.on, wait.surface.timedOut, "Surface depth", record.surfaceMs);
        const auto held = wait.heldMs ? std::format("held back {} ms for ReShade, ", wait.heldMs) : "";
        if (end == Step::Done)
            LOG_INFO("Restarted the renderer ({}): {}the game {} ms{}, the screen drawn in {} frames", record.label, held,
                     record.gameMs, waits, record.screenFrames);
        else
            LOG_WARN("The renderer's restart ({}) didn't finish in {} s", record.label,
                     RestartLogic::GAME_TIMEOUT_MS / 1000);

        std::lock_guard lock(restartsMutex);
        restarts.push_back(std::move(record));
        if (restarts.size() > 8)
            restarts.erase(restarts.begin());
    }

    std::vector<CaptureManager::RestartRecord> CaptureManager::GetRestarts() const
    {
        std::lock_guard lock(restartsMutex);
        return restarts;
    }

    void CaptureManager::SetRestartTimeouts(std::optional<std::uint64_t> reshadeMs, std::optional<std::uint64_t> holdMs)
    {
        reshadeTimeout = reshadeMs;
        holdTimeout = holdMs;
    }

    RestartLogic::Screen CaptureManager::GetRestartScreen() const
    {
        std::lock_guard lock(restartsMutex);
        return restartScreen;
    }

    std::string CaptureManager::GetRestartLabel() const
    {
        if (switchingShadows)
            return RestartLogic::GetLabel(RestartLogic::Kind::Shadows, shadowName);
        return RestartLogic::GetLabel(
            switchTarget == gameResolution ? RestartLogic::Kind::Back : RestartLogic::Kind::Capture,
            switchTarget.ToString());
    }

    void CaptureManager::OnRestartScreenDrawn()
    {
        if (restart)
            ++restart->screenFrames;
    }

    void CaptureManager::RestartForShadows(std::int32_t size, std::string_view name)
    {
        if (IsRestarting() || isCapturing)
            return;

        // (before the restart is asked for, whose reset it waits for)
        shadowSize = size;
        shadowName = name;
        StartRestart(RestartLogic::Kind::Shadows);
        switchingShadows = true;
    }

    int32_t CaptureManager::OnGameFrame()
    {
        const auto frameTime = 1000 / GetCaptureSettings().framerate;

        // no frames are captured meanwhile, see CaptureFrame
        if (Rewinding::IsRewinding())
        {
            builtFrame = -1;
            return frameTime;
        }

        // time holds at the start tick until what draws it is back, see AdvanceRestart
        if (holdingStart)
        {
            builtFrame = -1;
            return 0;
        }

        if (!reportsFrameHandOver)
            return !MultiPassEnabled() || GetCurrentPassIndex() == 0 ? frameTime : 0;

        // the frames built since the capture began are numbered from 0, see OnFrameHandedOver
        if (const auto generation = captureGeneration.load(); builtFrameGeneration != generation)
        {
            builtFrameGeneration = generation;
            nextBuiltFrame = 0;
        }
        builtFrame = nextBuiltFrame++;
        // with the shutter, a recorded frame's frames: the first moves on to the shutter's opening, the others step
        // through it (see GetShutterPlan)
        if (IsShutterCapturing())
        {
            const auto plan = GetShutterPlan();
            return builtFrame % plan.count == 0 ? plan.firstStep : plan.step;
        }
        if (!MultiPassEnabled())
            return frameTime;

        // time moves on in the frame of the first pass, and the game reads whether to draw the gun while it builds
        const auto passIndex = static_cast<std::size_t>(builtFrame) % captureSettings.passes.size();
        Rendering::SetVisibleElementsOfScene(captureSettings.passes[passIndex]);
        return passIndex == 0 ? frameTime : 0;
    }

    void CaptureManager::ToggleCapture()
    {
        if (!isCapturing)
        {
            StartCapture();
        }
        else
        {
            StopCapture();
        }
    }

    // where Iris Studio puts the FFmpeg it downloads, its folder before Iris Studio, where the codmvm launcher puts it,
    // else the one a release of the plugin brings (the game's Plugins\T6iris, or beside the game); codmvm's place when
    // none has it
    std::filesystem::path GetFFmpegPath()
    {
        auto places = Setup::FFmpegPlaces(std::filesystem::path(getenv("LOCALAPPDATA")),
                                          std::filesystem::path(getenv("APPDATA")));
        const auto game = std::filesystem::path(PathUtils::GetCurrentGameDirectory());
        places.insert(places.end() - 1, game / "Plugins" / "T6iris" / "ffmpeg.exe");
        places.insert(places.end() - 1, game / "ffmpeg.exe");
        std::error_code error;
        for (const auto& place : places)
            if (std::filesystem::exists(place, error))
                return place;
        return places.back();
    }

    // a pass's files by its number (from 1) and stream: "Pass 2 - Green screen", or "pass2_green_screen" with "_"; a
    // single pass's "Pass 0" ("output_0") as before
    std::string PassFileStem(const Components::CaptureSettings& captureSettings, std::size_t passIndex,
                             const char* separator)
    {
        const bool underscores = std::string_view(separator) == "_";
        if (captureSettings.passes.empty() || passIndex >= captureSettings.passes.size())
            return underscores ? std::format("output_{}", passIndex) : std::format("Pass {}", passIndex);
        auto name = Components::GetPassName(captureSettings.passes[passIndex]);
        if (underscores)
        {
            std::string plain;
            for (const char c : name)
                if (std::isalnum(static_cast<unsigned char>(c)))
                    plain += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                else if (!plain.empty() && plain.back() != '_')
                    plain += '_';
            while (!plain.empty() && plain.back() == '_')
                plain.pop_back();
            return std::format("pass{}_{}", passIndex + 1, plain);
        }
        for (auto& c : name)
            if (c == '(' || c == ')')
                c = ' ';
        while (!name.empty() && name.back() == ' ')
            name.pop_back();
        return std::format("Pass {} - {}", passIndex + 1, name);
    }

    std::string GetFFmpegCommand(const Components::CaptureSettings& captureSettings, const std::filesystem::path& outputDirectory, const Resolution screenDimensions, std::size_t passIndex)
    {
        auto path = GetFFmpegPath();
        char shortPathBuf[MAX_PATH];
        std::string shortPath = path.string();
        if (GetShortPathName(path.string().c_str(), shortPathBuf, MAX_PATH) > 0)
            shortPath = shortPathBuf;
        // (a drive without short names keeps spaces in it, as "bo2_game_files - Copy": quoted, or cmd runs
        // "F:\Games\bo2_game_files" and nothing is recorded)
        if (shortPath.find(' ') != std::string::npos)
            shortPath = "\"" + shortPath + "\"";
        switch (captureSettings.outputFormat)
        {
            case OutputFormat::ImageSequence:
                return std::format(
                    "{} -f rawvideo -pix_fmt {} -s {}x{} -r {} -i - -q:v 0 "
                    "-vf scale={}:{} -fps_mode passthrough -y \"{}\\{}_%06d.tga\" 2>&1",
                    shortPath, GetInputPixelFormat(),
                    screenDimensions.width, screenDimensions.height, captureSettings.framerate,
                    captureSettings.resolution.width, captureSettings.resolution.height, outputDirectory.string(),
                    PassFileStem(captureSettings, passIndex, "_"));
            case OutputFormat::Video:
            {
                std::int32_t profile = 0;
                const char* pixelFormat = nullptr;
                switch (captureSettings.videoCodec.value())
                {
                    case VideoCodec::Prores4444XQ:
                        profile = 5;
                        pixelFormat = "yuv444p10le";
                        break;
                    case VideoCodec::Prores4444:
                        profile = 4;
                        pixelFormat = "yuv444p10le";
                        break;
                    case VideoCodec::Prores422HQ:
                        profile = 3;
                        pixelFormat = "yuv422p10le";
                        break;
                    case VideoCodec::Prores422:
                        profile = 2;
                        pixelFormat = "yuv422p10le";
                        break;
                    case VideoCodec::Prores422LT:
                        profile = 1;
                        pixelFormat = "yuv422p10le";
                        break;
                    default:
                        profile = 4;
                        pixelFormat = "yuv444p10le";
                        LOG_ERROR("Unsupported video codec. Choosing default ({})",
                                  static_cast<std::int32_t>(VideoCodec::Prores4444));
                        break;
                }

                const auto stem = PassFileStem(captureSettings, passIndex, " ");
                std::string filename = stem + ".mov";
                auto i = 0;
                while (std::filesystem::exists(outputDirectory / filename))
                {
                    filename = std::format("{}({}).mov", stem, ++i);
                }

                return std::format(
                    "{} -f rawvideo -pix_fmt {} -s {}x{} -r {} -i - -c:v prores -profile:v {} -q:v 1 "
                    "-pix_fmt {} -vf scale={}:{} -y \"{}\\{}\" 2>&1",
                    shortPath, GetInputPixelFormat(), screenDimensions.width, screenDimensions.height, captureSettings.framerate, profile,
                    pixelFormat, captureSettings.resolution.width, captureSettings.resolution.height, outputDirectory.string(), filename);
            }
            default:
                LOG_ERROR("Output format not supported");
                return "";
        }
    }

    void CaptureManager::StartCapture()
    {
        if (captureSettings.startTick >= captureSettings.endTick)
        {
            LOG_ERROR("Start tick must be less than end tick");
            return;
        }

        if (IsRestarting())
            return;

        const bool resizing =
            captureSettings.renderResolution.has_value() && GetBackBufferSize() != captureSettings.renderResolution;

        // the capture starts once the game renders at the size asked for, see OnRenderFrame
        // (the view's own size for the shape goes with the capture's: back after it, see UpdatePreviewSize)
        previewSize.reset();
        if (resizing)
        {
            switchTarget = captureSettings.renderResolution.value();
            StartRestart(RestartLogic::Kind::Capture);
            switchingRenderSize = true;
            renderSizeChanged = true;
            return;
        }
        expectsReShade = ReShade::IsDrawingEffects();
        BeginCapture();
    }

    void CaptureManager::BeginCapture()
    {
        // ensure output directory exists
        const auto& outputDirectory = PreferencesConfiguration::Get().captureOutputDirectory;
        if (!std::filesystem::exists(outputDirectory))
        {
            std::filesystem::create_directories(outputDirectory);
        }

        // a take: a folder of its own for the files, and the camera of each frame kept for its .cam file
        captureDirectory = outputDirectory;
        takeActive = captureSettings.hlaeTake;
        camSamples.clear();
        if (takeActive)
        {
            captureDirectory = NextTakeDirectory(outputDirectory);
            std::error_code error;
            std::filesystem::create_directories(captureDirectory, error);
            if (error)
            {
                LOG_ERROR("Couldn't make the take's folder {}: {}", captureDirectory.string(), error.message());
                takeActive = false;
                captureDirectory = outputDirectory;
            }
        }

        // skip to start tick
        auto currentTick = Playback::GetTimelineTick();
        Playback::SetTickDelta(captureSettings.startTick - currentTick, true);

        capturedFrameCount = 0;
        firstFrameTick = lastFrameTick = -1;
        captureBegan = std::chrono::steady_clock::now();
        passSlot = 0;
        passSettle = MultiPassEnabled() ? std::max(Mod::GetGameInterface()->GetPassSettleFrames(), 0) : 0;
        if (passSettle > 0)
            LOG_INFO("Multi-pass capture: each pass drawn {} frame(s) before it's recorded", passSettle);
        framesWithoutReShade = 0;
        ReShade::TakeDrewEffects();
        watch = {};
        demoEnded = false;
        handedOverFrame = -1;
        drawnFrame = -1;
        captureGeneration++;

        LOG_INFO("Starting capture at {0} ({1} fps)", captureSettings.resolution.ToString(), captureSettings.framerate);

        D3DSURFACE_DESC bbDesc = {};
        if (IsD3D11())
        {
            // passes draw each frame differently: a D3D11 game's by its own (the game's settle frames, D3D11.cpp's
            // Depth, Normal and players' passes)
            if (MultiPassEnabled() && passSettle == 0)
            {
                const auto why = "Passes can't be recorded in this game yet: remove them to record";
                LOG_ERROR("{}", why);
                UI::Toasts::Show(why);
                StopCapture();
                return;
            }
            const auto size = GetBackBufferSize();
            if (!size)
            {
                LOG_ERROR("The back buffer's size isn't known");
                StopCapture();
                return;
            }
            bbDesc.Width = static_cast<UINT>(size->width);
            bbDesc.Height = static_cast<UINT>(size->height);
        }
        else
        {
        IDirect3DDevice9* device = D3D9::GetDevice();

        if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)))
        {
            LOG_ERROR("Failed to capture backbuffer");
            StopCapture();
            return;
        }

        if (FAILED(backBuffer->GetDesc(&bbDesc)))
        {
            LOG_ERROR("Failed to get backbuffer description");
            StopCapture();
            return;
        }
        if (FAILED(device->CreateOffscreenPlainSurface(bbDesc.Width, bbDesc.Height, bbDesc.Format, D3DPOOL_SYSTEMMEM,
                                                       &tempSurface, nullptr)))
        {
            LOG_ERROR("Failed to create temporary surface");
            StopCapture();
            return;
        }

        if (FAILED(device->CreateRenderTarget(bbDesc.Width, bbDesc.Height, bbDesc.Format, D3DMULTISAMPLE_NONE, 0, FALSE,
            &downsampledRenderTarget, NULL)))
        {
            LOG_ERROR("Failed to create render target");
            StopCapture();
            return;
        }
        }

        screenDimensions.width = static_cast<std::int32_t>(bbDesc.Width);
        screenDimensions.height = static_cast<std::int32_t>(bbDesc.Height);

        const bool exr = captureSettings.outputFormat == OutputFormat::ExrSequence;
        if (exr && !IsD3D11())
        {
            const auto why = "EXR sequences can't be recorded in this game yet";
            LOG_ERROR("{}", why);
            UI::Toasts::Show(why);
            StopCapture();
            return;
        }
        if (!exr && !std::filesystem::exists(GetFFmpegPath()))
        {
            LOG_ERROR("ffmpeg is not present in the game directory");
            ffmpegNotFound = true;
            StopCapture();
            return;
        }
        ffmpegNotFound = false;

        if (exr)
        {
            // (no ffmpeg: the frames are written as EXR images, see CaptureFrame)
            exrFrames.assign(std::max<std::size_t>(captureSettings.passes.size(), 1), 0);
            if (takeActive)
                for (std::size_t i = 0; i < std::max<std::size_t>(captureSettings.passes.size(), 1); ++i)
                {
                    std::error_code error;
                    std::filesystem::create_directories(captureDirectory / TakeStreamName(captureSettings, i), error);
                }
            ExrSequence::Begin();
            exrActive = true;
            LOG_INFO("EXR capture: {} stream(s), written at {}, {}", std::max<std::size_t>(captureSettings.passes.size(), 1),
                     captureSettings.resolution.ToString(), captureSettings.exrFloat32 ? "32 bit float" : "16 bit half");
        }
        else if (captureSettings.passes.empty())
        {
            std::string ffmpegCommand = GetFFmpegCommand(captureSettings, captureDirectory, screenDimensions, 0);
            LOG_DEBUG("ffmpeg command: {}", ffmpegCommand);
            // (in quotes as a whole: cmd /c takes off the first and last, keeping the program's and the file's own)
            pipe = _popen(("\"" + ffmpegCommand + "\"").c_str(), "wb");
            if (!pipe)
            {
                LOG_ERROR("ffmpeg pipe open error");
                StopCapture();
                return;
            }
        }
        else
        {
            for (std::size_t i = 0; i < captureSettings.passes.size(); i++)
            {
                auto& pass = captureSettings.passes[i];

                std::string ffmpegCommand = GetFFmpegCommand(captureSettings, captureDirectory, screenDimensions, i);
                LOG_DEBUG("ffmpeg command: {}", ffmpegCommand);
                pass.pipe = _popen(("\"" + ffmpegCommand + "\"").c_str(), "wb");
                if (!pass.pipe)
                {
                    LOG_ERROR("ffmpeg pipe open error");
                    StopCapture();
                    return;
                }
            }
        }

        isCapturing.store(true);
    }

    void CaptureManager::StopCapture()
    {
        LOG_INFO("Stopped capture (wrote {0} frames)", capturedFrameCount);
        if (isCapturing && capturedFrameCount > 1 && firstFrameTick >= 0)
        {
            // (a frame is 1000 / framerate ms of the film: the film's span over the frames written should be that
            // many times the frames, less the first)
            const auto frames = capturedFrameCount / static_cast<std::int32_t>(std::max<std::size_t>(
                                                         MultiPassEnabled() ? captureSettings.passes.size() : 1, 1));
            const auto expected = static_cast<double>(std::max(frames - 1, 1)) * 1000.0 / std::max(captureSettings.framerate, 1);
            const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - captureBegan).count();
            LOG_INFO("Capture: {} frames at {} fps cover {} ms of the film from {} to {} ({:.0f} ms expected), "
                     "taking {:.1f} s ({:.1f} frames/s)",
                     frames, captureSettings.framerate, lastFrameTick - firstFrameTick, firstFrameTick, lastFrameTick,
                     expected, seconds, seconds > 0.0 ? frames / seconds : 0.0);
        }
        if (isCapturing && framesWithoutReShade > 0)
        {
            const auto note = RestartLogic::DescribeFramesWithoutReShade(framesWithoutReShade);
            LOG_WARN("{}", note);
            UI::Toasts::Show(note);
        }

        // the game switches back after the capture ended; set before it does, for whoever waits for it on another thread
        holdingStart = false;
        if (renderSizeChanged)
        {
            switchTarget = gameResolution;
            StartRestart(RestartLogic::Kind::Back);
            switchingBack = true;
            switchingRenderSize = false;
        }
        isCapturing.store(false);

        Rendering::ResetVisibleElements();
        framePrepared = false;

        if (pipe)
        {
            fflush(pipe);
            fclose(pipe);
            pipe = nullptr;
        }

        for (auto& pass : captureSettings.passes)
        {
            if (pass.pipe)
            {
                fflush(pass.pipe);
                fclose(pass.pipe);
                pass.pipe = nullptr;
            }
        }

        if (exrActive)
        {
            exrActive = false;
            const auto result = ExrSequence::Finish();
            LOG_INFO("EXR capture: {} frame(s) written, {} failed", result.written, result.failed);
            if (result.failed > 0)
            {
                LOG_ERROR("EXR capture: {}", result.firstError);
                UI::Toasts::Show(std::format("{} EXR frame(s) couldn't be written ({})", result.failed,
                                             result.firstError));
            }
        }

        if (takeActive)
        {
            takeActive = false;
            std::error_code error;
            if (camSamples.empty())
            {
                // (nothing was recorded: no folder left behind)
                std::filesystem::remove(captureDirectory, error);
            }
            else if (WriteCamFile(captureDirectory / "camera.cam", camSamples))
            {
                LOG_INFO("Take saved to {} (camera.cam with {} frame(s))", captureDirectory.string(), camSamples.size());
                UI::Toasts::Show(std::format("Take saved: {}", captureDirectory.filename().string()));
            }
            else
            {
                LOG_ERROR("Couldn't write the take's camera file in {}", captureDirectory.string());
                UI::Toasts::Show("The take's camera file couldn't be written");
            }
            camSamples.clear();
        }

        if (IsD3D11())
            D3D11::ReleaseFrameReading();

        if (tempSurface)
        {
            tempSurface->Release();
            tempSurface = nullptr;
        }

        if (backBuffer)
        {
            backBuffer->Release();
            backBuffer = nullptr;
        }

        if (downsampledRenderTarget)
        {
            downsampledRenderTarget->Release();
            downsampledRenderTarget = nullptr;
        }

        if (depthSurface)
        {
            depthSurface->Release();
            depthSurface = nullptr;
        }

        if (depthShader)
        {
            depthShader->Release();
            depthShader = nullptr;
        }

        // (asked of the game from AdvanceRestart: ReShade may be loading still, and a reset now would hang)
        renderSizeChanged = false;
    }
}