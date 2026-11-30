#include "ExrSequence.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <thread>
#include <utility>

#include "tinyexr.h"

namespace IWXMVM::ExrSequence
{
    namespace
    {
        constexpr std::size_t MAX_QUEUED = 3;

        std::mutex mutex;
        std::condition_variable wake;      // a frame queued, or the end
        std::condition_variable room;      // a frame taken
        std::deque<Frame> queue;
        std::thread worker;
        bool ending = false;
        bool running = false;
        Result result;

        // for each pixel of the output along an axis, the pixels of the source it covers, and by how much of each
        struct Axis
        {
            std::vector<std::int32_t> first;
            std::vector<std::vector<float>> weights;
        };

        Axis MakeAxis(std::int32_t source, std::int32_t output)
        {
            Axis axis;
            axis.first.resize(static_cast<std::size_t>(output));
            axis.weights.resize(static_cast<std::size_t>(output));
            const double scale = static_cast<double>(source) / static_cast<double>(output);
            for (std::int32_t o = 0; o < output; ++o)
            {
                const double low = o * scale;
                const double high = (o + 1) * scale;
                const auto from = static_cast<std::int32_t>(std::floor(low));
                const auto to = std::min(source - 1, static_cast<std::int32_t>(std::ceil(high)) - 1);
                axis.first[static_cast<std::size_t>(o)] = from;
                auto& weights = axis.weights[static_cast<std::size_t>(o)];
                double total = 0.0;
                for (std::int32_t i = from; i <= to; ++i)
                {
                    const double overlap = std::min(high, i + 1.0) - std::max(low, static_cast<double>(i));
                    weights.push_back(static_cast<float>(std::max(overlap, 0.0)));
                    total += std::max(overlap, 0.0);
                }
                if (weights.empty())
                    weights.push_back(1.0f);
                else if (total > 0.0)
                    for (auto& weight : weights)
                        weight = static_cast<float>(weight / total);
            }
            return axis;
        }

        float SrgbToLinear(float value)
        {
            return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
        }

        // the frame as RGB floats at the output's size
        std::vector<float> ToFloats(const Frame& frame)
        {
            std::array<float, 256> table{};
            for (std::size_t i = 0; i < table.size(); ++i)
            {
                const float value = static_cast<float>(i) / 255.0f;
                table[i] = frame.kind == Kind::Colour ? SrgbToLinear(value) : value;
            }
            const auto width = static_cast<std::size_t>(frame.width);
            const auto height = static_cast<std::size_t>(frame.height);
            const auto outWidth = static_cast<std::size_t>(frame.outWidth);
            const auto outHeight = static_cast<std::size_t>(frame.outHeight);
            const std::size_t red = frame.bgra ? 2 : 0;
            const std::size_t blue = frame.bgra ? 0 : 2;
            // (a matte's colour is one channel: the same in all three)
            const bool grey = frame.kind == Kind::Matte;

            const auto across = MakeAxis(frame.width, frame.outWidth);
            const auto down = MakeAxis(frame.height, frame.outHeight);

            // across first: every source row, at the output's width
            std::vector<float> rows(height * outWidth * 3);
            for (std::size_t y = 0; y < height; ++y)
            {
                const auto* line = frame.bytes.data() + y * width * 4;
                for (std::size_t x = 0; x < outWidth; ++x)
                {
                    float sum[3] = {0.0f, 0.0f, 0.0f};
                    const auto& weights = across.weights[x];
                    const auto first = static_cast<std::size_t>(across.first[x]);
                    for (std::size_t k = 0; k < weights.size(); ++k)
                    {
                        const auto* pixel = line + (first + k) * 4;
                        sum[0] += weights[k] * table[pixel[red]];
                        sum[1] += weights[k] * table[pixel[grey ? red : 1]];
                        sum[2] += weights[k] * table[pixel[grey ? red : blue]];
                    }
                    float* out = &rows[(y * outWidth + x) * 3];
                    out[0] = sum[0];
                    out[1] = sum[1];
                    out[2] = sum[2];
                }
            }

            // then down
            std::vector<float> output(outHeight * outWidth * 3);
            for (std::size_t y = 0; y < outHeight; ++y)
            {
                const auto& weights = down.weights[y];
                const auto first = static_cast<std::size_t>(down.first[y]);
                for (std::size_t x = 0; x < outWidth * 3; ++x)
                {
                    float sum = 0.0f;
                    for (std::size_t k = 0; k < weights.size(); ++k)
                        sum += weights[k] * rows[(first + k) * outWidth * 3 + x];
                    output[y * outWidth * 3 + x] = sum;
                }
            }
            return output;
        }

        // a float frame (DepthFloat, NormalFloat) as a file: 32 bit float channels A, B, G, R (and Z for a depth), at the
        // output's size (nearest pixel for a depth, whose values between a near and a far one mean nothing; the
        // area's average for normals)
        bool SaveFloats(const Frame& frame, std::string& why)
        {
            const auto width = static_cast<std::size_t>(frame.width);
            const auto height = static_cast<std::size_t>(frame.height);
            const auto outWidth = static_cast<std::size_t>(frame.outWidth);
            const auto outHeight = static_cast<std::size_t>(frame.outHeight);
            if (frame.floats.size() < width * height * 4)
            {
                why = "the frame read back was empty";
                return false;
            }
            const bool depth = frame.kind == Kind::DepthFloat;
            // (planes in the file's channel order: A, B, G, R, then Z)
            const int channels = depth ? 5 : 4;
            std::vector<std::vector<float>> planes(static_cast<std::size_t>(channels),
                                                   std::vector<float>(outWidth * outHeight));
            const auto across = MakeAxis(frame.width, frame.outWidth);
            const auto down = MakeAxis(frame.height, frame.outHeight);
            for (std::size_t y = 0; y < outHeight; ++y)
            {
                for (std::size_t x = 0; x < outWidth; ++x)
                {
                    float value[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    if (depth || (width == outWidth && height == outHeight))
                    {
                        const auto sx = std::min(width - 1, static_cast<std::size_t>(across.first[x]) +
                                                                across.weights[x].size() / 2);
                        const auto sy = std::min(height - 1, static_cast<std::size_t>(down.first[y]) +
                                                                 down.weights[y].size() / 2);
                        for (int c = 0; c < 4; ++c)
                            value[c] = frame.floats[(sy * width + sx) * 4 + static_cast<std::size_t>(c)];
                    }
                    else
                    {
                        const auto& wy = down.weights[y];
                        const auto& wx = across.weights[x];
                        for (std::size_t j = 0; j < wy.size(); ++j)
                            for (std::size_t i = 0; i < wx.size(); ++i)
                            {
                                const auto sx = static_cast<std::size_t>(across.first[x]) + i;
                                const auto sy = static_cast<std::size_t>(down.first[y]) + j;
                                for (int c = 0; c < 4; ++c)
                                    value[c] += wx[i] * wy[j] *
                                                frame.floats[(sy * width + sx) * 4 + static_cast<std::size_t>(c)];
                            }
                    }
                    const auto at = y * outWidth + x;
                    planes[0][at] = value[3];  // A
                    planes[1][at] = value[2];  // B
                    planes[2][at] = value[1];  // G
                    planes[3][at] = value[0];  // R
                    if (depth)
                        planes[4][at] = value[0];  // Z
                }
            }

            EXRHeader header;
            InitEXRHeader(&header);
            EXRImage image;
            InitEXRImage(&image);
            image.num_channels = channels;
            std::vector<float*> pointers;
            for (auto& plane : planes)
                pointers.push_back(plane.data());
            image.images = reinterpret_cast<unsigned char**>(pointers.data());
            image.width = frame.outWidth;
            image.height = frame.outHeight;
            header.num_channels = channels;
            std::vector<EXRChannelInfo> infos(static_cast<std::size_t>(channels));
            std::vector<int> pixelTypes(static_cast<std::size_t>(channels), TINYEXR_PIXELTYPE_FLOAT);
            const char* names[5] = {"A", "B", "G", "R", "Z"};
            for (int c = 0; c < channels; ++c)
            {
                std::memset(&infos[static_cast<std::size_t>(c)], 0, sizeof(EXRChannelInfo));
                // (the names are one letter; the rest of the field is already zero)
                infos[static_cast<std::size_t>(c)].name[0] = names[c][0];
            }
            header.channels = infos.data();
            header.pixel_types = pixelTypes.data();
            header.requested_pixel_types = pixelTypes.data();
            header.compression_type = TINYEXR_COMPRESSIONTYPE_ZIP;

            unsigned char* buffer = nullptr;
            const char* error = nullptr;
            const size_t size = SaveEXRImageToMemory(&image, &header, &buffer, &error);
            // (the header's and the image's pointers are ours: tinyexr must not free them)
            if (size == 0 || !buffer)
            {
                why = error ? error : "tinyexr couldn't encode it";
                if (error)
                    FreeEXRErrorMessage(error);
                return false;
            }
            std::ofstream file(frame.path, std::ios::binary | std::ios::trunc);
            if (file)
                file.write(reinterpret_cast<const char*>(buffer), static_cast<std::streamsize>(size));
            const bool good = static_cast<bool>(file);
            std::free(buffer);
            if (!good)
                why = "the file couldn't be written";
            return good;
        }

        // false with the reason
        bool Save(const Frame& frame, std::string& why)
        {
            if (frame.kind == Kind::DepthFloat || frame.kind == Kind::NormalFloat)
                return SaveFloats(frame, why);
            if (frame.width <= 0 || frame.height <= 0 || frame.outWidth <= 0 || frame.outHeight <= 0 ||
                frame.bytes.size() < static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 4)
            {
                why = "the frame read back was empty";
                return false;
            }
            const auto floats = ToFloats(frame);
            // (with an alpha: a picture's is whole, a matte's is the matte, as it is in red, green and blue)
            std::vector<float> pixels(floats.size() / 3 * 4);
            for (std::size_t i = 0; i < floats.size() / 3; ++i)
            {
                pixels[i * 4] = floats[i * 3];
                pixels[i * 4 + 1] = floats[i * 3 + 1];
                pixels[i * 4 + 2] = floats[i * 3 + 2];
                pixels[i * 4 + 3] = frame.kind == Kind::Matte ? floats[i * 3] : 1.0f;
            }
            unsigned char* buffer = nullptr;
            const char* error = nullptr;
            const int size = SaveEXRToMemory(pixels.data(), frame.outWidth, frame.outHeight, 4,
                                             frame.fullFloat ? 0 : 1, &buffer, &error);
            if (size <= 0 || !buffer)
            {
                why = error ? error : "tinyexr couldn't encode it";
                if (error)
                    FreeEXRErrorMessage(error);
                return false;
            }
            std::ofstream file(frame.path, std::ios::binary | std::ios::trunc);
            if (file)
                file.write(reinterpret_cast<const char*>(buffer), size);
            const bool good = static_cast<bool>(file);
            std::free(buffer);
            if (!good)
                why = "the file couldn't be written";
            return good;
        }

        void Work()
        {
            for (;;)
            {
                Frame frame;
                {
                    std::unique_lock lock(mutex);
                    wake.wait(lock, [] { return !queue.empty() || ending; });
                    if (queue.empty())
                        return;
                    frame = std::move(queue.front());
                    queue.pop_front();
                }
                room.notify_all();
                std::string why;
                const bool good = Save(frame, why);
                std::lock_guard lock(mutex);
                if (good)
                    ++result.written;
                else
                {
                    ++result.failed;
                    if (result.firstError.empty())
                        result.firstError = frame.path.filename().string() + ": " + why;
                }
            }
        }
    }  // namespace

    void Begin()
    {
        Finish();
        std::lock_guard lock(mutex);
        queue.clear();
        result = {};
        ending = false;
        running = true;
        worker = std::thread(Work);
    }

    void Write(Frame&& frame)
    {
        {
            std::unique_lock lock(mutex);
            if (!running)
            {
                result = {};
                ending = false;
                running = true;
                worker = std::thread(Work);
            }
            room.wait(lock, [] { return queue.size() < MAX_QUEUED || !running; });
            queue.push_back(std::move(frame));
        }
        wake.notify_one();
    }

    Result Finish()
    {
        {
            std::lock_guard lock(mutex);
            if (!running)
                return {};
            ending = true;
        }
        wake.notify_all();
        if (worker.joinable())
            worker.join();
        std::lock_guard lock(mutex);
        running = false;
        return std::exchange(result, {});
    }
}  // namespace IWXMVM::ExrSequence
