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
// The flare here is made of fixed parts (a glow, rays, a streak, ghosts, arcs and a halo), so the objects are
// gathered into those: it looks like the preset, it isn't the same picture.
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

    // The settings with the preset's look put in them (what it follows, whether it's on and how it moves stay as they
    // were). Where it can't be read: nothing, with the reason in `message`. Else `message` says what was made of it.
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

        // the flare's colour (on: its objects that use none are tinted by it)
        const bool tinted = preset.flare.Whole(9, 0) != 0;
        const glm::vec3 tint = preset.flare.Colour(4).value_or(glm::vec3(1.0f));
        const auto colourOf = [&](const Object& object) {
            if (object.Whole(7, 0) != 0)
                if (const auto own = object.Colour(4))
                    return *own;
            return tinted ? tint : glm::vec3(1.0f);
        };
        const auto brightnessOf = [](const Object& object) { return std::max(0.0f, object.Number(0, 100.0f)); };
        const auto sizeOf = [](const Object& object) { return std::max(0.0f, object.Number(1, 50.0f)); };
        // (an object that is dark is not in the picture)
        const auto lit = [&](const Object& object) { return brightnessOf(object) > 0.5f; };

        std::vector<const Object*> glows, streaks, ghosts, rings, spikes, caustics;
        std::vector<std::string> skipped;
        for (const auto& object : preset.objects)
        {
            const auto name = Lower(object.name);
            const auto has = [&](const char* word) { return name.find(word) != std::string::npos; };
            if (has("glow"))
                glows.push_back(&object);
            else if (has("streak"))
                streaks.push_back(&object);
            else if (has("iris"))
                ghosts.push_back(&object);
            else if (has("ring") || has("hoop"))
                rings.push_back(&object);
            else if (has("spike") || has("sparkle") || has("glint"))
                spikes.push_back(&object);
            else if (has("caustic"))
                caustics.push_back(&object);
            else if (std::find(skipped.begin(), skipped.end(), object.name) == skipped.end())
                skipped.push_back(object.name);
        }
        const auto keepLit = [&](std::vector<const Object*>& list) {
            std::erase_if(list, [&](const Object* object) { return !lit(*object); });
        };
        for (auto* list : {&glows, &streaks, &ghosts, &rings, &spikes, &caustics})
            keepLit(*list);

        // the brightest of some objects (by brightness and size)
        const auto strongest = [&](const std::vector<const Object*>& list) {
            const Object* best = nullptr;
            float bestWeight = -1.0f;
            for (const auto* object : list)
            {
                const float weight = brightnessOf(*object) * std::max(sizeOf(*object), 1.0f);
                if (weight > bestWeight)
                {
                    best = object;
                    bestWeight = weight;
                }
            }
            return best;
        };

        Settings look = before;
        // (a look of its own: everything it has not is off; how it follows its light and moves stay)
        look.color = glm::vec3(1.0f);
        look.glow = 0.0f;
        look.rays = 0;
        look.rayRainbow = 0.0f;
        look.streak = 0.0f;
        look.ghosts = 0;
        look.ghostRing = 0.0f;
        look.ghostRainbow = 0.0f;
        look.arcs = 0;
        look.halo = 0.0f;
        look.haloRainbow = 0.0f;

        // the glow, and the colour of the flare (that of its brightest glow)
        if (!glows.empty())
        {
            float total = 0.0f, weighted = 0.0f;
            for (const auto* glow : glows)
            {
                total += brightnessOf(*glow);
                weighted += brightnessOf(*glow) * sizeOf(*glow);
            }
            look.glow = std::clamp(0.4f * total / 100.0f, 0.2f, 2.0f);
            look.glowSize = std::clamp(0.005f * weighted / std::max(total, 1.0f), 0.02f, 0.6f);
            look.color = colourOf(*strongest(glows));
        }
        else if (const auto* any = !ghosts.empty() ? strongest(ghosts) : !streaks.empty() ? strongest(streaks) : nullptr)
            look.color = colourOf(*any);
        else if (tinted)
            look.color = tint;

        // the rays: spiked objects
        if (!spikes.empty())
        {
            const auto* spike = strongest(spikes);
            look.rays = 12;
            look.rayAmount = std::clamp(0.5f * brightnessOf(*spike) / 100.0f, 0.1f, 1.5f);
            look.rayLength = std::clamp(0.15f + 0.8f * sizeOf(*spike) / 100.0f, 0.1f, 1.5f);
            look.raySharpness = 0.85f;
            std::vector<glm::vec3> colours;
            for (const auto* object : spikes)
                colours.push_back(colourOf(*object));
            look.rayRainbow = HueSpread(colours);
        }

        // the streak
        if (!streaks.empty())
        {
            float total = 0.0f;
            for (const auto* object : streaks)
                total += brightnessOf(*object);
            const auto* streak = strongest(streaks);
            look.streak = std::clamp(0.5f * total / 100.0f, 0.2f, 2.0f);
            look.streakLength =
                std::clamp(1.2f * sizeOf(*streak) / 100.0f * std::max(streak->Pair(85, {100.0f, 100.0f}).x, 1.0f) / 100.0f, 0.15f, 2.5f);
            look.streakColor = colourOf(*streak);
        }

        // the ghosts: irises (a Multi Iris is many of them: counted twice)
        if (!ghosts.empty())
        {
            std::size_t count = 0;
            std::vector<float> places, sizes, sides;
            std::vector<glm::vec3> colours;
            float amount = 0.0f;
            for (const auto* object : ghosts)
            {
                const bool many = Lower(object->name).find("multi") != std::string::npos;
                count += many ? 2 : 1;
                places.push_back(object->Pair(2, {0.0f, 0.0f}).x / 100.0f);
                sizes.push_back(sizeOf(*object));
                sides.push_back(object->Number(12, 6.0f));
                colours.push_back(colourOf(*object));
                amount += std::min(brightnessOf(*object), 300.0f) / 300.0f;
            }
            amount /= static_cast<float>(ghosts.size());
            look.ghosts = static_cast<std::int32_t>(std::min<std::size_t>(count, 16));
            look.ghostAmount = std::clamp(0.5f * amount, 0.12f, 0.6f);
            float meanSize = 0.0f;
            for (const float size : sizes)
                meanSize += std::min(size, 80.0f);
            look.ghostSize = std::clamp(0.0015f * meanSize / static_cast<float>(sizes.size()), 0.02f, 0.25f);
            if (look.ghosts > 1)
            {
                // (they start 0.4 of the way along the line: the preset's spread is what's kept, and the last one
                // stays on the picture)
                const auto [low, high] = std::minmax_element(places.begin(), places.end());
                const float spacing = places.size() > 1 ? (*high - *low) / static_cast<float>(places.size() - 1) : 0.3f;
                look.ghostSpacing = std::clamp(std::min(spacing, 1.8f / static_cast<float>(look.ghosts - 1)), 0.08f, 0.6f);
            }
            const float sidesMedian = Median(sides, 6.0f);
            look.ghostShape = sidesMedian >= 8.0f ? GhostShape::Octagon : sidesMedian >= 5.0f ? GhostShape::Hexagon : GhostShape::Round;
            look.ghostRainbow = HueSpread(colours);
        }

        // the halo: rings and hoops
        if (!rings.empty())
        {
            const auto* ring = strongest(rings);
            const float place = ring->Find(103) ? ring->Number(103, 0.0f) : ring->Pair(2, {0.0f, 0.0f}).x;
            look.halo = std::clamp(0.4f * brightnessOf(*ring) / 100.0f, 0.05f, 1.5f);
            look.haloRadius = std::clamp(0.3f * sizeOf(*ring) / 100.0f, 0.05f, 0.8f);
            look.haloCenter = std::clamp(place / 100.0f, 0.0f, 1.0f);
            std::vector<glm::vec3> colours;
            for (const auto* object : rings)
                colours.push_back(colourOf(*object));
            look.haloRainbow = HueSpread(colours);
        }

        // the arcs: caustics
        if (!caustics.empty())
        {
            const auto* caustic = strongest(caustics);
            look.arcs = 2;
            look.arcAmount = std::clamp(0.5f * brightnessOf(*caustic) / 100.0f, 0.1f, 1.5f);
            look.arcSize = std::clamp(0.25f * sizeOf(*caustic) / 100.0f, 0.1f, 0.8f);
        }

        std::string parts;
        const auto add = [&](std::size_t count, const char* what) {
            if (count)
                parts += std::format("{}{} {}", parts.empty() ? "" : ", ", count, what);
        };
        add(glows.size(), "glow");
        add(streaks.size(), "streak");
        add(ghosts.size(), "iris");
        add(rings.size(), "ring/hoop");
        add(spikes.size(), "spike");
        add(caustics.size(), "caustic");
        message = std::format("Loaded {}: {}", path.stem().string(), parts.empty() ? "nothing it can draw" : parts);
        if (!skipped.empty())
        {
            message += " (not drawn: ";
            for (std::size_t i = 0; i < skipped.size(); ++i)
                message += (i ? ", " : "") + skipped[i];
            message += ")";
        }
        return look;
    }
}  // namespace IWXMVM::Components::LensFlare::OpticalFlares
