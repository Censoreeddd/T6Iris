#include "Components/CaptureOutputDirectory.hpp"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;
using IWXMVM::Components::PrepareCaptureOutputDirectory;

void Expect(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

fs::path ReserveTake(const fs::path& parent)
{
    std::error_code error;
    const auto take = PrepareCaptureOutputDirectory(parent, true, error);
    if (error)
        throw fs::filesystem_error("reserve take", parent, error);
    return take;
}

void CheckTakes(const fs::path& root)
{
    const auto recordings = root / "a directory with spaces";
    std::error_code error;
    Expect(PrepareCaptureOutputDirectory(recordings, false, error) == recordings && !error,
           "video must still use the configured recordings directory");

    std::ofstream(recordings / "output_0_000001.tga") << "legacy";
    std::ofstream(recordings / "Take 1") << "user file";
    std::ofstream(ReserveTake(recordings) / "pass1_full_000001.tga") << "long take";
    const auto first = recordings / "Take 2";
    Expect(fs::exists(first / "pass1_full_000001.tga"), "must skip the occupied name");
    std::ofstream(first / "pass1_full_000002.tga") << "end of long take";
    std::ofstream(first / "pass2_depth_000001.tga") << "other pass";

    const auto second = ReserveTake(recordings);
    std::ofstream(second / "pass1_full_000001.tga") << "short take";
    Expect(!fs::exists(second / "pass1_full_000002.tga"), "must not inherit the tail of the first take");
    Expect(!fs::exists(second / "pass2_depth_000001.tga"), "must not inherit other passes");
    std::string text;
    std::getline(std::ifstream(first / "pass1_full_000001.tga"), text);
    Expect(text == "long take", "must preserve first take");
    std::getline(std::ifstream(recordings / "output_0_000001.tga"), text);
    Expect(text == "legacy", "must preserve legacy loose frames");
    std::getline(std::ifstream(recordings / "Take 1"), text);
    Expect(text == "user file", "must preserve occupied file");

    const auto cancelled = ReserveTake(recordings);
    Expect(fs::is_empty(cancelled), "an interrupted capture may leave an empty take");
    Expect(ReserveTake(recordings) != cancelled, "must not reuse even an empty take");

    const auto badRoot = recordings / "Take 1" / "subfolder";
    Expect(PrepareCaptureOutputDirectory(badRoot, true, error).empty() && error,
           "an unusable parent must return an error");

    std::array<fs::path, 8> concurrent;
    std::array<std::error_code, 8> errors;
    std::array<std::thread, 8> workers;
    for (std::size_t i = 0; i < workers.size(); ++i)
        workers[i] = std::thread([&, i] {
            concurrent[i] = PrepareCaptureOutputDirectory(recordings, true, errors[i]);
        });
    for (auto& worker : workers)
        worker.join();
    for (std::size_t i = 0; i < concurrent.size(); ++i)
        Expect(!errors[i] && fs::is_directory(concurrent[i]), "concurrent reservation failed");
    Expect(std::set<fs::path>(concurrent.begin(), concurrent.end()).size() == concurrent.size(),
           "each simultaneous capture must get its own directory");
}

int main()
{
    // Reserve a fresh scratch directory even when multiple test processes run together.
    const auto testParent = fs::temp_directory_path() / "T6Iris-capture-output-tests";
    const auto testRoot = ReserveTake(testParent);
    try
    {
        CheckTakes(testRoot);
        fs::remove_all(testRoot);
        std::cout << "Capture output directory tests passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << "\nTest files kept in " << testRoot << '\n';
        return 1;
    }
}
