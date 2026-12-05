#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>
#include "UI/LayoutMath.hpp"

namespace IWXMVM::UI::SavedLayouts
{
    using Collection = std::map<std::string, LayoutMath::Sizes, std::less<>>;
    inline constexpr std::size_t MAX_LAYOUTS = 32;
    inline constexpr std::size_t MAX_NAME_BYTES = 64;

    inline const char* NameError(std::string_view name)
    {
        if (name.empty() || name.front() == ' ' || name.back() == ' ')
            return "Enter a name without leading or trailing spaces.";
        if (name.size() > MAX_NAME_BYTES)
            return "This name is too long.";
        // Dear ImGui interprets ## in widget labels as a hidden ID.
        if (name.find("##") != std::string_view::npos ||
            std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; }))
            return "Remove control characters and double # signs.";
        return nullptr;
    }

    inline bool ValidSizes(const LayoutMath::Sizes& sizes)
    {
        const auto valid = [](float size) { return std::isfinite(size) && size > 0 && size <= 10000; };
        return valid(sizes.panel) && valid(sizes.timeline) && valid(sizes.timelineWithGraph);
    }

    enum class MergeResult { Saved, Conflict, Full };

    // Apply only this editor's changed names to the latest disk snapshot under the store lock.
    inline MergeResult Merge(const Collection& base, const Collection& desired, Collection& current)
    {
        std::set<std::string> names;
        for (const auto& entry : base)
            names.insert(entry.first);
        for (const auto& entry : desired)
            names.insert(entry.first);
        const auto get = [](const Collection& data, const std::string& key) -> std::optional<LayoutMath::Sizes> {
            const auto found = data.find(key);
            return found == data.end() ? std::nullopt : std::optional{found->second};
        };
        auto merged = current;
        for (const auto& name : names)
        {
            const auto before = get(base, name);
            const auto after = get(desired, name);
            if (before == after)
                continue;
            const auto latest = get(current, name);
            if (latest != before && latest != after)
                return MergeResult::Conflict;
            if (after)
                merged.insert_or_assign(name, *after);
            else
                merged.erase(name);
        }
        if (merged.size() > MAX_LAYOUTS)
            return MergeResult::Full;
        current.swap(merged);
        return MergeResult::Saved;
    }

    inline Collection Read(const nlohmann::json& layout)
    {
        Collection result;
        const auto saved = layout.find("saved");
        if (saved == layout.end() || !saved->is_object())
            return result;
        for (auto entry = saved->begin(); entry != saved->end(); ++entry)
        {
            if (result.size() == MAX_LAYOUTS)
                break;
            const auto& value = entry.value();
            if (NameError(entry.key()) || !value.is_object())
                continue;
            const auto number = [&](const char* key) {
                const auto it = value.find(key);
                return it != value.end() && it->is_number() ? it->get<float>() : 0.0f;
            };
            const LayoutMath::Sizes sizes{number("panel"), number("timeline"), number("timelineWithGraph")};
            if (ValidSizes(sizes))
                result.emplace(entry.key(), sizes);
        }
        return result;
    }

    inline nlohmann::json Write(const Collection& layouts)
    {
        auto out = nlohmann::json::object();
        for (const auto& [name, sizes] : layouts)
            out[name] = {{"panel", sizes.panel}, {"timeline", sizes.timeline}, {"timelineWithGraph", sizes.timelineWithGraph}};
        return out;
    }
}  // namespace IWXMVM::UI::SavedLayouts
