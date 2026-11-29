#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>

// A reader of the game's image archives (.ipak, version 0x50000: OpenAssetTools' IPak.cpp and IPakEntryReadStream.cpp
// are what this follows), to take an image's file (an .iwi) from "sp.ipak" without loading the archive as the game
// does. An archive is a header, sections (an index of 16 bytes an entry: data hash, name hash, offset, size; the data
// section) and each entry's data in blocks of 128 bytes' header (up to 31 commands: a size and whether it's stored,
// compressed with LZO1X, or to skip) followed by what they say.
namespace IWXMVM::T6::IPak
{
    // LZO1X's decompression (the safe kind: the input and output are checked). True when the stream ended as it
    // should; outSize is what was written.
    bool LzoDecompress(const std::uint8_t* in, std::size_t inSize, std::uint8_t* out, std::size_t outCapacity,
                       std::size_t& outSize);

    class File
    {
      public:
        bool Open(const std::filesystem::path& path);
        std::size_t Count() const { return entries.size(); }
        bool Has(std::uint32_t nameHash, std::uint32_t dataHash) const;
        // an entry's whole data (its last block may have padding past the file's end); false for none or a bad one
        bool Read(std::uint32_t nameHash, std::uint32_t dataHash, std::vector<std::uint8_t>& out) const;

      private:
        struct Entry
        {
            std::uint64_t key;
            std::uint32_t offset, size;
        };
        const Entry* Find(std::uint32_t nameHash, std::uint32_t dataHash) const;
        bool ReadAt(std::uint64_t offset, void* into, std::size_t size) const;

        mutable std::ifstream stream;
        mutable std::mutex mutex;
        std::uint32_t dataOffset = 0;
        std::vector<Entry> entries;  // by key
    };
}  // namespace IWXMVM::T6::IPak
