#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// A capture's frames written as OpenEXR files, one image a frame, on a thread of its own (a frame takes longer to
// compress than the game to draw it). Each is the frame as the game's back buffer was read (8 bits a channel), made
// into red, green, blue and alpha float channels (16 bit half, or 32 bit), and shrunk to the output's size by the area it covers (so a capture that renders larger
// than its output is supersampled, and a Matte's hard edges are soft)
namespace IWXMVM::ExrSequence
{
    enum class Kind
    {
        Colour,  // the picture: display (sRGB) values made linear, as an EXR is read by compositing software
        Matte,   // a white and black mask: its average over the pixel is the pixel's coverage, kept as it is
        Data,    // another stream's values (Depth, Normals), kept as they are
        // values read as floats (Frame::floats, four to a pixel, from the GPU as they were worked out): always 32 bit
        // float channels, and not made linear or shrunk by averaging
        DepthFloat,   // the distance along the view, in the game's units, in red, green, blue and in a channel Z (as
                      // HLAE's depth is; the After Effects tools read Z)
        NormalFloat   // the normals, as the Normals stream's colours, but not rounded to 8 bits
    };

    struct Frame
    {
        std::filesystem::path path;
        std::vector<std::uint8_t> bytes;  // four bytes a pixel, the rows packed
        std::vector<float> floats;        // DepthFloat and NormalFloat: four floats a pixel, the rows packed
        std::int32_t width = 0;
        std::int32_t height = 0;
        bool bgra = false;  // the channels' order in bytes
        std::int32_t outWidth = 0;
        std::int32_t outHeight = 0;
        Kind kind = Kind::Colour;
        bool fullFloat = false;  // 32 bit float channels (128 bit pixels), not 16 bit half ones (64 bit pixels)
    };

    struct Result
    {
        std::int32_t written = 0;
        std::int32_t failed = 0;
        std::string firstError;
    };

    // starts the thread the frames are written on (and ends one still running)
    void Begin();
    // queues a frame; waits while a few are already queued, so frames don't pile up in memory
    void Write(Frame&& frame);
    // waits for the frames queued and ends the thread
    Result Finish();
}  // namespace IWXMVM::ExrSequence
