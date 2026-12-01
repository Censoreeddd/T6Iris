#pragma once
#include "StdInclude.hpp"
#include "LensFlare.hpp"

#include <cctype>
#include <cmath>
#include <cstring>
#include <format>
#include <iterator>
#include <optional>

// Reads a preset of Video Copilot's Optical Flares (.ofp) and sets the lens flare's controls from it.
//
// A preset is a flare made of lens objects (Glow, Iris, Multi Iris, Streak, Ring, Hoop, Spike Ball, Caustic,
// Shimmer...), each with its own brightness, size, place on the line through the light, colour and many settings of its
// own. The file is a stream of tagged blocks: a tag and a length (each 16 bits, little-endian), then the block.
//   0x0BB8 / 0x0FA0   the start of the flare / of its first object (no data of use)
//   0x0001 (4 bytes)  starts an object: its kind (1 Glow, 2 Streak, 4 Multi Iris, 5 Shimmer, 6 Ring, 7 Hoop,
//                     11 Spike Ball, 12 Caustic, 15 Iris)
//   0x0002 (64 bytes) the object's name
//   0x0032 (4 bytes)  starts a setting: its number; 0x0033 (4): how its value is stored (0 one number, 1 two numbers,
//                     2 a colour as red, green, blue bytes, 3 and 4 a whole number...); 0x0034 (32): the value
//   0x03E8            the end of an object
// The settings before the first object are the flare's own, then each object's follow it. Settings of an object
// (numbers as the plug-in's panel shows them): 0 brightness (%), 1 size, 85 scale (x, y in %), 2 the place along the
// line through the light (as a % of the way to the picture's centre; a Hoop's is 103), 4 colour, 7 whether that colour
// is used (0: the flare's), 12 the sides of an iris, 92 how opaque it is.
//
// Each object is kept and drawn on its own (the shader's object path), at its place on the line from the light through
// the picture's centre. What the settings mean was read off the plug-in's panels and its preview: the flare's own
// 112 is its Scale (%) and 8 its Aspect Ratio (2: anamorphic, everything wider), 4 its colour; an object's 6 is how it
// translates (0 along the line, 1 across only, 2 up and down only, 4 custom with 23), 8 its aspect, 11 its shape (0
// polygon, 1 circle, 2 a soft texture), 12/42/87 a polygon's sides/roundness/turn, 17 its smoothness, and a Multi Iris's
// 13 spread, 14 number, 15 scale random, 16 brightness random, 35 colour random, 18 seed, 61 spread random. Still
// guessed, so the picture is near the plug-in's, not the same: the textures' pictures, the dynamic triggers, the outline,
// circular completion and chromatic aberration are not drawn.
namespace IWXMVM::Components::LensFlare::OpticalFlares
{
    namespace Detail
    {
        struct Setting
        {
            std::uint32_t id = 0;
            std::uint32_t type = 0;
            std::array<std::uint8_t, 32> value{};
        };

        struct Object
        {
            std::uint32_t kind = 0;
            std::string name;
            std::vector<Setting> settings;

            const Setting* Find(std::uint32_t id) const
            {
                for (const auto& setting : settings)
                    if (setting.id == id)
                        return &setting;
                return nullptr;
            }
            float Number(std::uint32_t id, float fallback) const
            {
                const auto* setting = Find(id);
                if (!setting || setting->type > 1)
                    return fallback;
                float value;
                std::memcpy(&value, setting->value.data(), sizeof(value));
                return std::isfinite(value) ? value : fallback;
            }
            // (the first of a pair of numbers, the second)
            glm::vec2 Pair(std::uint32_t id, glm::vec2 fallback) const
            {
                const auto* setting = Find(id);
                if (!setting || setting->type != 1)
                    return fallback;
                float values[2];
                std::memcpy(values, setting->value.data(), sizeof(values));
                if (!std::isfinite(values[0]) || !std::isfinite(values[1]))
                    return fallback;
                return {values[0], values[1]};
            }
            int Whole(std::uint32_t id, int fallback) const
            {
                const auto* setting = Find(id);
                if (!setting || setting->type < 3)
                    return fallback;
                std::int32_t value;
                std::memcpy(&value, setting->value.data(), sizeof(value));
                return value;
            }
            std::optional<glm::vec3> Colour(std::uint32_t id) const
            {
                const auto* setting = Find(id);
                if (!setting || setting->type != 2)
                    return std::nullopt;
                return glm::vec3(setting->value[0], setting->value[1], setting->value[2]) / 255.0f;
            }
        };

        struct Preset
        {
            Object flare;  // the flare's own settings
            std::vector<Object> objects;
        };

        inline std::string Lower(std::string text)
        {
            for (auto& c : text)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return text;
        }

        inline std::optional<Preset> Read(const std::vector<std::uint8_t>& bytes)
        {
            if (bytes.size() < 8 || bytes[0] != 'O' || bytes[1] != 'F' || bytes[2] != 'P')
                return std::nullopt;
            Preset preset;
            Object* current = &preset.flare;
            std::size_t at = 4;
            while (at + 4 <= bytes.size())
            {
                const std::uint16_t tag = static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1] << 8));
                const std::size_t length = static_cast<std::size_t>(bytes[at + 2] | (bytes[at + 3] << 8));
                at += 4;
                if (at + length > bytes.size())
                    break;
                const std::uint8_t* data = bytes.data() + at;
                at += length;
                const auto whole = [&]() {
                    std::uint32_t value = 0;
                    std::memcpy(&value, data, std::min<std::size_t>(length, sizeof(value)));
                    return value;
                };
                switch (tag)
                {
                    case 0x0001:
                        if (length == 4)
                        {
                            current = &preset.objects.emplace_back();
                            current->kind = whole();
                        }
                        break;
                    case 0x0002:
                        if (current != &preset.flare)
                        {
                            std::size_t size = 0;
                            while (size < length && data[size] != 0)
                                ++size;
                            current->name.assign(reinterpret_cast<const char*>(data), size);
                        }
                        break;
                    case 0x0032:
                        if (length == 4)
                            current->settings.push_back({.id = whole()});
                        break;
                    case 0x0033:
                        if (length == 4 && !current->settings.empty())
                            current->settings.back().type = whole();
                        break;
                    case 0x0034:
                        if (!current->settings.empty())
                            std::memcpy(current->settings.back().value.data(), data, std::min<std::size_t>(length, 32));
                        break;
                    default:
                        break;
                }
            }
            if (preset.objects.empty())
                return std::nullopt;
            return preset;
        }

        // How varied a set of colours' hues are (0 one hue or none, 1 all of them), for the rainbow amounts
        inline float HueSpread(const std::vector<glm::vec3>& colours)
        {
            if (colours.size() < 2)
                return 0.0f;
            glm::vec2 sum(0.0f);
            float weight = 0.0f;
            for (const auto& c : colours)
            {
                const float high = std::max({c.r, c.g, c.b});
                const float low = std::min({c.r, c.g, c.b});
                const float saturation = high > 0.0f ? (high - low) / high : 0.0f;
                if (saturation < 0.05f)
                    continue;
                const float hue = std::atan2(1.7320508f * (c.g - c.b), 2.0f * c.r - c.g - c.b);
                sum += saturation * glm::vec2(std::cos(hue), std::sin(hue));
                weight += saturation;
            }
            if (weight <= 0.0f)
                return 0.0f;
            const float agreement = glm::length(sum) / weight;
            const float colourful = std::min(1.0f, weight / static_cast<float>(colours.size()) * 1.5f);
            return std::clamp((1.0f - agreement) * colourful * 1.5f, 0.0f, 1.0f);
        }

        inline float Median(std::vector<float> values, float fallback)
        {
            if (values.empty())
                return fallback;
            std::sort(values.begin(), values.end());
            return values[values.size() / 2];
        }
    }  // namespace Detail

    namespace Detail
    {
        // one random number from a seed (the same everywhere the same preset is read)
        inline float Random(float seed, int i, int j)
        {
            const float x = std::sin(seed * 12.9898f + static_cast<float>(i) * 78.233f + static_cast<float>(j) * 37.719f) *
                            43758.5453f;
            return x - std::floor(x);
        }

        // a colour with its hue turned (a part of the whole circle)
        inline glm::vec3 HueShifted(glm::vec3 c, float turn)
        {
            const float high = std::max({c.r, c.g, c.b});
            const float low = std::min({c.r, c.g, c.b});
            const float chroma = high - low;
            if (chroma < 0.0001f)
                return c;
            float h;
            if (high == c.r)
                h = std::fmod((c.g - c.b) / chroma + 6.0f, 6.0f);
            else if (high == c.g)
                h = (c.b - c.r) / chroma + 2.0f;
            else
                h = (c.r - c.g) / chroma + 4.0f;
            h = std::fmod(h / 6.0f + turn + 4.0f, 1.0f);
            const float saturation = chroma / high;
            const glm::vec3 k = glm::clamp(glm::abs(glm::fract(h + glm::vec3(0.0f, 2.0f / 3.0f, 1.0f / 3.0f)) * 6.0f - 3.0f) - 1.0f,
                                           0.0f, 1.0f);
            return high * (glm::vec3(1.0f - saturation) + saturation * k);
        }

        // how the picture's units are taken from the settings (found against the plug-in's own preview)
        constexpr float SIZE_UNIT = 0.25f;     // a size of 100% is this much of the picture's height (iris radius)
        constexpr float GLOW_UNIT = 0.15f;     // the same for a glow's half-brightness radius
        constexpr float IRIS_GAIN = 0.05f;     // how bright an iris is for its brightness (big ones are dimmer)

        enum Shape : int
        {
            ShapeGlow = 0,
            ShapePolygon = 1,
            ShapeStreak = 2,
            ShapeRing = 3,
            ShapeSpikes = 4,
        };
        enum ColourMode : int
        {
            ColourOwn = 0,
            ColourSpectrum = 1,
            ColourGradient = 2,
            ColourFlare = 3,
        };

        struct Instance
        {
            float shape = 0, along = 0, across = 0, down = 0;  // across, down: how much of the line's length it moves
            float offsetX = 0, offsetY = 0, rotation = 0, brightness = 0;
            float radiusX = 0, radiusY = 0, p0 = 0, p1 = 0, p2 = 0, p3 = 0, p4 = 0;
            glm::vec3 colour{1.0f}, colour2{1.0f};
            float colourMode = ColourFlare, hueRange = 1.0f, hueOffset = 0.0f;

            void Write(std::vector<float>& out) const
            {
                const float v[ObjectFloats] = {shape,       along,      across,     down,     offsetX,  offsetY,
                                               rotation,    brightness, radiusX,    radiusY,  p0,       p1,
                                               colour.r,    colour.g,   colour.b,   colourMode, colour2.r, colour2.g,
                                               colour2.b,   p2,         p3,         p4,       hueRange, hueOffset};
                out.insert(out.end(), std::begin(v), std::end(v));
            }
        };

        // An iris's brightness for what it was set to: a big one spreads its light
        inline float IrisBrightness(float brightness, float radius)
        {
            return brightness * IRIS_GAIN * std::min(1.0f, std::pow(0.06f / std::max(radius, 0.0001f), 1.5f));
        }

        // The objects of the preset as shader instances. `thin`: how much of their number to keep (1 all), for a
        // preset with more than the shader holds.
        inline std::vector<Instance> Instances(const Preset& preset, float thin, std::size_t& objectCount)
        {
            std::vector<Instance> list;
            const float globalScale = std::max(preset.flare.Number(112, 100.0f), 0.0f) / 100.0f;
            const float globalAspect = std::max(preset.flare.Number(8, 1.0f), 0.05f);
            const glm::vec3 globalColour = preset.flare.Colour(4).value_or(glm::vec3(1.0f));
            objectCount = 0;
            int index = -1;
            for (const auto& object : preset.objects)
            {
                ++index;
                const float brightness = std::max(0.0f, object.Number(0, 100.0f)) / 100.0f;
                if (brightness <= 0.0f)
                    continue;
                ++objectCount;
                const int kind = static_cast<int>(object.kind);
                const float scale = std::max(0.0f, object.Number(1, 100.0f)) / 100.0f * globalScale;
                const glm::vec2 stretch = object.Pair(85, {100.0f, 100.0f}) / 100.0f;
                const float aspect = std::max(object.Number(8, 1.0f), 0.05f);
                const float stretchX = stretch.x * globalAspect * (kind == 7 ? 1.0f : aspect);
                const float stretchY = stretch.y;
                const float rotation = glm::radians(object.Number(5, 0.0f));
                glm::vec2 position = kind == 7 ? glm::vec2(object.Number(103, 100.0f), 0.0f) : object.Pair(2, {0.0f, 0.0f});
                const glm::vec2 offset = object.Pair(3, {0.0f, 0.0f});
                const int colourSource = object.Whole(7, 0);
                const glm::vec3 own = object.Colour(4).value_or(glm::vec3(1.0f));
                const glm::vec3 own2 = object.Colour(102).value_or(glm::vec3(1.0f));
                const int translation = object.Whole(6, 0);
                const glm::vec2 custom = object.Pair(23, {100.0f, 100.0f}) / 100.0f;

                Instance base;
                base.across = translation == 2 ? 0.0f : translation == 4 ? custom.x : 1.0f;
                base.down = translation == 1 ? 0.0f : translation == 4 ? custom.y : 1.0f;
                base.along = position.x / 100.0f;
                base.offsetX = offset.x * 0.01f;
                base.offsetY = (position.y + offset.y) * 0.01f;
                base.rotation = rotation;
                base.brightness = brightness;
                base.hueRange = object.Number(49, 360.0f) / 360.0f;
                base.hueOffset = object.Number(50, 0.0f) / 100.0f;
                base.colour2 = own2;
                switch (colourSource)
                {
                    case 1:
                        base.colourMode = ColourOwn;
                        base.colour = own;
                        break;
                    case 2:
                        base.colourMode = ColourSpectrum;
                        break;
                    case 3:
                        base.colourMode = ColourGradient;
                        base.colour = own;
                        break;
                    default:
                        base.colourMode = ColourFlare;
                        base.colour = globalColour;
                        break;
                }

                switch (kind)
                {
                    case 1:  // Glow
                    {
                        Instance glow = base;
                        glow.shape = ShapeGlow;
                        glow.radiusX = std::max(GLOW_UNIT * scale * stretchX, 0.0003f);
                        glow.radiusY = std::max(GLOW_UNIT * scale * stretchY, 0.0003f);
                        list.push_back(glow);
                        break;
                    }
                    case 4:   // Multi Iris
                    case 14:  // Lens Orbs
                    case 15:  // Iris
                    case 5:   // Shimmer
                    case 12:  // Caustic
                    {
                        Instance iris = base;
                        iris.shape = ShapePolygon;
                        iris.radiusX = std::max(SIZE_UNIT * scale * stretchX, 0.0003f);
                        iris.radiusY = std::max(SIZE_UNIT * scale * stretchY, 0.0003f);
                        const int shape = object.Whole(11, 0);
                        float sides = std::round(object.Number(12, 6.0f));
                        float smooth = object.Number(17, 0.0f) / 100.0f;
                        if (shape == 1 || shape == 2)
                            sides = 0.0f;
                        if (shape == 2)
                            smooth = std::max(smooth, 0.9f);
                        if (kind == 5 || kind == 12)
                        {
                            sides = 0.0f;
                            smooth = 1.0f;
                            iris.brightness *= 0.5f;
                        }
                        iris.p0 = sides;
                        iris.p1 = std::clamp(object.Number(42, 20.0f) / 100.0f, 0.0f, 1.0f);
                        iris.p2 = 0.04f + std::clamp(smooth, 0.0f, 1.0f) * 0.9f;
                        iris.p3 = glm::radians(object.Number(87, 0.0f));
                        iris.p4 = smooth >= 0.5f ? 1.0f : 0.0f;
                        const float radius = SIZE_UNIT * scale;
                        if (kind == 15 || kind == 5 || kind == 12)
                        {
                            iris.brightness = IrisBrightness(iris.brightness, radius);
                            list.push_back(iris);
                            break;
                        }
                        // (on a custom line the copies start at the light and run twice the spread, half as many as it says)
                        const bool onLine = translation == 4 && kind == 4;
                        const int number = std::clamp(
                            static_cast<int>(std::lround(object.Number(14, 10.0f) * thin * (onLine ? 0.5f : 1.0f))), 1, 200);
                        const int copies = kind == 14 ? std::max(1, static_cast<int>(10 * thin)) : number;
                        const float spread = (kind == 14 ? std::min(object.Number(14, 100.0f) / 100.0f, 3.0f)
                                                         : object.Number(13, 100.0f) / 100.0f) *
                                             (onLine ? 2.0f : 1.0f);
                        const float spreadRandom = object.Number(61, 0.0f) / 100.0f;
                        const float seed = object.Number(18, 5000.0f);
                        const float scaleRandom = object.Number(15, 50.0f) / 100.0f;
                        const float brightnessRandom = object.Number(16, 50.0f) / 100.0f;
                        const float colourRandom = object.Number(35, 0.0f) / 100.0f;
                        for (int i = 0; i < copies; ++i)
                        {
                            float u[6];
                            for (int j = 0; j < 6; ++j)
                                u[j] = Random(seed + static_cast<float>(index) * 7.0f, i, j);
                            const float t = copies > 1 ? static_cast<float>(i) / static_cast<float>(copies - 1) : 0.5f;
                            Instance copy = iris;
                            // (the copies run along their line, each moved along it by up to its random share of the gap: the line stays a line)
                            copy.along = (onLine ? 0.0f : std::abs(position.x) / 100.0f) + spread * t +
                                         (2.0f * u[0] - 1.0f) * spreadRandom * spread / static_cast<float>(std::max(copies, 1));
                            const float copyScale = 1.0f - scaleRandom * u[2];
                            copy.radiusX *= copyScale;
                            copy.radiusY *= copyScale;
                            copy.brightness = IrisBrightness(brightness * (1.0f - brightnessRandom * u[3]), radius * copyScale) *
                                              (onLine ? 3.5f : 1.0f);  // (the dots of a line: the plug-in draws them bright)
                            if (colourRandom > 0.0f && colourSource != 2)
                            {
                                copy.colour = HueShifted(colourSource == 0 ? globalColour : own, (2.0f * u[4] - 1.0f) * colourRandom * 0.5f);
                                if (colourSource == 0)
                                    copy.colourMode = ColourOwn;
                            }
                            list.push_back(copy);
                        }
                        break;
                    }
                    case 2:  // Streak
                    {
                        const int lines = std::max(1, static_cast<int>(object.Number(32, 1.0f)));
                        const float span = glm::radians(object.Number(33, 180.0f));
                        const float length = object.Number(68, 200.0f) / 100.0f;
                        const float halo = object.Number(69, 40.0f) / 100.0f;
                        const float radius = SIZE_UNIT * scale;
                        for (int i = 0; i < lines; ++i)
                        {
                            Instance streak = base;
                            streak.shape = ShapeStreak;
                            streak.rotation = rotation + static_cast<float>(i) * span / static_cast<float>(lines);
                            streak.radiusX = streak.radiusY = 1.0f;
                            streak.p0 = std::max(radius * stretchY * 0.15f, 0.0002f);  // the bright line's thickness
                            streak.p1 = std::max(length * 0.25f, 0.001f);              // how far along it fades
                            streak.p2 = halo * 0.3f;                                   // the soft part's share
                            streak.p3 = std::max(radius * stretchY * 0.8f, 0.0002f);   // its thickness
                            streak.brightness = IrisBrightness(brightness, radius);
                            list.push_back(streak);
                        }
                        break;
                    }
                    case 6:  // Ring
                    case 7:  // Hoop
                    {
                        Instance ring = base;
                        ring.shape = ShapeRing;
                        float radius, width;
                        if (kind == 6)
                        {
                            radius = SIZE_UNIT * scale;
                            width = std::max(object.Number(56, 20.0f), 2.0f) / 100.0f;
                        }
                        else
                        {
                            radius = SIZE_UNIT * object.Number(52, 100.0f) / 100.0f * globalScale;
                            width = std::max(object.Number(67, 20.0f), 3.0f) / 200.0f;
                        }
                        ring.radiusX = std::max(radius, 0.0003f);
                        ring.radiusY = std::max(width * radius * 0.5f, 0.0002f);
                        ring.brightness = IrisBrightness(brightness, radius);
                        list.push_back(ring);
                        break;
                    }
                    case 8:   // Glint
                    case 9:   // Sparkle
                    case 11:  // Spike Ball
                    {
                        Instance spikes = base;
                        spikes.shape = ShapeSpikes;
                        const float radius = SIZE_UNIT * scale;
                        const float length = object.Number(52, 100.0f) / 100.0f;
                        const float count = kind == 8 ? 2.0f : kind == 9 ? std::round(object.Number(13, 40.0f) / 10.0f) + 4.0f : 12.0f;
                        spikes.radiusX = std::max(radius * 0.4f, 0.0003f);
                        spikes.radiusY = std::max(length * 0.1f, 0.0003f);
                        spikes.p0 = count;
                        spikes.p1 = object.Number(65, 50.0f) / 100.0f;
                        spikes.p2 = std::max(length * 0.25f, 0.0003f);
                        spikes.brightness = IrisBrightness(brightness, radius);
                        list.push_back(spikes);
                        break;
                    }
                    default:
                        break;
                }
            }
            return list;
        }
    }  // namespace Detail

    // The settings with the preset's objects put in them (what it follows, whether it's on and how it moves stay as
    // they were). Where it can't be read: nothing, with the reason in `message`. Else `message` says what was made of it.
    inline std::optional<Settings> Import(const std::filesystem::path& path, const Settings& before, std::string& message)
    {
        using namespace Detail;
        std::vector<std::uint8_t> bytes;
        {
            std::ifstream file(path, std::ios::binary);
            if (!file)
            {
                message = "The file couldn't be opened";
                return std::nullopt;
            }
            bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
        }
        const auto read = Read(bytes);
        if (!read)
        {
            message = "That isn't an Optical Flares preset (or it has no lens objects)";
            return std::nullopt;
        }
        const auto& preset = *read;

        // (a preset with more than the shader holds: the many of its Multi Irises thinned)
        std::size_t objectCount = 0;
        float thin = 1.0f;
        auto list = Instances(preset, thin, objectCount);
        for (int attempt = 0; attempt < 12 && list.size() > MaxObjects; ++attempt)
        {
            thin *= 0.75f;
            list = Instances(preset, thin, objectCount);
        }
        if (list.size() > MaxObjects)
            list.resize(MaxObjects);
        if (list.empty())
        {
            message = "That preset has nothing the flare can draw";
            return std::nullopt;
        }

        Settings look = before;
        look.objects.clear();
        look.objects.reserve(list.size() * ObjectFloats);
        for (const auto& instance : list)
            instance.Write(look.objects);
        look.objectsName = path.stem().string();
        look.color = preset.flare.Colour(4).value_or(glm::vec3(1.0f));
        message = std::format("Loaded {}: {} objects drawn each on its own{}", look.objectsName, objectCount,
                              thin < 1.0f ? " (their copies thinned to fit)" : "");
        return look;
    }
}  // namespace IWXMVM::Components::LensFlare::OpticalFlares
