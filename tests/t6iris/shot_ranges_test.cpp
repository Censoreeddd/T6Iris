#include "Components/ShotRanges.hpp"

#include <iostream>
#include <iterator>
#include <random>

namespace ranges = IWXMVM::Components::ShotRanges;
namespace fs = std::filesystem;

static void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

template <typename Fn>
static void rejected(Fn operation)
{
    try
    {
        operation();
    }
    catch (const std::exception&)
    {
        return;
    }
    throw std::runtime_error("invalid operation succeeded");
}

int main()
{
    const auto directory = fs::temp_directory_path() / ("iris-shot-test-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(directory))
        return 1;
    try
    {
        fs::create_directory(directory / "A");
        fs::create_directory(directory / "B");
        const auto a = ranges::PathFor(directory / "A" / "game.demo");
        const auto b = ranges::PathFor(directory / "B" / "game.demo");
        require(a.parent_path() != b.parent_path() && ranges::PathFor({}).empty(), "film identity");
        require(ranges::Read(a).empty(), "new film should start empty");
        std::string currentFilm = "A/game.demo";
        std::uint32_t first = 0, last = 990;
        ranges::OpenFilm(currentFilm, "A/game.demo", first, last);
        require(first == 0 && last == 990, "same-film seek cleared a zero-start range");
        ranges::OpenFilm(currentFilm, "B/game.demo", first, last);
        require(first == 0 && last == 0, "another film kept the active range");
        last = 500;
        ranges::OpenFilm(currentFilm, "", first, last);
        require(last == 0 && currentFilm.empty(), "unidentified film inherited the previous range");
        const ranges::Range intro{"Intro", 0, 1000};
        const ranges::Range opening{"Opening", 150, 850};
        const ranges::Range close{"Close-up ##2", 850, 1350};
        const ranges::Range invalid{"Empty", 902, 902};

        ranges::Change(a, nullptr, &intro);
        require(ranges::Read(a) == std::vector{intro} && ranges::Read(b).empty(), "film isolation and persistence");
        rejected([&] { ranges::Change(a, nullptr, &intro); });
        rejected([&] { ranges::Change(a, nullptr, &invalid); });
        for (const auto* name : {"", " ", "a\tb", "a\nb", " a", "a "})
            require(!ranges::ValidName(name), "illegal name accepted");
        require(!ranges::ValidName(std::string(81, 'a')), "oversized name accepted");

        ranges::Change(a, nullptr, &close);
        ranges::Change(a, &intro, &opening);
        require(ranges::Read(a) == std::vector{opening, close}, "rename and update lost an independent shot");
        rejected([&] { ranges::Change(a, &intro, nullptr); });
        rejected([&] { ranges::Change(a, &opening, &close); });
        {
            ranges::WriteLock other(a);
            rejected([&] { ranges::Change(a, &opening, nullptr); });
        }
        require(ranges::Read(a) == std::vector{opening, close}, "locked or stale writer changed the file");
        ranges::Change(a, &opening, nullptr);
        require(ranges::Read(a) == std::vector{close}, "wrong range removed");

        // Simulate a write failure after validating a good list. The prior list must still reopen.
        auto temporary = a;
        temporary += ".tmp";
        fs::create_directory(temporary);
        std::ofstream(temporary / "keep") << "busy";
        rejected([&] { ranges::Change(a, nullptr, &intro); });
        require(ranges::Read(a) == std::vector{close}, "failure destroyed the prior file");

        std::ofstream(b, std::ios::binary) << "T6Iris shot ranges v1\r\n0\t1000\tIntro\r\n";
        require(ranges::Read(b) == std::vector{intro}, "Windows line endings");
        for (const auto& text : {std::string("newer format\n"), std::string("T6Iris shot ranges v1\n0\t4294967296\tx\n"),
                                 std::string("T6Iris shot ranges v1\n0\t8\tx\n3\t5\tx\n")})
        {
            std::ofstream(b, std::ios::binary) << text;
            rejected([&] { ranges::Change(b, nullptr, &intro); });
            std::ifstream saved(b, std::ios::binary);
            require(std::string(std::istreambuf_iterator<char>(saved), {}) == text, "invalid file overwritten");
        }
        rejected([&] { ranges::Change(directory / "missing" / "film", nullptr, &intro); });
        require(!fs::exists(directory / "A" / "game.demo"), "the film itself was created or modified");
        std::cout << "Shot ranges passed save, recall, rename, update, delete, film isolation, contention and failure checks.\n";
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        fs::remove_all(directory);
        return 1;
    }
    fs::remove_all(directory);
}
