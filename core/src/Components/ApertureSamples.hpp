#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// A picture as the lens's aperture (the lens blur's custom bokeh shape): the light each place of the picture lets
// through is how bright a disc of blur is there. It is made into what the renderer gives the shader: a small picture
// of the shape inside the unit disc (a texture, for the cinematic bokeh's discs), and a table of places in it, spread
// as the light it lets through is, which the gather takes its taps from (any run of the table is spread over the
// whole shape, so a pixel may start anywhere in it and take as few as the blur needs).
//
// The shape's middle is the picture's middle, its size the farthest place that lets light through (that is a disc's
// radius, as for a polygon's corners), and its way up the picture's: a heart drawn point down is a bokeh of hearts
// pointing down.
namespace IWXMVM::Components::ApertureSamples
{
    constexpr int SIDE = 128;       // the shape's picture, SIDE x SIDE texels over the square about the unit disc
    constexpr int TAPS = 256;       // the places in the table
    constexpr int MIP_LEVELS = 8;   // SIDE down to 1 texel
    constexpr int MAX_SOURCE_SIDE = 256;  // the picture is read at no more than this across

    // A place in the aperture (x across, y down, in the unit disc). The places are spread as the light is, so each
    // counts the same
    struct Tap
    {
        float x = 0.0f;
        float y = 0.0f;
    };

    struct Aperture
    {
        std::vector<std::uint8_t> picture;  // SIDE x SIDE, rows from the top: the light each place lets through
        std::array<Tap, TAPS> taps{};
        float lightFraction = 0.0f;  // how much of the unit disc's area lets light through, 0 to 1
    };

    namespace detail
    {
        // the light a picture's pixel lets through, 0 to 1: its opacity if the picture has transparency (a shape cut
        // out of an empty picture, whatever its colour: a hundredth of its pixels see through is enough, so a stray
        // soft edge on a light shape on black does not make the black the shape), else how bright it is; the other way
        // round when inverted
        inline std::vector<float> LightOf(const std::uint8_t* rgba, int width, int height, bool invert)
        {
            const std::size_t count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
            std::size_t seeThrough = 0;
            for (std::size_t i = 0; i < count; ++i)
                seeThrough += rgba[i * 4 + 3] < 128;
            const bool transparent = seeThrough * 100 >= count;
            std::vector<float> light(count);
            for (std::size_t i = 0; i < count; ++i)
            {
                const std::uint8_t* pixel = rgba + i * 4;
                const float opacity = static_cast<float>(pixel[3]) / 255.0f;
                const float brightness =
                    (0.2126f * pixel[0] + 0.7152f * pixel[1] + 0.0722f * pixel[2]) / 255.0f;
                const float value = transparent ? opacity : brightness * opacity;
                light[i] = std::clamp(invert ? 1.0f - value : value, 0.0f, 1.0f);
            }
            return light;
        }

        // the light at a point of the picture (in pixels, the first pixel's middle at 0.5), blended between the four
        // pixels about it; none outside the picture
        inline float LightAt(const std::vector<float>& light, int width, int height, float x, float y)
        {
            const float fx = x - 0.5f, fy = y - 0.5f;
            const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
            const float tx = fx - static_cast<float>(x0), ty = fy - static_cast<float>(y0);
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
            {
                const int px = x0 + (k & 1), py = y0 + (k >> 1);
                if (px < 0 || py < 0 || px >= width || py >= height)
                    continue;
                const float weight = ((k & 1) ? tx : 1.0f - tx) * ((k >> 1) ? ty : 1.0f - ty);
                sum += weight * light[static_cast<std::size_t>(py) * static_cast<std::size_t>(width) +
                                      static_cast<std::size_t>(px)];
            }
            return sum;
        }
    }  // namespace detail

    // The aperture of a picture (8 bit RGBA pixels, rows from the top, width x height of them), turned `rotation`
    // degrees (counter-clockwise as it is seen) and inverted or not. Nothing, and `problem` says why, when the picture
    // lets no light through.
    inline std::optional<Aperture> Make(const std::uint8_t* rgba, int width, int height, float rotation, bool invert,
                                        std::string& problem)
    {
        problem.clear();
        if (!rgba || width < 1 || height < 1)
        {
            problem = "there is nothing in it to read";
            return std::nullopt;
        }
        const auto light = detail::LightOf(rgba, width, height, invert);
        const float centreX = static_cast<float>(width) * 0.5f, centreY = static_cast<float>(height) * 0.5f;
        // (the shape's size: the farthest pixel that lets light through, from the middle)
        float reach = 0.0f;
        bool lit = false;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                if (light[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] >
                    0.1f)
                {
                    lit = true;
                    reach = std::max(reach, std::hypot(static_cast<float>(x) + 0.5f - centreX,
                                                       static_cast<float>(y) + 0.5f - centreY));
                }
        if (!lit)
        {
            problem = invert ? "it lets no light through: it is all light, or Invert is on for a light shape"
                             : "it lets no light through: it is all dark (a dark shape on light needs Invert)";
            return std::nullopt;
        }
        // (a picture of one pixel, or a shape at its very middle, is as big as a pixel's half)
        reach = std::max(reach, 0.5f);

        Aperture aperture;
        aperture.picture.assign(static_cast<std::size_t>(SIDE) * SIDE, 0);
        const float angle = rotation * 0.017453292519943295f;
        const float cosine = std::cos(angle), sine = std::sin(angle);
        constexpr int SUB = 3;
        double lightSum = 0.0;
        for (int j = 0; j < SIDE; ++j)
            for (int i = 0; i < SIDE; ++i)
            {
                // (the outer ring of texels is dark, as the sampler's clamping gives what is past the picture)
                if (i == 0 || j == 0 || i == SIDE - 1 || j == SIDE - 1)
                    continue;
                float sum = 0.0f;
                for (int sy = 0; sy < SUB; ++sy)
                    for (int sx = 0; sx < SUB; ++sx)
                    {
                        // the place in the shape (the unit disc's square, y down), and the picture's pixel it is
                        // turned from: the shape turned counter-clockwise as it is seen, so the picture is read
                        // clockwise
                        const float qx = (static_cast<float>(i) + (static_cast<float>(sx) + 0.5f) / SUB) / SIDE * 2.0f - 1.0f;
                        const float qy = (static_cast<float>(j) + (static_cast<float>(sy) + 0.5f) / SUB) / SIDE * 2.0f - 1.0f;
                        const float px = qx * cosine - qy * sine;
                        const float py = qx * sine + qy * cosine;
                        sum += detail::LightAt(light, width, height, centreX + px * reach, centreY + py * reach);
                    }
                const float value = std::clamp(sum / (SUB * SUB), 0.0f, 1.0f);
                aperture.picture[static_cast<std::size_t>(j) * SIDE + static_cast<std::size_t>(i)] =
                    static_cast<std::uint8_t>(std::lround(value * 255.0f));
                lightSum += value;
            }
        if (lightSum <= 0.0)
        {
            problem = "it lets no light through";
            return std::nullopt;
        }
        // (the unit disc has about pi/4 of the square's texels)
        aperture.lightFraction = static_cast<float>(
            std::min(lightSum / (static_cast<double>(SIDE) * SIDE * 0.7853981633974483), 1.0));

        // the table: places spread as the light is. A low discrepancy sequence (every run of it is spread evenly)
        // is taken through the picture's own distribution: a row by the rows' light, then a place in it by the row's
        std::vector<double> rowCumulative(SIDE + 1, 0.0);
        std::vector<double> rowLight(SIDE, 0.0);
        for (int j = 0; j < SIDE; ++j)
        {
            for (int i = 0; i < SIDE; ++i)
                rowLight[static_cast<std::size_t>(j)] +=
                    aperture.picture[static_cast<std::size_t>(j) * SIDE + static_cast<std::size_t>(i)];
            rowCumulative[static_cast<std::size_t>(j) + 1] = rowCumulative[static_cast<std::size_t>(j)] +
                                                             rowLight[static_cast<std::size_t>(j)];
        }
        const double total = rowCumulative[SIDE];
        constexpr double A1 = 0.7548776662466927, A2 = 0.5698402909980532;  // the R2 sequence
        for (int n = 0; n < TAPS; ++n)
        {
            double u = 0.5 + n * A1, v = 0.5 + n * A2;
            u -= std::floor(u);
            v -= std::floor(v);
            const double target = v * total;
            // the row whose light holds the target (the last that starts at or before it, and has some)
            int row = static_cast<int>(std::upper_bound(rowCumulative.begin(), rowCumulative.end(), target) -
                                       rowCumulative.begin()) - 1;
            row = std::clamp(row, 0, SIDE - 1);
            while (row > 0 && rowLight[static_cast<std::size_t>(row)] <= 0.0)
                --row;
            const double rowFraction =
                rowLight[static_cast<std::size_t>(row)] > 0.0
                    ? std::clamp((target - rowCumulative[static_cast<std::size_t>(row)]) /
                                     rowLight[static_cast<std::size_t>(row)],
                                 0.0, 1.0)
                    : 0.5;
            // along the row
            const double along = u * rowLight[static_cast<std::size_t>(row)];
            double passed = 0.0;
            int column = SIDE - 1;
            double columnFraction = 0.5;
            for (int i = 0; i < SIDE; ++i)
            {
                const double here = aperture.picture[static_cast<std::size_t>(row) * SIDE + static_cast<std::size_t>(i)];
                if (here > 0.0 && passed + here >= along)
                {
                    column = i;
                    columnFraction = std::clamp((along - passed) / here, 0.0, 1.0);
                    break;
                }
                passed += here;
            }
            Tap& tap = aperture.taps[static_cast<std::size_t>(n)];
            tap.x = static_cast<float>((column + columnFraction) / SIDE * 2.0 - 1.0);
            tap.y = static_cast<float>((row + rowFraction) / SIDE * 2.0 - 1.0);
        }
        return aperture;
    }

    // The picture's mip levels, each the average of the 2 x 2 of the one before it, down to one texel (the first is the
    // picture itself): a softer shape for the cinematic bokeh's soft edges
    inline std::vector<std::vector<std::uint8_t>> MakeMips(const std::vector<std::uint8_t>& picture)
    {
        std::vector<std::vector<std::uint8_t>> levels;
        levels.push_back(picture);
        for (int size = SIDE / 2; size >= 1; size /= 2)
        {
            const auto& before = levels.back();
            const int beforeSize = size * 2;
            std::vector<std::uint8_t> level(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
            for (int y = 0; y < size; ++y)
                for (int x = 0; x < size; ++x)
                {
                    const auto at = [&](int dx, int dy) {
                        return static_cast<int>(before[static_cast<std::size_t>(y * 2 + dy) *
                                                           static_cast<std::size_t>(beforeSize) +
                                                       static_cast<std::size_t>(x * 2 + dx)]);
                    };
                    level[static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)] =
                        static_cast<std::uint8_t>((at(0, 0) + at(1, 0) + at(0, 1) + at(1, 1) + 2) / 4);
                }
            levels.push_back(std::move(level));
        }
        return levels;
    }
}  // namespace IWXMVM::Components::ApertureSamples
