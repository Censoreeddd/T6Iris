#pragma once
#include "Components/ExternalPropPath.hpp"
#include "Components/KeyframeLogic.hpp"
#include "Components/PropLogic.hpp"
#include "Components/RecordingClock.hpp"
#include "Types/FrozenSpan.hpp"
#include "Utilities/AtomicJsonFile.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <span>

namespace IWXMVM::Components::ExternalPropMotion
{
    using Tick = std::uint32_t;
    using AllKeys = std::map<Tick, PropLogic::Keys>;
    struct Track
    {
        Tick id, start, end;
        std::string name;
        std::filesystem::path asset;
        glm::vec3 position, angles;
        float scale;
        PropLogic::Keys keys;
        decltype(Types::ActorPlacedProp::materialTints) materialTints;
        decltype(Types::ActorPlacedProp::materialTextures) materialTextures;
        std::filesystem::path film;
    };

    inline std::vector<Track> Tracks(const std::vector<Types::Actor>& actors, const std::filesystem::path& film,
                                     const AllKeys& keyed)
    {
        // A captured key normally borrows its property from the live editor. Snapshot a permanent
        // ordinary Vector3 property for the worker; path curves are reserved for CampathCamera.
        static const Types::KeyframeableProperty property(Types::KeyframeablePropertyType::ReShade, "OBJ motion",
                                                          Types::KeyframeValueType::Vector3, 0, 0);
        std::vector<Track> result;
        std::set<Tick> ids;
        for (const auto& actor : actors)
        {
            const auto& p = actor.placedProp;
            if (!p || !ExternalPropPath::IsObj(p->externalObj) || actor.hidden || p->start >= p->end) continue;
            if (!p->id || !ids.insert(p->id).second) throw std::runtime_error("Duplicate or missing external prop ID.");
            auto& track = result.emplace_back(Track{p->id, p->start, p->end, actor.name,
                  ExternalPropPath::Resolve(film, p->externalObj), actor.position, {p->pitch, actor.yaw, p->roll}, p->scale, {}, p->materialTints, p->materialTextures, film});
            if (track.asset.empty()) throw std::runtime_error("Cannot resolve the OBJ reference for " + actor.name);
            if (auto it = keyed.find(p->id); it != keyed.end())
            {
                track.keys = it->second;
                for (auto& channel : track.keys)
                    for (auto& key : channel) key.property = std::cref(property);
                track.keys[1] = PropLogic::UnwrapTurn(std::move(track.keys[1]));
            }
        }
        return result;
    }

    namespace Detail
    {
        struct Hold { Tick actor, first, last; };
        inline std::vector<Hold> Holds(std::span<const Types::FrozenSpan> spans)
        {
            std::vector<Hold> holds;
            std::uint64_t before = 0, held = 0;
            for (const auto& span : spans)
            {
                const auto start = std::uint64_t(span.worldTick) + before;
                if (start + span.length > UINT32_MAX)
                    throw std::runtime_error("Film timeline exceeds the supported tick range.");
                if (!span.actorsMove && span.length)
                {
                    holds.push_back({static_cast<Tick>(start - held), static_cast<Tick>(start),
                                     static_cast<Tick>(start + span.length)});
                    held += span.length;
                }
                before += span.length;
            }
            return holds;
        }
        inline std::pair<Tick, Tick> TimelineBounds(const std::vector<Hold>& holds, Tick actor)
        {
            const auto it = std::lower_bound(holds.begin(), holds.end(), actor,
                                             [](const Hold& h, Tick at) { return h.actor < at; });
            if (it != holds.end() && it->actor == actor) return {it->first, it->last};
            const std::uint64_t offset = it == holds.begin() ? 0 : std::prev(it)->last - std::prev(it)->actor;
            const auto tick = offset + actor;
            if (tick > UINT32_MAX) throw std::runtime_error("A recorded actor tick exceeds this film's timeline.");
            return {static_cast<Tick>(tick), static_cast<Tick>(tick)};
        }

        struct Curves
        {
            using Axes = std::array<std::vector<float>, 3>;
            std::array<Axes, 2> values;
            explicit Curves(const Track& track)
            {
                for (unsigned channel = 0; channel < 2; ++channel)
                    for (unsigned axis = 0; axis < 3; ++axis)
                        values[channel][axis] = KeyframeLogic::GetValues(track.keys[channel], axis, false);
            }
            glm::vec3 At(const Track& track, unsigned channel, Tick time) const
            {
                if (track.keys[channel].empty()) return channel == 0 ? track.position : track.angles;
                glm::vec3 v;
                for (unsigned axis = 0; axis < 3; ++axis)
                    v[axis] = KeyframeLogic::Evaluate(track.keys[channel], values[channel][axis], time, true, axis);
                return v;
            }
        };

        template <class Axes>
        glm::mat4 Pose(const Track& track, const Curves& curves, Tick tick, Axes axes)
        {
            glm::mat4 pose(axes(curves.At(track, 1, tick)) * track.scale);
            pose[3] = glm::vec4(curves.At(track, 0, tick), 1.0f);
            for (unsigned c = 0; c < 4; ++c)
                for (unsigned r = 0; r < 4; ++r)
                    if (!std::isfinite(pose[c][r])) throw std::runtime_error("Non-finite transform for " + track.name);
            return pose;
        }
        inline nlohmann::json MatrixRows(const glm::mat4& m)
        {
            nlohmann::json rows = nlohmann::json::array();
            for (unsigned r = 0; r < 4; ++r) rows.push_back({m[0][r], m[1][r], m[2][r], m[3][r]});
            return rows;
        }
        inline std::runtime_error Ambiguous(const Track& track, Tick tick)
        {
            return std::runtime_error("At actor tick " + std::to_string(tick) + ", " + track.name +
                " changes during a frozen-actor span. This take only stored the actor clock. "
                "Choose a B/N range outside the hold or use a take with per-frame editor time.");
        }
    }

    // B and N are included. An actor bar's end stays exclusive. No part of the capture or playback clock is moved.
    template <class Axes>
    unsigned WriteTracks(const std::filesystem::path& destination, const std::string& film, const std::vector<Track>& tracks,
                         std::span<const Types::FrozenSpan> spans, Tick start, Tick end, const RecordingClock::Clock& clock,
                         Axes axes, const std::function<void()>& check = [] {})
    {
        if (start >= end) throw std::runtime_error("Set B and N to a non-empty recording range.");
        if (tracks.empty()) throw std::runtime_error("The film contains no visible external OBJ props.");
        const auto n = clock.actor.size();
        if (!n || (clock.timeline && clock.timeline->size() != n)) throw std::runtime_error("Incomplete recording clock.");
        const auto holds = Detail::Holds(spans);
        std::vector<std::pair<Tick, Tick>> times;
        times.reserve(n);
        for (std::size_t frame = 0; frame < n; ++frame)
        {
            if (clock.timeline)
            {
                const auto tick = clock.timeline->at(frame);
                times.emplace_back(tick, tick);
            }
            else times.push_back(Detail::TimelineBounds(holds, clock.actor[frame]));
        }

        unsigned included = 0;
        std::uint64_t work = 0, changes = 0;
        AtomicJsonFile::WriteStream(destination, [&](std::ostream& out) {
            nlohmann::json header = {{"format", "T6Iris.external-prop-motion"}, {"version", 1}, {"film", film},
                {"range", {{"start_tick", start}, {"end_tick", end}}},
                {"take", {{"fps", clock.fps}, {"frame_count", n}, {"sha256", clock.sha256}}}};
            auto prefix = header.dump();
            prefix.pop_back();
            out << prefix << ",\"instances\":[";
            for (const auto& track : tracks)
            {
                if (track.end <= track.start) continue;
                const Detail::Curves curves(track);
                std::map<Tick, glm::mat4> resolvedHolds;
                std::optional<glm::mat4> last;
                bool emitted = false;
                const auto checkWork = [&] {
                    if (++work > 40000000) throw std::runtime_error("The requested prop motion exceeds the export budget. Use a shorter take or fewer visible props.");
                    if (work % 256 == 0) check();
                };
                for (std::size_t frame = 0; frame < n; ++frame)
                {
                    checkWork();
                    std::optional<glm::mat4> pose;
                    const auto [lo, hi] = times[frame];
                    const auto actor = clock.actor[frame];
                    if (actor >= track.start && actor < track.end && hi >= start && lo <= end)
                    {
                        if (lo < start || hi > end) throw Detail::Ambiguous(track, actor);
                        if (lo == hi) pose = Detail::Pose(track, curves, lo, axes);
                        else if (auto hit = resolvedHolds.find(lo); hit != resolvedHolds.end()) pose = hit->second;
                        else
                        {
                            pose = Detail::Pose(track, curves, lo, axes);
                            // If neither curve crosses the interval each value clamps to one end.
                            const auto moves = [&](const auto& keys) {
                                return keys.size() > 1 && keys.front().tick < hi && keys.back().tick > lo;
                            };
                            if (moves(track.keys[0]) || moves(track.keys[1]))
                            {
                                // Compare every possible integer editor tick, including interior excursions.
                                for (std::uint64_t t = std::uint64_t(lo) + 1; t <= hi; ++t)
                                {
                                    checkWork();
                                    if (Detail::Pose(track, curves, static_cast<Tick>(t), axes) != *pose)
                                        throw Detail::Ambiguous(track, actor);
                                }
                            }
                            resolvedHolds.emplace(lo, *pose);
                        }
                    }
                    if (pose == last) continue;
                    if (!emitted)
                    {
                        auto row = nlohmann::json({{"id", track.id}, {"name", track.name},
                            {"material_textures", ExternalPropPath::RebaseTextures(track.materialTextures, track.film, destination)},
                            {"material_tints", track.materialTints}, {"obj", ExternalPropPath::Store(destination, track.asset)}}).dump();
                        row.pop_back();
                        if (included++) out << ',';
                        out << row << ",\"samples\":[";
                        emitted = true;
                    }
                    else out << ',';
                    if (++changes > 250000) throw std::runtime_error("Too many changing OBJ poses. Choose a shorter B/N range.");
                    out << '[' << frame << ',' << (pose ? Detail::MatrixRows(*pose).dump() : std::string("null")) << ']';
                    last = pose;
                }
                if (emitted) out << "]}";
            }
            if (!included) throw std::runtime_error("No external OBJ prop is visible at a recorded sample inside B/N.");
            out << "]}\n";
            check();
        });
        return included;
    }

    template <class Axes>
    unsigned Write(const std::filesystem::path& destination, const std::string& filmName,
                   const std::filesystem::path& film, const std::vector<Types::Actor>& actors, const AllKeys& keys,
                   std::span<const Types::FrozenSpan> spans, Tick start, Tick end, const std::filesystem::path& take, Axes axes)
    {
        return WriteTracks(destination, filmName, Tracks(actors, film, keys), spans, start, end,
                           RecordingClock::Read(take), axes);
    }
}
