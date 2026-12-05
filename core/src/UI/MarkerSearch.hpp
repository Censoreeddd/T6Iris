#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "Components/Markers.hpp"

namespace IWXMVM::UI::MarkerSearch
{
    using Components::Markers::Marker;

    struct Results
    {
        std::vector<const Marker*> rows;
        const Marker* previous = nullptr;
        const Marker* next = nullptr;
    };

    // Existing markers are in timeline order and can share a tick after importing keys.
    // Borrow them for one UI frame, so a rename, undo or film change is reflected on the next.
    inline Results Find(std::span<const Marker> markers, std::string_view query, std::uint32_t playhead,
                        std::uint32_t timelineEnd)
    {
        const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
        Results results;
        for (const auto& marker : markers)
        {
            if (!query.empty() && std::ranges::search(marker.name, query, {}, fold, fold).empty())
                continue;
            results.rows.push_back(&marker);
            if (marker.tick > timelineEnd)
                continue;
            if (marker.tick < playhead)
                results.previous = &marker;
            else if (marker.tick > playhead && !results.next)
                results.next = &marker;
        }
        return results;
    }

    inline std::string ToCsv(const Results& results)
    {
        std::string text = "timeline_ms,name\r\n";
        for (const auto* marker : results.rows)
        {
            text += std::to_string(marker->tick);
            text += ",\"";
            for (const char byte : marker->name)
            {
                if (byte == '"')
                    text += '"';
                text += byte;
            }
            text += "\"\r\n";
        }
        return text;
    }
}
