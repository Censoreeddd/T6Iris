#pragma once
#include "StdInclude.hpp"

namespace IWXMVM
{
    // A video file read a frame at a time with Windows' own decoders (Media Foundation), for a picture that plays in
    // the world (an image prop whose file is a video). Its picture only: the sound is never read. One thread at a
    // time uses a reader.
    class VideoReader
    {
       public:
        // the biggest file and picture taken (a bigger one is slow to read each frame)
        static constexpr std::uintmax_t MAX_FILE_BYTES = 1024ull * 1024ull * 1024ull;
        static constexpr std::uint32_t MAX_WIDTH = 3840, MAX_HEIGHT = 2160;

        // whether a file is one by its name (.mp4, .mov, .m4v, .wmv, .avi, .mkv)
        static bool IsVideo(const std::string& path);
        // why a file can't be taken, by its size alone (none: it can be tried)
        static std::optional<std::string> WhyNot(const std::string& path);

        // none (with why in the log) if it can't be read
        static std::unique_ptr<VideoReader> Open(const std::string& path);
        ~VideoReader();

        std::uint32_t GetWidth() const
        {
            return width;
        }
        std::uint32_t GetHeight() const
        {
            return height;
        }
        // seconds; 0 if not known
        double GetDuration() const
        {
            return duration;
        }

        // The frame shown at a time (seconds from its start) into pixels (BGRX, 4 bytes a pixel, rows from the top,
        // width * 4 a row): whether pixels changed. Going on from the frame before it reads ahead; elsewhere it
        // seeks (to the frame the file can start from before then, and reads on from there).
        bool Read(double time, std::vector<std::uint8_t>& pixels);

       private:
        VideoReader() = default;
        bool ReadOne(std::vector<std::uint8_t>& pixels);

        void* reader = nullptr;  // IMFSourceReader
        std::uint32_t width = 0, height = 0;
        std::int32_t stride = 0;  // of what it hands over: under 0 for rows from the bottom
        double duration = 0.0;
        double frameLength = 1.0 / 30.0;
        double frameTime = -1.0;  // the time of the frame in hand; under 0: none yet
        bool ended = false;
    };
}  // namespace IWXMVM
