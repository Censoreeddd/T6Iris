#include "StdInclude.hpp"
#include "Test.hpp"

#include "Components/FilmSummaryLogic.hpp"

using namespace IWXMVM;
using namespace IWXMVM::FilmSummaryLogic;

namespace
{
    // The summary of a real film (a team deathmatch on Raid, 67.5 s, ten players, the player's id blanked): client 0
    // killed 8, 3, 5, 9, 2, 6 and 3 again, and was killed by 5 at 48.95 s; the film has score events (type 8) and its
    // last-moments bookmark (type 10) among its bookmarks, and a dolly marker after them.
    const std::vector<std::uint8_t> RAID = {
        0x0D, 0x00, 0x00, 0x00, 0xC2, 0x01, 0x00, 0x00, 0x6E, 0x09, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x74, 0x64, 0x6D, 0x00, 0x6D, 0x70, 0x5F, 0x72, 0x61, 0x69, 0x64, 0x00, 0x00, 0x00, 0x00, 0x52,
        0x41, 0x49, 0x44, 0x00, 0x00, 0x54, 0x45, 0x41, 0x4D, 0x20, 0x44, 0x45, 0x41, 0x54, 0x48, 0x4D,
        0x41, 0x54, 0x43, 0x48, 0x00, 0x68, 0xC2, 0x15, 0x6B, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC2, 0x01, 0x00, 0x00, 0x6E, 0x09, 0x01, 0x00, 0x01,
        0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x96, 0x19, 0x00, 0x00, 0x6E,
        0x09, 0x01, 0x00, 0x02, 0x00, 0x02, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8A,
        0x1B, 0x00, 0x00, 0x6E, 0x09, 0x01, 0x00, 0x02, 0x00, 0x03, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x7E, 0x1D, 0x00, 0x00, 0x6E, 0x09, 0x01, 0x00, 0x02, 0x00, 0x04, 0x04, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x72, 0x1F, 0x00, 0x00, 0x6E, 0x09, 0x01, 0x00, 0x02,
        0x00, 0x05, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x66, 0x21, 0x00, 0x00, 0x6E,
        0x09, 0x01, 0x00, 0x02, 0x00, 0x06, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5A,
        0x23, 0x00, 0x00, 0x6E, 0x09, 0x01, 0x00, 0x02, 0x00, 0x07, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x4E, 0x25, 0x00, 0x00, 0x6E, 0x09, 0x01, 0x00, 0x02, 0x00, 0x08, 0x08, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x42, 0x27, 0x00, 0x00, 0x6E, 0x09, 0x01, 0x00, 0x02,
        0x00, 0x09, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x36, 0x29, 0x00, 0x00, 0x6E,
        0x09, 0x01, 0x00, 0x02, 0x00, 0x16, 0x00, 0x00, 0x00, 0x00, 0x12, 0x61, 0x00, 0x00, 0x08, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0xDA, 0x61, 0x00,
        0x00, 0x00, 0x00, 0xFF, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x08,
        0xC2, 0x65, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x05, 0x00, 0x3A, 0x6B, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0xEA, 0x6F, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x03, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x08, 0xA2, 0x7B, 0x00, 0x00, 0x00, 0x00, 0xFF,
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x9A, 0x8D, 0x00, 0x00,
        0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08,
        0x4A, 0x92, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x05, 0x00, 0xFC, 0x9E, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0xFC, 0x9E, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x03, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x08, 0xC4, 0x9F, 0x00, 0x00, 0x00, 0x00, 0xFF,
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x56, 0xA9, 0x00, 0x00,
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x56,
        0xA9, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x04, 0x08, 0x1E, 0xAA, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x04, 0x08, 0x06, 0xAE, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x03, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0xAA, 0xB4, 0x00, 0x00, 0x06, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x5A, 0xB9, 0x00, 0x00,
        0x00, 0x00, 0xFF, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0xEA,
        0xBA, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x36, 0xBF, 0x00, 0x00, 0x00, 0x05, 0x05, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x66,
        0x21, 0x00, 0x00, 0x00, 0x08, 0x68, 0xBF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x03, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x08, 0xFE, 0xBF, 0x00, 0x00, 0x05, 0x05, 0xFF, 0x03,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x0A, 0xD6, 0xCE, 0x00, 0x00, 0x01,
        0x00, 0xFF, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00,
        0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x50, 0x05, 0x45, 0x00, 0x80, 0x39, 0x45, 0x00, 0x40, 0x3E,
        0x44, 0x00, 0x00, 0x01,
    };

    // writes a summary as the game does: its numbers, strings and bools packed into bytes eight at a time
    class Writer
    {
    public:
        std::vector<std::uint8_t> bytes;

        void U8(std::uint32_t value)
        {
            bytes.push_back(static_cast<std::uint8_t>(value));
        }
        void U16(std::uint32_t value)
        {
            U8(value);
            U8(value >> 8);
        }
        void U32(std::uint32_t value)
        {
            U16(value);
            U16(value >> 16);
        }
        void U64(std::uint64_t value)
        {
            U32(static_cast<std::uint32_t>(value));
            U32(static_cast<std::uint32_t>(value >> 32));
        }
        void String(const std::string& value)
        {
            bytes.insert(bytes.end(), value.begin(), value.end());
            U8(0);
        }
        void Bool(bool value)
        {
            if ((bit & 7) == 0)
            {
                bit = bytes.size() * 8;
                bytes.push_back(0);
            }
            if (value)
                bytes[bit >> 3] |= static_cast<std::uint8_t>(1 << (bit & 7));
            ++bit;
        }

    private:
        std::size_t bit = 0;
    };

    struct PlayerSpec
    {
        std::uint8_t client;
        std::uint8_t team;
    };

    struct BookmarkSpec
    {
        std::uint8_t type;
        std::uint32_t time;
        std::uint8_t client1;
        std::uint8_t client2;
        std::uint32_t entity = 1023;
        std::uint16_t entityType = 0;
    };

    std::vector<std::uint8_t> MakeSummary(const std::vector<PlayerSpec>& players, const std::vector<BookmarkSpec>& marks,
                                          std::uint32_t version = VERSION, std::uint32_t start = 500,
                                          std::uint32_t end = 90500)
    {
        Writer w;
        w.U32(version);
        w.U32(start);
        w.U32(end);
        w.U32(0);
        w.String("tdm");
        w.String("mp_test");
        w.String("");
        w.String("");
        w.String("");
        w.String("TEST");
        w.Bool(false);
        w.String("TEAM DEATHMATCH");
        w.Bool(false);
        w.U32(1700000000);
        w.U32(static_cast<std::uint32_t>(players.size()));
        for (const auto& player : players)
        {
            w.U8(player.client);
            w.U8(player.client);
            w.U64(0);
            w.U32(start);
            w.U32(end);
            w.U8(player.team);
            w.U8(0);
        }
        w.U32(static_cast<std::uint32_t>(marks.size()));
        for (const auto& mark : marks)
        {
            w.U8(mark.type);
            w.U32(mark.time);
            w.U8(mark.client1);
            w.U8(mark.client2);
            w.U32(mark.entity);
            w.U16(mark.entityType);
            w.U8(0);
            w.U32(0);
            w.Bool(false);
            w.U8(0);
        }
        w.U32(0);  // no dolly markers
        return w.bytes;
    }

    std::optional<std::string> NoNames(std::int32_t)
    {
        return std::nullopt;
    }
}  // namespace

TEST("a real film's summary reads as the game reads it: when it runs, its players and its bookmarks")
{
    const auto summary = Read(RAID);
    CHECK(summary.has_value());
    if (!summary)
        return;

    CHECK(summary->start == 450);
    CHECK(summary->end == 67950);
    CHECK(summary->players.size() == 10);
    CHECK(summary->players[0].client == 0 && summary->players[0].team == 1);
    CHECK(summary->players[9].client == 9 && summary->players[9].team == 2);
    CHECK(summary->players[9].start == 10550 && summary->players[9].end == 67950);
    CHECK(summary->bookmarks.size() == 22);

    std::size_t kills = 0;
    for (const auto& bookmark : summary->bookmarks)
        kills += bookmark.type == BOOKMARK_KILL;
    CHECK(kills == 8);
    // the first of them, and the film's last-moments bookmark at the end
    CHECK(summary->bookmarks.front().type == BOOKMARK_KILL && summary->bookmarks.front().time == 24850);
    CHECK(summary->bookmarks.front().client1 == 8 && summary->bookmarks.front().client2 == 0);
    CHECK(summary->bookmarks.back().type == 10 && summary->bookmarks.back().time == 52950);
}

TEST("a film's kills are who died and who killed them, at ticks from the film's start, for the player it is seen through")
{
    const auto summary = Read(RAID);
    if (!summary)
    {
        CHECK(false);
        return;
    }

    const auto names = [](std::int32_t client) -> std::optional<std::string> {
        if (client == 0)
            return "Recorder";
        if (client == 5)
            return "Five";
        return std::nullopt;
    };
    const auto events = ToEvents(*summary, 0, names);
    CHECK(events.kills.size() == 8);
    CHECK(events.recorder == 0);
    if (events.kills.size() != 8)
        return;

    // client 0's kills, then their death
    const std::uint32_t ticks[] = {24400, 27000, 35800, 40250, 42900, 45800, 47400, 48500};
    const std::int32_t victims[] = {8, 3, 5, 9, 2, 6, 3, 0};
    const std::int32_t attackers[] = {0, 0, 0, 0, 0, 0, 0, 5};
    for (std::size_t i = 0; i < 8; ++i)
    {
        CHECK(events.kills[i].tick == ticks[i]);
        CHECK(events.kills[i].victim == victims[i]);
        CHECK(events.kills[i].attacker == attackers[i]);
        CHECK(events.kills[i].povClient == 0);
        CHECK(events.kills[i].method == Types::KillMethod::Weapon);
        CHECK(events.kills[i].weapon.empty());
        CHECK(!events.kills[i].teamKill);
    }

    // the players, as the film has them, with the names there are
    CHECK(events.players.size() == 10);
    CHECK(events.GetPlayerName(0) == "Recorder");
    CHECK(events.GetPlayerName(5) == "Five");
    CHECK(events.GetPlayerName(7) == "Player 7");
    CHECK(events.players.at(0).team == 1 && events.players.at(5).team == 2);

    // seen through another player, the kills are the same and who they are of changes
    const auto other = ToEvents(*summary, 5, names);
    CHECK(other.recorder == 5);
    CHECK(other.kills.size() == 8);
    for (const auto& kill : other.kills)
        CHECK(kill.povClient == 5);
}

TEST("a suicide or a death by the world has one client for both, and a kill of a teammate is a team kill")
{
    const auto summary = Read(MakeSummary({{0, 1}, {1, 1}, {2, 2}, {3, 2}},
                                          {{BOOKMARK_KILL, 10500, 2, 0},
                                           {BOOKMARK_KILL, 20500, 3, 3},
                                           {BOOKMARK_KILL, 30500, 1, 0},
                                           {BOOKMARK_KILL, 40500, 0, 2}}));
    CHECK(summary.has_value());
    if (!summary)
        return;

    const auto events = ToEvents(*summary, 0, NoNames);
    CHECK(events.kills.size() == 4);
    if (events.kills.size() != 4)
        return;
    CHECK(events.kills[0].method == Types::KillMethod::Weapon && !events.kills[0].teamKill);
    CHECK(events.kills[1].method == Types::KillMethod::Suicide && events.kills[1].attacker == events.kills[1].victim);
    CHECK(!events.kills[1].teamKill);
    CHECK(events.kills[2].method == Types::KillMethod::Weapon && events.kills[2].teamKill);
    CHECK(events.kills[3].teamKill == false);
}

TEST("what isn't a player's bullet says what it was, and only kills are kills")
{
    const auto summary = Read(MakeSummary({{0, 1}, {1, 2}, {2, 2}},
                                          {{BOOKMARK_KILL, 10500, 1, 0, 3, ENTITY_TYPE_PLAYER},
                                           {BOOKMARK_KILL, 11500, 2, 0, 700, ENTITY_TYPE_MISSILE},
                                           {8, 11600, 0, 0, 1023, 0},
                                           {BOOKMARK_KILL, 12500, 1, 0, 62, ENTITY_TYPE_HELICOPTER},
                                           {7, 12600, 0, 0, 1023, 0},
                                           {10, 13500, 1, 0, 1023, 0},
                                           {BOOKMARK_KILL, 14500, 2, 0, 9, 6}}));
    CHECK(summary.has_value());
    if (!summary)
        return;
    CHECK(summary->bookmarks.size() == 7);

    const auto events = ToEvents(*summary, 0, NoNames);
    CHECK(events.kills.size() == 4);
    if (events.kills.size() != 4)
        return;
    CHECK(events.kills[0].weapon.empty());
    CHECK(events.kills[1].weapon == "Explosive");
    CHECK(events.kills[2].weapon == "Helicopter");
    CHECK(events.kills[3].weapon.empty());
}

TEST("the kills come in order of when they happened, whatever order the game added them in, and none is before the start")
{
    const auto summary = Read(MakeSummary({{0, 1}, {1, 2}},
                                          {{BOOKMARK_KILL, 30500, 1, 0},
                                           {BOOKMARK_KILL, 20500, 1, 0},
                                           {BOOKMARK_KILL, 100, 1, 0},
                                           {BOOKMARK_KILL, 20500, 0, 1}}));
    CHECK(summary.has_value());
    if (!summary)
        return;

    const auto events = ToEvents(*summary, 0, NoNames);
    CHECK(events.kills.size() == 4);
    if (events.kills.size() != 4)
        return;
    CHECK(events.kills[0].tick == 0);
    CHECK(events.kills[1].tick == 20000 && events.kills[1].victim == 1);
    CHECK(events.kills[2].tick == 20000 && events.kills[2].victim == 0);  // (equal ones keep their order)
    CHECK(events.kills[3].tick == 30000);
}

TEST("a summary that isn't version 13, is cut short or claims more than there can be is not read")
{
    const auto good = MakeSummary({{0, 1}, {1, 2}}, {{BOOKMARK_KILL, 10500, 1, 0}});
    CHECK(Read(good).has_value());
    CHECK(!Read(MakeSummary({{0, 1}, {1, 2}}, {{BOOKMARK_KILL, 10500, 1, 0}}, 12)).has_value());
    CHECK(!Read(MakeSummary({{0, 1}, {1, 2}}, {{BOOKMARK_KILL, 10500, 1, 0}}, 14)).has_value());
    // a film that ends before it starts
    CHECK(!Read(MakeSummary({{0, 1}}, {}, VERSION, 5000, 5000)).has_value());

    // cut at every length: none reads (the last bytes are the dolly markers' count, which nothing needs, so one
    // missing there is the only cut that still reads)
    for (std::size_t length = 0; length + 4 < good.size(); ++length)
        CHECK(!Read(std::span(good.data(), length)).has_value());

    // more players or bookmarks than the game has room for
    {
        std::vector<BookmarkSpec> marks(MAX_BOOKMARKS + 1, {BOOKMARK_KILL, 10500, 1, 0});
        CHECK(!Read(MakeSummary({{0, 1}, {1, 2}}, marks)).has_value());
        std::vector<PlayerSpec> players(MAX_PLAYERS + 1, {0, 1});
        CHECK(!Read(MakeSummary(players, {})).has_value());
        std::vector<BookmarkSpec> room(MAX_BOOKMARKS, {BOOKMARK_KILL, 10500, 1, 0});
        CHECK(Read(MakeSummary({{0, 1}, {1, 2}}, room)).has_value());
    }
}

TEST("bools share a byte as the game's reader shares it: eight to a byte, the other reads going on after it")
{
    // 10 bools with a u32 read in the middle: bools 1-8 in the first byte, the u32 after it, bools 9 and 10 in a
    // byte after that
    const std::vector<std::uint8_t> bytes = {0b10100101, 0x78, 0x56, 0x34, 0x12, 0b00000010};
    Reader reader(bytes);
    const bool expected[] = {true, false, true, false, false, true, false, true};
    for (int i = 0; i < 4; ++i)
        CHECK(reader.Bool() == expected[i]);
    CHECK(reader.U32() == 0x12345678);
    for (int i = 4; i < 8; ++i)
        CHECK(reader.Bool() == expected[i]);
    // the ninth bool takes the next byte (after the u32), not the first byte's end
    CHECK(reader.Bool() == false);
    CHECK(reader.Bool() == true);
    CHECK(!reader.Failed());
    for (int i = 0; i < 6; ++i)
        reader.Bool();
    CHECK(!reader.Failed());
    reader.Bool();
    CHECK(reader.Failed());
}
