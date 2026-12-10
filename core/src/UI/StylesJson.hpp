#pragma once

#include "UI/Styles.hpp"

#include <map>
#include <nlohmann/json.hpp>
#include <string>

// How the colors a user changed in the built-in looks (UI/Styles.hpp, Styles::Tint) are kept in config.json, under
// "appearance": "tints": one object for each look that has any, named by the look's id, with a number (0xRRGGBB) for each
// color that was changed. Free of the game, so the tests build it.
namespace IWXMVM::UI::Styles
{
    using Tints = std::map<std::string, Tint, std::less<>>;

    // the tints as the JSON object they are kept as: only the looks and colors that were changed (an empty object for none)
    inline nlohmann::json TintsToJson(const Tints& tints)
    {
        auto object = nlohmann::json::object();
        for (const auto& [id, tint] : tints)
        {
            auto one = nlohmann::json::object();
            const auto write = [&](const char* key, const std::optional<std::uint32_t>& value) {
                if (value)
                    one[key] = *value & 0xFFFFFF;
            };
            write("background", tint.background);
            write("text", tint.text);
            write("accent", tint.accent);
            write("deep", tint.deep);
            write("glow", tint.glow);
            if (!one.empty())
                object[id] = one;
        }
        return object;
    }

    // The tints kept in a JSON object: those of the built-in looks this version has (an id it doesn't have, from a newer
    // version, is dropped), each color that is a number (a value of another kind is the look's own), whatever it holds
    // beyond a color's 24 bits cut off
    inline Tints TintsFromJson(const nlohmann::json& node)
    {
        Tints tints;
        if (!node.is_object())
            return tints;
        for (const auto& look : BUILT_IN)
        {
            const auto it = node.find(std::string(look.id));
            if (it == node.end() || !it->is_object())
                continue;
            Tint tint;
            const auto read = [&](const char* key, std::optional<std::uint32_t>& value) {
                const auto found = it->find(key);
                if (found != it->end() && found->is_number_integer())
                    value = static_cast<std::uint32_t>(found->get<std::int64_t>() & 0xFFFFFF);
            };
            read("background", tint.background);
            read("text", tint.text);
            read("accent", tint.accent);
            read("deep", tint.deep);
            read("glow", tint.glow);
            if (tint.Any())
                tints[std::string(look.id)] = tint;
        }
        return tints;
    }
}  // namespace IWXMVM::UI::Styles
