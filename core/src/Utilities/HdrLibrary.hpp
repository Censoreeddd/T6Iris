#pragma once
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <set>
#include <string>
#include <system_error>
#include <vector>

// Where the lighting HDRI browser finds its panoramas, and the short list of recent ones it keeps (the files picked with
// "Load file..." wherever they are). The rules only, with no graphics and no Windows in them, so that
// tests/actors-tests/HdrLibraryTests.cpp runs them natively.
namespace IWXMVM::HdrLibrary
{
    // The most panoramas the recent list keeps
    constexpr std::size_t RECENT_LIMIT = 24;

    inline std::string Utf8(const std::filesystem::path& path)
    {
        const auto text = path.u8string();
        return std::string(text.begin(), text.end());
    }

    inline std::filesystem::path FromUtf8(const std::string& text)
    {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    // (only the letters of ASCII: the bytes of any other letter are left as they are)
    inline std::string LowerAscii(std::string text)
    {
        for (auto& c : text)
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        return text;
    }

    // A Radiance .hdr or an OpenEXR .exr, by its name, in any case
    inline bool IsPanoramaName(const std::filesystem::path& path)
    {
        const auto extension = LowerAscii(Utf8(path.extension()));
        return extension == ".hdr" || extension == ".exr";
    }

    // One spelling for one file, to tell whether two paths are the same: separators and "." / ".." folded away, and no
    // difference between 'A' and 'a' (the folders of a Windows disk don't have one)
    inline std::string Key(const std::filesystem::path& path)
    {
        return LowerAscii(Utf8(path.lexically_normal()));
    }

    // The panoramas the browser shows: every .hdr and .exr file in the folders (not in their subfolders), then each of the
    // single files that is still there, each file once, by file name (then by folder). A folder that isn't there or can't
    // be read is skipped, and so is a file in it that can't be looked at: the rest is still listed.
    inline std::vector<std::filesystem::path> Collect(const std::vector<std::filesystem::path>& folders,
                                                      const std::vector<std::filesystem::path>& files)
    {
        std::vector<std::filesystem::path> found;
        std::set<std::string> seen;
        const auto add = [&](const std::filesystem::path& path) {
            if (seen.insert(Key(path)).second)
                found.push_back(path);
        };
        for (const auto& folder : folders)
        {
            if (folder.empty())
                continue;
            std::error_code listing;
            for (std::filesystem::directory_iterator it(folder, listing), end; !listing && it != end;
                 it.increment(listing))
            {
                std::error_code entry;
                if (IsPanoramaName(it->path()) && it->is_regular_file(entry))
                    add(it->path());
            }
        }
        for (const auto& file : files)
        {
            std::error_code error;
            if (!file.empty() && IsPanoramaName(file) && std::filesystem::is_regular_file(file, error))
                add(file);
        }
        std::sort(found.begin(), found.end(), [](const std::filesystem::path& a, const std::filesystem::path& b) {
            const auto nameA = LowerAscii(Utf8(a.filename())), nameB = LowerAscii(Utf8(b.filename()));
            return nameA != nameB ? nameA < nameB : Key(a) < Key(b);
        });
        return found;
    }

    inline std::string KeyOfText(const std::string& utf8)
    {
        return Key(FromUtf8(utf8));
    }

    // Takes a panorama out of the recent list (whichever way it is spelled there)
    inline void Forget(std::vector<std::string>& recent, const std::string& utf8)
    {
        const auto key = KeyOfText(utf8);
        recent.erase(std::remove_if(recent.begin(), recent.end(),
                                    [&](const std::string& item) { return KeyOfText(item) == key; }),
                     recent.end());
    }

    // Puts a panorama first in the recent list (once: an earlier entry for the same file goes), keeping at most `limit`
    inline void Remember(std::vector<std::string>& recent, const std::string& utf8, std::size_t limit = RECENT_LIMIT)
    {
        if (utf8.empty())
            return;
        Forget(recent, utf8);
        recent.insert(recent.begin(), utf8);
        if (recent.size() > limit)
            recent.erase(recent.begin() + static_cast<std::ptrdiff_t>(limit), recent.end());
    }

    inline std::vector<std::filesystem::path> PathsOf(const std::vector<std::string>& recent)
    {
        std::vector<std::filesystem::path> paths;
        paths.reserve(recent.size());
        for (const auto& item : recent)
            paths.push_back(FromUtf8(item));
        return paths;
    }
}  // namespace IWXMVM::HdrLibrary
