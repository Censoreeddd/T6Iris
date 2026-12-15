#include "StdInclude.hpp"
#include "Test.hpp"

#include <cstring>

#include <miniz.h>

#include "Addons/AddonPackage.hpp"
#include "Addons/AddonsLogic.hpp"

using namespace IWXMVM;
using namespace IWXMVM::Addons;
using namespace IWXMVM::Addons::Logic;

namespace
{
    // data[i] = (i * 7 + 3) & 255, for the lengths that matter to a block hash (55, 56, 63, 64, 65, ...); the sums are
    // Python's hashlib's
    std::vector<std::uint8_t> Pattern(std::size_t size)
    {
        std::vector<std::uint8_t> data(size);
        for (std::size_t i = 0; i < size; ++i)
            data[i] = static_cast<std::uint8_t>((i * 7 + 3) & 0xFF);
        return data;
    }

    constexpr std::array<std::pair<std::size_t, std::string_view>, 17> PATTERN_SUMS = {{
        {0, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {1, "084fed08b978af4d7d196a7446a86b58009e636b611db16211b65a9aadff29c5"},
        {3, "6ab0dba1f4f1dfbb37b4f9eeb092c09fca4900ad32bdcd147d8dde35d6c87c35"},
        {55, "e7313d333c272e639f790978283f9eb392e843d0f29b7016828bb1daa4aac70b"},
        {56, "4324d65f3c103567f5589c710bc08f8523f929a9272e3af36fc968e52abc6c27"},
        {57, "35df609437dcfea3279283ab79fd554e2bf78f8f7ae2de532d8ee300b09e8f73"},
        {63, "81c80242132f230c3bd41b3e63bbcff16107339549214a99614ff26664625055"},
        {64, "39e3d7b6b5d075d37d053ad89b24b41bef4f3c29760c84447cab3f3be1882241"},
        {65, "aacca6ff74fdbb296d165a45cecfa04e5127bc008770fbbdd48006f2d2fae95e"},
        {119, "9ce7368e4daf32341631b492e80359dc9f594b48453cd0dd5bf0b19279cc177e"},
        {120, "7836b787757e95e58b3ca5aec90b1b004e8deba1e50e9675af9cabf1a13a04b5"},
        {121, "1189a98a00c71bc1848ea8bdc9700b442bee0be7c3f45172303f1ab0b6f1617e"},
        {127, "a8d23e75d936f303d248888d9b165ee543f4cbafcad3c9dd2a79bd84faa11d07"},
        {128, "d2742f1f4ac6bb7ca2b239ee18402ba8b3f9f8e652d2a72973c2b9ba11c08cf6"},
        {129, "307f8fc2c1622b92762e818d39a185d4d667ad49a4b07ceae1f4afa008a93ec4"},
        {1000, "1e9bc38cbf860b9ec31918b065f9b52476c549a782e0e7990bed8ce3868d2371"},
        {100000, "d96bab6a55ee326ba206dd4a85a6e95e14360d7fabbf448f03e689c24382b7d0"},
    }};

    std::span<const std::uint8_t> Bytes(std::string_view text)
    {
        return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    }

    constexpr const char* GOOD_SUM = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";

    // ---- a package, built here (miniz writes the zip) ----

    struct Item
    {
        std::string name;
        std::vector<std::uint8_t> data;
    };

    std::vector<std::uint8_t> MakeZip(const std::vector<Item>& items, mz_uint level = MZ_DEFAULT_LEVEL)
    {
        mz_zip_archive zip;
        std::memset(&zip, 0, sizeof(zip));
        CHECK(mz_zip_writer_init_heap(&zip, 0, 0));
        for (const auto& item : items)
            CHECK(mz_zip_writer_add_mem(&zip, item.name.c_str(), item.data.data(), item.data.size(), level));
        void* buffer = nullptr;
        std::size_t size = 0;
        CHECK(mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size));
        std::vector<std::uint8_t> bytes(static_cast<std::uint8_t*>(buffer), static_cast<std::uint8_t*>(buffer) + size);
        mz_zip_writer_end(&zip);
        mz_free(buffer);
        return bytes;
    }

    std::string ManifestText(const std::vector<Item>& files, const char* id = "rt", const char* version = "1.0.0",
                             int protocol = 2, const char* minPlugin = "1.4.3")
    {
        nlohmann::json json = {{"schema", 1}, {"id", id}, {"name", "Ray Tracing"}, {"version", version},
                               {"protocol", protocol}, {"minPlugin", minPlugin}, {"files", nlohmann::json::array()}};
        for (const auto& file : files)
            json["files"].push_back({{"name", file.name}, {"size", file.data.size()}, {"sha256", Sha256Hex(file.data)}});
        return json.dump(2);
    }

    Item ManifestItem(const std::vector<Item>& files)
    {
        const auto text = ManifestText(files);
        return {"addon.json", std::vector<std::uint8_t>(text.begin(), text.end())};
    }

    std::vector<Item> TwoFiles()
    {
        return {{"rthelper.exe", Pattern(5000)}, {"pt_trace.dxil", Pattern(300)}};
    }

    std::vector<std::uint8_t> GoodZip(mz_uint level = MZ_DEFAULT_LEVEL)
    {
        auto files = TwoFiles();
        auto items = std::vector<Item>{ManifestItem(files)};
        items.insert(items.end(), files.begin(), files.end());
        return MakeZip(items, level);
    }

    // the whole of a package that opens, unpacked
    std::optional<std::string> Unpack(const std::vector<std::uint8_t>& zip, std::vector<std::string>* names = nullptr)
    {
        auto opened = Package::Open(zip);
        if (!opened)
            return opened.error;
        return (*opened.value)->Extract([&](const PackageFile& file, std::span<const std::uint8_t> data) -> std::optional<std::string> {
            if (names)
                names->push_back(file.name + ":" + std::to_string(data.size()));
            return std::nullopt;
        });
    }

    std::size_t Find(const std::vector<std::uint8_t>& bytes, std::string_view what, std::size_t from = 0)
    {
        const auto at = std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()).find(what, from);
        return at == std::string_view::npos ? bytes.size() : at;
    }

    void Put32(std::vector<std::uint8_t>& bytes, std::size_t at, std::uint32_t value)
    {
        for (int i = 0; i < 4; ++i)
            bytes[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (8 * i));
    }
}  // namespace

// ---- SHA-256 ----

TEST("Addons: SHA-256 of the standard test messages")
{
    CHECK(Sha256Hex(Bytes("")) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(Sha256Hex(Bytes("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(Sha256Hex(Bytes("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    const std::string million(1000000, 'a');
    CHECK(Sha256Hex(Bytes(million)) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST("Addons: SHA-256 at the lengths where the padding changes block, as hashlib has them")
{
    for (const auto& [size, sum] : PATTERN_SUMS)
        CHECK(Sha256Hex(Pattern(size)) == sum);
}

TEST("Addons: SHA-256 is the same however the bytes arrive")
{
    const auto data = Pattern(1000);
    for (const std::size_t chunk : {1u, 3u, 7u, 63u, 64u, 65u, 200u})
    {
        Sha256 hash;
        for (std::size_t at = 0; at < data.size(); at += chunk)
            hash.Update(std::span(data).subspan(at, std::min<std::size_t>(chunk, data.size() - at)));
        const auto sum = hash.Finish();
        CHECK(ToHex(sum) == "1e9bc38cbf860b9ec31918b065f9b52476c549a782e0e7990bed8ce3868d2371");
    }
}

TEST("Addons: a SHA-256 is written as 64 lower-case hex digits")
{
    CHECK(IsSha256Hex(GOOD_SUM));
    CHECK(!IsSha256Hex(std::string(GOOD_SUM).substr(1)));
    CHECK(!IsSha256Hex(std::string(GOOD_SUM) + "0"));
    CHECK(!IsSha256Hex("E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855"));
    CHECK(!IsSha256Hex(std::string(63, '0') + "g"));
    CHECK(!IsSha256Hex(""));
}

// ---- names ----

TEST("Addons: ids")
{
    CHECK(IsValidId("rt"));
    CHECK(IsValidId("ray-tracing-2"));
    CHECK(!IsValidId(""));
    CHECK(!IsValidId("-rt"));
    CHECK(!IsValidId("RT"));
    CHECK(!IsValidId("r t"));
    CHECK(!IsValidId("rt/.."));
    CHECK(!IsValidId("rt.exe"));
    CHECK(!IsValidId(std::string(25, 'a')));
    CHECK(IsValidId(std::string(24, 'a')));
}

TEST("Addons: a name in a package is flat, plain and not a device's")
{
    CHECK(IsFlatName("rthelper.exe"));
    CHECK(IsFlatName("pt_filter0-step1.dxil"));
    CHECK(!IsFlatName(""));
    CHECK(!IsFlatName(".hidden"));
    CHECK(!IsFlatName("trailing."));
    CHECK(!IsFlatName("a..b"));
    CHECK(!IsFlatName(".."));
    CHECK(!IsFlatName("dir/file.exe"));
    CHECK(!IsFlatName("dir\\file.exe"));
    CHECK(!IsFlatName("C:file.exe"));
    CHECK(!IsFlatName("file.exe:stream"));
    CHECK(!IsFlatName("a b.exe"));
    CHECK(!IsFlatName("a%2eb"));
    CHECK(!IsFlatName("na\xc3\xafve.exe"));
    CHECK(!IsFlatName(std::string(65, 'a')));
    CHECK(IsFlatName(std::string(64, 'a')));
    for (const char* device : {"con", "CON.txt", "nul.json", "Aux", "prn.md", "com1.exe", "LPT9.dxil", "conin$", "clock$"})
        CHECK(!IsFlatName(device));
    CHECK(IsFlatName("com10.exe"));
    CHECK(IsFlatName("console.exe"));
}

TEST("Addons: a package carries programs, shaders and text only")
{
    for (const char* name : {"rthelper.exe", "A.EXE", "a.dxil", "addon.json", "LICENSE.txt", "README.md"})
        CHECK(IsPackageFileName(name));
    for (const char* name : {"a.dll", "a.bat", "a.cmd", "a.ps1", "a.vbs", "a.lnk", "a.scr", "a.com", "a.js", "a",
                             "a.exe.", "a.exe ", "a.zip", ".exe", "a.exe/b"})
        CHECK(!IsPackageFileName(name));
}

TEST("Addons: a package's zip name, and an entry's name as written by other tools")
{
    CHECK(IsPackageZipName("T6iris-addon-rt-1.0.0.zip"));
    CHECK(!IsPackageZipName("rt.exe"));
    CHECK(!IsPackageZipName("../rt.zip"));
    CHECK(!IsPackageZipName("a/b.zip"));
    CHECK(NormalizeEntryName("rthelper.exe") == "rthelper.exe");
    CHECK(NormalizeEntryName("./rthelper.exe") == "rthelper.exe");
    CHECK(NormalizeEntryName("rt\\rthelper.exe") == "rt/rthelper.exe");
    CHECK(NormalizeEntryName(".\\rthelper.exe") == "rthelper.exe");
}

// ---- versions ----

TEST("Addons: versions are read whole, and compared")
{
    CHECK(ParseVersion("1.0.0").has_value());
    CHECK(ParseVersion("1.4").has_value());
    CHECK(!ParseVersion("").has_value());
    CHECK(!ParseVersion("1").has_value());
    CHECK(!ParseVersion("v1.0.0").has_value());
    CHECK(!ParseVersion("1.0.0-beta").has_value());
    CHECK(!ParseVersion("1.0.0.").has_value());
    CHECK(!ParseVersion(".1.0").has_value());
    CHECK(!ParseVersion("1..0").has_value());
    CHECK(!ParseVersion("rt 1.0.0").has_value());
    CHECK(ParseVersion("1.0.0.1").has_value());
    CHECK(!ParseVersion("1.0.0.0.0").has_value());
    CHECK(IsNewerThan("1.0.1", "1.0.0"));
    CHECK(IsNewerThan("1.10.0", "1.9.9"));
    CHECK(!IsNewerThan("1.0.0", "1.0.0"));
    CHECK(!IsNewerThan("0.9.0", "1.0.0"));
    CHECK(!IsNewerThan("garbage", "1.0.0"));
    CHECK(!IsNewerThan("1.0.1", "garbage"));
}

TEST("Addons: what fits this plugin")
{
    CHECK(!CheckFits(2, 2, "1.4.3", "1.4.3").has_value());
    CHECK(!CheckFits(2, 2, "", "1.4.3").has_value());
    CHECK(!CheckFits(2, 2, "1.4.0", "1.4.3").has_value());
    CHECK(CheckFits(2, 2, "1.5.0", "1.4.3").has_value());
    CHECK(CheckFits(2, 3, "", "1.4.3").has_value());
    CHECK(CheckFits(2, 1, "", "1.4.3").has_value());
    CHECK(CheckFits(2, 3, "", "1.4.3")->find("update T6iris") != std::string::npos);
    CHECK(CheckFits(2, 1, "", "1.4.3")->find("newer package") != std::string::npos);
    CHECK(CheckFits(2, 2, "garbage", "1.4.3").has_value());
}

// ---- the manifest ----

TEST("Addons: a good manifest reads")
{
    const auto files = TwoFiles();
    const auto parsed = ParseManifest(ManifestText(files));
    CHECK(parsed.value.has_value());
    if (!parsed.value)
        return;
    CHECK(parsed.value->id == "rt");
    CHECK(parsed.value->name == "Ray Tracing");
    CHECK(parsed.value->version == "1.0.0");
    CHECK(parsed.value->protocol == 2);
    CHECK(parsed.value->minPlugin == "1.4.3");
    CHECK(parsed.value->files.size() == 2);
    CHECK(parsed.value->files[0].name == "rthelper.exe");
    CHECK(parsed.value->files[0].size == 5000);
    CHECK(parsed.value->files[0].sha256 == Sha256Hex(files[0].data));
}

TEST("Addons: a manifest saved with a byte order mark reads (PowerShell's Out-File does that)")
{
    const auto text = std::string("\xEF\xBB\xBF") + ManifestText(TwoFiles());
    CHECK(ParseManifest(text).value.has_value());
}

TEST("Addons: a manifest that is wrong is refused, with a reason")
{
    const auto files = TwoFiles();
    const auto good = nlohmann::json::parse(ManifestText(files));
    const auto refused = [&](const std::function<void(nlohmann::json&)>& change) {
        auto json = good;
        change(json);
        const auto parsed = ParseManifest(json.dump());
        return !parsed.value.has_value() && !parsed.error.empty();
    };
    CHECK(!ParseManifest("").value.has_value());
    CHECK(!ParseManifest("not json").value.has_value());
    CHECK(!ParseManifest("[]").value.has_value());
    CHECK(!ParseManifest("{").value.has_value());
    CHECK(refused([](auto& j) { j["schema"] = 2; }));
    CHECK(refused([](auto& j) { j.erase("schema"); }));
    CHECK(refused([](auto& j) { j["schema"] = "1"; }));
    CHECK(refused([](auto& j) { j["id"] = "../x"; }));
    CHECK(refused([](auto& j) { j["id"] = "RT"; }));
    CHECK(refused([](auto& j) { j.erase("id"); }));
    CHECK(refused([](auto& j) { j["name"] = ""; }));
    CHECK(refused([](auto& j) { j["name"] = "line\nbreak"; }));
    CHECK(refused([](auto& j) { j["name"] = std::string(61, 'x'); }));
    CHECK(refused([](auto& j) { j["version"] = "v1"; }));
    CHECK(refused([](auto& j) { j["version"] = 1; }));
    CHECK(refused([](auto& j) { j["minPlugin"] = "newest"; }));
    CHECK(refused([](auto& j) { j["protocol"] = 0; }));
    CHECK(refused([](auto& j) { j["protocol"] = -1; }));
    CHECK(refused([](auto& j) { j["protocol"] = "2"; }));
    CHECK(refused([](auto& j) { j["protocol"] = 100000; }));
    CHECK(refused([](auto& j) { j.erase("files"); }));
    CHECK(refused([](auto& j) { j["files"] = nlohmann::json::array(); }));
    CHECK(refused([](auto& j) { j["files"] = "rthelper.exe"; }));
    CHECK(refused([](auto& j) { j["files"][0] = "rthelper.exe"; }));
    CHECK(refused([](auto& j) { j["files"][0]["name"] = "../rthelper.exe"; }));
    CHECK(refused([](auto& j) { j["files"][0]["name"] = "C:\\Windows\\x.exe"; }));
    CHECK(refused([](auto& j) { j["files"][0]["name"] = "rthelper.dll"; }));
    CHECK(refused([](auto& j) { j["files"][0]["name"] = "addon.json"; }));
    CHECK(refused([](auto& j) { j["files"][0]["name"] = "ADDON.JSON"; }));
    CHECK(refused([](auto& j) { j["files"][1]["name"] = "RTHELPER.EXE"; }));  // twice, but for the case
    CHECK(refused([](auto& j) { j["files"][0]["sha256"] = "abc"; }));
    CHECK(refused([](auto& j) { j["files"][0]["sha256"] = std::string(64, 'G'); }));
    CHECK(refused([](auto& j) { j["files"][0].erase("sha256"); }));
    CHECK(refused([](auto& j) { j["files"][0]["size"] = -1; }));
    CHECK(refused([](auto& j) { j["files"][0]["size"] = "5000"; }));
    CHECK(refused([](auto& j) { j["files"][0].erase("size"); }));
    CHECK(refused([](auto& j) { j["files"][0]["size"] = MAX_FILE_BYTES + 1; }));
    CHECK(refused([](auto& j) {
        j["files"][0]["size"] = MAX_FILE_BYTES;
        j["files"][1]["size"] = MAX_FILE_BYTES;  // 64 MB together
    }));
    CHECK(refused([](auto& j) {
        j["files"] = nlohmann::json::array();
        for (int i = 0; i <= static_cast<int>(MAX_PACKAGE_FILES); ++i)
            j["files"].push_back({{"name", "f" + std::to_string(i) + ".dxil"}, {"size", 1}, {"sha256", GOOD_SUM}});
    }));
    CHECK(!refused([](auto& j) {
        j["files"] = nlohmann::json::array();
        for (int i = 0; i < static_cast<int>(MAX_PACKAGE_FILES); ++i)
            j["files"].push_back({{"name", "f" + std::to_string(i) + ".dxil"}, {"size", 1}, {"sha256", GOOD_SUM}});
    }));
    CHECK(!refused([](auto& j) { j.erase("minPlugin"); }));
    CHECK(!refused([](auto&) {}));
}

// ---- the entries and what is unpacked ----

TEST("Addons: the entries of a package are checked against its manifest")
{
    const auto files = TwoFiles();
    const auto manifest = *ParseManifest(ManifestText(files)).value;
    const auto entries = [&](std::vector<Entry> list) { return list; };
    const std::vector<Entry> good = {{"addon.json", 400}, {"rthelper.exe", 5000}, {"pt_trace.dxil", 300}};
    CHECK(!CheckEntries(manifest, good).has_value());
    // in another order, and in another case
    CHECK(!CheckEntries(manifest, entries({{"pt_trace.dxil", 300}, {"ADDON.JSON", 1}, {"RtHelper.exe", 5000}})).has_value());
    CHECK(CheckEntries(manifest, entries({{"rthelper.exe", 5000}, {"pt_trace.dxil", 300}})).has_value());                    // no manifest
    CHECK(CheckEntries(manifest, entries({{"addon.json", 1}, {"addon.json", 1}, {"rthelper.exe", 5000}, {"pt_trace.dxil", 300}})).has_value());
    CHECK(CheckEntries(manifest, entries({{"addon.json", 1}, {"rthelper.exe", 5000}})).has_value());                          // one missing
    CHECK(CheckEntries(manifest, entries({{"addon.json", 1}, {"rthelper.exe", 5000}, {"pt_trace.dxil", 300}, {"extra.dxil", 1}})).has_value());
    CHECK(CheckEntries(manifest, entries({{"addon.json", 1}, {"rthelper.exe", 5000}, {"RTHELPER.EXE", 5000}, {"pt_trace.dxil", 300}})).has_value());
    CHECK(CheckEntries(manifest, entries({{"addon.json", 1}, {"rthelper.exe", 5001}, {"pt_trace.dxil", 300}})).has_value());    // size
    CHECK(CheckEntries(manifest, entries({{"addon.json", 1}, {"rt/rthelper.exe", 5000}, {"pt_trace.dxil", 300}})).has_value());
    CHECK(CheckEntries(manifest, entries({{"addon.json", 1}, {"rthelper.exe", 5000}, {"pt_trace.dxil", 300}, {"../evil.exe", 1}})).has_value());
    CHECK(CheckEntries(manifest, entries({{"addon.json", 1}, {"rthelper.exe", 5000}, {"pt_trace.dxil", 300}, {"x.dll", 1}})).has_value());
}

TEST("Addons: what is unpacked is checked against the manifest's size and SHA-256")
{
    const PackageFile file{"a.dxil", 1000, "1e9bc38cbf860b9ec31918b065f9b52476c549a782e0e7990bed8ce3868d2371"};
    auto data = Pattern(1000);
    CHECK(!CheckContent(file, data).has_value());
    data[500] ^= 1;
    CHECK(CheckContent(file, data).has_value());
    CHECK(CheckContent(file, Pattern(999)).has_value());
    CHECK(CheckContent(file, Pattern(1001)).has_value());
}

// ---- the list of addons ----

namespace
{
    // (the entries are given as a list: a one-element braced json is the element itself, not an array of it)
    std::string CatalogText(const std::vector<nlohmann::json>& addons)
    {
        auto list = nlohmann::json::array();
        for (const auto& addon : addons)
            list.push_back(addon);
        nlohmann::json json = {{"schema", 1}, {"addons", list}};
        return json.dump();
    }

    nlohmann::json GoodEntry()
    {
        return {{"id", "rt"}, {"name", "Ray Tracing"}, {"version", "1.0.0"}, {"protocol", 2}, {"minPlugin", "1.4.3"},
                {"summary", "Path-traced lighting."}, {"url", "T6iris-addon-rt-1.0.0.zip"}, {"size", 3000000},
                {"sha256", GOOD_SUM}};
    }
}  // namespace

TEST("Addons: a good list reads")
{
    const auto parsed = ParseCatalog(CatalogText({GoodEntry()}));
    CHECK(parsed.value.has_value());
    if (!parsed.value || parsed.value->size() != 1)
        return;
    const auto& entry = parsed.value->front();
    CHECK(entry.id == "rt");
    CHECK(entry.name == "Ray Tracing");
    CHECK(entry.version == "1.0.0");
    CHECK(entry.protocol == 2);
    CHECK(entry.minPlugin == "1.4.3");
    CHECK(entry.summary == "Path-traced lighting.");
    CHECK(entry.url == "T6iris-addon-rt-1.0.0.zip");
    CHECK(entry.size == 3000000);
    CHECK(entry.sha256 == GOOD_SUM);
}

TEST("Addons: a list that is no list is refused, and an entry that is wrong is left out")
{
    CHECK(!ParseCatalog("").value.has_value());
    CHECK(!ParseCatalog("<html>404</html>").value.has_value());
    CHECK(!ParseCatalog("[]").value.has_value());
    CHECK(!ParseCatalog(R"({"schema":2,"addons":[]})").value.has_value());
    CHECK(!ParseCatalog(R"({"schema":1})").value.has_value());
    CHECK(!ParseCatalog(R"({"schema":1,"addons":{}})").value.has_value());
    CHECK(ParseCatalog(R"({"schema":1,"addons":[]})").value->empty());

    const auto left = [&](const std::function<void(nlohmann::json&)>& change) {
        auto entry = GoodEntry();
        change(entry);
        return ParseCatalog(CatalogText({entry, GoodEntry()})).value->size();  // (the second one stays)
    };
    CHECK(left([](auto&) {}) == 2);
    CHECK(left([](auto& e) { e["id"] = "../x"; }) == 1);
    CHECK(left([](auto& e) { e.erase("name"); }) == 1);
    CHECK(left([](auto& e) { e["version"] = "latest"; }) == 1);
    CHECK(left([](auto& e) { e["protocol"] = 0; }) == 1);
    CHECK(left([](auto& e) { e["size"] = 0; }) == 1);
    CHECK(left([](auto& e) { e["size"] = MAX_PACKAGE_BYTES + 1; }) == 1);
    CHECK(left([](auto& e) { e["sha256"] = "nope"; }) == 1);
    CHECK(left([](auto& e) { e["url"] = ""; }) == 1);
    CHECK(left([](auto& e) { e["url"] = std::string(301, 'a'); }) == 1);
    CHECK(left([](auto& e) { e["minPlugin"] = "x"; }) == 1);
    CHECK(left([](auto& e) { e.erase("minPlugin"); }) == 2);
    CHECK(left([](auto& e) { e.erase("summary"); }) == 2);
    CHECK(left([](auto& e) { e["summary"] = "two\nlines"; }) == 2);  // (kept, without its summary)
    CHECK(ParseCatalog(CatalogText({GoodEntry(), 5, "x", nullptr, nlohmann::json::array()})).value->size() == 1);
    auto odd = GoodEntry();
    odd["summary"] = "two\nlines";
    CHECK(ParseCatalog(CatalogText({odd})).value->front().summary.empty());
}

// ---- addresses ----

TEST("Addons: where the list is kept")
{
    CHECK(CatalogUrl("Censoreeddd/T6Iris") == "https://github.com/Censoreeddd/T6Iris/releases/download/addons/addons.json");
}

TEST("Addons: an https address is read, and anything else isn't")
{
    const auto url = ParseHttpsUrl("https://github.com/a/b/releases/download/addons/x.zip?x=1");
    CHECK(url.has_value());
    CHECK(url->host == "github.com");
    CHECK(url->path == "/a/b/releases/download/addons/x.zip?x=1");
    CHECK(ParseHttpsUrl("https://GitHub.com:443/a")->host == "github.com");
    for (const char* bad : {"http://github.com/a", "ftp://github.com/a", "github.com/a", "https://", "https:///a",
                            "https://github.com", "https://user@github.com/a", "https://github.com:8443/a",
                            "https://github.com:443@evil.com/a", "https://git hub.com/a", "https://github.com/a b",
                            "https://github.com/a\\b", "https://github.com/a#frag", "https://.github.com/a",
                            "https://github.com./a", "https://git..hub.com/a", "https://[::1]/a", "https://127.0.0.1:80/a",
                            "https://github.com/\x01", "https://githu\xc3\xa9.com/a"})
        CHECK(!ParseHttpsUrl(bad).has_value());
    CHECK(!ParseHttpsUrl("https://github.com/" + std::string(MAX_URL_CHARS, 'a')).has_value());
    CHECK(ParseHttpsUrl("https://github.com/" + std::string(MAX_URL_CHARS - 20, 'a')).has_value());
}

TEST("Addons: GitHub's signed address for a release's file is read")
{
    // what github.com sends a download on to: another host, a long signed query with a token in it
    const std::string signedUrl =
        "https://release-assets.githubusercontent.com/github-production-release-asset/123456789/"
        "0a1b2c3d-4e5f-6071-8293-a4b5c6d7e8f9?sp=r&sv=2018-11-09&sr=b&spr=https&se=2026-12-15T07%3A12%3A33Z"
        "&rscd=attachment%3B+filename%3DT6iris-addon-rt-1.0.0.zip&rsct=application%2Foctet-stream"
        "&skoid=96c2d410-5711-43a1-aedd-ab1947aa7ab0&sktid=398a6654-997b-47e9-b12b-9515b896b4de"
        "&skt=2026-12-15T06%3A12%3A00Z&ske=2026-12-15T07%3A12%3A33Z&sks=b&skv=2018-11-09"
        "&sig=Xk3%2Bq0%2FsmVv%2B7yYI1e6l8lM9Z0vJg0QxwFZc1Gk7bT8%3D"
        "&jwt=" + std::string(900, 'e') + ".eyJpc3MiOiJnaXRodWIuY29tIn0.c2ln"
        "&response-content-disposition=attachment%3B%20filename%3DT6iris-addon-rt-1.0.0.zip"
        "&response-content-type=application%2Foctet-stream";
    CHECK(signedUrl.size() > 1200);
    const auto url = ParseHttpsUrl(signedUrl);
    CHECK(url.has_value());
    CHECK(url->host == "release-assets.githubusercontent.com");
    CHECK(IsAllowedHost(url->host));
    CHECK(url->path.starts_with("/github-production-release-asset/123456789/"));
}

TEST("Addons: a download may come from GitHub and where it keeps its releases' files")
{
    CHECK(IsAllowedHost("github.com"));
    CHECK(IsAllowedHost("GitHub.com"));
    CHECK(IsAllowedHost("objects.githubusercontent.com"));
    CHECK(IsAllowedHost("release-assets.githubusercontent.com"));
    CHECK(!IsAllowedHost("githubusercontent.com"));
    CHECK(!IsAllowedHost("evilgithub.com"));
    CHECK(!IsAllowedHost("github.com.evil.com"));
    CHECK(!IsAllowedHost("evil.com/github.com"));
    CHECK(!IsAllowedHost("xgithubusercontent.com"));
    CHECK(!IsAllowedHost("api.github.com.evil.io"));
    CHECK(!IsAllowedHost("raw.githubusercontent.com.evil.io"));
    CHECK(!IsAllowedHost(""));
}

TEST("Addons: a package's address, from the list's own and what the list says")
{
    const std::string list = "https://github.com/Censoreeddd/T6Iris/releases/download/addons/addons.json";
    CHECK(ResolvePackageUrl(list, "T6iris-addon-rt-1.0.0.zip") ==
          "https://github.com/Censoreeddd/T6Iris/releases/download/addons/T6iris-addon-rt-1.0.0.zip");
    CHECK(ResolvePackageUrl(list, "https://github.com/Other/Repo/releases/download/v1/x.zip") ==
          "https://github.com/Other/Repo/releases/download/v1/x.zip");
    CHECK(ResolvePackageUrl(list, "https://objects.githubusercontent.com/x/y.zip").has_value());
    for (const char* bad : {"http://github.com/a/b.zip", "https://evil.com/x.zip", "https://github.com.evil.com/x.zip",
                            "../x.zip", "sub/x.zip", "x.exe", "x", "..", ".", "C:x.zip", "file:///C:/x.zip",
                            "//evil.com/x.zip", "\\\\evil\\share\\x.zip", "https://evil.com\\@github.com/x.zip", ""})
        CHECK(!ResolvePackageUrl(list, bad).has_value());
    // the list itself has to be from an allowed host
    CHECK(!ResolvePackageUrl("https://evil.com/addons.json", "x.zip").has_value());
    CHECK(!ResolvePackageUrl("http://github.com/addons.json", "x.zip").has_value());
}

// ---- what is kept ----

TEST("Addons: the settings are kept and read back")
{
    Settings settings;
    settings.enabled = {"rt", "other"};
    settings.repository = "Someone/Their-Repo";
    const auto back = ParseSettings(SettingsToJson(settings));
    CHECK(back.enabled == settings.enabled);
    CHECK(back.repository == settings.repository);
    CHECK(ParseSettings("").enabled.empty());
    CHECK(ParseSettings("garbage").enabled.empty());
    CHECK(ParseSettings("[1,2]").enabled.empty());
    CHECK(ParseSettings(R"({"enabled":"rt"})").enabled.empty());
    // an id that isn't one is dropped, a repeated one is kept once, a repository that isn't one is dropped
    const auto odd = ParseSettings(R"({"enabled":["rt","../x",5,"rt","a b","ok"],"repository":"not a repo"})");
    CHECK((odd.enabled == std::vector<std::string>{"rt", "ok"}));
    CHECK(odd.repository.empty());
    CHECK(ParseSettings(R"({"repository":"a/b/c"})").repository.empty());
    CHECK(ParseSettings(std::string("\xEF\xBB\xBF") + R"({"enabled":["rt"]})").enabled.size() == 1);
    CHECK(SettingsToJson(Settings{}).find("repository") == std::string::npos);
}

TEST("Addons: sizes for people")
{
    CHECK(FormatBytes(0) == "0 bytes");
    CHECK(FormatBytes(1023) == "1023 bytes");
    CHECK(FormatBytes(1024) == "1 KB");
    CHECK(FormatBytes(412 * 1024) == "412 KB");
    CHECK(FormatBytes(3 * 1024 * 1024 + 104858) == "3.1 MB");
}

// ---- a package, as a zip ----

TEST("Addons: a good package opens and unpacks, stored or compressed")
{
    for (const mz_uint level : {mz_uint{0}, mz_uint{1}, mz_uint{9}})
    {
        const auto zip = GoodZip(level);
        auto opened = Package::Open(zip);
        CHECK(opened.value.has_value());
        if (!opened.value)
            continue;
        const auto& manifest = (*opened.value)->GetManifest();
        CHECK(manifest.id == "rt");
        CHECK(manifest.files.size() == 2);
        std::vector<std::string> unpacked;
        CHECK(!Unpack(zip, &unpacked).has_value());
        CHECK((unpacked == std::vector<std::string>{"rthelper.exe:5000", "pt_trace.dxil:300"}));
    }
}

TEST("Addons: a package whose zip was written by PowerShell (backslashes, ./) opens")
{
    auto files = TwoFiles();
    std::vector<Item> items = {{".\\addon.json", {}}, {"./rthelper.exe", files[0].data}, {".\\pt_trace.dxil", files[1].data}};
    const auto text = ManifestText(files);
    items[0].data.assign(text.begin(), text.end());
    CHECK(!Unpack(MakeZip(items)).has_value());
}

TEST("Addons: a package may hold empty files")
{
    std::vector<Item> files = {{"empty.txt", {}}, {"a.dxil", Pattern(10)}};
    std::vector<Item> items = {ManifestItem(files), files[0], files[1]};
    std::vector<std::string> unpacked;
    CHECK(!Unpack(MakeZip(items), &unpacked).has_value());
    CHECK((unpacked == std::vector<std::string>{"empty.txt:0", "a.dxil:10"}));
}

TEST("Addons: what isn't a package is refused")
{
    CHECK(Unpack({}).has_value());
    CHECK(Unpack(std::vector<std::uint8_t>(100, 0)).has_value());
    CHECK(Unpack(Pattern(5000)).has_value());
    auto truncated = GoodZip();
    truncated.resize(truncated.size() / 2);
    CHECK(Unpack(truncated).has_value());
    auto shortened = GoodZip();
    shortened.resize(shortened.size() - 5);
    CHECK(Unpack(shortened).has_value());
    // a zip with nothing in it
    CHECK(Unpack(MakeZip({})).has_value());
    // not a zip, but a text with PK in it
    const std::string text = "PK\x03\x04 this is a letter";
    CHECK(Unpack(std::vector<std::uint8_t>(text.begin(), text.end())).has_value());
}

TEST("Addons: a package of any size above the most is refused before it is read")
{
    const auto big = std::vector<std::uint8_t>(MAX_PACKAGE_BYTES + 1, 0x50);
    const auto opened = Package::Open(big);
    CHECK(!opened.value.has_value());
    CHECK(opened.error.find("more than a package may be") != std::string::npos);
}

TEST("Addons: a package without a manifest, or with two, is refused")
{
    auto files = TwoFiles();
    CHECK(Unpack(MakeZip(files)).has_value());
    CHECK(Unpack(MakeZip({files[0], files[1], ManifestItem(files), ManifestItem(files)})).has_value());
    // a manifest of the wrong case is still the manifest
    auto upper = ManifestItem(files);
    upper.name = "ADDON.JSON";
    CHECK(!Unpack(MakeZip({upper, files[0], files[1]})).has_value());
    // an empty one, a huge one, one that isn't JSON
    CHECK(Unpack(MakeZip({{"addon.json", {}}, files[0], files[1]})).has_value());
    CHECK(Unpack(MakeZip({{"addon.json", std::vector<std::uint8_t>(MAX_MANIFEST_BYTES + 1, ' ')}, files[0], files[1]})).has_value());
    CHECK(Unpack(MakeZip({{"addon.json", Pattern(300)}, files[0], files[1]})).has_value());
}

TEST("Addons: a package with a file that is not in its list, or missing, is refused")
{
    auto files = TwoFiles();
    auto manifest = ManifestItem(files);
    CHECK(Unpack(MakeZip({manifest, files[0]})).has_value());                                  // one missing
    CHECK(Unpack(MakeZip({manifest, files[0], files[1], {"extra.dxil", Pattern(5)}})).has_value());
    CHECK(Unpack(MakeZip({manifest, files[0], files[1], {"payload.dll", Pattern(5)}})).has_value());
    CHECK(Unpack(MakeZip({manifest, files[0], files[1], files[1]})).has_value());           // twice
    CHECK(Unpack(MakeZip({manifest, files[0], {"PT_TRACE.DXIL", files[1].data}, files[1]})).has_value());
}

TEST("Addons: a package whose names climb out of its folder, or hide a stream or a drive, is refused")
{
    const std::vector<std::string> names = {"../rthelper.exe", "..\\rthelper.exe", "sub/rthelper.exe", "sub\\rthelper.exe",
                                            "C:rthelper.exe", "C:\\rthelper.exe", "rthelper.exe:evil", ".rthelper.exe",
                                            "rthelper.exe.", "rt helper.exe", "CON", "nul.exe", "rthelper.exe\\..\\..\\x.exe",
                                            "%2e%2e/x.exe", "\\\\server\\share\\x.exe", "rthelper.exe ", "x/../rthelper.exe"};
    for (const auto& name : names)
    {
        // the manifest lists the file under the name it has in the zip, so only the name itself can be what stops it
        std::vector<Item> files = {{name, Pattern(100)}};
        nlohmann::json json = {{"schema", 1}, {"id", "rt"}, {"name", "Ray Tracing"}, {"version", "1.0.0"}, {"protocol", 2},
                               {"files", {{{"name", name}, {"size", 100}, {"sha256", Sha256Hex(files[0].data)}}}}};
        const auto text = json.dump();
        const std::vector<Item> items = {{"addon.json", {text.begin(), text.end()}}, files[0]};
        CHECK(Unpack(MakeZip(items)).has_value());
        // and the manifest naming a safe file, the zip holding the other
        const std::vector<Item> swapped = {ManifestItem({{"rthelper.exe", Pattern(100)}}), files[0]};
        CHECK(Unpack(MakeZip(swapped)).has_value());
    }
}

TEST("Addons: a package with a leading slash in a name is refused")
{
    // (miniz's writer won't write such a name, so it is written as another and changed in both headers of the zip)
    nlohmann::json json = {{"schema", 1}, {"id", "rt"}, {"name", "Ray Tracing"}, {"version", "1.0.0"}, {"protocol", 2},
                           {"files", {{{"name", "/abs.exe"}, {"size", 100}, {"sha256", Sha256Hex(Pattern(100))}}}}};
    const auto text = json.dump();
    auto zip = MakeZip({{"addon.json", {text.begin(), text.end()}}, {"xabs.exe", Pattern(100)}}, 0);
    std::size_t changed = 0;
    for (std::size_t at = Find(zip, "xabs.exe"); at < zip.size(); at = Find(zip, "xabs.exe", at + 1))
    {
        zip[at] = '/';
        ++changed;
    }
    CHECK(changed == 2);
    CHECK(Unpack(zip).has_value());
}

TEST("Addons: a package with a folder in it is refused")
{
    auto files = TwoFiles();
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof(zip));
    CHECK(mz_zip_writer_init_heap(&zip, 0, 0));
    const auto manifest = ManifestItem(files);
    CHECK(mz_zip_writer_add_mem(&zip, "addon.json", manifest.data.data(), manifest.data.size(), 1));
    CHECK(mz_zip_writer_add_mem(&zip, "sub/", nullptr, 0, 0));
    for (const auto& file : files)
        CHECK(mz_zip_writer_add_mem(&zip, file.name.c_str(), file.data.data(), file.data.size(), 1));
    void* buffer = nullptr;
    std::size_t size = 0;
    CHECK(mz_zip_writer_finalize_heap_archive(&zip, &buffer, &size));
    std::vector<std::uint8_t> bytes(static_cast<std::uint8_t*>(buffer), static_cast<std::uint8_t*>(buffer) + size);
    mz_zip_writer_end(&zip);
    mz_free(buffer);
    const auto why = Unpack(bytes);
    CHECK(why.has_value());
    CHECK(why.value_or("").find("folder") != std::string::npos);
}

TEST("Addons: a file that isn't the one the manifest describes is refused when it is unpacked")
{
    auto files = TwoFiles();
    const auto manifest = ManifestItem(files);
    // the same size, another byte
    auto changed = files;
    changed[0].data[100] ^= 0x55;
    const auto why = Unpack(MakeZip({manifest, changed[0], changed[1]}));
    CHECK(why.has_value());
    CHECK(why.value_or("").find("SHA-256") != std::string::npos);
    // another size
    auto longer = files;
    longer[1].data.push_back(1);
    CHECK(Unpack(MakeZip({manifest, longer[0], longer[1]})).has_value());
    // a manifest with a sum that is no sum of the file
    auto text = std::string(manifest.data.begin(), manifest.data.end());
    const auto sum = Sha256Hex(files[0].data);
    text.replace(text.find(sum), sum.size(), std::string(64, '0'));
    CHECK(Unpack(MakeZip({{"addon.json", {text.begin(), text.end()}}, files[0], files[1]})).has_value());
}

TEST("Addons: a package that makes a sink stop is stopped, and the sink sees verified files only")
{
    const auto zip = GoodZip();
    auto opened = Package::Open(zip);
    CHECK(opened.value.has_value());
    if (!opened.value)
        return;
    int seen = 0;
    const auto stopped = (*opened.value)->Extract([&](const PackageFile& file, std::span<const std::uint8_t> data) -> std::optional<std::string> {
        CHECK(!CheckContent(file, data).has_value());
        return ++seen == 1 ? std::optional<std::string>("disk full") : std::nullopt;
    });
    CHECK(stopped == "disk full");
    CHECK(seen == 1);
}

TEST("Addons: a package with an encrypted entry is refused")
{
    auto zip = GoodZip();
    // every central directory header (PK 01 02) has the flags at 8: bit 0 is "encrypted"
    for (std::size_t at = Find(zip, std::string("PK\x01\x02", 4)); at < zip.size(); at = Find(zip, std::string("PK\x01\x02", 4), at + 1))
        zip[at + 8] |= 1;
    const auto why = Unpack(zip);
    CHECK(why.has_value());
}

TEST("Addons: a package that claims a size beyond the most is refused without unpacking anything")
{
    auto zip = GoodZip();
    const auto central = Find(zip, std::string("PK\x01\x02", 4));
    CHECK(central < zip.size());
    // the uncompressed size, at 24 of the central directory's header: 1 GB
    Put32(zip, central + 24, 1u << 30);
    const auto why = Unpack(zip);
    CHECK(why.has_value());
    CHECK(why.value_or("").find("too big") != std::string::npos);
}

TEST("Addons: a package that claims a smaller size than it has is refused, and writes nothing past it")
{
    // the manifest and the zip's headers say 300 bytes of a 1000-byte file
    const auto data = Pattern(1000);
    const std::vector<std::uint8_t> head(data.begin(), data.begin() + 300);
    nlohmann::json json = {{"schema", 1}, {"id", "rt"}, {"name", "Ray Tracing"}, {"version", "1.0.0"}, {"protocol", 2},
                           {"files", {{{"name", "a.dxil"}, {"size", 300}, {"sha256", Sha256Hex(head)}}}}};
    const auto text = json.dump();
    // compressed, so the size is only in the headers
    auto zip = MakeZip({{"addon.json", {text.begin(), text.end()}}, {"a.dxil", data}}, 9);
    std::size_t patched = 0;
    for (std::size_t at = Find(zip, std::string("PK\x01\x02", 4)); at < zip.size(); at = Find(zip, std::string("PK\x01\x02", 4), at + 1))
    {
        if (Find(zip, "a.dxil", at) == at + 46)
        {
            Put32(zip, at + 24, 300);
            ++patched;
        }
    }
    CHECK(patched == 1);
    CHECK(Unpack(zip).has_value());
}

TEST("Addons: a package of 64 files is as many as it may be")
{
    std::vector<Item> files;
    for (std::size_t i = 0; i < MAX_PACKAGE_FILES; ++i)
        files.push_back({"f" + std::to_string(i) + ".dxil", Pattern(10 + i)});
    std::vector<Item> items = {ManifestItem(files)};
    items.insert(items.end(), files.begin(), files.end());
    CHECK(!Unpack(MakeZip(items, 1)).has_value());
    files.push_back({"one-more.dxil", Pattern(5)});
    items = {ManifestItem(files)};
    items.insert(items.end(), files.begin(), files.end());
    CHECK(Unpack(MakeZip(items, 1)).has_value());
}
