#include "StdInclude.hpp"
#include "Test.hpp"

#include <fstream>

#include "Utilities/HdrLibrary.hpp"

using namespace IWXMVM;
namespace fs = std::filesystem;

namespace
{
    // A folder of its own in the temporary folder, gone when the test is
    struct Scratch
    {
        fs::path root;

        explicit Scratch(const char* name)
        {
            root = fs::temp_directory_path() / (std::string("hdrlibrary-test-") + name);
            std::error_code error;
            fs::remove_all(root, error);
            fs::create_directories(root);
        }
        ~Scratch()
        {
            std::error_code error;
            fs::remove_all(root, error);
        }

        fs::path File(const std::string& relative) const
        {
            const auto path = root / fs::path(std::u8string(relative.begin(), relative.end()));
            fs::create_directories(path.parent_path());
            std::ofstream(path, std::ios::binary) << "x";
            return path;
        }
    };

    std::vector<std::string> Names(const std::vector<fs::path>& paths)
    {
        std::vector<std::string> names;
        for (const auto& path : paths)
            names.push_back(HdrLibrary::Utf8(path.filename()));
        return names;
    }
}  // namespace

TEST("HdrLibrary: only .hdr and .exr are panoramas, in any case")
{
    CHECK(HdrLibrary::IsPanoramaName("sky.hdr"));
    CHECK(HdrLibrary::IsPanoramaName("sky.HDR"));
    CHECK(HdrLibrary::IsPanoramaName("C:/a.b/sky.Exr"));
    CHECK(HdrLibrary::IsPanoramaName("sky.name.exr"));
    CHECK(!HdrLibrary::IsPanoramaName("sky.png"));
    CHECK(!HdrLibrary::IsPanoramaName("sky.hdr.txt"));
    CHECK(!HdrLibrary::IsPanoramaName("hdr"));
    CHECK(!HdrLibrary::IsPanoramaName(".hdr"));   // (a file whose whole name is the extension has none)
    CHECK(!HdrLibrary::IsPanoramaName(""));
    CHECK(!HdrLibrary::IsPanoramaName("folder.hdr/"));
}

TEST("HdrLibrary: one spelling for one file")
{
    CHECK(HdrLibrary::Key("a/b/sky.hdr") == HdrLibrary::Key("a/./b/sky.hdr"));
    CHECK(HdrLibrary::Key("a/b/sky.hdr") == HdrLibrary::Key("a/c/../b/sky.hdr"));
    CHECK(HdrLibrary::Key("A/B/SKY.HDR") == HdrLibrary::Key("a/b/sky.hdr"));
    CHECK(HdrLibrary::Key("a/b/sky.hdr") != HdrLibrary::Key("a/c/sky.hdr"));
    CHECK(HdrLibrary::Key("a/b/sky.hdr") != HdrLibrary::Key("a/b/sky2.hdr"));
}

TEST("HdrLibrary: a letter that isn't ASCII keeps its bytes in a key, and in a round trip through UTF-8")
{
    const std::string cafe = "Caf\xC3\xA9-Ciel.HDR";   // Café-Ciel.HDR
    CHECK(HdrLibrary::LowerAscii(cafe) == "caf\xC3\xA9-ciel.hdr");
    CHECK(HdrLibrary::Utf8(HdrLibrary::FromUtf8(cafe)) == cafe);
    CHECK(HdrLibrary::IsPanoramaName(HdrLibrary::FromUtf8(cafe)));
}

TEST("HdrLibrary: Collect lists the panoramas of a folder by name, not what else is there")
{
    Scratch scratch("folder");
    scratch.File("b.exr");
    scratch.File("A.hdr");
    scratch.File("c.HDR");
    scratch.File("notes.txt");
    scratch.File("picture.png");
    scratch.File("sub/deep.hdr");   // (the subfolders of a folder aren't read)
    fs::create_directories(scratch.root / "folder.hdr");   // (a folder with a panorama's name isn't one)
    const auto found = HdrLibrary::Collect({scratch.root}, {});
    const std::vector<std::string> expected{"A.hdr", "b.exr", "c.HDR"};
    CHECK(Names(found) == expected);
}

TEST("HdrLibrary: Collect goes on past a folder that isn't there, and past an empty entry")
{
    Scratch scratch("missing");
    scratch.File("sky.hdr");
    const auto found = HdrLibrary::Collect({scratch.root / "nowhere", fs::path(), scratch.root}, {});
    CHECK(found.size() == 1);
    CHECK(HdrLibrary::Collect({}, {}).empty());
    CHECK(HdrLibrary::Collect({scratch.root / "nowhere"}, {}).empty());
}

TEST("HdrLibrary: a file in two folders' lists, or twice in one, shows once")
{
    Scratch scratch("twice");
    const auto sky = scratch.File("sky.hdr");
    const auto found = HdrLibrary::Collect({scratch.root, scratch.root / "." / ""}, {sky, scratch.root / "x" / ".." / "sky.hdr"});
    CHECK(found.size() == 1);
}

TEST("HdrLibrary: single files are listed with the folders' when they are there and are panoramas")
{
    Scratch folder("singles-folder"), elsewhere("singles-elsewhere");
    folder.File("one.hdr");
    const auto two = elsewhere.File("two.exr");
    const auto notAPanorama = elsewhere.File("three.png");
    const auto gone = elsewhere.root / "four.hdr";   // never made
    const auto found = HdrLibrary::Collect({folder.root}, {two, notAPanorama, gone, fs::path()});
    const std::vector<std::string> expected{"one.hdr", "two.exr"};
    CHECK(Names(found) == expected);
}

TEST("HdrLibrary: files of the same name are told apart by their folders, in a steady order")
{
    Scratch first("order-first"), second("order-second");
    first.File("sky.hdr");
    second.File("sky.hdr");
    const auto a = HdrLibrary::Collect({first.root, second.root}, {});
    const auto b = HdrLibrary::Collect({second.root, first.root}, {});
    CHECK(a.size() == 2);
    CHECK(a == b);
}

TEST("HdrLibrary: names are ordered without regard to case, and a letter that isn't ASCII is kept")
{
    Scratch scratch("unicode");
    scratch.File("zebra.hdr");
    scratch.File("Apple.hdr");
    scratch.File("banana.exr");
    scratch.File("Caf\xC3\xA9 Ciel.hdr");
    const auto found = HdrLibrary::Collect({scratch.root}, {});
    const std::vector<std::string> expected{"Apple.hdr", "banana.exr", "Caf\xC3\xA9 Ciel.hdr", "zebra.hdr"};
    CHECK(Names(found) == expected);
}

TEST("HdrLibrary: the recent list has the newest first, each file once")
{
    std::vector<std::string> recent;
    HdrLibrary::Remember(recent, "D:/sky/a.hdr");
    HdrLibrary::Remember(recent, "D:/sky/b.exr");
    HdrLibrary::Remember(recent, "D:/sky/c.hdr");
    const std::vector<std::string> abc{"D:/sky/c.hdr", "D:/sky/b.exr", "D:/sky/a.hdr"};
    CHECK(recent == abc);
    HdrLibrary::Remember(recent, "D:/sky/a.hdr");   // (again: first, not twice)
    const std::vector<std::string> cba{"D:/sky/a.hdr", "D:/sky/c.hdr", "D:/sky/b.exr"};
    CHECK(recent == cba);
    HdrLibrary::Remember(recent, "d:/sky/./B.EXR");   // (the same file, spelled another way)
    const std::vector<std::string> bac{"d:/sky/./B.EXR", "D:/sky/a.hdr", "D:/sky/c.hdr"};
    CHECK(recent == bac);
    HdrLibrary::Remember(recent, "");
    CHECK(recent == bac);
}

TEST("HdrLibrary: the recent list stops at its limit and drops the oldest")
{
    std::vector<std::string> recent;
    for (int i = 0; i < 40; ++i)
        HdrLibrary::Remember(recent, "D:/sky/" + std::to_string(i) + ".hdr");
    CHECK(recent.size() == HdrLibrary::RECENT_LIMIT);
    CHECK(recent.front() == "D:/sky/39.hdr");
    CHECK(recent.back() == "D:/sky/" + std::to_string(40 - HdrLibrary::RECENT_LIMIT) + ".hdr");
    std::vector<std::string> few;
    for (int i = 0; i < 5; ++i)
        HdrLibrary::Remember(few, "x/" + std::to_string(i) + ".exr", 3);
    CHECK(few.size() == 3);
    CHECK(few.front() == "x/4.exr");
    CHECK(few.back() == "x/2.exr");
    HdrLibrary::Remember(few, "x/0.exr", 0);   // (nothing is kept)
    CHECK(few.empty());
}

TEST("HdrLibrary: Forget takes a file out however it is spelled, and nothing else")
{
    std::vector<std::string> recent{"D:/sky/a.hdr", "D:/sky/b.exr", "D:/other/a.hdr"};
    HdrLibrary::Forget(recent, "d:/SKY/a.HDR");
    const std::vector<std::string> rest{"D:/sky/b.exr", "D:/other/a.hdr"};
    CHECK(recent == rest);
    HdrLibrary::Forget(recent, "D:/sky/none.hdr");
    CHECK(recent == rest);
    HdrLibrary::Forget(recent, "");
    CHECK(recent == rest);
}

TEST("HdrLibrary: the recent list reads back as paths")
{
    const std::vector<std::string> recent{"D:/sky/Caf\xC3\xA9.hdr", "E:/b.exr"};
    const auto paths = HdrLibrary::PathsOf(recent);
    CHECK(paths.size() == 2);
    CHECK(HdrLibrary::Utf8(paths[0]) == "D:/sky/Caf\xC3\xA9.hdr");
    CHECK(HdrLibrary::Utf8(paths[1]) == "E:/b.exr");
    CHECK(HdrLibrary::PathsOf({}).empty());
}
