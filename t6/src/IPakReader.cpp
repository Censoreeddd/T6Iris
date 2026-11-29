#include "StdInclude.hpp"
#include "IPakReader.hpp"

#include <algorithm>
#include <cstring>

namespace IWXMVM::T6::IPak
{
    bool LzoDecompress(const std::uint8_t* in, std::size_t inSize, std::uint8_t* out, std::size_t outCapacity,
                       std::size_t& outSize)
    {
        const std::uint8_t* ip = in;
        const std::uint8_t* const ipEnd = in + inSize;
        std::uint8_t* op = out;
        std::uint8_t* const opEnd = out + outCapacity;
        outSize = 0;

        const auto inLeft = [&] { return static_cast<std::size_t>(ipEnd - ip); };
        const auto outLeft = [&] { return static_cast<std::size_t>(opEnd - op); };
        const auto copyLiterals = [&](std::size_t count) {
            if (inLeft() < count || outLeft() < count)
                return false;
            std::memcpy(op, ip, count);
            op += count;
            ip += count;
            return true;
        };
        // (a length's extension: zero bytes add 255 each, then the byte that isn't adds its own value)
        const auto extend = [&](std::size_t base, std::size_t& length) {
            while (inLeft() > 0 && *ip == 0)
            {
                length += 255;
                ++ip;
            }
            if (inLeft() == 0)
                return false;
            length += base + *ip++;
            return true;
        };

        // 0: an instruction under 16 starts a run of literals; 1 to 3: that many literals follow the match before;
        // 4: a run of literals (4 or more) came before
        int state = 0;
        if (inSize >= 1 && *ip > 17)
        {
            const std::size_t count = *ip++ - 17u;
            if (!copyLiterals(count))
                return false;
            state = count < 4 ? static_cast<int>(count) : 4;
        }

        for (;;)
        {
            if (inLeft() < 1)
                return false;
            std::size_t t = *ip++;
            std::size_t length, distance, trailing;
            if (t < 16)
            {
                if (state == 0)
                {
                    if (t == 0 && !extend(15, t))
                        return false;
                    if (!copyLiterals(t + 3))
                        return false;
                    state = 4;
                    continue;
                }
                if (inLeft() < 1)
                    return false;
                const std::size_t next = *ip++;
                if (state == 4)
                {
                    distance = 0x801 + (t >> 2) + (next << 2);
                    length = 3;
                }
                else
                {
                    distance = 1 + (t >> 2) + (next << 2);
                    length = 2;
                }
                trailing = t & 3;
            }
            else if (t >= 64)
            {
                if (inLeft() < 1)
                    return false;
                distance = 1 + ((t >> 2) & 7) + (static_cast<std::size_t>(*ip++) << 3);
                length = (t >> 5) + 1;
                trailing = t & 3;
            }
            else if (t >= 32)
            {
                std::size_t count = t & 31;
                if (count == 0 && !extend(31, count))
                    return false;
                if (inLeft() < 2)
                    return false;
                const std::size_t v = ip[0] | (static_cast<std::size_t>(ip[1]) << 8);
                ip += 2;
                length = count + 2;
                distance = 1 + (v >> 2);
                trailing = v & 3;
            }
            else
            {
                std::size_t count = t & 7;
                if (count == 0 && !extend(7, count))
                    return false;
                if (inLeft() < 2)
                    return false;
                const std::size_t v = ip[0] | (static_cast<std::size_t>(ip[1]) << 8);
                ip += 2;
                length = count + 2;
                distance = ((t & 8) << 11) + (v >> 2);
                if (distance == 0)
                {
                    // (the end of the stream: 17, 0, 0)
                    outSize = static_cast<std::size_t>(op - out);
                    return true;
                }
                distance += 0x4000;
                trailing = v & 3;
            }
            if (distance > static_cast<std::size_t>(op - out) || outLeft() < length)
                return false;
            const std::uint8_t* from = op - distance;
            for (std::size_t i = 0; i < length; ++i)
                *op++ = *from++;
            if (trailing && !copyLiterals(trailing))
                return false;
            state = static_cast<int>(trailing);
        }
    }

    bool File::ReadAt(std::uint64_t offset, void* into, std::size_t size) const
    {
        stream.clear();
        stream.seekg(static_cast<std::streamoff>(offset));
        stream.read(static_cast<char*>(into), static_cast<std::streamsize>(size));
        return static_cast<std::size_t>(stream.gcount()) == size;
    }

    bool File::Open(const std::filesystem::path& path)
    {
        std::lock_guard lock(mutex);
        stream.open(path, std::ios::binary);
        if (!stream)
            return false;
        std::uint32_t header[4];
        if (!ReadAt(0, header, sizeof(header)))
            return false;
        // 'KAPI' as the bytes read, version 0x50000
        if (header[0] != 0x4950414Bu || header[1] != 0x50000u || header[3] > 16)
            return false;
        std::uint32_t indexOffset = 0, indexCount = 0;
        bool haveIndex = false, haveData = false;
        for (std::uint32_t s = 0; s < header[3]; ++s)
        {
            std::uint32_t section[4];
            if (!ReadAt(16u + 16u * s, section, sizeof(section)))
                return false;
            if (section[0] == 1)
            {
                indexOffset = section[1];
                indexCount = section[3];
                haveIndex = true;
            }
            else if (section[0] == 2)
            {
                dataOffset = section[1];
                haveData = true;
            }
        }
        if (!haveIndex || !haveData || indexCount > 4000000)
            return false;
        std::vector<std::uint32_t> raw(4u * static_cast<std::size_t>(indexCount));
        if (indexCount && !ReadAt(indexOffset, raw.data(), raw.size() * 4))
            return false;
        entries.clear();
        entries.reserve(indexCount);
        for (std::uint32_t i = 0; i < indexCount; ++i)
        {
            // (data hash first, then the name hash: the key reads as the name's in the high half)
            const std::uint64_t key = (static_cast<std::uint64_t>(raw[4 * i + 1]) << 32) | raw[4 * i];
            entries.push_back({key, raw[4 * i + 2], raw[4 * i + 3]});
        }
        std::ranges::sort(entries, {}, &Entry::key);
        return true;
    }

    const File::Entry* File::Find(std::uint32_t nameHash, std::uint32_t dataHash) const
    {
        const std::uint64_t key = (static_cast<std::uint64_t>(nameHash) << 32) | dataHash;
        const auto found = std::ranges::lower_bound(entries, key, {}, &Entry::key);
        return found != entries.end() && found->key == key ? &*found : nullptr;
    }

    bool File::Has(std::uint32_t nameHash, std::uint32_t dataHash) const
    {
        return Find(nameHash, dataHash) != nullptr;
    }

    bool File::Read(std::uint32_t nameHash, std::uint32_t dataHash, std::vector<std::uint8_t>& out) const
    {
        const auto* entry = Find(nameHash, dataHash);
        if (!entry)
            return false;
        std::lock_guard lock(mutex);
        out.clear();
        const std::uint64_t start = static_cast<std::uint64_t>(dataOffset) + entry->offset;
        const std::uint64_t end = start + entry->size;
        std::uint64_t at = start;
        std::vector<std::uint8_t> stored, unpacked(0x8000);
        while (true)
        {
            at = (at + 127) / 128 * 128;
            if (at >= end)
                break;
            std::uint32_t block[32];
            if (!ReadAt(at, block, sizeof(block)))
                return false;
            const auto count = block[0] >> 24;
            if (count > 31)
                return false;
            at += 128;
            for (std::uint32_t c = 0; c < count; ++c)
            {
                const std::uint32_t size = block[1 + c] & 0xFFFFFFu;
                const std::uint32_t how = block[1 + c] >> 24;
                if (how == 0 || how == 1)
                {
                    stored.resize(size);
                    if (!ReadAt(at, stored.data(), size))
                        return false;
                    if (how == 0)
                        out.insert(out.end(), stored.begin(), stored.end());
                    else
                    {
                        std::size_t written = 0;
                        if (!LzoDecompress(stored.data(), stored.size(), unpacked.data(), unpacked.size(), written))
                            return false;
                        out.insert(out.end(), unpacked.begin(), unpacked.begin() + static_cast<std::ptrdiff_t>(written));
                    }
                }
                at += size;
            }
        }
        return !out.empty();
    }
}  // namespace IWXMVM::T6::IPak
