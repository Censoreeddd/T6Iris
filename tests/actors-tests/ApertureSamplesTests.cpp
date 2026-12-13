#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/ApertureSamples.hpp"

using namespace IWXMVM;
namespace Aperture = IWXMVM::Components::ApertureSamples;

namespace
{
    struct Image
    {
        int width;
        int height;
        std::vector<std::uint8_t> rgba;

        Image(int width, int height, std::uint8_t grey = 0, std::uint8_t alpha = 255)
            : width(width), height(height), rgba(static_cast<std::size_t>(width) * height * 4)
        {
            for (std::size_t i = 0; i < rgba.size(); i += 4)
            {
                rgba[i] = rgba[i + 1] = rgba[i + 2] = grey;
                rgba[i + 3] = alpha;
            }
        }

        void Set(int x, int y, std::uint8_t grey, std::uint8_t alpha = 255)
        {
            auto* pixel = &rgba[(static_cast<std::size_t>(y) * width + x) * 4];
            pixel[0] = pixel[1] = pixel[2] = grey;
            pixel[3] = alpha;
        }

        template <class Inside>
        void Fill(Inside inside, std::uint8_t grey = 255, std::uint8_t alpha = 255)
        {
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x)
                    if (inside(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f))
                        Set(x, y, grey, alpha);
        }
    };

    Image Disc(int side = 100, float radius = 40.0f)
    {
        Image image(side, side);
        const float middle = static_cast<float>(side) * 0.5f;
        image.Fill([=](float x, float y) { return std::hypot(x - middle, y - middle) <= radius; });
        return image;
    }

    std::optional<Aperture::Aperture> MakeOf(const Image& image, float rotation = 0.0f, bool invert = false)
    {
        std::string problem;
        auto made = Aperture::Make(image.rgba.data(), image.width, image.height, rotation, invert, problem);
        if (made)
            CHECK(problem.empty());
        else
            CHECK(!problem.empty());
        return made;
    }

    struct Mean
    {
        double x = 0.0, y = 0.0, radiusSquared = 0.0;
    };

    // the taps from the first up to (not including) the last, as a mean
    Mean MeanOf(const Aperture::Aperture& aperture, int first = 0, int last = Aperture::TAPS)
    {
        Mean mean;
        for (int i = first; i < last; ++i)
        {
            const auto& tap = aperture.taps[static_cast<std::size_t>(i)];
            mean.x += tap.x;
            mean.y += tap.y;
            mean.radiusSquared += static_cast<double>(tap.x) * tap.x + static_cast<double>(tap.y) * tap.y;
        }
        const double count = last - first;
        mean.x /= count;
        mean.y /= count;
        mean.radiusSquared /= count;
        return mean;
    }
}  // namespace

TEST("a disc picture makes a disc: round, filling the unit disc, its taps spread evenly over it")
{
    const auto made = MakeOf(Disc());
    CHECK(made.has_value());
    if (!made)
        return;
    CHECK(made->picture.size() == static_cast<std::size_t>(Aperture::SIDE) * Aperture::SIDE);
    CHECK(made->lightFraction > 0.93f && made->lightFraction <= 1.0f);
    // the middle lets light through and the outer ring of texels does not
    CHECK(made->picture[static_cast<std::size_t>(Aperture::SIDE / 2) * Aperture::SIDE + Aperture::SIDE / 2] == 255);
    for (int i = 0; i < Aperture::SIDE; ++i)
    {
        CHECK(made->picture[static_cast<std::size_t>(i)] == 0);
        CHECK(made->picture[static_cast<std::size_t>(Aperture::SIDE - 1) * Aperture::SIDE + i] == 0);
        CHECK(made->picture[static_cast<std::size_t>(i) * Aperture::SIDE] == 0);
        CHECK(made->picture[static_cast<std::size_t>(i) * Aperture::SIDE + Aperture::SIDE - 1] == 0);
    }
    // the corners of the square are past the disc
    CHECK(made->picture[static_cast<std::size_t>(Aperture::SIDE / 8) * Aperture::SIDE + Aperture::SIDE / 8] == 0);
    for (const auto& tap : made->taps)
        CHECK(std::hypot(tap.x, tap.y) <= 1.05f);
    // (a disc's mean square radius is a half; its middle is the middle)
    const auto mean = MeanOf(*made);
    CHECK_NEAR(mean.x, 0.0, 0.05);
    CHECK_NEAR(mean.y, 0.0, 0.05);
    CHECK_NEAR(mean.radiusSquared, 0.5, 0.05);
}

TEST("any run of taps is spread over the whole shape, so a pixel may start anywhere and take as few as it needs")
{
    const auto made = MakeOf(Disc());
    CHECK(made.has_value());
    if (!made)
        return;
    for (const int first : {0, 40, 100, 177, 224})
    {
        const auto mean = MeanOf(*made, first, first + 32);
        CHECK_NEAR(mean.x, 0.0, 0.2);
        CHECK_NEAR(mean.y, 0.0, 0.2);
        CHECK_NEAR(mean.radiusSquared, 0.5, 0.15);
    }
    // and all four quarters have taps in every run of 32
    for (const int first : {0, 64, 128, 192})
    {
        std::array<int, 4> quarters{};
        for (int i = first; i < first + 32; ++i)
        {
            const auto& tap = made->taps[static_cast<std::size_t>(i)];
            ++quarters[(tap.x >= 0.0f ? 1 : 0) + (tap.y >= 0.0f ? 2 : 0)];
        }
        for (const int count : quarters)
            CHECK(count >= 2);
    }
}

TEST("the same picture makes the same aperture, and a turn of a whole circle changes none of it")
{
    const auto a = MakeOf(Disc(100, 30.0f));
    const auto b = MakeOf(Disc(100, 30.0f));
    CHECK(a && b);
    if (!(a && b))
        return;
    CHECK(a->picture == b->picture);
    for (std::size_t i = 0; i < a->taps.size(); ++i)
    {
        CHECK(a->taps[i].x == b->taps[i].x);
        CHECK(a->taps[i].y == b->taps[i].y);
    }
    Image heart(100, 100);
    heart.Fill([](float x, float y) { return x > 20 && x < 70 && y > 30 && y < 60; });
    const auto still = MakeOf(heart, 0.0f);
    const auto full = MakeOf(heart, 360.0f);
    CHECK(still && full);
    if (!(still && full))
        return;
    int differing = 0;
    for (std::size_t i = 0; i < still->picture.size(); ++i)
        differing += std::abs(static_cast<int>(still->picture[i]) - static_cast<int>(full->picture[i])) > 2;
    CHECK(differing < 20);
}

TEST("the shape's way up is the picture's, and a turn above 0 is counter-clockwise as it is seen")
{
    // a triangle pointing up: a narrow top and a wide bottom, so more of its light is below the middle
    Image up(100, 100);
    up.Fill([](float x, float y) { return y > 15 && y < 85 && std::abs(x - 50.0f) < (y - 15.0f) * 0.5f; });
    const auto pointingUp = MakeOf(up);
    CHECK(pointingUp.has_value());
    if (pointingUp)
    {
        const auto mean = MeanOf(*pointingUp);
        CHECK(mean.y > 0.05);  // (y is down)
        CHECK_NEAR(mean.x, 0.0, 0.06);
    }
    // the same drawn pointing down has its light above the middle
    Image down(100, 100);
    down.Fill([](float x, float y) { return y > 15 && y < 85 && std::abs(x - 50.0f) < (85.0f - y) * 0.5f; });
    const auto pointingDown = MakeOf(down);
    CHECK(pointingDown.has_value());
    if (pointingDown)
        CHECK(MeanOf(*pointingDown).y < -0.05);

    // a patch at the right of the picture, turned
    Image right(100, 100);
    right.Fill([](float x, float y) { return x > 70 && x < 90 && y > 40 && y < 60; });
    const auto turn0 = MakeOf(right, 0.0f);
    const auto turn90 = MakeOf(right, 90.0f);
    const auto turn180 = MakeOf(right, 180.0f);
    const auto turnBack = MakeOf(right, -90.0f);
    CHECK(turn0 && turn90 && turn180 && turnBack);
    if (!(turn0 && turn90 && turn180 && turnBack))
        return;
    CHECK(MeanOf(*turn0).x > 0.4);
    CHECK_NEAR(MeanOf(*turn0).y, 0.0, 0.1);
    // 90 degrees counter-clockwise takes the right to the top (y is down)
    CHECK(MeanOf(*turn90).y < -0.4);
    CHECK_NEAR(MeanOf(*turn90).x, 0.0, 0.1);
    CHECK(MeanOf(*turn180).x < -0.4);
    CHECK_NEAR(MeanOf(*turn180).y, 0.0, 0.1);
    CHECK(MeanOf(*turnBack).y > 0.4);
    CHECK_NEAR(MeanOf(*turnBack).x, 0.0, 0.1);
    // a turn keeps the shape's size: the picture's light is as much
    CHECK_NEAR(turn90->lightFraction, turn0->lightFraction, 0.02);
}

TEST("the taps are spread as the light is: a place that lets half as much through gets half as many taps")
{
    Image two(100, 100);
    two.Fill([](float x, float y) { return x > 10 && x < 30 && y > 40 && y < 60; }, 255);
    two.Fill([](float x, float y) { return x > 70 && x < 90 && y > 40 && y < 60; }, 128);
    const auto made = MakeOf(two);
    CHECK(made.has_value());
    if (!made)
        return;
    int left = 0;
    for (const auto& tap : made->taps)
        left += tap.x < 0.0f;
    // the left lets 255 through for the right's 128: two thirds of the taps
    CHECK(left > 256 * 0.60 && left < 256 * 0.74);
}

TEST("a picture with transparency is a shape cut out of it, whatever colour it is, and Invert flips it")
{
    // a dark patch at the right of a picture that is white and clear all over: its opacity is the light, not how
    // bright it is
    Image cutout(64, 64, 255, 0);
    cutout.Fill([](float x, float y) { return x > 44 && x < 60 && y > 24 && y < 40; }, 0, 255);
    const auto made = MakeOf(cutout);
    CHECK(made.has_value());
    if (made)
    {
        CHECK(MeanOf(*made).x > 0.4);
        CHECK(made->lightFraction < 0.5f);
    }
    // inverted, the patch is the hole and the rest the shape
    const auto inverted = MakeOf(cutout, 0.0f, true);
    CHECK(inverted.has_value());
    if (inverted)
        CHECK(MeanOf(*inverted).x < 0.1);

    // a few see-through pixels (less than a hundredth) on a light shape on black do not make the black the shape
    Image stray = Disc();
    for (int x = 0; x < 20; ++x)
        stray.Set(x, 0, 0, 0);
    const auto strayed = MakeOf(stray);
    CHECK(strayed.has_value());
    if (strayed)
    {
        CHECK(MeanOf(*strayed).radiusSquared < 0.6);
        CHECK(strayed->lightFraction > 0.9f);
    }
    // an opaque picture's light is its brightness: a bright disc on black is the shape, a dark disc is the hole
    const auto bright = MakeOf(Disc());
    CHECK(bright.has_value());
    const auto hole = MakeOf(Disc(), 0.0f, true);
    CHECK(hole.has_value());
    if (bright && hole)
    {
        CHECK(MeanOf(*bright).radiusSquared < 0.6);
        // the light is out in the corners, past the disc, as far from the middle as the corners are
        CHECK(MeanOf(*hole).radiusSquared > 0.5);
        for (const auto& tap : hole->taps)
            CHECK(std::hypot(tap.x, tap.y) > 0.45f);
        CHECK(hole->lightFraction > 0.3f);
    }
}

TEST("a picture that lets no light through, or none at all, is no aperture and says why")
{
    std::string problem;
    CHECK(!Aperture::Make(nullptr, 10, 10, 0.0f, false, problem).has_value());
    CHECK(!problem.empty());
    const Image none(10, 10);
    CHECK(!Aperture::Make(none.rgba.data(), 0, 10, 0.0f, false, problem).has_value());
    CHECK(!problem.empty());
    CHECK(!Aperture::Make(none.rgba.data(), 10, 0, 0.0f, false, problem).has_value());
    CHECK(!problem.empty());
    // all dark, and all light inverted
    CHECK(!MakeOf(Image(32, 32, 0)).has_value());
    CHECK(!MakeOf(Image(32, 32, 255), 0.0f, true).has_value());
    CHECK(!MakeOf(Image(32, 32, 255, 0)).has_value());
    // all light is the whole square's, which takes 2/pi of the disc about its corners
    const auto all = MakeOf(Image(32, 32, 255));
    CHECK(all.has_value());
    if (all)
        CHECK_NEAR(all->lightFraction, 2.0 / 3.14159265358979, 0.05);
    // a picture of one pixel, and of a line, make something and never anything but numbers
    for (const auto& image : {Image(1, 1, 255), Image(200, 1, 255), Image(1, 200, 255), Image(3, 2, 255)})
    {
        const auto made = MakeOf(image, 33.0f);
        CHECK(made.has_value());
        if (!made)
            continue;
        for (const auto& tap : made->taps)
        {
            CHECK(std::isfinite(tap.x) && std::isfinite(tap.y));
            CHECK(std::abs(tap.x) <= 1.0f && std::abs(tap.y) <= 1.0f);
        }
        CHECK(made->lightFraction >= 0.0f && made->lightFraction <= 1.0f);
    }
}

TEST("a big or a lopsided picture is the shape in the middle of the unit disc")
{
    // a shape off to the corner of a big picture is as big as it is far from the picture's middle, so it is put
    // about that middle, not its own
    Image corner(300, 200);
    corner.Fill([](float x, float y) { return x > 20 && x < 60 && y > 20 && y < 60; });
    const auto made = MakeOf(corner);
    CHECK(made.has_value());
    if (made)
    {
        const auto mean = MeanOf(*made);
        CHECK(mean.x < -0.4);
        CHECK(mean.y < -0.2);
        for (const auto& tap : made->taps)
            CHECK(std::hypot(tap.x, tap.y) <= 1.05f);
    }
    // a wide picture and a tall one with the same disc in their middle make the same shape
    Image wide(200, 100), tall(100, 200);
    wide.Fill([](float x, float y) { return std::hypot(x - 100.0f, y - 50.0f) <= 30.0f; });
    tall.Fill([](float x, float y) { return std::hypot(x - 50.0f, y - 100.0f) <= 30.0f; });
    const auto a = MakeOf(wide), b = MakeOf(tall);
    CHECK(a && b);
    if (a && b)
    {
        int differing = 0;
        for (std::size_t i = 0; i < a->picture.size(); ++i)
            differing += std::abs(static_cast<int>(a->picture[i]) - static_cast<int>(b->picture[i])) > 40;
        CHECK(differing < 40);
        CHECK_NEAR(a->lightFraction, b->lightFraction, 0.03);
    }
}

TEST("the picture's mips average four texels each down to one, and keep what a flat picture is")
{
    const auto made = MakeOf(Disc());
    CHECK(made.has_value());
    if (!made)
        return;
    const auto mips = Aperture::MakeMips(made->picture);
    CHECK(mips.size() == static_cast<std::size_t>(Aperture::MIP_LEVELS));
    int side = Aperture::SIDE;
    for (const auto& level : mips)
    {
        CHECK(level.size() == static_cast<std::size_t>(side) * side);
        side = std::max(side / 2, 1);
    }
    CHECK(mips.back().size() == 1);
    // every level has about the picture's average light
    const auto average = [](const std::vector<std::uint8_t>& level) {
        double sum = 0.0;
        for (const auto texel : level)
            sum += texel;
        return sum / static_cast<double>(level.size());
    };
    for (const auto& level : mips)
        CHECK_NEAR(average(level), average(mips.front()), 4.0);
    // a flat picture stays flat, whatever its level
    const std::vector<std::uint8_t> flat(static_cast<std::size_t>(Aperture::SIDE) * Aperture::SIDE, 200);
    for (const auto& level : Aperture::MakeMips(flat))
        for (const auto texel : level)
            CHECK(texel == 200);
    // (the first is the picture itself)
    CHECK(mips.front() == made->picture);
}
