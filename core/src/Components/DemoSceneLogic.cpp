#include "StdInclude.hpp"
#include "DemoSceneLogic.hpp"

#include "nlohmann/json.hpp"

#include "Utilities/Deflate.hpp"
#include "Utilities/Inflate.hpp"

namespace IWXMVM::DemoSceneLogic
{
    namespace
    {
        constexpr std::array<std::uint8_t, 8> MAGIC{'T', '6', 'I', 'R', 'I', 'S', 'S', 'C'};
        constexpr std::uint32_t FORMAT_VERSION = 2;
        constexpr std::uint32_t SCENE_ONLY_VERSION = 1;  // the scene's JSON alone
        constexpr std::size_t BLOCK_HEADER = MAGIC.size() + 12;
        constexpr std::size_t TRAILER = 8;
        constexpr std::size_t CHUNK_HEADER = 8;
        constexpr std::size_t MAX_PARTS = 64u << 20;  // the parts' JSON at most

        std::uint32_t U32(std::span<const std::uint8_t> data, std::size_t at)
        {
            std::uint32_t value = 0;
            std::memcpy(&value, data.data() + at, sizeof(value));
            return value;
        }

        void Put(std::vector<std::uint8_t>& out, std::uint32_t value)
        {
            const auto bytes = reinterpret_cast<const std::uint8_t*>(&value);
            out.insert(out.end(), bytes, bytes + sizeof(value));
        }

        // the parts between the summary and the trailer: their format's version, the size of their JSON, and that as
        // zlib
        struct Block
        {
            std::uint32_t version = 0;
            std::uint32_t size = 0;
            std::span<const std::uint8_t> zlib;
        };

        std::optional<Block> ReadBlock(std::span<const std::uint8_t> extra)
        {
            if (extra.size() < BLOCK_HEADER || !std::equal(MAGIC.begin(), MAGIC.end(), extra.begin()))
                return std::nullopt;
            const auto version = U32(extra, MAGIC.size());
            const auto size = U32(extra, MAGIC.size() + 4);
            const auto compressed = U32(extra, MAGIC.size() + 8);
            if ((version != FORMAT_VERSION && version != SCENE_ONLY_VERSION) ||
                compressed != extra.size() - BLOCK_HEADER || size > MAX_PARTS)
                return std::nullopt;
            return Block{version, size, extra.subspan(BLOCK_HEADER)};
        }
    }  // namespace

    std::optional<Layout> ReadLayout(std::span<const std::uint8_t> film)
    {
        const auto size = film.size();
        if (size < TRAILER + CHUNK_HEADER)
            return std::nullopt;
        const auto summarySize = U32(film, size - TRAILER);  // with its header, and the parts'
        Layout layout{.version = U32(film, size - 4)};
        if (summarySize < CHUNK_HEADER || summarySize > size - TRAILER)
            return std::nullopt;
        layout.summaryStart = size - TRAILER - summarySize;
        const auto compressed = U32(film, layout.summaryStart);
        if (compressed == 0 || compressed > summarySize - CHUNK_HEADER)
            return std::nullopt;
        layout.summaryEnd = layout.summaryStart + CHUNK_HEADER + compressed;

        // (its chunks from the start end where the summary starts, as the game plays them: words of 0 between them
        // passed over)
        std::size_t offset = 0;
        while (offset + CHUNK_HEADER <= layout.summaryStart)
        {
            const auto chunk = U32(film, offset);
            if (chunk == 0)
            {
                offset += 4;
                continue;
            }
            if (chunk > layout.summaryStart - offset - CHUNK_HEADER)
                return std::nullopt;
            offset += CHUNK_HEADER + chunk;
        }
        if (offset != layout.summaryStart)
            return std::nullopt;

        if (layout.summaryEnd < size - TRAILER)
        {
            layout.carries =
                ReadBlock(film.subspan(layout.summaryEnd, size - TRAILER - layout.summaryEnd)).has_value();
            layout.foreign = !layout.carries;
        }
        return layout;
    }

    Parts ReadParts(std::span<const std::uint8_t> film)
    {
        const auto layout = ReadLayout(film);
        if (!layout || !layout->carries)
            return {};
        const auto block = ReadBlock(film.subspan(layout->summaryEnd, film.size() - TRAILER - layout->summaryEnd));
        if (!block)
            return {};
        const auto inflated = Inflate::Zlib(block->zlib, block->size);
        if (!inflated)
            return {};
        std::string json(inflated->begin(), inflated->end());
        if (block->version == SCENE_ONLY_VERSION)
            return json.empty() ? Parts{} : Parts{{std::string(SCENE), std::move(json)}};

        Parts parts;
        try
        {
            const auto root = nlohmann::json::parse(json);
            if (!root.is_object())
                return {};
            for (const auto& [name, part] : root.items())
                if (part.is_string() && !part.get_ref<const std::string&>().empty())
                    parts.emplace(name, part.get<std::string>());
        }
        catch (const std::exception&)
        {
            return {};
        }
        return parts;
    }

    std::optional<std::string> ReadPart(std::span<const std::uint8_t> film, std::string_view name)
    {
        const auto parts = ReadParts(film);
        if (const auto found = parts.find(name); found != parts.end())
            return found->second;
        return std::nullopt;
    }

    std::optional<std::vector<std::uint8_t>> WithParts(std::span<const std::uint8_t> film, const Parts& parts)
    {
        const auto layout = ReadLayout(film);
        if (!layout || layout->foreign)
            return std::nullopt;
        std::vector<std::uint8_t> out(film.begin(), film.begin() + static_cast<std::ptrdiff_t>(layout->summaryEnd));

        auto root = nlohmann::json::object();
        for (const auto& [name, json] : parts)
            if (!json.empty())
                root[name] = json;
        if (!root.empty())
        {
            const auto json = root.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
            if (json.size() > MAX_PARTS)
                return std::nullopt;
            const auto zlib =
                Deflate::Zlib(std::span(reinterpret_cast<const std::uint8_t*>(json.data()), json.size()));
            out.insert(out.end(), MAGIC.begin(), MAGIC.end());
            Put(out, FORMAT_VERSION);
            Put(out, static_cast<std::uint32_t>(json.size()));
            Put(out, static_cast<std::uint32_t>(zlib.size()));
            out.insert(out.end(), zlib.begin(), zlib.end());
        }
        Put(out, static_cast<std::uint32_t>(out.size() - layout->summaryStart));
        Put(out, layout->version);
        return out;
    }

    std::optional<std::vector<std::uint8_t>> WithPart(std::span<const std::uint8_t> film, std::string_view name,
                                                      std::string_view json)
    {
        auto parts = ReadParts(film);
        if (json.empty())
        {
            if (const auto found = parts.find(name); found != parts.end())
                parts.erase(found);
        }
        else
            parts.insert_or_assign(std::string(name), std::string(json));
        return WithParts(film, parts);
    }

    std::string Hash(std::string_view part)
    {
        std::uint64_t hash = 0xcbf29ce484222325ull;
        for (const auto c : part)
        {
            hash ^= static_cast<std::uint8_t>(c);
            hash *= 0x100000001b3ull;
        }
        return std::format("{:016x}", hash);
    }

    bool ReadsCarried(const Own& own, const Carried& carried, std::string_view self)
    {
        if (!carried.content)
            return false;
        if (!own.exists)
            return true;
        // (this PC's own is as new as what it put there)
        if (!carried.by.empty() && carried.by == self)
            return false;
        if (!own.content)
            return true;
        // (put there before parts were marked: as a build of then, this PC's)
        if (carried.by.empty())
            return false;
        return carried.hash != own.carriedRead;
    }
}  // namespace IWXMVM::DemoSceneLogic
