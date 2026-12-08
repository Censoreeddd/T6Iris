#pragma once

#include <nlohmann/json.hpp>

// The update check apart from the network and the interface, so it can be tested: a release's tag read as a version
// and compared with the one running, and what the check takes from GitHub's answer for a repository's latest release
// (GET /repos/{owner}/{name}/releases/latest, which never gives a draft or a pre-release).
namespace IWXMVM::Components::UpdateCheckLogic
{
    // up to four numbers, 1.4.2 being {1, 4, 2, 0}
    using Version = std::array<std::uint32_t, 4>;

    // The first run of at least two numbers joined by dots in a tag or a title: "v1.4.2", "1.4", "T6Iris 1.4.3-rc1" (the
    // 6 of the name is no version, and what follows the numbers is left out). None when there is none, or one has a
    // number too long to hold.
    inline std::optional<Version> ParseVersion(std::string_view text)
    {
        const auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
        std::size_t at = 0;
        while (at < text.size())
        {
            if (!isDigit(text[at]))
            {
                ++at;
                continue;
            }
            // the numbers from here
            Version version{};
            std::size_t parts = 0;
            bool tooLong = false;
            while (parts < version.size())
            {
                std::uint32_t number = 0;
                std::size_t digits = 0;
                for (; at < text.size() && isDigit(text[at]); ++at)
                {
                    if (++digits > 9)
                        tooLong = true;
                    else
                        number = number * 10 + static_cast<std::uint32_t>(text[at] - '0');
                }
                version[parts++] = number;
                // (another number follows only after a dot and a digit: "1.4.2." and "1.4.2-rc1" end at the 2)
                if (at + 1 < text.size() && text[at] == '.' && isDigit(text[at + 1]))
                    ++at;
                else
                    break;
            }
            if (parts >= 2)
                return tooLong ? std::nullopt : std::optional(version);
            // (a lone number, as the 6 in a name, is passed over)
        }
        return std::nullopt;
    }

    inline bool IsNewer(const Version& release, const Version& running)
    {
        return release > running;
    }

    // "1.4.2": three numbers at least, a fourth only when it isn't 0
    inline std::string FormatVersion(const Version& version)
    {
        auto text = std::format("{}.{}.{}", version[0], version[1], version[2]);
        if (version[3] != 0)
            text += std::format(".{}", version[3]);
        return text;
    }

    struct Release
    {
        std::string tag;   // "v1.4.3"
        std::string name;  // the release's title: "T6Iris 1.4.3"
        Version version{};
    };

    // What the check takes from the body GitHub answers `releases/latest` with: the tag, the title and the version the
    // tag holds (or else the title). None when the body isn't JSON, is a draft or a pre-release, or has no version.
    inline std::optional<Release> ParseLatestRelease(std::string_view body)
    {
        try
        {
            const auto json = nlohmann::json::parse(body.begin(), body.end(), nullptr, false);
            if (!json.is_object())
                return std::nullopt;
            const auto text = [&](const char* key) -> std::string {
                const auto it = json.find(key);
                return it != json.end() && it->is_string() ? it->get<std::string>() : std::string();
            };
            const auto flag = [&](const char* key) {
                const auto it = json.find(key);
                return it != json.end() && it->is_boolean() && it->get<bool>();
            };
            if (flag("draft") || flag("prerelease"))
                return std::nullopt;

            Release release;
            release.tag = text("tag_name");
            release.name = text("name");
            auto version = ParseVersion(release.tag);
            if (!version)
                version = ParseVersion(release.name);
            if (!version)
                return std::nullopt;
            release.version = *version;
            return release;
        }
        catch (const nlohmann::json::exception&)
        {
            return std::nullopt;
        }
    }

    // "owner/name" of a GitHub repository: two parts of letters, digits, '-', '_' and '.' (neither just dots), which go
    // in a URL as they are
    inline bool IsValidRepository(std::string_view repository)
    {
        const auto slash = repository.find('/');
        if (slash == std::string_view::npos || repository.find('/', slash + 1) != std::string_view::npos)
            return false;
        const auto validPart = [](std::string_view part) {
            return !part.empty() && part != "." && part != ".." &&
                   std::ranges::all_of(part, [](char c) {
                       return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' ||
                              c == '_' || c == '.';
                   });
        };
        return validPart(repository.substr(0, slash)) && validPart(repository.substr(slash + 1));
    }

    // where the API gives the latest release, on api.github.com
    inline std::string LatestReleasePath(std::string_view repository)
    {
        return std::format("/repos/{}/releases/latest", repository);
    }

    // the page the person is sent to: the repository's latest release, with its download
    inline std::string ReleasesPage(std::string_view repository)
    {
        return std::format("https://github.com/{}/releases/latest", repository);
    }
}  // namespace IWXMVM::Components::UpdateCheckLogic
