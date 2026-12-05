#pragma once

#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

namespace IWXMVM::Components::ExternalPropPath
{
    inline std::string Utf8(const std::filesystem::path& path)
    {
        const auto bytes = path.generic_u8string();
        return std::string(bytes.begin(), bytes.end());
    }

    inline bool IsObj(std::string_view reference)
    {
        if (reference.size() < 4) return false;
        const auto suffix = reference.substr(reference.size() - 4);
        return suffix[0] == '.' && (suffix[1] == 'o' || suffix[1] == 'O') &&
               (suffix[2] == 'b' || suffix[2] == 'B') && (suffix[3] == 'j' || suffix[3] == 'J');
    }

    // Keep the layout of the film and its assets portable. A different Windows volume requires an absolute reference.
    inline std::string Store(const std::filesystem::path& film, const std::filesystem::path& asset)
    {
        if (asset.empty())
            return {};
        const auto absolute = std::filesystem::absolute(asset).lexically_normal();
        if (!film.empty())
        {
            const auto folder = std::filesystem::absolute(film).lexically_normal().parent_path();
            const auto relative = absolute.lexically_relative(folder);
            if (!relative.empty())
                return Utf8(relative);
        }
        return Utf8(absolute);
    }

    inline std::filesystem::path Resolve(const std::filesystem::path& film, const std::string& reference)
    {
        if (reference.empty())
            return {};
        const auto asset = std::filesystem::path(std::u8string(reference.begin(), reference.end()));
        if (asset.is_absolute())
            return asset.lexically_normal();
        if (film.empty())
            return {};
        return (std::filesystem::absolute(film).parent_path() / asset).lexically_normal();
    }
    inline std::map<std::string, std::string> RebaseTextures(
        const std::map<std::string, std::string>& textures, const std::filesystem::path& film,
        const std::filesystem::path& destination)
    {
        auto result = textures;
        for (auto& [surface, image] : result)
        {
            const auto resolved = Resolve(film, image);
            if (resolved.empty()) throw std::runtime_error("Cannot resolve replacement image for " + surface);
            image = Store(destination, resolved);
        }
        return result;
    }
}  // namespace IWXMVM::Components::ExternalPropPath
