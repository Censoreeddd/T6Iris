#pragma once

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace IWXMVM::Components::ShotRanges
{
    struct Range
    {
        std::string name;
        std::uint32_t first = 0;
        std::uint32_t last = 0;

        bool operator==(const Range&) const = default;
    };

    inline constexpr std::size_t MaxNameBytes = 80;
    inline constexpr std::size_t MaxRanges = 512;
    inline constexpr std::string_view FileHeader = "T6Iris shot ranges v1";

    // Full film path, including its extension. Same-named films in different folders have independent lists.
    inline std::filesystem::path PathFor(std::filesystem::path film)
    {
        if (film.empty() || !film.has_filename())
            return {};
        return film += ".iris-shots";
    }

    // A fresh film starts with its own B/N markers; reloading the same identified film for a seek preserves them.
    inline void OpenFilm(std::string& previousPath, const std::string& path, std::uint32_t& first, std::uint32_t& last)
    {
        if (path.empty() || path != previousPath)
        {
            first = 0;
            last = 0;
        }
        previousPath = path;
    }

    inline bool ValidName(std::string_view name)
    {
        return !name.empty() && name.size() <= MaxNameBytes && name.front() != ' ' && name.back() != ' ' &&
               std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; });
    }

    inline std::uint32_t ReadTick(std::string_view field)
    {
        std::uint32_t tick = 0;
        const auto [end, error] = std::from_chars(field.data(), field.data() + field.size(), tick);
        if (error != std::errc{} || end != field.data() + field.size())
            throw std::runtime_error("A saved shot contains an invalid tick.");
        return tick;
    }

    inline bool ReadLine(std::istream& input, std::string& line)
    {
        if (!std::getline(input, line))
            return false;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        return true;
    }

    inline std::vector<Range> Read(const std::filesystem::path& file)
    {
        if (!std::filesystem::exists(file))
            return {};
        if (std::filesystem::file_size(file) > 128 * 1024)
            throw std::runtime_error("The saved shot list is too large.");

        std::ifstream input(file, std::ios::binary);
        std::string line;
        if (!input || !ReadLine(input, line) || line != FileHeader)
            throw std::runtime_error("The saved shot list is unreadable or has an unsupported format.");

        std::vector<Range> ranges;
        while (ReadLine(input, line))
        {
            const auto tab = line.find('\t');
            const auto second = tab == line.npos ? line.npos : line.find('\t', tab + 1);
            if (second == line.npos || ranges.size() >= MaxRanges)
                throw std::runtime_error("The saved shot list contains an invalid row.");

            const auto fields = std::string_view(line);
            Range range{line.substr(second + 1), ReadTick(fields.substr(0, tab)),
                        ReadTick(fields.substr(tab + 1, second - tab - 1))};
            if (!ValidName(range.name) || range.first >= range.last ||
                std::ranges::find(ranges, range.name, &Range::name) != ranges.end())
                throw std::runtime_error("A saved shot has an invalid range or duplicate name.");
            ranges.push_back(std::move(range));
        }
        if (input.bad())
            throw std::runtime_error("The saved shot list could not be read.");
        return ranges;
    }

    // Serialize concurrent editors across read/modify/replace. The OS releases ownership on process exit.
    class WriteLock
    {
       public:
        explicit WriteLock(const std::filesystem::path& file)
        {
            auto path = file;
            path += ".lock";
#ifdef _WIN32
            handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (handle == INVALID_HANDLE_VALUE)
                throw std::system_error(GetLastError(), std::system_category(), "Cannot lock the shot list");
#else
            handle = ::open(path.c_str(), O_CREAT | O_RDWR, 0600);
            if (handle < 0)
                throw std::system_error(errno, std::generic_category(), "Cannot open the shot list lock");
            if (::flock(handle, LOCK_EX | LOCK_NB) != 0)
            {
                const auto error = errno;
                ::close(handle);
                throw std::system_error(error, std::generic_category(), "Cannot lock the shot list");
            }
#endif
        }
        WriteLock(const WriteLock&) = delete;
        WriteLock& operator=(const WriteLock&) = delete;
        ~WriteLock()
        {
#ifdef _WIN32
            CloseHandle(handle);
#else
            ::close(handle);
#endif
        }

       private:
#ifdef _WIN32
        HANDLE handle = INVALID_HANDLE_VALUE;
#else
        int handle = -1;
#endif
    };

    // An original value protects an edit/delete if another instance changed that same shot after it was displayed.
    // Return the committed list; on failure the old list stays intact and the caller can show the error.
    inline std::vector<Range> Change(const std::filesystem::path& file, const Range* original, const Range* replacement)
    {
        if (file.empty() || (!original && !replacement))
            throw std::runtime_error("Choose a film and a saved shot.");
        if (replacement && (!ValidName(replacement->name) || replacement->first >= replacement->last))
            throw std::runtime_error("Use a name of 1-80 bytes without outer spaces and an In earlier than Out.");

        WriteLock lock(file);
        auto ranges = Read(file);
        auto current = ranges.end();
        if (original)
        {
            current = std::ranges::find(ranges, *original);
            if (current == ranges.end())
                throw std::runtime_error("This shot was changed elsewhere. Reload the saved ranges.");
        }
        if (replacement)
        {
            const auto duplicate = std::ranges::find(ranges, replacement->name, &Range::name);
            if (duplicate != ranges.end() && duplicate != current)
                throw std::runtime_error("A shot with that name already exists.");
            if (current != ranges.end())
                *current = *replacement;
            else
            {
                if (ranges.size() >= MaxRanges)
                    throw std::runtime_error("This film already has 512 saved ranges.");
                ranges.push_back(*replacement);
            }
        }
        else
            ranges.erase(current);

        auto temporary = file;
        temporary += ".tmp";
        try
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            out << FileHeader << '\n';
            for (const auto& item : ranges)
                out << item.first << '\t' << item.last << '\t' << item.name << '\n';
            out.close();
            if (!out)
                throw std::runtime_error("Cannot write the shot list in the film folder.");
            std::filesystem::rename(temporary, file);
        }
        catch (...)
        {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            throw;
        }
        return ranges;
    }
}  // namespace IWXMVM::Components::ShotRanges
