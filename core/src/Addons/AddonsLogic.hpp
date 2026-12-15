#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "Components/UpdateCheckLogic.hpp"

// The Addons tab apart from the network, the files and the interface, so it can be tested: what a package of an addon
// (a zip) holds and says, what the list of addons (addons.json, a release asset of the mod's repository) says, whether
// either fits this plugin, where a download may come from, and the SHA-256 that every file is checked against.
//
// An addon is a feature too big or too particular to ship in the plugin's own download: its code that runs inside the
// game is part of the plugin (it does nothing until the addon is switched on), and what the person downloads is the rest
// (a helper program and its shaders). The package is a zip with, at its top, `addon.json` and the files it lists:
//
//   { "schema": 1, "id": "rt", "name": "Ray Tracing", "version": "1.0.0", "protocol": 2, "minPlugin": "1.4.3",
//     "files": [ { "name": "rthelper.exe", "size": 377856, "sha256": "<64 hex digits>" }, ... ] }
//
// and the list of addons is
//
//   { "schema": 1, "addons": [ { "id": "rt", "name": "Ray Tracing", "version": "1.0.0", "protocol": 2,
//     "minPlugin": "1.4.3", "summary": "...", "url": "T6iris-addon-rt-1.0.0.zip", "size": 3123456,
//     "sha256": "<64 hex digits>" } ] }
//
// ("protocol" is the number of the way the plugin and the addon's program talk: a package of another one isn't used.)
namespace IWXMVM::Addons::Logic
{
    // The most a package holds, so a damaged or hostile one can't ask for the game's address space (it is a 32-bit
    // program): what its files add up to, when unpacked, and so the most a download is.
    inline constexpr std::size_t MAX_PACKAGE_FILES = 64;
    inline constexpr std::uint64_t MAX_FILE_BYTES = 32ull << 20;
    inline constexpr std::uint64_t MAX_PACKAGE_BYTES = 48ull << 20;
    inline constexpr std::uint64_t MAX_MANIFEST_BYTES = 64 * 1024;
    // the most of a list of addons that is read (it is a few hundred bytes for each addon)
    inline constexpr std::size_t MAX_CATALOG_BYTES = 256 * 1024;
    // (GitHub's own address for a release's file, the one it sends a download on to, is a signed one, over a thousand characters)
    inline constexpr std::size_t MAX_URL_CHARS = 4096;
    inline constexpr const char* MANIFEST_NAME = "addon.json";

    // ---- SHA-256 (FIPS 180-4) ----

    class Sha256
    {
       public:
        void Update(std::span<const std::uint8_t> data)
        {
            total += data.size();
            for (const auto byte : data)
            {
                block[used++] = byte;
                if (used == block.size())
                {
                    Compress(block.data());
                    used = 0;
                }
            }
        }

        std::array<std::uint8_t, 32> Finish()
        {
            const std::uint64_t bits = total * 8;
            block[used++] = 0x80;
            if (used > 56)
            {
                std::fill(block.begin() + static_cast<std::ptrdiff_t>(used), block.end(), std::uint8_t{0});
                Compress(block.data());
                used = 0;
            }
            std::fill(block.begin() + static_cast<std::ptrdiff_t>(used), block.begin() + 56, std::uint8_t{0});
            for (int i = 0; i < 8; ++i)
                block[56 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(bits >> (56 - 8 * i));
            Compress(block.data());
            std::array<std::uint8_t, 32> out{};
            for (std::size_t i = 0; i < 8; ++i)
                for (std::size_t k = 0; k < 4; ++k)
                    out[i * 4 + k] = static_cast<std::uint8_t>(state[i] >> (24 - 8 * k));
            return out;
        }

       private:
        static constexpr std::uint32_t Rotate(std::uint32_t value, int by)
        {
            return (value >> by) | (value << (32 - by));
        }

        void Compress(const std::uint8_t* chunk)
        {
            static constexpr std::array<std::uint32_t, 64> K = {
                0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
                0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
                0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
                0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
                0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
                0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
                0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
                0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
            std::array<std::uint32_t, 64> w{};
            for (std::size_t i = 0; i < 16; ++i)
                w[i] = (std::uint32_t{chunk[i * 4]} << 24) | (std::uint32_t{chunk[i * 4 + 1]} << 16) |
                       (std::uint32_t{chunk[i * 4 + 2]} << 8) | std::uint32_t{chunk[i * 4 + 3]};
            for (std::size_t i = 16; i < 64; ++i)
            {
                const auto s0 = Rotate(w[i - 15], 7) ^ Rotate(w[i - 15], 18) ^ (w[i - 15] >> 3);
                const auto s1 = Rotate(w[i - 2], 17) ^ Rotate(w[i - 2], 19) ^ (w[i - 2] >> 10);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
            auto [a, b, c, d, e, f, g, h] = state;
            for (std::size_t i = 0; i < 64; ++i)
            {
                const auto s1 = Rotate(e, 6) ^ Rotate(e, 11) ^ Rotate(e, 25);
                const auto choose = (e & f) ^ (~e & g);
                const auto t1 = h + s1 + choose + K[i] + w[i];
                const auto s0 = Rotate(a, 2) ^ Rotate(a, 13) ^ Rotate(a, 22);
                const auto majority = (a & b) ^ (a & c) ^ (b & c);
                const auto t2 = s0 + majority;
                h = g;
                g = f;
                f = e;
                e = d + t1;
                d = c;
                c = b;
                b = a;
                a = t1 + t2;
            }
            state[0] += a;
            state[1] += b;
            state[2] += c;
            state[3] += d;
            state[4] += e;
            state[5] += f;
            state[6] += g;
            state[7] += h;
        }

        std::array<std::uint32_t, 8> state = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                              0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        std::array<std::uint8_t, 64> block{};
        std::size_t used = 0;
        std::uint64_t total = 0;
    };

    inline std::string ToHex(std::span<const std::uint8_t> bytes)
    {
        constexpr char DIGITS[] = "0123456789abcdef";
        std::string text;
        text.reserve(bytes.size() * 2);
        for (const auto byte : bytes)
        {
            text += DIGITS[byte >> 4];
            text += DIGITS[byte & 15];
        }
        return text;
    }

    inline std::string Sha256Hex(std::span<const std::uint8_t> data)
    {
        Sha256 hash;
        hash.Update(data);
        const auto sum = hash.Finish();
        return ToHex(sum);
    }

    // 64 lower-case hex digits, as a sum is written in a package and a list
    inline bool IsSha256Hex(std::string_view text)
    {
        return text.size() == 64 && std::ranges::all_of(text, [](char c) {
                   return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
               });
    }

    // ---- names ----

    // an addon's id: lower-case letters, digits and '-', up to 24
    inline bool IsValidId(std::string_view id)
    {
        return !id.empty() && id.size() <= 24 && id.front() != '-' &&
               std::ranges::all_of(id, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
    }

    inline std::string Lower(std::string_view text)
    {
        std::string out(text);
        for (auto& c : out)
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        return out;
    }

    // A name at the top of a package or a folder: letters, digits, '.', '_' and '-', not starting with a dot or ending
    // with one, no two dots in a row, up to 64 characters, and not a name Windows keeps for a device (CON, NUL, COM1...).
    inline bool IsFlatName(std::string_view name)
    {
        if (name.empty() || name.size() > 64 || name.front() == '.' || name.back() == '.' ||
            name.find("..") != std::string_view::npos)
            return false;
        const bool characters = std::ranges::all_of(name, [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                   c == '-';
        });
        if (!characters)
            return false;
        const auto stem = Lower(name.substr(0, name.find('.')));
        static constexpr std::array<std::string_view, 8> RESERVED = {"con", "prn", "aux", "nul", "conin$", "conout$", "clock$", "$mft"};
        if (std::ranges::find(RESERVED, stem) != RESERVED.end())
            return false;
        if ((stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '0' && stem[3] <= '9'))
            return false;
        return true;
    }

    inline bool EndsWith(std::string_view text, std::string_view ending)
    {
        return text.size() >= ending.size() && Lower(text.substr(text.size() - ending.size())) == ending;
    }

    // a file a package may carry: a flat name, and of the kinds an addon is made of (its program, its compiled shaders, its
    // manifest, its text and licenses)
    inline bool IsPackageFileName(std::string_view name)
    {
        if (!IsFlatName(name))
            return false;
        static constexpr std::array<std::string_view, 5> KINDS = {".exe", ".dxil", ".json", ".txt", ".md"};
        return std::ranges::any_of(KINDS, [&](std::string_view kind) { return EndsWith(name, kind); });
    }

    // the zip an addon's list points at, when the address is only its name
    inline bool IsPackageZipName(std::string_view name)
    {
        return IsFlatName(name) && EndsWith(name, ".zip");
    }

    // a zip's entry name as written here: Windows PowerShell's Compress-Archive writes backslashes, and some tools "./"
    inline std::string NormalizeEntryName(std::string_view name)
    {
        std::string out(name);
        std::ranges::replace(out, '\\', '/');
        while (out.starts_with("./"))
            out.erase(0, 2);
        return out;
    }

    // ---- versions and what fits ----

    using Version = Components::UpdateCheckLogic::Version;

    inline std::optional<Version> ParseVersion(std::string_view text)
    {
        // (the whole text is the version: "1.0.0", not "ray 1.0.0 beta")
        const auto version = Components::UpdateCheckLogic::ParseVersion(text);
        if (!version || text.size() > 24 || text.front() == '.' || text.back() == '.' || std::ranges::count(text, '.') > 3 ||
            !std::ranges::all_of(text, [](char c) { return (c >= '0' && c <= '9') || c == '.'; }))
            return std::nullopt;
        return version;
    }

    // why a package or an entry of the list can't be used by this plugin, or none: it is of another way of talking to the
    // addon's program (protocol), or wants a newer plugin
    inline std::optional<std::string> CheckFits(int protocolWanted, int protocol, std::string_view minPlugin,
                                                std::string_view plugin)
    {
        if (protocol != protocolWanted)
            return std::format("it is for another version of the addon's program (its protocol {}, this plugin's {}): "
                               "{}",
                               protocol, protocolWanted,
                               protocol > protocolWanted ? "update T6iris" : "get a newer package");
        if (!minPlugin.empty())
        {
            const auto needed = ParseVersion(minPlugin);
            const auto running = ParseVersion(plugin);
            if (!needed)
                return std::string("its minimum plugin version can't be read");
            if (running && *needed > *running)
                return std::format("it needs T6iris {} or newer (this is {})",
                                   Components::UpdateCheckLogic::FormatVersion(*needed), plugin);
        }
        return std::nullopt;
    }

    // ---- the manifest inside a package ----

    struct PackageFile
    {
        std::string name;
        std::uint64_t size = 0;
        std::string sha256;
    };

    struct Manifest
    {
        std::string id;
        std::string name;
        std::string version;
        int protocol = 0;
        std::string minPlugin;
        std::vector<PackageFile> files;
    };

    template <class T>
    struct Result
    {
        std::optional<T> value;
        std::string error;  // when there is no value
        explicit operator bool() const
        {
            return value.has_value();
        }
    };

    namespace Detail
    {
        inline std::string Text(const nlohmann::json& object, const char* key)
        {
            const auto it = object.find(key);
            return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
        }

        inline std::optional<std::uint64_t> Whole(const nlohmann::json& object, const char* key)
        {
            const auto it = object.find(key);
            if (it == object.end() || !it->is_number_unsigned())
                return std::nullopt;
            return it->get<std::uint64_t>();
        }

        // a name for people to read: printable, one line, not too long
        inline bool IsDisplayText(std::string_view text, std::size_t most)
        {
            return !text.empty() && text.size() <= most &&
                   std::ranges::none_of(text, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; });
        }

        inline std::string StripBom(std::string_view text)
        {
            if (text.starts_with("\xEF\xBB\xBF"))
                text.remove_prefix(3);
            return std::string(text);
        }
    }  // namespace Detail

    inline Result<Manifest> ParseManifest(std::string_view text)
    {
        using Detail::Text, Detail::Whole;
        const auto fail = [](std::string why) { return Result<Manifest>{std::nullopt, "addon.json: " + std::move(why)}; };
        const auto json = nlohmann::json::parse(Detail::StripBom(text), nullptr, false);
        if (!json.is_object())
            return fail("it isn't JSON");
        if (Whole(json, "schema") != 1u)
            return fail("it is of a kind this plugin doesn't read (schema)");
        Manifest manifest;
        manifest.id = Text(json, "id");
        manifest.name = Text(json, "name");
        manifest.version = Text(json, "version");
        manifest.minPlugin = Text(json, "minPlugin");
        if (!IsValidId(manifest.id))
            return fail("its id isn't one");
        if (!Detail::IsDisplayText(manifest.name, 60))
            return fail("it has no name");
        if (!ParseVersion(manifest.version))
            return fail("its version can't be read");
        if (!manifest.minPlugin.empty() && !ParseVersion(manifest.minPlugin))
            return fail("its minimum plugin version can't be read");
        const auto protocol = Whole(json, "protocol");
        if (!protocol || *protocol < 1 || *protocol > 1000)
            return fail("it has no protocol number");
        manifest.protocol = static_cast<int>(*protocol);
        const auto files = json.find("files");
        if (files == json.end() || !files->is_array() || files->empty() || files->size() > MAX_PACKAGE_FILES)
            return fail("its list of files is missing or too long");
        std::uint64_t total = 0;
        for (const auto& entry : *files)
        {
            if (!entry.is_object())
                return fail("a file in its list isn't an object");
            PackageFile file;
            file.name = Text(entry, "name");
            file.sha256 = Text(entry, "sha256");
            const auto size = Whole(entry, "size");
            if (!IsPackageFileName(file.name) || Lower(file.name) == MANIFEST_NAME)
                return fail(std::format("\"{}\" isn't a file name a package may have", file.name.substr(0, 40)));
            if (!size || *size > MAX_FILE_BYTES)
                return fail(std::format("{} has no size, or too big a one", file.name));
            if (!IsSha256Hex(file.sha256))
                return fail(std::format("{} has no SHA-256", file.name));
            file.size = *size;
            total += file.size;
            for (const auto& other : manifest.files)
                if (Lower(other.name) == Lower(file.name))
                    return fail(std::format("{} is listed twice", file.name));
            manifest.files.push_back(std::move(file));
        }
        if (total > MAX_PACKAGE_BYTES)
            return fail("its files add up to too much");
        return Result<Manifest>{std::move(manifest), {}};
    }

    // ---- a package's files against its manifest ----

    // what the zip holds of a file, before it is unpacked
    struct Entry
    {
        std::string name;  // as NormalizeEntryName gives it
        std::uint64_t size = 0;
    };

    // What is wrong with the entries a package holds (the manifest's own among them), or none: every one is a file a
    // package may have, listed once in the manifest and of the size it gives, each the manifest lists is there, once,
    // and the manifest is there, once.
    inline std::optional<std::string> CheckEntries(const Manifest& manifest, std::span<const Entry> entries)
    {
        const auto count = [&](std::string_view name) {
            return std::ranges::count_if(entries, [&](const Entry& entry) { return Lower(entry.name) == Lower(name); });
        };
        if (count(MANIFEST_NAME) != 1)
            return std::format("it has no {}, or has it twice", MANIFEST_NAME);
        for (const auto& entry : entries)
        {
            if (Lower(entry.name) == MANIFEST_NAME)
                continue;
            if (!IsPackageFileName(entry.name))
                return std::format("\"{}\" isn't a file a package may have (its files go at its top level, with plain "
                                   "names)",
                                   entry.name.substr(0, 40));
            if (count(entry.name) > 1)
                return std::format("{} is in the package twice", entry.name);
            const auto listed = std::ranges::find_if(manifest.files, [&](const PackageFile& file) {
                return Lower(file.name) == Lower(entry.name);
            });
            if (listed == manifest.files.end())
                return std::format("{} is in the package but not in its list of files", entry.name);
            if (listed->size != entry.size)
                return std::format("{} is {} bytes, not the {} its list gives", entry.name, entry.size, listed->size);
        }
        for (const auto& wanted : manifest.files)
            if (count(wanted.name) != 1)
                return std::format("{} is listed but missing from the package", wanted.name);
        return std::nullopt;
    }

    // whether what was unpacked is the file the manifest describes
    inline std::optional<std::string> CheckContent(const PackageFile& wanted, std::span<const std::uint8_t> data)
    {
        if (data.size() != wanted.size)
            return std::format("{} is {} bytes, not the {} its list gives", wanted.name, data.size(), wanted.size);
        if (Sha256Hex(data) != wanted.sha256)
            return std::format("{} isn't the file its list describes (its SHA-256 differs)", wanted.name);
        return std::nullopt;
    }

    // ---- the list of addons (addons.json) ----

    struct CatalogEntry
    {
        std::string id;
        std::string name;
        std::string version;
        std::string summary;
        std::string url;  // as written: a zip's name beside the list, or an address
        std::uint64_t size = 0;
        std::string sha256;
        int protocol = 0;
        std::string minPlugin;
    };

    // The entries of a list that can be used (an entry that doesn't read is left out, as one from a newer plugin may be).
    // An error when it isn't a list at all.
    inline Result<std::vector<CatalogEntry>> ParseCatalog(std::string_view text)
    {
        using Detail::Text, Detail::Whole;
        const auto json = nlohmann::json::parse(Detail::StripBom(text), nullptr, false);
        if (!json.is_object() || Whole(json, "schema") != 1u)
            return {std::nullopt, "the list of addons isn't one this plugin reads"};
        const auto addons = json.find("addons");
        if (addons == json.end() || !addons->is_array())
            return {std::nullopt, "the list of addons has no addons"};
        std::vector<CatalogEntry> entries;
        for (const auto& item : *addons)
        {
            if (!item.is_object())
                continue;
            CatalogEntry entry;
            entry.id = Text(item, "id");
            entry.name = Text(item, "name");
            entry.version = Text(item, "version");
            entry.summary = Text(item, "summary");
            entry.url = Text(item, "url");
            entry.sha256 = Text(item, "sha256");
            entry.minPlugin = Text(item, "minPlugin");
            const auto size = Whole(item, "size");
            const auto protocol = Whole(item, "protocol");
            if (!IsValidId(entry.id) || !Detail::IsDisplayText(entry.name, 60) || !ParseVersion(entry.version) ||
                !size || *size == 0 || *size > MAX_PACKAGE_BYTES || !IsSha256Hex(entry.sha256) || !protocol ||
                *protocol < 1 || *protocol > 1000 || entry.url.empty() || entry.url.size() > 300 ||
                (!entry.minPlugin.empty() && !ParseVersion(entry.minPlugin)))
                continue;
            if (!entry.summary.empty() && !Detail::IsDisplayText(entry.summary, 400))
                entry.summary.clear();
            entry.size = *size;
            entry.protocol = static_cast<int>(*protocol);
            entries.push_back(std::move(entry));
        }
        return {std::move(entries), {}};
    }

    // ---- where a download may come from ----

    // "owner/name" of the repository that holds the list: the release called "addons"
    inline std::string CatalogUrl(std::string_view repository)
    {
        return std::format("https://github.com/{}/releases/download/addons/addons.json", repository);
    }

    struct Url
    {
        std::string host;
        std::string path;  // from the slash, with the query
    };

    // https://host/path: no user name, no port but 443, a host of letters, digits, dots and hyphens, a path without spaces
    // or control characters
    inline std::optional<Url> ParseHttpsUrl(std::string_view url)
    {
        if (!url.starts_with("https://") || url.size() > MAX_URL_CHARS)
            return std::nullopt;
        url.remove_prefix(8);
        const auto slash = url.find('/');
        if (slash == std::string_view::npos || slash == 0)
            return std::nullopt;
        auto host = url.substr(0, slash);
        if (host.ends_with(":443"))
            host.remove_suffix(4);
        if (host.empty() || host.front() == '.' || host.back() == '.' || host.find("..") != std::string_view::npos ||
            !std::ranges::all_of(host, [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-';
            }))
            return std::nullopt;
        const auto path = url.substr(slash);
        if (!std::ranges::all_of(path, [](char c) { return c > 0x20 && c < 0x7f && c != '\\' && c != '#'; }))
            return std::nullopt;
        return Url{Lower(host), std::string(path)};
    }

    // The hosts a download may come from: GitHub, and where it keeps a release's files.
    inline bool IsAllowedHost(std::string_view host)
    {
        const auto lower = Lower(host);
        return lower == "github.com" || (lower.size() > 22 && lower.ends_with(".githubusercontent.com"));
    }

    // the address of a package, from the list's own address and what the list says: its name (beside the list), or an
    // address of its own (https, an allowed host); nothing else (no http, no path of another folder)
    inline std::optional<std::string> ResolvePackageUrl(std::string_view catalogUrl, std::string_view given)
    {
        const auto base = ParseHttpsUrl(catalogUrl);
        if (!base || !IsAllowedHost(base->host))
            return std::nullopt;
        std::string resolved;
        if (given.find(':') == std::string_view::npos && given.find('/') == std::string_view::npos)
        {
            if (!IsPackageZipName(given))
                return std::nullopt;
            const auto cut = catalogUrl.rfind('/');
            resolved = std::string(catalogUrl.substr(0, cut + 1)) + std::string(given);
        }
        else
            resolved = std::string(given);
        const auto parsed = ParseHttpsUrl(resolved);
        if (!parsed || !IsAllowedHost(parsed->host))
            return std::nullopt;
        return resolved;
    }

    // ---- what is kept between runs: iris\addons.json ----

    struct Settings
    {
        std::vector<std::string> enabled;  // the ids switched on
        std::string repository;            // another "owner/name" to look for the list in (empty: the mod's own)
    };

    inline Settings ParseSettings(std::string_view text)
    {
        Settings settings;
        const auto json = nlohmann::json::parse(Detail::StripBom(text), nullptr, false);
        if (!json.is_object())
            return settings;
        if (const auto it = json.find("enabled"); it != json.end() && it->is_array())
            for (const auto& id : *it)
                if (id.is_string() && IsValidId(id.get<std::string>()) &&
                    std::ranges::find(settings.enabled, id.get<std::string>()) == settings.enabled.end())
                    settings.enabled.push_back(id.get<std::string>());
        const auto repository = Detail::Text(json, "repository");
        if (Components::UpdateCheckLogic::IsValidRepository(repository))
            settings.repository = repository;
        return settings;
    }

    inline std::string SettingsToJson(const Settings& settings)
    {
        nlohmann::json json = {{"enabled", settings.enabled}};
        if (!settings.repository.empty())
            json["repository"] = settings.repository;
        return json.dump(2) + "\n";
    }

    // ---- for the interface ----

    // "3.1 MB", "412 KB"
    inline std::string FormatBytes(std::uint64_t bytes)
    {
        if (bytes >= (1ull << 20))
            return std::format("{:.1f} MB", static_cast<double>(bytes) / (1 << 20));
        if (bytes >= 1024)
            return std::format("{} KB", (bytes + 512) / 1024);
        return std::format("{} bytes", bytes);
    }

    // whether the list's entry is a newer one than what is installed
    inline bool IsNewerThan(std::string_view available, std::string_view installed)
    {
        const auto a = ParseVersion(available);
        const auto b = ParseVersion(installed);
        return a && b && Components::UpdateCheckLogic::IsNewer(*a, *b);
    }
}  // namespace IWXMVM::Addons::Logic
