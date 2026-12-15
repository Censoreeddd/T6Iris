#include "HdrImage.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <new>
#include <sstream>

#include "tinyexr.h"

namespace IWXMVM::HdrImage
{
    namespace
    {
        std::string Extension(const std::filesystem::path& path)
        {
            auto extension = path.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return extension;
        }

        // A Radiance file: a header to an empty line, the size ("-Y height +X width"), then its scanlines of RGBE
        // pixels, each run-length encoded (by channel) or flat
        std::optional<Image> LoadRadiance(const std::filesystem::path& path, std::uint32_t maxWidth, std::string& error)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file)
            {
                error = "couldn't open it";
                return std::nullopt;
            }
            std::string line;
            if (!std::getline(file, line) || line.rfind("#?", 0) != 0)
            {
                error = "not a Radiance file";
                return std::nullopt;
            }
            while (std::getline(file, line) && !line.empty() && line != "\r")
            {
                if (line.rfind("FORMAT=", 0) == 0 && line.find("32-bit_rle_rgbe") == std::string::npos)
                {
                    error = "only RGBE Radiance files are read";
                    return std::nullopt;
                }
            }
            if (!std::getline(file, line))
            {
                error = "no size";
                return std::nullopt;
            }
            std::istringstream size(line);
            std::string yAxis, xAxis;
            int height = 0, width = 0;
            size >> yAxis >> height >> xAxis >> width;
            if (yAxis != "-Y" || xAxis != "+X" || width <= 0 || height <= 0 || width > 32768 || height > 32768)
            {
                error = "an unusual size or orientation (" + line + ")";
                return std::nullopt;
            }

            // (averaged down by `reduce` in both ways as the scanlines are read)
            const int reduce = std::max(1, (width + static_cast<int>(maxWidth) - 1) / static_cast<int>(maxWidth));
            const int outWidth = std::max(1, width / reduce), outHeight = std::max(1, height / reduce);
            Image image;
            image.width = static_cast<std::uint32_t>(outWidth);
            image.height = static_cast<std::uint32_t>(outHeight);
            image.rgba.assign(static_cast<std::size_t>(outWidth) * outHeight * 4, 0.0f);
            std::vector<float> sums(static_cast<std::size_t>(outWidth) * 4, 0.0f);
            std::vector<std::uint8_t> scanline(static_cast<std::size_t>(width) * 4);
            for (int y = 0; y < height; ++y)
            {
                std::uint8_t start[4];
                if (!file.read(reinterpret_cast<char*>(start), 4))
                {
                    error = "cut short";
                    return std::nullopt;
                }
                if (width >= 8 && width < 32768 && start[0] == 2 && start[1] == 2 &&
                    ((start[2] << 8) | start[3]) == width)
                {
                    // run-length encoded: each channel in turn
                    for (int channel = 0; channel < 4; ++channel)
                    {
                        int x = 0;
                        while (x < width)
                        {
                            const int count = file.get();
                            if (count == EOF)
                            {
                                error = "cut short";
                                return std::nullopt;
                            }
                            if (count > 128)
                            {
                                const int value = file.get();
                                const int run = count - 128;
                                if (value == EOF || x + run > width)
                                {
                                    error = "a bad run";
                                    return std::nullopt;
                                }
                                for (int i = 0; i < run; ++i)
                                    scanline[static_cast<std::size_t>(x++) * 4 + channel] = static_cast<std::uint8_t>(value);
                            }
                            else
                            {
                                if (count == 0 || x + count > width)
                                {
                                    error = "a bad run";
                                    return std::nullopt;
                                }
                                for (int i = 0; i < count; ++i)
                                {
                                    const int value = file.get();
                                    if (value == EOF)
                                    {
                                        error = "cut short";
                                        return std::nullopt;
                                    }
                                    scanline[static_cast<std::size_t>(x++) * 4 + channel] = static_cast<std::uint8_t>(value);
                                }
                            }
                        }
                    }
                }
                else
                {
                    // flat: the four bytes read, then the rest
                    std::memcpy(scanline.data(), start, 4);
                    if (!file.read(reinterpret_cast<char*>(scanline.data()) + 4, static_cast<std::streamsize>(width) * 4 - 4))
                    {
                        error = "cut short";
                        return std::nullopt;
                    }
                }
                const int outRow = y / reduce;
                if (outRow < outHeight)
                {
                    for (int x = 0; x < outWidth * reduce; ++x)
                    {
                        const auto* rgbe = &scanline[static_cast<std::size_t>(x) * 4];
                        const float scale = rgbe[3] ? std::ldexp(1.0f, static_cast<int>(rgbe[3]) - (128 + 8)) : 0.0f;
                        auto* sum = &sums[static_cast<std::size_t>(x / reduce) * 4];
                        if (rgbe[3])
                        {
                            sum[0] += (rgbe[0] + 0.5f) * scale;
                            sum[1] += (rgbe[1] + 0.5f) * scale;
                            sum[2] += (rgbe[2] + 0.5f) * scale;
                        }
                    }
                    if (y % reduce == reduce - 1)
                    {
                        const float share = 1.0f / static_cast<float>(reduce * reduce);
                        for (int x = 0; x < outWidth; ++x)
                        {
                            auto* out = &image.rgba[(static_cast<std::size_t>(outRow) * outWidth + x) * 4];
                            for (int channel = 0; channel < 3; ++channel)
                                out[channel] = sums[static_cast<std::size_t>(x) * 4 + channel] * share;
                            out[3] = 1.0f;
                        }
                        std::fill(sums.begin(), sums.end(), 0.0f);
                    }
                }
            }
            return image;
        }

        float HalfToFloat(std::uint16_t half)
        {
            const std::uint32_t sign = (half & 0x8000u) << 16;
            std::uint32_t exponent = (half >> 10) & 0x1Fu;
            std::uint32_t mantissa = half & 0x3FFu;
            std::uint32_t bits;
            if (exponent == 0)
            {
                if (mantissa == 0)
                    bits = sign;
                else
                {
                    // subnormal
                    exponent = 127 - 15 + 1;
                    while (!(mantissa & 0x400u))
                    {
                        mantissa <<= 1;
                        --exponent;
                    }
                    mantissa &= 0x3FFu;
                    bits = sign | (exponent << 23) | (mantissa << 13);
                }
            }
            else if (exponent == 31)
                bits = sign | 0x7F800000u | (mantissa << 13);
            else
                bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
            float value;
            std::memcpy(&value, &bits, sizeof(value));
            return value;
        }

        // An OpenEXR file, each channel kept as it is stored (half or float: no float copy of a half image) and averaged
        // down to at most maxWidth across. The game is a 32 bit program, so a big one that won't fit is refused, not tried.
        std::optional<Image> LoadOpenExr(const std::filesystem::path& path, std::uint32_t maxWidth, std::string& error)
        {
            // (tinyexr takes a name as UTF-8 and opens it as a wide path on Windows: path.string() is the system's code page, which
            // makes a file in a folder with an accented or non-Latin letter in its name "not an OpenEXR file")
            const auto u8name = path.u8string();
            const std::string name(u8name.begin(), u8name.end());
            const char* message = nullptr;
            const auto fail = [&](const char* fallback) {
                error = message ? message : fallback;
                if (message)
                    FreeEXRErrorMessage(message);
                message = nullptr;
                return std::nullopt;
            };
            EXRVersion version;
            if (ParseEXRVersionFromFile(&version, name.c_str()) != TINYEXR_SUCCESS)
                return fail("not an OpenEXR file");
            if (version.multipart || version.non_image || version.tiled)
            {
                error = "only plain (scanline) OpenEXR files are read; save it again as a single-layer, untiled .exr";
                return std::nullopt;
            }
            EXRHeader header;
            InitEXRHeader(&header);
            if (ParseEXRHeaderFromFile(&header, &version, name.c_str(), &message) != TINYEXR_SUCCESS)
                return fail("couldn't read its header");
            struct HeaderGuard
            {
                EXRHeader* header;
                ~HeaderGuard() { FreeEXRHeader(header); }
            } headerGuard{&header};

            const std::int64_t width = static_cast<std::int64_t>(header.data_window.max_x) - header.data_window.min_x + 1;
            const std::int64_t height = static_cast<std::int64_t>(header.data_window.max_y) - header.data_window.min_y + 1;
            if (width <= 0 || height <= 0 || width > 65536 || height > 65536)
            {
                error = "an unusual size";
                return std::nullopt;
            }
            std::int64_t bytesPerPixel = 0;
            int red = -1, green = -1, blue = -1, grey = -1;
            for (int c = 0; c < header.num_channels; ++c)
            {
                // (as stored: half stays half, float stays float; anything else as float)
                header.requested_pixel_types[c] =
                    header.pixel_types[c] == TINYEXR_PIXELTYPE_HALF ? TINYEXR_PIXELTYPE_HALF : TINYEXR_PIXELTYPE_FLOAT;
                bytesPerPixel += header.requested_pixel_types[c] == TINYEXR_PIXELTYPE_HALF ? 2 : 4;
                std::string channel = header.channels[c].name;
                std::transform(channel.begin(), channel.end(), channel.begin(),
                               [](unsigned char ch) { return static_cast<char>(std::toupper(ch)); });
                const auto dot = channel.rfind('.');
                if (dot != std::string::npos)
                    channel = channel.substr(dot + 1);
                if (channel == "R")
                    red = c;
                else if (channel == "G")
                    green = c;
                else if (channel == "B")
                    blue = c;
                else if (channel == "Y")
                    grey = c;
            }
            if (grey >= 0 && red < 0 && green < 0 && blue < 0)
                red = green = blue = grey;
            if (red < 0 || green < 0 || blue < 0)
            {
                error = "it has no R, G and B channels";
                return std::nullopt;
            }
            // (about 400 MB of channels at most: 8192x4096 of half RGBA is 270, of float 537)
            constexpr std::int64_t Budget = 400ll * 1024 * 1024;
            if (width * height * bytesPerPixel > Budget)
            {
                error = "it is " + std::to_string(width) + "x" + std::to_string(height) +
                        ", too big for the game's memory; save it as 16 bit (half float) at 8192x4096 or smaller, or as 4096x2048";
                return std::nullopt;
            }

            EXRImage exr;
            InitEXRImage(&exr);
            if (LoadEXRImageFromFile(&exr, &header, name.c_str(), &message) != TINYEXR_SUCCESS)
                return fail("tinyexr couldn't read it");
            struct ImageGuard
            {
                EXRImage* image;
                ~ImageGuard() { FreeEXRImage(image); }
            } imageGuard{&exr};
            if (!exr.images)
            {
                error = "it is stored in tiles";
                return std::nullopt;
            }

            const int reduce = std::max<int>(1, static_cast<int>((width + maxWidth - 1) / maxWidth));
            const std::int64_t outWidth = std::max<std::int64_t>(1, width / reduce);
            const std::int64_t outHeight = std::max<std::int64_t>(1, height / reduce);
            Image image;
            image.width = static_cast<std::uint32_t>(outWidth);
            image.height = static_cast<std::uint32_t>(outHeight);
            image.rgba.assign(static_cast<std::size_t>(outWidth * outHeight) * 4, 1.0f);
            const auto sample = [&](int channel, std::int64_t index) {
                float value;
                if (header.requested_pixel_types[channel] == TINYEXR_PIXELTYPE_HALF)
                    value = HalfToFloat(reinterpret_cast<const std::uint16_t*>(exr.images[channel])[index]);
                else
                    value = reinterpret_cast<const float*>(exr.images[channel])[index];
                // (no negative or infinite light: it would spread through every mip)
                return std::isfinite(value) ? std::max(value, 0.0f) : 0.0f;
            };
            const int planes[3] = {red, green, blue};
            const float share = 1.0f / static_cast<float>(reduce * reduce);
            for (std::int64_t y = 0; y < outHeight; ++y)
                for (std::int64_t x = 0; x < outWidth; ++x)
                    for (int c = 0; c < 3; ++c)
                    {
                        float sum = 0.0f;
                        for (int dy = 0; dy < reduce; ++dy)
                            for (int dx = 0; dx < reduce; ++dx)
                                sum += sample(planes[c], (y * reduce + dy) * width + x * reduce + dx);
                        image.rgba[static_cast<std::size_t>(y * outWidth + x) * 4 + c] = sum * share;
                    }
            return image;
        }
    }  // namespace

    bool IsHdr(const std::filesystem::path& path)
    {
        const auto extension = Extension(path);
        return extension == ".hdr" || extension == ".exr";
    }

    std::optional<Image> Load(const std::filesystem::path& path, std::uint32_t maxWidth, std::string& error)
    {
        maxWidth = std::max<std::uint32_t>(maxWidth, 16);
        try
        {
            return Extension(path) == ".exr" ? LoadOpenExr(path, maxWidth, error) : LoadRadiance(path, maxWidth, error);
        }
        catch (const std::bad_alloc&)
        {
            error = "the game ran out of memory reading it; use a smaller one (8192x4096 or less)";
            return std::nullopt;
        }
    }

    void ShrinkTo(Image& image, std::uint32_t maxWidth)
    {
        while (image.width > maxWidth && image.width >= 2 && image.height >= 2)
        {
            const auto width = image.width / 2, height = image.height / 2;
            std::vector<float> smaller(static_cast<std::size_t>(width) * height * 4);
            for (std::uint32_t y = 0; y < height; ++y)
                for (std::uint32_t x = 0; x < width; ++x)
                    for (int c = 0; c < 4; ++c)
                    {
                        const auto at = [&](std::uint32_t sx, std::uint32_t sy) {
                            return image.rgba[(static_cast<std::size_t>(sy) * image.width + sx) * 4 + c];
                        };
                        smaller[(static_cast<std::size_t>(y) * width + x) * 4 + c] =
                            0.25f * (at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) +
                                     at(2 * x + 1, 2 * y + 1));
                    }
            image.width = width;
            image.height = height;
            image.rgba = std::move(smaller);
        }
    }

    std::uint16_t ToHalf(float value)
    {
        std::uint32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        const std::uint32_t sign = (bits >> 16) & 0x8000u;
        const std::int32_t exponent = static_cast<std::int32_t>((bits >> 23) & 0xFF) - 127 + 15;
        const std::uint32_t mantissa = bits & 0x7FFFFFu;
        if (((bits >> 23) & 0xFF) == 0xFF)  // infinity or NaN
            return static_cast<std::uint16_t>(sign | 0x7C00u | (mantissa ? 0x200u : 0u));
        if (exponent >= 31)  // too big: the largest half
            return static_cast<std::uint16_t>(sign | 0x7BFFu);
        if (exponent <= 0)
        {
            if (exponent < -10)
                return static_cast<std::uint16_t>(sign);
            // subnormal
            const std::uint32_t m = (mantissa | 0x800000u) >> (1 - exponent);
            return static_cast<std::uint16_t>(sign | ((m + 0x1000u) >> 13));
        }
        std::uint32_t half = sign | (static_cast<std::uint32_t>(exponent) << 10) | (mantissa >> 13);
        // (rounded to nearest)
        if (mantissa & 0x1000u)
            ++half;
        return static_cast<std::uint16_t>(half);
    }
}  // namespace IWXMVM::HdrImage
