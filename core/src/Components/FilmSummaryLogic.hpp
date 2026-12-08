#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "Types/DemoEvents.hpp"

namespace IWXMVM::FilmSummaryLogic
{
    // What BO2's film file (.demo) says about its match: the players and the bookmarks in its summary, the last chunk
    // (see DemoSceneLogic for finding it), inflated. The bookmarks are what the game's own timeline marks: the game
    // keeps up to 2500 of them (0x30F42EC, 16 bytes each), writes them into the film as it records one (0x6A9760 adds
    // one) and reads them back as it plays it (0x4E7EE0), and its timeline (0x58D590) draws, for the player the film
    // is seen through, a red tick for each time that player died and a green one for each kill they made.
    //
    // The summary is read with the game's own readers (u32, u8, u16, u64, float, string, and bools packed into bytes
    // eight at a time) in this order: u32 version (13), u32 start, u32 end (ms of film time), u32 n and n u32, four
    // strings (gametype, map, two more), two strings (the map's display name, ...), a bool, a string (the gametype's
    // display name), a bool, a u32 (when it was recorded), then u32 players of (u8 client, u8, u64 account, u32 start,
    // u32 end, u8 team, u8), then u32 bookmarks of (u8 type, u32 time, u8 client 1, u8 client 2, u32 entity, u16
    // entity type, u8, u32 the entity's birth time, bool, u8 priority), then the camera's dolly markers, which nothing
    // here wants. Anything that doesn't read as that, or isn't version 13, is none: better no ticks than wrong ones.
    constexpr std::uint32_t VERSION = 13;
    constexpr std::size_t MAX_PLAYERS = 64;
    constexpr std::size_t MAX_BOOKMARKS = 2500;  // as many as the game's table holds
    constexpr std::size_t MAX_SHORT_LIST = 4096;
    constexpr std::size_t MAX_STRING = 4096;

    // A bookmark's type is what the match's scripts (maps/mp/_demo.gsc, "adddemobookmark") or the game's snapshots
    // call it with. Seen in multiplayer films: 0 a kill, 7 and 8 score events, 10 the film's last moments, 25 one the
    // game makes for its own players. The game's timeline colours the zombies' (1 to 5 and more) as well, but a
    // multiplayer kill is all there is to show.
    constexpr std::uint8_t BOOKMARK_KILL = 0;

    // entityType_t of what made a kill (a bullet's is the player)
    constexpr std::uint8_t ENTITY_TYPE_PLAYER = 1;
    constexpr std::uint8_t ENTITY_TYPE_MISSILE = 4;
    constexpr std::uint8_t ENTITY_TYPE_HELICOPTER = 12;

    struct Player
    {
        std::uint8_t client = 0;
        std::uint8_t team = 0;
        std::uint32_t start = 0;  // when the film's view of them starts and ends
        std::uint32_t end = 0;
    };

    // For a kill, client 1 is who died and client 2 who killed them (both the same for a suicide or a death by the
    // world), the entity what did it: the player themselves for a bullet, else a grenade, a rocket, a helicopter...
    struct Bookmark
    {
        std::uint8_t type = 0;
        std::uint32_t time = 0;  // ms of film time
        std::uint8_t client1 = 0;
        std::uint8_t client2 = 0;
        std::uint16_t entity = 0;
        std::uint8_t entityType = 0;
    };

    struct Summary
    {
        std::uint32_t start = 0;  // when the film starts and ends, ms of film time
        std::uint32_t end = 0;
        std::vector<Player> players;
        std::vector<Bookmark> bookmarks;
    };

    // The game's reader of a stream: little-endian numbers, null-ended strings, and bools that take a byte of their
    // own when the last one's eight are used (the other reads go on from the byte after, not from inside it)
    class Reader
    {
    public:
        explicit Reader(std::span<const std::uint8_t> data) : data(data)
        {
        }

        bool Failed() const
        {
            return failed;
        }

        std::uint8_t U8()
        {
            return Take<std::uint8_t>();
        }
        std::uint16_t U16()
        {
            return Take<std::uint16_t>();
        }
        std::uint32_t U32()
        {
            return Take<std::uint32_t>();
        }
        std::uint64_t U64()
        {
            return Take<std::uint64_t>();
        }

        bool Bool()
        {
            if ((bit & 7) == 0)
            {
                if (position >= data.size())
                {
                    failed = true;
                    return false;
                }
                bit = position * 8;
                ++position;
            }
            const bool value = ((data[bit >> 3] >> (bit & 7)) & 1) != 0;
            ++bit;
            return value;
        }

        std::string String()
        {
            std::string value;
            while (!failed)
            {
                const auto c = U8();
                if (failed || c == 0)
                    break;
                value.push_back(static_cast<char>(c));
                if (value.size() > MAX_STRING)
                    failed = true;
            }
            return value;
        }

    private:
        template <typename T>
        T Take()
        {
            T value{};
            if (failed || data.size() - std::min(position, data.size()) < sizeof(T))
            {
                failed = true;
                return value;
            }
            std::memcpy(&value, data.data() + position, sizeof(T));
            position += sizeof(T);
            return value;
        }

        std::span<const std::uint8_t> data;
        std::size_t position = 0;
        std::size_t bit = 0;
        bool failed = false;
    };

    // a film's summary, as the game reads it; none for one that doesn't read as it
    inline std::optional<Summary> Read(std::span<const std::uint8_t> bytes)
    {
        Reader reader(bytes);
        Summary summary;

        if (reader.U32() != VERSION)
            return std::nullopt;
        summary.start = reader.U32();
        summary.end = reader.U32();

        const auto listed = reader.U32();
        if (listed > MAX_SHORT_LIST)
            return std::nullopt;
        for (std::uint32_t i = 0; i < listed && !reader.Failed(); ++i)
            reader.U32();
        for (int i = 0; i < 6; ++i)
            reader.String();
        reader.Bool();
        reader.String();
        reader.Bool();
        reader.U32();

        const auto players = reader.U32();
        if (reader.Failed() || players > MAX_PLAYERS)
            return std::nullopt;
        for (std::uint32_t i = 0; i < players && !reader.Failed(); ++i)
        {
            Player player;
            player.client = reader.U8();
            reader.U8();
            reader.U64();
            player.start = reader.U32();
            player.end = reader.U32();
            player.team = reader.U8();
            reader.U8();
            summary.players.push_back(player);
        }

        const auto bookmarks = reader.U32();
        if (reader.Failed() || bookmarks > MAX_BOOKMARKS)
            return std::nullopt;
        for (std::uint32_t i = 0; i < bookmarks && !reader.Failed(); ++i)
        {
            Bookmark bookmark;
            bookmark.type = reader.U8() & 0x7F;
            bookmark.time = reader.U32();
            bookmark.client1 = reader.U8() & 0x1F;
            bookmark.client2 = reader.U8() & 0x1F;
            bookmark.entity = static_cast<std::uint16_t>(reader.U32() & 0x3FF);
            bookmark.entityType = static_cast<std::uint8_t>(reader.U16() & 0x1F);
            reader.U8();
            reader.U32();
            reader.Bool();
            reader.U8();
            summary.bookmarks.push_back(bookmark);
        }
        if (reader.Failed() || summary.end <= summary.start)
            return std::nullopt;
        return summary;
    }

    // what a kill with the entity that made it is told as: nothing for a bullet
    inline std::string DescribeInflictor(std::uint8_t entityType)
    {
        switch (entityType)
        {
            case ENTITY_TYPE_MISSILE:
                return "Explosive";
            case ENTITY_TYPE_HELICOPTER:
                return "Helicopter";
            default:
                return {};
        }
    }

    // The match's kills for the player the film is seen through, in order of when they happened, with the players:
    // the name of a client is what nameOf says (nothing for one it doesn't know). A kill is at the tick of the demo's
    // timeline, which for BO2 counts from the film's start.
    inline Types::DemoEvents ToEvents(const Summary& summary, std::int32_t followed,
                                      const std::function<std::optional<std::string>(std::int32_t)>& nameOf)
    {
        Types::DemoEvents events;

        std::map<std::int32_t, std::int32_t> teams;
        for (const auto& player : summary.players)
            teams[player.client] = player.team;
        const auto teamOf = [&](std::int32_t client) {
            const auto it = teams.find(client);
            return it != teams.end() ? it->second : 0;
        };

        std::map<std::int32_t, bool> seen;
        for (const auto& bookmark : summary.bookmarks)
        {
            if (bookmark.type != BOOKMARK_KILL)
                continue;

            Types::DemoKill kill{};
            kill.tick = bookmark.time > summary.start ? bookmark.time - summary.start : 0;
            kill.victim = bookmark.client1;
            kill.attacker = bookmark.client2;
            kill.povClient = followed;
            kill.method = kill.attacker == kill.victim ? Types::KillMethod::Suicide : Types::KillMethod::Weapon;
            // (a kill by the player themselves has the player as its entity; by something else, what it was)
            if (bookmark.entityType != ENTITY_TYPE_PLAYER)
                kill.weapon = DescribeInflictor(bookmark.entityType);
            kill.teamKill = kill.attacker != kill.victim && teamOf(kill.attacker) != 0 &&
                            teamOf(kill.attacker) == teamOf(kill.victim);
            events.kills.push_back(std::move(kill));
            seen[bookmark.client1] = seen[bookmark.client2] = true;
        }
        // (the game adds them as they happen, which for a kill the world makes later isn't always in order)
        std::stable_sort(events.kills.begin(), events.kills.end(),
                         [](const Types::DemoKill& a, const Types::DemoKill& b) { return a.tick < b.tick; });

        for (const auto& player : summary.players)
            seen[player.client] = true;
        for (const auto& [client, _] : seen)
        {
            Types::DemoPlayer player;
            if (const auto name = nameOf(client))
                player.name = *name;
            player.team = teamOf(client);
            events.players[client] = std::move(player);
        }

        if (followed >= 0)
            events.recorder = followed;
        else if (!summary.players.empty())
            events.recorder = summary.players.front().client;
        return events;
    }
}  // namespace IWXMVM::FilmSummaryLogic
