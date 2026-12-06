#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "nlohmann/json.hpp"
#include "Types/Keyframe.hpp"

// A campath in a file of its own, to put on another map or in another demo: its nodes (where each is, which way it
// looks, its field of view, when it is reached, how it eases) and, where the game has a dolly look-at target, the
// target's keys too. Times are kept from the first node (the first is at 0), so the path goes wherever the playhead
// is when it is loaded. Pure: the reading and writing are CampathManager's Save and Load, with the tests here.
namespace IWXMVM::Components::CampathFile
{
    constexpr std::string_view FORMAT = "IrisCampath";
    constexpr int VERSION = 1;
    // more nodes than this is not a campath
    constexpr std::size_t MAX_NODES = 20000;

    struct Campath
    {
        // whose engine and which demo it was made in (as the file says, to tell its maps apart; nothing relies on them)
        std::string game;
        std::string demo;
        bool constantSpeed = false;
        // the nodes with their ticks as they are in the demo (the first at `start`)
        std::vector<Types::Keyframe> nodes;
        // the dolly's look-at target keys, when it has them
        bool hasAim = false;
        bool aimMuted = false;
        std::vector<Types::Keyframe> aim;
        // the tick of the first node
        std::uint32_t start = 0;
        // what a file read had that couldn't be kept: unreadable keys, and those at a tick another had
        std::size_t skipped = 0;
    };

    namespace detail
    {
        // a float as the shortest text that gives it back, as a number: 0.3 stays 0.3 in the file, not 0.30000001192...
        inline double Number(float value)
        {
            if (!std::isfinite(value))
                return 0.0;
            return std::strtod(std::format("{}", value).c_str(), nullptr);
        }

        inline std::string_view InterpolationName(Types::KeyInterpolation interpolation)
        {
            switch (interpolation)
            {
                case Types::KeyInterpolation::Auto:
                    return "Auto";
                case Types::KeyInterpolation::Smooth:
                    return "Smooth";
                case Types::KeyInterpolation::Linear:
                    return "Linear";
                case Types::KeyInterpolation::Hold:
                    return "Hold";
            }
            return "Auto";
        }

        inline Types::KeyInterpolation InterpolationOf(std::string_view name)
        {
            if (name == "Smooth")
                return Types::KeyInterpolation::Smooth;
            if (name == "Linear")
                return Types::KeyInterpolation::Linear;
            if (name == "Hold")
                return Types::KeyInterpolation::Hold;
            // (Auto, and a name a later build adds, as the keys files read them)
            return Types::KeyInterpolation::Auto;
        }

        inline nlohmann::json Vector(const float* values, int count)
        {
            auto list = nlohmann::json::array();
            for (int i = 0; i < count; ++i)
                list.push_back(Number(values[i]));
            return list;
        }

        // what a key has besides its time and value: the interpolation, eases and Bezier handles
        inline void WriteShape(nlohmann::json& key, const Types::Keyframe& node, int values)
        {
            key["interpolation"] = InterpolationName(node.interpolation);
            if (node.easeIn > 0.0f)
                key["easeIn"] = Number(node.easeIn);
            if (node.easeOut > 0.0f)
                key["easeOut"] = Number(node.easeOut);
            if (node.autoEaseIn)
                key["autoEaseIn"] = true;
            if (node.autoEaseOut)
                key["autoEaseOut"] = true;
            const auto writeHandle = [&](const char* name, const Types::Keyframe::Handle& handle) {
                if (!handle.set)
                    return;
                key[name] = {{"influence", Number(handle.influence)},
                             {"slope", Vector(handle.slope.data(), std::clamp(values, 1, 7))}};
            };
            writeHandle("handleIn", node.handleIn);
            writeHandle("handleOut", node.handleOut);
        }

        inline float ReadNumber(const nlohmann::json& value)
        {
            if (!value.is_number())
                throw std::runtime_error("a number was expected");
            const auto number = value.get<double>();
            if (!std::isfinite(number) || std::abs(number) > 1.0e9)
                throw std::runtime_error("a number is out of range");
            return static_cast<float>(number);
        }

        inline void ReadVector(const nlohmann::json& key, const char* name, float* out, int count)
        {
            const auto found = key.find(name);
            if (found == key.end() || !found->is_array() || found->size() != static_cast<std::size_t>(count))
                throw std::runtime_error(std::format("\"{}\" needs {} numbers", name, count));
            for (int i = 0; i < count; ++i)
                out[i] = ReadNumber((*found)[static_cast<std::size_t>(i)]);
        }

        inline void ReadShape(const nlohmann::json& key, Types::Keyframe& node)
        {
            node.interpolation = InterpolationOf(key.value("interpolation", std::string("Auto")));
            node.easeIn = std::clamp(key.value("easeIn", 0.0f), 0.0f, 1.0f);
            node.easeOut = std::clamp(key.value("easeOut", 0.0f), 0.0f, 1.0f);
            node.autoEaseIn = key.value("autoEaseIn", false);
            node.autoEaseOut = key.value("autoEaseOut", false);
            const auto readHandle = [&](const char* name, Types::Keyframe::Handle& handle) {
                const auto found = key.find(name);
                if (found == key.end() || !found->is_object())
                    return;
                handle.set = true;
                handle.influence = std::clamp(found->value("influence", 1.0f / 3.0f), 0.01f, 1.0f);
                const auto slope = found->find("slope");
                if (slope != found->end() && slope->is_array())
                    for (std::size_t i = 0; i < slope->size() && i < handle.slope.size(); ++i)
                    {
                        float value = 0.0f;
                        if ((*slope)[i].is_number() && std::isfinite((*slope)[i].get<double>()))
                            value = (*slope)[i].get<float>();
                        handle.slope[i] = value;
                    }
            };
            readHandle("handleIn", node.handleIn);
            readHandle("handleOut", node.handleOut);
        }
    }  // namespace detail

    // the tick of the earliest key of the nodes, or of the targets when there are no nodes
    inline std::uint32_t GetStart(const Campath& campath)
    {
        const auto earliest = [](const std::vector<Types::Keyframe>& keys) {
            return std::ranges::min(keys | std::views::transform(&Types::Keyframe::tick));
        };
        if (!campath.nodes.empty())
            return earliest(campath.nodes);
        return campath.aim.empty() ? 0u : earliest(campath.aim);
    }

    inline nlohmann::json Write(const Campath& campath)
    {
        using nlohmann::json;
        const auto base = static_cast<std::int64_t>(GetStart(campath));
        json root;
        root["format"] = FORMAT;
        root["version"] = VERSION;
        root["game"] = campath.game;
        root["demo"] = campath.demo;
        root["constantSpeed"] = campath.constantSpeed;

        json nodes = json::array();
        for (const auto& node : campath.nodes)
        {
            const auto& data = node.value.cameraData;
            json key;
            key["ms"] = static_cast<std::int64_t>(node.tick) - base;
            key["position"] = detail::Vector(&data.position.x, 3);
            key["angles"] = detail::Vector(&data.rotation.x, 3);
            key["fov"] = detail::Number(data.fov);
            detail::WriteShape(key, node, 7);
            nodes.push_back(std::move(key));
        }
        root["nodes"] = std::move(nodes);

        if (campath.hasAim)
        {
            json targets = json::array();
            for (const auto& target : campath.aim)
            {
                json key;
                key["ms"] = static_cast<std::int64_t>(target.tick) - base;
                key["position"] = detail::Vector(&target.value.vector3.x, 3);
                detail::WriteShape(key, target, 3);
                targets.push_back(std::move(key));
            }
            root["aim"] = {{"muted", campath.aimMuted}, {"targets", std::move(targets)}};
        }
        return root;
    }

    // The campath a file has, its first node at the tick: none when it isn't one (why says how, when asked). The
    // nodes and targets are made for the properties given, which their keys keep a reference to. A key at the tick of
    // another, or that doesn't read, is left out and counted (skipped); a target before the first node moves the path
    // later when the tick leaves no room for it before the demo's start.
    inline std::optional<Campath> Read(const nlohmann::json& root, const Types::KeyframeableProperty& campathProperty,
                                       const Types::KeyframeableProperty& aimProperty, std::uint32_t firstTick,
                                       std::string* why = nullptr)
    {
        using nlohmann::json;
        const auto fail = [&](std::string reason) -> std::optional<Campath> {
            if (why)
                *why = std::move(reason);
            return std::nullopt;
        };
        try
        {
            if (!root.is_object() || root.value("format", std::string()) != FORMAT)
                return fail("This isn't a campath file");
            const auto nodesFound = root.find("nodes");
            if (nodesFound == root.end() || !nodesFound->is_array() || nodesFound->empty())
                return fail("The file has no nodes");
            if (nodesFound->size() > MAX_NODES)
                return fail("The file has too many nodes");

            Campath campath;
            campath.game = root.value("game", std::string());
            campath.demo = root.value("demo", std::string());
            campath.constantSpeed = root.value("constantSpeed", false);

            // the times from the first node, whichever order the file has them in
            struct Timed
            {
                std::int64_t ms;
                Types::Keyframe key;
            };
            std::vector<Timed> nodes, targets;
            const auto readTime = [](const json& key) {
                const auto found = key.find("ms");
                if (found == key.end() || !found->is_number())
                    throw std::runtime_error("a key has no time");
                const auto ms = found->get<double>();
                if (!std::isfinite(ms) || std::abs(ms) > 4.0e9)
                    throw std::runtime_error("a time is out of range");
                return static_cast<std::int64_t>(std::llround(ms));
            };
            for (const auto& key : *nodesFound)
            {
                try
                {
                    if (!key.is_object())
                        throw std::runtime_error("a node isn't an object");
                    Types::CameraData data{};
                    detail::ReadVector(key, "position", &data.position.x, 3);
                    detail::ReadVector(key, "angles", &data.rotation.x, 3);
                    const auto fov = key.find("fov");
                    data.fov = std::clamp(fov != key.end() ? detail::ReadNumber(*fov) : 65.0f, 1.0f, 179.0f);
                    Timed read{readTime(key), Types::Keyframe(campathProperty, 0, Types::KeyframeValue(data))};
                    detail::ReadShape(key, read.key);
                    nodes.push_back(std::move(read));
                }
                catch (const std::exception&)
                {
                    ++campath.skipped;
                }
            }
            if (nodes.empty())
                return fail("None of the file's nodes can be read");

            if (const auto aim = root.find("aim"); aim != root.end() && aim->is_object())
            {
                campath.hasAim = true;
                campath.aimMuted = aim->value("muted", false);
                if (const auto found = aim->find("targets"); found != aim->end() && found->is_array())
                    for (const auto& key : *found)
                    {
                        try
                        {
                            if (!key.is_object())
                                throw std::runtime_error("a target isn't an object");
                            glm::vec3 position{};
                            detail::ReadVector(key, "position", &position.x, 3);
                            Timed read{readTime(key), Types::Keyframe(aimProperty, 0, Types::KeyframeValue(position))};
                            detail::ReadShape(key, read.key);
                            targets.push_back(std::move(read));
                        }
                        catch (const std::exception&)
                        {
                            ++campath.skipped;
                        }
                    }
            }

            const auto byTime = [](const Timed& a, const Timed& b) { return a.ms < b.ms; };
            std::ranges::stable_sort(nodes, byTime);
            std::ranges::stable_sort(targets, byTime);
            const auto dropDuplicates = [&](std::vector<Timed>& keys) {
                const auto last = std::ranges::unique(keys, {}, &Timed::ms);
                campath.skipped += static_cast<std::size_t>(std::ranges::distance(last));
                keys.erase(last.begin(), last.end());
            };
            dropDuplicates(nodes);
            dropDuplicates(targets);

            // the first node's time is the file's zero (a file is written so, and one edited by hand is read so)
            const auto zero = nodes.front().ms;
            auto room = static_cast<std::int64_t>(firstTick);
            if (!targets.empty())
                room = std::max<std::int64_t>(room, zero - targets.front().ms);
            campath.start = static_cast<std::uint32_t>(std::clamp<std::int64_t>(room, 0, std::numeric_limits<std::int32_t>::max()));
            const auto place = [&](std::vector<Timed>& from, std::vector<Types::Keyframe>& to) {
                for (auto& timed : from)
                {
                    timed.key.tick = static_cast<std::uint32_t>(
                        std::clamp<std::int64_t>(static_cast<std::int64_t>(campath.start) + timed.ms - zero, 0,
                                                 std::numeric_limits<std::int32_t>::max()));
                    to.push_back(std::move(timed.key));
                }
            };
            place(nodes, campath.nodes);
            place(targets, campath.aim);
            return campath;
        }
        catch (const std::exception& e)
        {
            return fail(std::format("The file can't be read ({})", e.what()));
        }
    }

    // how long the path takes from its first node to its last, in ticks
    inline std::uint32_t GetLength(const Campath& campath)
    {
        if (campath.nodes.size() < 2)
            return 0;
        const auto [first, last] = std::ranges::minmax(campath.nodes | std::views::transform(&Types::Keyframe::tick));
        return last - first;
    }
}  // namespace IWXMVM::Components::CampathFile
