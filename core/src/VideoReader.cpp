#include "StdInclude.hpp"
#include "VideoReader.hpp"

#include <cctype>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

namespace IWXMVM
{
    namespace
    {
        constexpr DWORD VIDEO_STREAM = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

        // Media Foundation started once, and never stopped (the game goes with it)
        bool StartMediaFoundation()
        {
            static const bool started = [] {
                // (as the thread has it already is fine)
                CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                const auto result = MFStartup(MF_VERSION, MFSTARTUP_LITE);
                if (FAILED(result))
                    LOG_ERROR("Couldn't start Windows' video decoding ({:#x})", static_cast<std::uint32_t>(result));
                return SUCCEEDED(result);
            }();
            return started;
        }

        std::wstring Wide(const std::string& text)
        {
            return std::filesystem::path(text).wstring();
        }

        template <typename T>
        void Release(T*& pointer)
        {
            if (pointer)
                pointer->Release();
            pointer = nullptr;
        }
    }  // namespace

    bool VideoReader::IsVideo(const std::string& path)
    {
        auto extension = std::filesystem::path(path).extension().string();
        std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return std::tolower(c); });
        return extension == ".mp4" || extension == ".mov" || extension == ".m4v" || extension == ".wmv" ||
               extension == ".avi" || extension == ".mkv";
    }

    std::optional<std::string> VideoReader::WhyNot(const std::string& path)
    {
        std::error_code error;
        const auto size = std::filesystem::file_size(std::filesystem::path(path), error);
        if (error)
            return "The file can't be read";
        if (size > MAX_FILE_BYTES)
            return std::format("The video is too big ({} MB): {} MB at most", size / (1024 * 1024),
                               MAX_FILE_BYTES / (1024 * 1024));
        return std::nullopt;
    }

    std::unique_ptr<VideoReader> VideoReader::Open(const std::string& path)
    {
        if (const auto why = WhyNot(path))
        {
            LOG_ERROR("{}: {}", path, *why);
            return nullptr;
        }
        if (!StartMediaFoundation())
            return nullptr;

        // its frames handed over as plain pictures (Windows converts what the decoder gives)
        IMFAttributes* attributes = nullptr;
        IMFSourceReader* source = nullptr;
        IMFMediaType* wanted = nullptr;
        IMFMediaType* given = nullptr;
        auto result = MFCreateAttributes(&attributes, 1);
        if (SUCCEEDED(result))
            result = attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        if (SUCCEEDED(result))
            result = MFCreateSourceReaderFromURL(Wide(path).c_str(), attributes, &source);
        // (its picture alone: the sound isn't read)
        if (SUCCEEDED(result))
            result = source->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        if (SUCCEEDED(result))
            result = source->SetStreamSelection(VIDEO_STREAM, TRUE);
        if (SUCCEEDED(result))
            result = MFCreateMediaType(&wanted);
        if (SUCCEEDED(result))
            result = wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (SUCCEEDED(result))
            result = wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        if (SUCCEEDED(result))
            result = source->SetCurrentMediaType(VIDEO_STREAM, nullptr, wanted);
        if (SUCCEEDED(result))
            result = source->GetCurrentMediaType(VIDEO_STREAM, &given);

        std::unique_ptr<VideoReader> video;
        if (SUCCEEDED(result))
        {
            UINT32 width = 0, height = 0;
            MFGetAttributeSize(given, MF_MT_FRAME_SIZE, &width, &height);
            UINT32 rate = 0, rateBase = 0;
            MFGetAttributeRatio(given, MF_MT_FRAME_RATE, &rate, &rateBase);
            if (width == 0 || height == 0)
                LOG_ERROR("Couldn't read the video {}: it has no picture", path);
            else if (width > MAX_WIDTH || height > MAX_HEIGHT)
                LOG_ERROR("The video {} is too big a picture ({}x{}): {}x{} at most", path, width, height, MAX_WIDTH,
                          MAX_HEIGHT);
            else
            {
                video.reset(new VideoReader());
                video->width = width;
                video->height = height;
                // (rows from the top unless it says they're from the bottom)
                video->stride = static_cast<std::int32_t>(
                    MFGetAttributeUINT32(given, MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(width * 4)));
                if (video->stride == 0 || static_cast<std::uint32_t>(std::abs(video->stride)) < width * 4)
                    video->stride = static_cast<std::int32_t>(width * 4);
                if (rate > 0 && rateBase > 0)
                    video->frameLength = std::clamp(static_cast<double>(rateBase) / rate, 1.0 / 240.0, 1.0);
                PROPVARIANT length;
                PropVariantInit(&length);
                if (SUCCEEDED(source->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE),
                                                               MF_PD_DURATION, &length)) &&
                    length.vt == VT_UI8)
                    video->duration = static_cast<double>(length.uhVal.QuadPart) / 10000000.0;
                PropVariantClear(&length);
                source->AddRef();
                video->reader = source;
                LOG_INFO("Read the video {} ({}x{}, {:.2f} fps, {:.1f} s)", path, width, height,
                         1.0 / video->frameLength, video->duration);
            }
        }
        else
        {
            LOG_ERROR("Couldn't read the video {} ({:#x}): Windows has no decoder for it, or it isn't a video", path,
                      static_cast<std::uint32_t>(result));
        }
        Release(given);
        Release(wanted);
        Release(source);
        Release(attributes);
        return video;
    }

    VideoReader::~VideoReader()
    {
        if (reader)
            static_cast<IMFSourceReader*>(reader)->Release();
    }

    // the next frame into pixels: whether there was one (none at its end, or as it fails)
    bool VideoReader::ReadOne(std::vector<std::uint8_t>& pixels)
    {
        const auto source = static_cast<IMFSourceReader*>(reader);
        // (a few goes: a read can hand over nothing but word of a gap or a change of the stream)
        for (int attempt = 0; attempt < 8; ++attempt)
        {
            DWORD flags = 0;
            LONGLONG stamp = 0;
            IMFSample* sample = nullptr;
            if (FAILED(source->ReadSample(VIDEO_STREAM, 0, nullptr, &flags, &stamp, &sample)))
            {
                ended = true;
                return false;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            {
                Release(sample);
                ended = true;
                return false;
            }
            if (!sample)
                continue;
            IMFMediaBuffer* buffer = nullptr;
            bool copied = false;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)))
            {
                BYTE* data = nullptr;
                DWORD length = 0;
                if (SUCCEEDED(buffer->Lock(&data, nullptr, &length)))
                {
                    const std::size_t row = static_cast<std::size_t>(width) * 4;
                    const std::size_t step = static_cast<std::size_t>(std::abs(stride));
                    if (data && length >= step * (height - 1) + row)
                    {
                        pixels.resize(row * height);
                        for (std::uint32_t y = 0; y < height; ++y)
                        {
                            const auto from = stride < 0 ? height - 1 - y : y;
                            std::memcpy(pixels.data() + row * y, data + step * from, row);
                        }
                        copied = true;
                    }
                    buffer->Unlock();
                }
                buffer->Release();
            }
            sample->Release();
            if (!copied)
            {
                ended = true;
                return false;
            }
            frameTime = static_cast<double>(stamp) / 10000000.0;
            return true;
        }
        return false;
    }

    bool VideoReader::Read(double time, std::vector<std::uint8_t>& pixels)
    {
        if (!reader)
            return false;
        time = std::max(time, 0.0);
        bool changed = false;
        // somewhere else than on from the frame in hand (back, or far ahead): from the frame the file can start at
        // before then
        const bool jumped = frameTime >= 0.0 && (time < frameTime - frameLength * 0.5 || time > frameTime + 1.0);
        if (jumped || (ended && time < frameTime))
        {
            PROPVARIANT position;
            PropVariantInit(&position);
            position.vt = VT_I8;
            position.hVal.QuadPart = static_cast<LONGLONG>(time * 10000000.0);
            const auto result = static_cast<IMFSourceReader*>(reader)->SetCurrentPosition(GUID_NULL, position);
            PropVariantClear(&position);
            if (FAILED(result))
                return false;
            frameTime = -1.0;
            ended = false;
        }
        // on to the frame shown then (so many at most: after a seek it reads from where the file could start)
        for (int read = 0; read < 600 && !ended && (frameTime < 0.0 || frameTime + frameLength <= time); ++read)
        {
            if (!ReadOne(pixels))
                break;
            changed = true;
        }
        return changed;
    }
}  // namespace IWXMVM
