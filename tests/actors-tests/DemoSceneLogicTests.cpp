#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/DemoSceneLogic.hpp"
#include "Utilities/Deflate.hpp"

using namespace IWXMVM;

namespace
{
    std::uint32_t U32(std::span<const std::uint8_t> data, std::size_t at)
    {
        std::uint32_t value = 0;
        std::memcpy(&value, data.data() + at, 4);
        return value;
    }

    void Put(std::vector<std::uint8_t>& out, std::uint32_t value)
    {
        const auto bytes = reinterpret_cast<const std::uint8_t*>(&value);
        out.insert(out.end(), bytes, bytes + 4);
    }

    void PutChunk(std::vector<std::uint8_t>& out, std::size_t size, std::uint8_t fill)
    {
        Put(out, static_cast<std::uint32_t>(size));
        Put(out, static_cast<std::uint32_t>(size * 3));
        out.insert(out.end(), size, fill);
    }

    // a film as BO2 writes one: chunks, the summary last, then the trailer (the summary chunk's size, the version)
    std::vector<std::uint8_t> MakeFilm(bool zeroWords = false)
    {
        std::vector<std::uint8_t> film;
        PutChunk(film, 40, 1);
        PutChunk(film, 7, 2);
        if (zeroWords)
            Put(film, 0);
        PutChunk(film, 25, 3);
        const auto summary = film.size();
        PutChunk(film, 12, 9);
        Put(film, static_cast<std::uint32_t>(film.size() - summary));
        Put(film, 13);
        return film;
    }

    // where the game finds the summary: from the end, back 8 for the trailer and then the size it gives
    std::size_t GameSummary(std::span<const std::uint8_t> film)
    {
        return film.size() - 8 - U32(film, film.size() - 8);
    }

    // where a walk of the chunks from the start ends: the last whole chunk
    std::size_t LastWholeChunk(std::span<const std::uint8_t> film)
    {
        std::size_t offset = 0, last = 0;
        while (offset + 8 <= film.size())
        {
            const auto chunk = U32(film, offset);
            if (chunk == 0 || offset + 8 + chunk > film.size())
                break;
            last = offset;
            offset += 8 + chunk;
        }
        return last;
    }

    // a part as a build before the parts were (version 1): the scene's JSON alone
    std::vector<std::uint8_t> WithOldScene(const std::vector<std::uint8_t>& film, std::string_view json,
                                           std::uint32_t version = 1)
    {
        const auto summaryEnd = film.size() - 8;
        std::vector<std::uint8_t> out(film.begin(), film.begin() + static_cast<std::ptrdiff_t>(summaryEnd));
        const auto summaryStart = film.size() - 8 - U32(film, film.size() - 8);
        const auto zlib = Deflate::Zlib(std::span(reinterpret_cast<const std::uint8_t*>(json.data()), json.size()));
        for (const auto c : std::string_view("T6IRISSC"))
            out.push_back(static_cast<std::uint8_t>(c));
        Put(out, version);
        Put(out, static_cast<std::uint32_t>(json.size()));
        Put(out, static_cast<std::uint32_t>(zlib.size()));
        out.insert(out.end(), zlib.begin(), zlib.end());
        Put(out, static_cast<std::uint32_t>(out.size() - summaryStart));
        Put(out, 13);
        return out;
    }
}  // namespace

TEST("a film's layout is read by its trailer, and only for a file whose chunks end where it says the summary starts")
{
    const auto film = MakeFilm();
    const auto layout = DemoSceneLogic::ReadLayout(film);
    CHECK(layout && layout->summaryStart == 48 + 15 + 33 && layout->summaryEnd == layout->summaryStart + 20);
    CHECK(layout && layout->version == 13 && !layout->carries && !layout->foreign);
    CHECK(DemoSceneLogic::ReadLayout(MakeFilm(true)).has_value());
    CHECK(DemoSceneLogic::ReadParts(film).empty());

    // not one: cut short, a trailer that points elsewhere, anything else
    CHECK(!DemoSceneLogic::ReadLayout(std::span(film).first(film.size() - 3)));
    auto moved = film;
    moved[moved.size() - 8] = static_cast<std::uint8_t>(moved[moved.size() - 8] + 4);
    CHECK(!DemoSceneLogic::ReadLayout(moved));
    CHECK(!DemoSceneLogic::ReadLayout(std::vector<std::uint8_t>(500, 7)));
    CHECK(!DemoSceneLogic::ReadLayout(std::vector<std::uint8_t>(10, 0)));
}

TEST("parts go between a film's summary and its trailer: the game finds the same summary and plays the same chunks")
{
    const auto film = MakeFilm();
    const std::string json = R"({"actors":[{"name":"Actor 1"}],"demo":"tdm_mp_nightclub"})";
    const auto with = DemoSceneLogic::WithPart(film, DemoSceneLogic::SCENE, json);
    CHECK(with.has_value());
    if (!with)
        return;
    const auto layout = DemoSceneLogic::ReadLayout(*with);
    CHECK(layout && layout->carries && !layout->foreign && layout->version == 13);
    // (all of it up to the summary's end as it was, the summary where the game and a walk of the chunks find it)
    CHECK(std::equal(film.begin(), film.end() - 8, with->begin()));
    CHECK(GameSummary(*with) == GameSummary(film) && LastWholeChunk(*with) == LastWholeChunk(film));
    CHECK(DemoSceneLogic::ReadPart(*with, DemoSceneLogic::SCENE) == json);
    CHECK(!DemoSceneLogic::ReadPart(*with, DemoSceneLogic::KEYFRAMES));

    // another in its place, and none: the film as the game wrote it
    const std::string other = R"({"actors":[]})";
    const auto replaced = DemoSceneLogic::WithPart(*with, DemoSceneLogic::SCENE, other);
    CHECK(replaced && DemoSceneLogic::ReadPart(*replaced, DemoSceneLogic::SCENE) == other &&
          GameSummary(*replaced) == GameSummary(film));
    CHECK(DemoSceneLogic::WithPart(*with, DemoSceneLogic::SCENE, {}) == film);
    CHECK(DemoSceneLogic::WithPart(film, DemoSceneLogic::SCENE, {}) == film);
    CHECK(DemoSceneLogic::WithParts(*with, {}) == film);
}

TEST("a film carries its scene and its keys side by side, each put in or taken out without the other")
{
    const auto film = MakeFilm();
    const std::string scene = R"({"actors":[{"name":"Actor 1"}]})";
    // (a campath's keys, with what's hard to keep in a JSON string)
    const std::string keys = R"({"demo":"a \"quoted\" name\\","properties":[{"property":"CampathCamera"}]})";
    const auto both = DemoSceneLogic::WithPart(*DemoSceneLogic::WithPart(film, DemoSceneLogic::SCENE, scene),
                                               DemoSceneLogic::KEYFRAMES, keys);
    CHECK(both.has_value());
    if (!both)
        return;
    CHECK(DemoSceneLogic::ReadParts(*both).size() == 2);
    CHECK(DemoSceneLogic::ReadPart(*both, DemoSceneLogic::SCENE) == scene);
    CHECK(DemoSceneLogic::ReadPart(*both, DemoSceneLogic::KEYFRAMES) == keys);
    CHECK(GameSummary(*both) == GameSummary(film) && LastWholeChunk(*both) == LastWholeChunk(film));

    const auto keysOnly = DemoSceneLogic::WithPart(*both, DemoSceneLogic::SCENE, {});
    CHECK(keysOnly && !DemoSceneLogic::ReadPart(*keysOnly, DemoSceneLogic::SCENE) &&
          DemoSceneLogic::ReadPart(*keysOnly, DemoSceneLogic::KEYFRAMES) == keys);
    CHECK(keysOnly && DemoSceneLogic::WithPart(*keysOnly, DemoSceneLogic::KEYFRAMES, {}) == film);
    // (empty ones are none)
    CHECK(DemoSceneLogic::WithParts(film, {{"scene", ""}, {"keyframes", ""}}) == film);
}

TEST("a scene a build before the parts put in a film reads as its scene part, and stays as keys go in beside it")
{
    const auto film = MakeFilm();
    const std::string scene = R"({"actors":[{"name":"Actor 1"}]})";
    const auto old = WithOldScene(film, scene);
    const auto layout = DemoSceneLogic::ReadLayout(old);
    CHECK(layout && layout->carries && !layout->foreign);
    CHECK(DemoSceneLogic::ReadPart(old, DemoSceneLogic::SCENE) == scene);
    CHECK(DemoSceneLogic::ReadParts(old).size() == 1);

    const std::string keys = R"({"properties":[]})";
    const auto with = DemoSceneLogic::WithPart(old, DemoSceneLogic::KEYFRAMES, keys);
    CHECK(with && DemoSceneLogic::ReadPart(*with, DemoSceneLogic::SCENE) == scene &&
          DemoSceneLogic::ReadPart(*with, DemoSceneLogic::KEYFRAMES) == keys);
    CHECK(with && GameSummary(*with) == GameSummary(film));
    CHECK(DemoSceneLogic::WithPart(old, DemoSceneLogic::SCENE, {}) == film);
}

TEST("a film with something else after its summary isn't touched, nor read as parts")
{
    auto film = MakeFilm();
    // (four bytes after the summary, the trailer counting them)
    film.insert(film.end() - 8, {1, 2, 3, 4});
    const auto size = U32(film, film.size() - 8) + 4;
    std::memcpy(film.data() + film.size() - 8, &size, 4);
    const auto layout = DemoSceneLogic::ReadLayout(film);
    CHECK(layout && layout->foreign && !layout->carries);
    CHECK(!DemoSceneLogic::WithPart(film, DemoSceneLogic::SCENE, "{}"));
    CHECK(!DemoSceneLogic::WithParts(film, {}));
    CHECK(DemoSceneLogic::ReadParts(film).empty());

    // a later format of the parts is left to the build that knows it
    const auto later = WithOldScene(MakeFilm(), "{}", 3);
    const auto laterLayout = DemoSceneLogic::ReadLayout(later);
    CHECK(laterLayout && laterLayout->foreign && !laterLayout->carries);
    CHECK(!DemoSceneLogic::WithPart(later, DemoSceneLogic::KEYFRAMES, "{}"));

    // parts cut short read as none
    const auto with = DemoSceneLogic::WithPart(MakeFilm(), DemoSceneLogic::SCENE, std::string(300, 'a'));
    CHECK(with.has_value());
    if (!with)
        return;
    auto broken = *with;
    broken[broken.size() - 12] = static_cast<std::uint8_t>(~broken[broken.size() - 12]);
    CHECK(DemoSceneLogic::ReadParts(broken).empty());
}

TEST("a part's hash is its JSON's FNV-1a")
{
    CHECK(DemoSceneLogic::Hash("") == "cbf29ce484222325");
    CHECK(DemoSceneLogic::Hash("a") == "af63dc4c8601ec8c");
    CHECK(DemoSceneLogic::Hash("{\"a\":1}") != DemoSceneLogic::Hash("{\"a\":2}"));
}

TEST("what a demo's file carries is read where this PC has none of its own, or it's another PC's not read here before")
{
    using DemoSceneLogic::Carried;
    using DemoSceneLogic::Own;
    using DemoSceneLogic::ReadsCarried;
    const std::string self = "1111", other = "2222";
    const Carried theirs{.content = true, .by = other, .hash = "aaaa"};
    const Carried mine{.content = true, .by = self, .hash = "aaaa"};
    const Carried before{.content = true, .by = "", .hash = "aaaa"};  // (a build's before parts were marked)
    const Own none{.exists = true, .content = false};
    const Own keyed{.exists = true, .content = true};

    // no file of this PC's for the demo: the file's, whoever's (this PC's own put there too, its file gone)
    CHECK(ReadsCarried({}, theirs, self));
    CHECK(ReadsCarried({}, mine, self));
    CHECK(ReadsCarried({}, before, self));
    // one without any: another's, not this PC's own (it took them out)
    CHECK(ReadsCarried(none, theirs, self));
    CHECK(ReadsCarried(none, before, self));
    CHECK(!ReadsCarried(none, mine, self));
    // nothing carried (or none in it): this PC's
    CHECK(!ReadsCarried(keyed, {}, self));
    CHECK(!ReadsCarried({}, {.content = false, .by = other, .hash = "aaaa"}, self));
    // this PC put it there itself, or a build before the parts were marked did: this PC's
    CHECK(!ReadsCarried(keyed, mine, self));
    CHECK(!ReadsCarried(keyed, before, self));
    // another PC's: read here before (and maybe changed since) is this PC's, a later one of theirs is read
    CHECK(!ReadsCarried({.exists = true, .content = true, .carriedRead = "aaaa"}, theirs, self));
    CHECK(ReadsCarried({.exists = true, .content = true, .carriedRead = "bbbb"}, theirs, self));
    CHECK(ReadsCarried(keyed, theirs, self));
}
