#include "StdInclude.hpp"
#include "Lights.hpp"

#include "Addresses.hpp"
#include "Bones.hpp"
#include "Functions.hpp"
#include "Props.hpp"
#include "Components/Actors.hpp"
#include "Components/BoneCameraLogic.hpp"
#include "Components/CaptureManager.hpp"
#include "Components/LightLogic.hpp"
#include "Components/Lights.hpp"
#include "Components/Playback.hpp"
#include "D3D11.hpp"
#include "Mod.hpp"
#include "SceneSampler43.hpp"

namespace IWXMVM::T6::Lights
{
    namespace
    {
        namespace LightLogic = Components::LightLogic;

        constexpr float PLACE_AHEAD = 120.0f;

        std::optional<std::uint32_t> sceneGeneration;
        std::vector<Types::Actor> scene;
        // where each light on a bone was put last, eased toward its bone with its Steady, and the tick it was at
        struct Followed
        {
            LightLogic::Placed placed;
            std::uint32_t tick;
        };
        std::map<std::uint32_t, Followed> followed;
        std::optional<std::uint32_t> lastTick;
        bool wasCapturing = false;
        bool loggedFirst = false;

        // the linear colour back to the sRGB the game's call takes (it makes it linear again, as LightLogic::ToLinear)
        float ToGamma(float linear)
        {
            linear = std::clamp(linear, 0.0f, 1.0f);
            return linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
        }

        void AddOmni(const LightLogic::State& state, glm::vec3 position)
        {
            typedef void(__cdecl * R_AddOmniLightToScene_t)(const float* origin, float radius, float r, float g, float b,
                                                            float intensity);
            const auto R_AddOmniLightToScene =
                reinterpret_cast<R_AddOmniLightToScene_t>(GetGameAddresses().R_AddOmniLightToScene());
            // its colour at its brightest channel 1, that channel as the intensity
            const auto brightest = std::max({state.color.r, state.color.g, state.color.b});
            if (brightest <= 0.0f || state.radius <= 0.0f)
                return;
            const auto color = state.color / brightest;
            R_AddOmniLightToScene(&position.x, state.radius, ToGamma(color.r), ToGamma(color.g), ToGamma(color.b),
                                  brightest);
        }
        void AddSpot(const LightLogic::State& state, const LightLogic::Placed& placed)
        {
            typedef void(__cdecl * R_AddSpotLightToScene_t)(const float* origin, const float* axis, float radius,
                                                            float innerFraction, float startRadius, float endRadius,
                                                            float r, float g, float b, float intensity,
                                                            const void* def);
            const auto R_AddSpotLightToScene =
                reinterpret_cast<R_AddSpotLightToScene_t>(GetGameAddresses().R_AddSpotLightToScene());
            const auto brightest = std::max({state.color.r, state.color.g, state.color.b});
            if (brightest <= 0.0f || state.radius <= 0.0f || glm::length(placed.direction) < 0.001f)
                return;
            const auto color = state.color / brightest;

            // its axes: forward along its aim, then its side and up
            const auto forward = glm::normalize(placed.direction);
            auto side = glm::cross(glm::vec3(0.0f, 0.0f, 1.0f), forward);
            if (glm::length(side) < 0.001f)
                side = glm::vec3(0.0f, 1.0f, 0.0f);
            side = glm::normalize(side);
            const auto up = glm::cross(forward, side);
            const float axis[9] = {forward.x, forward.y, forward.z, side.x, side.y, side.z, up.x, up.y, up.z};

            const auto halfAngle = glm::radians(std::clamp(state.cone, 2.0f, 170.0f) * 0.5f);
            const auto endRadius = state.radius * std::tan(halfAngle);
            const auto innerFraction = std::clamp(1.0f - state.softness, 0.0f, 0.99f);
            R_AddSpotLightToScene(&placed.position.x, axis, state.radius, innerFraction, 0.0f, endRadius,
                                  ToGamma(color.r), ToGamma(color.g), ToGamma(color.b), brightest, nullptr);
        }

        struct ViewGunFrame
        {
            std::int32_t player;
            std::uint32_t tick;
            std::map<std::uint32_t, Types::TargetBone> bones;
        };
        std::optional<ViewGunFrame> viewGunFrame;

        std::optional<Types::TargetBone> FindViewBone(const std::optional<ViewGunFrame>& viewGun, std::uint32_t id)
        {
            if (viewGun)
                if (const auto bone = viewGun->bones.find(id); bone != viewGun->bones.end())
                    return bone->second;
            return std::nullopt;
        }

        LightLogic::Placed PlaceFollowed(const Types::Actor& actor, std::uint32_t tick,
                                         std::optional<Types::TargetBone> viewGun = std::nullopt)
        {
            auto placed = LightLogic::Place(actor);
            if (const auto& follow = actor.light->follow)
            {
                if (const auto bone = viewGun ? viewGun : Mod::GetGameInterface()->GetTargetBone(follow->target, follow->bone))
                {
                    const auto target = LightLogic::Place(actor, bone->position, bone->axes, bone->yaw);
                    const auto [entry, fresh] = followed.try_emplace(actor.light->id, Followed{target, tick});
                    auto& last = entry->second;
                    // (eased over its Steady as the film plays on; without one, or after a jump back or far ahead,
                    // straight there; paused, as it was)
                    if (!fresh && follow->steady <= 0.0f)
                        last.placed = target;
                    else if (!fresh && tick != last.tick)
                    {
                        if (tick > last.tick && tick - last.tick < 500)
                        {
                            const auto weight = 1.0f - std::exp(-static_cast<float>(tick - last.tick) / 1000.0f /
                                                                follow->steady);
                            last.placed.position = glm::mix(last.placed.position, target.position, weight);
                            const auto direction = glm::mix(last.placed.direction, target.direction, weight);
                            last.placed.direction =
                                glm::length(direction) > 0.001f ? glm::normalize(direction) : target.direction;
                        }
                        else
                            last.placed = target;
                    }
                    last.tick = tick;
                    placed = last.placed;
                }
                else if (const auto last = followed.find(actor.light->id); last != followed.end())
                    placed = last->second.placed;
            }
            return placed;
        }

        void SubmitLight(const Types::Actor& actor, const LightLogic::State& placedState,
                         const LightLogic::Placed& placed, std::vector<D3D11::VolumeLight>& volume, bool& spotUsed)
        {
            const auto* state = &placedState;
            {
                const bool spot = state->kind == Types::LightKind::Spot && glm::length(placed.direction) > 0.001f;
                volume.push_back({.position = placed.position,
                                  .radius = state->radius,
                                  .color = glm::vec3(state->color) / std::max({state->color.r, state->color.g,
                                                                               state->color.b, 0.0001f}),
                                  .intensity = std::max({state->color.r, state->color.g, state->color.b}),
                                  .direction = spot ? glm::normalize(placed.direction) : glm::vec3(0.0f, 0.0f, 1.0f),
                                  .cone = spot ? state->cone : 0.0f,
                                  .softness = state->softness});
            }
            if (state->kind == Types::LightKind::Spot && !spotUsed)
            {
                spotUsed = true;
                AddSpot(*state, placed);
            }
            else if (state->kind == Types::LightKind::Spot && glm::length(placed.direction) > 0.001f)
            {
                // (a point light a third of the way along the beam, as wide as the cone is there and a little more)
                auto point = *state;
                const auto& follow = actor.light->follow;
                if (follow && follow->distance > 0.0f)
                {
                    // (one set back from a bone: at the bone, reaching as far past it as its Radius says)
                    point.radius = std::max(state->radius - follow->distance, 8.0f);
                    AddOmni(point, placed.position + glm::normalize(placed.direction) * follow->distance);
                    return;
                }
                const auto along = state->radius * 0.35f;
                const auto halfAngle = glm::radians(std::clamp(state->cone, 2.0f, 170.0f) * 0.5f);
                // (no smaller than 32 units, unless the light is: a small one keeps its own)
                point.radius = std::clamp(along * std::tan(halfAngle) * 2.0f + state->radius * 0.25f,
                                          std::min(32.0f, state->radius), state->radius);
                AddOmni(point, placed.position + glm::normalize(placed.direction) * along);
            }
            else
                AddOmni(*state, placed.position);
        }

        std::optional<Types::TargetBone> ViewGunBone(const Types::LightFollow& follow, void* object,
                                                    void* pose, unsigned models)
        {
            const auto name = follow.bone == "tag_weapon_right" ? "j_gun" : follow.bone.c_str();
            using FindString = std::uint32_t(__cdecl*)(const char*);
            const auto tag = reinterpret_cast<FindString>(GetGameAddresses().SL_FindString())(name);
            // The first model contains the arms. Auto only selects a bone present on a weapon model.
            for (unsigned i = 1; i <= models; ++i)
            {
                const auto model = i % models;
                if (model == 0 && follow.firstPerson != Types::LightFirstPerson::ViewGun)
                    break;
                float axes[3][3]{}, origin[3]{};
                if (Bones::GetWorldBone(pose, object, tag, axes, origin, model))
                {
                    const auto rotation = glm::make_mat3(&axes[0][0]);
                    const auto position = glm::make_vec3(origin);
                    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
                        return std::nullopt;
                    return Types::TargetBone{position, rotation, position,
                                            glm::degrees(std::atan2(rotation[0].y, rotation[0].x))};
                }
            }
            return std::nullopt;
        }

        // An emitter of particles: what it is at this moment by its keys, and where it was over the stretch of time its
        // particles live (one that moves puts them out from where it was), as the renderer draws them. It has no light
        // for the game: it puts nothing in its scene.
        void AddParticles(std::vector<D3D11::ParticleSystem>& out, const Types::Actor& sceneActor,
                          const LightLogic::Keys& keys, std::uint32_t tick, std::uint32_t timelineTick,
                          const std::optional<Types::TargetBone>& viewBone)
        {
            using Channel = LightLogic::Channel;
            const auto& base = *sceneActor.light;
            if (!base.particles || tick < base.start || out.size() >= D3D11::MAX_PARTICLE_SYSTEMS)
                return;
            // its values as its keys have them now (what moves and looks as it does now); those a particle is born
            // with are as they were when it was, below
            const auto light = LightLogic::ApplyKeys(base, keys, timelineTick);
            if (!light.particles)
                return;
            const auto& emitter = *light.particles;
            // (the numbering of its particles goes by its most rate, and those alive are looked for back by its most
            // life, wherever its keys have them)
            const float maxRate = LightLogic::GetMostKeyed(keys, Channel::Rate, emitter.rate);
            const double maxLife =
                static_cast<double>(LightLogic::GetMostKeyed(keys, Channel::Life, emitter.lifetime)) *
                (1.0 + LightLogic::GetMostKeyed(keys, Channel::LifeVariation, emitter.lifetimeVariation));
            const double since = (static_cast<double>(tick) - static_cast<double>(base.start)) / 1000.0;
            const double emitSeconds = (static_cast<double>(base.end) - static_cast<double>(base.start)) / 1000.0;
            // (its last ones gone)
            if (since > emitSeconds + maxLife + 0.05)
                return;
            if (light.intensity <= 0.0f)
                return;

            D3D11::ParticleSystem system;
            system.id = base.id;
            system.emitter = emitter;
            system.color = glm::clamp(light.color, 0.0f, 1.0f);
            system.brightness = std::clamp(light.intensity, 0.0f, LightLogic::MAX_INTENSITY);
            system.radius = std::clamp(light.radius, LightLogic::MIN_RADIUS, LightLogic::MAX_RADIUS);
            system.spread = std::clamp(light.cone, LightLogic::MIN_CONE, LightLogic::MAX_CONE);
            system.time = since;
            system.emitSeconds = emitSeconds;
            system.history = static_cast<float>(std::min(maxLife, since));
            system.maxRate = maxRate;
            system.maxLife = maxLife;

            // where it is, as its keys have it, and on what it follows (the bone's place now, for the whole stretch)
            const auto placeAt = [&](std::uint32_t atTimeline) {
                return LightLogic::Place(Components::Lights::WithKeyedPlacement(sceneActor, atTimeline));
            };
            std::optional<LightLogic::Placed> fixed;
            if (const auto& follow = base.follow)
            {
                if (const auto bone = viewBone ? viewBone : Mod::GetGameInterface()->GetTargetBone(follow->target, follow->bone))
                {
                    fixed = LightLogic::Place(Components::Lights::WithKeyedPlacement(sceneActor, timelineTick),
                                              bone->position, bone->axes, bone->yaw);
                    followed[base.id] = Followed{*fixed, tick};
                }
                else if (const auto last = followed.find(base.id); last != followed.end())
                    fixed = last->second.placed;
                else
                    return;
            }
            const bool moves = !keys[static_cast<std::size_t>(Channel::Position)].empty() ||
                               !keys[static_cast<std::size_t>(Channel::Aim)].empty();
            LightLogic::Placed now = fixed ? *fixed : placeAt(timelineTick);
            for (int i = 0; i < D3D11::PARTICLE_PATH_SAMPLES; ++i)
            {
                auto placed = now;
                if (!fixed && moves && i + 1 < D3D11::PARTICLE_PATH_SAMPLES)
                {
                    const double along = 1.0 - static_cast<double>(i) / (D3D11::PARTICLE_PATH_SAMPLES - 1);
                    const double at = std::max(since - system.history * along, 0.0);
                    const auto actorTick = static_cast<std::uint32_t>(
                        std::llround(static_cast<double>(base.start) + at * 1000.0));
                    placed = placeAt(Components::Playback::ActorToTimelineTick(actorTick));
                }
                system.path[i] = placed.position;
                system.aim[i] = glm::length(placed.direction) > 0.001f ? glm::normalize(placed.direction)
                                                                      : glm::vec3(0.0f, 0.0f, 1.0f);
            }

            // what each is born with, as its keys had it at each of those moments
            const bool bornKeyed = std::ranges::any_of(
                std::array{Channel::Radius, Channel::Cone, Channel::Rate, Channel::Life, Channel::LifeVariation,
                           Channel::Speed, Channel::SpeedVariation, Channel::Size, Channel::SizeVariation},
                [&](Channel channel) { return !keys[static_cast<std::size_t>(channel)].empty(); });
            for (int i = 0; i < D3D11::PARTICLE_PATH_SAMPLES; ++i)
            {
                auto then = light;
                if (bornKeyed && i + 1 < D3D11::PARTICLE_PATH_SAMPLES)
                {
                    const double along = 1.0 - static_cast<double>(i) / (D3D11::PARTICLE_PATH_SAMPLES - 1);
                    const double at = std::max(since - system.history * along, 0.0);
                    const auto actorTick = static_cast<std::uint32_t>(
                        std::llround(static_cast<double>(base.start) + at * 1000.0));
                    then = LightLogic::ApplyKeys(base, keys, Components::Playback::ActorToTimelineTick(actorTick));
                }
                const auto& born = *then.particles;
                system.birth[i] = {.life = born.lifetime,
                                   .lifeVariation = born.lifetimeVariation,
                                   .speed = born.speed,
                                   .speedVariation = born.speedVariation,
                                   .size = born.size,
                                   .sizeVariation = born.sizeVariation,
                                   .rate = maxRate > 0.0f ? born.rate / maxRate : 0.0f,
                                   .spread = then.cone,
                                   .radius = then.radius};
            }

            // the floor: what is under it, looked for straight down (or this far below it)
            if (emitter.bounce)
            {
                if (!emitter.fixedFloor)
                    if (const auto hit = Functions::TraceMap(now.position + glm::vec3(0.0f, 0.0f, 4.0f),
                                                             now.position - glm::vec3(0.0f, 0.0f, 6000.0f)))
                        system.floorZ = hit->z;
                if (!system.floorZ)
                    system.floorZ = now.position.z - emitter.floorDrop;
            }
            out.push_back(std::move(system));
        }
    }  // namespace

    void OnFilmStarted()
    {
        // (the catalog is the props', Props::OnFilmStarted)
        followed.clear();
        viewGunFrame.reset();
        // (the lights of the film before, and the generation they were read at: this film's scene is read again)
        sceneGeneration.reset();
        scene.clear();
        loggedFirst = false;
        lastTick.reset();
    }

    void AddToScene(std::optional<std::int32_t> firstPersonClient)
    {
        auto viewGun = std::exchange(viewGunFrame, std::nullopt);
        if (viewGun && (!firstPersonClient || viewGun->player != *firstPersonClient ||
                        viewGun->tick != Mod::GetGameInterface()->GetDemoInfo().gameTick))
            viewGun.reset();
        // what's put in the scene goes where the line from the camera (or down from it, to drop it to the ground)
        // first hits the map; a light in front of the camera, in the air (core moves it there: see
        // Components::Actors::Place)
        for (const auto& request : Components::Actors::TakePlacementRequests())
        {
            // (Clip to nearest ground: where the game finds none, it stays)
            if (request.clip)
            {
                if (const auto ground = Functions::FindNearestGround(request.origin))
                    Components::Actors::Place(request, *ground);
                continue;
            }
            const auto actor = Components::Actors::GetActor(request.id);
            const bool light = actor && actor->light;
            // (a picture lies flat on what the line hits: which way that faces, from two more lines just beside it;
            // where those land on something else, an edge, it faces back along the line; an emitter of particles goes
            // there too, and points out of it)
            if (actor && ((actor->placedProp && actor->placedProp->IsImage()) ||
                          (actor->light && actor->light->particles)))
            {
                const auto along = glm::length(request.direction) > 0.0f ? glm::normalize(request.direction)
                                                                         : glm::vec3(1.0f, 0.0f, 0.0f);
                auto side = glm::cross(along, glm::vec3(0.0f, 0.0f, 1.0f));
                side = glm::length(side) < 0.001f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::normalize(side);
                const auto above = glm::cross(side, along);
                const auto hit = Functions::FindPlace(request.origin, along, PLACE_AHEAD);
                const auto beside = Functions::FindPlace(request.origin, along + side * 0.004f, PLACE_AHEAD);
                const auto over = Functions::FindPlace(request.origin, along + above * 0.004f, PLACE_AHEAD);
                auto normal = glm::cross(beside - hit, over - hit);
                const auto reach = glm::distance(hit, request.origin);
                const bool sameSurface = glm::length(normal) > 1e-8f &&
                                         std::abs(glm::distance(beside, request.origin) - reach) < reach * 0.05f + 1.0f &&
                                         std::abs(glm::distance(over, request.origin) - reach) < reach * 0.05f + 1.0f;
                normal = sameSurface ? glm::normalize(normal) : -along;
                if (glm::dot(normal, along) > 0.0f)
                    normal = -normal;
                Components::Actors::Place(request, hit, normal);
                continue;
            }
            Components::Actors::Place(request, light ? request.origin + glm::normalize(request.direction) * PLACE_AHEAD
                                                     : Functions::FindPlace(request.origin, request.direction,
                                                                            PLACE_AHEAD));
        }

        if (const auto generation = Components::Actors::GetGeneration(); sceneGeneration != generation)
        {
            sceneGeneration = generation;
            scene = Components::Actors::GetActors();
            followed.clear();
            viewGun.reset();
        }
        // the people of the scene, for the weather to leave out of the wetness it lays over the ground and to lay the snow
        // on as a dusting (their depth is a low poly mesh, whose flat faces took it as patches): each one's pelvis; and
        // whether the view is a first-person one, with the player's hands and gun close in front of it. All of them, the
        // actors first (a demo's own players can fill the weather's room by themselves: it keeps the ones nearest the camera)
        if (D3D11::WeatherNeedsPeople())
        {
            constexpr std::size_t MOST_PEOPLE = 96;
            std::vector<glm::vec3> people;
            const auto pelvis = [&](const Types::BoneCameraTarget& target) {
                if (people.size() < MOST_PEOPLE)
                    if (const auto bone = Mod::GetGameInterface()->GetTargetBone(target, "j_mainroot"))
                        people.push_back(bone->position);
            };
            for (const auto& actor : Components::Actors::GetActors())
                if (!actor.models.empty() && !actor.hidden)
                    pelvis({Types::BoneCameraTargetKind::Actor, static_cast<std::int32_t>(actor.id)});
            const auto actorsFound = people.size();
            for (std::int32_t client = 0; client < 18; ++client)
                pelvis({Types::BoneCameraTargetKind::Player, client});
            // (for the log, when it changes: whether the actors are among the people it is told of)
            static std::pair<std::size_t, std::size_t> told{9999, 9999};
            if (told != std::pair{actorsFound, people.size() - actorsFound})
            {
                told = {actorsFound, people.size() - actorsFound};
                LOG_DEBUG("T6: the weather is told of the pelvis of {} actors and {} players", told.first, told.second);
            }
            D3D11::SetWeatherPeople(std::move(people), firstPersonClient.has_value());
        }
        if (std::ranges::none_of(scene, [](const Types::Actor& actor) { return actor.light.has_value(); }))
        {
            D3D11::SetVolumeLights({});
            D3D11::SetParticleSystems({});
            return;
        }

        // (for finding why lights don't show: what was added, and the scene's count after, every 3 s)
        static ULONGLONG lastReport = 0;
        std::string report;
        const bool reporting = GetTickCount64() - lastReport > 3000;
        if (reporting)
            lastReport = GetTickCount64();
        // the game draws one spot light a frame (more are added to its list, but only one lights anything), so the
        // first spot is a spot and the others are drawn as point lights where their beams land, as near as it goes
        bool spotUsed = false;
        std::vector<D3D11::VolumeLight> volume;
        std::vector<D3D11::ParticleSystem> particleSystems;
        const auto tick = Components::Playback::GetActorTick();
        const auto timelineTick = Components::Playback::GetTimelineTick();
        const bool capturing = Components::CaptureManager::Get().IsCapturing();
        if ((capturing && !wasCapturing) ||
            (lastTick && (timelineTick < *lastTick ||
                          timelineTick - *lastTick > Components::BoneCameraLogic::MAX_STEADY_STEP)))
            followed.clear();
        wasCapturing = capturing;
        lastTick = timelineTick;
        const auto keys = Components::Lights::GetKeys();
        for (const auto& sceneActor : scene)
        {
            if (!sceneActor.light || sceneActor.hidden)
                continue;
            const auto viewBone = FindViewBone(viewGun, sceneActor.light->id);
            // (an emitter of particles: the renderer's, no light of the game's)
            if (sceneActor.light->particles)
            {
                const auto own = keys ? keys->find(sceneActor.light->id) : decltype(keys->end()){};
                AddParticles(particleSystems, sceneActor, keys && own != keys->end() ? own->second : LightLogic::Keys{},
                             tick, timelineTick, viewBone);
                continue;
            }
            const auto found = keys ? keys->find(sceneActor.light->id) : decltype(keys->end()){};
            auto state = LightLogic::GetState(
                sceneActor, keys && found != keys->end() ? found->second : LightLogic::Keys{}, tick, timelineTick);
            if (!state)
            {
                if (reporting)
                    report += std::format(" [{}: no state at this tick]", sceneActor.name);
                continue;
            }

            const auto actor = Components::Lights::WithKeyedPlacement(sceneActor, timelineTick);
            // (set back from a bone: its Radius is how far past the bone it reaches, so it lights the body and not
            // what's behind it)
            auto reach = *state;
            if (const auto& follow = actor.light->follow; follow && follow->distance > 0.0f)
                reach.radius = follow->distance + state->radius;
            state = reach;
            const auto placed = PlaceFollowed(actor, tick, viewBone);
            if (!loggedFirst)
            {
                loggedFirst = true;
                LOG_DEBUG("T6: adding light {} at ({:.0f}, {:.0f}, {:.0f}), radius {:.0f}", actor.name,
                          placed.position.x, placed.position.y, placed.position.z, state->radius);
            }
            if (reporting)
                report += std::format(" [{} {} at ({:.0f}, {:.0f}, {:.0f}) radius {:.0f} colour ({:.2f}, {:.2f}, {:.2f})]",
                                      actor.name, state->kind == Types::LightKind::Spot ? "spot" : "omni",
                                      placed.position.x, placed.position.y, placed.position.z, state->radius,
                                      state->color.r, state->color.g, state->color.b);
            SubmitLight(actor, *state, placed, volume, spotUsed);
        }
        D3D11::SetVolumeLights(std::move(volume));
        D3D11::SetParticleSystems(std::move(particleSystems));
        if (reporting)
            LOG_DEBUG("T6: lights added this frame:{}; the scene's lights now {}, r_dlightLimit {}", report,
                      *reinterpret_cast<const int*>(0x3553BFC),
                      Functions::GetDvarNumber("r_dlightLimit").value_or(-1.0f));
    }
    void OnViewGunSubmitted(void* object, void* pose)
    {
        const auto followsViewGun = [](const Types::Actor& actor) {
            return !actor.hidden && actor.light && actor.light->follow &&
                   actor.light->follow->target.kind == Types::BoneCameraTargetKind::Player &&
                   actor.light->follow->firstPerson != Types::LightFirstPerson::Body;
        };
        if (std::ranges::none_of(scene, followsViewGun) || !GR::Readable(pose, 3) || !GR::Readable(object, 11))
            return;
        const auto models = static_cast<const std::uint8_t*>(object)[9];
        const auto player = Mod::GetGameInterface()->GetFollowedPlayer();
        if (!player || models == 0 || models > 64)
            return;
        // Redacted submits the view gun before CG_CalcViewValues on the main view path.
        // Save the resolved transforms. The engine owns the DObj and pose pointers.
        ViewGunFrame frame{*player, Mod::GetGameInterface()->GetDemoInfo().gameTick, {}};
        for (const auto& actor : scene)
            if (followsViewGun(actor) && actor.light->follow->target.id == *player)
                if (const auto bone = ViewGunBone(*actor.light->follow, object, pose, models))
                    frame.bones.emplace(actor.light->id, *bone);
        if (!frame.bones.empty())
            viewGunFrame = std::move(frame);
    }
}  // namespace IWXMVM::T6::Lights
