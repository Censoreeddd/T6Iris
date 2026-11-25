#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/DemoSceneLogic.hpp"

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
}  // namespace

TEST("a film's layout is read by its trailer, and only for a file whose chunks end where it says the summary starts")
{
    const auto film = MakeFilm();
    const auto layout = DemoSceneLogic::ReadLayout(film);
    CHECK(layout && layout->summaryStart == 48 + 15 + 33 && layout->summaryEnd == layout->summaryStart + 20);
    CHECK(layout && layout->version == 13 && !layout->scene && !layout->foreign);
    CHECK(DemoSceneLogic::ReadLayout(MakeFilm(true)).has_value());
    CHECK(!DemoSceneLogic::ReadScene(film));

    // not one: cut short, a trailer that points elsewhere, anything else
    CHECK(!DemoSceneLogic::ReadLayout(std::span(film).first(film.size() - 3)));
    auto moved = film;
    moved[moved.size() - 8] = static_cast<std::uint8_t>(moved[moved.size() - 8] + 4);
    CHECK(!DemoSceneLogic::ReadLayout(moved));
    CHECK(!DemoSceneLogic::ReadLayout(std::vector<std::uint8_t>(500, 7)));
    CHECK(!DemoSceneLogic::ReadLayout(std::vector<std::uint8_t>(10, 0)));
}

TEST("a scene goes between a film's summary and its trailer: the game finds the same summary and plays the same chunks")
{
    const auto film = MakeFilm();
    const std::string json = R"({"actors":[{"name":"Actor 1"}],"demo":"tdm_mp_nightclub"})";
    const auto with = DemoSceneLogic::WithScene(film, json);
    CHECK(with.has_value());
    if (!with)
        return;
    const auto layout = DemoSceneLogic::ReadLayout(*with);
    CHECK(layout && layout->scene && !layout->foreign && layout->version == 13);
    // (all of it up to the summary's end as it was, the summary where the game and a walk of the chunks find it)
    CHECK(std::equal(film.begin(), film.end() - 8, with->begin()));
    CHECK(GameSummary(*with) == GameSummary(film) && LastWholeChunk(*with) == LastWholeChunk(film));
    CHECK(DemoSceneLogic::ReadScene(*with) == json);

    // another in its place, and none: the film as the game wrote it
    const std::string other = R"({"actors":[]})";
    const auto replaced = DemoSceneLogic::WithScene(*with, other);
    CHECK(replaced && DemoSceneLogic::ReadScene(*replaced) == other && GameSummary(*replaced) == GameSummary(film));
    CHECK(DemoSceneLogic::WithScene(*with, {}) == film);
    CHECK(DemoSceneLogic::WithScene(film, {}) == film);
}

TEST("a film with something else after its summary isn't touched, nor read as a scene")
{
    auto film = MakeFilm();
    // (four bytes after the summary, the trailer counting them)
    film.insert(film.end() - 8, {1, 2, 3, 4});
    const auto size = U32(film, film.size() - 8) + 4;
    std::memcpy(film.data() + film.size() - 8, &size, 4);
    const auto layout = DemoSceneLogic::ReadLayout(film);
    CHECK(layout && layout->foreign && !layout->scene);
    CHECK(!DemoSceneLogic::WithScene(film, "{}"));
    CHECK(!DemoSceneLogic::ReadScene(film));

    // a scene cut short reads as none
    const auto with = DemoSceneLogic::WithScene(MakeFilm(), std::string(300, 'a'));
    CHECK(with.has_value());
    if (!with)
        return;
    auto broken = *with;
    broken[broken.size() - 12] = static_cast<std::uint8_t>(~broken[broken.size() - 12]);
    CHECK(!DemoSceneLogic::ReadScene(broken));
}
