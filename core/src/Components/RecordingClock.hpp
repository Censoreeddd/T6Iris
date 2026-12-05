#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#else
// The portable fixture uses the system SHA implementation. Windows uses its existing CNG provider.
#include <openssl/evp.h>
#endif

namespace IWXMVM::Components::RecordingClock
{
    using Tick = std::uint32_t;
    struct Clock
    {
        int fps{};
        std::string sha256;
        std::vector<Tick> actor;
        std::optional<std::vector<Tick>> timeline;
    };

    namespace Detail
    {
        class Digest
        {
#ifdef _WIN32
            BCRYPT_ALG_HANDLE provider{};
            BCRYPT_HASH_HANDLE hash{};
#else
            EVP_MD_CTX* hash{};
#endif
        public:
            Digest(const Digest&) = delete;
            Digest& operator=(const Digest&) = delete;
            Digest()
            {
#ifdef _WIN32
                if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
                    throw std::runtime_error("Cannot start SHA-256 for this recording.");
                if (!BCRYPT_SUCCESS(BCryptCreateHash(provider, &hash, nullptr, 0, nullptr, 0, 0)))
                {
                    BCryptCloseAlgorithmProvider(provider, 0);
                    throw std::runtime_error("Cannot start a recording digest.");
                }
#else
                hash = EVP_MD_CTX_new();
                if (!hash || EVP_DigestInit_ex(hash, EVP_sha256(), nullptr) != 1)
                {
                    EVP_MD_CTX_free(hash);
                    throw std::runtime_error("Cannot start SHA-256.");
                }
#endif
            }
            ~Digest()
            {
#ifdef _WIN32
                BCryptDestroyHash(hash);
                BCryptCloseAlgorithmProvider(provider, 0);
#else
                EVP_MD_CTX_free(hash);
#endif
            }
            void Add(unsigned char* data, std::size_t size)
            {
#ifdef _WIN32
                const bool ok = BCRYPT_SUCCESS(BCryptHashData(hash, data, static_cast<ULONG>(size), 0));
#else
                const bool ok = EVP_DigestUpdate(hash, data, size) == 1;
#endif
                if (!ok) throw std::runtime_error("Cannot hash the selected recording.");
            }
            std::string Finish()
            {
                std::array<unsigned char, 32> bytes{};
#ifdef _WIN32
                const bool ok = BCRYPT_SUCCESS(BCryptFinishHash(hash, bytes.data(), static_cast<ULONG>(bytes.size()), 0));
#else
                unsigned len{};
                const bool ok = EVP_DigestFinal_ex(hash, bytes.data(), &len) == 1 && len == bytes.size();
#endif
                if (!ok) throw std::runtime_error("Cannot finish the recording digest.");
                constexpr char chars[] = "0123456789abcdef";
                std::string result;
                for (auto byte : bytes)
                {
                    result += chars[byte >> 4];
                    result += chars[byte & 15];
                }
                return result;
            }
        };

        class Input
        {
            std::ifstream file;
            std::array<unsigned char, 32768> data{};
            std::size_t cursor{}, available{};
            const std::function<void()>& checkCancel;
        public:
            Digest digest;
            std::uint64_t left{};
            Input(const std::filesystem::path& path, const std::function<void()>& check)
                : file(path, std::ios::binary | std::ios::ate), checkCancel(check)
            {
                const auto end = file.tellg();
                if (end < 0) throw std::runtime_error("Cannot open the selected T6GR recording.");
                left = static_cast<std::uint64_t>(end);
                file.seekg(0);
            }
            void Read(void* destination, std::size_t n)
            {
                if (n > left) throw std::runtime_error("Truncated T6GR recording.");
                auto* out = static_cast<unsigned char*>(destination);
                while (n)
                {
                    if (cursor == available)
                    {
                        checkCancel();
                        available = static_cast<std::size_t>((std::min<std::uint64_t>)(data.size(), left));
                        file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(available));
                        if (!file) throw std::runtime_error("Cannot finish reading the selected T6GR recording.");
                        digest.Add(data.data(), available);
                        cursor = 0;
                    }
                    const auto part = (std::min)(available - cursor, n);
                    if (out) { std::memcpy(out, data.data() + cursor, part); out += part; }
                    cursor += part;
                    left -= part;
                    n -= part;
                }
            }
            unsigned char Byte() { unsigned char value{}; Read(&value, 1); return value; }
            Tick Word()
            {
                unsigned char b[4]{};
                Read(b, 4);
                return Tick(b[0]) | (Tick(b[1]) << 8) | (Tick(b[2]) << 16) | (Tick(b[3]) << 24);
            }
            Tick Count(std::size_t minimumBytes)
            {
                const auto n = Word();
                if (n > 0x7fffffffU || n > left / minimumBytes)
                    throw std::runtime_error("Invalid record count in T6GR.");
                return n;
            }
            void Dictionary(std::size_t keyBytes)
            {
                const auto count = Count(keyBytes + 1);
                for (Tick i = 0; i < count; ++i)
                {
                    Read(nullptr, keyBytes);
                    std::size_t name = 0;
                    while (Byte() != 0 && ++name <= 4096) {}
                    if (!name || name > 4096) throw std::runtime_error("Invalid dictionary name in T6GR.");
                }
            }
        };
    }

    // Only the camera/entity record lengths and frame clock are needed. Bone data is streamed through
    // the digest in small blocks, so a large take never occupies the Win32 process's address space.
    inline Clock Read(const std::filesystem::path& path, const std::function<void()>& check = [] {})
    {
        Detail::Input in(path, check);
        if (in.Word() != 0x101)
            throw std::runtime_error("Choose an Iris 0x101 T6GR recording containing a frame clock.");
        in.Dictionary(4);
        in.Dictionary(2);
        Clock clock;
        const auto fps = in.Word();
        const auto frames = in.Count(32);
        if (fps == 0 || fps > 100000 || frames == 0 || frames > 1000000)
            throw std::runtime_error("Invalid or unsupported T6GR frame count or FPS (up to one million samples).");
        clock.fps = static_cast<int>(fps);
        for (Tick frame = 0; frame < frames; ++frame)
        {
            in.Read(nullptr, 28);
            for (auto entities = in.Count(9); entities; --entities)
            {
                in.Read(nullptr, 4);
                if (in.Byte() > 5) throw std::runtime_error("Unknown T6GR entity category.");
                for (auto models = in.Count(5); models; --models)
                {
                    in.Read(nullptr, 4);
                    const auto bones = in.Byte();
                    in.Read(nullptr, std::size_t(bones) * 50);
                }
            }
        }
        if (in.Word() != 0x53495249U) throw std::runtime_error("Missing IRIS clock block.");
        const auto len = in.Word();
        if (!len || len > 32 * 1024 * 1024 || len != in.left)
            throw std::runtime_error("Invalid IRIS clock length.");
        std::string text(len, '\0');
        in.Read(text.data(), len);
        const auto payload = nlohmann::json::parse(text);
        const auto& schema = payload.at("schema");
        if (!schema.is_number_unsigned() || schema != 1) throw std::runtime_error("Unsupported IRIS clock schema.");
        const auto ticks = [&](const char* field)
        {
            const auto& rows = payload.at(field);
            if (!rows.is_array() || rows.size() != frames) throw std::runtime_error("Incomplete frame clock in T6GR.");
            std::vector<Tick> out;
            out.reserve(frames);
            for (const auto& value : rows)
            {
                if (!value.is_number_unsigned() || value.get<std::uint64_t>() > UINT32_MAX)
                    throw std::runtime_error("Invalid frame clock in T6GR.");
                out.push_back(value.get<Tick>());
            }
            return out;
        };
        clock.actor = ticks("frame_ticks");
        if (payload.contains("timeline_ticks")) clock.timeline = ticks("timeline_ticks");
        clock.sha256 = in.digest.Finish();
        return clock;
    }
}
