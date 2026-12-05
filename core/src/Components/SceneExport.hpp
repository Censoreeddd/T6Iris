#pragma once

#include "T6GR/AnimationWriter.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <functional>
#include <fstream>
#include <mutex>
#include <optional>
#include <string_view>

namespace IWXMVM::Components
{
    enum class SceneObject { Players, Actors, Props, Killstreaks, Viewmodel, Projectiles, Count };

    inline constexpr std::array SceneObjectLabels = {
        "Players", "Actors", "Props", "Killstreaks", "Viewmodel (first-person)", "Projectiles"
    };

    struct SceneExportSettings
    {
        bool enabled = false;
        bool only = false;
        bool playersInCameraOnly = false;
        bool drawnEffects = true;
        std::array<bool, static_cast<std::size_t>(SceneObject::Count)> objects{true, true, true, true, true, false};
    };

    // Own the pending game-thread sample and the writer on the same lock. The render thread commits only
    // frames accepted by Iris's capture clock. Off-screen or repeated draws do not independently write frames.
    class SceneExport
    {
      public:
        using Frame = workbench::capture::AnimationFrame;
        using Entity = workbench::capture::EntitySample;
        struct Result
        {
            std::filesystem::path path;
            std::array<std::uint64_t, static_cast<std::size_t>(SceneObject::Count)> samples;
        };
        struct Sprite
        {
            std::array<std::array<std::uint32_t, 8>, 4> vertices{};
            std::array<std::uint16_t, 6> indices{};
            std::uint32_t sourceType = 0;
            std::string material;
        };

        static SceneExport& Get()
        {
            static SceneExport capture;
            return capture;
        }

        bool Supported() const { return supported; }
        void SetSupported(bool value) { supported = value; }

        void Begin(const std::filesystem::path& output, int fps, const SceneExportSettings& settings,
                   workbench::capture::ActorCues cues = {}, bool insideTake = false)
        {
            std::scoped_lock lock(mutex);
            using namespace std::chrono;
            if (!Supported())
                throw std::runtime_error("T6GR export is unavailable on this game executable.");
            auto stamp = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
            auto folder = output / "3D Animation";
            if (!insideTake)
            {
                folder = output / std::format("T6GR-{}", stamp) / "3D Animation";
                while (std::filesystem::exists(folder.parent_path()))
                    folder = output / std::format("T6GR-{}", ++stamp) / "3D Animation";
            }
            std::filesystem::create_directories(folder);
            writer.Open(folder, fps, std::move(cues));
            destination = std::move(folder);
            options = settings.objects;
            playersInCameraOnly = settings.playersInCameraOnly;
            captureSprites = settings.drawnEffects;
            sprites.clear();
            ++spriteFrame;
            samples.fill(0);
            scene = {};
            shots.clear();
            queuedEngineEvents.clear();
            brushes.clear();
            lastBrushes.clear();
            camera.reset();
            error.clear();
            active = true;
        }

        void BeginFrame()
        {
            if (!active)
                return;
            std::scoped_lock lock(mutex);
            scene.clear();
            brushes.clear();
            camera.reset();
            sprites.clear();
            ++spriteFrame;
        }

        std::uint64_t SpriteFrame() const
        {
            return active && captureSprites ? spriteFrame.load() : 0;
        }

        void ObserveSprite(std::uint64_t frame, Sprite sprite)
        {
            if (!frame || frame != SpriteFrame())
                return;
            std::scoped_lock lock(mutex);
            if (frame == SpriteFrame() && sprites.size() < 2048)
                sprites.push_back(std::move(sprite));
        }

        void SetCamera(Frame frame)
        {
            if (!active)
                return;
            std::scoped_lock lock(mutex);
            if (active)
                camera = std::move(frame);
        }

        template <class Sample>
        void Observe(SceneObject kind, int id, Sample&& sample)
        {
            if (!active)
                return;
            std::scoped_lock lock(mutex);
            if (!active || !options[static_cast<std::size_t>(kind)] || !error.empty())
                return;
            try
            {
                auto item = std::invoke(std::forward<Sample>(sample));
                if (item)
                    scene.insert_or_assign({item->category, id}, Pending{kind, std::move(*item)});
            }
            catch (const std::exception& ex)
            {
                error = ex.what();
            }
        }

        bool Append()
        {
            std::scoped_lock lock(mutex);
            if (!active)
                return false;
            if (!error.empty())
                throw std::runtime_error(error);
            if (!camera)
                return false;
            auto frame = std::move(*camera);
            camera.reset();
            for (auto& [id, pending] : scene)
            {
                if (playersInCameraOnly && pending.kind == SceneObject::Players &&
                    !InCameraFrame(frame, pending.entity))
                    continue;
                ++samples[static_cast<std::size_t>(pending.kind)];
                frame.entities.push_back(std::move(pending.entity));
            }
            scene.clear();
            for (auto& [tick, record] : shots)
                if (tick <= frame.actorTick)
                    frame.shotRecords.push_back(std::move(record));
            shots.clear();
            frame.engineRecords.swap(queuedEngineEvents);
            // Store the first pose and subsequent changes. Record disappearance explicitly so a reused entity ID
            // starts a new interval and stationary brushes do not inflate long takes.
            for (const auto& [entity, brush] : brushes)
                if (const auto previous = lastBrushes.find(entity); previous == lastBrushes.end() || previous->second != brush)
                    frame.engineRecords.push_back(brush);
            for (const auto& [entity, brush] : lastBrushes)
                if (!brushes.contains(entity))
                    frame.engineRecords.push_back(nlohmann::json{{"kind", "brush_hidden"}, {"entity", entity}}.dump());
            lastBrushes = std::move(brushes);
            brushes.clear();
            if (!sprites.empty())
            {
                if (!spriteOutput.is_open())
                {
                    spriteOutput.clear();
                    spriteOutput.open(destination / "fx-sprites.jsonl.partial");
                    if (!spriteOutput)
                        throw std::runtime_error("Could not open the T6GR sprite track.");
                }
                for (const auto& sprite : sprites)
                    spriteOutput << nlohmann::json{{"frame", writer.FrameCount()}, {"source_type", sprite.sourceType},
                        {"vertices_u32", sprite.vertices}, {"indices", sprite.indices},
                        {"material", sprite.material}}.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
                sprites.clear();
                if (!spriteOutput)
                    throw std::runtime_error("Could not write the T6GR sprite track.");
            }
            writer.Append(frame);
            return true;
        }

        std::optional<Result> Finish()
        {
            if (!active)
                return std::nullopt;
            std::scoped_lock lock(mutex);
            if (!active.exchange(false))
                return std::nullopt;
            scene.clear();
            shots.clear();
            queuedEngineEvents.clear();
            brushes.clear();
            lastBrushes.clear();
            camera.reset();
            sprites.clear();
            const bool hadSprites = spriteOutput.is_open();
            if (hadSprites)
                spriteOutput.close();
            writer.Finish();
            if (writer.FrameCount() == 0)
                return std::nullopt;
            if (hadSprites && spriteOutput)
                std::filesystem::rename(destination / "fx-sprites.jsonl.partial", destination / "fx-sprites.jsonl");
            return Result{destination / "animation.t6gr", samples};
        }

        bool Active() const { return active; }

        void ObservePlayerTracer(int client, std::array<float, 3> start, std::array<float, 3> end,
                                 std::uint32_t weapon)
        {
            if (!Finite(start) || !Finite(end))
                return;
            ObserveEngineEvent(SceneObject::Players, [=] {
                return nlohmann::json{{"kind", "player_tracer"}, {"entity", client}, {"start", start}, {"end", end},
                                      {"weapon", weapon}};
            });
        }

        void ObserveSound(int entity, std::optional<std::array<float, 3>> origin, float volume,
                          std::uint32_t aliasHash)
        {
            if (!aliasHash || !std::isfinite(volume))
                return;
            ObserveEngineEvent(std::nullopt, [=] {
                nlohmann::json record{{"kind", "sound"}, {"entity", entity}, {"alias_hash", aliasHash}, {"volume", volume}};
                if (origin && Finite(*origin))
                    record["origin"] = *origin;
                return record;
            });
        }

        void ObserveIrisEffect(std::string_view name, std::array<float, 3> origin,
                               std::array<float, 3> forward, std::array<float, 3> up, float scale)
        {
            if (name.empty() || name.size() > 256 || !Finite(origin) || !Finite(forward) ||
                !Finite(up) || !std::isfinite(scale) || scale <= 0)
                return;
            ObserveEngineEvent(std::nullopt, [=] {
                return nlohmann::json{{"kind", "iris_effect"}, {"name", name}, {"origin", origin},
                                      {"forward", forward}, {"up", up}, {"scale", scale}};
            });
        }

        void ObserveBrush(int entity, std::array<float, 3> origin, std::array<float, 3> angles)
        {
            if (!active || !Finite(origin) || !Finite(angles))
                return;
            std::scoped_lock lock(mutex);
            if (!active || !options[static_cast<std::size_t>(SceneObject::Props)] || !error.empty())
                return;
            try
            {
                brushes.insert_or_assign(entity, nlohmann::json{{"kind", "brush_pose"}, {"entity", entity},
                                                                {"origin", origin}, {"angles", angles}}.dump());
            }
            catch (const std::exception& ex)
            {
                error = ex.what();
            }
        }

        void ObserveActorShot(std::uint32_t actor, std::uint32_t event, std::uint32_t shot,
                              std::uint32_t tick, const std::array<float, 3>& start,
                              const std::array<float, 3>& end, std::optional<std::uint32_t> surface,
                              bool actorHit, std::string_view sound)
        {
            if (!active)
                return;
            std::scoped_lock lock(mutex);
            if (!active || !options[static_cast<std::size_t>(SceneObject::Actors)] || !error.empty())
                return;
            try
            {
                if (!std::ranges::all_of(start, [](float value) { return std::isfinite(value); }) ||
                    !std::ranges::all_of(end, [](float value) { return std::isfinite(value); }))
                    return;
                nlohmann::json record = {{"actor_id", actor}, {"event_id", event}, {"shot_index", shot},
                                         {"tick", tick}, {"start", start}, {"end", end},
                                         {"hit", actorHit ? "actor" : surface ? "surface" : "none"}};
                if (surface)
                    record["surface"] = *surface;
                if (!sound.empty())
                    record["sound_alias"] = sound;
                shots.emplace_back(tick, record.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
            }
            catch (const std::exception& ex)
            {
                error = ex.what();
            }
        }

      private:
        static bool Finite(const std::array<float, 3>& point)
        {
            return std::ranges::all_of(point, [](float value) { return std::isfinite(value); });
        }

        template <class MakeRecord>
        void ObserveEngineEvent(std::optional<SceneObject> category, MakeRecord makeRecord)
        {
            if (!active)
                return;
            std::scoped_lock lock(mutex);
            if (!active || !error.empty() || (category && !options[static_cast<std::size_t>(*category)]))
                return;
            try
            {
                queuedEngineEvents.push_back(makeRecord().dump());
            }
            catch (const std::exception& ex)
            {
                error = ex.what();
            }
        }

        struct Pending
        {
            SceneObject kind;
            Entity entity;
        };

        static bool InCameraFrame(const Frame& frame, const Entity& entity)
        {
            // Keep rigs that cross an edge, even if no single joint is in view.
            // The padding covers mesh extending a short distance beyond its joints.
            std::array<bool, 5> inside{};
            constexpr double padding = 16.0;
            for (const auto& model : entity.models)
                for (const auto& bone : model.bones)
                {
                    const double dx = bone.pose[0] - frame.camera[1];
                    const double dy = bone.pose[1] - frame.camera[2];
                    const double dz = bone.pose[2] - frame.camera[3];
                    const auto dot = [&](std::size_t i) {
                        return dx * frame.cameraAxes[i] + dy * frame.cameraAxes[i + 1] + dz * frame.cameraAxes[i + 2];
                    };
                    const auto depth = dot(0);
                    const auto horizontal = dot(3);
                    const auto vertical = dot(6);
                    const auto halfWidth = depth * frame.projection.tanHalfHorizontal + padding;
                    const auto halfHeight = depth * frame.projection.tanHalfVertical + padding;
                    inside[0] |= depth > 0;
                    inside[1] |= horizontal >= -halfWidth;
                    inside[2] |= horizontal <= halfWidth;
                    inside[3] |= vertical >= -halfHeight;
                    inside[4] |= vertical <= halfHeight;
                    if (inside[0] && inside[1] && inside[2] && inside[3] && inside[4])
                        return true;
                }
            return false;
        }

        std::mutex mutex;
        std::atomic_bool active = false;
        std::atomic_bool captureSprites = false;
        std::atomic<std::uint64_t> spriteFrame = 0;
        bool supported = false;
        decltype(SceneExportSettings::objects) options{};
        std::string error;
        std::filesystem::path destination;
        std::optional<Frame> camera;
        bool playersInCameraOnly = false;
        std::array<std::uint64_t, static_cast<std::size_t>(SceneObject::Count)> samples{};
        std::map<std::pair<std::uint8_t, int>, Pending> scene;
        // A shot may occur on a settle frame. Keep it until the capture accepts its next sample.
        std::vector<std::pair<std::uint32_t, std::string>> shots;
        std::vector<std::string> queuedEngineEvents;
        std::map<int, std::string> brushes, lastBrushes;
        std::vector<Sprite> sprites;
        std::ofstream spriteOutput;
        workbench::capture::AnimationWriter writer;
    };
}
