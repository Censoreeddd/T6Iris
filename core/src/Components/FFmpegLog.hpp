#pragma once

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

namespace IWXMVM::Components::FFmpegLog
{
    // The messages of the FFmpeg that encodes a capture's stream go to a file of their own in the mod's folder, the
    // next capture's replacing it. They went to the game's own output (2>&1), which nothing reads: when that is a
    // pipe and it fills, FFmpeg waits on it, stops reading the frames, and the game stands still writing the next one.
    inline std::filesystem::path File(const std::filesystem::path& folder, std::size_t streamOrdinal)
    {
        return folder / std::format("ffmpeg-{}.log", streamOrdinal + 1);
    }

    // The redirect of those messages for the command line that cmd.exe runs (_popen): to the file, which is made
    // empty here, or to NUL where it can't be made (cmd doesn't run the command at all if it can't open the file)
    inline std::string Redirect(const std::filesystem::path& file)
    {
        std::error_code error;
        std::filesystem::create_directories(file.parent_path(), error);
        if (!std::ofstream(file, std::ios::binary | std::ios::trunc))
            return "2>NUL";
        return "2>\"" + file.string() + "\"";
    }

    // The last lines of the file, one to a line (FFmpeg rewrites its progress line with a carriage return)
    inline std::string Tail(const std::filesystem::path& file, std::size_t lines = 8)
    {
        std::ifstream in(file, std::ios::binary);
        if (!in)
            return {};
        in.seekg(0, std::ios::end);
        const auto size = static_cast<std::streamoff>(in.tellg());
        constexpr std::streamoff WINDOW = 16384;
        in.seekg(std::max<std::streamoff>(0, size - WINDOW), std::ios::beg);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<std::string> kept;
        std::size_t start = 0;
        for (std::size_t i = 0; i <= text.size(); ++i)
        {
            if (i < text.size() && text[i] != '\n' && text[i] != '\r')
                continue;
            if (const auto line = text.substr(start, i - start); line.find_first_not_of(" \t") != std::string::npos)
                kept.push_back(line);
            start = i + 1;
        }
        std::string tail;
        for (std::size_t i = kept.size() > lines ? kept.size() - lines : 0; i < kept.size(); ++i)
            tail += (tail.empty() ? "" : "\n") + kept[i];
        return tail;
    }
}  // namespace IWXMVM::Components::FFmpegLog
