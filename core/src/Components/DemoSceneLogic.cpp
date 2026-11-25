#include "StdInclude.hpp"
#include "DemoSceneLogic.hpp"

#include "Utilities/Deflate.hpp"
#include "Utilities/Inflate.hpp"

namespace IWXMVM::DemoSceneLogic
{
    namespace
    {
        constexpr std::array<std::uint8_t, 8> MAGIC{'T', '6', 'I', 'R', 'I', 'S', 'S', 'C'};
        constexpr std::uint32_t FORMAT_VERSION = 1;
        constexpr std::size_t BLOCK_HEADER = MAGIC.size() + 12;
        constexpr std::size_t TRAILER = 8;
        constexpr std::size_t CHUNK_HEADER = 8;
        constexpr std::size_t MAX_SCENE = 64u << 20;  // a scene's JSON at most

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

        // the scene between the summary and the trailer: the size of its JSON, and that as zlib
        struct Block
        {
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
            if (version != FORMAT_VERSION || compressed != extra.size() - BLOCK_HEADER || size > MAX_SCENE)
                return std::nullopt;
            return Block{size, extra.subspan(BLOCK_HEADER)};
        }
    }  // namespace

    std::optional<Layout> ReadLayout(std::span<const std::uint8_t> film)
    {
        const auto size = film.size();
        if (size < TRAILER + CHUNK_HEADER)
            return std::nullopt;
        const auto summarySize = U32(film, size - TRAILER);  // with its header, and a scene's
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
            layout.scene = ReadBlock(film.subspan(layout.summaryEnd, size - TRAILER - layout.summaryEnd)).has_value();
            layout.foreign = !layout.scene;
        }
        return layout;
    }

    std::optional<std::string> ReadScene(std::span<const std::uint8_t> film)
    {
        const auto layout = ReadLayout(film);
        if (!layout || !layout->scene)
            return std::nullopt;
        const auto block = ReadBlock(film.subspan(layout->summaryEnd, film.size() - TRAILER - layout->summaryEnd));
        if (!block)
            return std::nullopt;
        const auto json = Inflate::Zlib(block->zlib, block->size);
        if (!json)
            return std::nullopt;
        return std::string(json->begin(), json->end());
    }

    std::optional<std::vector<std::uint8_t>> WithScene(std::span<const std::uint8_t> film, std::string_view json)
    {
        const auto layout = ReadLayout(film);
        if (!layout || layout->foreign || json.size() > MAX_SCENE)
            return std::nullopt;
        std::vector<std::uint8_t> out(film.begin(), film.begin() + static_cast<std::ptrdiff_t>(layout->summaryEnd));
        if (!json.empty())
        {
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
}  // namespace IWXMVM::DemoSceneLogic
