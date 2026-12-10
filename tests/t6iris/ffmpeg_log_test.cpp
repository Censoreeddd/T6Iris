#include "Components/FFmpegLog.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
namespace Log = IWXMVM::Components::FFmpegLog;

void Expect(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

std::string ReadAll(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void CheckFiles(const fs::path& root)
{
    Expect(Log::File(root, 0) == root / "ffmpeg-1.log", "the first stream's file");
    Expect(Log::File(root, 3) == root / "ffmpeg-4.log", "a stream's file is by its number from 1");
}

void CheckRedirect(const fs::path& root)
{
    const auto folder = root / "a folder with spaces" / "iris";
    const auto file = Log::File(folder, 1);
    // the folder is made, the file is there for the command to write, and the command writes to it by its path
    const auto redirect = Log::Redirect(file);
    Expect(redirect == "2>\"" + file.string() + "\"", "the messages go to the file");
    Expect(fs::is_regular_file(file) && fs::file_size(file) == 0, "the file is made empty");

    // one capture's messages don't stay in the next's
    std::ofstream(file, std::ios::binary) << "the last capture's messages";
    Expect(Log::Redirect(file) == redirect, "again, the same");
    Expect(fs::file_size(file) == 0, "the file is made empty again");

    // a file that can't be made: nowhere, not to the game's own output
    fs::create_directories(root / "occupied" / "ffmpeg-1.log");
    Expect(Log::Redirect(root / "occupied" / "ffmpeg-1.log") == "2>NUL", "a folder where the file goes");
    std::ofstream(root / "plain file") << "x";
    Expect(Log::Redirect(root / "plain file" / "iris" / "ffmpeg-1.log") == "2>NUL", "a file where the folder goes");
}

void CheckTail(const fs::path& root)
{
    Expect(Log::Tail(root / "none.log").empty(), "no file, no lines");
    std::ofstream(root / "empty.log", std::ios::binary);
    Expect(Log::Tail(root / "empty.log").empty(), "an empty file, no lines");

    // (progress lines are rewritten with \r, the rest end in \n or \r\n)
    {
        std::ofstream out(root / "progress.log", std::ios::binary);
        out << "ffmpeg version 7.1\r\n  built with gcc\r\nInput #0, rawvideo, from 'fd:':\r\n"
            << "Output #0, mov, to 'Pass 0.mov':\r\n"
            << "frame=    0 fps=0.0 q=0.0 size=       0kB time=N/A\r"
            << "frame=   37 fps=0.0 q=-0.0 size=       0kB time=00:00:00.84\r"
            << "frame=   64 fps=1.0 q=-0.0 size=    2048kB time=00:00:01.80\r\n"
            << "   \r\n\r\n";
    }
    const auto all = Log::Tail(root / "progress.log", 100);
    Expect(all.find("ffmpeg version 7.1") == 0, "the first line is first");
    Expect(all.find('\r') == std::string::npos, "lines are ended by \\n only");
    Expect(all.find("\n\n") == std::string::npos, "no blank lines");
    const auto last = Log::Tail(root / "progress.log", 2);
    Expect(last == "frame=   37 fps=0.0 q=-0.0 size=       0kB time=00:00:00.84\n"
                   "frame=   64 fps=1.0 q=-0.0 size=    2048kB time=00:00:01.80",
           "the last two lines");
    Expect(Log::Tail(root / "progress.log", 1) == "frame=   64 fps=1.0 q=-0.0 size=    2048kB time=00:00:01.80",
           "the last line");

    // a file longer than what's read: the last lines are whole
    {
        std::ofstream out(root / "long.log", std::ios::binary);
        for (int i = 0; i < 5000; ++i)
            out << "frame=" << i << " fps=250.0 q=-0.0 size=1024kB time=00:00:01.80\r";
        out << "Error while writing the output\r\n";
    }
    const auto end = Log::Tail(root / "long.log", 3);
    Expect(end.ends_with("Error while writing the output"), "the end of a long file");
    Expect(end.starts_with("frame=4998 ") , "its lines before it, whole");
}

int main()
{
    const auto root = fs::temp_directory_path() / "T6Iris-ffmpeg-log-tests";
    fs::remove_all(root);
    fs::create_directories(root);
    try
    {
        CheckFiles(root);
        CheckRedirect(root);
        CheckTail(root);
        fs::remove_all(root);
        std::cout << "FFmpeg log tests passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << "\nTest files kept in " << root << '\n';
        return 1;
    }
}
