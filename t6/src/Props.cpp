#include "StdInclude.hpp"
#include "Configuration/PreferencesConfiguration.hpp"
#ifdef IRIS_RT
#include "D3D11.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <string_view>
#endif
#include "Props.hpp"
#include "CampaignModels.hpp"
#include "LeftHand.hpp"
#include "MapCharacters.hpp"

#include <intrin.h>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <unordered_map>

#include "Addresses.hpp"
#include "Functions.hpp"
#include "Components/DvarControls.hpp"
#include "Bones.hpp"
#include "Structures.hpp"
#include "Theater.hpp"
#include "Components/ExternalPropPath.hpp"
#include "Components/ExternalPropRenderer.hpp"
#include "Components/Actors.hpp"
#include "Components/ReloadProfiles.hpp"
#include "Components/Playback.hpp"
#include "Components/Props.hpp"
#include "Components/Loadouts.hpp"
#include "Components/ActorLogic.hpp"
#include "Components/PoseLogic.hpp"
#include "Components/Rendering.hpp"
#include "Components/KillstreakLogic.hpp"
#include "Components/DropLogic.hpp"
#include "Components/GrenadeLogic.hpp"
#include "SceneSampler43.hpp"
#include "UpperBodyOverlay.hpp"
#include "Components/VehicleLogic.hpp"
#include "Components/CharacterLogic.hpp"
#include "Components/CameraManager.hpp"
#include "Utilities/MathUtils.hpp"
#include "Mod.hpp"
#include "Components/Tracking.hpp"
#include "D3D11.hpp"
#include "Lights.hpp"
#include "Utilities/HookManager.hpp"

namespace IWXMVM::T6::Props
{
    namespace
    {
        // the assets (T6's XAssetType: xmodelpieces, physpreset, physconstraints, destructibledef, xanim, xmodel, ...
        // col_map_mp at 12, from the names at 0xD4A8F0)
        constexpr std::int32_t ASSET_TYPE_XMODEL = 5;
        constexpr std::int32_t ASSET_TYPE_MATERIAL = 6;
        constexpr std::int32_t ASSET_TYPE_IMAGE = 8;
        constexpr std::int32_t ASSET_TYPE_CLIPMAP_MP = 12;
        constexpr std::size_t DB_HASH_TABLE_SIZE = 0x9600;
        struct XAssetEntry
        {
            std::int32_t type;
            const void* header;
            std::uint8_t zoneIndex;
            std::uint8_t inuse;
            std::uint16_t nextHash;
            std::uint16_t nextOverride;
            std::uint16_t usageFrame;
        };
        static_assert(sizeof(XAssetEntry) == 16);

        // an XModel: its name first, its bones' count at +4 (XModelNumBones, 0x4C2B40)
        constexpr std::size_t XMODEL_NUM_BONES = 4;
        // DObjCreate (0x8DB490) drops out of the film (Com_Error, ERR_DROP) with a DObj whose models have more in all
        constexpr std::uint32_t MAX_DOBJ_BONES = 160;

        // DObjModel_s: the model, the bone it hangs on and its model, whether it collides, an offset and angles
        struct DObjModel
        {
            const void* model = nullptr;
            std::uint16_t boneName = 0;
            std::uint16_t parentModel = 0;
            bool ignoreCollision = false;
            float position[3]{};
            float angles[3]{};
        };
        static_assert(sizeof(DObjModel) == 0x24);

        // the handles props take, from the top of the client's entities (cg_entities, Structures::centity_t: those the
        // game gives its own client entities start well under them). The DObj handle above them, 1792, is the first
        // person gun's, which has no entity.
        constexpr std::int32_t TOP_HANDLE = Structures::MAX_CLIENT_ENTITIES - 1;
        constexpr std::int32_t MAX_HANDLES = 64;
        static_assert(MAX_HANDLES <= 64);
        // which of those handles have a DObj of ours (bit TOP_HANDLE - handle), for the effects' thread
        std::atomic<std::uint64_t> ownHandles = 0;
        bool IsOwnHandle(std::int32_t handle)
        {
            return handle <= TOP_HANDLE && handle > TOP_HANDLE - MAX_HANDLES &&
                   (ownHandles.load(std::memory_order_relaxed) >> (TOP_HANDLE - handle) & 1);
        }
        // how far each of those moved since the frame before (its pose's origin), for the effects bolted to it: the
        // game finds where their bones are before we move our models for the frame, so they'd be a frame behind
        // (at 7000 units a second, a jet's afterburner well behind its nozzles)
        std::array<std::array<std::atomic<float>, 3>, MAX_HANDLES> handleLead{};
        void SetHandleLead(std::int32_t handle, const float (&lead)[3])
        {
            if (handle <= TOP_HANDLE && handle > TOP_HANDLE - MAX_HANDLES)
                for (int k = 0; k < 3; ++k)
                    handleLead[TOP_HANDLE - handle][k].store(lead[k], std::memory_order_relaxed);
        }
        void MarkOwnHandle(std::int32_t handle)
        {
            if (handle <= TOP_HANDLE && handle > TOP_HANDLE - MAX_HANDLES)
                ownHandles.fetch_or(std::uint64_t(1) << (TOP_HANDLE - handle), std::memory_order_relaxed);
        }

        // a prop's place on the ground when it's put in the scene: in front of the camera, without a trace of the map
        constexpr float PLACE_AHEAD = 120.0f;

        // the preview's key among the drawn models
        constexpr std::uint64_t PREVIEW_KEY = UINT64_MAX;
        // Actors use the low 32 bits. A held model has the same owner and a nonzero slot above it.
        std::uint64_t HeldModelKey(std::uint32_t actor, std::size_t slot)
        {
            return ((static_cast<std::uint64_t>(slot) + 1) << 32) | actor;
        }
        constexpr auto OVERLAY_ENTRY = "$iris_overlay";

        struct MaskedAnimation;
        struct OverlayPlayback
        {
            std::shared_ptr<const MaskedAnimation> mask;
            float time = 0.0f;
            float weight = 0.0f;
            bool loop = false;
        };

        struct Drawn
        {
            std::vector<std::string> models;
            std::int32_t handle = 0;
            void* obj = nullptr;
            bool drawn = false;
            // a person's animations: the tree's entries after its root, their parts, the tree, and the weights given
            // to its entries the frame before
            std::vector<std::string> animations;
            std::uint8_t* anims = nullptr;
            void* tree = nullptr;
            std::vector<float> lastWeights;
            std::shared_ptr<const MaskedAnimation> overlay;
            // its guns' camos: a WeaponCamo, its set, and the DObj's models (bits) it's on
            struct Camo
            {
                const std::uint8_t* camo;
                std::int32_t set;
                std::uint32_t mask;
            };
            std::vector<Camo> camos;
            // the left hand on the gun (LeftHand): the body's arm, found the first time it's asked for (none for a body
            // without the arm's bones), and whether the grip held the hand at the gun the time before
            bool gripLooked = false;
            std::optional<LeftHand::Rig> grip;
            bool gripHeld = false, gripTold = false;
        };
        std::map<std::uint64_t, Drawn> drawnModels;  // by actor id
        // (ownHandles as drawnModels has them now, after some went)
        void RefreshOwnHandles()
        {
            std::uint64_t mask = 0;
            for (const auto& [key, drawn] : drawnModels)
                if (drawn.handle <= TOP_HANDLE && drawn.handle > TOP_HANDLE - MAX_HANDLES)
                    mask |= std::uint64_t(1) << (TOP_HANDLE - drawn.handle);
            ownHandles.store(mask, std::memory_order_relaxed);
        }
        std::map<std::uint64_t, std::vector<std::string>> failedModels;  // by actor id: what wasn't found

        // the animations loaded (XAnimParts: numframes at +0xE, loop at +0x10, framerate at +0x30, as T5's), by name
        constexpr std::int32_t ASSET_TYPE_XANIMPARTS = 4;
        constexpr std::size_t PARTS_NUM_FRAMES = 0xE, PARTS_LOOP = 0x10, PARTS_DELTA = 0x11, PARTS_FRAMERATE = 0x30;
        constexpr std::size_t PARTS_SIZE = 0x68;  // the whole XAnimParts
        struct MaskedAnimation
        {
            const std::uint8_t* source = nullptr;
            const std::uint8_t* model = nullptr;
            std::string roots;
            std::vector<std::uint16_t> names;
            alignas(void*) std::array<std::uint8_t, PARTS_SIZE> parts{};
            bool valid = false;
        };
        std::map<std::uint32_t, std::shared_ptr<MaskedAnimation>> animationMasks;
        // WeaponCamo: the images its materials have where a camo goes, and its sets of a camo's images (20 bytes:
        // solid, pattern, the pattern's offset and scale); GfxImage's name
        constexpr std::size_t CAMO_SOLID_BASE = 4, CAMO_PATTERN_BASE = 8, CAMO_SETS = 12, CAMO_SET_COUNT = 16,
                              CAMO_SET_SIZE = 20, IMAGE_NAME = 72;
        // and its sets of materials (8 bytes: how many, and them), for a camo that is materials of its own: each
        // (WeaponCamoMaterial, 0x2C bytes) the gun's materials it takes the place of, with the camo's for each, what
        // of the gun's material the camo's keeps (flags) and the camo's constants. A camo of these is a set number
        // from CAMO_MATERIAL_SET up.
        constexpr std::size_t CAMO_MATERIALS = 0x14, CAMO_MATERIAL_COUNT = 0x18, CAMO_MATERIAL_SET_SIZE = 8,
                              CAMO_MATERIAL_SIZE = 0x2C;
        constexpr std::int32_t CAMO_MATERIAL_SET = 1000;

        // Whether a game image's texture is one Direct3D can draw with: a Direct3D 11 object (its functions in
        // d3d11.dll). An image the game hasn't loaded has something else there (what to load it from), as a camo
        // of a map pack that isn't installed: drawn with, it stopped the game.
        bool IsDrawableTexture(const void* texture)
        {
            static const auto d3d11 = GetModuleHandleW(L"d3d11.dll");
            MEMORY_BASIC_INFORMATION memory{};
            constexpr DWORD READABLE = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                                       PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
            if (!texture || !d3d11 || VirtualQuery(texture, &memory, sizeof(memory)) == 0 ||
                memory.State != MEM_COMMIT || !(memory.Protect & READABLE) || (memory.Protect & PAGE_GUARD))
                return false;
            const auto table = *static_cast<const void* const*>(texture);
            return table && VirtualQuery(table, &memory, sizeof(memory)) != 0 && memory.AllocationBase == d3d11;
        }
        constexpr std::uint32_t MAX_ROOT_MOTION_STEPS = 64;
        std::map<std::string, const std::uint8_t*, std::less<>> animationParts;
        // the models loaded, by name; with animationParts, what the browser's previews read on the render thread:
        // changed under catalogMutex alone (and not read while a pack loads)
        std::map<std::string, const std::uint8_t*, std::less<>> modelPointers;
        // (the same for any thread: the prop browser's pictures, see GetModelMesh)
        std::shared_mutex meshModelsMutex;
        std::map<std::string, const std::uint8_t*, std::less<>> meshModels;
        std::shared_mutex catalogMutex;
        std::atomic<bool> packBusy = false;

        // The animation packs' animations (read below, ReadPackedAnimations) are hundreds of megabytes of data, and a
        // game of 32 bits has 4 GB of address space to hold all it has, the editor's and the drivers' with it: a film
        // that read them all had a few hundred megabytes of it left, which a long edit ran out of. So each is listed
        // by its name, its XAnimParts' header and its bones' names, and the arrays of its data are read from its
        // pack's file when something plays it. An AnimationDataUse keeps the data of those it's given in memory while
        // it lasts (to decode them, or to measure them in a tree that's freed with it); an actor's tree and a mask
        // keep theirs for good (PinAnimationData: the game reads it each frame), until the pack is read again.
        class AnimationDataUse
        {
        public:
            AnimationDataUse() = default;
            AnimationDataUse(const AnimationDataUse&) = delete;
            AnimationDataUse& operator=(const AnimationDataUse&) = delete;
            ~AnimationDataUse();
            // (nothing for an animation the game has loaded itself)
            void Add(const std::uint8_t* parts);

        private:
            std::vector<const std::uint8_t*> held;
        };
        void PinAnimationData(const std::uint8_t* parts);
        // the packs' files kept open while this lasts, for what reads many animations (else each read opens its pack)
        class PackFilesOpen
        {
        public:
            PackFilesOpen();
            PackFilesOpen(const PackFilesOpen&) = delete;
            PackFilesOpen& operator=(const PackFilesOpen&) = delete;
            ~PackFilesOpen();
        };

        float GetDuration(const std::uint8_t* parts)
        {
            const auto frames = *reinterpret_cast<const std::uint16_t*>(parts + PARTS_NUM_FRAMES);
            const auto rate = *reinterpret_cast<const float*>(parts + PARTS_FRAMERATE);
            return rate > 0.0f && std::isfinite(rate) ? static_cast<float>(frames) / rate : 0.0f;
        }

        // the anim trees: XAnim_s (T6's, XAnimCreateAnims 0x5CDFE0: the debug name, its size, ... the debug names of
        // its entries at +0x10, its entries of 16 bytes from +0x14), made and freed with these
        constexpr std::size_t XANIM_ENTRIES = 0x14, XANIM_ENTRY_SIZE = 0x10, XANIM_ENTRY_PARTS = 0xC,
                              XANIM_DEBUG_NAMES = 0x10;
        constexpr std::uint32_t ROOT_INDEX = 0, FIRST_CLIP_INDEX = 1;
        constexpr std::size_t MAX_ANIMATIONS = 48;
        // XAnimSetGoalWeight takes a weight under 0.001 for 0: weights are given a hundred times as they are, the same
        // to the game, which blends by their ratio (as T5's actors)
        constexpr float WEIGHT_SCALE = 100.0f;

        void* __cdecl Alloc(int size)
        {
            return std::calloc(1, static_cast<std::size_t>(size));
        }
        void __cdecl Free(void* pointer, int)
        {
            std::free(pointer);
        }
        typedef void*(__cdecl* Alloc_t)(int size);
        typedef void(__cdecl* Free_t)(void* pointer, int size);

        std::map<std::uint32_t, std::string> lastShown;  // what each actor showed, for the log

        // the floor an actor an animation carries was on at moments of its way (actor, tick), while the actors are as
        // they were (PlaceActor)
        std::map<std::pair<std::uint32_t, std::int64_t>, float> walkedHeights;
        // (each actor's as it was when its heights were walked, and what the animations measured then: one that is
        // changed, as one moved with the gizmo is each frame, has its own walked again, not those of the others)
        struct WalkedFor
        {
            Types::Actor actor;
            std::uint32_t measured = 0;
            const void* catalog = nullptr;
        };
        std::map<std::uint32_t, WalkedFor> walkedFor;
        // the ground at places around actors that keep to it (actor and place: the height looked from, the ground
        // found; PlaceActor)
        std::unordered_map<std::uint64_t, std::pair<float, float>> groundCells;
        // the ground heights last worked out, by actor (for the editor's ring, drawn from another thread)
        std::mutex groundHeightsMutex;
        std::map<std::uint32_t, std::pair<std::uint32_t, float>> groundHeights;
        // Where an actor stands at a tick: as core places it, and on a path that keeps to the ground (Snap to
        // ground) on the ground below where it walks, wherever that goes up or down between the path's points:
        // stairs, ramps, a kerb. The ground is what the map has under the path there (looked for from a step above
        // it, so a floor the line dips under is still found, down to well below it); its height is taken over a
        // stretch of the walk around the tick, so a flight of stairs is a slope under the feet and a kerb
        // is stepped up, not jumped. Where the map has nothing below, the path's own height.
        Types::ActorPlacement PlaceActor(const Types::Actor& actor, std::uint32_t tick, bool rests = true)
        {
            auto placement = Components::Actors::EvaluatePlacement(actor, tick);
            // (one that stands where it was put is moved only by its clips, those whose animation carries it along:
            // it keeps the height it was given over the ground it was put on, and goes up and down with the ground
            // from there)
            const bool carried = actor.movement == Types::ActorMovement::Still;
            if ((actor.movement != Types::ActorMovement::Path && !carried) || !actor.followGround)
                return placement;
            const auto given = placement.position;
            if (carried && glm::distance(glm::vec2(given), glm::vec2(actor.position)) < 0.01f)
                return placement;
            // (where it stands at the many ticks asked of below: its clips' facts worked out once for them, not at each (a
            // walk along a long animation asks for hundreds a frame while it is moved), when first asked)
            std::optional<ActorLogic::Placer> placer;
            const auto placedAtTick = [&](std::int64_t when) {
                if (!placer)
                    placer = Components::Actors::MakePlacer(actor);
                return (*placer)(static_cast<std::uint32_t>(std::max<std::int64_t>(when, 0)));
            };
            constexpr float STEP_UP = 40.0f, REACH_DOWN = 1024.0f;
            // (a path's line between two points runs straight, so on a flight of stairs it is well under the steps
            // by the middle: when no ground is within a step of the line, it's looked for from higher above too,
            // and the nearest to the line is the one walked on)
            constexpr std::array<float, 4> FROM_ABOVE{STEP_UP, 96.0f, 192.0f, 384.0f};
            const auto groundAt = [&](const glm::vec3& at) {
                std::optional<float> nearest;
                for (const auto above : FROM_ABOVE)
                {
                    const auto hit = Functions::TraceMapSurface(at + glm::vec3(0.0f, 0.0f, above),
                                                                at - glm::vec3(0.0f, 0.0f, REACH_DOWN));
                    // (from inside something solid the trace ends where it began: no ground from there)
                    if (!hit || hit->point.z >= at.z + above - 0.5f)
                        continue;
                    if (!nearest || std::abs(hit->point.z - at.z) < std::abs(*nearest - at.z))
                        nearest = hit->point.z;
                    if (std::abs(*nearest - at.z) <= STEP_UP)
                        break;
                }
                return nearest.value_or(at.z);
            };
            // (kept for the frame's other askers: each asks for the same actor and tick several times)
            struct Kept
            {
                std::uint32_t generation = 0;
                std::uint32_t tick = 0;
                float height = 0.0f;
            };
            static std::map<std::uint32_t, Kept> kept;
            const auto generation = Components::Actors::GetGeneration();
            if (const auto found = kept.find(actor.id);
                found != kept.end() && found->second.generation == generation && found->second.tick == tick)
            {
                placement.position.z = found->second.height;
                return placement;
            }
            const auto finish = [&](float height) {
                placement.position.z = height;
                if (kept.size() > 512)
                    kept.clear();
                kept[actor.id] = {generation, tick, height};
                // (the tick being shown: other ticks are asked about too, for what was dropped or thrown)
                if (tick == Components::Playback::GetActorTick())
                {
                    const std::scoped_lock lock(groundHeightsMutex);
                    if (groundHeights.size() > 512)
                        groundHeights.clear();
                    groundHeights[actor.id] = {tick, height};
                }
                return placement;
            };
            // (one that has stopped stays as high as it was the moment it came to rest, however long it stands:
            // the ground is weighed along the way it was going, and that is looked for in the moments around
            // now, which go by. Before it sets off again it eases to the height it leaves at; one that has yet to
            // move at all stands at that)
            if (rests && tick > 0)
            {
                constexpr std::int64_t MOMENT = 20, FURTHEST = 5000, EASED = 500;
                const auto flatAt = [&](std::int64_t when) {
                    return glm::vec2(placedAtTick(when).position);
                };
                const auto here = glm::vec2(given);
                const auto isHere = [&](std::int64_t when) { return glm::distance(flatAt(when), here) < 0.001f; };
                const auto now = static_cast<std::int64_t>(tick);
                if (isHere(now - 1))
                {
                    struct Rest
                    {
                        std::uint32_t generation = 0;
                        glm::vec2 at{};
                        std::optional<float> height;  // as it came to rest; none when that was too long ago to find
                        std::int64_t hereUntil = 0;   // a moment it is known to stand here through
                        std::int64_t arrived = 0;     // when it came to rest (with a height)
                    };
                    static std::map<std::uint32_t, Rest> restsKept;
                    auto rest = restsKept.find(actor.id);
                    if (rest == restsKept.end() || rest->second.generation != generation ||
                        glm::distance(rest->second.at, here) >= 0.001f)
                    {
                        std::optional<float> height;
                        std::int64_t came = 0;
                        for (auto when = now - MOMENT; when > now - FURTHEST && when > 0; when -= MOMENT)
                        {
                            if (isHere(when))
                                continue;
                            auto arrived = when + 1;
                            while (!isHere(arrived))
                                ++arrived;
                            height = PlaceActor(actor, static_cast<std::uint32_t>(arrived), false).position.z;
                            came = arrived;
                            break;
                        }
                        if (restsKept.size() > 512)
                            restsKept.clear();
                        rest = restsKept.insert_or_assign(actor.id, Rest{generation, here, height, now, came}).first;
                    }
                    // when it leaves, if soon
                    std::optional<std::int64_t> leaves;
                    for (auto when = std::max(now, rest->second.hereUntil) + MOMENT;
                         when <= now + (rest->second.height ? EASED : FURTHEST); when += MOMENT)
                    {
                        if (isHere(when))
                        {
                            rest->second.hereUntil = when;
                            continue;
                        }
                        auto left = when - MOMENT + 1;
                        while (isHere(left))
                            ++left;
                        leaves = left;
                        break;
                    }
                    const auto leaving = leaves ? std::optional(PlaceActor(actor, static_cast<std::uint32_t>(*leaves),
                                                                           false)
                                                                    .position.z)
                                                : std::nullopt;
                    if (rest->second.height && leaving)
                        return finish(glm::mix(*leaving, *rest->second.height,
                                               // (a stop shorter than that: over the whole of it)
                                               glm::smoothstep(0.0f,
                                                               static_cast<float>(std::clamp<std::int64_t>(
                                                                   *leaves - rest->second.arrived, 1, EASED)),
                                                               static_cast<float>(*leaves - now))));
                    if (rest->second.height)
                        return finish(*rest->second.height);
                    if (leaving)
                        return finish(*leaving);
                }
            }
            // (one carried by an animation has no line to say which floor it is on where one is over another, the
            // stairs or the floor under them: the one it comes to on foot from where it stood, each step of the
            // way no higher than a step up from the last)
            auto origin = placement.position;
            float stoodOn = 0.0f;
            if (carried)
            {
                const auto below = [&](glm::vec2 at, float from) -> std::optional<float> {
                    const auto hit = Functions::TraceMapSurface(glm::vec3(at, from + STEP_UP),
                                                                glm::vec3(at, from - REACH_DOWN));
                    return hit && hit->point.z < from + STEP_UP - 0.5f ? std::optional(hit->point.z) : std::nullopt;
                };
                const auto start = glm::vec2(actor.position);
                stoodOn = below(start, actor.position.z).value_or(actor.position.z);
                // (the way it came: where the animation had it every few moments back to when it stood where it
                // was put, the floor at each from the floor at the one before. Kept, so a frame adds a moment)
                constexpr std::int64_t MOMENT = 20;
                constexpr int FURTHEST = 3000;
                if (walkedHeights.size() > 32768)
                {
                    walkedHeights.clear();
                    walkedFor.clear();
                }
                {
                    const auto measuredNow = Components::Actors::GetMeasuredCount();
                    const void* const catalogNow = Components::Actors::GetCatalog().get();
                    auto& walked = walkedFor[actor.id];
                    if (walked.measured != measuredNow || walked.catalog != catalogNow || !(walked.actor == actor))
                    {
                        walkedHeights.erase(
                            walkedHeights.lower_bound({actor.id, std::numeric_limits<std::int64_t>::min()}),
                            walkedHeights.upper_bound({actor.id, std::numeric_limits<std::int64_t>::max()}));
                        walked.actor = actor;
                        walked.measured = measuredNow;
                        walked.catalog = catalogNow;
                    }
                }
                const auto flatAt = [&](std::int64_t when) {
                    return glm::vec2(placedAtTick(when).position);
                };
                std::vector<std::int64_t> ahead;
                auto moment = static_cast<std::int64_t>(tick) / MOMENT * MOMENT;
                auto height = stoodOn;
                for (int back = 0; back < FURTHEST && moment >= 0; ++back, moment -= MOMENT)
                {
                    if (const auto found = walkedHeights.find({actor.id, moment}); found != walkedHeights.end())
                    {
                        height = found->second;
                        break;
                    }
                    if (glm::distance(flatAt(moment), start) < 0.01f)
                        break;
                    ahead.push_back(moment);
                }
                for (const auto when : ahead | std::views::reverse)
                {
                    height = below(flatAt(when), height).value_or(height);
                    walkedHeights[{actor.id, when}] = height;
                }
                origin.z = below(glm::vec2(given), height).value_or(height);
            }
            // (the height is the ground's over the few units around where the actor is, weighted to the middle:
            // a few stairs wide, so the steps are a slope under the feet and the actor doesn't bob on each one.
            // It is of ground, not of time: an actor waiting to set off, or stopped, is over the ground it stands
            // on, not over what its walk reaches later)
            constexpr float REACH = 24.0f, HIGHEST_LIFT = 20.0f;
            const auto placedAt = [&](std::int64_t when) {
                return placedAtTick(when).position;
            };
            // which way it goes: from where it was to where it will be, looked for further off while it stands
            glm::vec2 way(0.0f);
            float climb = 0.0f;
            // (one an animation carries wanders as it goes: the way its whole move goes, which stays the same)
            for (const std::int64_t probe :
                 carried ? std::array<std::int64_t, 3>{1600, 400, 100} : std::array<std::int64_t, 3>{100, 400, 1600})
            {
                const auto before = placedAt(static_cast<std::int64_t>(tick) - probe);
                const auto after = placedAt(static_cast<std::int64_t>(tick) + probe);
                const auto gone = glm::distance(glm::vec2(before), glm::vec2(after));
                if (gone < 1.0f)
                    continue;
                way = (glm::vec2(after) - glm::vec2(before)) / gone;
                climb = (after.z - before.z) / gone;
                break;
            }
            {
                // (the ground at places a few units apart that stay where they are, whichever way the actor goes or
                // turns, each looked at once and kept; around a spot they are weighed by how near it they are, so
                // the height moves smoothly through any move. What is more than a couple of steps over or under
                // where it walks is a wall or a crate it passes, or the drop beside a flight of stairs, not ground
                // it walks on: left out)
                constexpr float CELL = 4.0f, WALL = 18.0f, FOOT_OUT = 14.0f, FOOT_REACH = 12.0f, KEPT_WITHIN = 12.0f;
                const auto here2 = glm::vec2(placement.position);
                if (groundCells.size() > 200000)
                    groundCells.clear();
                const auto cellAt = [&](std::int32_t x, std::int32_t y) {
                    const auto spot = (glm::vec2(static_cast<float>(x), static_cast<float>(y)) + 0.5f) * CELL;
                    const auto line = origin.z + (carried ? 0.0f : climb * glm::dot(spot - here2, way));
                    const auto key = (static_cast<std::uint64_t>(actor.id & 0xFFFF) << 48) |
                                     (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x) & 0xFFFFFF) << 24) |
                                     static_cast<std::uint64_t>(static_cast<std::uint32_t>(y) & 0xFFFFFF);
                    if (const auto found = groundCells.find(key);
                        found != groundCells.end() && std::abs(found->second.first - line) < KEPT_WITHIN)
                        return found->second.second;
                    const auto height = groundAt(glm::vec3(spot, line));
                    groundCells[key] = {line, height};
                    return height;
                };
                const auto weighed = [&](glm::vec2 around, float reach, float level) {
                    float sum = 0.0f, weights = 0.0f;
                    for (auto y = static_cast<std::int32_t>(std::floor((around.y - reach) / CELL));
                         y <= static_cast<std::int32_t>(std::floor((around.y + reach) / CELL)); ++y)
                        for (auto x = static_cast<std::int32_t>(std::floor((around.x - reach) / CELL));
                             x <= static_cast<std::int32_t>(std::floor((around.x + reach) / CELL)); ++x)
                        {
                            const auto spot = (glm::vec2(static_cast<float>(x), static_cast<float>(y)) + 0.5f) * CELL;
                            const auto apart = glm::distance(spot, around) / reach;
                            if (apart >= 1.0f)
                                continue;
                            const auto weight = 0.5f + 0.5f * std::cos(apart * glm::pi<float>());
                            const auto height = cellAt(x, y);
                            sum += weight * (std::abs(height - level) > WALL ? level : height);
                            weights += weight;
                        }
                    return weights > 0.0f ? sum / weights : level;
                };
                // (where it walks: the ground under most of it, so not the floor seen between two open steps, nor
                // the top of something it brushes past)
                std::array<float, 9> under{};
                for (int spot = 0; spot < 9; ++spot)
                    under[spot] = groundAt(origin + glm::vec3(static_cast<float>(spot % 3 - 1) * 5.0f,
                                                              static_cast<float>(spot / 3 - 1) * 5.0f, 0.0f));
                std::ranges::nth_element(under, under.begin() + 4);
                const auto here = weighed(here2, REACH, under[4]);
                // (a foot lands a stride from the body, and the other leaves the ground one behind it: on a slope
                // one of those is on higher ground than the body is over, and went into it. While it walks the
                // body is as high as the highest ground a stride from it, whichever way that is: ahead up a
                // flight of stairs, beside it going up them sideways. The ground there is weighed over less than
                // the ground under the body: at the top of a flight the foot lands on the floor there, which the
                // steps behind it would pull down. And the lift comes over the first strides of a walk and goes
                // over its last, not all at once as the actor sets off)
                constexpr float WALKED_IN = 48.0f;
                constexpr std::int64_t AROUND = 1000;
                auto highestNear = here;
                for (int turn = 0; turn < 8; ++turn)
                {
                    const auto angle = glm::two_pi<float>() * static_cast<float>(turn) / 8.0f;
                    highestNear = std::max(
                        highestNear,
                        weighed(here2 + glm::vec2(std::cos(angle), std::sin(angle)) * FOOT_OUT, FOOT_REACH, here));
                }
                const auto lift = std::clamp(highestNear - here, 0.0f, HIGHEST_LIFT);
                const auto flat = glm::vec2(placement.position);
                const auto walked =
                    std::min(glm::distance(flat, glm::vec2(placedAt(static_cast<std::int64_t>(tick) - AROUND))),
                             glm::distance(flat, glm::vec2(placedAt(static_cast<std::int64_t>(tick) + AROUND))));
                const auto walking = glm::smoothstep(0.0f, WALKED_IN, walked);
                placement.position.z = here + lift * walking;
                // (and standing, where it stops or before it sets off, its feet are side by side: on a slope, or
                // across a flight of stairs, one of them is on higher ground than the middle of it, and that leg
                // went into the step. It stands as high as the ground under the higher foot, and comes to that
                // over its last strides)
                if (walking < 1.0f)
                {
                    constexpr float FEET_APART = 7.0f, HEEL = 4.0f, TOE = 6.0f, SETTLES = 4.0f;
                    constexpr std::int64_t BEYOND = 300;
                    const auto sign =
                        glm::distance(flat, glm::vec2(placedAt(static_cast<std::int64_t>(tick) + AROUND))) <
                                glm::distance(flat, glm::vec2(placedAt(static_cast<std::int64_t>(tick) - AROUND)))
                            ? 1
                            : -1;
                    const auto stands = placedAtTick(static_cast<std::int64_t>(tick) + sign * AROUND);
                    const auto settled =
                        1.0f - glm::smoothstep(0.0f, SETTLES,
                                               glm::distance(glm::vec2(stands.position),
                                                             glm::vec2(placedAt(static_cast<std::int64_t>(tick) +
                                                                                sign * (AROUND + BEYOND)))));
                    if (settled > 0.0f)
                    {
                        const auto facing = glm::vec2(std::cos(glm::radians(stands.yaw)), std::sin(glm::radians(stands.yaw)));
                        const auto side = glm::vec2(-facing.y, facing.x);
                        const auto middle = glm::vec3(glm::vec2(stands.position), origin.z);
                        const auto under = groundAt(middle);
                        auto highest = under;
                        for (const auto across : {-FEET_APART, FEET_APART})
                            for (const auto along : {-HEEL, 0.0f, TOE})
                                highest = std::max(
                                    highest, groundAt(middle + glm::vec3(side * across + facing * along, 0.0f)));
                        placement.position.z +=
                            std::clamp(highest - under, 0.0f, HIGHEST_LIFT) * (1.0f - walking) * settled;
                    }
                }
            }
            if (carried)
            {
                constexpr float CARRIED_IN = 8.0f;
                const auto gone = glm::distance(glm::vec2(given), glm::vec2(actor.position));
                placement.position.z =
                    given.z + (placement.position.z - stoodOn) * glm::smoothstep(0.0f, CARRIED_IN, gone);
            }
            return finish(placement.position.z);
        }
        // the animation browser's preview, and when it started
        std::optional<std::string> previewedAnimation;
        std::uint64_t previewStart = 0;

        // ---- The animation browser's previews: an animation's data decoded (laid out as T5's and IW3's, see T5's
        // AnimationPose.cpp; XAnimParts: its streams' counts at +4, the bones' counts by part type at +0x18,
        // randomDataShortCount +0x28, indexCount +0x2C, the bones' names +0x40, the streams from +0x44, the indices
        // +0x5C) and posed on a model's bones at rest (XModel: its bones' names at +8, parents +0xC, rotations +0x10
        // and translations +0x14 of the bones after its roots, with a stride worked out from the model)
        enum PartType
        {
            PART_TYPE_NO_QUAT,
            PART_TYPE_HALF_QUAT,
            PART_TYPE_FULL_QUAT,
            PART_TYPE_HALF_QUAT_NO_SIZE,
            PART_TYPE_FULL_QUAT_NO_SIZE,
            PART_TYPE_SMALL_TRANS,
            PART_TYPE_TRANS,
            PART_TYPE_TRANS_NO_SIZE,
            PART_TYPE_NO_TRANS,
            PART_TYPE_ALL,
        };

        struct Track
        {
            std::vector<std::uint16_t> frames;
            std::vector<glm::vec4> values;
        };
        struct DecodedPose
        {
            std::uint16_t numFrames = 0;
            float duration = 0.0f;
            std::vector<std::string> boneNames;
            std::vector<std::optional<Track>> rotations, translations;  // by bone of the body
        };
        std::map<std::pair<std::string, std::string>, std::optional<DecodedPose>> decodedPoses;  // under poseMutex
        std::mutex poseMutex;

        template <typename T>
        struct Stream
        {
            const T* data;
            std::size_t count;
            std::size_t position = 0;
            bool Take(std::size_t n, const T*& out)
            {
                if (!data || position + n > count)
                    return false;
                out = data + position;
                position += n;
                return true;
            }
        };

        template <typename T>
        T Read(const std::uint8_t* base, std::size_t offset)
        {
            T value;
            std::memcpy(&value, base + offset, sizeof(T));
            return value;
        }

        struct ModelView
        {
            std::uint32_t numBones = 0, numRootBones = 0;
            const std::uint16_t* boneNames = nullptr;
            const std::uint8_t* parentList = nullptr;
            const std::int16_t* quats = nullptr;  // 4 each
            const float* trans = nullptr;
            std::size_t transStride = 3;  // floats
        };

        glm::quat ToQuat(const glm::vec4& q)
        {
            return glm::normalize(glm::quat(q.w, q.x, q.y, q.z));
        }

        std::vector<PoseLogic::LocalBone> GetRestBones(const ModelView& model)
        {
            std::vector<PoseLogic::LocalBone> bones(model.numBones);
            for (std::uint32_t b = model.numRootBones; b < model.numBones; ++b)
            {
                const auto i = b - model.numRootBones;
                const auto q = model.quats + i * 4;
                const auto t = model.trans + i * model.transStride;
                bones[b] = {.rotation = ToQuat(glm::vec4(q[0], q[1], q[2], q[3])),
                            .translation = glm::vec3(t[0], t[1], t[2]),
                            .parent = static_cast<std::int32_t>(b) - model.parentList[i]};
            }
            return bones;
        }

        // the model's fields, its translations' stride the one that stands it up as a body stands (the highest bone
        // 40 to 90 units above the lowest, everything within 200 units), else 3
        std::optional<ModelView> ViewModel(const std::uint8_t* model)
        {
            ModelView view{.numBones = model[4],
                           .numRootBones = model[5],
                           .boneNames = Read<const std::uint16_t*>(model, 8),
                           .parentList = Read<const std::uint8_t*>(model, 0xC),
                           .quats = Read<const std::int16_t*>(model, 0x10),
                           .trans = Read<const float*>(model, 0x14)};
            if (!view.boneNames || view.numBones == 0 || view.numRootBones > view.numBones ||
                (view.numBones > view.numRootBones && (!view.parentList || !view.quats || !view.trans)))
                return std::nullopt;
            for (const std::size_t stride : {std::size_t{3}, std::size_t{4}})
            {
                view.transStride = stride;
                Types::AnimationPose pose{};
                PoseLogic::Compose(GetRestBones(view), pose);
                float low = FLT_MAX, high = -FLT_MAX, reach = 0.0f;
                bool finite = true;
                for (const auto& position : pose.positions)
                {
                    finite &= std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
                    low = std::min(low, position.z);
                    high = std::max(high, position.z);
                    reach = std::max(reach, glm::length(position));
                }
                if (finite && high - low > 40.0f && high - low < 90.0f && reach < 200.0f)
                    return view;
            }
            view.transStride = 3;
            return view;
        }

        // The bones the reload profiles look for in a pose (GameInterface::GetAnimationPoseByName): their script strings,
        // + 1 (0 not yet), found on the game's thread (EnsurePoseBoneIds) as the poses are read on others
        constexpr std::array<const char*, 4> POSE_BONES = {"j_wrist_le", "j_wrist_ri", "tag_weapon_right", "tag_inhand"};
        std::array<std::atomic<std::uint32_t>, 4> poseBoneIds{};

        // (identity: those of its bones the animation turns not at all, as the game has them, given no turn rather than
        // left at rest)
        std::optional<DecodedPose> Decode(const std::uint8_t* parts, const ModelView& body, bool identity = false)
        {
            const auto numFrames = Read<std::uint16_t>(parts, PARTS_NUM_FRAMES);
            const auto framerate = Read<float>(parts, PARTS_FRAMERATE);
            if (numFrames == 0 || framerate <= 0.0f)
                return std::nullopt;
            // (its data in memory while it's read: from the pack, for one of the packs')
            AnimationDataUse data;
            data.Add(parts);
            std::array<std::uint8_t, 10> boneCount{};
            std::memcpy(boneCount.data(), parts + 0x18, boneCount.size());
            const auto names = Read<const std::uint16_t*>(parts, 0x40);
            Stream<std::uint8_t> dataByte{Read<const std::uint8_t*>(parts, 0x44), Read<std::uint16_t>(parts, 4)};
            Stream<std::int16_t> dataShort{Read<const std::int16_t*>(parts, 0x48), Read<std::uint16_t>(parts, 6)};
            Stream<float> dataInt{Read<const float*>(parts, 0x4C), Read<std::uint16_t>(parts, 8)};
            Stream<std::int16_t> randomDataShort{Read<const std::int16_t*>(parts, 0x50), Read<std::uint32_t>(parts, 0x28)};
            Stream<std::uint8_t> randomDataByte{Read<const std::uint8_t*>(parts, 0x54), Read<std::uint16_t>(parts, 0xA)};
            const bool longFrames = numFrames >= 256;
            Stream<std::uint16_t> indices{longFrames ? Read<const std::uint16_t*>(parts, 0x5C) : nullptr,
                                          longFrames ? Read<std::uint32_t>(parts, 0x2C) : 0};
            if (!names)
                return std::nullopt;

            DecodedPose decoded{.numFrames = numFrames,
                                .duration = numFrames / framerate,
                                .rotations = std::vector<std::optional<Track>>(body.numBones),
                                .translations = std::vector<std::optional<Track>>(body.numBones)};
            const auto count = boneCount[PART_TYPE_ALL];
            std::vector<std::int32_t> bodyBones(count, -1);
            for (std::uint32_t i = 0; i < count; ++i)
                for (std::uint32_t b = 0; b < body.numBones; ++b)
                    if (body.boneNames[b] == names[i])
                        bodyBones[i] = static_cast<std::int32_t>(b);

            const auto readKeys = [&](Track& track) {
                const std::int16_t* keyCount;
                if (!dataShort.Take(1, keyCount))
                    return false;
                const std::size_t last = static_cast<std::uint16_t>(*keyCount);
                if (!longFrames)
                {
                    const std::uint8_t* frames;
                    if (!dataByte.Take(last + 1, frames))
                        return false;
                    track.frames.assign(frames, frames + last + 1);
                    return true;
                }
                const std::uint16_t* frames;
                if (last >= 64)
                {
                    const std::int16_t* table;
                    if (!dataShort.Take(((last - 1) >> 8) + 2, table) || !indices.Take(last + 1, frames))
                        return false;
                }
                else
                {
                    const std::int16_t* shorts;
                    if (!dataShort.Take(last + 1, shorts))
                        return false;
                    frames = reinterpret_cast<const std::uint16_t*>(shorts);
                }
                track.frames.assign(frames, frames + last + 1);
                return true;
            };
            const auto store = [&](bool rotation, std::uint32_t animBone, Track&& track) {
                if (animBone < bodyBones.size() && bodyBones[animBone] >= 0)
                    (rotation ? decoded.rotations : decoded.translations)[bodyBones[animBone]] = std::move(track);
            };

            if (identity)
                for (std::uint32_t i = 0; i < boneCount[PART_TYPE_NO_QUAT]; ++i)
                    store(true, i, Track{.frames = {0}, .values = {glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)}});
            std::uint32_t bone = boneCount[PART_TYPE_NO_QUAT];
            for (const auto type : {PART_TYPE_HALF_QUAT, PART_TYPE_FULL_QUAT})
            {
                const std::size_t components = type == PART_TYPE_HALF_QUAT ? 2 : 4;
                for (std::uint32_t i = 0; i < boneCount[type]; ++i, ++bone)
                {
                    Track track;
                    if (!readKeys(track))
                        return std::nullopt;
                    for (std::size_t k = 0; k < track.frames.size(); ++k)
                    {
                        const std::int16_t* q;
                        if (!randomDataShort.Take(components, q))
                            return std::nullopt;
                        track.values.push_back(components == 2 ? glm::vec4(0, 0, q[0], q[1]) / 32767.0f
                                                               : glm::vec4(q[0], q[1], q[2], q[3]) / 32767.0f);
                    }
                    store(true, bone, std::move(track));
                }
            }
            for (const auto type : {PART_TYPE_HALF_QUAT_NO_SIZE, PART_TYPE_FULL_QUAT_NO_SIZE})
            {
                const std::size_t components = type == PART_TYPE_HALF_QUAT_NO_SIZE ? 2 : 4;
                for (std::uint32_t i = 0; i < boneCount[type]; ++i, ++bone)
                {
                    const std::int16_t* q;
                    if (!dataShort.Take(components, q))
                        return std::nullopt;
                    Track track{.frames = {0}};
                    track.values.push_back(components == 2 ? glm::vec4(0, 0, q[0], q[1]) / 32767.0f
                                                           : glm::vec4(q[0], q[1], q[2], q[3]) / 32767.0f);
                    store(true, bone, std::move(track));
                }
            }
            for (const auto type : {PART_TYPE_SMALL_TRANS, PART_TYPE_TRANS})
            {
                for (std::uint32_t i = 0; i < boneCount[type]; ++i)
                {
                    const std::uint8_t* animBone;
                    Track track;
                    const float* minsAndSize;
                    if (!dataByte.Take(1, animBone) || !readKeys(track) || !dataInt.Take(6, minsAndSize))
                        return std::nullopt;
                    const glm::vec3 mins(minsAndSize[0], minsAndSize[1], minsAndSize[2]);
                    const glm::vec3 size(minsAndSize[3], minsAndSize[4], minsAndSize[5]);
                    for (std::size_t k = 0; k < track.frames.size(); ++k)
                    {
                        glm::vec3 steps;
                        if (type == PART_TYPE_SMALL_TRANS)
                        {
                            const std::uint8_t* v;
                            if (!randomDataByte.Take(3, v))
                                return std::nullopt;
                            steps = {v[0], v[1], v[2]};
                        }
                        else
                        {
                            const std::int16_t* v;
                            if (!randomDataShort.Take(3, v))
                                return std::nullopt;
                            steps = {static_cast<std::uint16_t>(v[0]), static_cast<std::uint16_t>(v[1]),
                                     static_cast<std::uint16_t>(v[2])};
                        }
                        track.values.emplace_back(mins + size * steps, 0.0f);
                    }
                    store(false, *animBone, std::move(track));
                }
            }
            for (std::uint32_t i = 0; i < boneCount[PART_TYPE_TRANS_NO_SIZE]; ++i)
            {
                const std::uint8_t* animBone;
                const float* t;
                if (!dataByte.Take(1, animBone) || !dataInt.Take(3, t))
                    return std::nullopt;
                store(false, *animBone, Track{.frames = {0}, .values = {glm::vec4(t[0], t[1], t[2], 0)}});
            }
            return decoded;
        }

        glm::vec4 Sample(const Track& track, float frame, bool rotation)
        {
            const auto next = std::upper_bound(track.frames.begin(), track.frames.end(), frame);
            if (next == track.frames.begin())
                return track.values.front();
            if (next == track.frames.end())
                return track.values.back();
            const auto i = static_cast<std::size_t>(next - track.frames.begin());
            const float t = (frame - track.frames[i - 1]) / static_cast<float>(track.frames[i] - track.frames[i - 1]);
            auto a = track.values[i - 1];
            auto b = track.values[i];
            if (rotation && glm::dot(a, b) < 0.0f)
                b = -b;
            return a + (b - a) * t;
        }

        // the body's bones at a frame of a decoded animation, composed into the model's space
        Types::AnimationPose PoseAt(const DecodedPose& decoded, const ModelView& body, float frame,
                                    const DecodedPose* under = nullptr)
        {
            auto bones = GetRestBones(body);
            // (an upper body one over the first frame of a stance's, which gives the bones it hasn't)
            for (std::uint32_t b = 0; under && b < body.numBones; ++b)
            {
                if (decoded.rotations[b] || decoded.translations[b])
                    continue;
                if (under->rotations[b])
                    bones[b].rotation = ToQuat(Sample(*under->rotations[b], 0.0f, true));
                if (under->translations[b])
                    bones[b].translation += glm::vec3(Sample(*under->translations[b], 0.0f, false));
            }
            for (std::uint32_t b = 0; b < body.numBones; ++b)
            {
                if (decoded.rotations[b])
                    bones[b].rotation = ToQuat(Sample(*decoded.rotations[b], frame, true));
                if (decoded.translations[b])
                    bones[b].translation += glm::vec3(Sample(*decoded.translations[b], frame, false));
            }
            Types::AnimationPose pose{.names = std::vector<std::string>(body.numBones), .duration = decoded.duration};
            PoseLogic::Compose(bones, pose);
            return pose;
        }

        // Why an animation can't be one a person plays (none for one that can): its data doesn't decode, it moves
        // few of a body's bones (another skeleton's, as the vehicles' and turrets'), the body it poses is broken
        // up or thrown far off (an animation of another rig, or one the game only blends into others), or it has
        // the body up off the floor from start to end (one made for a seat on a vehicle, or a scene's own place)
        std::optional<std::string_view> WhyUnusable(const std::uint8_t* parts, const ModelView& body)
        {
            const auto decoded = Decode(parts, body);
            if (!decoded)
                return "its data doesn't decode";
            const auto moved = std::ranges::count_if(decoded->rotations, [](const auto& track) { return track.has_value(); });
            if (moved < 20)
                return "it moves few of a body's bones";
            // (the bones that say how the body is held: by their script strings, none for one the game hasn't named)
            typedef std::uint32_t(__cdecl * SL_FindString_t)(const char* text);
            const auto SL_FindString = reinterpret_cast<SL_FindString_t>(GetGameAddresses().SL_FindString());
            const auto boneOf = [&](const char* name) -> std::int32_t {
                const auto id = static_cast<std::uint16_t>(SL_FindString(name) & 0xFFFF);
                for (std::uint32_t b = 0; id && b < body.numBones; ++b)
                    if (body.boneNames[b] == id)
                        return static_cast<std::int32_t>(b);
                return -1;
            };
            const auto root = boneOf("j_mainroot"), head = boneOf("j_head");
            std::vector<std::int32_t> limbs;
            for (const auto name : {"j_ankle_le", "j_ankle_ri", "j_ball_le", "j_ball_ri", "j_knee_le", "j_knee_ri",
                                    "j_wrist_le", "j_wrist_ri", "j_elbow_le", "j_elbow_ri", "j_head", "j_mainroot",
                                    "j_spine4"})
                if (const auto bone = boneOf(name); bone >= 0)
                    limbs.push_back(bone);
            int offFloor = 0, lyingInAir = 0;
            for (const float time : {0.0f, 0.5f, 1.0f})
            {
                const auto pose = PoseAt(*decoded, body, time * decoded->numFrames);
                // (where it is over the floor it stands on: an animation made for a seat on a boat or a vehicle, or
                // for a scene's own place, has the body up in the air, often lying there, all the way through)
                if (root >= 0 && head >= 0 && limbs.size() >= 8 && pose.positions.size() == body.numBones)
                {
                    constexpr float OFF_FLOOR = 20.0f, LYING_OFF_FLOOR = 12.0f, LYING = 15.0f;
                    auto lowest = FLT_MAX;
                    for (const auto bone : limbs)
                        lowest = std::min(lowest, pose.positions[bone].z);
                    offFloor += lowest > OFF_FLOOR;
                    lyingInAir += lowest > LYING_OFF_FLOOR &&
                                  std::abs(pose.positions[head].z - pose.positions[root].z) < LYING;
                }
                float low = FLT_MAX, high = -FLT_MAX, reach = 0.0f;
                for (const auto& position : pose.positions)
                {
                    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
                        return "it poses the body with bones nowhere";
                    low = std::min(low, position.z);
                    high = std::max(high, position.z);
                }
                // (the spread of the body around its own middle: a person's is within a few feet of it)
                glm::vec3 middle{};
                for (const auto& position : pose.positions)
                    middle += position;
                middle /= static_cast<float>(std::max<std::size_t>(pose.positions.size(), 1));
                for (const auto& position : pose.positions)
                    reach = std::max(reach, glm::length(position - middle));
                if (high - low < 3.0f || high - low > 160.0f || reach > 160.0f)
                    return "it poses the body broken up";
            }
            if (lyingInAir == 3)
                return "it has the body lying in the air throughout";
            if (offFloor == 3)
                return "it has the body off the floor throughout";
            return std::nullopt;
        }

        std::optional<std::uint32_t> sceneGeneration;
        // each actor's models with its guns' (AddWeapon's), as of the scene's generation and the catalog
        struct ActorModels
        {
            std::optional<std::uint32_t> generation;
            const void* catalog = nullptr;
            bool gunless = false;  // left without its guns (a Green screen's without them)
            bool magazineOut = false;  // its gun's magazine out (in a reload, see Drops)
            bool gunHeld = false;      // its gun held in its dead hand, drawn on its own (in a death)
            bool gunDropped = false;   // its gun dropped (in a death), drawn as it falls and lies
            std::vector<std::string> models;
            std::vector<std::string> heldModels;  // its gun as drawn on its own, held
        };
        std::map<std::uint32_t, ActorModels> actorModels;
        std::vector<Types::Actor> scene;
        bool loggedFirst = false;

        void* GetClientDObj(std::int32_t handle)
        {
            typedef void*(__cdecl * Com_GetClientDObj_t)(int handle, int localClientNum);
            return reinterpret_cast<Com_GetClientDObj_t>(GetGameAddresses().Com_GetClientDObj())(handle, 0);
        }

        Structures::centity_t* GetEntity(std::int32_t handle)
        {
            if (handle < 0 || handle >= Structures::MAX_CLIENT_ENTITIES)
                return nullptr;
            const auto entities = *reinterpret_cast<Structures::centity_t* const*>(GetGameAddresses().cgEntities());
            return entities ? entities + handle : nullptr;
        }

        template <typename Visit>
        void ForEachAsset(Visit visit)
        {
            const auto hashTable = reinterpret_cast<const std::uint16_t*>(GetGameAddresses().db_hashTable());
            const auto entries = reinterpret_cast<const XAssetEntry*>(GetGameAddresses().g_assetEntryPool());
            if (!hashTable || !entries)
                return;
            for (std::size_t hash = 0; hash < DB_HASH_TABLE_SIZE; ++hash)
            {
                // (a chain longer than the pool is one being changed as it's read)
                std::size_t steps = 0;
                for (auto index = hashTable[hash]; index != 0 && steps < 4096; index = entries[index].nextHash, ++steps)
                    if (entries[index].header)
                        visit(entries[index]);
            }
        }

        const char* GetAssetName(const XAssetEntry& entry)
        {
            const auto name = *static_cast<const char* const*>(entry.header);
            return name && !IsBadReadPtr(name, 1) ? name : nullptr;
        }

        // A character's model: c_..., not the pieces a body falls apart into, view models or arms (as T5's)
        bool IsCharacterModel(std::string_view name)
        {
            constexpr std::array SKIP{"_g_", "gib", "viewmodel", "viewhands", "_vm_", "_arms", "_viewarms"};
            return name.starts_with("c_") && std::ranges::none_of(SKIP, [&](const char* part) {
                       return name.find(part) != std::string_view::npos;
                   });
        }

        Types::ActorCatalog::ModelKind Classify(std::string_view name)
        {
            using Kind = Types::ActorCatalog::ModelKind;
            constexpr std::array GEAR{"headgear", "headwear", "hat",    "helmet", "beret", "cap",  "gasmask",
                                      "goggle",   "hood",     "bandana", "glasses", "gear", "mask", "beanie"};
            if (std::ranges::any_of(GEAR, [&](const char* part) { return name.find(part) != std::string_view::npos; }))
                return Kind::Gear;
            if (name.find("head") != std::string_view::npos)
                return Kind::Head;
            if (name.ends_with("_fb") || name.find("_fb_") != std::string_view::npos ||
                name.find("fullbody") != std::string_view::npos)
                return Kind::FullBody;
            return Kind::Body;
        }

        const void* FindModel(const std::string& name)
        {
            // (the campaign's people, built from their pack)
            if (const auto built = CampaignModels::Find(name))
                return built;
            const void* found = nullptr;
            ForEachAsset([&](const XAssetEntry& entry) {
                if (found || entry.type != ASSET_TYPE_XMODEL)
                    return;
                if (const auto assetName = GetAssetName(entry); assetName && name == assetName)
                    found = entry.header;
            });
            return found;
        }

        std::uint32_t CountBones(const void* model)
        {
            return *(static_cast<const std::uint8_t*>(model) + XMODEL_NUM_BONES);
        }

        void Release(const Drawn& drawn)
        {
            typedef void(__cdecl * Com_SafeClientDObjFree_t)(int handle, int localClientNum);
            typedef void(__cdecl * XAnimFreeTree_t)(void* tree, Free_t free);
            const bool ours = drawn.obj && GetClientDObj(drawn.handle) == drawn.obj;
            if (ours)
                reinterpret_cast<Com_SafeClientDObjFree_t>(GetGameAddresses().Com_SafeClientDObjFree())(drawn.handle, 0);
            // (the tree and its animations once the DObj is gone; with a DObj the game freed with its map they're
            // left, as the game may have freed what they hold)
            if (ours && drawn.tree)
                reinterpret_cast<XAnimFreeTree_t>(GetGameAddresses().XAnimFreeTree())(drawn.tree, Free);
            if (ours && drawn.anims)
                std::free(drawn.anims);
        }

        // DObjs no longer drawn, freed a few frames on (one freed while the renderer may still have it from the frame
        // before, as a gun or a look changed, could hang the game with several actors): each with the frames since
        std::vector<std::pair<Drawn, int>> retired;
        constexpr int RETIRE_FRAMES = 4;

        void Retire(const Drawn& drawn)
        {
            // (one the game freed itself, with its map, has nothing to wait for)
            if (drawn.obj && GetClientDObj(drawn.handle) == drawn.obj)
                retired.emplace_back(drawn, 0);
            else
                Release(drawn);
        }

        void FreeRetired(bool all)
        {
            std::erase_if(retired, [&](auto& entry) {
                if (!all && ++entry.second < RETIRE_FRAMES)
                    return false;
                LOG_DEBUG("T6: freeing {} on handle {:#x}, retired {} frames ago",
                          entry.first.models.empty() ? "a DObj" : entry.first.models.front(), entry.first.handle,
                          entry.second);
                Release(entry.first);
                LOG_DEBUG("T6: freed handle {:#x}", entry.first.handle);
                return true;
            });
        }

        // The players' upper body pt_ animations are XAnimParts' asset type 1 (+0x23), but their frames are whole
        // poses of the upper body (the first of pt_reload_stand_rifle is pb_stand_alert's, bone for bone), not what
        // they add to one: under an additive node (0x10) they added the stance's pose to itself, the body bent over.
        // They're played as the other upper body clips are, blended over the legs, which give the bones they lack.
        // (What an additive node would hold, last in a tree under it, is kept for animations that are deltas.)
        constexpr std::size_t PARTS_ASSET_TYPE = 0x23;
        constexpr std::uint8_t ASSET_TYPE_UPPER_BODY = 1;
        constexpr std::uint32_t BLEND_ADDITIVE = 0x10;
        bool IsAdditive(const std::string&)
        {
            return false;
        }
        bool IsUpperBodyLayer(const std::string& name)
        {
            const auto parts = animationParts.find(name);
            return parts != animationParts.end() && *(parts->second + PARTS_ASSET_TYPE) == ASSET_TYPE_UPPER_BODY;
        }
        // the legs an upper body pt_ one is shown over, by its name: its stance (prone, crouched, else standing) with
        // the gun it's for where the game has that stance's (a pistol's, a launcher's), as the players hold them
        std::string StanceUnder(std::string_view name)
        {
            const std::string base = name.find("prone") != std::string_view::npos    ? "pb_prone_aim"
                                     : name.find("crouch") != std::string_view::npos ? "pb_crouch_alert"
                                                                                     : "pb_stand_alert";
            for (const auto gun : {"pistol", "rpg"})
                if (name.find(gun) != std::string_view::npos)
                    if (const auto withGun = base + "_" + gun; animationParts.contains(withGun))
                        return withGun;
            return base;
        }
        // how many of a tree's animations, the additive ones last, aren't additive
        std::size_t CountNormal(const std::vector<std::string>& names)
        {
            return static_cast<std::size_t>(
                std::ranges::find_if(names, [](const std::string& name) { return IsAdditive(name); }) -
                names.begin());
        }
        // the entry of the tree's animation at a position: the others after the root, then the additive node and
        // the additive ones under it
        std::uint32_t EntryOf(std::size_t position, std::size_t normal)
        {
            return FIRST_CLIP_INDEX + static_cast<std::uint32_t>(position < normal ? position : position + 1);
        }

        // The animations of a person's tree: a root blending them, each entry given its parts (as XAnimCreate does
        // with the parts it finds by name: the entry's first u16 1, the next 0, the parts at +0xC); with additive ones
        // (after the others), an additive node over them as the root's last child. The game reads each one's data as
        // it plays it: kept in memory for good (a person's tree lasts as long as the person is drawn), or for as long
        // as the `use` it's given lasts (a tree that's freed before: the measuring of the animations).
        std::uint8_t* CreateAnimations(const std::vector<std::string>& names,
                                       std::optional<std::size_t> normalCount = std::nullopt,
                                       const MaskedAnimation* overlay = nullptr, AnimationDataUse* use = nullptr)
        {
            typedef std::uint8_t*(__cdecl * XAnimCreateAnims_t)(const char* debugName, std::uint32_t size,
                                                               std::uint32_t, Alloc_t alloc);
            typedef void(__cdecl * XAnimBlend_t)(void* anims, std::uint32_t index, const char* name,
                                                 std::uint32_t firstChild, std::uint32_t numChildren,
                                                 std::uint32_t flags);
            const auto& addresses = GetGameAddresses();
            const auto count = static_cast<std::uint32_t>(names.size());
            const auto normal = static_cast<std::uint32_t>(normalCount.value_or(names.size()));
            const auto additive = count - normal;
            const auto entries = count + 1 + (additive > 0 ? 1 : 0);
            const auto anims =
                reinterpret_cast<XAnimCreateAnims_t>(addresses.XAnimCreateAnims())("actor", entries, 0, Alloc);
            if (!anims)
                return nullptr;
            const auto XAnimBlend = reinterpret_cast<XAnimBlend_t>(addresses.XAnimBlend());
            // (the packs' files kept open while the tree's animations' data is read for it, one by one)
            const PackFilesOpen packsOpen;
            XAnimBlend(anims, ROOT_INDEX, "root", FIRST_CLIP_INDEX, normal + (additive > 0 ? 1 : 0), 0);
            if (additive > 0)
                XAnimBlend(anims, FIRST_CLIP_INDEX + normal, "additive", FIRST_CLIP_INDEX + normal + 1, additive,
                           BLEND_ADDITIVE);
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const auto index = EntryOf(i, normal);
                const auto entry = anims + XANIM_ENTRIES + index * XANIM_ENTRY_SIZE;
                const std::uint16_t animation = 1, children = 0;
                std::memcpy(entry, &animation, sizeof(animation));
                std::memcpy(entry + 2, &children, sizeof(children));
                const bool overlaid = overlay && names[i] == OVERLAY_ENTRY;
                const auto parts = overlaid ? overlay->parts.data() : animationParts.at(names[i]);
                // (the overlay's is a copy of a header whose data was kept for it: see GetMaskedAnimation)
                if (!overlaid)
                {
                    if (use)
                        use->Add(parts);
                    else
                        PinAnimationData(parts);
                }
                std::memcpy(entry + XANIM_ENTRY_PARTS, &parts, sizeof(parts));
                if (const auto debugNames = *reinterpret_cast<const char***>(anims + XANIM_DEBUG_NAMES))
                    debugNames[index] = *reinterpret_cast<const char* const*>(parts);
            }
            return anims;
        }

        void GetRelDelta(std::uint8_t* anims, std::uint32_t index, float (&rotation)[2], float (&translation)[3],
                         float from, float to)
        {
            typedef void(__cdecl * XAnimGetRelDelta_t)(void* anims, std::uint32_t index, float* rotation,
                                                       float* translation, float startTime, float endTime);
            reinterpret_cast<XAnimGetRelDelta_t>(GetGameAddresses().XAnimGetRelDelta())(anims, index, rotation,
                                                                                         translation, from, to);
        }

        // How far each animation moves the root in one play (x forward, y to the left), which paths are walked at
        // and the legs' animations played as fast as: from the game's delta, measured in a tree's animations made of
        // them for it (as T5's actors measure them)
        // (GetRelDelta where the game's reading of an animation's movement runs off its data: it did once, as a film
        // loaded, and took the editor with it; such an animation is measured as one that doesn't move)
        bool GetRelDeltaGuarded(std::uint8_t* anims, std::uint32_t index, float (&rotation)[2], float (&translation)[3])
        {
            __try
            {
                GetRelDelta(anims, index, rotation, translation, 0.0f, 1.0f);
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        void MeasureMotions(const std::vector<std::string>& names)
        {
            if (names.empty())
                return;
            // (their data in memory while the game reads it for the tree, which is freed at the end)
            AnimationDataUse use;
            const auto anims = CreateAnimations(names, std::nullopt, nullptr, &use);
            if (!anims)
                return;
            for (std::size_t i = 0; i < names.size(); ++i)
            {
                float rotation[2] = {}, translation[3] = {};
                if (*(animationParts.at(names[i]) + PARTS_DELTA) &&
                    !GetRelDeltaGuarded(anims, FIRST_CLIP_INDEX + static_cast<std::uint32_t>(i), rotation, translation))
                {
                    LOG_WARN("T6: the game couldn't read how {} moves; taken as not moving", names[i]);
                    rotation[0] = rotation[1] = 0.0f;
                    translation[0] = translation[1] = translation[2] = 0.0f;
                }
                Components::Actors::SetAnimationMotion(names[i], {translation[0], translation[1]});
            }
            std::free(anims);
        }

        // and how an animation moves the root through a play, for clips that move the actor by it
        std::shared_ptr<const ActorLogic::RootMotion> MeasureRootMotion(std::uint8_t* anims, std::uint32_t index,
                                                                        const std::uint8_t* parts)
        {
            auto motion = std::make_shared<ActorLogic::RootMotion>();
            const auto frames = *reinterpret_cast<const std::uint16_t*>(parts + PARTS_NUM_FRAMES);
            const auto steps = std::clamp<std::uint32_t>(frames, 1, MAX_ROOT_MOTION_STEPS);
            float turned = 0.0f;
            for (std::uint32_t step = 0; step <= steps; ++step)
            {
                float rotation[2] = {}, translation[3] = {};
                GetRelDelta(anims, index, rotation, translation, 0.0f, static_cast<float>(step) / steps);
                // the turn is a quaternion about z (the sine and cosine of half of it), unwrapped from step to step
                const auto yaw = glm::degrees(2.0f * std::atan2(rotation[0], rotation[1]));
                turned += std::remainder(yaw - turned, 360.0f);
                motion->samples.emplace_back(translation[0], translation[1], turned);
            }
            return motion;
        }

        // where an animation is at a time in seconds, from 0 to 1: looping, or held at its last frame
        float GetAnimationTime(const std::uint8_t* parts, float time, bool loop)
        {
            const auto duration = GetDuration(parts);
            if (duration <= 0.0f)
                return 0.0f;
            if (!loop)
                return std::clamp(time / duration, 0.0f, 1.0f);
            const auto wrapped = std::fmod(time, duration);
            return (wrapped < 0.0f ? wrapped + duration : wrapped) / duration;
        }

        // the entries a tree has nodes (XAnimInfo) for, those the game made as they were weighed
        std::set<std::uint32_t> TreeNodes(void* tree)
        {
            std::set<std::uint32_t> entries;
            if (!tree)
                return entries;
            const auto infos = reinterpret_cast<const std::uint8_t*>(GetGameAddresses().xanimInfos());
            const auto u16 = [&](std::uint16_t index, std::size_t offset) {
                return *reinterpret_cast<const std::uint16_t*>(infos + static_cast<std::size_t>(index) * 0x40 + offset);
            };
            std::vector<std::uint16_t> pending{*reinterpret_cast<const std::uint16_t*>(static_cast<std::uint8_t*>(tree) + 4)};
            for (std::size_t guard = 0; !pending.empty() && guard < 4096; ++guard)
            {
                auto index = pending.back();
                pending.pop_back();
                for (std::size_t siblings = 0; index && siblings < 256; ++siblings)
                {
                    entries.insert(u16(index, 0x10));
                    if (u16(index, 0x12) == 0)
                        if (const auto child = u16(index, 0xC))
                            pending.push_back(child);
                    index = u16(index, 0xA);
                }
            }
            return entries;
        }

        // Weighs the tree's entries by what the actor shows now and sets their times (as T5's actors: entries play
        // at rate 0, so only the times set here move them; one shown before and not now is set to 0)
        void Animate(Drawn& drawn, const ActorLogic::TreeWeights& shown, const OverlayPlayback& overlay)
        {
            typedef void(__cdecl * XAnimSetGoalWeight_t)(void* obj, std::uint32_t index, float weight,
                                                         float blendTime, float rate, std::uint32_t notifyName,
                                                         std::uint32_t notifyType, std::int32_t restart,
                                                         std::int32_t);
            typedef void(__cdecl * XAnimSetTime_t)(void* tree, std::uint32_t index, float time, std::int32_t);
            const auto& addresses = GetGameAddresses();
            const auto XAnimSetGoalWeight = reinterpret_cast<XAnimSetGoalWeight_t>(addresses.XAnimSetGoalWeight());
            const auto XAnimSetTime = reinterpret_cast<XAnimSetTime_t>(addresses.XAnimSetTime());

            const auto count = drawn.animations.size();
            const auto normal = CountNormal(drawn.animations);
            std::vector<float> weights(count, 0.0f), times(count, 0.0f);
            for (const auto& entry : shown.animations)
            {
                const auto& name = entry.clip ? entry.clip->animation : entry.animation;
                const auto at = std::ranges::find(drawn.animations, name);
                if (at == drawn.animations.end())
                    continue;
                const auto position = static_cast<std::size_t>(at - drawn.animations.begin());
                const auto parts = animationParts.at(name);
                const bool loop = entry.clip ? entry.clip->loop : true;
                times[position] = GetAnimationTime(parts, entry.time, loop);
                // (an additive one by as much as it's shown: 1 adds all it does)
                weights[position] += entry.weight * (position < normal ? WEIGHT_SCALE : 1.0f);
            }
            // (the face's: animations of the face's bones alone, weighed as much as the clips' together by what the
            // actor shows of them, as T5's actors have them)
            for (const auto& entry : shown.faces)
            {
                const auto at = std::ranges::find(drawn.animations, entry.animation);
                if (at == drawn.animations.end())
                    continue;
                const auto position = static_cast<std::size_t>(at - drawn.animations.begin());
                times[position] = GetAnimationTime(animationParts.at(entry.animation), entry.time, entry.loop);
                weights[position] += entry.weight * (position < normal ? WEIGHT_SCALE : 1.0f);
            }
            if (overlay.mask && overlay.weight > 0.0f)
                if (const auto at = std::ranges::find(drawn.animations, OVERLAY_ENTRY); at != drawn.animations.end())
                {
                    const auto position = static_cast<std::size_t>(at - drawn.animations.begin());
                    times[position] = GetAnimationTime(overlay.mask->parts.data(), overlay.time, overlay.loop);
                    weights[position] = overlay.weight * WEIGHT_SCALE;
                }
            // Each frame, every one that shows given its weight with the plain variant, which sets it without
            // touching the others. Only one the tree has no node for yet goes through the knob variant first, which
            // makes the node (the plain one does nothing without it) but clears its siblings: each of them knobbed
            // each frame left only the last one set (a blend of two clips snapped from one to the other)
            const auto XAnimSetGoalWeightOnly =
                reinterpret_cast<XAnimSetGoalWeight_t>(addresses.XAnimSetGoalWeightOnly());
            drawn.lastWeights.resize(count, 0.0f);
            const bool anyAdditive = std::any_of(weights.begin() + static_cast<std::ptrdiff_t>(normal), weights.end(),
                                                 [](float weight) { return weight > 0.0f; });
            const auto additiveNode = FIRST_CLIP_INDEX + static_cast<std::uint32_t>(normal);
            const auto nodes = TreeNodes(drawn.tree);
            for (std::size_t position = 0; position < count; ++position)
                if (const auto index = EntryOf(position, normal); weights[position] > 0.0f && !nodes.contains(index))
                    XAnimSetGoalWeight(drawn.obj, index, weights[position], 0.0f, 0.0f, 0, 0, 0, -1);
            if (anyAdditive && !nodes.contains(additiveNode))
                XAnimSetGoalWeight(drawn.obj, additiveNode, 1.0f, 0.0f, 0.0f, 0, 0, 0, -1);
            XAnimSetGoalWeightOnly(drawn.obj, ROOT_INDEX, 1.0f, 0.0f, 0.0f, 0, 0, 0, -1);
            for (std::size_t position = 0; position < count; ++position)
            {
                const auto index = EntryOf(position, normal);
                if (weights[position] > 0.0f || drawn.lastWeights[position] > 0.0f)
                    XAnimSetGoalWeightOnly(drawn.obj, index, weights[position], 0.0f, 0.0f, 0, 0, 0, -1);
                if (weights[position] > 0.0f)
                    XAnimSetTime(drawn.tree, index, times[position], -1);
            }
            if (normal < count)
                XAnimSetGoalWeightOnly(drawn.obj, additiveNode, anyAdditive ? 1.0f : 0.0f, 0.0f, 0.0f, 0, 0, 0, -1);
            drawn.lastWeights = std::move(weights);
        }

        // a handle no DObj of the game's has, and no prop's
        std::optional<std::int32_t> FindFreeHandle()
        {
            for (std::int32_t handle = TOP_HANDLE; handle > TOP_HANDLE - MAX_HANDLES; --handle)
            {
                const bool taken = std::ranges::any_of(drawnModels, [&](const auto& entry) {
                    return entry.second.handle == handle;
                });
                if (!taken && !GetClientDObj(handle) && GetEntity(handle))
                    return handle;
            }
            return std::nullopt;
        }

        // How shut an actor's lids are at a tick, 0 to 1: a blink of LENGTH ms somewhere in each BLOCK ms, where a hash
        // of the actor's key and the block puts it, so a film seeks to the same blinks
        float BlinkAmount(std::uint32_t key, std::uint32_t tick)
        {
            constexpr std::uint32_t BLOCK = 4500, LENGTH = 240, LEAD = 300;
            const std::uint32_t block = tick / BLOCK;
            std::uint32_t h = block * 2654435761u ^ (key + 1) * 40503u;
            h ^= h >> 15;
            h *= 2246822519u;
            h ^= h >> 13;
            const std::uint32_t start = block * BLOCK + LEAD + h % (BLOCK - LEAD - LENGTH);
            if (tick < start || tick >= start + LENGTH)
                return 0.0f;
            const float p = static_cast<float>(tick - start) / LENGTH;
            const float shut = p < 0.3f ? p / 0.3f : 1.0f - (p - 0.3f) / 0.7f;
            return shut * shut * (3.0f - 2.0f * shut);
        }

        // The names (script strings) of the bones an animation moves, by the animation: read once from its parts
        const std::vector<std::uint16_t>& AnimationBones(const std::string& animation)
        {
            static std::map<std::string, std::vector<std::uint16_t>> kept;
            const auto [at, added] = kept.try_emplace(animation);
            if (added)
                if (const auto parts = animationParts.find(animation); parts != animationParts.end())
                {
                    const auto names = *reinterpret_cast<const std::uint16_t* const*>(parts->second + 0x40);
                    const auto count = *(parts->second + 0x18 + 9);
                    if (names && count && !IsBadReadPtr(names, count * sizeof(std::uint16_t)))
                        at->second.assign(names, names + count);
                }
            return at->second;
        }

        // The face of a campaign person (CampaignModels::FaceRig), posed as the game draws it. Where an animation of
        // the tree moves a bone of the face (a face clip, or a scene's clip that has the face in it) the game's own
        // work stands; the rest of the face's bones are carried along with the head by T6iris: the game leaves a
        // bone no animation moves as it was, unworked out, so each is worked out from the head's pose as it rides on
        // the head (its base pose carried along). Of those the eyes look straight ahead and the lids shut for a
        // blink. A bone's pose is a DObjAnimMat in the DObj's skeleton (at +0x54): a quaternion, then where it is,
        // in the model's own space. The bones are asked for first, so the game has worked them out and leaves what
        // is put here (as HidePlayerGun's are).
        void PoseFace(std::uint32_t key, void* obj, void* pose, const ActorLogic::TreeWeights* shown)
        {
            constexpr std::size_t DOBJ_NUM_MODELS = 9, DOBJ_SKEL = 0x54, DOBJ_MODELS = 0x78, MODEL_BASE_MATS = 0x1C;
            struct SkelBone
            {
                float quat[4];
                float trans[3];
                float transWeight;
            };
            if (!obj || !pose)
                return;
            const auto bytes = static_cast<const std::uint8_t*>(obj);
            if (bytes[DOBJ_NUM_MODELS] == 0)
                return;
            const auto models = *reinterpret_cast<const std::uint8_t* const* const*>(bytes + DOBJ_MODELS);
            if (!models || IsBadReadPtr(models, sizeof(void*)) || !models[0])
                return;
            const auto rig = CampaignModels::GetFaceRig(models[0]);
            if (!rig || rig->head < 0)
                return;
            const auto baseMats = *reinterpret_cast<const float* const*>(models[0] + MODEL_BASE_MATS);
            if (!baseMats)
                return;

            // the bones the tree's animations move now (by name): a face's while it shows, and a clip's with the face
            // in it (the campaign's scenes), left as the game worked them out
            const bool faces = PreferencesConfiguration::Get().movingFaces;
            std::vector<std::uint16_t> moved;
            if (shown && faces)
            {
                constexpr float SHOWING = 1e-4f;
                for (const auto& entry : shown->faces)
                    if (entry.weight > SHOWING)
                    {
                        const auto& names = AnimationBones(entry.animation);
                        moved.insert(moved.end(), names.begin(), names.end());
                    }
                for (const auto& entry : shown->animations)
                    if (entry.weight > SHOWING)
                    {
                        const auto& names = AnimationBones(entry.clip ? entry.clip->animation : entry.animation);
                        moved.insert(moved.end(), names.begin(), names.end());
                    }
                std::ranges::sort(moved);
            }
            const auto isMoved = [&](std::uint16_t name) { return std::ranges::binary_search(moved, name); };

            // the bones to pose: the face's that no animation moves, the eyes and lids among them
            std::vector<int> carried;
            for (const auto& bone : rig->bones)
                if (!isMoved(bone.name))
                    carried.push_back(bone.index);
            const auto isCarried = [&](int bone) { return bone >= 0 && std::ranges::find(carried, bone) != carried.end(); };

            // The bones of the campaign's face rig that none of the players' face animations moves (a lip's middle,
            // the cheeks' other bones, the lids' edges: the players' rig is smaller), each with the bones next to it
            // that they do move, whose movement it takes as its own. The middle of the lower lip carried with the head
            // stayed there as the jaw dropped from it, a flap of lip across the open mouth
            struct Helper
            {
                int bone;
                std::vector<std::pair<int, float>> from;
            };
            static std::map<const CampaignModels::FaceRig*, std::vector<Helper>> helperLinks;
            auto links = helperLinks.find(rig);
            if (links == helperLinks.end())
            {
                std::vector<Helper> made;
                const auto find = [&](const std::string& text) {
                    for (const auto& bone : rig->bones)
                        if (bone.text == text)
                            return bone.index;
                    return -1;
                };
                for (const auto& bone : rig->bones)
                {
                    const std::string_view text = bone.text;
                    const std::string side = text.ends_with("_le") ? "_le" : text.ends_with("_ri") ? "_ri" : "";
                    // (with how much each counts: the tarsal is much nearer the brow than the lid)
                    std::vector<std::pair<std::string, float>> goesWith;
                    if (text == "j_lip_bot")
                        goesWith = {{"j_lip_bot_le", 1.0f}, {"j_lip_bot_ri", 1.0f}};
                    else if (text == "j_lip_top")
                        goesWith = {{"j_lip_top_le", 1.0f}, {"j_lip_top_ri", 1.0f}};
                    else if (!side.empty() && text.starts_with("j_cheek_down_"))
                        goesWith = {{"j_cheek" + side, 1.0f}, {"j_levator" + side, 1.0f}, {"j_lip_upper_out" + side, 1.0f}};
                    else if (!side.empty() && text.starts_with("j_cheek_high_"))
                        goesWith = {{"j_cheekpuff" + side, 1.0f}, {"j_cheek" + side, 1.0f}};
                    else if (!side.empty() && text.starts_with("j_cheek_out_"))
                        goesWith = {{"j_cheek" + side, 1.0f}};
                    else if (!side.empty() && text.starts_with("j_tarsal_"))
                        goesWith = {{"j_brow" + side, 2.0f}, {"j_eye_lid_top" + side, 1.0f}};
                    else
                        continue;
                    Helper helper{bone.index, {}};
                    for (const auto& [name, weight] : goesWith)
                        if (const int at = find(name); at >= 0)
                            helper.from.emplace_back(at, weight);
                    made.push_back(std::move(helper));
                }
                links = helperLinks.emplace(rig, std::move(made)).first;
            }
            std::array<bool, 160> isHelper{};
            for (const auto& helper : links->second)
                if (helper.bone >= 0 && helper.bone < 160)
                    isHelper[helper.bone] = true;

            int highest = rig->head;
            float axis[3][3]{}, at[3]{};
            if (!Bones::GetWorldBoneByIndex(pose, obj, static_cast<std::uint8_t>(rig->head), axis, at))
                return;
            // (each of the face's bones is asked for, those an animation moves too: the game has worked them out then,
            // which the helpers' poses are made from, and leaves what is put here; one the game doesn't have, or won't
            // work out, is left out)
            std::array<bool, 160> asked{};
            for (const auto& bone : rig->bones)
                if (bone.index >= 0 && bone.index < 160 &&
                    Bones::GetWorldBoneByIndex(pose, obj, static_cast<std::uint8_t>(bone.index), axis, at))
                {
                    asked[bone.index] = true;
                    highest = std::max(highest, bone.index);
                }
            std::erase_if(carried, [&](int bone) { return bone < 0 || bone >= 160 || !asked[bone]; });
            const auto skel = *reinterpret_cast<SkelBone* const*>(bytes + DOBJ_SKEL);
            if (!skel || IsBadWritePtr(skel, (highest + 1) * sizeof(SkelBone)))
                return;
            const auto quatOf = [](const float* q) { return glm::normalize(glm::quat(q[3], q[0], q[1], q[2])); };
            const auto base = [&](int bone) { return baseMats + 8 * bone; };
            const auto headNow = quatOf(skel[rig->head].quat);
            const glm::vec3 headAt(skel[rig->head].trans[0], skel[rig->head].trans[1], skel[rig->head].trans[2]);
            const auto headBase = quatOf(base(rig->head));
            const glm::vec3 headBaseAt(base(rig->head)[4], base(rig->head)[5], base(rig->head)[6]);
            // (how far the head has moved from its base pose: what the face's bones are carried by)
            const glm::quat carry = headNow * glm::inverse(headBase);
            const auto put = [&](int bone, glm::quat q, const glm::vec3& t) {
                q = glm::normalize(q);
                skel[bone].quat[0] = q.x;
                skel[bone].quat[1] = q.y;
                skel[bone].quat[2] = q.z;
                skel[bone].quat[3] = q.w;
                skel[bone].trans[0] = t.x;
                skel[bone].trans[1] = t.y;
                skel[bone].trans[2] = t.z;
                skel[bone].transWeight = 2.0f;
            };
            const auto carriedAt = [&](int bone) {
                const glm::vec3 at(base(bone)[4], base(bone)[5], base(bone)[6]);
                return headAt + carry * (at - headBaseAt);
            };
            const auto carriedQuat = [&](int bone) { return carry * quatOf(base(bone)); };

            // (the eyes and lids are posed below)
            const auto isEyeOrLid = [&](int bone) {
                return bone == rig->eye[0] || bone == rig->eye[1] || bone == rig->lidTop[0] || bone == rig->lidTop[1] ||
                       bone == rig->lidBottom[0] || bone == rig->lidBottom[1];
            };
            for (const auto bone : carried)
                if (!isEyeOrLid(bone) && !isHelper[bone])
                    put(bone, carriedQuat(bone), carriedAt(bone));
            const float shut = BlinkAmount(key, Components::Playback::GetActorTick());
            const glm::vec3 sideways = carry * glm::vec3(0.0f, 1.0f, 0.0f);
            for (int side = 0; side < 2; ++side)
            {
                // (the eyes look straight ahead, along the head: as the model is made)
                if (const int bone = rig->eye[side]; isCarried(bone))
                    put(bone, carriedQuat(bone), carriedAt(bone));
                if (const int bone = rig->lidTop[side]; isCarried(bone))
                    put(bone, glm::angleAxis(shut * glm::radians(48.0f), sideways) * carriedQuat(bone), carriedAt(bone));
                if (const int bone = rig->lidBottom[side]; isCarried(bone))
                    put(bone, glm::angleAxis(-shut * glm::radians(12.0f), sideways) * carriedQuat(bone), carriedAt(bone));
            }
            // The helpers, after the bones they go with: how far each of those has moved from its base pose (a turn and
            // a shift), averaged by how much each counts, put on the helper's base pose
            for (const auto& helper : links->second)
            {
                if (!isCarried(helper.bone))
                    continue;
                glm::quat turn(0.0f, 0.0f, 0.0f, 0.0f), first(1.0f, 0.0f, 0.0f, 0.0f);
                glm::vec3 shift(0.0f);
                float total = 0.0f;
                for (const auto& [from, weight] : helper.from)
                {
                    if (from < 0 || from >= 160 || !asked[from])
                        continue;
                    const glm::vec3 nowAt(skel[from].trans[0], skel[from].trans[1], skel[from].trans[2]);
                    const glm::vec3 thenAt(base(from)[4], base(from)[5], base(from)[6]);
                    glm::quat movedBy = quatOf(skel[from].quat) * glm::inverse(quatOf(base(from)));
                    if (total == 0.0f)
                        first = movedBy;
                    else if (glm::dot(movedBy, first) < 0.0f)
                        movedBy = -movedBy;
                    turn += movedBy * weight;
                    shift += (nowAt - movedBy * thenAt) * weight;
                    total += weight;
                }
                if (total == 0.0f)
                {
                    put(helper.bone, carriedQuat(helper.bone), carriedAt(helper.bone));
                    continue;
                }
                turn = glm::normalize(turn);
                shift /= total;
                const glm::vec3 helperAt(base(helper.bone)[4], base(helper.bone)[5], base(helper.bone)[6]);
                put(helper.bone, turn * quatOf(base(helper.bone)), turn * helperAt + shift);
            }

            // (what it did, as that changes: for the log)
            static std::map<std::uint32_t, std::array<std::size_t, 3>> lastFace;
            const auto following = static_cast<std::size_t>(
                std::ranges::count_if(carried, [&](int bone) { return isHelper[bone]; }));
            const std::array<std::size_t, 3> now{rig->bones.size() - carried.size(), carried.size() - following, following};
            if (auto& last = lastFace[key]; last != now)
            {
                last = now;
                std::string clips;
                if (shown && faces)
                    for (const auto& entry : shown->faces)
                        clips += std::format(" {} {:.2f}", entry.animation, entry.weight);
                LOG_DEBUG("T6: actor {} face: {} of {} bones moved by animations, {} carried with the head, {} following "
                          "the bones next to them{}",
                          key, now[0], rig->bones.size(), now[1], now[2], clips.empty() ? "" : "; face clips:" + clips);
            }
        }

        // An actor's left hand on its gun's grip (LeftHand), as the game puts a player's: the arm is bent to reach where
        // the weapon file says the hand goes. A person's tree only plays the animation, which has the hand a few inches
        // back of that, on the gun's magazine. The arm's bones are asked for first, so the game has worked them out and
        // leaves what is put here (as PoseFace's are), then moved in the DObj's skeleton (at +0x54).
        void PoseGrip(std::uint32_t key, Drawn& drawn, void* pose, const LeftHand::Input& input)
        {
            constexpr std::size_t DOBJ_NUM_MODELS = 9, DOBJ_SKEL = 0x54, DOBJ_MODELS = 0x78;
            const auto obj = drawn.obj;
            if (!obj || !pose)
                return;
            const auto bytes = static_cast<const std::uint8_t*>(obj);
            if (!drawn.gripLooked)
            {
                // (the body's bones, as its XModel keeps them: the first of the DObj's models)
                drawn.gripLooked = true;
                const auto models = *reinterpret_cast<const std::uint8_t* const* const*>(bytes + DOBJ_MODELS);
                if (bytes[DOBJ_NUM_MODELS] == 0 || !models || IsBadReadPtr(models, sizeof(void*)) || !models[0])
                    return;
                const auto view = ViewModel(models[0]);
                if (!view || view->numBones < view->numRootBones || view->numBones > MAX_DOBJ_BONES)
                    return;
                typedef std::uint32_t(__cdecl * SL_FindString_t)(const char* text);
                const auto find = [](const char* text) {
                    return static_cast<std::uint16_t>(
                        reinterpret_cast<SL_FindString_t>(GetGameAddresses().SL_FindString())(text) & 0xFFFF);
                };
                const LeftHand::Names names{.spine = find("j_spine4"),
                                            .gun = find("tag_weapon_right"),
                                            .clavicleLeft = find("j_clavicle_le"),
                                            .shoulderLeft = find("j_shoulder_le"),
                                            .elbowLeft = find("j_elbow_le"),
                                            .wristLeft = find("j_wrist_le"),
                                            .twistLeft = find("j_wristtwist_le"),
                                            .clavicleRight = find("j_clavicle_ri"),
                                            .shoulderRight = find("j_shoulder_ri"),
                                            .elbowRight = find("j_elbow_ri"),
                                            .wristRight = find("j_wrist_ri")};
                std::vector<glm::vec3> rest(view->numBones, glm::vec3(0.0f));
                const auto bones = GetRestBones(*view);
                for (std::size_t b = view->numRootBones; b < bones.size() && b < rest.size(); ++b)
                    rest[b] = bones[b].translation;
                const LeftHand::Body body{view->numRootBones,
                                          {view->boneNames, view->numBones},
                                          {view->parentList, view->numBones - view->numRootBones},
                                          rest};
                drawn.grip = LeftHand::BuildRig(body, names);
                LOG_DEBUG("T6: actor {}: {}", key,
                          drawn.grip ? std::format("the left arm's {} bones can be put on its gun's grip ({} bones in "
                                                   "the body; {} arms)",
                                                   drawn.grip->moved.size(), view->numBones,
                                                   drawn.grip->otherArms ? "not a soldier's" : "a soldier's")
                                     : std::string("no left arm to put on a gun's grip"));
            }
            if (!drawn.grip || (!drawn.grip->posed && !LeftHand::IsNeeded(*drawn.grip, input)))
                return;
            auto& rig = *drawn.grip;
            float axis[3][3]{}, at[3]{};
            std::uint8_t highest = 0;
            for (const auto bone : rig.asks)
            {
                if (!Bones::GetWorldBoneByIndex(pose, obj, bone, axis, at))
                    return;
                highest = std::max(highest, bone);
            }
            const auto skel = *reinterpret_cast<LeftHand::SkelBone* const*>(bytes + DOBJ_SKEL);
            const std::size_t count = static_cast<std::size_t>(highest) + 1;
            if (!skel || IsBadWritePtr(skel, count * sizeof(LeftHand::SkelBone)))
                return;
            const bool held = LeftHand::Pose({skel, count}, rig, input);
            // (the first time, and as it takes hold and lets go: for the log, with where the animation has the wrist on
            // the gun, which a player's is (-4.5, 2.3, -4.2) at, to see why the grip holds or doesn't)
            if (held != drawn.gripHeld || !drawn.gripTold)
            {
                drawn.gripHeld = held;
                drawn.gripTold = true;
                const auto& grip = GripLogic::PickGrip(input.weapon.standing, input.weapon.prone, input.lying);
                LOG_DEBUG("T6: actor {}'s left hand {} its gun's grip (offset {:.1f} {:.1f} {:.1f}, turn {:.0f} {:.0f} "
                          "{:.0f}, a {}, {:.0f}% shown): its wrist is at ({:.1f}, {:.1f}, {:.1f}) of the gun, {:.0f}% held",
                          key, held ? "is on" : "is not on", grip.offset.x, grip.offset.y, grip.offset.z, grip.angles.x,
                          grip.angles.y, grip.angles.z, magic_enum::enum_name(input.weapon.kind), input.share * 100.0f,
                          rig.wristOnGun.x, rig.wristOnGun.y, rig.wristOnGun.z, rig.weight * 100.0f);
            }
        }

        // Draws models (the first the body, the others sharing its bones) at a place, their DObj made the first time
        // (and again once the game has freed it, as it frees the client's DObjs with a map)
        GR::SceneSampler43 sampler;

        void ExportObject(Components::SceneObject kind, unsigned id, void* object, void* pose,
                          std::uint8_t category, float scale)
        {
            auto& capture = Components::SceneExport::Get();
            capture.Observe(kind, static_cast<int>(id), [&] {
                return sampler.Observe(object, pose, static_cast<int>(id), category, scale);
            });
        }

        void Draw(std::uint64_t key, const std::vector<std::string>& names, glm::vec3 origin, glm::vec3 angles,
                  float scale, glm::vec3 lightingOffset = glm::vec3(0.0f, 0.0f, 32.0f),
                  const ActorLogic::TreeWeights* shown = nullptr, const std::vector<std::string>* upcoming = nullptr,
                  Components::SceneObject kind = Components::SceneObject::Props,
                  const OverlayPlayback& overlay = {}, const LeftHand::Input* grip = nullptr)
        {
            // the animations it shows: those its tree has, else the tree made again with them too
            std::vector<std::string> animations;
            if (overlay.mask)
                animations.emplace_back(OVERLAY_ENTRY);
            if (shown)
            {
                for (const auto& entry : shown->animations)
                {
                    const auto& name = entry.clip ? entry.clip->animation : entry.animation;
                    if (animationParts.contains(name) && std::ranges::find(animations, name) == animations.end())
                        animations.push_back(name);
                }
                // (and its face's: those of the animations of the face that show)
                for (const auto& entry : shown->faces)
                    if (animationParts.contains(entry.animation) &&
                        std::ranges::find(animations, entry.animation) == animations.end())
                        animations.push_back(entry.animation);
            }
            auto found = drawnModels.find(key);
            const auto lacks = [&](const Drawn& drawn) {
                return std::ranges::any_of(animations, [&](const std::string& name) {
                    return std::ranges::find(drawn.animations, name) == drawn.animations.end();
                });
            };
            // (made again for other models, as a magazine leaves the gun: its animations kept too, so the blends of
            // what it plays don't jump)
            if (found != drawnModels.end() && shown && (lacks(found->second) || found->second.models != names))
            {
                // (those it had as well, so the tree isn't made again each time the actor goes between two; of those
                // not its clips', as the browser's previews, the latest few only: a tree of every one hovered grew to
                // the most, and each made again slower)
                constexpr std::size_t MAX_KEPT_OTHERS = 6;
                std::size_t others = 0;
                for (const auto& name : found->second.animations)
                {
                    if (name == OVERLAY_ENTRY || animations.size() >= MAX_ANIMATIONS ||
                        std::ranges::find(animations, name) != animations.end())
                        continue;
                    const bool clips = upcoming && std::ranges::find(*upcoming, name) != upcoming->end();
                    if (!clips && ++others > MAX_KEPT_OTHERS)
                        continue;
                    animations.push_back(name);
                }
            }
            if (found != drawnModels.end() &&
                (found->second.models != names || GetClientDObj(found->second.handle) != found->second.obj ||
                 found->second.overlay != overlay.mask ||
                 (shown && lacks(found->second)) || (!shown && found->second.tree)))
            {
                Retire(found->second);
                drawnModels.erase(found);
                RefreshOwnHandles();
                found = drawnModels.end();
            }
            if (found == drawnModels.end())
            {
                if (names.empty() || names.size() > 48)
                    return;
                // (one of another map's stays out: the catalog says, without going through the assets each frame)
                const auto catalog = Components::Actors::GetCatalog();
                if (!catalog)
                    return;
                // (models not loaded, tried before: not looked for each frame)
                if (const auto failed = failedModels.find(key); failed != failedModels.end() && failed->second == names)
                    return;
                failedModels[key] = names;
                std::array<DObjModel, 16> models{};
                std::uint32_t bones = 0;
                std::uint16_t count = 0;
                // the DObj's model of each entry (none for one left off), and the tags to hide after
                std::vector<std::int32_t> made(names.size(), -1);
                std::vector<std::uint32_t> firstBone(models.size(), 0);
                std::vector<std::pair<std::uint16_t, std::size_t>> hides;
                struct CamoEntry
                {
                    const std::uint8_t* camo;
                    std::int32_t set;
                    std::size_t entry;
                };
                std::vector<CamoEntry> camos;
                typedef std::uint32_t(__cdecl * SL_GetString_t)(const char* text);
                const auto SL_GetString = reinterpret_cast<SL_GetString_t>(GetGameAddresses().SL_GetString());
                for (std::size_t i = 0; i < names.size(); ++i)
                {
                    // ("~camo^set^entry": a camo's set on an entry's model, the camo its WeaponCamo)
                    if (names[i].starts_with('~'))
                    {
                        std::vector<std::string> fields;
                        for (std::size_t from = 1;;)
                        {
                            const auto caret = names[i].find('^', from);
                            fields.push_back(names[i].substr(from, caret == std::string::npos ? caret : caret - from));
                            if (caret == std::string::npos)
                                break;
                            from = caret + 1;
                        }
                        if (fields.size() == 3)
                            camos.push_back({reinterpret_cast<const std::uint8_t*>(std::stoull(fields[0])),
                                             std::stoi(fields[1]), std::stoul(fields[2])});
                        continue;
                    }
                    // ("!tag^entry": a tag of an entry's model hidden, the tag's script string)
                    if (names[i].starts_with('!'))
                    {
                        const auto caret = names[i].find('^');
                        if (caret != std::string::npos)
                            hides.emplace_back(static_cast<std::uint16_t>(std::stoul(names[i].substr(1, caret - 1))),
                                               std::stoul(names[i].substr(caret + 1)));
                        continue;
                    }
                    if (count >= models.size())
                        break;
                    // ("model@bone": one held on a bone of the first, as a gun in the right hand; "model@bone^entry
                    // ^x^y^z^pitch^yaw^roll" on a bone of another entry's model, moved and turned from it)
                    const auto at = names[i].find('@');
                    const auto modelName = names[i].substr(0, at);
                    if (!std::ranges::binary_search(catalog->props, modelName))
                    {
                        if (i == 0)
                            return;
                        continue;
                    }
                    const auto model = FindModel(modelName);
                    if (!model)
                    {
                        if (i == 0)
                            return;
                        continue;
                    }
                    // (the game counts every model's bones, shared or not: those past its most are left off)
                    if (bones + CountBones(model) > MAX_DOBJ_BONES)
                    {
                        if (i == 0)
                            return;
                        LOG_WARN("T6: {} left off {}: {} bones would be more than the game's {}", names[i],
                                 names.front(), bones + CountBones(model), MAX_DOBJ_BONES);
                        continue;
                    }
                    models[count] = {};
                    models[count].model = model;
                    if (at != std::string::npos && i > 0)
                    {
                        std::vector<std::string> fields;
                        for (std::size_t from = at + 1;;)
                        {
                            const auto caret = names[i].find('^', from);
                            fields.push_back(names[i].substr(from, caret == std::string::npos ? caret : caret - from));
                            if (caret == std::string::npos)
                                break;
                            from = caret + 1;
                        }
                        models[count].boneName = static_cast<std::uint16_t>(SL_GetString(fields[0].c_str()) & 0xFFFF);
                        if (fields.size() == 8)
                        {
                            const auto parent = std::stoul(fields[1]);
                            if (parent >= made.size() || made[parent] < 0)
                                continue;
                            models[count].parentModel = static_cast<std::uint16_t>(made[parent]);
                            for (std::size_t axis = 0; axis < 3; ++axis)
                            {
                                models[count].position[axis] = std::stof(fields[2 + axis]);
                                models[count].angles[axis] = std::stof(fields[5 + axis]);
                            }
                        }
                    }
                    made[i] = count;
                    firstBone[count] = bones;
                    ++count;
                    bones += CountBones(model);
                }
                const auto handle = FindFreeHandle();
                failedModels.erase(key);  // a full scene can have a handle free again on a later frame
                if (!handle)
                    return;

                // (a person's tree of its animations: XAnimCreateTree, 0x5F3530)
                typedef void*(__cdecl * XAnimCreateTree_t)(void* anims, Alloc_t alloc);
                typedef void(__cdecl * XAnimFreeTree_t)(void* tree, Free_t free);
                // (and those of its other clips, so a clip starting doesn't make the tree again then: an event at
                // its start, as a death's hit, had no bones to go off at)
                for (std::size_t i = 0; upcoming && i < upcoming->size() && animations.size() < MAX_ANIMATIONS; ++i)
                    if (animationParts.contains((*upcoming)[i]) &&
                        std::ranges::find(animations, (*upcoming)[i]) == animations.end())
                        animations.push_back((*upcoming)[i]);
                if (animations.size() > MAX_ANIMATIONS)
                    animations.resize(MAX_ANIMATIONS);
                // (the additive ones last, under their node)
                std::ranges::stable_partition(animations, [](const std::string& name) { return !IsAdditive(name); });
                std::uint8_t* anims = nullptr;
                void* tree = nullptr;
                if (shown && !animations.empty())
                {
                    anims = CreateAnimations(animations, CountNormal(animations), overlay.mask.get());
                    tree = anims ? reinterpret_cast<XAnimCreateTree_t>(GetGameAddresses().XAnimCreateTree())(anims, Alloc)
                                 : nullptr;
                    if (!tree)
                    {
                        std::free(anims);
                        anims = nullptr;
                        animations.clear();
                    }
                }
                else
                    animations.clear();

                typedef void*(__cdecl * Com_ClientDObjCreate_t)(DObjModel * models, std::uint16_t numModels, void* tree,
                                                               int handle, int localClientNum);
                const auto obj = reinterpret_cast<Com_ClientDObjCreate_t>(GetGameAddresses().Com_ClientDObjCreate())(
                    models.data(), count, tree, *handle, 0);
                if (!obj)
                {
                    if (tree)
                        reinterpret_cast<XAnimFreeTree_t>(GetGameAddresses().XAnimFreeTree())(tree, Free);
                    std::free(anims);
                    return;
                }
                const auto entity = GetEntity(*handle);
                std::memset(entity, 0, sizeof(Structures::centity_t));
                entity->nextState.number = *handle;
                // (the tags hidden: bits of the DObj's hidePartBits, 0x5C, by the bones of its models one after another)
                for (const auto& [tag, entry] : hides)
                {
                    if (entry >= made.size() || made[entry] < 0)
                        continue;
                    const auto modelIndex = static_cast<std::size_t>(made[entry]);
                    const auto model = static_cast<const std::uint8_t*>(models[modelIndex].model);
                    const auto boneNames = *reinterpret_cast<const std::uint16_t* const*>(model + 8);
                    const auto modelBones = CountBones(model);
                    for (std::uint32_t b = 0; boneNames && b < modelBones; ++b)
                    {
                        const auto bone = firstBone[modelIndex] + b;
                        if (boneNames[b] == tag && bone < 160)
                            reinterpret_cast<std::uint32_t*>(static_cast<std::uint8_t*>(obj) + 0x5C)[bone / 32] |=
                                0x80000000u >> (bone % 32);
                    }
                }
                found = drawnModels.emplace(key, Drawn{names, *handle, obj}).first;
                MarkOwnHandle(*handle);
                found->second.overlay = overlay.mask;
                // (the camos, a mask of the DObj's models each)
                for (const auto& camo : camos)
                {
                    if (camo.entry >= made.size() || made[camo.entry] < 0)
                        continue;
                    const auto mask = 1u << made[camo.entry];
                    const auto same = std::ranges::find_if(found->second.camos, [&](const Drawn::Camo& c) {
                        return c.camo == camo.camo && c.set == camo.set;
                    });
                    if (same != found->second.camos.end())
                        same->mask |= mask;
                    else
                        found->second.camos.push_back({camo.camo, camo.set, mask});
                }
                found->second.animations = animations;
                // (what bones its animations move, the first time each is in a tree: for working out the upper body
                // ones' legs)
                for (const auto& name : animations)
                {
                    if (name == OVERLAY_ENTRY)
                        continue;
                    static std::set<std::string> described;
                    if (!described.insert(name).second)
                        continue;
                    const auto parts = animationParts.at(name);
                    const auto boneNames = *reinterpret_cast<const std::uint16_t* const*>(parts + 0x40);
                    const auto count = *(parts + 0x18 + 9);
                    typedef std::uint32_t(__cdecl * SL_FindString_t)(const char* text);
                    const auto SL_FindString = reinterpret_cast<SL_FindString_t>(GetGameAddresses().SL_FindString());
                    std::string has;
                    for (const auto bone : {"j_mainroot", "pelvis", "torso_stabilizer", "j_spinelower", "j_hip_le",
                                            "j_knee_le", "j_ankle_le", "j_neck", "j_wrist_ri", "tag_origin"})
                    {
                        const auto id = static_cast<std::uint16_t>(SL_FindString(bone) & 0xFFFF);
                        const bool found = boneNames && id && std::find(boneNames, boneNames + count, id) !=
                                                                  boneNames + count;
                        has += std::format(" {}{}", found ? "+" : "-", bone);
                    }
                    std::array<std::uint8_t, 10> counts{};
                    std::memcpy(counts.data(), parts + 0x18, counts.size());
                    LOG_DEBUG("T6: {} moves {} bones ({} {} {} {} {} {} {} {} {}),{}; {} frames, asset type {}", name,
                              count, counts[0], counts[1], counts[2], counts[3], counts[4], counts[5], counts[6],
                              counts[7], counts[8], has, *reinterpret_cast<const std::uint16_t*>(parts + 0xE),
                              *(parts + 0x23));
                }
                found->second.anims = anims;
                found->second.tree = tree;
                // (how the moving ones move the root through a play, the first time one is in a tree)
                for (std::size_t i = 0; anims && i < animations.size(); ++i)
                {
                    if (animations[i] == OVERLAY_ENTRY)
                        continue;
                    const auto parts = animationParts.at(animations[i]);
                    if (*(parts + PARTS_DELTA) && !IsAdditive(animations[i]) &&
                        !Components::Actors::GetAnimationRootMotion(animations[i]))
                        Components::Actors::SetAnimationRootMotion(
                            animations[i], MeasureRootMotion(anims, EntryOf(i, CountNormal(animations)), parts));
                }
                LOG_DEBUG("T6: made {} ({} bones in all) on handle {:#x}, {} animations", names.front(), bones,
                          *handle, animations.size());
            }

            auto& drawn = found->second;
            const auto entity = GetEntity(drawn.handle);
            if (!entity)
                return;
            // (how far it moved since the frame before: none for a jump, as the film seeks or it's put elsewhere)
            {
                float lead[3] = {origin.x - entity->pose.origin[0], origin.y - entity->pose.origin[1],
                                 origin.z - entity->pose.origin[2]};
                if (lead[0] * lead[0] + lead[1] * lead[1] + lead[2] * lead[2] > 3000.0f * 3000.0f)
                    lead[0] = lead[1] = lead[2] = 0.0f;
                SetHandleLead(drawn.handle, lead);
            }
            std::memcpy(entity->pose.origin, &origin.x, sizeof(float) * 3);
            std::memcpy(entity->pose.angles, &angles.x, sizeof(float) * 3);
            if (shown && drawn.tree)
                Animate(drawn, *shown, overlay);

            // as the client's general entities are (0x7A1DD0): lit from a little above where it stands
            typedef void(__cdecl * R_AddDObjToScene_t)(void* obj, void* pose, int entnum, std::uint32_t renderFlags,
                                                       const float* lightingOrigin, const float* a, const float* b,
                                                       int c, int d, void* e, float f, float scale, int g);
            const glm::vec3 lighting = origin + lightingOffset;
            const float zeros[2] = {};
            // (its camos, for this frame: the images where a camo goes replaced by the set's, and the pattern's offset
            // and scale, as the client does a player's gun's)
            std::int32_t overrides = -1;
            for (const auto& camo : drawn.camos)
            {
                // (a camo that is materials of its own: each of the gun's materials it covers drawn as the camo's,
                // with the camo's constants, and the camo's keeping what its flags say of the gun's own material,
                // the images of the same kind: as the client does, 0x437760)
                if (camo.set >= CAMO_MATERIAL_SET)
                {
                    typedef bool(__cdecl * R_AddMaterialOverride_t)(std::uint32_t mask, const void* from, const void* to,
                                                                   std::int32_t* slot);
                    typedef bool(__cdecl * R_AddMaterialConstOverride_t)(std::uint32_t mask, const void* material,
                                                                        std::uint32_t code, float x, float y, float z,
                                                                        float w, std::int32_t* slot);
                    typedef bool(__cdecl * R_AddMaterialImageOverride_t)(std::uint32_t mask, const void* material,
                                                                        const void* from, const void* to,
                                                                        std::int32_t* slot);
                    const auto materialOverride =
                        reinterpret_cast<R_AddMaterialOverride_t>(GetGameAddresses().R_AddMaterialOverride());
                    const auto constOverride =
                        reinterpret_cast<R_AddMaterialConstOverride_t>(GetGameAddresses().R_AddMaterialConstOverride());
                    // (R_AddImageOverride hands on to it: the call at its +0x16)
                    const auto imageStub = static_cast<const std::uint8_t*>(
                        reinterpret_cast<const void*>(GetGameAddresses().R_AddImageOverride()));
                    const auto imageOverride =
                        imageStub && imageStub[0x16] == 0xE8
                            ? reinterpret_cast<R_AddMaterialImageOverride_t>(
                                  imageStub + 0x1B + *reinterpret_cast<const std::int32_t*>(imageStub + 0x17))
                            : nullptr;
                    const auto index = static_cast<std::uint32_t>(camo.set - CAMO_MATERIAL_SET);
                    const auto sets = *reinterpret_cast<const std::uint8_t* const*>(camo.camo + CAMO_MATERIALS);
                    const auto setCount = *reinterpret_cast<const std::uint32_t*>(camo.camo + CAMO_MATERIAL_COUNT);
                    if (!sets || index >= setCount || !materialOverride || !constOverride)
                        continue;
                    const auto set = sets + index * CAMO_MATERIAL_SET_SIZE;
                    const auto count = std::min<std::uint32_t>(*reinterpret_cast<const std::uint32_t*>(set), 16);
                    const auto materials = *reinterpret_cast<const std::uint8_t* const*>(set + 4);
                    constexpr std::uint32_t CAMO_CONSTANT = 0xB9;
                    constexpr std::size_t MATERIAL_TEXTURE_COUNT_AT = 0x54, MATERIAL_TEXTURES_AT = 0x60,
                                          TEXTURE_SIZE = 16, TEXTURE_SEMANTIC = 7, TEXTURE_IMAGE_AT = 12;
                    // what of the gun's material the camo's keeps, by flag: the gun's images of one kind in the
                    // place of the camo's of another
                    constexpr std::array<std::array<std::uint32_t, 3>, 3> KEPT{{{1, 2, 2}, {2, 5, 0xD}, {4, 8, 0xE}}};
                    static std::set<std::pair<const std::uint8_t*, std::int32_t>> logged;
                    const bool log = logged.insert({camo.camo, camo.set}).second;
                    std::uint32_t put = 0;
                    for (std::uint32_t m = 0; materials && m < count; ++m)
                    {
                        const auto entry = materials + m * CAMO_MATERIAL_SIZE;
                        const auto flags = *reinterpret_cast<const std::uint16_t*>(entry);
                        const auto pairs = std::min<std::uint32_t>(*reinterpret_cast<const std::uint16_t*>(entry + 2), 32);
                        const auto from = *reinterpret_cast<const std::uint8_t* const* const*>(entry + 4);
                        const auto to = *reinterpret_cast<const std::uint8_t* const* const*>(entry + 8);
                        const auto constants = reinterpret_cast<const float*>(entry + 0xC);
                        for (std::uint32_t i = 0; from && to && i < pairs; ++i)
                        {
                            const auto gun = from[i], with = to[i];
                            if (!gun || !with || gun == with || !materialOverride(camo.mask, gun, with, &overrides))
                                continue;
                            ++put;
                            constOverride(camo.mask, with, CAMO_CONSTANT, constants[0], constants[1], constants[2],
                                          constants[3] + ((flags & 2) ? 10.0f : 0.0f), &overrides);
                            if (!flags || !imageOverride)
                                continue;
                            const auto gunTextures = *reinterpret_cast<const std::uint8_t* const*>(gun + MATERIAL_TEXTURES_AT);
                            const auto withTextures =
                                *reinterpret_cast<const std::uint8_t* const*>(with + MATERIAL_TEXTURES_AT);
                            const auto gunCount = gun[MATERIAL_TEXTURE_COUNT_AT], withCount = with[MATERIAL_TEXTURE_COUNT_AT];
                            if (!gunTextures || !withTextures)
                                continue;
                            for (const auto& kept : KEPT)
                            {
                                if (!(flags & kept[0]))
                                    continue;
                                for (std::uint32_t t = 0; t < gunCount; ++t)
                                {
                                    if (gunTextures[t * TEXTURE_SIZE + TEXTURE_SEMANTIC] != kept[1])
                                        continue;
                                    for (std::uint32_t u = 0; u < withCount; ++u)
                                        if (withTextures[u * TEXTURE_SIZE + TEXTURE_SEMANTIC] == kept[2])
                                            imageOverride(camo.mask, with,
                                                          *reinterpret_cast<const void* const*>(
                                                              withTextures + u * TEXTURE_SIZE + TEXTURE_IMAGE_AT),
                                                          *reinterpret_cast<const void* const*>(
                                                              gunTextures + t * TEXTURE_SIZE + TEXTURE_IMAGE_AT),
                                                          &overrides);
                                }
                            }
                        }
                    }
                    if (log)
                        LOG_DEBUG("T6: camo materials {} on models {:#x}: {} of the gun's materials drawn as the camo's",
                                  index, camo.mask, put);
                    continue;
                }
                const auto sets = *reinterpret_cast<const std::uint8_t* const*>(camo.camo + CAMO_SETS);
                const auto setCount = *reinterpret_cast<const std::uint32_t*>(camo.camo + CAMO_SET_COUNT);
                if (!sets || camo.set < 0 || static_cast<std::uint32_t>(camo.set) >= setCount)
                    continue;
                const auto set = sets + camo.set * CAMO_SET_SIZE;
                typedef bool(__cdecl * R_AddImageOverride_t)(std::uint32_t mask, const void* from, const void* to,
                                                            std::int32_t* slot);
                typedef bool(__cdecl * R_AddConstOverride_t)(std::uint32_t mask, std::uint32_t code, float x, float y,
                                                            float z, float w, std::int32_t* slot);
                const auto imageOverride = reinterpret_cast<R_AddImageOverride_t>(GetGameAddresses().R_AddImageOverride());
                const auto constOverride = reinterpret_cast<R_AddConstOverride_t>(GetGameAddresses().R_AddConstOverride());
                const auto image = [](const std::uint8_t* at) {
                    return *reinterpret_cast<const std::uint8_t* const*>(at);
                };
                // (a camo's images are streamed from the disk as the game uses them: one not in memory yet, its
                // texture none, isn't put on, as the renderer would wait for it and hung the game)
                // (and one whose texture isn't Direct3D's, never loaded: what a camo of a map pack that isn't
                // installed has. Looked at again only when what is there changes)
                const auto resident = [](const std::uint8_t* gfxImage) {
                    static std::map<const std::uint8_t*, std::pair<const void*, bool>> looked;
                    if (!gfxImage)
                        return false;
                    const auto texture = *reinterpret_cast<const void* const*>(gfxImage);
                    auto& seen = looked[gfxImage];
                    if (seen.first != texture || !texture)
                        seen = {texture, IsDrawableTexture(texture)};
                    return seen.second;
                };
                const auto solid = image(set), pattern = image(set + 4);
                const bool ready = (!solid || resident(solid)) && (!pattern || resident(pattern));
                static std::set<std::pair<const std::uint8_t*, std::int32_t>> logged;
                if (logged.insert({camo.camo, camo.set}).second)
                    LOG_DEBUG("T6: camo set {} on models {:#x}: solid {} ({}), pattern {} ({}){}", camo.set, camo.mask,
                              solid ? *reinterpret_cast<const char* const*>(solid + IMAGE_NAME) : "none",
                              resident(solid) ? "loaded" : "not loaded",
                              pattern ? *reinterpret_cast<const char* const*>(pattern + IMAGE_NAME) : "none",
                              resident(pattern) ? "loaded" : "not loaded", ready ? "" : "; left off");
                if (!ready)
                    continue;
                if (solid && image(camo.camo + CAMO_SOLID_BASE))
                    imageOverride(camo.mask, image(camo.camo + CAMO_SOLID_BASE), solid, &overrides);
                if (pattern && image(camo.camo + CAMO_PATTERN_BASE))
                    imageOverride(camo.mask, image(camo.camo + CAMO_PATTERN_BASE), pattern, &overrides);
                const auto values = reinterpret_cast<const float*>(set + 8);
                constOverride(camo.mask, 0xB5, values[0], values[1], values[2], 1.0f, &overrides);
            }
            // (what the tree's animations move is only left to the game where there is a tree to move it)
            PoseFace(key, drawn.obj, entity, drawn.tree ? shown : nullptr);
            // (the left hand on the gun's grip, for a person with a gun in hand: where a tree has the arm)
            if (grip && drawn.tree)
                PoseGrip(key, drawn, entity, *grip);
            if (key != PREVIEW_KEY && Components::SceneExport::Get().Active())
            {
                // The file format predates Iris. Placed actors use Player and placed props use Vehicle
                // (a generic model-bearing track) so the existing Blender reader can import them.
                const auto category = kind == Components::SceneObject::Actors ? 0 : 2;
                ExportObject(kind, workbench::capture::IrisEntityId(key), drawn.obj, entity,
                             static_cast<std::uint8_t>(category), std::max(scale, 0.01f));
            }
            reinterpret_cast<R_AddDObjToScene_t>(GetGameAddresses().R_AddDObjToScene())(
                drawn.obj, entity, drawn.handle, 0, &lighting.x, &zeros[0], &zeros[1], -1, overrides, nullptr, 0.0f,
                std::max(scale, 0.01f), 0);
            drawn.drawn = true;

            if (!loggedFirst)
            {
                loggedFirst = true;
                LOG_DEBUG("T6: drawing {} at ({:.0f}, {:.0f}, {:.0f})", names.front(), origin.x, origin.y, origin.z);
            }
        }
    }  // namespace

    namespace
    {
        // The packs: zones of the game's loaded for more characters and their animations (multiplayer's other factions,
        // the campaign's common animations), queued for the game's database thread (QueueZone) as the film plays on.
        // Nothing is freed: a pack loaded stays, with the others, until the game closes.
        struct PackInfo
        {
            const char* zone;
            const char* name;
            const char* group;
        };
        constexpr std::array<PackInfo, 7> PACKS = {{
            {"faction_seals_mp", "Navy SEALs", "Multiplayer"},
            {"faction_pmc_mp", "Mercenaries", "Multiplayer"},
            {"faction_pla_mp", "PLA", "Multiplayer"},
            {"faction_isa_mp", "ISA", "Multiplayer"},
            {"faction_cd_mp", "Cordis Die", "Multiplayer"},
            {"faction_fbi_mp", "FBI", "Multiplayer"},
            {"faction_multiteam_mp", "Multi-team", "Multiplayer"},
        }};
        std::mutex packMutex;
        bool packedNamed = false;  // the campaign animations' bones' script strings made for this film
        std::string requestedPack = "\x01";  // under packMutex; \x01 for none asked for
        std::string loadedPack, loadingPack, packError;
        int loadingFrames = 0;
        std::size_t countBefore = 0;
        // the assets registered as a pack loads: it's loaded once they've grown and stopped growing, or not after
        // PACK_WAIT_FRAMES (a big zone loads over many frames)
        std::size_t assetsBefore = 0, assetsSeen = 0;
        int steadyChecks = 0;
        constexpr int PACK_CHECK_FRAMES = 15, PACK_WAIT_FRAMES = 1800;

        std::size_t CountAssets();

        void BuildCatalog();

        // whether the game has a zone of that name loaded (or one it's loading), by its list of them
        bool IsZoneLoaded(std::string_view zone)
        {
            const auto count = reinterpret_cast<const std::int32_t*>(GetGameAddresses().g_zoneCount());
            const auto flags = reinterpret_cast<const std::uint8_t*>(GetGameAddresses().g_zoneFlags());
            if (!count || !flags || *count <= 0 || *count > 64)
                return false;
            for (std::int32_t i = 0; i < *count; ++i)
            {
                const auto name = reinterpret_cast<const char*>(flags + i * 0x48 + 4);
                if (std::string_view(name, strnlen(name, 64)) == zone)
                    return true;
            }
            return false;
        }

        struct XZoneInfo
        {
            const char* name;
            std::int32_t allocFlags;
            std::int32_t freeFlags;
        };
        typedef void(__cdecl * DB_LoadXAssets_t)(XZoneInfo * zoneInfo, std::uint32_t count, std::int32_t sync,
                                                 std::int32_t);
        DB_LoadXAssets_t DB_LoadXAssets_Trampoline = nullptr;
        typedef void(__cdecl * DB_QueueZones_t)(XZoneInfo * zoneInfo, std::uint32_t count);
        DB_QueueZones_t DB_QueueZones_Trampoline = nullptr;

        // The pack loaded with each film: the game loads it with the film's map, as it loads the map's zones (a
        // zone loaded as a film plays hung the game, or stopped the film), and frees it with the map. Kept in a
        // file in the game's folder, for the films after a restart too.
        std::mutex filmPackMutex;
        std::string filmPack;  // under filmPackMutex
    }  // namespace

    namespace
    {
        // A pack whose load never finished hung the game (the campaign's did, as a film played): its name is written
        // to a file in the game's folder as it starts loading, and the file goes once it's loaded. Found there as
        // the game starts again, that pack is left out from then on, kept in a second file.
        std::filesystem::path GameFolder()
        {
            char path[MAX_PATH]{};
            GetModuleFileNameA(nullptr, path, MAX_PATH);
            return std::filesystem::path(path).parent_path();
        }

        // Where a pack's file is. The release carries its packs in Plugins\T6iris\packs, so that copying the Plugins
        // folder is all an install takes; a pack a player builds (the other games' animations) and an install of before
        // have it next to the game's .exe, which is where it's looked for when the release's folder hasn't it. Where both
        // have it, the release's is read: the other is what an earlier install left.
        std::filesystem::path PackFile(const char* name)
        {
            std::error_code error;
            auto shipped = GameFolder() / "Plugins" / "T6iris" / "packs" / name;
            if (std::filesystem::is_regular_file(shipped, error))
                return shipped;
            return GameFolder() / name;
        }
        std::filesystem::path PendingFile()
        {
            return GameFolder() / "T6iris-pack-loading-with-film.txt";
        }
        std::filesystem::path FrozeFile()
        {
            return GameFolder() / "T6iris-packs-that-broke-a-film.txt";
        }

        std::vector<std::string> ReadLines(const std::filesystem::path& path)
        {
            std::vector<std::string> lines;
            std::ifstream file(path);
            for (std::string line; std::getline(file, line);)
            {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                    line.pop_back();
                if (!line.empty())
                    lines.push_back(line);
            }
            return lines;
        }

        // the packs that froze the game, read once (and the one that was loading as it last closed added)
        const std::vector<std::string>& FrozenPacks()
        {
            static const auto packs = [] {
                std::error_code error;
                auto frozen = ReadLines(FrozeFile());
                for (const auto& pack : ReadLines(PendingFile()))
                {
                    LOG_WARN("T6: the pack {} was loading with a film as the game last closed; it's left out from now "
                             "on (delete {} to try it again)",
                             pack, FrozeFile().string());
                    if (std::ranges::find(frozen, pack) == frozen.end())
                    {
                        frozen.push_back(pack);
                        std::ofstream(FrozeFile(), std::ios::app) << pack << "\n";
                    }
                }
                std::filesystem::remove(PendingFile(), error);
                return frozen;
            }();
            return packs;
        }

        std::filesystem::path FilmPackFile()
        {
            return GameFolder() / "T6iris-pack.txt";
        }

        void SaveFilmPack(const std::string& pack)
        {
            std::error_code error;
            if (pack.empty())
                std::filesystem::remove(FilmPackFile(), error);
            else
                std::ofstream(FilmPackFile(), std::ios::trunc) << pack << "\n";
        }

        void MarkLoading(const std::string& pack)
        {
            std::error_code error;
            if (pack.empty())
                std::filesystem::remove(PendingFile(), error);
            else
                std::ofstream(PendingFile(), std::ios::trunc) << pack << "\n";
        }
    }  // namespace

    namespace
    {
        // The zones the database is handed (DB_QueueZones, hooked): with the film's map (the zone of an mp_ map, not
        // its loading screen's or patch's) comes the film's pack, allocated as the map is so the game frees it with
        // the map
        void __cdecl DB_QueueZones_Hook(XZoneInfo* zoneInfo, std::uint32_t count)
        {
            const XZoneInfo* level = nullptr;
            std::string names;
            for (std::uint32_t i = 0; zoneInfo && i < count && i < 32; ++i)
            {
                const std::string_view name = zoneInfo[i].name ? zoneInfo[i].name : "";
                names += std::format(" {}({:#x})", name.empty() ? "-" : name, zoneInfo[i].allocFlags);
                if (name.starts_with("mp_") && name.find("_load") == std::string_view::npos &&
                    name.find("_patch") == std::string_view::npos)
                    level = &zoneInfo[i];
            }
            LOG_DEBUG("T6: the database is handed zones{}", names);
            std::string pack;
            {
                std::lock_guard lock(filmPackMutex);
                pack = filmPack;
            }
            if (level && !pack.empty() && std::ranges::find(FrozenPacks(), pack) == FrozenPacks().end() &&
                !IsZoneLoaded(pack) && count < 16)
            {
                std::vector<XZoneInfo> zones(zoneInfo, zoneInfo + count);
                zones.push_back({pack.c_str(), level->allocFlags, 0});
                LOG_INFO("T6: the pack {} loads with the map {} (allocated {:#x})", pack, level->name,
                         level->allocFlags);
                MarkLoading(pack);
                // (the names are copied as it's handed them)
                DB_QueueZones_Trampoline(zones.data(), static_cast<std::uint32_t>(zones.size()));
                return;
            }
            DB_QueueZones_Trampoline(zoneInfo, count);
        }

        void __cdecl DB_LoadXAssets_Hook(XZoneInfo* zoneInfo, std::uint32_t count, std::int32_t sync, std::int32_t unknown)
        {
            std::string names;
            for (std::uint32_t i = 0; zoneInfo && i < count && i < 32; ++i)
                names += std::format(" {}({:#x}, free {:#x})", zoneInfo[i].name ? zoneInfo[i].name : "-",
                                     zoneInfo[i].allocFlags, zoneInfo[i].freeFlags);
            LOG_DEBUG("T6: the game loads zones{}{}", names, sync ? " (synced)" : "");
            DB_LoadXAssets_Trampoline(zoneInfo, count, sync, unknown);
        }
    }  // namespace

    namespace
    {
        // A multi-pass capture's elements (Components::Rendering's flags, as the pass recorded or looked at sets
        // them): what's drawn of the DObjs, the players (the clients' entities, 0 to 17, and the actors) or the rest
        // (the props, the map's script models and vehicles), and the world's geometry and effects, by their dvars
        enum class Drawing
        {
            Game,
            Person,
            Prop,
        };
        Drawing drawing = Drawing::Game;
        constexpr int MAX_CLIENTS = 18;

        // A player's gun out of the picture: the gun and what is on it are models of the player's own DObj (its
        // count at the DObj's +9, the models at +0x78), their bones after the body's. Those bones are worked out
        // (the game works out a bone when it is asked for and leaves those it has, see CG_DObjGetWorldBoneMatrix)
        // and put far under the map, where what is skinned to them is drawn.
        void HidePlayerGun(void* obj, void* pose, int entnum)
        {
            constexpr std::size_t DOBJ_NUM_MODELS = 9, DOBJ_SKEL = 0x54, DOBJ_MODELS = 0x78;
            struct SkelBone
            {
                float quat[4];
                float trans[3];
                float transWeight;
            };
            const auto bytes = static_cast<const std::uint8_t*>(obj);
            const auto count = bytes[DOBJ_NUM_MODELS];
            const auto models = *reinterpret_cast<const void* const* const*>(bytes + DOBJ_MODELS);
            if (!models || IsBadReadPtr(models, count * sizeof(void*)))
                return;
            static std::set<int> told;
            const bool tell = told.insert(entnum).second;
            std::string names;
            std::uint32_t bone = 0;
            std::vector<std::uint32_t> hidden;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const auto model = models[i];
                if (!model || IsBadReadPtr(model, 8))
                    return;
                const auto name = *reinterpret_cast<const char* const*>(model);
                const auto bones = CountBones(model);
                const std::string_view text = name && !IsBadReadPtr(name, 1) ? name : "";
                const bool gun = text.find("wpn_") != text.npos || text.find("weapon") != text.npos ||
                                 text.find("attach") != text.npos;
                if (tell)
                    names += std::format(" {}{}({})", text, gun ? "*" : "", bones);
                // (the first is the body, whatever it is called)
                if (gun && i > 0)
                    for (std::uint32_t b = bone; b < bone + bones && b < MAX_DOBJ_BONES; ++b)
                        hidden.push_back(b);
                bone += bones;
            }
            if (tell)
                LOG_DEBUG("T6: player {}'s models (* its gun's, with their bones):{}", entnum, names);
            for (const auto b : hidden)
            {
                float axis[3][3]{}, origin[3]{};
                if (!Bones::GetWorldBoneByIndex(pose, obj, static_cast<std::uint8_t>(b), axis, origin))
                    return;
            }
            const auto skel = *reinterpret_cast<SkelBone* const*>(bytes + DOBJ_SKEL);
            if (!skel || hidden.empty() || IsBadWritePtr(skel + hidden.front(), sizeof(SkelBone)))
                return;
            // (once: the bones may be this frame's still, as the film stands)
            for (const auto b : hidden)
                if (skel[b].trans[2] > -500000.0f)
                    skel[b].trans[2] -= 1000000.0f;
        }
        typedef void(__cdecl * R_AddDObjToSceneHooked_t)(void* obj, void* pose, int entnum, std::uint32_t renderFlags,
                                                          const float* lightingOrigin, const float* a, const float* b,
                                                          int c, int d, void* e, float f, float scale, int g);
        R_AddDObjToSceneHooked_t R_AddDObjToScene_Trampoline = nullptr;

#ifdef IRIS_RT
        // The overrides the game gave an object as it handed it to the renderer. R_AddImageOverride, R_AddMaterialOverride and the others
        // write 32-byte entries into a table in the renderer's frame data, each pointing to the one before it for the same object, and the
        // 'overrides' slot R_AddDObjToScene is given is the last of them (SceneOverrides.hpp). A weapon's camo is made of them, and is in
        // none of the weapon's own textures: the ray tracer is told, to take those surfaces' colour from the game's picture.
        // The table is found through the function that fills it, which starts with "mov eax, [frame data]; add eax, <the count's place>"
        // 0x16 bytes in; the entries follow the count by 4 bytes.
        struct OverrideTable
        {
            const std::uint8_t* const* frame = nullptr;   // the game's pointer to the frame data
            std::uint32_t countAt = 0;
        };
        const OverrideTable& GetOverrideTable()
        {
            static OverrideTable table;
            static bool looked = false;
            if (std::exchange(looked, true))
                return table;
            const auto function = reinterpret_cast<const std::uint8_t*>(GetGameAddresses().R_AddMaterialOverride());
            if (function && !IsBadReadPtr(function, 0x20) && function[0x16] == 0xA1 && function[0x1B] == 0x05)
            {
                std::uint32_t frameAt = 0;
                std::memcpy(&frameAt, function + 0x17, sizeof(frameAt));
                std::memcpy(&table.countAt, function + 0x1C, sizeof(table.countAt));
                table.frame = reinterpret_cast<const std::uint8_t* const*>(static_cast<std::uintptr_t>(frameAt));
                LOG_DEBUG("T6: the game's override table: frame data at {}, its count at +{:#x}",
                          static_cast<const void*>(table.frame), table.countAt);
            }
            else
                LOG_WARN("T6: the game's table of image and material overrides wasn't found: weapon camos are not told to "
                         "the ray tracer");
            return table;
        }

        void ReadObjectOverrides(int slot, std::vector<SceneOverrides::Override>& out)
        {
            out.clear();
            if (slot < 0)
                return;
            const auto& table = GetOverrideTable();
            if (!table.frame || IsBadReadPtr(table.frame, sizeof(void*)))
                return;
            const auto data = *table.frame;
            if (!data || IsBadReadPtr(data + table.countAt, sizeof(std::uint32_t)))
                return;
            // (the entries made so far this frame: a slot past them is an old one)
            const auto used = std::min<std::uint32_t>(*reinterpret_cast<const std::uint32_t*>(data + table.countAt),
                                                      SceneOverrides::TABLE_ENTRIES);
            const auto entries = data + table.countAt + sizeof(std::uint32_t);
            SceneOverrides::ReadChain(
                slot,
                [&](std::uint32_t index, SceneOverrides::RawEntry& entry) {
                    const auto at = entries + static_cast<std::size_t>(index) * sizeof(entry);
                    if (index >= used || IsBadReadPtr(at, sizeof(entry)))
                        return false;
                    std::memcpy(&entry, at, sizeof(entry));
                    return true;
                },
                out);
        }
#endif  // IRIS_RT

        void __cdecl R_AddDObjToScene_Hook(void* obj, void* pose, int entnum, std::uint32_t renderFlags,
                                           const float* lightingOrigin, const float* a, const float* b, int c, int d,
                                           void* e, float f, float scale, int g)
        {
            // Both native view-gun paths submit with no entity number (1023).
            constexpr int ENTITYNUM_NONE = 1023;
            if (drawing == Drawing::Game && entnum == ENTITYNUM_NONE)
                Lights::OnViewGunSubmitted(obj, pose);
            if (drawing == Drawing::Game && Components::SceneExport::Get().Active() &&
                obj && pose && GR::Readable(pose, 3))
            {
                using Object = Components::SceneObject;
                const auto type = static_cast<const std::uint8_t*>(pose)[2];
                if (g == 1 || type == 0x15)
                    ExportObject(Object::Viewmodel, 0, obj, pose, 3, scale);
                else if (entnum >= 0 && entnum < 0x700)
                {
                    switch (type)
                    {
                    case 0x01:
                        ExportObject(Object::Players, obj == GetClientDObj(entnum) ? entnum : entnum + 0x800,
                                     obj, pose, 0, scale);
                        break;
                    case 0x02: case 0x03: case 0x12:
                        ExportObject(Object::Players, entnum, obj, pose, 1, scale);
                        break;
                    case 0x0b: case 0x0c: case 0x0d: case 0x0e: case 0x0f:
                        ExportObject(Object::Killstreaks, entnum, obj, pose, 2, scale);
                        break;
                    case 0x04:
                        ExportObject(Object::Projectiles, entnum, obj, pose, 5, scale);
                        break;
                    }
                }
            }
            const auto flags = Components::Rendering::GetRenderingFlags();
            if (flags == Types::RenderingFlags_DrawWorld && drawing == Drawing::Prop)
                return;
            // (for finding why a pass shows what it shouldn't: what it draws and leaves out, by entity, every 2 s)
            static std::map<int, std::pair<int, int>> seen;  // entnum: drawn, left out
            static ULONGLONG lastReport = 0;
            bool left = false;
            const auto report = [&] {
                auto& counts = seen[drawing == Drawing::Game ? entnum : (drawing == Drawing::Person ? -100 : -200)];
                (left ? counts.second : counts.first)++;
                if (const auto now = GetTickCount64(); now - lastReport > 2000)
                {
                    lastReport = now;
                    std::string text;
                    for (const auto& [number, count] : seen)
                        text += std::format(" {}:{}/{}", number == -100 ? std::string("actors")
                                                         : number == -200 ? std::string("props")
                                                                          : std::to_string(number),
                                            count.first, count.second);
                    LOG_DEBUG("T6: the pass (flags {:#x}, keeps {:#x}) drew/left out of the DObjs, by entity:{}",
                              static_cast<int>(flags), Components::Rendering::GetGreenScreenKeeps(), text);
                    seen.clear();
                }
            };
            if (flags != Types::RenderingFlags_DrawEverything)
            {
                const bool player = drawing == Drawing::Game && entnum >= 0 && entnum < MAX_CLIENTS;
                const bool person = drawing == Drawing::Person || player;
                // (a Green screen's: the players, actors and props it keeps, each its own)
                if (flags == Types::RenderingFlags_DrawPlayers)
                {
                    const auto keeps = Components::Rendering::GetGreenScreenKeeps();
                    const auto kind = player                        ? Components::Rendering::GreenScreen_Players
                                      : drawing == Drawing::Person ? Components::Rendering::GreenScreen_Actors
                                      : drawing == Drawing::Prop   ? Components::Rendering::GreenScreen_Props
                                                                   : 0u;
                    // (a player's other DObj than its own body is the gun it holds)
                    const bool gun = player && obj != GetClientDObj(entnum);
                    // (the first person gun and its hands, drawn with no entity's number (0x69CC4E): a gun, whose
                    // ever it is)
                    const bool viewGun = drawing == Drawing::Game && entnum == ENTITYNUM_NONE;
                    if (viewGun ? !(keeps & Components::Rendering::GreenScreen_Guns)
                                : (!(keeps & kind) || (gun && !(keeps & Components::Rendering::GreenScreen_Guns))))
                    {
                        left = true;
                        report();
                        return;
                    }
                }
                else if (!(flags & (person ? Types::RenderingFlags_DrawPlayers : Types::RenderingFlags_DrawWorld)))
                {
                    left = true;
                    report();
                    return;
                }
                report();
            }
            // (a Green screen without the guns: a player's is a part of the player)
            if (flags == Types::RenderingFlags_DrawPlayers && drawing == Drawing::Game && entnum >= 0 &&
                entnum < MAX_CLIENTS && obj && pose &&
                !(Components::Rendering::GetGreenScreenKeeps() & Components::Rendering::GreenScreen_Guns))
                HidePlayerGun(obj, pose, entnum);
#ifdef IRIS_RT
            {
                thread_local std::vector<SceneOverrides::Override> overrides;
                ReadObjectOverrides(d, overrides);
                D3D11::NoteSceneObject(obj, drawing == Drawing::Person ? 1 : (drawing == Drawing::Prop ? 2 : 0), entnum,
                                       overrides);
            }
#endif
            R_AddDObjToScene_Trampoline(obj, pose, entnum, renderFlags, lightingOrigin, a, b, c, d, e, f, scale, g);
        }

        // whether a pass leaves the world out now (a Green screen that keeps it draws it)
        bool PassLeavesWorldOut()
        {
            const auto flags = Components::Rendering::GetRenderingFlags();
            return flags != Types::RenderingFlags_DrawEverything && !(flags & Types::RenderingFlags_DrawWorld) &&
                   !(Components::Rendering::GetGreenScreenKeeps() & Components::Rendering::GreenScreen_World);
        }

        std::array<float, 3> CopyPoint(const float* point)
        {
            return {point[0], point[1], point[2]};
        }

        // The impact path and the visual tracer can report the same shot on the same thread.
        struct RenderedBullet
        {
            int tick;
            int shooter;
            std::array<float, 3> hit;
        };
        thread_local std::optional<RenderedBullet> lastRenderedBullet;

        using BulletSegment = bool(__cdecl*)(int, int, const float*, const float*, void*);
        BulletSegment BulletSegment_Trampoline = nullptr;
        std::uintptr_t bulletImpactReturn = 0;
        std::uintptr_t visualTracerReturn = 0;
        bool traceBulletCapture = false;

        bool __cdecl BulletSegment_Hook(int localClient, int shooter, const float* start,
                                        const float* hit, void* impactData)
        {
            const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
            auto& capture = Components::SceneExport::Get();
            if (caller == bulletImpactReturn && localClient == 0 && shooter >= 0 && shooter < MAX_CLIENTS &&
                start && hit && capture.Active() && !Theater::IsSeeking())
            {
                if (const auto entity = GetEntity(shooter); entity && entity->nextState.eType == Structures::ET_PLAYER)
                {
                    const auto hitPoint = CopyPoint(hit);
                    const auto tick = Theater::GetFilmTime();
                    if (lastRenderedBullet && lastRenderedBullet->tick == tick &&
                        lastRenderedBullet->shooter == shooter && lastRenderedBullet->hit == hitPoint)
                        lastRenderedBullet.reset();
                    else
                    {
                        const auto origin = CopyPoint(start);
                        capture.ObservePlayerTracer(shooter, origin, hitPoint, entity->nextState.weapon.weaponData);
                        static std::atomic<int> reports = 0;
                        if (traceBulletCapture && reports.fetch_add(1, std::memory_order_relaxed) < 32)
                            LOG_INFO("T6GR impact segment at tick {}, player {}: ({},{},{}) to ({},{},{})",
                                     tick, shooter, origin[0], origin[1], origin[2], hitPoint[0], hitPoint[1], hitPoint[2]);
                    }
                }
            }
            return BulletSegment_Trampoline(localClient, shooter, start, hit, impactData);
        }

        void InstallBulletSegmentCapture()
        {
            using IWXMVM::Signatures::GameAddressType;
            using IWXMVM::Signatures::SignatureImpl;
            using IWXMVM::Signatures::Lambdas::FollowCall;
            const auto modules = Mod::GetGameInterface()->GetModuleHandles(Types::ModuleType::BaseModule);
            if (!modules)
                return;

            // This call supplies the collision trace's origin and resolved hit even when the game
            // skips the optional visual tracer. Other calls to the helper can describe sound paths.
            constexpr auto impactSignature = SignatureImpl(
                "?? ?? ?? ?? ?? 0F B6 53 26 8B 43 18 8B 4C 24 30 52 8B 53 14 0F B7 74 24 38 "
                "50 51 8B 4D 0C 6A 3E C1 FA 14 83 E2 3F",
                GameAddressType::Code);
            constexpr auto helperSignature = SignatureImpl(
                "?? ?? ?? ?? ?? 74 24 28 8D 44 24 04 50 8D 4C 24 0C 51 8B 4C 24 3C 8D 54 24 14 52",
                GameAddressType::Code);
            const auto impact = impactSignature.Scan(*modules);
            const auto helper = helperSignature.Scan(*modules);
            if (FollowCall(impact) != helper)
                throw std::runtime_error("Unexpected impact callback");
            constexpr auto visualTracerOffset = 0xED;
            if (FollowCall(impact - visualTracerOffset) != GetGameAddresses().CG_SpawnTracer())
                throw std::runtime_error("Unexpected visual tracer callback");

            traceBulletCapture = GetEnvironmentVariableW(L"IRIS_TRACER_DIAGNOSTICS", nullptr, 0) != 0;
            bulletImpactReturn = impact + 5;
            visualTracerReturn = impact - visualTracerOffset + 5;
            HookManager::CreateHook(helper, reinterpret_cast<std::uintptr_t>(BulletSegment_Hook),
                                    reinterpret_cast<std::uintptr_t*>(&BulletSegment_Trampoline));
            LOG_INFO("T6GR enabled bullet impact segment capture");
        }

        using SpawnTracer = void(__cdecl*)(int, const float*, const float*, void*, std::uint32_t, int);
        SpawnTracer SpawnTracer_Trampoline = nullptr;
        void __cdecl SpawnTracer_Hook(int localClient, const float* start, const float* end,
                                     void* shooter, std::uint32_t weapon, int flags)
        {
            auto& capture = Components::SceneExport::Get();
            if (localClient == 0 && shooter && start && end && capture.Active() && !Theater::IsSeeking())
            {
                for (int client = 0; client < MAX_CLIENTS; ++client)
                {
                    const auto entity = GetEntity(client);
                    if (entity != shooter)
                        continue;
                    if (entity->nextState.eType == Structures::ET_PLAYER)
                    {
                        const auto hit = CopyPoint(end);
                        capture.ObservePlayerTracer(client, CopyPoint(start), hit, weapon);
                        if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == visualTracerReturn)
                            lastRenderedBullet = RenderedBullet{Theater::GetFilmTime(), client, hit};
                    }
                    break;
                }
            }
            SpawnTracer_Trampoline(localClient, start, end, shooter, weapon, flags);
        }

        using PlayAlias = std::int32_t(__cdecl*)(int, int, const float*, int, int, float, std::uint32_t);
        PlayAlias PlayAlias_Trampoline = nullptr;
        std::int32_t __cdecl PlayAlias_Hook(int localClient, int entity, const float* origin, int channel,
                                           int flags, float volume, std::uint32_t alias)
        {
            auto& capture = Components::SceneExport::Get();
            if (localClient == 0 && capture.Active() && !Theater::IsSeeking())
                capture.ObserveSound(entity, origin ? std::optional(CopyPoint(origin)) : std::nullopt, volume, alias);
            return PlayAlias_Trampoline(localClient, entity, origin, channel, flags, volume, alias);
        }

        // The entities that are pieces of the map's own geometry (its doors, signs and platforms), left out with the
        // world
        typedef void(__cdecl * R_AddBrushModelToScene_t)(void* model, const float* origin, const float* angles,
                                                         int entnum, int flags);
        R_AddBrushModelToScene_t R_AddBrushModelToScene_Trampoline = nullptr;
        void __cdecl R_AddBrushModelToScene_Hook(void* model, const float* origin, const float* angles, int entnum,
                                                 int flags)
        {
            auto& capture = Components::SceneExport::Get();
            if (capture.Active() && model && origin && angles && entnum >= 0 && entnum < Structures::MAX_CLIENT_ENTITIES)
                capture.ObserveBrush(entnum, CopyPoint(origin), CopyPoint(angles));
            if (PassLeavesWorldOut())
                return;
            R_AddBrushModelToScene_Trampoline(model, origin, angles, entnum, flags);
        }

        // The Look tab's Low Poly look's simple models: each model as the simpler version it would be this many times
        // farther away, and its simplest from where that would be too far to draw it at all up to where the game
        // itself stops drawing it (so nothing goes out of the picture sooner). 1: as the game picks.
        std::atomic<float> modelSimplicity = 1.0f;
        // Preferences' best model detail, while a film plays: every model drawn in its best version wherever it is drawn
        // at all (the game's r_forceLod does nothing as released, so the version is picked here)
        std::atomic<bool> bestDetail = false;
        // The effects bolted to our models' bones (a killstreak's lights, exhaust and trails): the game finds where the
        // bone is each frame only for a valid entity's DObj, and stops and drops an effect whose bone it can't find,
        // the first frame after it began (an exhaust stops smoking, a trail ends, a light stays behind). Our entities
        // aren't the snapshot's, so they're never valid: for the time of the look, ours are.
        typedef bool(__cdecl * FX_GetBoneOrientation_t)(std::int32_t localClientNum, std::int32_t dobjHandle,
                                                        std::int32_t boneIndex, void* orientation, std::int32_t extra);
        FX_GetBoneOrientation_t FX_GetBoneOrientation_Trampoline = nullptr;
        constexpr std::size_t CENTITY_FLAGS = 0x378;
        constexpr std::uint32_t CENTITY_VALID = 2;
        bool __cdecl FX_GetBoneOrientation_Hook(std::int32_t localClientNum, std::int32_t dobjHandle,
                                                std::int32_t boneIndex, void* orientation, std::int32_t extra)
        {
            if (!IsOwnHandle(dobjHandle))
                return FX_GetBoneOrientation_Trampoline(localClientNum, dobjHandle, boneIndex, orientation, extra);
            const auto entity = GetEntity(dobjHandle);
            if (!entity)
                return false;
            std::atomic_ref<std::uint32_t> flags(
                *reinterpret_cast<std::uint32_t*>(reinterpret_cast<std::uint8_t*>(entity) + CENTITY_FLAGS));
            const bool was = flags.fetch_or(CENTITY_VALID) & CENTITY_VALID;
            const bool found = FX_GetBoneOrientation_Trampoline(localClientNum, dobjHandle, boneIndex, orientation, extra);
            if (!was)
                flags.fetch_and(~CENTITY_VALID);
            return found;
        }

        typedef int(__cdecl * XModelGetLodForDist_t)(const std::uint8_t* model, float dist, float otherDist, int flag);
        XModelGetLodForDist_t XModelGetLodForDist_Trampoline = nullptr;
        // The simplest version a gun is drawn in: what Simple Models asks for, as many steps down as the factor has
        // doublings (2x: one, 4x: two, 8x: three), not the last while there are three or more, which is a few boxes
        // (but at the factor's most). The game picks a version by how far the model is, and a gun held up to the
        // camera, or in a player's hands, is never far enough for the factor to reach its simpler ones.
        int GunLodFloor(const std::uint8_t* model, float simpler)
        {
            // (the game reads the model and its name as it picks: valid)
            const auto name = *reinterpret_cast<const char* const*>(model);
            if (!name)
                return 0;
            const std::string_view text(name, strnlen(name, 64));
            const bool gun = text.find("wpn_") != text.npos || text.find("viewmodel") != text.npos;
            constexpr std::size_t XMODEL_NUM_LODS = 0xC4;
            const int count = *reinterpret_cast<const std::int16_t*>(model + XMODEL_NUM_LODS);
            {
                // (what is asked for, told once each: which of the game's models are a gun's, for the log)
                static std::mutex toldMutex;
                static std::set<std::string, std::less<>> told;
                if (gun || text.find("view") != text.npos || text.find("weapon") != text.npos)
                {
                    std::lock_guard lock(toldMutex);
                    if (told.size() < 120 && told.emplace(text).second)
                        LOG_DEBUG("T6: simple models asked for {} ({} versions){}", text, count,
                                  gun ? ", a gun" : ", not taken for one");
                }
            }
            if (!gun || count < 2)
                return 0;
            const int steps = static_cast<int>(std::floor(std::log2(std::max(simpler, 1.0f)) + 0.01f));
            const int last = simpler >= 7.99f || count < 3 ? count - 1 : count - 2;
            return std::clamp(steps, 0, std::min(last, 3));
        }

        int __cdecl XModelGetLodForDist_Hook(const std::uint8_t* model, float dist, float otherDist, int flag)
        {
            const auto simpler = modelSimplicity.load(std::memory_order_relaxed);
            if (simpler <= 1.0f || !model)
            {
                const auto own = XModelGetLodForDist_Trampoline(model, dist, otherDist, flag);
                // (a model the game draws at all, drawn in its best version: -1, too far to draw, stays so)
                return own > 0 && model && bestDetail.load(std::memory_order_relaxed) ? 0 : own;
            }
            const auto gun = GunLodFloor(model, simpler);
            const auto lod = XModelGetLodForDist_Trampoline(model, dist * simpler, otherDist * simpler, flag);
            if (lod >= 0)
                return std::max(lod, gun);
            const auto own = XModelGetLodForDist_Trampoline(model, dist, otherDist, flag);
            if (own < 0)
                return own;
            constexpr std::size_t XMODEL_NUM_LODS = 0xC4;
            const auto count = *reinterpret_cast<const std::int16_t*>(model + XMODEL_NUM_LODS);
            return std::max<int>({own, std::min<int>(count, 4) - 1, gun});
        }

        // The models that are no entity's (the map's loose things, the sky's, the effects'), left out with the world
        typedef void(__cdecl * R_AddXModelToScene_t)(void* model, void* placement, int flags, const float* lightingOrigin,
                                                     float unknown);
        R_AddXModelToScene_t R_AddXModelToScene_Trampoline = nullptr;
        void __cdecl R_AddXModelToScene_Hook(void* model, void* placement, int flags, const float* lightingOrigin,
                                             float unknown)
        {
            if (PassLeavesWorldOut())
                return;
            R_AddXModelToScene_Trampoline(model, placement, flags, lightingOrigin, unknown);
#ifdef IRIS_RT
            if (model && placement && !IsBadReadPtr(placement, sizeof(D3D11::RigidScenePlacement)))
            {
                D3D11::RigidScenePlacement transform;
                std::memcpy(&transform, placement, sizeof(transform));
                const float norm = glm::dot(transform.rotation, transform.rotation);
                if (norm > 0.5f && norm < 1.5f && std::isfinite(glm::dot(transform.origin, transform.origin)) &&
                    std::isfinite(transform.scale) && transform.scale > 0.0f)
                    D3D11::NoteRigidSceneModel(model, transform);
            }
#endif
        }

        // A call (5 bytes, E8) skipped by a short jump over it (EB 03), or put back: written as one 16-bit store, so a
        // render worker running past it sees one or the other. Only where the bytes are the game's (t6mpv43).
        void SkipCall(std::uintptr_t at, const std::array<std::uint8_t, 5>& original, bool skip)
        {
            auto* code = reinterpret_cast<std::uint8_t*>(at);
            const bool skipped = code[0] == 0xEB && code[1] == 0x03;
            if ((skipped ? std::memcmp(code + 2, original.data() + 2, 3) : std::memcmp(code, original.data(), 5)) != 0)
            {
                LOG_WARN("T6: the call at {:#x} isn't the game's as known, so it's left as it is", at);
                return;
            }
            if (skipped == skip)
                return;
            DWORD protection = 0;
            if (!VirtualProtect(code, 2, PAGE_EXECUTE_READWRITE, &protection))
                return;
            const auto value = static_cast<SHORT>(skip ? 0x03EB : (original[0] | (original[1] << 8)));
            InterlockedExchange16(reinterpret_cast<volatile SHORT*>(code), value);
            VirtualProtect(code, 2, protection, &protection);
            FlushInstructionCache(GetCurrentProcess(), code, 2);
        }

        // The map's geometry and static models left out of the scene, as the release game has no dvars for it: the
        // render jobs r_add_bsp (0x753360) and r_add_staticmodel (0x7534b0) skip the calls that add their surfaces
        // (0x76E3F0, 0x74DEC0), still closing their (empty) draw lists. Out of the depth too, so a Green screen's green
        // (from the depth) takes their place.
        void LeaveOutWorld(bool off)
        {
            SkipCall(0x7533A3, {0xE8, 0x48, 0xB0, 0x01, 0x00}, off);
            SkipCall(0x7534F1, {0xE8, 0xCA, 0xA9, 0xFF, 0xFF}, off);
            // (and which of the map's surfaces and static models are seen isn't worked out, the job r_dpvs_static
            // (0x753840) skipping its work (0x763A20): none are, in any of the lists they are drawn from, its signs
            // and lamps among them. Not r_skipPvs, which finds no cell seen and so no player or prop either.)
            SkipCall(0x753853, {0xE8, 0xC8, 0x01, 0x01, 0x00}, off);
            // (nor which of the map's things that can be knocked about are: its monitors, signs and lamps, models
            // (r_dpvs_dynmodel, 0x753870) and pieces of geometry (r_dpvs_dynbrush, 0x7538D0))
            SkipCall(0x753883, {0xE8, 0x58, 0xD6, 0x02, 0x00}, off);
            SkipCall(0x7538E5, {0xE8, 0x36, 0xF5, 0xFC, 0xFF}, off);
            // (and the effects: the job fx_draw (0x753A80) skips the call that draws them, 0x4C2AD0)
            SkipCall(0x753A94, {0xE8, 0x37, 0xF0, 0xD6, 0xFF}, off);
        }

        // the world's geometry and effects off while a pass shows the players alone, as they were after
        void ApplyPassElements()
        {
            static bool worldOff = false;
            static std::map<std::string, float> saved;
            // (a Green screen that keeps the world: drawn)
            const bool off = PassLeavesWorldOut();
            if (off == worldOff)
                return;
            worldOff = off;
            // (the release game hasn't the draw_lit ones or fx_draw: what adds the map's geometry and static models to
            // the scene, r_add_*, leaves them out instead)
            // (not r_modelLimit: none of the models that aren't skinned would be drawn, the editor's props among
            // them; the map's own are left out as they are added, R_AddXModelToScene_Hook)
            for (const auto name : {"r_draw_lit_bsp", "r_draw_lit_static_model", "r_add_bsp", "r_add_staticmodel",
                                    "r_drawWater", "fx_draw", "fx_marks_draw"})
            {
                const float held = std::string_view(name) == "r_skipPvs" ? 1.0f : 0.0f;
                if (off)
                {
                    const auto value = Functions::GetDvarNumber(name);
                    if (!value)
                    {
                        LOG_DEBUG("T6: no {} dvar for a players' pass", name);
                        continue;
                    }
                    LOG_INFO("T6: {} set to {} for a players' pass (was {})", name, held, *value);
                    saved[name] = *value;
                    Functions::SetDvarNumber(name, held);
                }
                else if (const auto was = saved.find(name); was != saved.end())
                {
                    Functions::SetDvarNumber(name, was->second);
                }
            }
            if (!off)
                saved.clear();
            LeaveOutWorld(off);
            LOG_INFO("T6: the world's {} for the pass", off ? "left out" : "drawn again");
        }
    }  // namespace

    namespace
    {
#ifdef IRIS_RT
        // The film's players holding the first-person guns. A player's gun and what is on it are models of the
        // player's own DObj, built by Com_ClientDObjCreate (0x565FF0) on the player's handle (0..17) from DObjModel
        // entries: the body first, then the gun on the body's tag_weapon_right and its attachments on the gun's tags.
        // Each third-person gun model "t6_wpn_..._world" / "t6_attach_..._world" has a first-person one of the same name
        // with "_view" (t6_wpn_smg_mp7_world, t6_wpn_smg_mp7_view; ..._world_lh, ..._view_lh); a weapon's asset
        // carries both, so a film has them loaded. The entries are swapped before the game builds the DObj, so the
        // game draws, animates and lights the first-person models (and the ray tracer captures whatever is drawn).
        // A swap is left out when the view model is not loaded, the DObj would pass the game's 160 bones (ERR_DROP),
        // or a model hangs on a tag the view model does not have.
        std::mutex viewGunMutex;
        std::map<const void*, const void*> viewGunOf;   // world model: its view model (nullptr: none)
        const char* TagText(std::uint16_t value)   // a script string's text (SL_ConvertToString), "-" for none
        {
            typedef const char*(__cdecl * SL_ConvertToString_t)(unsigned int value);
            const auto text = value ? reinterpret_cast<SL_ConvertToString_t>(GetGameAddresses().SL_ConvertToString())(value) : nullptr;
            return text ? text : "-";
        }

        const char* ModelName(const void* model)
        {
            if (!model || IsBadReadPtr(model, 8))
                return nullptr;
            const auto name = *static_cast<const char* const*>(model);
            return name && !IsBadReadPtr(name, 1) ? name : nullptr;
        }

        const void* ViewGunOf(const void* world)
        {
            std::lock_guard lock(viewGunMutex);
            if (const auto found = viewGunOf.find(world); found != viewGunOf.end())
                return found->second;
            const void* view = nullptr;
            if (const auto name = ModelName(world))
            {
                const std::string text = name;
                const auto at = text.rfind("_world");
                if ((text.starts_with("t6_wpn_") || text.starts_with("t6_attach_")) && at != std::string::npos)
                {
                    const auto viewName = text.substr(0, at) + "_view" + text.substr(at + 6);
                    view = FindModel(viewName);
                    if (view && CountBones(view) > MAX_DOBJ_BONES)
                        view = nullptr;
                    LOG_INFO("T6: first-person model for {}: {}", text, view ? viewName : std::string("none loaded"));
                }
            }
            viewGunOf.emplace(world, view);
            return view;
        }

        bool ModelHasBone(const void* model, std::uint16_t bone)
        {
            if (!bone)
                return true;
            const auto bytes = static_cast<const std::uint8_t*>(model);
            const auto count = CountBones(model);
            const auto names = *reinterpret_cast<const std::uint16_t* const*>(bytes + 8);
            if (!names || IsBadReadPtr(names, count * 2))
                return false;
            return std::find(names, names + count, bone) != names + count;
        }

        // a bone's place in its model's bind pose (XModel baseMat +0x1C: quat, then trans), for the log
        std::optional<glm::vec3> BindPlace(const void* model, const char* boneName)
        {
            typedef std::uint32_t(__cdecl * SL_GetString_t)(const char* text);
            const auto bone = static_cast<std::uint16_t>(
                reinterpret_cast<SL_GetString_t>(GetGameAddresses().SL_GetString())(boneName) & 0xFFFF);
            const auto bytes = static_cast<const std::uint8_t*>(model);
            const auto count = CountBones(model);
            const auto names = *reinterpret_cast<const std::uint16_t* const*>(bytes + 8);
            const auto base = *reinterpret_cast<const float* const*>(bytes + 0x1C);
            if (!names || !base || IsBadReadPtr(names, count * 2) || IsBadReadPtr(base, count * 32))
                return std::nullopt;
            const auto index = std::find(names, names + count, bone) - names;
            if (index >= count)
                return std::nullopt;
            return glm::vec3(base[index * 8 + 4], base[index * 8 + 5], base[index * 8 + 6]);
        }

        typedef void*(__cdecl * Com_ClientDObjCreate_t)(DObjModel* models, std::uint16_t numModels, void* tree,
                                                       int handle, int localClientNum);
        Com_ClientDObjCreate_t Com_ClientDObjCreate_Trampoline = nullptr;
        void* __cdecl Com_ClientDObjCreate_Hook(DObjModel* models, std::uint16_t numModels, void* tree, int handle,
                                                int localClientNum)
        {
            constexpr int PLAYERS = 18;
            constexpr std::uint16_t MOST_MODELS = 32;
            // the film's players, and the editor's actors and props (handles from the top of the client's entities;
            // 1792, above them, is the first-person gun's own)
            const bool person = (handle >= 0 && handle < PLAYERS) || (handle > TOP_HANDLE - MAX_HANDLES && handle <= TOP_HANDLE);
            if (!person || !models || numModels < 2 || numModels > MOST_MODELS ||
                IsBadReadPtr(models, numModels * sizeof(DObjModel)) || !D3D11::PlayerViewGuns())
                return Com_ClientDObjCreate_Trampoline(models, numModels, tree, handle, localClientNum);
            std::array<DObjModel, MOST_MODELS> swapped{};
            std::copy(models, models + numModels, swapped.begin());
            std::uint32_t bones = 0;
            for (std::uint16_t i = 0; i < numModels; ++i)
                bones += models[i].model ? CountBones(models[i].model) : 0;
            std::string told;
            bool any = false;
            // Only the guns hung on the body (in the hand, stowed on the back) change. A first-person gun's root is j_gun,
            // about 11 units behind and 2-3 under where the third-person gun's root (tag_weapon, the grip) sits; the
            // barrel's tags (tag_flash, tag_brass) give that offset, and the view gun is moved back by it so it fills the
            // same place in the hand. The attachments stay the third-person ones (their offsets are the world gun's) and
            // are hung on the view gun's root with that offset added, so they stay where they were.
            for (std::uint16_t i = 1; i < numModels; ++i)
            {
                if (models[i].parentModel != 0)
                    continue;
                const auto view = models[i].model ? ViewGunOf(models[i].model) : nullptr;
                if (!view)
                    continue;
                const int more = static_cast<int>(CountBones(view)) - static_cast<int>(CountBones(models[i].model));
                if (static_cast<int>(bones) + more > static_cast<int>(MAX_DOBJ_BONES))
                {
                    told += std::format(" {} kept ({} bones would pass {})", ModelName(models[i].model),
                                        static_cast<int>(bones) + more, MAX_DOBJ_BONES);
                    continue;
                }
                glm::vec3 offset(0.0f);
                int common = 0;
                for (const auto tag : {"tag_flash", "tag_brass"})
                    if (const auto a = BindPlace(models[i].model, tag), b = BindPlace(view, tag); a && b)
                    {
                        offset += *b - *a;
                        ++common;
                    }
                if (!common)
                {
                    told += std::format(" {} kept (no barrel tag to line the view gun up with)", ModelName(models[i].model));
                    continue;
                }
                offset /= static_cast<float>(common);
                const auto bytes = static_cast<const std::uint8_t*>(models[i].model);
                const auto worldNames = *reinterpret_cast<const std::uint16_t* const*>(bytes + 8);
                const auto viewNames = *reinterpret_cast<const std::uint16_t* const*>(static_cast<const std::uint8_t*>(view) + 8);
                const std::uint16_t worldRoot = worldNames && !IsBadReadPtr(worldNames, 2) ? worldNames[0] : 0;
                const std::uint16_t viewRoot = viewNames && !IsBadReadPtr(viewNames, 2) ? viewNames[0] : 0;
                // everything hung on this gun must find its tag on the view gun, or hang on the root
                bool fits = viewRoot != 0;
                for (std::uint16_t j = 1; j < numModels && fits; ++j)
                    if (j != i && models[j].parentModel == i && !ModelHasBone(view, models[j].boneName) &&
                        models[j].boneName != worldRoot)
                        fits = false;
                if (!fits)
                {
                    told += std::format(" {} kept (a tag missing on the view model)", ModelName(models[i].model));
                    static std::set<const void*> shown;   // (once per model: the two models' bones, to see which tags differ)
                    if (shown.insert(models[i].model).second)
                    {
                        const auto boneList = [](const void* model) {
                            const auto bytes = static_cast<const std::uint8_t*>(model);
                            const auto count = CountBones(model);
                            const auto names = *reinterpret_cast<const std::uint16_t* const*>(bytes + 8);
                            const auto base = *reinterpret_cast<const float* const*>(bytes + 0x1C);
                            std::string text;
                            if (!names || IsBadReadPtr(names, count * 2))
                                return text;
                            for (std::uint32_t b = 0; b < count; ++b)
                            {
                                text += std::format(" {}", TagText(names[b]));
                                if (base && !IsBadReadPtr(base, count * 32))
                                    text += std::format("({:.1f},{:.1f},{:.1f})", base[b * 8 + 4], base[b * 8 + 5], base[b * 8 + 6]);
                            }
                            return text;
                        };
                        std::string hung;
                        for (std::uint16_t j = 1; j < numModels; ++j)
                            if (models[j].parentModel == i)
                                hung += std::format(" {}", TagText(models[j].boneName));
                        LOG_INFO("T6: {} bones:{} | {} bones:{} | hung on it at:{}", ModelName(models[i].model),
                                 boneList(models[i].model), ModelName(view), boneList(view), hung);
                    }
                    continue;
                }
                swapped[i].model = view;
                for (int axis = 0; axis < 3; ++axis)   // (the gun hangs with no angles: its offset is along the hand's tag)
                    swapped[i].position[axis] = models[i].position[axis] - offset[axis];
                for (std::uint16_t j = 1; j < numModels; ++j)
                    if (j != i && models[j].parentModel == i && models[j].boneName == worldRoot && !ModelHasBone(view, worldRoot))
                    {
                        swapped[j].boneName = viewRoot;
                        for (int axis = 0; axis < 3; ++axis)
                            swapped[j].position[axis] = models[j].position[axis] + offset[axis];
                    }
                bones = static_cast<std::uint32_t>(static_cast<int>(bones) + more);
                any = true;
            }
            // (once per player and set of models: what was swapped and where the muzzles sit in each)
            static std::set<std::string> logged;
            std::string key = std::to_string(handle);
            for (std::uint16_t i = 0; i < numModels; ++i)
                key += std::format(":{}", models[i].model);
            if (logged.size() < 400 && logged.insert(key).second)
            {
                std::string list;
                for (std::uint16_t i = 0; i < numModels; ++i)
                {
                    const auto name = ModelName(models[i].model);
                    const auto now = ModelName(swapped[i].model);
                    list += std::format(" [{}] {}{} on {}:{} at ({:.1f},{:.1f},{:.1f}) angles ({:.1f},{:.1f},{:.1f});", i,
                                        name ? name : "?", swapped[i].model != models[i].model ? std::format(" -> {}", now ? now : "?") : std::string(),
                                        swapped[i].parentModel, TagText(swapped[i].boneName),
                                        swapped[i].position[0], swapped[i].position[1], swapped[i].position[2],
                                        swapped[i].angles[0], swapped[i].angles[1], swapped[i].angles[2]);
                    if (swapped[i].model != models[i].model)
                    {
                        const auto a = BindPlace(models[i].model, "tag_flash"), b = BindPlace(swapped[i].model, "tag_flash");
                        if (a && b)
                            list += std::format(" muzzle world ({:.2f},{:.2f},{:.2f}) view ({:.2f},{:.2f},{:.2f});", a->x, a->y,
                                                a->z, b->x, b->y, b->z);
                    }
                }
                LOG_INFO("T6: player {} DObj, {} bones:{}{}", handle, bones, list, told);
            }
            return Com_ClientDObjCreate_Trampoline(any ? swapped.data() : models, numModels, tree, handle, localClientNum);
        }
    }  // namespace

    namespace
    {
#endif  // IRIS_RT
        // (the film's players' guns: see CG_SetNextSnap_Hook, below the guns it reads)
        typedef void(__cdecl * CG_SetNextSnap_t)(int localClientNum, std::uint8_t* snapshot);
        CG_SetNextSnap_t CG_SetNextSnap_Trampoline = nullptr;
        void __cdecl CG_SetNextSnap_Hook(int localClientNum, std::uint8_t* snapshot);
        bool playersGunsHooked = false;
    }  // namespace

    void Install()
    {
        // These taps only supply optional recording metadata. The renderer and audio player still receive their
        // original arguments. Leave ordinary playback available if a tap cannot be installed.
        const auto captureHook = [](const char* label, std::uintptr_t address, std::uintptr_t detour,
                                    std::uintptr_t* trampoline) {
            try
            {
                HookManager::CreateHook(address, detour, trampoline);
            }
            catch (const std::exception& error)
            {
                LOG_WARN("T6GR could not enable {} capture: {}", label, error.what());
            }
        };
        captureHook("recorded-player tracer", GetGameAddresses().CG_SpawnTracer(),
                    reinterpret_cast<std::uintptr_t>(SpawnTracer_Hook),
                    reinterpret_cast<std::uintptr_t*>(&SpawnTracer_Trampoline));
        try
        {
            InstallBulletSegmentCapture();
        }
        catch (const std::exception& error)
        {
            LOG_WARN("T6GR could not enable bullet segment capture: {}", error.what());
        }
        captureHook("sound alias", GetGameAddresses().CG_PlaySoundAlias(),
                    reinterpret_cast<std::uintptr_t>(PlayAlias_Hook),
                    reinterpret_cast<std::uintptr_t*>(&PlayAlias_Trampoline));
        // (the killstreaks are Black Ops 2's: their models, speeds and looks)
        Components::KillstreakLogic::UseBlackOps2();
        HookManager::CreateHook(GetGameAddresses().R_AddDObjToScene(), reinterpret_cast<std::uintptr_t>(R_AddDObjToScene_Hook),
                                reinterpret_cast<std::uintptr_t*>(&R_AddDObjToScene_Trampoline));
#ifdef IRIS_RT
        HookManager::CreateHook(GetGameAddresses().Com_ClientDObjCreate(),
                                reinterpret_cast<std::uintptr_t>(Com_ClientDObjCreate_Hook),
                                reinterpret_cast<std::uintptr_t*>(&Com_ClientDObjCreate_Trampoline));
#endif
        HookManager::CreateHook(GetGameAddresses().R_AddBrushModelToScene(),
                                reinterpret_cast<std::uintptr_t>(R_AddBrushModelToScene_Hook),
                                reinterpret_cast<std::uintptr_t*>(&R_AddBrushModelToScene_Trampoline));
        HookManager::CreateHook(GetGameAddresses().FX_GetBoneOrientation(),
                                reinterpret_cast<std::uintptr_t>(FX_GetBoneOrientation_Hook),
                                reinterpret_cast<std::uintptr_t*>(&FX_GetBoneOrientation_Trampoline));
        HookManager::CreateHook(GetGameAddresses().XModelGetLodForDist(),
                                reinterpret_cast<std::uintptr_t>(XModelGetLodForDist_Hook),
                                reinterpret_cast<std::uintptr_t*>(&XModelGetLodForDist_Trampoline));
        HookManager::CreateHook(GetGameAddresses().R_AddXModelToScene(),
                                reinterpret_cast<std::uintptr_t>(R_AddXModelToScene_Hook),
                                reinterpret_cast<std::uintptr_t*>(&R_AddXModelToScene_Trampoline));
        {
            std::lock_guard lock(filmPackMutex);
            const auto saved = ReadLines(FilmPackFile());
            filmPack = saved.empty() ? std::string() : saved.front();
            // (one left out since, as the campaign's zone: its animations come from the animation pack now)
            if (std::ranges::none_of(PACKS, [&](const auto& pack) { return pack.zone == filmPack; }))
                filmPack.clear();
            // (no pack loads with films for now: More characters... is left out)
            filmPack.clear();
        }
        LOG_INFO("T6: the pack loaded with films: {}", filmPack.empty() ? "none" : filmPack);
        HookManager::CreateHook(GetGameAddresses().DB_LoadXAssets(), reinterpret_cast<std::uintptr_t>(DB_LoadXAssets_Hook),
                                reinterpret_cast<std::uintptr_t*>(&DB_LoadXAssets_Trampoline));
        HookManager::CreateHook(GetGameAddresses().DB_QueueZones(), reinterpret_cast<std::uintptr_t>(DB_QueueZones_Hook),
                                reinterpret_cast<std::uintptr_t*>(&DB_QueueZones_Trampoline));
        // (the film's players' guns, CG_SetNextSnap_Hook: the Players page's Loadout changes what they hold; where it
        // can't be installed the page says it can't)
        try
        {
            HookManager::CreateHook(GetGameAddresses().CG_SetNextSnap(),
                                    reinterpret_cast<std::uintptr_t>(CG_SetNextSnap_Hook),
                                    reinterpret_cast<std::uintptr_t*>(&CG_SetNextSnap_Trampoline));
            playersGunsHooked = true;
        }
        catch (const std::exception& error)
        {
            LOG_WARN("T6: the players' guns can't be changed: {}", error.what());
        }
    }

    bool CanChangePlayersGuns()
    {
        return playersGunsHooked;
    }

    std::optional<float> GetGroundHeight(std::uint32_t actor, std::uint32_t tick)
    {
        const std::scoped_lock lock(groundHeightsMutex);
        const auto found = groundHeights.find(actor);
        if (found == groundHeights.end())
            return std::nullopt;
        const auto apart = static_cast<std::int64_t>(found->second.first) - static_cast<std::int64_t>(tick);
        return std::abs(apart) <= 250 ? std::optional(found->second.second) : std::nullopt;
    }

    namespace
    {
        // (Developer tools: what the game's own models' surfaces hold, to build another's the same way: the log has
        // each surface's counts, its vertex and index buffers' own descriptions, and its first indices)
        std::atomic<bool> probeBuffersAsked = false;
        // (Developer tools: the campaign's people, built from the model pack in the game's folder)
        std::atomic<bool> campaignModelsAsked = false;
        std::atomic<bool> campaignTexturesAsked = false;
        int characterDemoFrames = 0;
        std::atomic<bool> materialTableAsked = false;

        // A Direct3D buffer's description as text, "none" for a null, "not a buffer" for what isn't one (guarded: the
        // game's own handles, whatever they are)
        bool DescribeBuffer(void* pointer, char* text, std::size_t size)
        {
            if (!pointer)
            {
                std::snprintf(text, size, "none");
                return true;
            }
            __try
            {
                ID3D11Buffer* buffer = nullptr;
                if (FAILED(static_cast<IUnknown*>(pointer)->QueryInterface(__uuidof(ID3D11Buffer),
                                                                              reinterpret_cast<void**>(&buffer))) ||
                    !buffer)
                {
                    std::snprintf(text, size, "%p, not a buffer", pointer);
                    return true;
                }
                D3D11_BUFFER_DESC desc{};
                buffer->GetDesc(&desc);
                std::snprintf(text, size,
                              "%p: bytes %u, usage %d, bind %x, cpu %x, misc %x, stride %u", pointer, desc.ByteWidth,
                              static_cast<int>(desc.Usage), desc.BindFlags, desc.CPUAccessFlags, desc.MiscFlags,
                              desc.StructureByteStride);
                buffer->Release();
                return true;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                std::snprintf(text, size, "%p, unreadable", pointer);
                return false;
            }
        }

        // One model's first level of detail: XModel's surfaces at +0x20, its first lod's surface count and first at
        // +0x2C and +0x2E; XSurface (0x50 apart, the game's log showed it): tileMode +0, vertListCount +1, flags +2, vertCount +4, triCount +6,
        // baseVertIndex +8, triIndices +0xC, vertsBlend +0x18, verts0 +0x20, vb0 +0x24, vertList +0x28,
        // indexBuffer +0x2C
        void ProbeModel(const char* name, const std::uint8_t* model)
        {
            const auto surfs = *reinterpret_cast<const std::uint8_t* const*>(model + 0x20);
            const auto count = *reinterpret_cast<const std::uint16_t*>(model + 0x2C);
            const auto first = *reinterpret_cast<const std::uint16_t*>(model + 0x2E);
            LOG_INFO("T6: PROBE {}: {} bones, {} surfaces, {} lods, first lod {} surfaces from {}", name,
                     static_cast<int>(model[4]), static_cast<int>(model[6]),
                     static_cast<int>(*reinterpret_cast<const std::uint16_t*>(model + 0xC4)), count, first);
            for (std::uint32_t i = 0; surfs && i < std::min<std::uint32_t>(count, 6); ++i)
            {
                const auto surface = surfs + (first + i) * 0x50;
                const auto at16 = [&](std::size_t offset) { return *reinterpret_cast<const std::uint16_t*>(surface + offset); };
                const auto atPointer = [&](std::size_t offset) {
                    return *reinterpret_cast<void* const*>(surface + offset);
                };
                char vertexBuffer[160], indexBuffer[160];
                DescribeBuffer(atPointer(0x24), vertexBuffer, sizeof(vertexBuffer));
                DescribeBuffer(atPointer(0x2C), indexBuffer, sizeof(indexBuffer));
                LOG_INFO("T6: PROBE   surface {}: tile {}, vertLists {}, flags {:x}, verts {}, tris {}, base {}, "
                         "blend {}, verts0 {}",
                         first + i, static_cast<int>(surface[0]), static_cast<int>(surface[1]), at16(2), at16(4),
                         at16(6), at16(8), atPointer(0x18) != nullptr, atPointer(0x20) != nullptr);
                LOG_INFO("T6: PROBE     vb0 {}", vertexBuffer);
                LOG_INFO("T6: PROBE     index {}", indexBuffer);
                if (const auto indices = static_cast<const std::uint16_t*>(atPointer(0xC)); indices && at16(6))
                    LOG_INFO("T6: PROBE     indices {} {} {} ... {} {} {}", indices[0], indices[1], indices[2],
                             indices[at16(6) * 3 - 3], indices[at16(6) * 3 - 2], indices[at16(6) * 3 - 1]);
                const auto lists = static_cast<const std::uint8_t*>(atPointer(0x28));
                for (std::uint32_t l = 0; lists && l < std::min<std::uint32_t>(surface[1], 3); ++l)
                    LOG_INFO("T6: PROBE     vertList {}: bone {}, verts {}, from tri {}, tris {}", l,
                             *reinterpret_cast<const std::uint16_t*>(lists + l * 12) / 64,
                             *reinterpret_cast<const std::uint16_t*>(lists + l * 12 + 2),
                             *reinterpret_cast<const std::uint16_t*>(lists + l * 12 + 4),
                             *reinterpret_cast<const std::uint16_t*>(lists + l * 12 + 6));
            }
        }

        // The campaign's people built from "T6iris-campaign-models.bin" (game's thread, a film loaded: their materials
        // are the game's, found by their techset, a character's where one has it)
        // Where a region of memory holds a 4 byte value (up to max places), read under a guard
        void ScanForPointer(std::uintptr_t start, std::uintptr_t end, std::uintptr_t value, std::uintptr_t* found,
                            std::size_t max, std::size_t& count)
        {
            count = 0;
            __try
            {
                for (auto position = (start + 3) & ~std::uintptr_t(3); position + 4 <= end && count < max;
                     position += 4)
                    if (*reinterpret_cast<const std::uintptr_t*>(position) == value)
                        found[count++] = position;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
        }

        CampaignModels::Donors CollectDonors()
        {
            CampaignModels::Donors donors;
            donors.scriptString = [](const char* text) {
                typedef std::uint32_t(__cdecl * SL_GetString_t)(const char* text);
                return static_cast<std::uint16_t>(
                    reinterpret_cast<SL_GetString_t>(GetGameAddresses().SL_GetString())(text) & 0xFFFF);
            };
            const auto isCharacterMaterial = [](const char* name) {
                return std::string_view(name).starts_with("mtl_c_") || std::string_view(name).starts_with("c_");
            };
            std::map<std::string, bool, std::less<>> fromCharacter;
            ForEachAsset([&](const XAssetEntry& entry) {
                if (entry.type != ASSET_TYPE_MATERIAL || !entry.header)
                    return;
                const auto material = static_cast<const std::uint8_t*>(entry.header);
                const auto name = GetAssetName(entry);
                const auto techset = *reinterpret_cast<const std::uint8_t* const*>(material + 92);
                if (!name || !techset || IsBadReadPtr(techset, 4))
                    return;
                const auto techsetName = *reinterpret_cast<const char* const*>(techset);
                if (!techsetName || IsBadReadPtr(techsetName, 1))
                    return;
                if (const auto own = *reinterpret_cast<const char* const*>(material); own && !IsBadReadPtr(own, 1))
                    donors.byName.try_emplace(own, material);
                const bool character = isCharacterMaterial(name);
                const auto known = fromCharacter.find(techsetName);
                // (the first of a techset, a character's before others')
                if (known == fromCharacter.end() || (character && !known->second))
                {
                    fromCharacter[techsetName] = character;
                    donors.byTechset[techsetName] = material;
                }
            });
            // the game's images by name (a GfxImage's name is at +0x48, not first as the others'): the pictures of
            // common_mp that the pack's materials only name
            ForEachAsset([&](const XAssetEntry& entry) {
                if (entry.type != ASSET_TYPE_IMAGE || !entry.header)
                    return;
                const auto image = static_cast<const std::uint8_t*>(entry.header);
                if (IsBadReadPtr(image, 0x50))
                    return;
                const auto name = *reinterpret_cast<const char* const*>(image + 0x48);
                if (!name || IsBadReadPtr(name, 64))
                    return;
                if (const auto length = strnlen(name, 64); length < 64)
                    donors.imageByName.try_emplace(std::string(name, length), image);
            });
            // the stand-in: the first surface of a character with a face
            ForEachAsset([&](const XAssetEntry& entry) {
                if (donors.standIn || entry.type != ASSET_TYPE_XMODEL || !entry.header)
                    return;
                const auto name = GetAssetName(entry);
                const auto model = static_cast<const std::uint8_t*>(entry.header);
                if (!name || model[4] < 60 || !IsCharacterModel(name))
                    return;
                const auto handles = *reinterpret_cast<const std::uint8_t* const* const*>(model + 0x24);
                if (handles && !IsBadReadPtr(handles, 4) && handles[0])
                    donors.standIn = handles[0];
            });
            return donors;
        }

        // The characters the multiplayer game hasn't loaded in a film: those of its other factions (their zones aren't
        // loaded in a match), the campaign's named people and civilians and the zombies maps' people (whose zones it
        // can't load at all). Each set is built from a pack (PackFile finds it) in a film, as models of the game, with
        // the textures read from the game's archives. Preferences asks for them (More multiplayer characters, Campaign
        // characters, Zombie characters, Civilian characters: on by default); a pack is read as a film plays, the
        // campaign's a little after the multiplayer one, the zombies' after that and the civilians' (two packs) last so
        // that their pauses don't add up, so switching one on builds it within a few seconds, and switched off nothing
        // more is built (what was built stays, and is kept up with, till the game closes).
        bool ExtraCharactersWanted()
        {
            return PreferencesConfiguration::Get().extraCharacters;
        }
        bool CampaignCharactersWanted()
        {
            return PreferencesConfiguration::Get().campaignCharacters;
        }
        bool ZombieCharactersWanted()
        {
            return PreferencesConfiguration::Get().zombieCharacters;
        }
        bool CivilianCharactersWanted()
        {
            return PreferencesConfiguration::Get().civilianCharacters;
        }
        struct CharacterPack
        {
            const char* file;
            bool (*wanted)();
            int firstFrame;       // the frame of a film (counted in Update, 60 a second) it is first tried at
            bool built = false;
            bool gaveUp = false;  // its file isn't there, or the game still had no materials to give it after five tries
            int tries = 0;
        };
        std::array<CharacterPack, 5> characterPacks{{
            {"T6iris-mp-characters.bin", ExtraCharactersWanted, 180},
            {"T6iris-campaign-models.bin", CampaignCharactersWanted, 300},
            {"T6iris-zombie-models.bin", ZombieCharactersWanted, 420},
            {"T6iris-civilian-models.bin", CivilianCharactersWanted, 540},
            {"T6iris-civilian-models-2.bin", CivilianCharactersWanted, 660},
        }};
        // (a pack that couldn't be built is tried again three seconds on)
        constexpr int CHARACTER_PACK_RETRY_FRAMES = 180;

        bool AnyCharacterPackWanted()
        {
            return std::ranges::any_of(characterPacks, [](const CharacterPack& pack) { return pack.wanted(); });
        }
        bool AnyCharacterPackBuilt()
        {
            return std::ranges::any_of(characterPacks, [](const CharacterPack& pack) { return pack.built; });
        }

        // Builds a pack's models (the game's thread); whether it built any
        bool BuildCharacterPack(const CharacterPack& pack)
        {
            const auto donors = CollectDonors();
            const auto before = CampaignModels::GetAll().size();
            // (the models' text files of settings stay in the game's folder, wherever the pack is)
            const auto file = PackFile(pack.file);
            LOG_INFO("T6: character pack {}: {}", file.string(), CampaignModels::Load(file, donors, GameFolder()));
            BuildCatalog();
            // (an actor whose character wasn't in the catalog when the film loaded, the pack's not built yet, tried and
            // gave up on it: it looks again now)
            failedModels.clear();
            return CampaignModels::GetAll().size() > before;
        }

        // Every pack Preferences asks for that isn't built yet, now (the Developer tools' test)
        void BuildCampaignModels()
        {
            for (auto& pack : characterPacks)
                if (pack.wanted() && !pack.built && BuildCharacterPack(pack))
                    pack.built = true;
        }

        // The campaign models' textures from the game's archives (in zone/all), and their materials made with them
        void GiveCampaignTextures()
        {
            // (a refresh after a new film gives the built models' textures again whether or not it is still asked for)
            if (!AnyCharacterPackWanted() && !AnyCharacterPackBuilt())
                return;
            const auto donors = CollectDonors();
            LOG_INFO("T6: campaign textures: {}",
                     CampaignModels::GiveTextures(donors, GameFolder() / "zone" / "all"));
        }

        // (Developer tools: how the renderer finds a material from a draw surface's sorted index, to make a material
        // of our own findable)
        void ProbeMaterialTable()
        {
            struct Item
            {
                const std::uint8_t* material;
                std::uint32_t index;
            };
            std::vector<Item> items;
            std::set<std::uint32_t> indices;
            ForEachAsset([&](const XAssetEntry& entry) {
                if (entry.type != ASSET_TYPE_MATERIAL || !entry.header || items.size() >= 400)
                    return;
                const auto material = static_cast<const std::uint8_t*>(entry.header);
                std::uint32_t low, high;
                std::memcpy(&low, material + 16, 4);
                std::memcpy(&high, material + 20, 4);
                // (GfxDrawSurf: objectId 16, customIndex 9, reflectionProbeIndex 5, dlightMask 2, then the sorted index
                // of 12 bits at the 32nd)
                const auto index = high & 0xFFFu;
                if (items.size() < 12)
                    LOG_INFO("T6: PROBE material {}: drawSurf {:08x} {:08x}, sorted index {}, sortKey {}, hashIndex {}",
                             GetAssetName(entry) ? GetAssetName(entry) : "?", low, high, index,
                             static_cast<int>(material[9]), *reinterpret_cast<const std::uint16_t*>(material + 40));
                items.push_back({material, index});
                indices.insert(index);
            });
            LOG_INFO("T6: PROBE materials: {} of them, {} sorted indices, from {} to {}", items.size(), indices.size(),
                     indices.empty() ? 0 : *indices.begin(), indices.empty() ? 0 : *indices.rbegin());
            // an array with each material at its index: found as the memory holds a material's pointer where its index
            // puts it, for the others too
            std::vector<Item> usable;
            for (const auto& item : items)
                if (item.index > 0)
                    usable.push_back(item);
            if (usable.size() < 8)
            {
                LOG_INFO("T6: PROBE: too few materials with an index to look for the table");
                return;
            }
            std::ranges::sort(usable, {}, &Item::index);
            const auto& anchor = usable[usable.size() / 2];
            // where memory holds the anchor's pointer (guarded: the game's threads change what's mapped)
            std::vector<std::uintptr_t> hits;
            {
                MEMORY_BASIC_INFORMATION region{};
                for (std::uintptr_t at = 0x10000; at < 0xFFFF0000u && hits.size() < 65536;)
                {
                    if (!VirtualQuery(reinterpret_cast<void*>(at), &region, sizeof(region)))
                        break;
                    const auto start = reinterpret_cast<std::uintptr_t>(region.BaseAddress);
                    const auto end = start + region.RegionSize;
                    at = end;
                    constexpr DWORD READABLE = PAGE_READWRITE | PAGE_READONLY | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                                               PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
                    if (region.State != MEM_COMMIT || (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
                        !(region.Protect & READABLE))
                        continue;
                    std::uintptr_t found[256];
                    std::size_t count = 0;
                    ScanForPointer(start, end, reinterpret_cast<std::uintptr_t>(anchor.material), found, 256, count);
                    hits.insert(hits.end(), found, found + count);
                }
            }
            LOG_INFO("T6: PROBE: the anchor material's pointer is in memory {} times", hits.size());
            std::size_t found = 0;
            for (const std::size_t stride : {4u, 8u, 12u, 16u, 20u, 24u, 32u})
            {
                for (const auto position : hits)
                {
                    const auto base = position - stride * anchor.index;
                    std::size_t matching = 0, checked = 0;
                    for (const auto& item : usable)
                    {
                        const auto place = base + stride * item.index;
                        if (IsBadReadPtr(reinterpret_cast<void*>(place), 4))
                            continue;
                        ++checked;
                        if (*reinterpret_cast<const std::uintptr_t*>(place) ==
                            reinterpret_cast<std::uintptr_t>(item.material))
                            ++matching;
                    }
                    if (checked >= 8 && matching * 10 >= checked * 9)
                    {
                        LOG_INFO("T6: PROBE: a table at {:#x}, {} bytes a material, {} of {} materials where their "
                                 "index puts them",
                                 base, stride, matching, checked);
                        ++found;
                    }
                }
            }
            if (!found)
                LOG_INFO("T6: PROBE: no table of materials by their index found");
        }

        void ProbeBuffers()
        {
            int characters = 0, others = 0;
            LOG_INFO("T6: PROBE: Direct3D device {}", static_cast<void*>(D3D11::GetDevice()));
            ForEachAsset([&](const XAssetEntry& entry) {
                if (entry.type != ASSET_TYPE_XMODEL || !entry.header)
                    return;
                const auto name = GetAssetName(entry);
                if (!name)
                    return;
                const auto model = static_cast<const std::uint8_t*>(entry.header);
                // (a few people, with their face and rigid parts, and a few things: what fits one is the other's)
                const bool person = model[4] >= 60 && std::string_view(name).starts_with("c_");
                if (person ? characters >= 3 : (others >= 2 || model[4] != 1))
                    return;
                (person ? characters : others)++;
                ProbeModel(name, model);
            });
            LOG_INFO("T6: PROBE: done");
        }
    }  // namespace

    void LoadPack(const std::string& zone)
    {
        if (zone == "test:buffers")
        {
            probeBuffersAsked = true;
            return;
        }
        if (zone == "test:campaign")
        {
            campaignModelsAsked = true;
            return;
        }
        if (zone == "test:textures")
        {
            campaignTexturesAsked = true;
            return;
        }
        if (zone == "test:materials")
        {
            materialTableAsked = true;
            return;
        }
        LOG_INFO("T6: the pack {} is asked for, but packs are left out for now", zone);
    }

#ifdef IRIS_RT
    namespace
    {
        // The map's own lens flares are effects (mp_la: lens_flares/fx_lf_mp_la_sun1, drawn with the superflare material
        // gfx_fxt_superflare_mp_la_sun1), so the sun-flare dvars the clean picture turns off (LightingLab.inl RtCleanPicture)
        // do not reach them, and they painted a glow over the ray-traced sky. While the traced picture is shown (and the
        // game's flares are not kept: the Ray Tracing panel) their FxEffectDef element counts (+8 looping, +10 one-shot,
        // +12 emission) are 0, and put back after.
        std::map<std::uint8_t*, std::array<std::int16_t, 3>> hiddenFlares;
        void HideLensFlares(bool hide)
        {
            constexpr std::int32_t ASSET_TYPE_FX_DEF = 33;
            if (hide && hiddenFlares.empty())
            {
                ForEachAsset([&](const XAssetEntry& entry) {
                    if (entry.type != ASSET_TYPE_FX_DEF || IsBadWritePtr(const_cast<void*>(entry.header), 16))
                        return;
                    const auto def = static_cast<std::uint8_t*>(const_cast<void*>(entry.header));
                    const auto name = *reinterpret_cast<const char* const*>(def);
                    if (!name || IsBadReadPtr(name, 4))
                        return;
                    const std::string_view text(name);
                    if (text.find("lens_flare") == text.npos && text.find("fx_lf_") == text.npos && text.find("superflare") == text.npos)
                        return;
                    auto counts = reinterpret_cast<std::int16_t*>(def + 8);
                    hiddenFlares.emplace(def, std::array<std::int16_t, 3>{counts[0], counts[1], counts[2]});
                    counts[0] = counts[1] = counts[2] = 0;
                    LOG_INFO("T6: lens flare {} hidden while ray tracing", text);
                });
                if (hiddenFlares.empty())
                    hiddenFlares.emplace(nullptr, std::array<std::int16_t, 3>{});   // (none on this map: not searched again)
            }
            else if (!hide && !hiddenFlares.empty())
            {
                for (const auto& [def, counts] : hiddenFlares)
                    if (def && !IsBadWritePtr(def + 8, 6))
                        std::memcpy(def + 8, counts.data(), 6);
                hiddenFlares.clear();
            }
        }
    }  // namespace

#endif  // IRIS_RT

    void Update()
    {
#ifdef IRIS_RT
        HideLensFlares(Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo && D3D11::RtHidesGameFlares());
#endif
        if (probeBuffersAsked.exchange(false))
            ProbeBuffers();
        if (campaignModelsAsked.exchange(false))
            BuildCampaignModels();
        if (campaignTexturesAsked.exchange(false))
            GiveCampaignTextures();
        // (the other factions' characters: built a few seconds into a film, when the game's materials are there; again
        // a few times if they weren't, and their textures in the frame after. A film loaded again has new script strings
        // and materials: the built models are given theirs again, a few seconds in and then now and then)
        // (built, they are kept up with whether or not Preferences still asks for them: actors may be made of them)
        const bool packsWanted = AnyCharacterPackWanted();
        const bool packsBuilt = AnyCharacterPackBuilt();
        if ((packsWanted || packsBuilt) && loadingPack.empty())
        {
            characterDemoFrames =
                Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo ? characterDemoFrames + 1 : 0;
            // (a pack that is asked for and not built is tried from its first frame on, every few seconds, five times;
            // one at a time)
            CharacterPack* due = nullptr;
            for (auto& pack : characterPacks)
                if (pack.wanted() && !pack.built && !pack.gaveUp && characterDemoFrames >= pack.firstFrame &&
                    (characterDemoFrames - pack.firstFrame) % CHARACTER_PACK_RETRY_FRAMES == 0)
                {
                    due = &pack;
                    break;
                }
            if (due)
            {
                std::error_code error;
                if (!std::filesystem::is_regular_file(PackFile(due->file), error) || ++due->tries > 5)
                    due->gaveUp = true;
                else if (BuildCharacterPack(*due))
                {
                    due->built = true;
                    campaignTexturesAsked = true;
                }
            }
            else if (packsBuilt && characterDemoFrames >= 120 && characterDemoFrames % 120 == 0)
            {
                const auto donors = CollectDonors();
                if (CampaignModels::NeedsRefresh(donors))
                {
                    LOG_INFO("T6: a new film: the characters' bones and materials are given again");
                    CampaignModels::Refresh(donors);
                    failedModels.clear();
                    campaignTexturesAsked = true;
                }
                else
                    CampaignModels::LogSurfaceDraws();
            }
            else if (packsBuilt && characterDemoFrames >= 60 && characterDemoFrames % 120 == 60)
                CampaignModels::LogSurfaceDraws();
        }
        if (materialTableAsked.exchange(false))
            ProbeMaterialTable();
        // (the Retro look's simple models, for the game's threads that pick each model's version)
        {
            const auto& retro = Components::DvarControls::GetRetro();
            modelSimplicity = retro.on && Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo
                                  ? std::clamp(retro.modelSimplicity, 1.0f, 8.0f)
                                  : 1.0f;
        }
        // Models at their best detail while a film plays (Preferences): the game's r_forceLod at "high", put back as
        // it was after. The game draws a model simpler the farther it is, and some simpler ones are a few boxes: the
        // SCAR-H in an actor's hands was (its third, 72 triangles), with its camo smeared over them.
        {
            static std::optional<float> detailWas;
            const bool best = Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo &&
                              PreferencesConfiguration::Get().bestModelDetail;
            bestDetail = best;
            if (best)
            {
                if (!detailWas)
                {
                    detailWas = Functions::GetDvarNumber("r_forceLod");
                    LOG_INFO("T6: models at their best detail (r_forceLod was {})", detailWas ? *detailWas : -1.0f);
                }
                if (detailWas)
                    Functions::SetDvarNumber("r_forceLod", 0.0f);
            }
            else if (detailWas)
            {
                Functions::SetDvarNumber("r_forceLod", *detailWas);
                detailWas.reset();
            }
        }
        // How near the camera something can be before it's cut away (Preferences), while a film plays: the game's
        // r_znear, 4 units of its own, which cuts into a face the camera is close to; put back as it was after.
        {
            static std::optional<float> nearWas;
            const bool inDemo = Mod::GetGameInterface()->GetGameState() == Types::GameState::InDemo;
            const float wanted = std::clamp(PreferencesConfiguration::Get().nearClip, 0.1f, 4.0f);
            if (inDemo)
            {
                if (!nearWas)
                {
                    nearWas = Functions::GetDvarNumber("r_znear");
                    LOG_INFO("T6: the camera's near clip {} (r_znear was {})", wanted, nearWas ? *nearWas : -1.0f);
                }
                if (nearWas)
                    Functions::SetDvarNumber("r_znear", wanted);
            }
            else if (nearWas)
            {
                Functions::SetDvarNumber("r_znear", *nearWas);
                nearWas.reset();
            }
        }
        if (Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
            return;
        // a pack asked for: the one the next film loads with its map (this film's, if it's loaded already)
        std::string wanted;
        bool asked = false;
        {
            std::lock_guard lock(packMutex);
            if (requestedPack != "\x01")
            {
                wanted = std::exchange(requestedPack, "\x01");
                asked = true;
            }
        }
        if (!asked)
            return;
        {
            std::lock_guard lock(filmPackMutex);
            if (wanted == filmPack && (wanted.empty() || wanted == loadedPack))
                return;
            filmPack = wanted;
        }
        SaveFilmPack(wanted);
        if (wanted.empty())
        {
            LOG_INFO("T6: no pack with films from now on");
            packError.clear();
        }
        else if (std::ranges::find(FrozenPacks(), wanted) != FrozenPacks().end())
        {
            LOG_WARN("T6: the pack {} broke a film before, so it's not loaded", wanted);
            packError = std::format("{} broke a film before, so it's left out", wanted);
        }
        else if (IsZoneLoaded(wanted))
        {
            LOG_INFO("T6: the pack {} is loaded already", wanted);
            loadedPack = wanted;
            packError.clear();
        }
        else
        {
            LOG_INFO("T6: the pack {} loads with the next film", wanted);
            packError = "Load the film again to load these animations";
        }
        BuildCatalog();
    }

    namespace
    {
        void ForgetSceneEffects();
        void ForgetKillstreakEffects();
        void ForgetLaserMaterial();
        void ForgetFiredDrops();
        void ForgetGrenades();
    }

    void OnFilmStarted()
    {
#ifdef IRIS_RT
        hiddenFlares.clear();   // (the last map's effects are freed: nothing to put back)
        {   // (the last film's models may be freed: their view models are found again)
            std::lock_guard lock(viewGunMutex);
            viewGunOf.clear();
        }
#endif
        // (another map's floors)
        walkedHeights.clear();
        groundCells.clear();
        sampler.Reset();
        Components::ExternalPropRenderer::ResetScene();
        Components::Props::PublishHeldPoses({});
        ForgetSceneEffects();
        // (the effects went with the film before)
        ForgetKillstreakEffects();
        // (the game freed the DObjs with the last map)
        drawnModels.clear();
        RefreshOwnHandles();
        retired.clear();
        animationMasks.clear();
        failedModels.clear();
        sceneGeneration.reset();
        actorModels.clear();
        loggedFirst = false;
        loadingPack.clear();
        packBusy = false;
        // (a pack that was loading as the game last closed: found now; this film's loaded, if it did)
        FrozenPacks();
        MarkLoading({});
        ForgetLaserMaterial();
        ForgetFiredDrops();
        ForgetGrenades();
        packedNamed = false;
        {
            const auto load = reinterpret_cast<const std::uint8_t*>(GetGameAddresses().DB_LoadXAssets());
            const auto queue = reinterpret_cast<const std::uint8_t*>(GetGameAddresses().DB_QueueZones());
            LOG_DEBUG("T6: DB_LoadXAssets starts {:02x} {:02x} {:02x} {:02x} {:02x}, DB_QueueZones {:02x} {:02x} {:02x} "
                      "{:02x} {:02x}",
                      load[0], load[1], load[2], load[3], load[4], queue[0], queue[1], queue[2], queue[3], queue[4]);
        }
        std::string pack;
        {
            std::lock_guard lock(filmPackMutex);
            pack = filmPack;
        }
        loadedPack.clear();
        packError.clear();
        if (!pack.empty() && IsZoneLoaded(pack))
        {
            loadedPack = pack;
            LOG_INFO("T6: the pack {} loaded with the film", pack);
        }
        else if (!pack.empty() && std::ranges::find(FrozenPacks(), pack) == FrozenPacks().end())
        {
            packError = std::format("{} didn't load with the film", pack);
            LOG_WARN("T6: the pack {} didn't load with the film", pack);
        }
        BuildCatalog();
    }

    namespace
    {
        // The campaign's animations, which the multiplayer game can't load from their zones (common.ff hung a film's
        // loading): written from the zones on disk to an animation pack by t6/tools/animations (see its
        // t6xanimpack.cpp for the format), and rebuilt in memory as the game's own XAnimParts (0x68 bytes: the layout
        // at the top of this file) for actors to play as they play those the game has loaded. A film lists them from
        // the pack (each one's header, its name and its bones'), and the arrays of their data, most of the pack's
        // hundreds of megabytes, are read from its file as something plays one (AnimationDataUse).
        using Blocks = std::vector<std::unique_ptr<std::uint8_t[]>>;

        struct PackedAnimation
        {
            std::string name;
            std::uint8_t* parts = nullptr;
            std::vector<std::uint32_t> bones;  // the names (packedBoneNames); their script strings are made for each film
            Blocks memory;                     // the header, its name and the bones' script strings
            // The arrays of the data the header points to (0x44 to 0x5C) and its delta part (0x64), while they're in
            // memory: where they are in the pack's file, and what holds them there. Those playing it hold it
            // (AnimationDataUse, `users`), and an actor's tree or mask, which the game reads from each frame, for as
            // long as the pack is the one read (`pinned`). Under animationDataMutex.
            Blocks data;
            std::uint64_t dataAt = 0, dataEnd = 0;
            std::uint32_t users = 0;
            bool loaded = false, pinned = false;
            std::size_t pack = 0;  // which of ANIMATION_PACKS it's of
        };
        std::vector<PackedAnimation> packedAnimations;
        // those of a pack read again since (built anew while the game ran): kept, as something may still play one
        std::vector<PackedAnimation> retiredAnimations;

        // The animation packs, in the game's folder: the campaign's (t6xanimpack), the Zombies' (the same tool's, the
        // zombies' and the turned player's from the Zombies maps' zones, listed in the browser under a tab of their
        // own), and Call of Duty 4's, Modern Warfare 2's and 3's people's (iwxanimpack: their skeleton is BO2's, each
        // animation's name after "cod4_", "mw2_" or "mw3_"), which whoever has those games builds from their zones
        struct AnimationPack
        {
            const char* file;
            const char* of;
            // the source the browser lists its animations under, if it is one of its own (none: the game's or, by
            // their names' start, another game's)
            const char* source = nullptr;
        };
        constexpr std::array ANIMATION_PACKS{
            AnimationPack{"T6iris-campaign-animations.bin", "campaign"},
            AnimationPack{"T6iris-cod4-animations.bin", "Call of Duty 4"},
            AnimationPack{"T6iris-mw2-animations.bin", "Modern Warfare 2"},
            AnimationPack{"T6iris-mw3-animations.bin", "Modern Warfare 3"},
            AnimationPack{"T6iris-zombie-animations.bin", "Zombies", "BO2 Zombies"},
        };
        // each pack's file as it was read: its size and when it was written (none: not there), so one built or
        // taken away since is read again with the next film
        struct PackFileState
        {
            bool known = false;
            std::uintmax_t size = 0;
            std::filesystem::file_time_type written{};
        };
        std::array<PackFileState, ANIMATION_PACKS.size()> packFiles;

        // The bones' names of all the animations, each once: a person's animation names a hundred of them, and the
        // packs list eleven thousand animations. Made and read as the catalog is built.
        std::vector<std::string> packedBoneNames;
        std::unordered_map<std::string, std::uint32_t> packedBoneIds;

        std::uint32_t PackedBoneId(std::string name)
        {
            const auto found = packedBoneIds.find(name);
            if (found != packedBoneIds.end())
                return found->second;
            const auto id = static_cast<std::uint32_t>(packedBoneNames.size());
            packedBoneNames.push_back(name);
            packedBoneIds.emplace(std::move(name), id);
            return id;
        }

        // a pack's file open for reading, with its size and when it was written as the system has them
        class PackFileHandle
        {
        public:
            PackFileHandle() = default;
            explicit PackFileHandle(const std::filesystem::path& path)
            {
                // (others may write it or take it away while it's open: it's checked against the pack the
                // animations were listed from each time it's opened)
                file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (file == INVALID_HANDLE_VALUE)
                    return;
                LARGE_INTEGER length{};
                FILETIME time{};
                if (!GetFileSizeEx(file, &length) || length.QuadPart <= 0 || !GetFileTime(file, nullptr, nullptr, &time))
                {
                    Close();
                    return;
                }
                size = static_cast<std::uint64_t>(length.QuadPart);
                written = (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
            }
            PackFileHandle(PackFileHandle&& other) noexcept
            {
                *this = std::move(other);
            }
            PackFileHandle& operator=(PackFileHandle&& other) noexcept
            {
                if (this != &other)
                {
                    Close();
                    file = std::exchange(other.file, INVALID_HANDLE_VALUE);
                    size = other.size;
                    written = other.written;
                }
                return *this;
            }
            PackFileHandle(const PackFileHandle&) = delete;
            PackFileHandle& operator=(const PackFileHandle&) = delete;
            ~PackFileHandle()
            {
                Close();
            }

            bool Valid() const
            {
                return file != INVALID_HANDLE_VALUE;
            }
            void Close()
            {
                if (file != INVALID_HANDLE_VALUE)
                    CloseHandle(file);
                file = INVALID_HANDLE_VALUE;
            }

            // bytes from an offset, for any thread (the file's own position isn't used)
            bool ReadAt(std::uint64_t offset, void* destination, std::size_t bytes) const
            {
                auto out = static_cast<std::uint8_t*>(destination);
                while (bytes)
                {
                    OVERLAPPED at{};
                    at.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFu);
                    at.OffsetHigh = static_cast<DWORD>(offset >> 32);
                    const auto wanted = static_cast<DWORD>(std::min<std::size_t>(bytes, std::size_t{1} << 28));
                    DWORD got = 0;
                    if (!ReadFile(file, out, wanted, &got, &at) || got == 0)
                        return false;
                    out += got;
                    offset += got;
                    bytes -= got;
                }
                return true;
            }

            std::uint64_t size = 0, written = 0;

        private:
            HANDLE file = INVALID_HANDLE_VALUE;
        };

        // a pack's bytes in order from a position, read through a window of them (a read of a few bytes isn't a call
        // to the system); the one thing that reads a pack's file
        class PackReader
        {
        public:
            PackReader(const PackFileHandle& file, std::uint64_t position, std::size_t window)
                : file(file), position(position), buffer(std::max<std::size_t>(window, 64))
            {
            }

            bool ok = true;

            std::uint64_t Position() const
            {
                return position;
            }
            // whether that many bytes are left in the file (and all has been read right so far)
            bool Has(std::uint64_t bytes) const
            {
                return ok && position <= file.size && bytes <= file.size - position;
            }
            bool Skip(std::uint64_t bytes)
            {
                if (!Has(bytes))
                {
                    ok = false;
                    return false;
                }
                position += bytes;
                return true;
            }
            // the next bytes into the destination (it's left as it was when the file has no more, which makes the
            // reader not ok)
            bool Read(void* destination, std::size_t bytes)
            {
                if (!Has(bytes))
                {
                    ok = false;
                    return false;
                }
                auto out = static_cast<std::uint8_t*>(destination);
                while (bytes)
                {
                    if (position >= bufferAt && position - bufferAt < filled)
                    {
                        const auto taken =
                            std::min<std::size_t>(bytes, static_cast<std::size_t>(bufferAt + filled - position));
                        std::memcpy(out, buffer.data() + (position - bufferAt), taken);
                        out += taken;
                        position += taken;
                        bytes -= taken;
                    }
                    else if (bytes >= buffer.size())
                    {
                        // (more than the window holds: straight into the destination)
                        if (!file.ReadAt(position, out, bytes))
                        {
                            ok = false;
                            return false;
                        }
                        position += bytes;
                        bytes = 0;
                    }
                    else if (!Fill())
                    {
                        ok = false;
                        return false;
                    }
                }
                return true;
            }
            template <typename T>
            T Get()
            {
                T value{};
                Read(&value, sizeof(T));
                return value;
            }
            std::string String()
            {
                const auto size = Get<std::uint16_t>();
                std::string text;
                if (size && Has(size))
                {
                    text.resize(size);
                    Read(text.data(), size);
                }
                else if (size)
                    ok = false;
                return text;
            }

        private:
            bool Fill()
            {
                const auto bytes =
                    static_cast<std::size_t>(std::min<std::uint64_t>(buffer.size(), file.size - position));
                filled = 0;
                if (!bytes || !file.ReadAt(position, buffer.data(), bytes))
                    return false;
                bufferAt = position;
                filled = bytes;
                return true;
            }

            const PackFileHandle& file;
            std::uint64_t position;
            std::vector<std::uint8_t> buffer;
            std::uint64_t bufferAt = 0;
            std::size_t filled = 0;
        };

        // memory of the animation's, zeroed
        std::uint8_t* Allocate(Blocks& blocks, std::size_t size)
        {
            blocks.push_back(std::make_unique<std::uint8_t[]>(std::max<std::size_t>(size, 4)));
            return blocks.back().get();
        }

        template <typename T>
        void Store(std::uint8_t* at, std::size_t offset, T value)
        {
            std::memcpy(at + offset, &value, sizeof(T));
        }

        // an array of the file's in the animation's memory, none for none; kept false, it's gone over without being
        // read (for listing the animations: only where each one's arrays begin and end is wanted)
        std::uint8_t* TakeArray(PackReader& reader, Blocks& blocks, std::uint64_t size, bool keep)
        {
            if (!size)
                return nullptr;
            if (!keep)
            {
                reader.Skip(size);
                return nullptr;
            }
            if (!reader.Has(size))
            {
                reader.ok = false;
                return nullptr;
            }
            const auto array = Allocate(blocks, static_cast<std::size_t>(size));
            reader.Read(array, static_cast<std::size_t>(size));
            return array;
        }

        // the delta part (0x64): XAnimDeltaPart {trans, quat2, quat}, each {u16 size, (trans: u8 smallTrans), at +4
        // frame0 when its size is 0, else (trans: mins, size) the frames' pointer and the indices after it}
        std::uint8_t* ReadDelta(PackReader& reader, Blocks& blocks, bool byteIndices, bool keep)
        {
            const auto delta = Allocate(blocks, 12);
            const std::size_t indexSize = byteIndices ? 1 : 2;
            if (reader.Get<std::uint8_t>())
            {
                const auto size = reader.Get<std::uint16_t>();
                const auto smallTrans = reader.Get<std::uint8_t>();
                std::uint8_t* trans;
                if (size == 0)
                {
                    trans = Allocate(blocks, 16);
                    reader.Read(trans + 4, 12);
                }
                else
                {
                    const std::size_t count = size + 1u;
                    trans = Allocate(blocks, 32 + count * indexSize);
                    reader.Read(trans + 4, 24);
                    reader.Read(trans + 32, count * indexSize);
                    Store(trans, 28, TakeArray(reader, blocks, count * 3 * (smallTrans ? 1 : 2), keep));
                }
                Store(trans, 0, size);
                Store(trans, 2, smallTrans);
                Store(delta, 0, trans);
            }
            for (const std::size_t components : {std::size_t{2}, std::size_t{4}})
            {
                if (!reader.Get<std::uint8_t>())
                    continue;
                const auto size = reader.Get<std::uint16_t>();
                std::uint8_t* quat;
                if (size == 0)
                {
                    quat = Allocate(blocks, 4 + components * 2);
                    reader.Read(quat + 4, components * 2);
                }
                else
                {
                    const std::size_t count = size + 1u;
                    quat = Allocate(blocks, 8 + count * indexSize);
                    reader.Read(quat + 8, count * indexSize);
                    Store(quat, 4, TakeArray(reader, blocks, count * components * 2, keep));
                }
                Store(quat, 0, size);
                Store(delta, components == 2 ? 4 : 8, quat);
            }
            return delta;
        }

        // where each array of an animation's data is in the header, and how large its counts say it is, in the order
        // the pack has them
        struct ArrayAt
        {
            std::size_t offset;
            std::uint64_t size;
        };
        std::array<ArrayAt, 7> ArraysOf(const std::uint8_t* parts)
        {
            const auto numFrames = Read<std::uint16_t>(parts, PARTS_NUM_FRAMES);
            return {{{0x44, Read<std::uint16_t>(parts, 4)},
                     {0x48, Read<std::uint16_t>(parts, 6) * std::uint64_t{2}},
                     {0x4C, Read<std::uint16_t>(parts, 8) * std::uint64_t{4}},
                     {0x50, Read<std::uint32_t>(parts, 0x28) * std::uint64_t{2}},
                     {0x54, Read<std::uint16_t>(parts, 0xA)},
                     {0x58, Read<std::uint16_t>(parts, 0xC) * std::uint64_t{4}},
                     {0x5C, Read<std::uint32_t>(parts, 0x2C) * std::uint64_t{numFrames < 256 ? 1u : 2u}}}};
        }

        // the arrays of an animation's data from where the reader is (the counts of its header say how large they
        // are), and its delta part, if it has one: kept in the blocks and pointed to from the header
        void ReadArrays(PackReader& reader, std::uint8_t* parts, Blocks& blocks, bool keep)
        {
            for (const auto& [offset, size] : ArraysOf(parts))
            {
                const auto array = TakeArray(reader, blocks, size, keep);
                if (keep)
                    Store(parts, offset, array);
            }
            if (reader.Get<std::uint8_t>())
            {
                const auto delta =
                    ReadDelta(reader, blocks, Read<std::uint16_t>(parts, PARTS_NUM_FRAMES) < 256, keep);
                if (keep)
                    Store(parts, 0x64, delta);
            }
        }

        // The animation packs' files as they were listed (under animationDataMutex, as what follows is): where each
        // was found, its size and when it was written, and whether the log has said it couldn't give its data
        std::mutex animationDataMutex;
        std::array<std::filesystem::path, ANIMATION_PACKS.size()> packPaths;
        struct PackFileIdentity
        {
            std::uint64_t size = 0, written = 0;
        };
        std::array<PackFileIdentity, ANIMATION_PACKS.size()> packIdentities;
        std::array<bool, ANIMATION_PACKS.size()> packWarned{};
        // the animations by their header (XAnimParts), for what is given one: its place in packedAnimations
        std::unordered_map<const std::uint8_t*, std::size_t> packedByParts;
        // the files kept open while a PackFilesOpen is, and how many are
        std::array<PackFileHandle, ANIMATION_PACKS.size()> openedPacks;
        int packFileHolders = 0;

        void RebuildPackedIndex()
        {
            packedByParts.clear();
            for (std::size_t i = 0; i < packedAnimations.size(); ++i)
                packedByParts.emplace(packedAnimations[i].parts, i);
        }

        // a pack's file, if it's the one its animations were listed from (none for another or none)
        const PackFileHandle* OpenedPack(std::size_t pack, PackFileHandle& single)
        {
            const auto open = [&] {
                PackFileHandle file(packPaths[pack]);
                if (file.Valid() &&
                    (file.size != packIdentities[pack].size || file.written != packIdentities[pack].written))
                    file.Close();
                return file;
            };
            auto& kept = packFileHolders > 0 ? openedPacks[pack] : single;
            if (!kept.Valid())
                kept = open();
            return kept.Valid() ? &kept : nullptr;
        }

        void ClearArrayPointers(std::uint8_t* parts)
        {
            std::memset(parts + 0x44, 0, PARTS_SIZE - 0x44);
        }

        void ReleaseAnimationData(PackedAnimation& animation)
        {
            ClearArrayPointers(animation.parts);
            animation.data.clear();
            animation.data.shrink_to_fit();
            animation.loaded = false;
        }

        // arrays of zeros as large as the counts say, where the pack can't give them: the game reads them without
        // looking, and gets an animation that stands still rather than memory it doesn't own
        void FillEmptyData(PackedAnimation& animation)
        {
            for (const auto& [offset, size] : ArraysOf(animation.parts))
                Store(animation.parts, offset,
                      size ? Allocate(animation.data, static_cast<std::size_t>(size)) : static_cast<std::uint8_t*>(nullptr));
            if (animation.parts[PARTS_DELTA])
                Store(animation.parts, 0x64, Allocate(animation.data, 12));
        }

        // (with animationDataMutex)
        void LoadAnimationData(PackedAnimation& animation)
        {
            PackFileHandle single;
            bool read = false;
            if (const auto file = OpenedPack(animation.pack, single))
            {
                const auto region = animation.dataEnd - animation.dataAt;
                PackReader reader(*file, animation.dataAt,
                                  static_cast<std::size_t>(std::clamp<std::uint64_t>(region, 4096, 262144)));
                ReadArrays(reader, animation.parts, animation.data, true);
                read = reader.ok && reader.Position() == animation.dataEnd;
            }
            if (!read)
            {
                ReleaseAnimationData(animation);
                FillEmptyData(animation);
                if (!std::exchange(packWarned[animation.pack], true))
                    LOG_WARN("T6: {} couldn't give the data of {} (it was changed or taken away since its animations "
                             "were listed, or it can't be read): the animations it can't give stand still, until a "
                             "film lists them again",
                             ANIMATION_PACKS[animation.pack].file, animation.name);
            }
            animation.loaded = true;
        }

        // how much of the animations' data is in memory, for the log
        void LogAnimationData(const char* when)
        {
            std::size_t loaded = 0, pinned = 0, used = 0, listed = 0;
            std::uint64_t bytes = 0;
            {
                std::lock_guard lock(animationDataMutex);
                listed = packedAnimations.size();
                for (const auto& animation : packedAnimations)
                {
                    if (!animation.loaded)
                        continue;
                    ++loaded;
                    pinned += animation.pinned ? 1 : 0;
                    used += animation.users > 0 ? 1 : 0;
                    bytes += animation.dataEnd - animation.dataAt;
                }
            }
            LOG_INFO("T6: {}: the data of {} of the {} listed animations is in memory ({:.1f} MB): {} kept for actors, "
                     "{} in use",
                     when, loaded, listed, static_cast<double>(bytes) / 1048576.0, pinned, used);
        }

        constexpr std::size_t LISTING_WINDOW = 8192;

        void ReadPackedAnimations(std::size_t packIndex)
        {
            const auto& pack = ANIMATION_PACKS[packIndex];
            const auto path = PackFile(pack.file);
            // (as its file is now: read once, and again only when it's another)
            std::error_code error;
            PackFileState now{.known = true};
            if (std::filesystem::is_regular_file(path, error))
            {
                now.size = std::filesystem::file_size(path, error);
                now.written = std::filesystem::last_write_time(path, error);
            }
            auto& read = packFiles[packIndex];
            if (read.known && read.size == now.size && read.written == now.written)
                return;
            const bool again = read.known;
            read = now;
            {
                std::lock_guard lock(animationDataMutex);
                // (those read from it before: out of the way, not freed; but for the data of those nothing plays:
                // what an actor plays, its tree has in memory still)
                for (auto it = packedAnimations.begin(); it != packedAnimations.end();)
                {
                    if (it->pack != packIndex)
                    {
                        ++it;
                        continue;
                    }
                    if (it->users == 0 && !it->pinned && it->loaded)
                        ReleaseAnimationData(*it);
                    retiredAnimations.push_back(std::move(*it));
                    it = packedAnimations.erase(it);
                }
                RebuildPackedIndex();
                packPaths[packIndex].clear();
                packIdentities[packIndex] = {};
                packWarned[packIndex] = false;
            }
            if (now.size == 0)
            {
                LOG_INFO("T6: no {} animations ({} isn't there)", pack.of, path.string());
                return;
            }
            if (again)
                LOG_INFO("T6: {} is another than was read: read again", path.string());
            const PackFileHandle file(path);
            if (!file.Valid())
            {
                LOG_WARN("T6: {} couldn't be read", path.string());
                return;
            }
            PackReader reader(file, 0, LISTING_WINDOW);
            char magic[8]{};
            if (!reader.Read(magic, sizeof(magic)) || std::memcmp(magic, "IRISXA01", 8) != 0)
            {
                LOG_WARN("T6: {} isn't an animation pack", path.string());
                return;
            }
            const auto count = reader.Get<std::uint32_t>();
            std::vector<PackedAnimation> listed;
            for (std::uint32_t i = 0; i < count && reader.ok; ++i)
            {
                PackedAnimation animation;
                animation.pack = packIndex;
                animation.name = reader.String();
                const auto parts = Allocate(animation.memory, PARTS_SIZE);
                const auto name = Allocate(animation.memory, animation.name.size() + 1);
                std::memcpy(name, animation.name.c_str(), animation.name.size());
                Store(parts, 0, name);
                const auto dataByteCount = reader.Get<std::uint16_t>();
                const auto dataShortCount = reader.Get<std::uint16_t>();
                const auto dataIntCount = reader.Get<std::uint16_t>();
                const auto randomDataByteCount = reader.Get<std::uint16_t>();
                const auto randomDataIntCount = reader.Get<std::uint16_t>();
                const auto numFrames = reader.Get<std::uint16_t>();
                for (const auto& [offset, value] : {std::pair{4, dataByteCount}, {6, dataShortCount}, {8, dataIntCount},
                                                   {0xA, randomDataByteCount}, {0xC, randomDataIntCount},
                                                   {0xE, numFrames}})
                    Store(parts, offset, value);
                for (std::size_t flag = 0; flag < 4; ++flag)
                    Store(parts, 0x10 + flag, reader.Get<std::uint8_t>());
                reader.Get<std::uint32_t>();  // (streamed from the disk: not here, the data is in memory)
                std::array<std::uint8_t, 10> boneCount{};
                for (auto& bones : boneCount)
                    bones = reader.Get<std::uint8_t>();
                std::memcpy(parts + 0x18, boneCount.data(), boneCount.size());
                const auto notifyCount = reader.Get<std::uint8_t>();
                Store(parts, 0x23, reader.Get<std::uint8_t>());  // asset type
                reader.Get<std::uint8_t>();                        // (a default's)
                const auto randomDataShortCount = reader.Get<std::uint32_t>();
                const auto indexCount = reader.Get<std::uint32_t>();
                Store(parts, 0x28, randomDataShortCount);
                Store(parts, 0x2C, indexCount);
                for (std::size_t value = 0; value < 4; ++value)
                    Store(parts, 0x30 + value * 4, reader.Get<float>());
                // (the bones' names as text, their script strings made for each film; the notetracks left out)
                for (std::uint32_t bone = 0; bone < boneCount[PART_TYPE_ALL] && reader.ok; ++bone)
                    animation.bones.push_back(PackedBoneId(reader.String()));
                Store(parts, 0x40, Allocate(animation.memory, animation.bones.size() * 2));
                for (std::uint32_t note = 0; note < notifyCount && reader.ok; ++note)
                {
                    reader.String();
                    reader.Get<float>();
                }
                // (the data: where it is in the file, gone over without being read)
                animation.dataAt = reader.Position();
                Blocks gone;
                ReadArrays(reader, parts, gone, false);
                animation.dataEnd = reader.Position();
                animation.parts = parts;
                if (reader.ok)
                    listed.push_back(std::move(animation));
            }
            if (!reader.ok)
                LOG_WARN("T6: {} ends early: {} of its {} animations read", path.string(), listed.size(), count);
            const auto added = listed.size();
            {
                std::lock_guard lock(animationDataMutex);
                packPaths[packIndex] = path;
                packIdentities[packIndex] = {file.size, file.written};
                packedAnimations.insert(packedAnimations.end(), std::make_move_iterator(listed.begin()),
                                        std::make_move_iterator(listed.end()));
                RebuildPackedIndex();
            }
            LOG_INFO("T6: {} {} animations listed from {}", added, pack.of, path.string());
        }

        void ReadPackedAnimations()
        {
            for (std::size_t pack = 0; pack < ANIMATION_PACKS.size(); ++pack)
                ReadPackedAnimations(pack);
        }

        // the bones' script strings, made once a film (the game's are made again with each map)
        void NamePackedAnimations()
        {
            if (std::exchange(packedNamed, true) || packedAnimations.empty())
                return;
            typedef std::uint32_t(__cdecl * SL_GetString_t)(const char* text);
            const auto SL_GetString = reinterpret_cast<SL_GetString_t>(GetGameAddresses().SL_GetString());
            // (by the name's place in packedBoneNames: its script string, -1 for one not made yet)
            std::vector<std::int32_t> made(packedBoneNames.size(), -1);
            std::size_t madeCount = 0;
            for (auto& animation : packedAnimations)
            {
                const auto names = *reinterpret_cast<std::uint16_t**>(animation.parts + 0x40);
                for (std::size_t i = 0; i < animation.bones.size(); ++i)
                {
                    auto& id = made[animation.bones[i]];
                    if (id < 0)
                    {
                        // (the gun's bones the campaign's AI animations key, as its bipod's, which folded the legs of
                        // an actor's gun out at odd angles: given a name no model has, so the gun keeps its own pose)
                        const std::string_view bone = packedBoneNames[animation.bones[i]];
                        const bool gunsBone = bone == "tag_bipod" || bone.starts_with("tag_bipod_") ||
                                              bone == "tag_clip" || bone == "tag_scope";
                        const std::string name = gunsBone ? "iris_unused_" + std::string(bone) : std::string(bone);
                        id = static_cast<std::int32_t>(SL_GetString(name.c_str()) & 0xFFFF);
                        ++madeCount;
                    }
                    names[i] = static_cast<std::uint16_t>(id);
                }
            }
            LOG_INFO("T6: the campaign animations' {} bone names made for this film", madeCount);
        }

        void AnimationDataUse::Add(const std::uint8_t* parts)
        {
            std::lock_guard lock(animationDataMutex);
            const auto found = packedByParts.find(parts);
            if (found == packedByParts.end())
                return;
            auto& animation = packedAnimations[found->second];
            if (!animation.loaded)
                LoadAnimationData(animation);
            held.push_back(parts);
            ++animation.users;
        }

        AnimationDataUse::~AnimationDataUse()
        {
            if (held.empty())
                return;
            std::lock_guard lock(animationDataMutex);
            for (const auto parts : held)
            {
                const auto found = packedByParts.find(parts);
                if (found == packedByParts.end())
                    continue;
                auto& animation = packedAnimations[found->second];
                if (animation.users > 0 && --animation.users == 0 && !animation.pinned && animation.loaded)
                    ReleaseAnimationData(animation);
            }
        }

        void PinAnimationData(const std::uint8_t* parts)
        {
            std::lock_guard lock(animationDataMutex);
            const auto found = packedByParts.find(parts);
            if (found == packedByParts.end())
                return;
            auto& animation = packedAnimations[found->second];
            if (!animation.loaded)
                LoadAnimationData(animation);
            animation.pinned = true;
        }

        PackFilesOpen::PackFilesOpen()
        {
            std::lock_guard lock(animationDataMutex);
            ++packFileHolders;
        }

        PackFilesOpen::~PackFilesOpen()
        {
            std::lock_guard lock(animationDataMutex);
            if (--packFileHolders == 0)
                for (auto& file : openedPacks)
                    file.Close();
        }
    }  // namespace

    namespace
    {
        // The weapons' parts, from the game's weapon assets (WeaponVariantDef, 25; WeaponAttachment, 29;
        // WeaponAttachmentUnique, 30; offsets as OpenAssetTools' T6 structures lay them out on 32 bits): a gun's world
        // model shows every part of its attachments (both grips of a gun with one, say) until the tags its variant
        // hides are hidden, and an attachment brings a model of its own and hides or shows tags of the gun's
        constexpr std::int32_t ASSET_TYPE_WEAPON = 25;
        constexpr std::size_t VARIANT_WEAPDEF = 8, VARIANT_ATTACHMENTS = 24, VARIANT_UNIQUES = 28,
                              VARIANT_HIDE_TAGS = 36, VARIANT_ATTACH_WORLD_MODEL = 44, VARIANT_ATTACH_WORLD_TAG = 52,
                              VARIANT_ATTACH_WORLD_OFFSETS = 152, VARIANT_ATTACH_WORLD_ROTATIONS = 344,
                              WEAPDEF_WORLD_MODEL = 916;
        constexpr std::size_t UNIQUE_CAMO = 164, UNIQUE_DISABLE_BASE_ATTACHMENT = 168, UNIQUE_DISABLE_BASE_CLIP = 169;
        constexpr std::size_t UNIQUE_HIDE_TAGS = 36, UNIQUE_WORLD_MODEL = 52, UNIQUE_WORLD_MODEL_ADDITIONAL = 56,
                              UNIQUE_WORLD_MODEL_TAG = 64, UNIQUE_OFFSETS = 80, UNIQUE_ROTATIONS = 104,
                              UNIQUE_ADD_OFFSETS = 128, UNIQUE_ADD_ROTATIONS = 152;
        constexpr std::size_t ATTACHMENT_POINT = 12;
        constexpr std::size_t MAX_HIDE_TAGS = 32, MAX_ATTACHMENTS = 63;

        struct WeaponAttachmentInfo
        {
            std::string name;  // acog
            std::int32_t point = 0;
            const std::uint8_t* unique = nullptr;  // the gun's own of it
            std::uint32_t type = 0;                // its place in the gun's list: what a Weapon's bits name it by
        };
        // a model of its own a gun has on it, as a sniper's scope or a magazine
        struct WeaponPart
        {
            std::string model, tag;
            std::array<float, 3> offsets{}, rotations{};
            bool clip = false;
        };
        struct WeaponInfo
        {
            std::vector<std::uint16_t> hideTags;  // what it hides with no attachment
            std::vector<WeaponAttachmentInfo> attachments;
            std::vector<WeaponPart> parts;
            const std::uint8_t* camo = nullptr;  // its WeaponCamo
            const std::uint8_t* def = nullptr;   // its WeaponDef
            const std::uint8_t* variant = nullptr;  // the variant it's read from
            int rank = INT_MAX;                  // of the variant it's read from (see VariantRank)
        };
        std::map<std::string, WeaponInfo, std::less<>> weaponInfo;  // by world model, on the game's thread
        std::optional<Types::WeaponRig> RigFor(const std::string& weapon);  // (see Reloads below)
        void ForgetRigs();
        // the effects by name, from the game's FX assets (33), for actors' events
        constexpr std::int32_t ASSET_TYPE_FX = 33;
        std::map<std::string, const void*, std::less<>> effectDefs;

        // What an effect looks like, for the effect browser's icons. FxEffectDef's elements (FxElemDef, 0x124 bytes:
        // the looping ones, those that play once and those emitted, as many as its u16s at +0x8, +0xA and +0xC say,
        // in the array at +0x1C). An element's type is at +0xB8 (FxElemType), its visuals' count at +0xB9 and its
        // visuals at +0xC4: one inline, else an array of them (a decal's always an array of FxElemMarkVisuals, two
        // materials each; a runner's are the effects it runs); the frame of its material's grid of pictures it starts
        // at +0xAD, and its visual states' samples at +0xC0 (48 bytes each, the first's colour its first four bytes,
        // RGBA, its size at +0xC), as many as +0xBB says. A Material's grid of pictures has the rows and columns at
        // +0xA and +0xB (MaterialInfo's), its textures' count at +0x54 and their table at +0x60 (MaterialTextureDef,
        // 16 bytes: the semantic at +7, 2 the colour map, the GfxImage at +0xC, whose texture is at +0)
        constexpr std::size_t FX_COUNT_LOOPING = 0x8, FX_COUNT_ONE_SHOT = 0xA, FX_COUNT_EMISSION = 0xC, FX_ELEMS = 0x1C;
        constexpr std::size_t FX_ELEM_SIZE = 0x124, FX_ELEM_ATLAS_INDEX = 0xAD, FX_ELEM_TYPE = 0xB8,
                              FX_ELEM_VISUAL_COUNT = 0xB9, FX_ELEM_VIS_STATE_COUNT = 0xBB, FX_ELEM_VIS_SAMPLES = 0xC0,
                              FX_ELEM_VISUALS = 0xC4, FX_VIS_SAMPLE_SIZE = 0x30, FX_VIS_SAMPLE_SIZE_X = 0xC;
        constexpr std::size_t MATERIAL_ATLAS_ROWS = 0xA, MATERIAL_ATLAS_COLUMNS = 0xB, MATERIAL_TEXTURE_COUNT = 0x54,
                              MATERIAL_TEXTURES = 0x60, TEXTURE_DEF_SIZE = 16, TEXTURE_DEF_SEMANTIC = 7,
                              TEXTURE_DEF_IMAGE = 0xC;
        constexpr std::uint8_t TEXTURE_SEMANTIC_COLOR_MAP = 2;
        enum FxElemType : std::uint8_t
        {
            FX_ELEM_SPRITE_BILLBOARD,
            FX_ELEM_SPRITE_ORIENTED,
            FX_ELEM_SPRITE_ROTATED,
            FX_ELEM_TAIL,
            FX_ELEM_LINE,
            FX_ELEM_TRAIL,
            FX_ELEM_CLOUD,
            FX_ELEM_MODEL,
            FX_ELEM_OMNI_LIGHT,
            FX_ELEM_SPOT_LIGHT,
            FX_ELEM_SOUND,
            FX_ELEM_DECAL,
            FX_ELEM_RUNNER,
        };

        bool Readable(const void* address, std::size_t size)
        {
            return address && !IsBadReadPtr(address, size);
        }

        // a material's colour map (else its first image), where the game keeps the image's texture
        void* const* ColorMapOf(const std::uint8_t* material)
        {
            if (!Readable(material, MATERIAL_TEXTURES + sizeof(void*)))
                return nullptr;
            const auto count = material[MATERIAL_TEXTURE_COUNT];
            const auto table = *reinterpret_cast<const std::uint8_t* const*>(material + MATERIAL_TEXTURES);
            if (count == 0 || !Readable(table, count * TEXTURE_DEF_SIZE))
                return nullptr;
            const std::uint8_t* image = nullptr;
            for (std::uint32_t i = 0; i < count; ++i)
            {
                const auto def = table + i * TEXTURE_DEF_SIZE;
                const auto each = *reinterpret_cast<const std::uint8_t* const*>(def + TEXTURE_DEF_IMAGE);
                if (!each)
                    continue;
                if (def[TEXTURE_DEF_SEMANTIC] == TEXTURE_SEMANTIC_COLOR_MAP)
                {
                    image = each;
                    break;
                }
                if (!image)
                    image = each;
            }
            return Readable(image, sizeof(void*)) ? reinterpret_cast<void* const*>(image) : nullptr;
        }

        // Its sprite or decal that shows most as it starts (the biggest, the brighter the more: a fire's flames over
        // its smoke), of those with a colour map; a runner's as the effect it runs (two deep at most); else what its
        // first element is
        Types::ActorCatalog::EffectLook ReadEffectLook(const std::uint8_t* def, int depth = 0)
        {
            using Look = Types::ActorCatalog::EffectLook;
            Look look;
            if (depth > 2 || !Readable(def, FX_ELEMS + sizeof(void*)))
                return look;
            const auto count = [&](std::size_t at) {
                const auto value = *reinterpret_cast<const std::int16_t*>(def + at);
                return static_cast<std::uint32_t>(std::max<std::int16_t>(value, 0));
            };
            const auto elements = std::min<std::uint32_t>(
                count(FX_COUNT_LOOPING) + count(FX_COUNT_ONE_SHOT) + count(FX_COUNT_EMISSION), 256);
            look.elements = elements;
            const auto elems = *reinterpret_cast<const std::uint8_t* const*>(def + FX_ELEMS);
            if (elements == 0 || !Readable(elems, elements * FX_ELEM_SIZE))
                return look;

            std::optional<Look::Kind> first;
            float biggest = -1.0f;
            const auto take = [&](const Look& candidate, float size) {
                if (!candidate.texture || size <= biggest)
                    return;
                biggest = size;
                const auto elementsOf = look.elements;
                look = candidate;
                look.elements = elementsOf;
            };
            for (std::uint32_t i = 0; i < elements; ++i)
            {
                const auto elem = elems + i * FX_ELEM_SIZE;
                const auto type = elem[FX_ELEM_TYPE];
                const auto visualCount = elem[FX_ELEM_VISUAL_COUNT];
                if (visualCount == 0)
                    continue;
                const auto kind = type <= FX_ELEM_CLOUD                                ? Look::Kind::Sprite
                                  : type == FX_ELEM_DECAL                              ? Look::Kind::Decal
                                  : type == FX_ELEM_MODEL                              ? Look::Kind::Model
                                  : type == FX_ELEM_OMNI_LIGHT || type == FX_ELEM_SPOT_LIGHT ? Look::Kind::Light
                                  : type == FX_ELEM_SOUND                              ? Look::Kind::Sound
                                                                                       : Look::Kind::Other;
                // (its first visual)
                const void* visual = nullptr;
                const auto visuals = elem + FX_ELEM_VISUALS;
                if (type == FX_ELEM_DECAL)
                {
                    const auto marks = *reinterpret_cast<const std::uint8_t* const*>(visuals);
                    visual = Readable(marks, sizeof(void*)) ? *reinterpret_cast<const void* const*>(marks) : nullptr;
                }
                else if (visualCount == 1)
                    visual = *reinterpret_cast<const void* const*>(visuals);
                else
                {
                    const auto array = *reinterpret_cast<const void* const* const*>(visuals);
                    visual = Readable(array, sizeof(void*)) ? array[0] : nullptr;
                }
                if (type == FX_ELEM_RUNNER)
                {
                    const auto run = ReadEffectLook(static_cast<const std::uint8_t*>(visual), depth + 1);
                    take(run, 0.0f);
                    continue;
                }
                if (!first)
                    first = kind;
                if ((kind != Look::Kind::Sprite && kind != Look::Kind::Decal) || !visual)
                    continue;
                const auto material = static_cast<const std::uint8_t*>(visual);
                Look candidate{.kind = kind, .texture = ColorMapOf(material)};
                if (!candidate.texture)
                    continue;
                // the first frame of its grid of pictures, as it starts
                const auto rows = std::clamp<std::uint32_t>(material[MATERIAL_ATLAS_ROWS], 1, 64);
                const auto columns = std::clamp<std::uint32_t>(material[MATERIAL_ATLAS_COLUMNS], 1, 64);
                const auto frame = std::min<std::uint32_t>(elem[FX_ELEM_ATLAS_INDEX], rows * columns - 1);
                candidate.u0 = static_cast<float>(frame % columns) / static_cast<float>(columns);
                candidate.v0 = static_cast<float>(frame / columns) / static_cast<float>(rows);
                candidate.u1 = candidate.u0 + 1.0f / static_cast<float>(columns);
                candidate.v1 = candidate.v0 + 1.0f / static_cast<float>(rows);
                float size = 0.0f, brightness = 1.0f;
                const auto samples = *reinterpret_cast<const std::uint8_t* const*>(elem + FX_ELEM_VIS_SAMPLES);
                if (elem[FX_ELEM_VIS_STATE_COUNT] > 0 && Readable(samples, FX_VIS_SAMPLE_SIZE))
                {
                    candidate.color = 0xFF000000u | (static_cast<std::uint32_t>(samples[0]) << 16) |
                                      (static_cast<std::uint32_t>(samples[1]) << 8) | samples[2];
                    size = std::abs(*reinterpret_cast<const float*>(samples + FX_VIS_SAMPLE_SIZE_X));
                    brightness = static_cast<float>(std::max({samples[0], samples[1], samples[2]})) / 255.0f;
                }
                // (a decal is as big as its mark, which its sample doesn't say: taken as a small sprite)
                take(candidate, (kind == Look::Kind::Decal ? 1.0f : size + 1.0f) * (0.25f + brightness));
            }
            if (!look.texture && first)
                look.kind = *first;
            return look;
        }
        // a bullet's impact on each of the game's surface types (see FindImpactEffect), once the effects are known
        std::vector<const void*> impactEffects;
        // The game's surface types (by the surface flags' bits 20-24), as its table at 0xD64550 names them
        constexpr std::array<std::string_view, 32> SURFACE_NAMES{
            "default", "bark",    "brick", "carpet",  "cloth",   "concrete", "dirt",       "flesh",
            "foliage", "glass",   "grass", "gravel",  "ice",     "metal",    "mud",        "paper",
            "plaster", "rock",    "sand",  "snow",    "water",   "wood",     "asphalt",    "ceramic",
            "plastic", "rubber",  "cushion", "fruit", "paintedmetal", "player", "tallgrass", "riotshield"};
        // a footstep's effect on each surface type, from the map's footstep effects table (FootstepFXTableDef: its
        // name, then an effect for each of the 32 surface types), else from the effects named for footsteps
        constexpr std::int32_t ASSET_TYPE_FOOTSTEPFX_TABLE = 58;
        std::vector<const void*> footstepEffects;

        void ReadFootstepEffects()
        {
            footstepEffects.assign(32, nullptr);
            std::set<const void*> known;
            for (const auto& [name, def] : effectDefs)
                known.insert(def);
            // (the default table, else any: only pointers to effects loaded count, so a table read wrong gives none)
            std::string tableName;
            std::size_t found = 0;
            ForEachAsset([&](const XAssetEntry& entry) {
                if (entry.type != ASSET_TYPE_FOOTSTEPFX_TABLE)
                    return;
                const auto name = GetAssetName(entry);
                const std::string_view view = name ? name : "";
                if (found > 0 && view != "mp_default_footstepfxtable")
                    return;
                const auto table = static_cast<const void* const*>(entry.header);
                if (IsBadReadPtr(table, sizeof(void*) * 33))
                    return;
                std::vector<const void*> effects(32, nullptr);
                std::size_t valid = 0;
                for (std::size_t i = 0; i < 32; ++i)
                    if (known.contains(table[1 + i]))
                    {
                        effects[i] = table[1 + i];
                        ++valid;
                    }
                if (valid > 0 && (valid > found || view == "mp_default_footstepfxtable"))
                {
                    footstepEffects = std::move(effects);
                    found = valid;
                    tableName = view;
                }
            });
            // (none: the effects named for footsteps, a surface's own or a general one)
            if (found == 0)
            {
                const void* general = nullptr;
                for (const auto& [name, def] : effectDefs)
                    if (name.find("footstep") != std::string::npos || name.find("foot_step") != std::string::npos)
                    {
                        if (!general)
                            general = def;
                        for (std::size_t i = 0; i < SURFACE_NAMES.size(); ++i)
                            if (!footstepEffects[i] && name.find(SURFACE_NAMES[i]) != std::string::npos)
                                footstepEffects[i] = def;
                    }
                for (auto& effect : footstepEffects)
                    if (!effect)
                        effect = general;
                if (general)
                    tableName = "the effects named for footsteps";
            }
            std::size_t surfaces = 0;
            for (const auto effect : footstepEffects)
                surfaces += effect != nullptr;
            LOG_INFO("T6: footstep effects for {} of 32 surfaces, from {}", surfaces,
                     tableName.empty() ? std::string("nothing (none loaded)") : tableName);
        }
        // the catalog's camos' sets (its camo 0 none, -1)
        std::vector<std::int32_t> camoSetIndex;
        // and the camo number the game has for each (a player's render options hold it; none, 0), as ApplyCamoNumbers
        // finds them in its table; -1 for a camo that no number says. Until it has them they are each image set's place
        // in the gun's list (a guess, which the game's numbers aren't), and none for the camos of materials.
        std::vector<std::int32_t> camoGameNumber;
        // whether they are the game's own
        bool camoNumbersFromGame = false;

        // The game's own camo numbers (Signatures.hpp, camoNumbers): for each number from 1 up, the set of a gun's
        // camo it stands for, as a camoSetIndex has it (a set of materials from CAMO_MATERIAL_SET up); -1 for a number
        // with none, and for all of them while the table isn't read into the game's object
        std::vector<std::int32_t> ReadCamoTable()
        {
            constexpr std::size_t ENTRIES = 128, ENTRY_SIZE = 8;
            constexpr std::int32_t MAX_SETS = 64;
            std::vector<std::int32_t> sets(ENTRIES, -1);
            const auto table = reinterpret_cast<const std::uint8_t*>(GetGameAddresses().camoNumbers());
            if (!table || IsBadReadPtr(table, ENTRIES * ENTRY_SIZE))
                return sets;
            for (std::size_t number = 1; number < ENTRIES; ++number)
            {
                // (the set's place plus one: 0 and less are none)
                const auto value = *reinterpret_cast<const std::int32_t*>(table + number * ENTRY_SIZE);
                if (value >= 1 && value <= MAX_SETS)
                    sets[number] = (table[number * ENTRY_SIZE + 4] ? CAMO_MATERIAL_SET : 0) + value - 1;
            }
            return sets;
        }

        // Each camo of the catalog's by the number the game's own table gives it (the lowest, where it has several),
        // those of materials as well as those of images. The game draws a number with the set its table says, and that
        // isn't the place of the set (the numbers count the camos of materials among the others), so that is the only
        // place to take it from. A camo the table has no number for has none (-1): the player's own stays.
        void ApplyCamoNumbers(const Types::LoadoutCatalog& catalog)
        {
            if (camoNumbersFromGame || camoSetIndex.size() != catalog.camos.size())
                return;
            // (each said once for a catalog: the table is read into the game's object as a film starts, and looked at
            // again)
            static const Types::LoadoutCatalog *saidEmpty = nullptr, *saidUnused = nullptr;
            const auto sets = ReadCamoTable();
            if (std::ranges::none_of(sets, [](std::int32_t set) { return set >= 0; }))
            {
                if (saidEmpty != &catalog)
                {
                    saidEmpty = &catalog;
                    const auto address = GetGameAddresses().camoNumbers();
                    const auto table = reinterpret_cast<const std::uint8_t*>(address);
                    std::size_t filled = 0;
                    std::string first;
                    if (table && !IsBadReadPtr(table, 128 * 8))
                    {
                        for (std::size_t number = 0; number < 128; ++number)
                            filled += *reinterpret_cast<const std::int32_t*>(table + number * 8) > 0;
                        for (std::size_t number = 1; number <= 4; ++number)
                            first += std::format(" {}={}/{}", number,
                                                 *reinterpret_cast<const std::int32_t*>(table + number * 8),
                                                 table[number * 8 + 4]);
                    }
                    else
                        first = " (not readable)";
                    LOG_DEBUG("T6: the game's camo table at {:#x} has no usable entry yet ({} of 128 numbers have a "
                              "set; the first:{}), it is looked at again",
                              address, filled, first);
                }
                return;
            }
            std::vector<std::int32_t> numbers(camoSetIndex.size(), -1);
            numbers[0] = 0;
            for (std::size_t number = 1; number < sets.size(); ++number)
                for (std::size_t camo = 1; sets[number] >= 0 && camo < camoSetIndex.size(); ++camo)
                    if (camoSetIndex[camo] == sets[number] && numbers[camo] < 0)
                        numbers[camo] = static_cast<std::int32_t>(number);
            std::size_t found = 0, differ = 0;
            std::vector<std::string> listing, lost;
            for (std::size_t camo = 1; camo < numbers.size(); ++camo)
            {
                const auto& name = catalog.camos[camo].displayName;
                if (numbers[camo] >= 0)
                {
                    ++found;
                    differ += numbers[camo] != camoGameNumber[camo];
                }
                else
                    lost.push_back(name);
                listing.push_back(std::format("{}={}", name, numbers[camo]));
            }
            // (a table that has a number for hardly any of the camos isn't the one that was meant: not used, yet)
            if (found * 2 < numbers.size() - 1)
            {
                if (saidUnused != &catalog)
                {
                    saidUnused = &catalog;
                    LOG_DEBUG("T6: the game's camo table has a number for only {} of the {} camos, so it is not used "
                              "(yet)",
                              found, numbers.size() - 1);
                }
                return;
            }
            camoGameNumber = std::move(numbers);
            camoNumbersFromGame = true;
            std::string without;
            for (const auto& name : lost)
                without += (without.empty() ? "" : ", ") + name;
            LOG_DEBUG("T6: camo numbers from the game's table: {} of {} camos have one, {} of them not what they were "
                      "before; without one: {}",
                      found, camoSetIndex.size() - 1, differ, without.empty() ? "none" : without);
            for (std::size_t from = 0; from < listing.size(); from += 12)
            {
                std::string line;
                for (std::size_t i = from; i < listing.size() && i < from + 12; ++i)
                    line += (line.empty() ? "" : "; ") + listing[i];
                LOG_DEBUG("T6: camo numbers {}", line);
            }
            // (and the table itself, each number's set: an m after it where the set is of materials)
            std::vector<std::string> entries;
            for (std::size_t number = 1; number < sets.size(); ++number)
                if (sets[number] >= 0)
                    entries.push_back(std::format("{}={}{}", number, sets[number] % CAMO_MATERIAL_SET,
                                                  sets[number] >= CAMO_MATERIAL_SET ? "m" : ""));
            for (std::size_t from = 0; from < entries.size(); from += 16)
            {
                std::string line;
                for (std::size_t i = from; i < entries.size() && i < from + 16; ++i)
                    line += (line.empty() ? "" : " ") + entries[i];
                LOG_DEBUG("T6: camo table (number=set) {}", line);
            }
        }

        std::vector<std::uint16_t> ReadTags(const std::uint8_t* at)
        {
            std::vector<std::uint16_t> tags;
            const auto list = at ? *reinterpret_cast<const std::uint16_t* const*>(at) : nullptr;
            for (std::size_t i = 0; list && i < MAX_HIDE_TAGS; ++i)
                if (list[i])
                    tags.push_back(list[i]);
            return tags;
        }

        // a weapon's world flash effect, the sound it fires and its casing's effect
        constexpr std::size_t WEAPDEF_WORLD_FLASH = 0x70, WEAPDEF_FIRE_SOUND = 0xB0, WEAPDEF_WORLD_SHELL = 0x1D4;
        // its class (weapClass_t: 6 a launcher's) and the model it fires, as OpenAssetTools lays BO2's WeaponDef out
        // at 32 bits (where the three above are too)
        constexpr std::size_t WEAPDEF_CLASS = 0x20, WEAPDEF_PROJECTILE_MODEL = 0x6E8;
        constexpr std::int32_t WEAPCLASS_ROCKETLAUNCHER = 6;
        // every weapon's definition by its variant's name (the killstreaks' too, which have no world model)
        std::map<std::string, const std::uint8_t*, std::less<>> weaponDefs;

        // How much a weapon variant is the gun's own (lower is more): its multiplayer one, dsr50_mp, before its
        // alternate modes' (sf_, dualoptic_, gl_; a pistol's two in hand, fiveseven_dw_mp, and its left hand's,
        // fiveseven_lh_mp), those before the campaign's or another mode's from a pack
        int VariantRank(std::string_view variantName)
        {
            const bool mp = variantName.ends_with("_mp");
            const bool alternate = variantName.find('+') != std::string_view::npos ||
                                   variantName.find("_dw_") != std::string_view::npos ||
                                   variantName.find("_lh_") != std::string_view::npos ||
                                   std::ranges::any_of(std::array<std::string_view, 8>{"sf_", "dualoptic_", "gl_", "ft_",
                                                                                       "mk_", "is_", "dw_", "upgraded_"},
                                                       [&](std::string_view prefix) {
                                                           return variantName.starts_with(prefix);
                                                       });
            return mp ? (alternate ? 1 : 0) : (alternate ? 3 : 2);
        }

        void ReadWeapons()
        {
            weaponInfo.clear();
            weaponDefs.clear();
            ForEachAsset([&](const XAssetEntry& entry) {
                if (entry.type != ASSET_TYPE_WEAPON)
                    return;
                const auto variant = static_cast<const std::uint8_t*>(entry.header);
                const auto name = GetAssetName(entry);
                if (!name)
                    return;
                const auto def = *reinterpret_cast<const std::uint8_t* const*>(variant + VARIANT_WEAPDEF);
                if (def)
                    weaponDefs.emplace(name, def);
                const auto attachments = *reinterpret_cast<const std::uint8_t* const* const*>(variant + VARIANT_ATTACHMENTS);
                const auto uniques = *reinterpret_cast<const std::uint8_t* const* const*>(variant + VARIANT_UNIQUES);
                if (!def || !attachments || !uniques)
                    return;
                const auto worldModels = *reinterpret_cast<const std::uint8_t* const* const*>(def + WEAPDEF_WORLD_MODEL);
                const auto worldModel = worldModels ? worldModels[0] : nullptr;
                const auto modelName = worldModel ? *reinterpret_cast<const char* const*>(worldModel) : nullptr;
                if (!modelName)
                    return;
                // (the gun's own multiplayer variant, dsr50_mp: not one of its alternate modes' (sf_, dualoptic_,
                // gl_), nor the campaign's or another mode's from a pack, whose parts and hidden tags differ (they
                // put a stray scope or sight on it), whichever the game happens to have first)
                const int rank = VariantRank(name);
                auto& info = weaponInfo[modelName];
                if (!info.attachments.empty() && info.rank <= rank)
                    return;
                info = WeaponInfo{};
                info.rank = rank;
                info.hideTags = ReadTags(variant + VARIANT_HIDE_TAGS);
                info.def = def;
                info.variant = variant;
                // (and what it hides with no attachment, as a SCAR-H its sights when off)
                if (const auto none = uniques[0])
                {
                    for (const auto tag : ReadTags(none + UNIQUE_HIDE_TAGS))
                        if (std::ranges::find(info.hideTags, tag) == info.hideTags.end())
                            info.hideTags.push_back(tag);
                    info.camo = *reinterpret_cast<const std::uint8_t* const*>(none + UNIQUE_CAMO);
                }
                // its models of its own (scopes, magazines)
                const auto partModels = *reinterpret_cast<const std::uint8_t* const* const*>(variant + VARIANT_ATTACH_WORLD_MODEL);
                const auto partTags = *reinterpret_cast<const char* const* const*>(variant + VARIANT_ATTACH_WORLD_TAG);
                for (std::size_t i = 0; partModels && i < 8; ++i)
                {
                    const auto partName = partModels[i] ? *reinterpret_cast<const char* const*>(partModels[i]) : nullptr;
                    if (!partName)
                        continue;
                    WeaponPart part{.model = partName,
                                    .tag = partTags && partTags[i] && *partTags[i] ? partTags[i] : "tag_weapon"};
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        part.offsets[axis] = reinterpret_cast<const float*>(variant + VARIANT_ATTACH_WORLD_OFFSETS)[i * 3 + axis];
                        part.rotations[axis] = reinterpret_cast<const float*>(variant + VARIANT_ATTACH_WORLD_ROTATIONS)[i * 3 + axis];
                    }
                    part.clip = part.model.find("_mag_") != std::string::npos || part.model.find("clip") != std::string::npos;
                    info.parts.push_back(std::move(part));
                }
                for (std::size_t type = 1; type < MAX_ATTACHMENTS; ++type)
                {
                    const auto attachment = attachments[type];
                    const auto unique = uniques[type];
                    if (!attachment || !unique)
                        continue;
                    const auto attachmentName = *reinterpret_cast<const char* const*>(attachment);
                    if (!attachmentName || *attachmentName == ',')
                        continue;
                    info.attachments.push_back({.name = attachmentName,
                                                .point = *reinterpret_cast<const std::int32_t*>(attachment + ATTACHMENT_POINT),
                                                .unique = unique,
                                                .type = static_cast<std::uint32_t>(type)});
                }
            });
            std::erase_if(weaponInfo, [](const auto& entry) { return entry.second.attachments.empty(); });
            LOG_INFO("T6: {} guns' attachments read", weaponInfo.size());
            // (where each has its magazine is measured again, as actors with them are drawn: see MeasureRig)
            ForgetRigs();
        }

        constexpr std::array<std::pair<std::string_view, std::string_view>, 30> ATTACHMENT_NAMES{{
            {"acog", "ACOG"}, {"acog_sniper", "ACOG"}, {"reflex", "Reflex"}, {"holo", "EOTech"},
            {"dualoptic", "Hybrid Optic"}, {"mms", "Millimeter Scanner"}, {"rangefinder", "Target Finder"},
            {"ir", "Dual Band"}, {"vzoom", "Variable Zoom"}, {"is", "Iron Sights"},
            {"silencer", "Suppressor"}, {"silencer_smg", "Suppressor"}, {"extbarrel", "Long Barrel"},
            {"grip", "Foregrip"}, {"gl", "Grenade Launcher"}, {"tacknife", "Tactical Knife"},
            {"extclip", "Extended Clip"}, {"extclip_sniper", "Extended Clip"}, {"dualclip", "Fast Mag"},
            {"fmj", "FMJ"}, {"steadyaim", "Laser Sight"}, {"steadyaim_smg", "Laser Sight"},
            {"steadyaim_sniper", "Laser Sight"}, {"fastads", "Quickdraw"}, {"fastads_smg", "Quickdraw"},
            {"stalker", "Stock"}, {"stalker_smg", "Stock"}, {"sf", "Select Fire"}, {"rf", "Rapid Fire"},
            {"swayreduc", "Ballistics CPU"},
        }};

        std::string AttachmentDisplayName(std::string_view name)
        {
            const auto named = std::ranges::find(ATTACHMENT_NAMES, name, &std::pair<std::string_view, std::string_view>::first);
            if (named != ATTACHMENT_NAMES.end())
                return std::string(named->second);
            std::string display(name);
            for (auto& c : display)
                c = c == '_' ? ' ' : c;
            if (!display.empty())
                display[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(display[0])));
            return display;
        }

        // The entries Draw takes for a gun on a tag of the body (models[0]) with its attachments: "model@tag", its
        // attachments' "model@tag^parent^x^y^z^pitch^yaw^roll" on it, and "!tag^model" for each of its tags hidden
        // Where a gun on the back sits on tag_stowed_back, as the game puts a player's: its variant's
        // stowedModelOffsets (forward, right, up) and stowedModelRotations (pitch, yaw, roll), WeaponVariantDef's
        // +0x1B8 and +0x1C4, put as they are into the DObjModel's offset and angles (0x5CABBA). Without them the gun
        // sat on the bone itself, sunk into the back.
        constexpr std::size_t VARIANT_STOWED_OFFSETS = 0x1B8, VARIANT_STOWED_ROTATIONS = 0x1C4;
        std::pair<glm::vec3, glm::vec3> StowedPlacement(const std::string& gun)
        {
            const auto info = weaponInfo.find(gun);
            if (info == weaponInfo.end() || !info->second.variant)
                return {};
            const auto offsets = reinterpret_cast<const float*>(info->second.variant + VARIANT_STOWED_OFFSETS);
            const auto rotations = reinterpret_cast<const float*>(info->second.variant + VARIANT_STOWED_ROTATIONS);
            return {glm::vec3(offsets[0], offsets[1], offsets[2]), glm::vec3(rotations[0], rotations[1], rotations[2])};
        }

        void AddWeapon(std::vector<std::string>& models, const std::string& gun, const std::vector<std::string>& chosen,
                       std::int32_t camo, const char* tag, bool withMagazine = true, glm::vec3 offset = {},
                       glm::vec3 angles = {})
        {
            const auto gunIndex = models.size();
            // (moved and turned from the body's bone, where the actor has it so)
            if (offset != glm::vec3(0.0f) || angles != glm::vec3(0.0f))
                models.push_back(std::format("{}@{}^0^{}^{}^{}^{}^{}^{}", gun, tag, offset.x, offset.y, offset.z, angles.x,
                                             angles.y, angles.z));
            else
                models.push_back(gun + "@" + tag);
            // (the camo's set of the gun's WeaponCamo, by the catalog's camo)
            const std::int32_t set =
                camo > 0 && static_cast<std::size_t>(camo) < camoSetIndex.size() ? camoSetIndex[camo] : -1;
            const auto info = weaponInfo.find(gun);
            if (info == weaponInfo.end())
                return;
            // (its camo on it, and on the parts of its attachments that have the gun's camo)
            if (set >= 0 && info->second.camo)
                models.push_back(std::format("~{}^{}^{}", reinterpret_cast<std::uintptr_t>(info->second.camo), set, gunIndex));
            // what's hidden: its variant's, with what its attachments hide too and less what they show
            std::set<std::uint16_t> base(info->second.hideTags.begin(), info->second.hideTags.end()), hidden = base,
                shown;
            bool withoutBase = false, withoutClip = false;
            for (const auto& name : chosen)
            {
                const auto attachment =
                    std::ranges::find(info->second.attachments, name, &WeaponAttachmentInfo::name);
                if (attachment == info->second.attachments.end())
                    continue;
                const auto unique = attachment->unique;
                withoutBase |= unique[UNIQUE_DISABLE_BASE_ATTACHMENT] != 0;
                withoutClip |= unique[UNIQUE_DISABLE_BASE_CLIP] != 0;
                const bool gunsCamo = *reinterpret_cast<const std::uint8_t* const*>(unique + UNIQUE_CAMO) == info->second.camo;
                const auto tags = ReadTags(unique + UNIQUE_HIDE_TAGS);
                const std::set<std::uint16_t> own(tags.begin(), tags.end());
                for (const auto t : own)
                    hidden.insert(t);
                for (const auto t : base)
                    if (!own.contains(t))
                        shown.insert(t);
                // its models, on the gun's tag_weapon (or the tag it names) where it says
                const auto modelTag = *reinterpret_cast<const char* const*>(unique + UNIQUE_WORLD_MODEL_TAG);
                const std::string on = modelTag && *modelTag ? modelTag : "tag_weapon";
                for (const auto [model, offsets, rotations] :
                     {std::tuple{UNIQUE_WORLD_MODEL, UNIQUE_OFFSETS, UNIQUE_ROTATIONS},
                      std::tuple{UNIQUE_WORLD_MODEL_ADDITIONAL, UNIQUE_ADD_OFFSETS, UNIQUE_ADD_ROTATIONS}})
                {
                    const auto xmodel = *reinterpret_cast<const std::uint8_t* const*>(unique + model);
                    const auto modelName = xmodel ? *reinterpret_cast<const char* const*>(xmodel) : nullptr;
                    if (!modelName)
                        continue;
                    const auto o = reinterpret_cast<const float*>(unique + offsets);
                    const auto r = reinterpret_cast<const float*>(unique + rotations);
                    models.push_back(std::format("{}@{}^{}^{}^{}^{}^{}^{}^{}", modelName, on, gunIndex, o[0], o[1], o[2],
                                                 r[0], r[1], r[2]));
                    if (set >= 0 && gunsCamo && info->second.camo)
                        models.push_back(std::format("~{}^{}^{}", reinterpret_cast<std::uintptr_t>(info->second.camo),
                                                     set, models.size() - 1));
                }
            }
            // its own models (a sniper's scope, unless an optic takes its place; its magazine, unless one does)
            for (const auto& part : info->second.parts)
            {
                if (part.clip ? withoutClip || !withMagazine : withoutBase)
                    continue;
                models.push_back(std::format("{}@{}^{}^{}^{}^{}^{}^{}^{}", part.model, part.tag, gunIndex, part.offsets[0],
                                             part.offsets[1], part.offsets[2], part.rotations[0], part.rotations[1],
                                             part.rotations[2]));
                if (set >= 0 && info->second.camo)
                    models.push_back(std::format("~{}^{}^{}", reinterpret_cast<std::uintptr_t>(info->second.camo), set,
                                                 models.size() - 1));
            }
            for (const auto t : hidden)
                if (!shown.contains(t))
                    models.push_back(std::format("!{}^{}", t, gunIndex));
        }

        // What puts an actor's left hand on its gun (LeftHand): the weapon file's grip for the gun and the attachments it
        // has on, and what the actor shows now (lying down, a reload or a clip with its Left hand off take the grip
        // away). None for a gun the game's files don't have.
        std::optional<LeftHand::Input> GripFor(const Types::Actor& actor, const ActorLogic::TreeWeights& shown)
        {
            const auto info = weaponInfo.find(actor.weapon);
            if (info == weaponInfo.end() || !Readable(info->second.variant, LeftHand::VARIANT_READ_SIZE) ||
                !Readable(info->second.def, LeftHand::WEAPDEF_READ_SIZE))
                return std::nullopt;
            std::vector<const std::uint8_t*> uniques;
            for (const auto& name : actor.attachments)
            {
                const auto attachment = std::ranges::find(info->second.attachments, name, &WeaponAttachmentInfo::name);
                if (attachment != info->second.attachments.end() && Readable(attachment->unique, LeftHand::UNIQUE_READ_SIZE))
                    uniques.push_back(attachment->unique);
            }
            LeftHand::Input input;
            input.weapon = LeftHand::ReadWeapon(info->second.variant, info->second.def, uniques);
            input.lying = ActorLogic::IsProneShown(shown);
            input.share = GripLogic::GetGripShare(shown);
            return input;
        }
    }  // namespace

    namespace
    {
        // a camo's name in the game's menus, by its images' or materials' name (those the game's files don't say
        // outright are by what they look like and the packs they came in)
        constexpr auto CAMO_NAMES = std::to_array<std::pair<std::string_view, std::string_view>>({
            {"devgru", "DEVGRU"}, {"atacs", "A-TACS AU"}, {"erdl", "ERDL"}, {"siberia", "Siberia"},
            {"choco", "Choco"}, {"tiger_blue", "Blue Tiger"}, {"bloodshot", "Bloodshot"},
            {"ghostex_delta6", "Ghostex: Delta 6"}, {"kryptek_typhon", "Kryptek: Typhon"}, {"blossom", "Cherry Blossom"},
            {"artofwar", "Art of War"}, {"ronin", "Ronin"}, {"skulls", "Skulls"}, {"bo2collectors", "CE Digital"},
            {"elite", "Elite Member"},
            {"sahara", "Sahara"}, {"urban_russia", "Urban Russia"}, {"flecktarn", "Flecktarn"}, {"flora", "Flora"},
            {"tiger_jungle", "Jungle Tiger"}, {"nevada", "Nevada"},
            // the personalization packs'
            {"viper", "Viper"}, {"mango", "Jungle Warfare"}, {"ukpunk", "UK Punk"}, {"benjamins", "Benjamins"},
            {"dayofdead", "Dia de Muertos"}, {"muertos", "Dia de Muertos"}, {"graffiti", "Graffiti"},
            {"kawaii", "Kawaii"}, {"partyrock", "Party Rock"}, {"zombies", "Zombies"}, {"comic", "Comics"},
            {"comic_col", "Comics"}, {"camo_comic_col", "Comics"}, {"camo_mtx3_aqua_pat", "Aqua"},
            {"camo_mtx3_breach_pat", "Breach"}, {"camo_mtx3_coyote_pat", "Coyote"}, {"camo_mtx3_zulu_pat", "Glam"},
            {"camo_mtx3_massacre_pat", "Rogue"}, {"camo_mtx4_octane_pat", "Octane"}, {"camo_mtx4_tiger_pat", "Beast"},
            {"camo_mtx4_wanted_pat", "Dead Man's Hand"}, {"roxann_col", "Roxann"}, {"roxann", "Roxann"},
            // those that are materials of their own
            {"gold", "Gold"}, {"carbon_fiber", "Carbon Fiber"}, {"diamond", "Diamond"}, {"ghost", "Ghosts"},
            {"bacon", "Bacon"}, {"armor", "Paladin"}, {"cybertron", "Cyborg"}, {"etching", "Pack-A-Punch"},
            {"dragon", "Dragon"}, {"toxic", "Weaponized 115"}, {"mystic", "Afterlife"},
        });

        // a camo that is left out of the lists ("3layer", by whatever case and separators its name has): it stays in
        // the catalog, in its place, so the places of the others don't move, but isn't offered
        bool CamoIsHidden(std::string_view name)
        {
            std::string plain;
            for (const auto c : name)
                if (c != '_' && c != ' ')
                    plain += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return plain.starts_with("3layer");
        }

        std::string CamoDisplayName(const std::string& name)
        {
            const auto named = std::ranges::find(CAMO_NAMES, name, &std::pair<std::string_view, std::string_view>::first);
            if (named != CAMO_NAMES.end())
                return std::string(named->second);
            std::string display = name;
            for (auto& c : display)
                c = c == '_' ? ' ' : c;
            if (!display.empty())
                display[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(display[0])));
            return display;
        }

        // a swatch's colour, near the camo's main one (for while the game hasn't loaded its image, which the swatch
        // shows when it has)
        std::uint32_t CamoColor(const std::string& display)
        {
            constexpr auto COLORS = std::to_array<std::pair<std::string_view, std::uint32_t>>({
                {"DEVGRU", 0x6B6B5A}, {"A-TACS", 0x9A8A6A}, {"ERDL", 0x5E6B3C}, {"Siberia", 0xC8CCD0},
                {"Choco", 0x8A6A44}, {"Blue Tiger", 0x2E4A7A}, {"Bloodshot", 0x8A1E1E}, {"Ghostex", 0x6E7266},
                {"Kryptek", 0x5A5F5A}, {"Tiger", 0x6A7A3A}, {"Nevada", 0xB49A6E}, {"Sahara", 0xC8A878},
                {"Urban", 0x7A7A80}, {"Flecktarn", 0x4E5A3A},
                // (those named after what they look like)
                {"Gold", 0xD4AF37}, {"Diamond", 0xA9E2F3}, {"Carbon Fiber", 0x2B2B2B}, {"Cherry Blossom", 0xE9A3BE},
                {"Flora", 0x5E7A3A}, {"Bacon", 0xC4573F}, {"Dragon", 0xA33030}, {"Weaponized 115", 0x6CCB3C},
                {"Aqua", 0x34C3C0}, {"Coyote", 0xA48350}, {"Octane", 0xE0742A}, {"Kawaii", 0xF4A3C8},
                {"Benjamins", 0x6E8E5E},
            });
            for (const auto& [name, color] : COLORS)
                if (display.find(name) != std::string::npos)
                    return color;
            return 0x7A7A7A;
        }

        // The guns actors hold: the world models of the weapons the game has loaded (t6_wpn_<kind>_<gun>_world, not
        // their attachments' or scopes' pieces), as a loadout catalog of weapons named by those models, without
        // attachments or camos
        std::shared_ptr<const Types::LoadoutCatalog> MakeWeaponCatalog(const std::set<std::string>& models)
        {
            struct Kind
            {
                std::string_view prefix, category;
                bool primary;
                bool inSlot = true;  // else it is neither a primary nor a secondary (see LoadoutCatalog::Weapon)
            };
            constexpr std::array<Kind, 9> KINDS{{
                {"ar_", "Assault Rifles", true},
                {"smg_", "SMGs", true},
                {"lmg_", "LMGs", true},
                {"sniper_", "Sniper Rifles", true},
                {"shotty_", "Shotguns", true},
                {"pistol_", "Pistols", false},
                {"launch_", "Launchers", false},
                {"knife_", "Specials", false, false},
                {"", "Specials", false},
            }};
            // (of the specials, those a player takes as their secondary: the others, an axe or a killstreak's gun, are
            // equipment, not changed by a rule for Any secondary)
            constexpr std::array<std::string_view, 3> SECONDARY_SPECIALS{"ballistic_knife", "crossbow", "shield_carry"};
            constexpr std::array<std::pair<std::string_view, std::string_view>, 52> NAMES{{
                {"ar_an94", "AN-94"}, {"ar_hk416", "M27"}, {"ar_sa58", "FAL OSW"}, {"ar_saritch", "SMR"},
                {"ar_scarh", "SCAR-H"}, {"ar_sig556", "SWAT-556"}, {"ar_type95", "Type 25"}, {"ar_x95l", "MTAR"},
                {"ar_xm8", "M8A1"}, {"ar_galil", "Galil"}, {"ar_m16", "M16"}, {"ar_fal", "FAL"}, {"ar_peacekeeper", "Peacekeeper"},
                {"smg_chicom", "Chicom CQB"}, {"smg_mp7", "MP7"}, {"smg_msmc", "MSMC"}, {"smg_pdw57", "PDW-57"},
                {"smg_scorpion", "Skorpion EVO"}, {"smg_vector", "Vector K10"}, {"smg_ak74u", "AK-74u"},
                {"lmg_hamr", "HAMR"}, {"lmg_lsat", "LSAT"}, {"lmg_mk48", "Mk 48"}, {"lmg_type95", "QBB LSW"},
                {"lmg_hk21", "HK21"}, {"sniper_ballista", "Ballista"}, {"sniper_dsr50", "DSR 50"},
                {"sniper_svu", "SVU-AS"}, {"sniper_xpr50", "XPR-50"}, {"sniper_as50", "AS50"},
                {"shotty_870mcs", "R870 MCS"}, {"shotty_ksg", "KSG"}, {"shotty_saiga", "S12"},
                {"shotty_srm1216", "M1216"}, {"pistol_b2023r", "B23R"}, {"pistol_fiveseven", "Five-seven"},
                {"pistol_fnp45", "Tac-45"}, {"pistol_judge", "Executioner"}, {"pistol_kard", "KAP-40"},
                {"launch_fhj18", "FHJ-18 AA"}, {"launch_m32", "War Machine"}, {"launch_smaw", "SMAW"},
                {"launch_usrpg", "RPG"}, {"knife_base", "Knife"}, {"ballistic_knife", "Ballistic Knife"},
                {"crossbow", "Crossbow"}, {"minigun", "Death Machine"}, {"shield_carry", "Assault Shield"},
                {"hatchet", "Combat Axe"}, {"tablet", "Tablet"}, {"pda", "PDA"}, {"uav_radio", "Radio"},
            }};
            auto catalog = std::make_shared<Types::LoadoutCatalog>();
            for (const auto& model : models)
            {
                std::string_view name(model);
                if (!name.starts_with("t6_wpn_") || !name.ends_with("_world"))
                    continue;
                const auto gun = name.substr(7, name.size() - 7 - 6);
                // (not the pieces: scopes, grips, blades; nor what's thrown or placed)
                if (gun.find("_scope") != std::string_view::npos || gun.find("_grip") != std::string_view::npos ||
                    gun.find("_blade") != std::string_view::npos || gun.starts_with("grenade_") ||
                    gun.find("mine") != std::string_view::npos || gun == "c4" || gun == "claymore" ||
                    gun == "bouncing_betty" || gun == "tac_insert" || gun.starts_with("trophy") ||
                    gun.starts_with("motion_sensor") || gun.starts_with("turret") || gun == "briefcase_bomb" ||
                    gun == "shield_pickup" || gun == "shield_stow")
                    continue;
                const auto kind = std::ranges::find_if(KINDS, [&](const Kind& k) { return gun.starts_with(k.prefix); });
                const auto named = std::ranges::find(NAMES, gun, &std::pair<std::string_view, std::string_view>::first);
                std::string display;
                if (named != NAMES.end())
                    display = named->second;
                else
                {
                    // (one of a DLC's: its name as the model has it, upper case)
                    const auto start = kind->prefix.empty() ? std::size_t{0} : kind->prefix.size();
                    for (const auto c : gun.substr(start))
                        display += c == '_' ? ' ' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                }
                catalog->weapons.push_back(
                    {.name = model,
                     .displayName = display,
                     .category = std::string(kind->category),
                     .primary = kind->primary,
                     .inSlot = kind->inSlot && (!kind->prefix.empty() || std::ranges::find(SECONDARY_SPECIALS, gun) !=
                                                                             SECONDARY_SPECIALS.end())});
                catalog->variants.push_back({.name = model, .weapon = model});
                // (its attachments, one or two at a time, not two on the same place of the gun)
                const auto info = weaponInfo.find(model);
                if (info == weaponInfo.end())
                    continue;
                const auto& attachments = info->second.attachments;
                for (std::size_t a = 0; a < attachments.size(); ++a)
                {
                    if (std::ranges::none_of(catalog->attachments,
                                             [&](const auto& known) { return known.name == attachments[a].name; }))
                        catalog->attachments.push_back(
                            {.name = attachments[a].name, .displayName = AttachmentDisplayName(attachments[a].name)});
                    catalog->variants.push_back(
                        {.name = model + "+" + attachments[a].name, .weapon = model, .attachments = {attachments[a].name}});
                    for (std::size_t b = a + 1; b < attachments.size(); ++b)
                    {
                        if (attachments[a].point == attachments[b].point && attachments[a].point != 0)
                            continue;
                        std::vector<std::string> pair{attachments[a].name, attachments[b].name};
                        std::ranges::sort(pair);
                        catalog->variants.push_back(
                            {.name = model + "+" + pair[0] + "+" + pair[1], .weapon = model, .attachments = pair});
                    }
                }
            }
            // the camos: the sets of a gun's WeaponCamo (every gun's have them in the same order), by their solid
            // image's name (t6_camo_<name>_solid), those without images left out; camo 0 none
            camoSetIndex = {-1};
            camoGameNumber = {0};
            catalog->camos.push_back({.displayName = "None", .color = 0x5A5A5A});
            if (const auto first = std::ranges::find_if(weaponInfo, [](const auto& entry) { return entry.second.camo; });
                first != weaponInfo.end())
            {
                const auto camo = first->second.camo;
                const auto sets = *reinterpret_cast<const std::uint8_t* const*>(camo + CAMO_SETS);
                const auto count = *reinterpret_cast<const std::uint32_t*>(camo + CAMO_SET_COUNT);
                // its sets of materials: each by its first camo material's name (mc/mtl_weapon_camo_<name>), with
                // that material's picture for the swatch
                struct MaterialSet
                {
                    std::string key;
                    void* const* texture = nullptr;
                    bool taken = false;
                };
                std::vector<MaterialSet> materialSets;
                {
                    const auto all = *reinterpret_cast<const std::uint8_t* const*>(camo + CAMO_MATERIALS);
                    const auto sum = *reinterpret_cast<const std::uint32_t*>(camo + CAMO_MATERIAL_COUNT);
                    for (std::uint32_t m = 0; all && m < sum && m < 64; ++m)
                    {
                        MaterialSet made;
                        const auto materials = *reinterpret_cast<const std::uint8_t* const*>(
                            all + m * CAMO_MATERIAL_SET_SIZE + 4);
                        if (*reinterpret_cast<const std::uint32_t*>(all + m * CAMO_MATERIAL_SET_SIZE) > 0 && materials &&
                            *reinterpret_cast<const std::uint16_t*>(materials + 2) > 0)
                        {
                            const auto to = *reinterpret_cast<const std::uint8_t* const* const*>(materials + 8);
                            const auto material = to ? to[0] : nullptr;
                            const auto name = material ? *reinterpret_cast<const char* const*>(material) : nullptr;
                            if (name)
                            {
                                made.key = name;
                                if (const auto at = made.key.find("camo_"); at != std::string::npos)
                                    made.key.erase(0, at + 5);
                                made.texture = ColorMapOf(material);
                            }
                        }
                        // (kept in its place, named or not: a set's number is its place)
                        materialSets.push_back(std::move(made));
                        if (materialSets.back().key.empty())
                            materialSets.back().taken = true;
                    }
                }
                for (std::uint32_t set = 0; sets && set < count && set < 64; ++set)
                {
                    const auto solid = *reinterpret_cast<const std::uint8_t* const*>(sets + set * CAMO_SET_SIZE);
                    const auto pattern = *reinterpret_cast<const std::uint8_t* const*>(sets + set * CAMO_SET_SIZE + 4);
                    const auto named = pattern ? pattern : solid;
                    const auto imageName = named ? *reinterpret_cast<const char* const*>(named + IMAGE_NAME) : nullptr;
                    if (!imageName)
                        continue;
                    std::string display(imageName);
                    for (const auto part : {"t6_camo_", "_pattern", "_solid"})
                        if (const auto at = display.find(part); at != std::string::npos)
                            display.erase(at, std::string_view(part).size());
                    const bool hidden = CamoIsHidden(display);
                    display = CamoDisplayName(display);
                    // (one whose images the game has none of, only their names, is a camo of materials under
                    // another name: Day of the Dead's is "muertos")
                    std::int32_t index = static_cast<std::int32_t>(set);
                    auto texture = reinterpret_cast<void* const*>(named);
                    if (const auto texturePointer = *reinterpret_cast<const void* const*>(named);
                        !IsDrawableTexture(texturePointer))
                    {
                        std::string key(imageName);
                        for (const auto part : {"t6_camo_", "_pattern", "_solid"})
                            if (const auto at = key.find(part); at != std::string::npos)
                                key.erase(at, std::string_view(part).size());
                        if (key == "dayofdead")
                            key = "muertos";
                        for (std::size_t m = 0; m < materialSets.size(); ++m)
                            if (!materialSets[m].taken && materialSets[m].key == key)
                            {
                                materialSets[m].taken = true;
                                index = CAMO_MATERIAL_SET + static_cast<std::int32_t>(m);
                                texture = materialSets[m].texture;
                                LOG_DEBUG("T6: the camo {} is the camo materials {} ({})", display, m, key);
                                break;
                            }
                    }
                    camoSetIndex.push_back(index);
                    camoGameNumber.push_back(static_cast<std::int32_t>(set));
                    // (GfxImage's texture at +0, streamed: null until the game loads it)
                    catalog->camos.push_back(
                        {.displayName = display, .color = CamoColor(display), .texture = texture, .hidden = hidden});
                }
                // (and the camos that are materials of their own, after them: gold, diamond and the rest)
                for (std::size_t m = 0; m < materialSets.size(); ++m)
                {
                    // (and not the one the game's menus never offered)
                    if (materialSets[m].taken || materialSets[m].key == "zmb_dlc2")
                        continue;
                    const auto display = CamoDisplayName(materialSets[m].key);
                    camoSetIndex.push_back(CAMO_MATERIAL_SET + static_cast<std::int32_t>(m));
                    camoGameNumber.push_back(-1);
                    catalog->camos.push_back({.displayName = display,
                                              .color = CamoColor(display),
                                              .texture = materialSets[m].texture,
                                              .hidden = CamoIsHidden(materialSets[m].key)});
                }
            }
            // by category in the kinds' order, then by name
            const auto order = [&](const Types::LoadoutCatalog::Weapon& weapon) {
                return std::ranges::find(KINDS, weapon.category, [](const Kind& k) { return std::string(k.category); }) -
                       KINDS.begin();
            };
            std::ranges::sort(catalog->weapons, [&](const auto& a, const auto& b) {
                return std::pair(order(a), a.displayName) < std::pair(order(b), b.displayName);
            });
            camoNumbersFromGame = false;
            ApplyCamoNumbers(*catalog);
            return catalog;
        }
    }  // namespace

    // ---- The film's players' guns -----------------------------------------------------------------------------------
    //
    // A player is drawn from its entity's state, which each snapshot of the film brings: the weapon (its number, and
    // up to three attachments by their places in the gun's list) and the render options (the camo). As a snapshot
    // goes to the game (CG_SetNextSnap), each player's are changed to what the Players page's loadout gives them
    // (Components::Loadouts::ResolveWeapon, by the catalog's names: the gun's world model, +attachment...), so the
    // game builds the player with that gun as it would any other.
    //
    // The player the camera follows (the first person view) isn't one of the snapshot's entities: the game builds its
    // entity from the snapshot's player state (ps, at +0x10), and the gun in its hands from the state's weapon, with
    // the camo of that weapon's entry in the state's held weapons. So the state is changed as it goes in, and kept
    // changed (the game reads it from its snapshots every frame): what the film had is remembered beside it, to work
    // the state out again when the choices change. Every frame the same is done to what the game has already
    // (CG_SetNextSnap doesn't run while the film waits, nor for the first snapshot of a film), so a change of the
    // choices shows at once: the states of its two snapshots, its own player state (cg + 0x480A8), and the entities
    // the game made from them.
    namespace
    {
        constexpr std::uintptr_t SNAPSHOT_ENTITY_COUNT = 0x2A18, SNAPSHOT_ENTITIES = 0x2A24, ENTITY_STATE_SIZE = 0xF8;
        // (a state's fields, as entityState_s has them: the player's primary and stowed guns in its union at +0x54, the
        // camo of the stowed one a byte at +0x75, the render options at +0x8C, the type at +0xD8 and the gun in hand
        // at +0xE4; a snapshot holds at most 512 of them)
        constexpr std::uintptr_t STATE_PRIMARY_WEAPON = 0x60, STATE_STOWED_WEAPON = 0x64, STATE_STOWED_CAMO = 0x75,
                                 STATE_RENDER_OPTIONS = 0x8C, STATE_TYPE = 0xD8, STATE_WEAPON = 0xE4;
        constexpr std::int32_t MAX_SNAPSHOT_ENTITIES = 512;
        constexpr std::int16_t ENTITY_TYPE_PLAYER = 1;
        // (the camo number's bits, as the client reads them: the low seven of the render options or of the byte of the
        // stowed gun's, 0x481090)
        constexpr std::uint32_t CAMO_BITS = 0x7F;
        // (a snapshot's player state, 0x2A08 bytes: the client it is of, the weapon in hand, the one the entity shows
        // when that is an alternate mode of a gun (under barrel), the one on the back, and the 15 held weapons of 0x1C
        // bytes: the weapon, then its render options, the camo among them)
        constexpr std::uintptr_t SNAPSHOT_PLAYER_STATE = 0x10;
        constexpr std::size_t PLAYER_STATE_SIZE = 0x2A08;
        constexpr std::uintptr_t PS_CLIENT_NUM = 0x1A0, PS_WEAPON = 0x1B8, PS_PRIMARY_WEAPON = 0x1C0,
                                 PS_STOWED_WEAPON = 0x1C4, PS_HELD_WEAPONS = 0x248;
        constexpr std::size_t HELD_WEAPON_SIZE = 0x1C, MAX_HELD_WEAPONS = 15;
        // (the client game's: its current and next snapshots, and the player state it draws the view from)
        constexpr std::uintptr_t CG_SNAPSHOT = 0x24, CG_NEXT_SNAPSHOT = 0x28, CG_PLAYER_STATE = 0x480A8;

        // the guns by their numbers, read again when the guns are (weaponInfo's size, the table's first gun and the
        // catalog)
        struct GunNumbers
        {
            std::array<std::string, 256> modelOf;                     // a number's gun, by its world model
            std::map<std::string, std::uint32_t, std::less<>> numberOf;  // a gun's own number (its multiplayer variant)
            std::size_t guns = 0;
            const void* first = nullptr;
            const void* catalog = nullptr;
        };
        GunNumbers gunNumbers;

        // a weapon variant's own name (dsr50_mp), null when it can't be read
        const char* VariantNameOf(const std::uint8_t* variant)
        {
            const auto name = *reinterpret_cast<const char* const*>(variant);
            return name && !IsBadReadPtr(name, 1) ? name : nullptr;
        }

        void ReadGunNumbers()
        {
            const auto table = reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().bgWeaponVariantDefs());
            const auto first = table && !IsBadReadPtr(table, 256 * sizeof(void*)) ? table[1] : nullptr;
            const auto catalog = Components::Loadouts::GetCatalog();
            if (gunNumbers.guns == weaponInfo.size() && gunNumbers.first == first && gunNumbers.catalog == catalog.get())
                return;
            gunNumbers = {};
            gunNumbers.guns = weaponInfo.size();
            gunNumbers.first = first;
            gunNumbers.catalog = catalog.get();
            if (!first)
                return;
            // (the rank of the variant a gun with no attachments has its number from: its own before its modes')
            std::map<std::string, int, std::less<>> ranks;
            std::vector<std::string> listing;
            for (std::uint32_t number = 1; number < 256; ++number)
            {
                const auto variant = table[number];
                if (!variant || IsBadReadPtr(variant, VARIANT_UNIQUES + sizeof(void*)))
                    continue;
                const auto variantName = VariantNameOf(variant);
                const auto def = *reinterpret_cast<const std::uint8_t* const*>(variant + VARIANT_WEAPDEF);
                if (!def || IsBadReadPtr(def, WEAPDEF_WORLD_MODEL + sizeof(void*)))
                    continue;
                const auto worldModels = *reinterpret_cast<const std::uint8_t* const* const*>(def + WEAPDEF_WORLD_MODEL);
                const auto worldModel = worldModels && !IsBadReadPtr(worldModels, sizeof(void*)) ? worldModels[0] : nullptr;
                const auto modelName =
                    worldModel && !IsBadReadPtr(worldModel, sizeof(void*)) ? *reinterpret_cast<const char* const*>(worldModel)
                                                                          : nullptr;
                if (!modelName || IsBadReadPtr(modelName, 1))
                {
                    listing.push_back(std::format("{}={} (no model)", number, variantName ? variantName : "?"));
                    continue;
                }
                const auto info = weaponInfo.find(std::string_view(modelName));
                // (a gun with no attachments is one of the catalog's all the same, by its model: a pistol, a launcher)
                const bool known = info != weaponInfo.end() || (catalog && catalog->FindWeapon(modelName));
                listing.push_back(std::format("{}={} ({}{})", number, variantName ? variantName : "?", modelName,
                                              known ? "" : ", not a gun of the catalog's"));
                if (!known)
                    continue;
                gunNumbers.modelOf[number] = modelName;
                if (info != weaponInfo.end())
                {
                    // (the variant the gun's attachments were read from is the gun's own)
                    if (info->second.variant == variant || !gunNumbers.numberOf.contains(modelName))
                        gunNumbers.numberOf[modelName] = number;
                    continue;
                }
                const int rank = VariantRank(variantName ? variantName : "");
                if (const auto at = ranks.find(modelName); at == ranks.end() || rank < at->second)
                {
                    ranks[modelName] = rank;
                    gunNumbers.numberOf[modelName] = number;
                }
            }
            LOG_DEBUG("T6: {} of the game's weapon numbers are guns of the catalog's ({} guns, {} with attachments)",
                      std::ranges::count_if(gunNumbers.modelOf, [](const std::string& m) { return !m.empty(); }),
                      gunNumbers.numberOf.size(), weaponInfo.size());
            // (all of them, ten to a line, to tell which are which)
            for (std::size_t from = 0; from < listing.size(); from += 10)
            {
                std::string line;
                for (std::size_t i = from; i < listing.size() && i < from + 10; ++i)
                    line += (line.empty() ? "" : "; ") + listing[i];
                LOG_DEBUG("T6: weapon numbers {}", line);
            }
        }

        // what a weapon and camo of a player's turn into, kept until the choices change
        struct ChangedGun
        {
            std::uint32_t weapon = 0;
            std::uint32_t camo = 0;
            bool changed = false;
        };
        std::map<std::tuple<std::int32_t, std::uint32_t, std::uint32_t>, ChangedGun> changedGuns;
        std::uint32_t changedGunsGeneration = 0;
        std::size_t changedGunsOf = 0;
        // (how many lines the log has had of the snapshots and the frames' changes since the guns were last worked out)
        int snapshotsLogged = 0, reappliedLogged = 0;

        ChangedGun ChangeGun(std::int32_t client, std::uint32_t weapon, std::uint32_t camo)
        {
            namespace Loadouts = Components::Loadouts;
            ChangedGun result{weapon, camo, false};
            const auto& model = gunNumbers.modelOf[weapon & 0xFF];
            // (a gun the game gives attachments to has them in its info; one without has none to name)
            const auto info = model.empty() ? weaponInfo.end() : weaponInfo.find(model);
            const auto catalog = Loadouts::GetCatalog();
            if (model.empty() || !catalog)
                return result;
            // (the game's camo numbers, when its table wasn't read into its object as the catalog was made)
            ApplyCamoNumbers(*catalog);
            // (its name as the catalog has it: the gun, then its attachments' names in order)
            std::vector<std::string> names;
            if (info != weaponInfo.end())
                for (const auto shift : {8, 14, 20})
                    if (const auto type = (weapon >> shift) & 0x3F)
                        if (const auto attachment =
                                std::ranges::find(info->second.attachments, type, &WeaponAttachmentInfo::type);
                            attachment != info->second.attachments.end())
                            names.push_back(attachment->name);
            std::ranges::sort(names);
            std::string variant = model;
            for (const auto& name : names)
                variant += "+" + name;
            if (!catalog->FindVariant(variant))
                variant = model;
            // (the catalog's camo of the game's: the one with its number)
            std::int32_t catalogCamo = 0;
            for (std::size_t i = 1; i < camoGameNumber.size(); ++i)
                if (camoGameNumber[i] == static_cast<std::int32_t>(camo))
                    catalogCamo = static_cast<std::int32_t>(i);
            const auto resolved = Loadouts::ResolveWeapon(client, variant, catalogCamo);
            if (!resolved)
                return result;
            // (the gun and its attachments back into a Weapon's bits)
            std::vector<std::string> parts;
            for (std::size_t from = 0; from <= resolved->variant.size();)
            {
                auto plus = resolved->variant.find('+', from);
                if (plus == std::string::npos)
                    plus = resolved->variant.size();
                parts.push_back(resolved->variant.substr(from, plus - from));
                from = plus + 1;
            }
            const auto number = parts.empty() ? gunNumbers.numberOf.end() : gunNumbers.numberOf.find(parts.front());
            const auto gun = parts.empty() ? weaponInfo.end() : weaponInfo.find(parts.front());
            if (number == gunNumbers.numberOf.end())
            {
                // (a gun of the catalog's the game has no number for: its weapon files aren't in this film)
                LOG_DEBUG("T6: player {}'s {} would be {}, which the game has no number for", client, variant,
                          parts.empty() ? "?" : parts.front());
                return result;
            }
            // (the attachments by their places in the gun's list, lowest first, as the game names a gun's)
            std::vector<std::uint32_t> types;
            for (std::size_t i = 1; gun != weaponInfo.end() && i < parts.size(); ++i)
                if (const auto attachment = std::ranges::find(gun->second.attachments, parts[i], &WeaponAttachmentInfo::name);
                    attachment != gun->second.attachments.end())
                    types.push_back(attachment->type & 0x3F);
            std::ranges::sort(types);
            std::uint32_t changed = (weapon & 0xFC000000u) | number->second;
            int shift = 8;
            for (std::size_t i = 0; i < types.size() && shift <= 20; ++i, shift += 6)
                changed |= types[i] << shift;
            // (the camo of the rule, by its number: none for a camo that isn't one, and one of materials only, which a
            // number can't say, keeps the player's)
            std::uint32_t changedCamo = camo;
            if (resolved->camo != catalogCamo)
            {
                if (resolved->camo <= 0)
                    changedCamo = 0;
                else if (static_cast<std::size_t>(resolved->camo) < camoGameNumber.size() &&
                         camoGameNumber[resolved->camo] >= 0)
                    changedCamo = static_cast<std::uint32_t>(camoGameNumber[resolved->camo]);
            }
            result = {changed, changedCamo & CAMO_BITS, changed != weapon || (changedCamo & CAMO_BITS) != camo};
            if (result.changed)
                LOG_DEBUG("T6: player {}'s {} (weapon {:#x}, camo {}) is {} (weapon {:#x}, camo {})", client, variant,
                          weapon, camo, resolved->variant, result.weapon, result.camo);
            return result;
        }

        // The guns of an entity's state (a player's), as one value to compare and put back
        struct StateGuns
        {
            std::uint32_t primary = 0, weapon = 0, stowed = 0, options = 0;
            std::uint8_t stowedCamo = 0;
            bool operator==(const StateGuns&) const = default;
        };

        StateGuns ReadStateGuns(const std::uint8_t* state)
        {
            return {*reinterpret_cast<const std::uint32_t*>(state + STATE_PRIMARY_WEAPON),
                    *reinterpret_cast<const std::uint32_t*>(state + STATE_WEAPON),
                    *reinterpret_cast<const std::uint32_t*>(state + STATE_STOWED_WEAPON),
                    *reinterpret_cast<const std::uint32_t*>(state + STATE_RENDER_OPTIONS),
                    *(state + STATE_STOWED_CAMO)};
        }

        void WriteStateGuns(std::uint8_t* state, const StateGuns& guns)
        {
            *reinterpret_cast<std::uint32_t*>(state + STATE_PRIMARY_WEAPON) = guns.primary;
            *reinterpret_cast<std::uint32_t*>(state + STATE_WEAPON) = guns.weapon;
            *reinterpret_cast<std::uint32_t*>(state + STATE_STOWED_WEAPON) = guns.stowed;
            *reinterpret_cast<std::uint32_t*>(state + STATE_RENDER_OPTIONS) = guns.options;
            *(state + STATE_STOWED_CAMO) = guns.stowedCamo;
        }

        // What a player's state held before it was changed, put back once the game has copied the state into its
        // entity (the snapshot is the game's, and what is in it stays the film's own)
        struct ChangedState
        {
            std::uint8_t* state;
            StateGuns before;
        };
        std::vector<ChangedState> changedStates;

        // the guns a state has, as the log says them once: by the gun they are, by the number the game has
        std::string DescribeGun(std::uint32_t weapon)
        {
            const auto& model = gunNumbers.modelOf[weapon & 0xFF];
            return model.empty() ? std::format("not a gun of the catalog's (number {})", weapon & 0xFF) : model;
        }

        const ChangedGun& ChangedGunOf(std::int32_t client, std::uint32_t weapon, std::uint32_t camo)
        {
            const auto key = std::tuple(client, weapon, camo);
            auto known = changedGuns.find(key);
            if (known == changedGuns.end())
            {
                known = changedGuns.emplace(key, ChangeGun(client, weapon, camo)).first;
                LOG_DEBUG("T6: player {} has {:#010x} (camo {}): {}{}", client, weapon, camo, DescribeGun(weapon),
                          known->second.changed ? ", changed" : ", kept");
            }
            return known->second;
        }

        // the gun in hand (with the camo of the render options) and the gun on the back (with its own) of an entity's
        // state, as the loadout has them
        StateGuns ChangeStateGuns(std::int32_t client, StateGuns guns)
        {
            if ((guns.weapon & 0xFF) != 0)
                if (const auto& held = ChangedGunOf(client, guns.weapon, guns.options & CAMO_BITS); held.changed)
                {
                    if (guns.primary == guns.weapon)
                        guns.primary = held.weapon;
                    guns.weapon = held.weapon;
                    guns.options = (guns.options & ~CAMO_BITS) | held.camo;
                }
            if ((guns.stowed & 0xFF) != 0)
                if (const auto& worn = ChangedGunOf(client, guns.stowed, guns.stowedCamo & CAMO_BITS); worn.changed)
                {
                    guns.stowed = worn.weapon;
                    guns.stowedCamo = static_cast<std::uint8_t>((guns.stowedCamo & ~CAMO_BITS) | worn.camo);
                }
            return guns;
        }

        // The weapons of a player state: the one in hand, the one the entity shows when that is an alternate mode,
        // the one on the back, and the held ones with the render options each has
        struct HeldGun
        {
            std::uint32_t weapon = 0, options = 0;
            bool operator==(const HeldGun&) const = default;
        };
        struct PlayerStateGuns
        {
            std::uint32_t weapon = 0, primary = 0, stowed = 0;
            std::array<HeldGun, MAX_HELD_WEAPONS> held{};
            bool operator==(const PlayerStateGuns&) const = default;
        };

        std::uint32_t ReadWord(const std::uint8_t* at)
        {
            return *reinterpret_cast<const std::uint32_t*>(at);
        }

        PlayerStateGuns ReadPlayerStateGuns(const std::uint8_t* ps)
        {
            PlayerStateGuns guns;
            guns.weapon = ReadWord(ps + PS_WEAPON);
            guns.primary = ReadWord(ps + PS_PRIMARY_WEAPON);
            guns.stowed = ReadWord(ps + PS_STOWED_WEAPON);
            for (std::size_t i = 0; i < MAX_HELD_WEAPONS; ++i)
                guns.held[i] = {ReadWord(ps + PS_HELD_WEAPONS + i * HELD_WEAPON_SIZE),
                                ReadWord(ps + PS_HELD_WEAPONS + i * HELD_WEAPON_SIZE + 4)};
            return guns;
        }

        void WritePlayerStateGuns(std::uint8_t* ps, const PlayerStateGuns& guns)
        {
            *reinterpret_cast<std::uint32_t*>(ps + PS_WEAPON) = guns.weapon;
            *reinterpret_cast<std::uint32_t*>(ps + PS_PRIMARY_WEAPON) = guns.primary;
            *reinterpret_cast<std::uint32_t*>(ps + PS_STOWED_WEAPON) = guns.stowed;
            for (std::size_t i = 0; i < MAX_HELD_WEAPONS; ++i)
            {
                *reinterpret_cast<std::uint32_t*>(ps + PS_HELD_WEAPONS + i * HELD_WEAPON_SIZE) = guns.held[i].weapon;
                *reinterpret_cast<std::uint32_t*>(ps + PS_HELD_WEAPONS + i * HELD_WEAPON_SIZE + 4) = guns.held[i].options;
            }
        }

        // Each held weapon is changed as a gun in hand is, with the camo of its own entry; the weapons the state names
        // (in hand, the one the entity shows, on the back) are the entries they were, as the game looks them up by
        // their value
        PlayerStateGuns ChangePlayerStateGuns(std::int32_t client, const PlayerStateGuns& film)
        {
            auto guns = film;
            for (auto& entry : guns.held)
            {
                if ((entry.weapon & 0xFF) == 0)
                    continue;
                if (const auto& changed = ChangedGunOf(client, entry.weapon, entry.options & CAMO_BITS); changed.changed)
                {
                    entry.weapon = changed.weapon;
                    entry.options = (entry.options & ~CAMO_BITS) | changed.camo;
                }
            }
            const auto follow = [&](std::uint32_t weapon)
            {
                if ((weapon & 0xFF) != 0)
                    for (std::size_t i = 0; i < film.held.size(); ++i)
                        if (film.held[i].weapon == weapon)
                            return guns.held[i].weapon;
                return weapon;
            };
            guns.weapon = follow(film.weapon);
            guns.primary = follow(film.primary);
            guns.stowed = follow(film.stowed);
            return guns;
        }

        // A player state the game has, with what the film had in it before this changed it, and what it was changed
        // to: when it still holds that, the choices may have changed since and it is worked out again from the film's
        struct SwappedPlayerState
        {
            PlayerStateGuns film, applied;
        };
        std::map<const std::uint8_t*, SwappedPlayerState> swappedPlayerStates;

        // what the choices and the game's guns were when the guns were last worked out, and what the log said since
        void UpdateChangedGuns()
        {
            ReadGunNumbers();
            const auto generation = Components::Loadouts::GetGeneration();
            if (changedGunsGeneration == generation && changedGunsOf == gunNumbers.guns)
                return;
            changedGuns.clear();
            changedGunsGeneration = generation;
            changedGunsOf = gunNumbers.guns;
            snapshotsLogged = 0;
            reappliedLogged = 0;
        }

        // Changes a player state's guns to the loadout's. A state the game has just filled (fresh) holds the film's;
        // one it has had since holds what this changed, unless the game filled it again
        const SwappedPlayerState* ApplyToPlayerState(std::uint8_t* ps, bool fresh)
        {
            if (IsBadWritePtr(ps, PLAYER_STATE_SIZE))
                return nullptr;
            const auto current = ReadPlayerStateGuns(ps);
            const auto known = swappedPlayerStates.find(ps);
            const auto film =
                !fresh && known != swappedPlayerStates.end() && known->second.applied == current ? known->second.film : current;
            const auto client = static_cast<std::int32_t>(ReadWord(ps + PS_CLIENT_NUM));
            const auto applied = ChangePlayerStateGuns(client, film);
            if (applied != current)
                WritePlayerStateGuns(ps, applied);
            auto& swapped = swappedPlayerStates[ps];
            swapped = {film, applied};
            return &swapped;
        }

        // What a state of an entity has of the guns, with the wanted ones in the places they change: the three guns and
        // the camo of the gun shown and of the one on the back. The rest of the state's options stays what the game
        // has in it.
        StateGuns WithGunsOf(StateGuns state, const StateGuns& wanted)
        {
            state.primary = wanted.primary;
            state.weapon = wanted.weapon;
            state.stowed = wanted.stowed;
            state.options = (state.options & ~CAMO_BITS) | (wanted.options & CAMO_BITS);
            state.stowedCamo = static_cast<std::uint8_t>((state.stowedCamo & ~CAMO_BITS) | (wanted.stowedCamo & CAMO_BITS));
            return state;
        }

        // The guns the game makes of a player state for its entity (BG_PlayerStateToEntityState): the gun in hand and
        // on the back, the one shown (the state's weapon, or its other one while that is an alternate mode, which the
        // entity's own two being apart says), the camo of the one shown and of the one on the back, each of its entry
        // in the held weapons
        StateGuns StateGunsOfPlayerState(const PlayerStateGuns& guns, const StateGuns& state)
        {
            const auto camoOf = [&](std::uint32_t weapon)
            {
                if ((weapon & 0xFF) != 0)
                    for (const auto& held : guns.held)
                        if (held.weapon == weapon)
                            return held.options & CAMO_BITS;
                return std::uint32_t{0};
            };
            StateGuns wanted = state;
            wanted.weapon = guns.weapon;
            wanted.primary = state.primary != state.weapon ? guns.primary : guns.weapon;
            wanted.stowed = guns.stowed;
            wanted.options = camoOf(wanted.primary);
            wanted.stowedCamo = static_cast<std::uint8_t>(camoOf(guns.stowed));
            return WithGunsOf(state, wanted);
        }

        std::uint8_t* GetCg()
        {
            const auto pointer = GetGameAddresses().cgViewPointer();
            return pointer ? *reinterpret_cast<std::uint8_t* const*>(pointer) : nullptr;
        }

        std::uint8_t* ReadPointer(const std::uint8_t* at)
        {
            return *reinterpret_cast<std::uint8_t* const*>(at);
        }

        void __cdecl CG_SetNextSnap_Hook(int localClientNum, std::uint8_t* snapshot)
        {
            changedStates.clear();
            if (snapshot && !IsBadWritePtr(snapshot + SNAPSHOT_ENTITY_COUNT, sizeof(std::int32_t)))
            {
                UpdateChangedGuns();
                const auto count = *reinterpret_cast<const std::int32_t*>(snapshot + SNAPSHOT_ENTITY_COUNT);
                // (the log says what the first snapshots after the choices changed hold, for what a film shows)
                if (snapshotsLogged < 2)
                {
                    ++snapshotsLogged;
                    std::int32_t players = 0;
                    for (std::int32_t i = 0; i < count && i < MAX_SNAPSHOT_ENTITIES; ++i)
                        players += *reinterpret_cast<const std::int16_t*>(snapshot + SNAPSHOT_ENTITIES +
                                                                         i * ENTITY_STATE_SIZE + STATE_TYPE) ==
                                   ENTITY_TYPE_PLAYER;
                    LOG_DEBUG("T6: the players' guns: a snapshot of {} entities, {} of them players and the followed "
                              "client {}, {} guns known",
                              count, players, ReadWord(snapshot + SNAPSHOT_PLAYER_STATE + PS_CLIENT_NUM),
                              gunNumbers.numberOf.size());
                }
                if (!gunNumbers.numberOf.empty())
                {
                    for (std::int32_t i = 0; i < count && i < MAX_SNAPSHOT_ENTITIES; ++i)
                    {
                        const auto state = snapshot + SNAPSHOT_ENTITIES + i * ENTITY_STATE_SIZE;
                        if (*reinterpret_cast<const std::int16_t*>(state + STATE_TYPE) != ENTITY_TYPE_PLAYER)
                            continue;
                        const auto before = ReadStateGuns(state);
                        const auto after = ChangeStateGuns(static_cast<std::int32_t>(ReadWord(state)), before);
                        if (after != before)
                        {
                            WriteStateGuns(state, after);
                            changedStates.push_back({state, before});
                        }
                    }
                    // (the player the camera follows: its state stays changed, as the game reads it again)
                    ApplyToPlayerState(snapshot + SNAPSHOT_PLAYER_STATE, true);
                }
            }
            CG_SetNextSnap_Trampoline(localClientNum, snapshot);
            // (the game has the states in its entities now)
            for (const auto& changed : changedStates)
                WriteStateGuns(changed.state, changed.before);
            changedStates.clear();
        }

        // Every frame, the guns of what the game has already: its two snapshots' player states, the player state it
        // draws from, and the entities it made of the snapshots' players (the film's own states are in the snapshots,
        // so these are worked out from them). Nothing is written where it is already as the choices have it.
        void ReapplyPlayersGuns()
        {
            if (!playersGunsHooked || Mod::GetGameInterface()->GetGameState() != Types::GameState::InDemo)
                return;
            const auto cg = GetCg();
            if (!cg || IsBadReadPtr(cg + CG_PLAYER_STATE, 4))
                return;
            UpdateChangedGuns();
            if (gunNumbers.numberOf.empty())
                return;
            const auto snap = ReadPointer(cg + CG_SNAPSHOT);
            const auto next = ReadPointer(cg + CG_NEXT_SNAPSHOT);
            // (the entities are the newest snapshot's: the one the game made them from)
            const auto newest = next ? next : snap;
            if (!newest)
                return;
            if (!GetEntity(0))
                return;

            std::int32_t written = 0;
            const SwappedPlayerState* followed = nullptr;
            std::optional<std::int32_t> followedClient;
            const std::array<std::uint8_t*, 2> snapshots{snap, next != snap ? next : nullptr};
            for (const auto snapshot : snapshots)
            {
                if (!snapshot)
                    continue;
                const auto ps = snapshot + SNAPSHOT_PLAYER_STATE;
                if (IsBadWritePtr(ps, PLAYER_STATE_SIZE))
                    continue;
                const auto before = ReadPlayerStateGuns(ps);
                const auto swapped = ApplyToPlayerState(ps, false);
                if (swapped && swapped->applied != before)
                    ++written;
                if (snapshot == newest)
                {
                    followed = swapped;
                    followedClient = static_cast<std::int32_t>(ReadWord(ps + PS_CLIENT_NUM));
                }
            }
            if (followed)
            {
                // (the state the view is drawn from is a copy of a snapshot's each frame, made before this: it is
                // written only when it holds the guns of neither)
                const auto ps = cg + CG_PLAYER_STATE;
                const auto held = IsBadWritePtr(ps, PLAYER_STATE_SIZE) ? std::nullopt : std::optional(ReadPlayerStateGuns(ps));
                const auto of = [&](const std::uint8_t* snapshot)
                {
                    const auto known = snapshot ? swappedPlayerStates.find(snapshot + SNAPSHOT_PLAYER_STATE)
                                                : swappedPlayerStates.end();
                    return known != swappedPlayerStates.end() ? std::optional(known->second.applied) : std::nullopt;
                };
                if (held && held != of(snap) && held != of(next))
                {
                    WritePlayerStateGuns(ps, followed->applied);
                    ++written;
                }
            }
            // (the guns of the states the game no longer has are forgotten)
            std::erase_if(swappedPlayerStates,
                          [&](const auto& entry)
                          {
                              return (!snap || entry.first != snap + SNAPSHOT_PLAYER_STATE) &&
                                     (!next || entry.first != next + SNAPSHOT_PLAYER_STATE);
                          });

            const auto count = IsBadReadPtr(newest + SNAPSHOT_ENTITY_COUNT, 4) ? 0 : ReadWord(newest + SNAPSHOT_ENTITY_COUNT);
            for (std::uint32_t i = 0; i < count && i < static_cast<std::uint32_t>(MAX_SNAPSHOT_ENTITIES); ++i)
            {
                const auto state = newest + SNAPSHOT_ENTITIES + i * ENTITY_STATE_SIZE;
                if (IsBadReadPtr(state, ENTITY_STATE_SIZE) ||
                    *reinterpret_cast<const std::int16_t*>(state + STATE_TYPE) != ENTITY_TYPE_PLAYER)
                    continue;
                const auto number = ReadWord(state);
                if (number >= static_cast<std::uint32_t>(Structures::MAX_CLIENT_ENTITIES) ||
                    (followedClient && number == static_cast<std::uint32_t>(*followedClient)))
                    continue;
                const auto centity = GetEntity(static_cast<std::int32_t>(number));
                const auto entity = centity ? reinterpret_cast<std::uint8_t*>(&centity->nextState) : nullptr;
                if (!entity || IsBadWritePtr(entity, ENTITY_STATE_SIZE) || ReadWord(entity) != number)
                    continue;
                const auto held = ReadStateGuns(entity);
                if (const auto after =
                        WithGunsOf(held, ChangeStateGuns(static_cast<std::int32_t>(number), ReadStateGuns(state)));
                    after != held)
                {
                    WriteStateGuns(entity, after);
                    ++written;
                }
            }
            if (const auto centity = followed && followedClient ? GetEntity(*followedClient) : nullptr)
            {
                const auto entity = reinterpret_cast<std::uint8_t*>(&centity->nextState);
                if (!IsBadWritePtr(entity, ENTITY_STATE_SIZE) && ReadWord(entity) == static_cast<std::uint32_t>(*followedClient))
                {
                    const auto before = ReadStateGuns(entity);
                    if (const auto after = StateGunsOfPlayerState(followed->applied, before); after != before)
                    {
                        WriteStateGuns(entity, after);
                        ++written;
                    }
                }
            }
            if (written > 0 && reappliedLogged < 6)
            {
                ++reappliedLogged;
                LOG_DEBUG("T6: the players' guns: {} of the game's states changed this frame (the followed client {})",
                          written, followedClient.value_or(-1));
            }
        }
    }  // namespace

    namespace
    {
    std::size_t CountAssets()
    {
        std::size_t count = 0;
        ForEachAsset([&](const XAssetEntry&) { ++count; });
        return count;
    }

    namespace
    {
        // What of the killstreaks and dogs the game has loaded, once a film: their models (and which of the tags
        // Black Ops' killstreaks are posed and lit by they have), effects and animations, by the names they go by, for
        // giving Black Ops 2's their own wheels, guns and effects
        void LogKillstreakAssets(const std::set<std::string>& names,
                                 const decltype(modelPointers)& pointers)
        {
            static std::set<std::string> logged;
            const auto matches = [](std::string_view name, std::span<const char* const> parts) {
                return std::ranges::any_of(parts,
                                           [&](const char* part) { return name.find(part) != std::string_view::npos; });
            };
            constexpr std::array MODEL_PARTS{"drone", "turret", "supply_drop", "shepherd", "rcxd", "rcbomb", "ai_tank",
                                             "killstreak", "veh_t6"};
            constexpr std::array FX_PARTS{"rcbomb", "rc_car", "rcxd", "drone", "turret", "supply", "sentry", "microwave",
                                          "ai_tank", "agr", "killstreak", "dog", "guardian", "carepackage", "care_package",
                                          "heli", "vtol", "a10", "f38", "fa38", "jet", "plane", "uav", "afterburner",
                                          "exhaust", "contrail", "rotor", "pegasus", "overwatch", "qr_", "warthog",
                                          "lodestar", "straferun", "vehicle/light", "vehicle/props", "geotrail",
                                          "muzzleflashes/fx_heavy", "muzzleflashes/fx_muz_lg", "chopper", "osprey"};
            constexpr std::array ANIM_PARTS{"shepherd", "dog", "drone", "turret", "tank", "rcxd", "rcbomb", "sentry",
                                            "supply", "crate", "microwave", "guardian", "veh_"};
            constexpr std::array TAGS{
                "tag_origin",        "tag_body",          "tag_turret",          "tag_barrel",        "tag_flash",
                "tag_aim",           "tag_aim_pitch",     "tag_spin",            "tag_player",        "tag_driver",
                "tag_gunner",        "tag_fx",            "tag_light",           "tag_rotor",         "tag_rotor_fl",
                "tag_rotor_fr",      "tag_rotor_rl",      "tag_rotor_rr",        "tag_wheel_front_left",
                "tag_wheel_front_right", "tag_wheel_back_left", "tag_wheel_back_right", "left_wheel_01_jnt",
                "left_wheel_02_jnt", "right_wheel_01_jnt", "right_wheel_02_jnt", "tag_flash_gunner1", "tag_rocket1",
                "tag_rocket2",       "tag_missile_left",  "tag_missile_right",   "tag_turret_pitch",  "tag_turret_yaw",
                "tag_barrel_spin",   "tag_lid",           "tag_cargo",           "tag_engine_left",   "tag_engine_right",
                "tag_headlight_left", "tag_headlight_right", "tag_light_front",  "tag_light_back",    "tag_treads_left",
                "tag_treads_right",  "tag_antenna",       "tag_camera",          "tag_dish",          "tag_ads"};
            typedef std::uint32_t(__cdecl * SL_FindString_t)(const char* text);
            const auto SL_FindString = reinterpret_cast<SL_FindString_t>(GetGameAddresses().SL_FindString());
            for (const auto& name : names)
            {
                if (!matches(name, MODEL_PARTS) || !logged.insert("model " + name).second)
                    continue;
                std::string has;
                if (const auto found = pointers.find(name); found != pointers.end())
                {
                    const auto model = found->second;
                    const auto boneNames = *reinterpret_cast<const std::uint16_t* const*>(model + 8);
                    const auto count = CountBones(model);
                    for (const auto tag : TAGS)
                    {
                        const auto id = static_cast<std::uint16_t>(SL_FindString(tag) & 0xFFFF);
                        if (id && boneNames && std::find(boneNames, boneNames + count, id) != boneNames + count)
                            has += std::format(" {}", tag);
                    }
                    has = std::format("{} bones;{}", count, has.empty() ? " none of the tags" : has);
                    // (every bone by name, of the killstreaks', from the script strings' text)
                    const auto buffer = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().scrStrings());
                    if (buffer && boneNames && name.starts_with("veh_t6_") && name.find("dead") == std::string::npos &&
                        name.find("civ_") == std::string::npos)
                    {
                        std::string all;
                        for (std::uint32_t b = 0; b < count; ++b)
                        {
                            const auto text = reinterpret_cast<const char*>(buffer + 24u * boneNames[b] + 4);
                            if (!IsBadReadPtr(text, 1))
                                all += std::format(" {}", std::string_view(text, strnlen(text, 64)));
                        }
                        LOG_INFO("T6: killstreak model {} bones:{}", name, all);
                    }
                }
                LOG_INFO("T6: killstreak model {}: {}", name, has);
            }
            ForEachAsset([&](const XAssetEntry& entry) {
                const bool fx = entry.type == ASSET_TYPE_FX, anim = entry.type == ASSET_TYPE_XANIMPARTS;
                if (!fx && !anim)
                    return;
                const auto name = GetAssetName(entry);
                if (!name || !*name || *name == ',' || !matches(name, fx ? std::span<const char* const>(FX_PARTS)
                                                                         : std::span<const char* const>(ANIM_PARTS)))
                    return;
                if (logged.insert(std::format("{} {}", fx ? "fx" : "anim", name)).second)
                    LOG_INFO("T6: killstreak {} {}", fx ? "effect" : "animation", name);
            });
            // (the killstreaks' weapons, and the effect each flashes and the sound it fires)
            constexpr std::array WEAPON_PARTS{"turret", "drone", "heli", "chopper", "qr", "tank", "straferun", "guard",
                                              "gunner", "killstreak", "warthog", "a10", "vtol", "pegasus", "cobra",
                                              "missile", "remote", "planemortar", "rcbomb", "minigun"};
            for (const auto& [name, def] : weaponDefs)
            {
                if (!matches(name, WEAPON_PARTS) || !logged.insert("weapon " + name).second)
                    continue;
                const auto flash = *reinterpret_cast<const std::uint8_t* const*>(def + WEAPDEF_WORLD_FLASH);
                const auto flashName = flash ? *reinterpret_cast<const char* const*>(flash) : nullptr;
                const auto sound = *reinterpret_cast<const char* const*>(def + WEAPDEF_FIRE_SOUND);
                LOG_INFO("T6: killstreak weapon {}: flash {}, sound {}", name, flashName ? flashName : "none",
                         sound && *sound ? sound : "none");
            }
        }

        // The notetracks of the game's own animations, which the actors' catalog leaves out (only the reload profiles
        // read them, through GetAnimationNotetracks), by name; under notetrackMutex
        std::mutex notetrackMutex;
        std::map<std::string, std::vector<Types::ActorNotetrack>, std::less<>> animationNotetracks;

        // a script string's text (SL_ConvertToString); none for 0
        const char* ScriptStringText(std::uint16_t value)
        {
            typedef const char*(__cdecl * SL_ConvertToString_t)(unsigned int value);
            return value ? reinterpret_cast<SL_ConvertToString_t>(GetGameAddresses().SL_ConvertToString())(value)
                         : nullptr;
        }

        // an animation's notetracks as the game has them: XAnimParts' notifyCount at +0x22 and notify at +0x60, 8
        // bytes each (the name's script string, then the time from 0 to 1 at +4), sorted by time
        std::vector<Types::ActorNotetrack> ReadNotetracks(const std::uint8_t* parts)
        {
            std::vector<Types::ActorNotetrack> notetracks;
            const auto count = *(parts + 0x22);
            const auto notify = *reinterpret_cast<const std::uint8_t* const*>(parts + 0x60);
            if (!count || !notify)
                return notetracks;
            for (std::size_t i = 0; i < count; ++i)
            {
                const auto name = ScriptStringText(*reinterpret_cast<const std::uint16_t*>(notify + i * 8));
                const auto time = *reinterpret_cast<const float*>(notify + i * 8 + 4);
                if (name && *name && std::isfinite(time))
                    notetracks.push_back({name, std::clamp(time, 0.0f, 1.0f)});
            }
            std::ranges::stable_sort(notetracks, {}, &Types::ActorNotetrack::time);
            return notetracks;
        }
    }  // namespace

    void BuildCatalog()
    {
        const auto started = std::chrono::steady_clock::now();
        wchar_t catalogLogging[2]{};
        const bool dumpAssets =
            GetEnvironmentVariableW(L"T6IRIS_LOG_ASSET_CATALOG", catalogLogging, std::size(catalogLogging)) == 1 &&
            catalogLogging[0] == L'1';
        std::unique_lock lock(catalogMutex);
        auto catalog = std::make_shared<Types::ActorCatalog>();
        catalog->listsOnlyLoaded = true;
        // (the campaign's animations are the animation pack's alone: what a clip of one says when it isn't there)
        {
            std::error_code error;
            if (!std::filesystem::is_regular_file(PackFile(ANIMATION_PACKS[0].file), error))
                catalog->animationStoreError =
                    std::format("{} isn't in the Black Ops II folder's Plugins\\T6iris\\packs (the release's Plugins "
                                "folder has it)",
                                ANIMATION_PACKS[0].file);
        }
        // (no packs offered in BO2 for now: More characters... and its messages left out, as no pack loads in a film)
        // (nothing of the zones while one loads)
        if (!loadingPack.empty())
        {
            Components::Actors::SetCatalog(std::move(catalog));
            return;
        }
        std::optional<std::uint8_t> mapZone;
        std::vector<std::string> clipMapNames;
        ForEachAsset([&](const XAssetEntry& entry) {
            if (entry.type != ASSET_TYPE_CLIPMAP_MP)
                return;
            if (!mapZone)
                mapZone = entry.zoneIndex;
            if (const auto name = entry.header ? GetAssetName(entry) : nullptr; name && *name)
                clipMapNames.emplace_back(name);
        });
        // the map the film is on (its name, "mp_hijacked"): as its clipmap is called, else as the game's mapname says
        std::string currentMap, mapNameDvar;
        for (const auto& name : clipMapNames)
            if (const auto map = MapCharacters::FindMapIn(name))
            {
                currentMap = map->ref;
                break;
            }
        if (const auto dvar = Functions::FindDvar("mapname");
            dvar && dvar->type == Structures::DVAR_TYPE_STRING && dvar->current.string &&
            !IsBadReadPtr(dvar->current.string, 1))
        {
            mapNameDvar = dvar->current.string;
            if (currentMap.empty())
                if (const auto map = MapCharacters::FindMapIn(mapNameDvar))
                    currentMap = map->ref;
        }
        std::set<std::string> names, mapNames;
        std::map<std::string, std::uint32_t> bonesOf;
        modelPointers.clear();
        decodedPoses.clear();
        animationMasks.clear();
        ForEachAsset([&](const XAssetEntry& entry) {
            if (entry.type != ASSET_TYPE_XMODEL)
                return;
            const auto name = GetAssetName(entry);
            // (a model with too many bones for a DObj can't be one; ',' starts the names of the defaults' copies)
            if (!name || !*name || *name == ',' || CountBones(entry.header) > MAX_DOBJ_BONES)
                return;
            names.emplace(name);
            bonesOf[name] = CountBones(entry.header);
            modelPointers[name] = static_cast<const std::uint8_t*>(entry.header);
            if (mapZone && entry.zoneIndex == *mapZone)
                mapNames.emplace(name);
        });
        // (what the game has loaded itself, before the pack's models join them: those are the "original" ones)
        const std::set<std::string, std::less<>> gameNames(names.begin(), names.end());
        // (the campaign's people built from their pack: models of the game as any other from here)
        for (const auto& built : CampaignModels::GetAll())
        {
            // (a model the game has loaded itself stays the game's own)
            if (names.contains(built.name))
                continue;
            names.emplace(built.name);
            bonesOf[built.name] = built.bones;
            modelPointers[built.name] = built.xmodel;
        }
        catalog->props.assign(names.begin(), names.end());
        {
            std::unique_lock lock(meshModelsMutex);
            meshModels.clear();
            for (const auto& [name, pointer] : modelPointers)
                meshModels.emplace(name, pointer);
        }
        // the effects, for actors' events
        effectDefs.clear();
        impactEffects.clear();
        footstepEffects.clear();
        ForEachAsset([&](const XAssetEntry& entry) {
            if (entry.type != ASSET_TYPE_FX)
                return;
            if (const auto name = GetAssetName(entry); name && *name && *name != ',')
                effectDefs.emplace(name, entry.header);
        });
        for (const auto& [name, def] : effectDefs)
        {
            catalog->effects.push_back(name);
            // how it plays by itself, for the scene's effects: FxEffectDef's looping life (ms, 0x7FFFFFFF till it is
            // stopped) at +0x14, and how many of its elements loop and play once, the u16s at +0x8 and +0xA
            const auto bytes = static_cast<const std::uint8_t*>(def);
            catalog->effectLooks[name] = ReadEffectLook(bytes);
            catalog->effectInfo[name] = {
                static_cast<std::uint32_t>(std::max(*reinterpret_cast<const std::int32_t*>(bytes + 0x14), 0)),
                static_cast<std::uint32_t>(std::max<std::int16_t>(*reinterpret_cast<const std::int16_t*>(bytes + 0x8), 0)),
                static_cast<std::uint32_t>(std::max<std::int16_t>(*reinterpret_cast<const std::int16_t*>(bytes + 0xA), 0))};
        }
        ReadFootstepEffects();
        ReadWeapons();
        Components::Loadouts::SetCatalog(MakeWeaponCatalog(names));
        // the characters' models, and a character of each body (a full body on its own, a body with a head of the
        // same set: the names before "_body" or "_fb" alike)
        for (const auto& name : names)
            if (IsCharacterModel(name))
                catalog->models.push_back({.name = name, .kind = Classify(name), .source = "Multiplayer",
                                           .bones = bonesOf[name]});
        const auto setOf = [](std::string_view name) {
            for (const auto marker : {"_body", "_fb", "_head"})
                if (const auto at = name.find(marker); at != std::string_view::npos)
                    return std::string(name.substr(0, at));
            return std::string(name);
        };
        const auto makeCharacter = [&](const Types::ActorCatalog::Model& model) {
            using Kind = Types::ActorCatalog::ModelKind;
            Types::Character character{.id = "map/" + model.name, .name = model.name, .body = model.name};
            if (model.kind == Kind::Body)
            {
                const auto set = setOf(model.name);
                const auto head = std::ranges::find_if(catalog->models, [&](const auto& other) {
                    return other.kind == Kind::Head && setOf(other.name) == set;
                });
                const auto anyHead = std::ranges::find(catalog->models, Kind::Head, &Types::ActorCatalog::Model::kind);
                if (head != catalog->models.end())
                    character.head = head->name;
                else if (anyHead != catalog->models.end())
                    character.head = anyHead->name;
            }
            character.bodies = {character.body};
            if (!character.head.empty())
                character.heads = {character.head};
            return character;
        };
        // The characters by their maps (MapCharacters::Arrange): the film's map's own first, those the game has loaded
        // itself tagged original, then the other maps', which the game hasn't loaded unless it shares their factions
        // (the pack's models, built a few seconds into a film)
        std::vector<Types::Character> ofMap, ofOthers, ofKillstreaks, ofDogs;
        {
            using Kind = Types::ActorCatalog::ModelKind;
            std::vector<std::string> bodies;
            for (const auto& model : catalog->models)
                if (model.kind == Kind::Body || model.kind == Kind::FullBody)
                    bodies.push_back(model.name);
            const auto arranged = MapCharacters::Arrange(
                bodies, [&](std::string_view model) { return gameNames.contains(model); }, currentMap);
            std::size_t originals = 0, own = 0;
            for (const auto& entry : arranged.entries)
            {
                const auto model = catalog->FindModel(entry.model);
                if (!model)
                    continue;
                auto character = makeCharacter(*model);
                character.id = entry.id;
                character.name = entry.name;
                character.level = entry.level;
                character.original = entry.original;
                character.note = entry.original   ? "The game's own model, loaded in this film"
                                 : entry.campaign ? "A campaign model, built from T6iris-campaign-models.bin "
                                                    "(Preferences: Campaign characters)"
                                 : entry.zombie   ? "A zombies model, built from T6iris-zombie-models.bin "
                                                    "(Preferences: Zombie characters)"
                                 : entry.civilian ? "A civilian model, built from T6iris-civilian-models.bin or "
                                                    "T6iris-civilian-models-2.bin (Preferences: Civilian characters)"
                                                  : "Built from T6iris-mp-characters.bin (Preferences: More multiplayer "
                                                    "characters)";
                if (entry.zombie)
                    character.note += "\nA zombie of the " + entry.zombieMap + " map" +
                                      (entry.look.empty() ? std::string() : ": " + entry.look);
                if (entry.civilian)
                    character.note += "\nA campaign civilian, " + entry.civilianPlace +
                                      (entry.look.empty() ? std::string() : ": " + entry.look);
                if (!entry.also.empty())
                    character.note += "\nThe " + entry.also + " mission has it too";
                if (entry.multiTeam)
                    character.note += "\nOf a faction that isn't one of this map's two: its models come with a "
                                      "multi-team match";
                if (entry.level.empty())
                {
                    ++own;
                    originals += entry.original;
                }
                (entry.level.empty() ? ofMap : ofOthers).push_back(std::move(character));
            }
            for (const auto& map : arranged.maps)
                catalog->levels.push_back({.name = map.ref, .displayName = map.name, .group = map.sides});
            catalog->mapName = arranged.mapName;
            LOG_INFO("T6: characters by map: the film is on {} (clipmap {}; mapname \"{}\"): {} of its own, {} of them the "
                     "game's, {} on {} other maps",
                     currentMap.empty() ? "an unknown map" : currentMap,
                     clipMapNames.empty() ? std::string("none") : clipMapNames.front(), mapNameDvar, own, originals,
                     ofOthers.size(), arranged.maps.size());
        }
        // the killstreaks and dogs it has loaded: their models, and a character of each (its looks its bodies)
        {
            using Kind = Types::ActorCatalog::ModelKind;
            const auto addModel = [&](const std::string& name) {
                if (!catalog->FindModel(name))
                    catalog->models.push_back(
                        {.name = name, .kind = Kind::Body, .source = "Multiplayer", .bones = bonesOf[name]});
            };
            for (const auto& info : Components::KillstreakLogic::GetAll())
            {
                if (!names.contains(std::string(info.models.front())))
                    continue;
                Types::Character character;
                character.id = "map/" + std::string(info.models.front());
                character.name = std::string(info.name);
                character.kind = Types::Character::Kind::Killstreak;
                character.body = std::string(info.models.front());
                for (const auto model : info.models)
                    if (names.contains(std::string(model)))
                    {
                        addModel(std::string(model));
                        character.bodies.emplace_back(model);
                    }
                ofKillstreaks.push_back(std::move(character));
            }
            for (const auto dog : Components::CharacterLogic::MAP_DOGS)
            {
                if (!names.contains(std::string(dog)))
                    continue;
                addModel(std::string(dog));
                Types::Character character;
                character.id = "map/" + std::string(dog);
                character.name = dog.ends_with("_black") ? "German shepherd (black vest)" : "German shepherd";
                character.kind = Types::Character::Kind::Dog;
                character.body = std::string(dog);
                character.bodies = {character.body};
                character.original = true;
                ofDogs.push_back(std::move(character));
            }
            if (dumpAssets)
                LogKillstreakAssets(names, modelPointers);
        }
        // (the map's own people and dogs under one heading, the killstreaks, then the other maps': the picker
        // starts a heading wherever the section changes)
        for (auto* list : {&ofMap, &ofDogs, &ofKillstreaks, &ofOthers})
            for (auto& character : *list)
                catalog->characters.push_back(std::move(character));
        catalog->mapProps.assign(mapNames.begin(), mapNames.end());

        // the animations: how long, whether they loop, and what they're for by their names (the players' pb_ of the
        // whole body, pt_ of the torso; faces; dogs')
        animationParts.clear();
        std::size_t streamedLeftOut = 0;
        std::map<std::string, std::vector<Types::ActorNotetrack>, std::less<>> notetracks;
        ForEachAsset([&](const XAssetEntry& entry) {
            if (entry.type != ASSET_TYPE_XANIMPARTS)
                return;
            const auto name = GetAssetName(entry);
            if (!name || !*name || *name == ',')
                return;
            const auto parts = static_cast<const std::uint8_t*>(entry.header);
            // (a pose of a frame or none, as the mounted guns' aims: the game only blends those into its own, and on
            // their own they do nothing)
            if (GetDuration(parts) < 0.05f)
                return;
            // (nor the mounted guns' gunners', which only the game's turrets blend into theirs; of the additive ones,
            // asset type 1 at +0x23, only the players' upper body pt_ ones, their guns' firing, reloading, raising and
            // putting away, which add to what the legs show under an additive node (see CreateAnimations))
            if (std::string_view(name).find("gunner") != std::string_view::npos ||
                (*(parts + 0x23) == 1 && !std::string_view(name).starts_with("pt_")))
                return;
            // (nor asset type 0's: the vehicles' riders' and the zipline's, 80 frames of placeholder each)
            if (*(parts + 0x23) == 0)
                return;
            // (nor the first person arms' vm_ ones, nor the zombies')
            {
                std::string lower(name);
                std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (lower.starts_with("vm_") || lower.starts_with("viewmodel") || lower.find("zombie") != std::string::npos ||
                    lower.starts_with("zm_") || lower.find("_zm_") != std::string::npos)
                    return;
            }
            // (nor one streamed from the disk that isn't in memory, as the campaign's long scenes: its streams'
            // pointers, from +0x44, empty with streamedFileSize at +0x14)
            const auto streamed = *reinterpret_cast<const std::uint32_t*>(parts + 0x14);
            const auto dataShort = *reinterpret_cast<const void* const*>(parts + 0x48);
            const auto randomShort = *reinterpret_cast<const void* const*>(parts + 0x50);
            if (streamed != 0 && !dataShort && !randomShort)
            {
                ++streamedLeftOut;
                return;
            }
            if (!animationParts.emplace(name, parts).second)
                return;
            const std::string_view view(name);
            auto kind = Types::AnimationKind::Other;
            auto family = Types::AnimationFamily::Other;
            if (view.find("face") != std::string_view::npos || view.starts_with("pf_"))
                kind = Types::AnimationKind::Face, family = Types::AnimationFamily::Human;
            else if (view.starts_with("pb_"))
                kind = Types::AnimationKind::FullBody, family = Types::AnimationFamily::MpPlayer;
            else if (view.starts_with("pt_"))
                kind = Types::AnimationKind::Torso, family = Types::AnimationFamily::MpPlayer;
            else if (view.find("dog") != std::string_view::npos || view.starts_with("german_shepherd"))
                kind = Types::AnimationKind::FullBody, family = Types::AnimationFamily::Dog;
            else if (view.starts_with("ai_") || view.starts_with("zombie") || view.starts_with("ch_"))
                kind = Types::AnimationKind::FullBody, family = Types::AnimationFamily::SpHuman;
            // (the players' faces, pf_*, are listed as faces, which the Actors tab plays over the actors' faces; only
            // people's and the dogs' (multiplayer's german_shepherd_*) besides: not other faces, props' or vehicles')
            const bool playersFace = view.starts_with("pf_");
            if (!playersFace && family != Types::AnimationFamily::MpPlayer &&
                family != Types::AnimationFamily::SpHuman && family != Types::AnimationFamily::Dog)
                return;
            if (playersFace)
            {
                catalog->animations.push_back({.name = name,
                                               .duration = GetDuration(parts),
                                               .loop = *(parts + PARTS_LOOP) != 0,
                                               .kind = Types::AnimationKind::Face,
                                               .family = Types::AnimationFamily::Human});
                return;
            }
            if (auto read = ReadNotetracks(parts); !read.empty())
                notetracks.emplace(name, std::move(read));
            catalog->animations.push_back({.name = name,
                                           .duration = GetDuration(parts),
                                           .loop = *(parts + PARTS_LOOP) != 0,
                                           .kind = kind,
                                           .family = family});
        });
        // the campaign's, from the animation pack (those the game has loaded itself as they are)
        ReadPackedAnimations();
        NamePackedAnimations();
        // (the packs' files kept open for the passes over the animations' data below, which read one by one)
        const PackFilesOpen packsOpen;
        for (const auto& packed : packedAnimations)
        {
            if (!animationParts.emplace(packed.name, packed.parts).second)
                continue;
            const char* source = ANIMATION_PACKS[packed.pack].source;
            catalog->animations.push_back({.name = packed.name,
                                           .duration = GetDuration(packed.parts),
                                           .loop = *(packed.parts + PARTS_LOOP) != 0,
                                           .kind = Types::AnimationKind::FullBody,
                                           .family = Types::AnimationFamily::SpHuman,
                                           .source = source ? source : ""});
        }
        std::ranges::sort(catalog->animations, {}, &Types::ActorCatalog::Animation::name);
        {
            std::lock_guard notetrackLock(notetrackMutex);
            animationNotetracks = std::move(notetracks);
        }
        LOG_INFO("T6: {} animations left out as streamed and not in memory", streamedLeftOut);
        // (those a person can't play, tried on a character's body: left out of the browser)
        {
            const auto reference = std::ranges::find_if(catalog->models, [](const auto& model) {
                return model.kind == Types::ActorCatalog::ModelKind::FullBody ||
                       model.kind == Types::ActorCatalog::ModelKind::Body;
            });
            const auto pointer = reference != catalog->models.end() ? modelPointers.find(reference->name)
                                                                     : modelPointers.end();
            const auto body = pointer != modelPointers.end() ? ViewModel(pointer->second) : std::nullopt;
            if (body)
            {
                std::map<std::string, std::string_view> unusable;
                std::size_t tried = 0;
                for (const auto& animation : catalog->animations)
                {
                    if (animation.family != Types::AnimationFamily::MpPlayer &&
                        animation.family != Types::AnimationFamily::SpHuman)
                        continue;
                    ++tried;
                    // (an upper body pt_ one poses only the upper body: the legs are the clips' under it)
                    if (IsUpperBodyLayer(animation.name))
                        continue;
                    if (const auto why = WhyUnusable(animationParts.at(animation.name), *body))
                        unusable.emplace(animation.name, *why);
                }
                // (most of them failing would be the check's fault, not theirs: then all are kept)
                if (unusable.size() * 2 > tried)
                    LOG_WARN("T6: {} of {} animations looked unplayable on {}, so none are left out", unusable.size(),
                             tried, reference->name);
                else
                {
                    for (const auto& [name, why] : unusable)
                    {
                        if (dumpAssets)
                            LOG_DEBUG("T6: animation {} left out: {}", name, why);
                        animationParts.erase(name);
                    }
                    std::erase_if(catalog->animations,
                                  [&](const auto& animation) { return unusable.contains(animation.name); });
                    LOG_INFO("T6: {} of {} animations left out as ones a person can't play (tried on {})",
                             unusable.size(), tried, reference->name);
                }
            }
            else
                LOG_WARN("T6: no character's body to try the animations on");
        }
        // (how far each of the people's moves in a play, measured in trees of 48 at a time)
        {
            std::vector<std::string> batch;
            std::size_t measured = 0;
            for (const auto& animation : catalog->animations)
            {
                if (animation.family != Types::AnimationFamily::MpPlayer &&
                    animation.family != Types::AnimationFamily::SpHuman && animation.family != Types::AnimationFamily::Dog)
                    continue;
                if (Components::Actors::GetAnimationMotion(animation.name))
                    continue;
                batch.push_back(animation.name);
                if (batch.size() == MAX_ANIMATIONS)
                {
                    MeasureMotions(batch);
                    measured += batch.size();
                    batch.clear();
                }
            }
            MeasureMotions(batch);
            measured += batch.size();
            if (const auto run = Components::Actors::GetAnimationMotion("pb_combatrun_forward_loop"))
                LOG_INFO("T6: measured how {} animations move; pb_combatrun_forward_loop {:.1f} forward, {:.1f} left",
                         measured, run->x, run->y);
            else
                LOG_INFO("T6: measured how {} animations move", measured);
        }
        LogAnimationData("catalog built");
        LOG_INFO("T6: catalog built in {:.0f} ms: {} models loaded for props, {} of them the map's (zone {}); {} character "
                 "models, {} characters (listed by map: a model is one for each map that has it), {} animations",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(),
                 catalog->props.size(), catalog->mapProps.size(), mapZone ? std::to_string(*mapZone) : "not found",
                 catalog->models.size(), catalog->characters.size(), catalog->animations.size());
        if (dumpAssets)
        {
            // Each diagnostic line is flushed to disk. Only dump the full inventory when explicitly requested.
            for (const auto& animation : catalog->animations)
                if (animation.family == Types::AnimationFamily::MpPlayer ||
                    animation.family == Types::AnimationFamily::SpHuman)
                    LOG_DEBUG("T6: animation {} ({:.2f} s{}, type {})", animation.name, animation.duration,
                              animation.loop ? ", loops" : "",
                              *(animationParts.at(animation.name) + PARTS_ASSET_TYPE));
            for (const auto& model : catalog->models)
                LOG_DEBUG("T6: character model {} ({} bones)", model.name, model.bones);
        }
        Components::Actors::SetCatalog(std::move(catalog));
    }
    }  // namespace

    namespace
    {
        // Actors' events as the timeline plays past them (a jump, or more than a second at once, plays none): a shot's
        // muzzle flash, sound and casing from its gun (an attachment's own, as a suppressor's), and a hit's or an
        // effect's effect on a bone; effects by name, from the game's FX assets (33)
        constexpr std::uint32_t MAX_EVENT_STEP = 1000;
        constexpr auto DEFAULT_HIT_EFFECT = "impacts/fx_flesh_hit";
        constexpr auto DEFAULT_HIT_TAG = "j_spine4";
        constexpr auto DEFAULT_EFFECT_TAG = "tag_origin";
        constexpr std::size_t UNIQUE_SOUND_OVERRIDES = 0xFC, UNIQUE_FIRE_SOUND = 0x100, UNIQUE_WORLD_FLASH = 0x140;
        std::optional<std::uint32_t> eventTick;

        std::uint32_t ScriptString(const char* text)
        {
            typedef std::uint32_t(__cdecl * SL_GetString_t)(const char* text);
            return reinterpret_cast<SL_GetString_t>(GetGameAddresses().SL_GetString())(text) & 0xFFFF;
        }

        std::shared_ptr<const MaskedAnimation> GetMaskedAnimation(const Types::Actor& actor)
        {
            if (!actor.upperBodyOverlay || actor.models.empty())
                return {};
            const auto source = animationParts.find(actor.upperBodyOverlay->animation);
            const auto model = modelPointers.find(actor.models.front());
            if (source == animationParts.end() || model == modelPointers.end())
                return {};
            auto& slot = animationMasks[actor.id];
            if (slot && slot->source == source->second && slot->model == model->second &&
                slot->roots == actor.overlayMask)
                return slot->valid ? slot : nullptr;

            slot = std::make_shared<MaskedAnimation>();
            auto& mask = *slot;
            mask.source = source->second;
            mask.model = model->second;
            mask.roots = actor.overlayMask;
            const auto count = mask.model[4];
            const auto rootCount = mask.model[5];
            const auto boneNames = Read<const std::uint16_t*>(mask.model, 8);
            const auto parents = Read<const std::uint8_t*>(mask.model, 0xC);
            const auto trackNames = Read<const std::uint16_t*>(mask.source, 0x40);
            const auto trackCount = mask.source[0x18 + PART_TYPE_ALL];
            if (!count || rootCount > count || !boneNames || !trackNames || !trackCount ||
                (!parents && count != rootCount))
                return {};

            using FindString = std::uint32_t(__cdecl *)(const char*);
            const auto findString = reinterpret_cast<FindString>(GetGameAddresses().SL_FindString());
            constexpr auto spaces = " \t\r\n";
            std::vector<std::uint16_t> roots;
            auto remaining = actor.overlayMask.empty() ? std::string_view("j_spinelower")
                                                        : std::string_view(actor.overlayMask);
            while (!remaining.empty())
            {
                const auto comma = remaining.find(',');
                const auto name = remaining.substr(0, comma);
                const auto begin = name.find_first_not_of(spaces);
                if (begin != std::string_view::npos)
                {
                    const std::string bone(name.substr(begin, name.find_last_not_of(spaces) - begin + 1));
                    if (const auto id = static_cast<std::uint16_t>(findString(bone.c_str())))
                        roots.push_back(id);
                }
                if (comma == std::string_view::npos)
                    break;
                remaining.remove_prefix(comma + 1);
            }
            const auto selectedNames = GetBoneBranchMask({boneNames, count},
                                                          {parents, static_cast<std::size_t>(count - rootCount)}, roots);
            if (selectedNames.empty())
                return {};
            // Keep the stock track streams intact. Unselected tracks map to a name absent from the DObj.
            const auto ignored = static_cast<std::uint16_t>(ScriptString("iris_overlay_unmapped_joint"));
            if (!ignored)
                return {};
            mask.names.assign(trackNames, trackNames + trackCount);
            std::size_t kept = 0;
            for (auto& name : mask.names)
            {
                if (std::ranges::find(selectedNames, name) != selectedNames.end())
                    ++kept;
                else
                    name = ignored;
            }
            mask.valid = kept != 0;
            if (!mask.valid)
            {
                LOG_DEBUG("T6: {} has no tracks in {}'s overlay mask", actor.upperBodyOverlay->animation, actor.name);
                return {};
            }
            // (the copy points to the source's data, which the game reads from for as long as the mask is played: kept)
            PinAnimationData(mask.source);
            std::memcpy(mask.parts.data(), mask.source, mask.parts.size());
            Store(mask.parts.data(), 0x40, mask.names.data());
            mask.parts[PARTS_DELTA] = 0;
            Store(mask.parts.data(), 0x64, static_cast<const void*>(nullptr));
            LOG_DEBUG("T6: {}'s {} overlay keeps {} of {} tracks",
                      actor.name, actor.upperBodyOverlay->animation, kept, trackCount);
            return slot;
        }

        // a bone of a drawn actor in the world: its place and axes; none for a bone it hasn't
        bool GetTag(const Drawn& drawn, const char* tag, float (&axis)[3][3], float (&origin)[3])
        {
            const auto entity = GetEntity(drawn.handle);
            return entity && drawn.obj && Bones::GetWorldBone(entity, drawn.obj, ScriptString(tag), axis, origin);
        }

        void DrawHeldProps(const Types::Actor& actor, const Drawn& owner, std::uint32_t tick, std::uint32_t timelineTick,
                           bool keepPose, std::vector<Components::Props::HeldPose>& poses)
        {
            for (std::size_t slot = 0; slot < actor.props.size(); ++slot)
            {
                const auto& prop = actor.props[slot];
                // Draw accepts control entries for guns and camos. A prop uses a plain model name from the catalog.
                if (!prop.IsHeldAt(tick) || prop.model.empty() || prop.tag.empty() || prop.model.front() == '!' ||
                    prop.model.front() == '~' || prop.model.find_first_of("@^") != std::string::npos)
                    continue;
                float axes[3][3], origin[3];
                if (!GetTag(owner, prop.tag.c_str(), axes, origin))
                    continue;
                const auto bone = glm::make_mat3x3(&axes[0][0]);
                const glm::vec3 position = glm::make_vec3(origin) + bone * prop.offset;
                const auto angles = MathUtils::NearestAngles(bone * MathUtils::AnglesToAxis(prop.angles), prop.angles);
                bool finite = true;
                for (int i = 0; i < 3; ++i)
                    finite = finite && std::isfinite(position[i]) && std::isfinite(angles[i]);
                if (!finite)
                    continue;
                const auto key = HeldModelKey(actor.id, slot);
                drawing = Drawing::Prop;
                Draw(key, {prop.model}, position, angles, 1.0f);
                drawing = Drawing::Game;
                if (keepPose)
                    if (const auto found = drawnModels.find(key); found != drawnModels.end() && found->second.drawn)
                        poses.push_back({actor.id, *sceneGeneration, tick, timelineTick, slot, position, angles});
            }
        }

        void PlayEffect(const void* def, const float (&origin)[3], const float (&axis)[3][3], float scale = 1.0f)
        {
            if (!def)
                return;
            typedef std::int32_t(__cdecl * FX_PlayOrientedEffect_t)(std::int32_t localClientNum, const void* def,
                                                                    std::int32_t startTime, const float* origin,
                                                                    const float (*axis)[3], float scale, std::int32_t);
            const auto cg = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().cgArray());
            if (!cg)
                return;
            const auto time = *reinterpret_cast<const std::int32_t*>(cg + 0x4808C);
            reinterpret_cast<FX_PlayOrientedEffect_t>(GetGameAddresses().FX_PlayOrientedEffect())(0, def, time, origin,
                                                                                                 axis, scale, 0);
        }

        void PlaySound(const char* alias, const float (&origin)[3])
        {
            if (!alias || !*alias)
                return;
            typedef std::int32_t(__cdecl * CG_PlaySoundAlias_t)(std::int32_t localClientNum, std::int32_t entnum,
                                                                const float* origin, std::int32_t, std::int32_t,
                                                                float volume, std::uint32_t aliasHash);
            typedef std::uint32_t(__cdecl * SND_HashName_t)(const char* name);
            const auto& addresses = GetGameAddresses();
            reinterpret_cast<CG_PlaySoundAlias_t>(addresses.CG_PlaySoundAlias())(
                0, 0x3FE, origin, 0, 0, 1.0f, reinterpret_cast<SND_HashName_t>(addresses.SND_HashName())(alias));
        }

        // where an actor that shoots at another aims at a tick: that one's chest, as it stands then (none for one that
        // shoots where it faces, or whose target is gone)
        std::optional<glm::vec3> GetShootTarget(const Types::Actor& actor, std::uint32_t tick)
        {
            if (actor.shootAt == 0 || actor.shootAt == actor.id)
                return std::nullopt;
            const auto other = std::ranges::find(scene, actor.shootAt, &Types::Actor::id);
            if (other == scene.end() || !Components::Actors::IsVisible(*other, tick))
                return std::nullopt;
            const bool killstreak = Components::KillstreakLogic::FindByModels(other->models).has_value();
            return PlaceActor(*other, tick).position +
                   glm::vec3(0.0f, 0.0f, killstreak ? 20.0f : 46.0f);
        }

        // axes whose forward (x) is a direction, the game's way (left y, up z)
        void AimAxis(float (&axis)[3][3], glm::vec3 direction)
        {
            if (glm::length(direction) < 0.001f)
                return;
            const auto forward = glm::normalize(direction);
            auto left = glm::cross(glm::vec3(0.0f, 0.0f, 1.0f), forward);
            left = glm::length(left) < 0.001f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::normalize(left);
            const auto up = glm::cross(forward, left);
            for (int i = 0; i < 3; ++i)
            {
                axis[0][i] = forward[i];
                axis[1][i] = left[i];
                axis[2][i] = up[i];
            }
        }

        // A shot at an actor's target hitting it: the flesh hit on its chest bone (else where it aims), facing back
        // at the muzzle. Returns where it hit, none for an actor that shoots where it faces.
        // whether an actor's death has played out by a tick: a clip of a death (the catalog's Deaths, or one named so)
        // whose animation got to its end by then (its clip may go on after, holding the last frame)
        bool DeathPlayedOut(const Types::Actor& actor, std::uint32_t tick)
        {
            const auto catalog = Components::Actors::GetCatalog();
            for (const auto& clip : actor.clips)
            {
                if (clip.start > tick)
                    continue;
                const auto* animation = catalog ? catalog->FindAnimation(clip.animation) : nullptr;
                if (!(animation && Components::Actors::GetAnimationCategory(*animation) == "Deaths") &&
                    clip.animation.find("death") == std::string::npos)
                    continue;
                auto end = clip.End();
                if (animation && animation->duration > 0.0f)
                {
                    const auto played = std::max(animation->duration - clip.offset, 0.0f) / std::max(clip.speed, 0.01f);
                    end = std::min(end, clip.start + static_cast<std::uint32_t>(played * 1000.0f));
                }
                if (tick >= end)
                    return true;
            }
            return false;
        }

        std::optional<glm::vec3> HitShootTarget(const Types::Actor& actor, const float (&muzzle)[3])
        {
            const auto tick = Components::Playback::GetActorTick();
            auto point = GetShootTarget(actor, tick);
            if (!point)
                return std::nullopt;
            // (one whose death has played out bleeds no more: the shot goes on along the gun, to the ground there)
            if (const auto other = std::ranges::find(scene, actor.shootAt, &Types::Actor::id);
                other != scene.end() && DeathPlayedOut(*other, tick))
                return std::nullopt;
            float axis[3][3]{}, origin[3]{};
            if (const auto drawn = drawnModels.find(actor.shootAt);
                drawn != drawnModels.end() && drawn->second.drawn &&
                (GetTag(drawn->second, "j_spine4", axis, origin) || GetTag(drawn->second, "tag_body", axis, origin)))
                point = glm::vec3(origin[0], origin[1], origin[2]);
            return point;
        }


        // A bullet's impact on each kind of surface: the impacts/ effect loaded that names it (a bullet's, not a
        // knife's or an exit's; the shortest name), else one of a surface like it. Worked out once a film's effects
        // are known.
        const void* FindImpactEffect(std::uint32_t surface)
        {
            if (impactEffects.empty() && !effectDefs.empty())
            {
                impactEffects.assign(SURFACE_NAMES.size(), nullptr);
                const auto pick = [&](std::string_view word) -> std::pair<std::string, const void*> {
                    std::pair<std::string, const void*> best{"", nullptr};
                    for (const auto& [name, def] : effectDefs)
                    {
                        if (!name.starts_with("impacts/") || name.find(word) == std::string::npos)
                            continue;
                        bool skip = false;
                        for (const auto bad : {"knife", "exit", "viewmodel", "melee", "dog", "deathfx", "riotshield",
                                               "explo", "grenade", "flame", "noblood"})
                            skip = skip || (name.find(bad) != std::string::npos && word.find(bad) == std::string::npos);
                        if (!skip && (!best.second || name.size() < best.first.size()))
                            best = {name, def};
                    }
                    return best;
                };
                // (a surface without its own: one like it)
                const std::map<std::string_view, std::vector<std::string_view>> alike{
                    {"default", {"concrete", "dirt"}},  {"asphalt", {"asphalt", "concrete"}},
                    {"plaster", {"plaster", "concrete"}}, {"rock", {"rock", "concrete"}},
                    {"ceramic", {"ceramic", "glass", "concrete"}}, {"gravel", {"gravel", "dirt"}},
                    {"mud", {"mud", "dirt"}},           {"sand", {"sand", "dirt"}},
                    {"snow", {"snow", "dirt"}},         {"grass", {"grass", "dirt"}},
                    {"tallgrass", {"grass", "dirt"}},   {"foliage", {"foliage", "grass", "dirt"}},
                    {"paintedmetal", {"metal"}},        {"ice", {"ice", "glass"}},
                    {"bark", {"bark", "wood"}},         {"carpet", {"carpet", "cloth", "dirt"}},
                    {"cushion", {"cloth", "dirt"}},     {"paper", {"paper", "cloth", "wood"}},
                    {"plastic", {"plastic", "metal"}},  {"rubber", {"rubber", "plastic", "dirt"}},
                    {"fruit", {"fruit", "flesh_hit"}},  {"flesh", {"flesh_hit"}},
                    {"player", {"flesh_hit"}},          {"riotshield", {"riotshield", "metal"}}};
                std::string chosen;
                std::size_t found = 0;
                for (std::size_t i = 0; i < SURFACE_NAMES.size(); ++i)
                {
                    const auto name = SURFACE_NAMES[i];
                    std::vector<std::string_view> words{name};
                    if (const auto other = alike.find(name); other != alike.end())
                        words = other->second;
                    for (const auto word : words)
                        if (const auto [effect, def] = pick(word); def)
                        {
                            impactEffects[i] = def;
                            chosen += std::format(" {}={}", name, effect);
                            ++found;
                            break;
                        }
                }
                // (the other surfaces as concrete or dirt is, else none)
                for (auto& effect : impactEffects)
                    if (!effect)
                        effect = impactEffects[5] ? impactEffects[5] : impactEffects[6];
                LOG_INFO("T6: bullet impacts for {} of {} surfaces:{}", found, SURFACE_NAMES.size(),
                         chosen.empty() ? " none (no impacts/ effects loaded)" : chosen);
            }
            return surface < impactEffects.size() ? impactEffects[surface] : nullptr;
        }

        // A bullet from a muzzle: its tracer flying to what it hits (the actor it shoots at, else the map along the
        // gun), and its impact where it hits the map, by the surface, out of it
        void FireBullet(const Types::Actor& actor, const Drawn& drawn, const Types::ActorEvent& event,
                        std::uint32_t shot, glm::vec3 muzzle, glm::vec3 forward,
                        std::optional<glm::vec3> target, const char* sound)
        {
            constexpr float RANGE = 8192.0f;
            if (glm::length(forward) < 0.001f)
                return;
            forward = glm::normalize(forward);
            glm::vec3 end = target.value_or(muzzle + forward * RANGE);
            std::optional<std::uint32_t> surface;
            if (!target)
            {
                if (const auto hit = Functions::TraceMapSurface(muzzle + forward * 2.0f, muzzle + forward * RANGE))
                {
                    end = hit->point;
                    surface = hit->surface;
                    if (const auto effect = FindImpactEffect(hit->surface))
                    {
                        float axis[3][3]{};
                        AimAxis(axis, hit->normal);
                        const float at[3] = {hit->point.x, hit->point.y, hit->point.z};
                        PlayEffect(effect, at, axis);
                    }
                }
            }
            const auto entity = GetEntity(drawn.handle);
            if (!entity || glm::distance(muzzle, end) < 16.0f)
                return;
            typedef void(__cdecl * CG_SpawnTracer_t)(int localClientNum, const float* start, const float* end,
                                                     void* cent, std::uint32_t weapon, int);
            // (weapon 0's tracer: the default one, cg's)
            reinterpret_cast<CG_SpawnTracer_t>(GetGameAddresses().CG_SpawnTracer())(0, &muzzle.x, &end.x, entity, 0, 0);
            Components::SceneExport::Get().ObserveActorShot(
                actor.id, event.id, shot, event.tick + shot * event.interval, {muzzle.x, muzzle.y, muzzle.z},
                {end.x, end.y, end.z}, surface, target.has_value(), sound ? sound : "");
        }

        // A Laser Sight's beam: from the gun's tag_laser (its laser unit's) along it to the map, drawn for the frame as
        // the game draws its own laser beams. (The game shows other players' laser sights as a small glow only.)
        // (a beam of another colour than the game's red: of a white ray's material, the one the game's laser glow
        // on other players' guns has, in that colour; looked for once a film)
        // What a beam of another colour is drawn with (Actor::laserBeam):
        // 0, the game's own laser's look. Its shader (trivial_laser) lays its dust over its colour map times the
        // beam's colour, and its colour map is the red: so its material with a white colour map takes any colour.
        // The renderer finds a material by where it stands in its list, so a copy of one is drawn as the one copied;
        // one the films never draw, the theater's dolly camera's tracer, is made that laser instead (all of the
        // laser's material past its name and place: its technique set, state bits and textures, the colour map
        // the game's white image).
        // 1 and 2, the game's own white effect materials that show as they are: a lens flare's streak, a hot
        // light's glow (used too when the laser's can't be made).
        constexpr std::size_t LASER_BEAM_KINDS = 3;
        constexpr std::array<const char*, LASER_BEAM_KINDS> LASER_BEAMS{nullptr, "gfx_fxt_lensflare_stripe_white_dtle",
                                                                        "gfx_fxt_light_hot_add_z0"};
        std::array<const void*, LASER_BEAM_KINDS> laserRayMaterials{};
        bool laserRayLooked = false;
        // (the made laser's two textures: the game's reads them for as long as the material is drawn)
        std::array<std::uint8_t, 32> laserTextures{};
        // The laser's own picture in white. The game's (the red line down the beam, bright in the middle and fading
        // to its edges) is what makes its beam a thin line; under a plain white image the whole width of the beam
        // showed, a thick bar. The picture is read from the game's texture and made white where the editor draws
        // (the thread Direct3D's context is used on), and put in place of the white image once made.
        constexpr std::size_t GFX_IMAGE_SIZE = 0x50;
        std::atomic<const void*> laserPictureOf{nullptr};  // the laser's colour map image (the game's), once found
        std::atomic<const void*> laserWhiteImage{nullptr};  // the game's white image, whose image ours is a copy of
        std::array<std::uint8_t, GFX_IMAGE_SIZE> laserPicture{};  // our image: the white one's, with our texture
        std::atomic<bool> laserPictureMade{false};
        std::uint8_t* laserColorMap = nullptr;  // the colour map's entry in laserTextures
        void ForgetLaserMaterial()
        {
            laserRayMaterials = {};
            laserRayLooked = false;
        }

        const void* MakeColouredLaser(std::uint8_t* laser, std::uint8_t* spare, const std::uint8_t* white)
        {
            constexpr std::size_t MATERIAL_SIZE = 0x70, MATERIAL_BODY = 0x30, TEXTURE_IMAGE = 12;
            constexpr std::uint32_t COLOR_MAP = 0xA0AB1041;
            if (!laser || !spare || !white || !Readable(laser, MATERIAL_SIZE) || !Readable(spare, MATERIAL_SIZE) ||
                IsBadWritePtr(spare, MATERIAL_SIZE))
                return nullptr;
            const auto whiteImage = ColorMapOf(white);
            const auto count = laser[MATERIAL_TEXTURE_COUNT];
            const auto table = *reinterpret_cast<const std::uint8_t* const*>(laser + MATERIAL_TEXTURES);
            if (!whiteImage || count != 2 || !Readable(table, laserTextures.size()))
                return nullptr;
            std::memcpy(laserTextures.data(), table, laserTextures.size());
            bool put = false;
            for (std::size_t t = 0; t < 2; ++t)
            {
                const auto def = laserTextures.data() + t * TEXTURE_DEF_SIZE;
                if (*reinterpret_cast<const std::uint32_t*>(def) != COLOR_MAP)
                    continue;
                laserPictureOf = *reinterpret_cast<const void* const*>(def + TEXTURE_IMAGE);
                laserWhiteImage = whiteImage;
                laserColorMap = def;
                *reinterpret_cast<const void**>(def + TEXTURE_IMAGE) =
                    laserPictureMade ? static_cast<const void*>(laserPicture.data()) : whiteImage;
                put = true;
            }
            if (!put)
                return nullptr;
            std::memcpy(spare + MATERIAL_BODY, laser + MATERIAL_BODY, MATERIAL_SIZE - MATERIAL_BODY);
            *reinterpret_cast<const std::uint8_t**>(spare + MATERIAL_TEXTURES) = laserTextures.data();
            return spare;
        }

        const void* FindLaserRayMaterial(std::uint32_t beam)
        {
            beam = std::min<std::uint32_t>(beam, LASER_BEAM_KINDS - 1);
            const auto pick = [&]() -> const void* {
                // (the laser's own picture in white, once it is made)
                constexpr std::size_t TEXTURE_IMAGE = 12;
                if (const auto white = laserWhiteImage.load(); laserColorMap && white)
                {
                    const auto image = laserPictureMade ? static_cast<const void*>(laserPicture.data()) : white;
                    if (*reinterpret_cast<const void* const*>(laserColorMap + TEXTURE_IMAGE) != image)
                        *reinterpret_cast<const void**>(laserColorMap + TEXTURE_IMAGE) = image;
                }
                if (laserRayMaterials[beam])
                    return laserRayMaterials[beam];
                for (const auto material : laserRayMaterials)
                    if (material)
                        return material;
                return nullptr;
            };
            if (std::exchange(laserRayLooked, true))
                return pick();
            constexpr std::int32_t ASSET_TYPE_MATERIAL = 6;
            std::uint8_t* laser = nullptr;
            std::uint8_t* spare = nullptr;
            const std::uint8_t* white = nullptr;
            ForEachAsset([&](const XAssetEntry& entry) {
                if (entry.type != ASSET_TYPE_MATERIAL)
                    return;
                const auto name = GetAssetName(entry);
                if (!name)
                    return;
                const std::string_view material(name);
                if (material == "gfx_laser")
                    laser = const_cast<std::uint8_t*>(static_cast<const std::uint8_t*>(entry.header));
                else if (material == "gfx_dollycam_tracer")
                    spare = const_cast<std::uint8_t*>(static_cast<const std::uint8_t*>(entry.header));
                else if (material == "white")
                    white = static_cast<const std::uint8_t*>(entry.header);
                for (std::size_t i = 1; i < LASER_BEAM_KINDS; ++i)
                    if (!laserRayMaterials[i] && material == LASER_BEAMS[i])
                        laserRayMaterials[i] = entry.header;
            });
            laserRayMaterials[0] = MakeColouredLaser(laser, spare, white);
            LOG_DEBUG("T6: a coloured laser's materials: the laser's own {} (gfx_laser {}, gfx_dollycam_tracer {}, "
                      "white {}), the streak {}, the glow {}",
                      laserRayMaterials[0] ? "made" : "not made", laser ? "found" : "not found",
                      spare ? "found" : "not found", white ? "found" : "not found",
                      laserRayMaterials[1] ? "found" : "not found", laserRayMaterials[2] ? "found" : "not found");
            return pick();
        }

        void DrawLaser(const Drawn& drawn, std::uint32_t color, std::uint32_t beamKind, float range)
        {
            constexpr float RADIUS = 0.5f;
            const float RANGE = std::clamp(range, 10.0f, 100000.0f);
            float axis[3][3]{}, origin[3]{};
            const auto cg = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().cgArray());
            if (!cg || !GetTag(drawn, "tag_laser", axis, origin))
                return;
            const glm::vec3 begin(origin[0], origin[1], origin[2]);
            glm::vec3 forward(axis[0][0], axis[0][1], axis[0][2]);
            if (glm::length(forward) < 0.001f)
                return;
            forward = glm::normalize(forward);
            glm::vec3 end = begin + forward * RANGE;
            if (const auto hit = Functions::TraceMapSurface(begin + forward * 2.0f, end))
                end = hit->point;
            if (glm::distance(begin, end) < 1.0f)
                return;
            const auto view = reinterpret_cast<const float*>(cg + 0x4D8C4);
            if (const auto material = (color & 0xFFFFFF) != 0xFF0000 ? FindLaserRayMaterial(beamKind) : nullptr)
            {
                struct FxBeam
                {
                    std::uint16_t flags;
                    std::uint8_t zero[2];
                    float begin[3];
                    float end[3];
                    std::uint32_t beginColor;
                    std::uint32_t endColor;
                    std::uint32_t unused[3];
                    float beginRadius;
                    const void* material;
                    std::int32_t segments;
                    float endRadius;
                    std::uint32_t rest[4];
                };
                static_assert(sizeof(FxBeam) == 0x50);
                FxBeam beam{};
                beam.flags = 2;
                std::memcpy(beam.begin, &begin.x, sizeof(beam.begin));
                std::memcpy(beam.end, &end.x, sizeof(beam.end));
                // (as the game's: whole at the gun, its alpha none at the far end)
                // (the game's colours are bytes in the order red, green, blue, alpha: a dword's low byte is the red, so
                // the colour's 0xRRGGBB has its red and blue swapped; yellow came out blue otherwise)
                beam.endColor = ((color & 0xFF) << 16) | (color & 0xFF00) | ((color >> 16) & 0xFF);
                beam.beginColor = 0xFF000000u | beam.endColor;
                // (under the plain white image, until the laser's own picture is made, the whole width shows: thin)
                const auto radius = laserPictureMade || material != laserRayMaterials[0] ? RADIUS : RADIUS * 0.25f;
                beam.beginRadius = radius;
                beam.material = material;
                beam.segments = 1;
                beam.endRadius = radius * (1.0f + glm::distance(glm::vec3(view[0], view[1], view[2]), end) * 0.001f);
                typedef void(__cdecl * FX_Beam_Add_t)(const FxBeam* beam);
                reinterpret_cast<FX_Beam_Add_t>(GetGameAddresses().FX_Beam_Add())(&beam);
                return;
            }
            typedef void(__cdecl * CG_DrawLaser_t)(const float* viewOrigin, float beginX, float beginY, float beginZ,
                                                   float endX, float endY, float endZ, float one, float alpha,
                                                   float radius);
            reinterpret_cast<CG_DrawLaser_t>(GetGameAddresses().CG_DrawLaser())(
                view, begin.x, begin.y, begin.z, end.x, end.y, end.z, 1.0f, 1.0f,
                RADIUS);
        }

        // ---- Drops: a reload's magazine falling from the gun -----------------------------------------------------
        //
        // Each is worked out from the timeline: a clip of a reload (its animation's name says so) takes the magazine
        // (the gun's model of its own on tag_clip) off the gun from when its profile says it comes out (else a quarter
        // of the way) until the new one goes in (else two thirds). It falls from where it was as it left (the drawn
        // DObj's bone the frame before), to the ground under it, and lies there on its side: the latest three magazines
        // of an actor, for as long as the clip's tick has passed. (A death's gun held in the dead hand goes with them.)
        // the new magazine of a reload in the left hand, then into the gun (blend 0 to 1 as it goes in)
        struct HandMagazine
        {
            const WeaponPart* part = nullptr;
            float blend = 0.0f;
        };
        // a measured reload's magazine in the hand: the hand's bone, and the magazine's model relative to it
        struct HeldMagazineDraw
        {
            std::string bone;
            glm::mat4 model{1.0f};
            std::string modelName;
            float scale = 1.0f;  // (a new one grows into the hand as the hand takes it)
        };
        struct DropState
        {
            bool magazineOut = false;
            bool gunHeld = false;  // a death's gun in the dead hand, drawn on its own (see HeldPlace)
            bool gunDropped = false;  // a death's gun out of the hand: fallen, drawn as a drop
            std::optional<HandMagazine> handMagazine;     // (a reload without a profile: by its fixed moments)
            std::optional<HeldMagazineDraw> heldMagazine;  // (a measured one)
            std::optional<float> handShell;  // a shotgun shell in the left hand's fingers: its scale as it's taken
        };
        // a part of a body a drop falls off rather than through: a segment and how far round it the body is
        struct Capsule
        {
            glm::vec3 from{0.0f}, to{0.0f};
            float radius = 0.0f;
        };
        struct Drop
        {
            std::vector<std::string> models;
            glm::vec3 origin{0.0f};
            glm::vec3 angles{0.0f};
            glm::mat3 axes{1.0f};        // as it left (its axes the columns)
            glm::vec3 velocity{0.0f};    // units a second as it left
            glm::vec3 spin{0.0f};        // its turn, radians a second about this world axis
            float ground = 0.0f;  // the ground's height under it
            float rest = 0.0f;    // how high it lies off the ground, for a model without bounds
            std::uint32_t tick = 0;  // when it left
            bool settled = false;    // seen only once it had landed (the playhead went past it): lying there already
            std::uint32_t generation = 0;  // a death's gun: the scene's generation it was worked out for
            bool body = false;  // falls as a solid thing does (SimulateBody): a gun
            std::vector<Capsule> legs;  // its actor's, as they were when it left
        };
        // by actor, clip and kind (0, a magazine)
        std::map<std::tuple<std::uint32_t, std::uint32_t, int>, Drop> drops;
        constexpr std::size_t MAX_DROPPED_MAGAZINES = 3;
        constexpr float NEW_MAGAZINE_GROW_MS = 120.0f;  // (of the animation)
        // a shotgun shell: in the hand from this far between the one before going in (or as far before the first as
        // the next is after it) and its own, growing into the fingers over a moment of the animation
        constexpr float SHELL_TAKEN = 0.45f, SHELL_FIRST_FETCH = 0.2f, SHELL_GROW_MS = 80.0f;
        constexpr auto SHELL_MODEL = "fx_shotgun_shell";
        constexpr float DROP_GRAVITY = 800.0f;
        constexpr float MAGAZINE_REST = 1.0f;

        // How high a model lying on its side (as a drop lies: rolled a quarter turn) has its origin off the ground: half
        // its width by its bounds (XModel's radius, mins and maxs, after its collision surfaces and bone info), else
        // the fallback
        struct Bounds
        {
            glm::vec3 mins, maxs;
        };
        // a model's bounds (XModel's radius, mins and maxs, after its collision surfaces and bone info), by its name
        // (a Draw name: "model@..."); none for one not loaded or without them
        // ---- The prop browser's pictures of models -----------------------------------------------------------------
        //
        // A model's shape, read from the game's XModel as OpenAssetTools lays BO2's out at 32 bits: its bones' base
        // pose (DObjAnimMat, 32 bytes each: a quaternion, then where it is) at +0x1C, its surfaces (XSurface, 0x50
        // each: 0x44 of fields, then padding to its 16 byte alignment) at +0x20 and their materials at +0x24, its first level of detail's surfaces' count and first at +0x2C
        // and +0x2E (XModelLodInfo at +0x28). A surface's rigid parts (XRigidVertList, 12 bytes: the bone's offset (64
        // a bone), how many vertices and triangles, from which triangle) at +0x28, as many as +1 says; its vertices'
        // and triangles' counts at +4 and +6, its triangles (three u16s each) at +0xC and its vertices (GfxPackedVertex,
        // 32 bytes: where it is, then at +20 its place on the texture, two half floats) at +0x20. A rigid part's
        // vertices are the bone's, moved by its base pose. Kept by name for any thread (meshModels, as the catalog
        // is made); read under a guard, as a map may be going meanwhile.
        constexpr std::size_t XMODEL_BASE_MATS = 0x1C, XMODEL_SURFS = 0x20, XMODEL_MATERIALS = 0x24,
                              XMODEL_LOD0_SURF_COUNT = 0x2C, XMODEL_LOD0_SURF_INDEX = 0x2E;
        constexpr std::size_t XSURFACE_SIZE = 0x50, XSURFACE_VERT_LIST_COUNT = 1, XSURFACE_VERT_COUNT = 4,
                              XSURFACE_TRI_COUNT = 6, XSURFACE_TRI_INDICES = 0xC, XSURFACE_VERTS = 0x20,
                              XSURFACE_VERT_LIST = 0x28;
        constexpr std::size_t RIGID_LIST_SIZE = 12, PACKED_VERTEX_SIZE = 32, PACKED_VERTEX_UV = 20;

        float HalfToFloat(std::uint16_t half)
        {
            const std::uint32_t sign = (half & 0x8000u) << 16;
            std::uint32_t exponent = (half >> 10) & 0x1Fu;
            std::uint32_t mantissa = half & 0x3FFu;
            std::uint32_t bits;
            if (exponent == 0)
            {
                if (mantissa == 0)
                    bits = sign;
                else
                {
                    // (a subnormal: made normal)
                    exponent = 127 - 15 + 1;
                    while (!(mantissa & 0x400u))
                    {
                        mantissa <<= 1;
                        --exponent;
                    }
                    mantissa &= 0x3FFu;
                    bits = sign | (exponent << 23) | (mantissa << 13);
                }
            }
            else if (exponent == 0x1F)
                bits = sign | 0x7F800000u | (mantissa << 13);
            else
                bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
            return std::bit_cast<float>(bits);
        }

        bool ReadMeshUnguarded(const std::uint8_t* model, Types::ModelMesh& mesh)
        {
            const std::uint32_t bones = model[XMODEL_NUM_BONES];
            const auto baseMats = *reinterpret_cast<const float* const*>(model + XMODEL_BASE_MATS);
            const auto surfs = *reinterpret_cast<const std::uint8_t* const*>(model + XMODEL_SURFS);
            const auto materials = *reinterpret_cast<const std::uint8_t* const* const*>(model + XMODEL_MATERIALS);
            const auto count = *reinterpret_cast<const std::uint16_t*>(model + XMODEL_LOD0_SURF_COUNT);
            const auto first = *reinterpret_cast<const std::uint16_t*>(model + XMODEL_LOD0_SURF_INDEX);
            if (!surfs || count == 0 || count > 64)
                return false;
            std::size_t triangles = 0;
            for (std::uint32_t s = 0; s < count; ++s)
            {
                const auto surf = surfs + (first + s) * XSURFACE_SIZE;
                const auto vertCount = *reinterpret_cast<const std::uint16_t*>(surf + XSURFACE_VERT_COUNT);
                const auto triCount = *reinterpret_cast<const std::uint16_t*>(surf + XSURFACE_TRI_COUNT);
                const auto indices = *reinterpret_cast<const std::uint16_t* const*>(surf + XSURFACE_TRI_INDICES);
                const auto verts = *reinterpret_cast<const std::uint8_t* const*>(surf + XSURFACE_VERTS);
                if (!indices || !verts || vertCount == 0 || triCount == 0)
                    continue;
                triangles += triCount;
                if (triangles > 200000)
                    return false;
                // each vertex where it is in the model, by its rigid part's bone
                std::vector<glm::vec3> positions(vertCount);
                std::vector<glm::vec2> uvs(vertCount);
                for (std::uint32_t v = 0; v < vertCount; ++v)
                {
                    const auto vertex = verts + v * PACKED_VERTEX_SIZE;
                    positions[v] = *reinterpret_cast<const glm::vec3*>(vertex);
                    const auto uv = reinterpret_cast<const std::uint16_t*>(vertex + PACKED_VERTEX_UV);
                    uvs[v] = glm::vec2(HalfToFloat(uv[0]), HalfToFloat(uv[1]));
                }
                const std::uint32_t lists = surf[XSURFACE_VERT_LIST_COUNT];
                const auto vertList = *reinterpret_cast<const std::uint8_t* const*>(surf + XSURFACE_VERT_LIST);
                if (vertList && baseMats && lists > 0 && lists <= 128)
                {
                    std::uint32_t at = 0;
                    for (std::uint32_t l = 0; l < lists; ++l)
                    {
                        const auto list = vertList + l * RIGID_LIST_SIZE;
                        const auto boneOffset = *reinterpret_cast<const std::uint16_t*>(list);
                        const auto listVerts = *reinterpret_cast<const std::uint16_t*>(list + 2);
                        std::uint32_t bone = boneOffset / 64u;
                        if (bone >= bones)
                            bone = boneOffset / 32u < bones ? boneOffset / 32u : 0u;
                        const auto mat = baseMats + bone * 8;
                        auto turn = glm::quat(mat[3], mat[0], mat[1], mat[2]);
                        const bool usable = glm::length(turn) > 0.001f && std::isfinite(mat[4]);
                        turn = usable ? glm::normalize(turn) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
                        const glm::vec3 offset = usable ? glm::vec3(mat[4], mat[5], mat[6]) : glm::vec3(0.0f);
                        for (std::uint32_t v = at; v < at + listVerts && v < vertCount; ++v)
                            positions[v] = turn * positions[v] + offset;
                        at += listVerts;
                    }
                }
                Types::ModelMesh::Surface surface;
                surface.positions.reserve(triCount * 3u);
                surface.uvs.reserve(triCount * 3u);
                for (std::uint32_t t = 0; t < triCount; ++t)
                    for (int c = 0; c < 3; ++c)
                    {
                        const auto index = indices[t * 3 + c];
                        if (index >= vertCount)
                            return false;
                        surface.positions.push_back(positions[index]);
                        surface.uvs.push_back(uvs[index]);
                    }
                if (materials)
                    if (const auto material = materials[first + s])
                        surface.texture = ColorMapOf(material);
                mesh.surfaces.push_back(std::move(surface));
            }
            return !mesh.surfaces.empty();
        }

        bool ReadMeshGuarded(const std::uint8_t* model, Types::ModelMesh* mesh)
        {
            __try
            {
                return ReadMeshUnguarded(model, *mesh);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        std::optional<Bounds> ModelBounds(const std::string& name)
        {
            static std::map<std::string, std::optional<Bounds>, std::less<>> made;
            const auto modelName = name.substr(0, name.find('@'));
            if (const auto found = made.find(modelName); found != made.end())
                return found->second;
            const auto pointer = modelPointers.find(modelName);
            if (pointer == modelPointers.end())
                return std::nullopt;
            std::optional<Bounds> bounds;
            for (const std::size_t at : {std::size_t{0xA8}, std::size_t{0xAC}})
            {
                const auto radius = Read<float>(pointer->second, at);
                const auto mins = Read<glm::vec3>(pointer->second, at + 4);
                const auto maxs = Read<glm::vec3>(pointer->second, at + 16);
                bool valid = std::isfinite(radius) && radius > 0.5f && radius < 300.0f;
                for (int i = 0; valid && i < 3; ++i)
                    valid = std::isfinite(mins[i]) && std::isfinite(maxs[i]) && mins[i] < maxs[i] &&
                            std::abs(mins[i]) <= radius * 1.05f + 1.0f && std::abs(maxs[i]) <= radius * 1.05f + 1.0f;
                if (!valid)
                    continue;
                bounds = Bounds{mins, maxs};
                LOG_DEBUG("T6: {}'s bounds (at {:#x}): {:.1f} {:.1f} {:.1f} to {:.1f} {:.1f} {:.1f}, radius {:.1f}",
                          modelName, at, mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z, radius);
                break;
            }
            if (!bounds)
                LOG_DEBUG("T6: {}'s bounds not found", modelName);
            made[modelName] = bounds;
            return bounds;
        }

        // how high a model lying on its side has its origin off the ground: half its width by its bounds, else the
        // fallback
        float RestHeight(const std::string& name, float fallback)
        {
            const auto bounds = ModelBounds(name);
            return bounds ? std::clamp(std::max(-bounds->mins.y, bounds->maxs.y), 0.25f, 8.0f) : fallback;
        }

        // how far a model turned so (its axes the columns) is to be lifted for none of it to be under a height
        float LiftAbove(const Bounds& bounds, const glm::mat3& axes, const glm::vec3& origin, float ground)
        {
            float lowest = FLT_MAX;
            for (int corner = 0; corner < 8; ++corner)
            {
                const glm::vec3 c((corner & 1) ? bounds.maxs.x : bounds.mins.x,
                                  (corner & 2) ? bounds.maxs.y : bounds.mins.y,
                                  (corner & 4) ? bounds.maxs.z : bounds.mins.z);
                lowest = std::min(lowest, origin.z + (axes * c).z);
            }
            return std::max(ground - lowest, 0.0f);
        }

        // An actor's legs as they're drawn now, for what it drops to fall off and lie beside rather than go into: its
        // thighs, shins and boots (to a little past the ball of the foot), as thick as the body's
        std::vector<Capsule> LegCapsules(const Drawn& drawn)
        {
            std::vector<Capsule> legs;
            const auto at = [&](const std::string& tag) -> std::optional<glm::vec3> {
                float axis[3][3]{}, origin[3]{};
                if (!GetTag(drawn, tag.c_str(), axis, origin))
                    return std::nullopt;
                return glm::vec3(origin[0], origin[1], origin[2]);
            };
            for (const std::string side : {"le", "ri"})
            {
                const auto hip = at("j_hip_" + side), knee = at("j_knee_" + side), ankle = at("j_ankle_" + side),
                           ball = at("j_ball_" + side);
                if (hip && knee)
                    legs.push_back({*hip, *knee, 4.5f});
                if (knee && ankle)
                    legs.push_back({*knee, *ankle, 3.5f});
                if (ankle && ball)
                    legs.push_back({*ankle, *ball + (*ball - *ankle) * 0.4f, 3.0f});
            }
            return legs;
        }

        // ---- Reloads as the reload profiles measure them -------------------------------------------------------------
        //
        // The reload profiles (Components::ReloadProfiles, ReloadLogic) work out from a reload animation when the old
        // magazine leaves the gun, when the hand swaps it and when the new one goes in, how the hand holds each, and
        // how the old one falls: from where the hand goes (the wrists and tag_weapon_right in the animation's poses,
        // named in GetAnimationPose) and where the gun has its magazine bone (its rig). Each gun's rig is worked out on
        // the game's thread as an actor with it is drawn, and kept for the profiles on their own thread.
        std::mutex rigMutex;
        std::map<std::string, std::optional<Types::WeaponRig>, std::less<>> rigs;
        // each gun's magazine model on the gun model (its tag at rest, its offsets and turn), under rigMutex
        std::map<std::string, glm::mat4, std::less<>> magazinesOnGun;
        // the rockets of launchers without one as a part of their own (see LauncherRocket), by gun, on the game's
        // thread
        std::map<std::string, WeaponPart, std::less<>> launcherRockets;
        // how far inside its tube's muzzle such a rocket's front is on the launcher
        constexpr float LAUNCHER_ROCKET_INSIDE = 2.0f;

        void ForgetRigs()
        {
            std::lock_guard lock(rigMutex);
            rigs.clear();
            magazinesOnGun.clear();
            launcherRockets.clear();
        }

        void EnsurePoseBoneIds()
        {
            for (std::size_t k = 0; k < POSE_BONES.size(); ++k)
                if (!poseBoneIds[k].load())
                    poseBoneIds[k] = ScriptString(POSE_BONES[k]) + 1;
        }

        const WeaponPart* FindMagazinePart(const std::string& weapon)
        {
            const auto info = weaponInfo.find(weapon);
            if (info == weaponInfo.end())
                return nullptr;
            for (const auto& part : info->second.parts)
                if (part.clip)
                    return &part;
            return nullptr;
        }

        // whether a gun is a launcher, by its class
        bool IsLauncher(const std::string& weapon)
        {
            const auto info = weaponInfo.find(weapon);
            const auto def = info != weaponInfo.end() ? info->second.def : nullptr;
            return def && *reinterpret_cast<const std::int32_t*>(def + WEAPDEF_CLASS) == WEAPCLASS_ROCKETLAUNCHER;
        }

        // A launcher whose rocket isn't a part of its own (the SMAW's and the FHJ-18's, where the RPG's warhead is
        // one): the model it fires, as the rocket its reload loads, drawn in the hand and, on the launcher, in the
        // tube (see MeasureLauncherRig); none for one that fires no model
        const WeaponPart* LauncherRocket(const std::string& weapon)
        {
            if (const auto found = launcherRockets.find(weapon); found != launcherRockets.end())
                return found->second.model.empty() ? nullptr : &found->second;
            WeaponPart rocket{.tag = "tag_flash", .clip = true};
            const auto info = weaponInfo.find(weapon);
            const auto def = info != weaponInfo.end() ? info->second.def : nullptr;
            const auto model = def ? *reinterpret_cast<const std::uint8_t* const*>(def + WEAPDEF_PROJECTILE_MODEL)
                                   : nullptr;
            const auto name = model ? *reinterpret_cast<const char* const*>(model) : nullptr;
            if (name && *name && modelPointers.contains(name))
                rocket.model = name;
            const auto& kept = launcherRockets[weapon] = rocket;
            return kept.model.empty() ? nullptr : &kept;
        }

        // a gun's rig as measured (see MeasureRig), none before
        std::optional<Types::WeaponRig> RigFor(const std::string& weapon)
        {
            std::lock_guard lock(rigMutex);
            const auto found = rigs.find(weapon);
            return found != rigs.end() ? found->second : std::nullopt;
        }

        glm::mat4 ToMatrix(const float (&axis)[3][3], const float (&origin)[3])
        {
            return glm::mat4(glm::vec4(axis[0][0], axis[0][1], axis[0][2], 0.0f),
                             glm::vec4(axis[1][0], axis[1][1], axis[1][2], 0.0f),
                             glm::vec4(axis[2][0], axis[2][1], axis[2][2], 0.0f),
                             glm::vec4(origin[0], origin[1], origin[2], 1.0f));
        }

        // Where the game draws a gun's magazine model on the gun, as an actor holds it with the magazine on: its root
        // bone in the world (the DObj's model of it) against tag_weapon_right, which the gun hangs from. Measured from
        // the game, as how it places an attached model by its offsets and turn isn't worked out here.
        std::optional<glm::mat4> MeasureMagazineOnGun(const Drawn& drawn, const WeaponPart& part)
        {
            std::int32_t index = -1, count = 0;
            for (const auto& name : drawn.models)
            {
                if (name.starts_with('~') || name.starts_with('!'))
                    continue;
                if (name.starts_with(part.model + "@"))
                {
                    index = count;
                    break;
                }
                ++count;
            }
            const auto pointer = modelPointers.find(part.model);
            const auto view = pointer != modelPointers.end() ? ViewModel(pointer->second) : std::nullopt;
            const auto entity = GetEntity(drawn.handle);
            if (index < 0 || !view || view->numBones == 0 || !entity || !drawn.obj)
                return std::nullopt;
            float axis[3][3]{}, origin[3]{}, gunAxis[3][3]{}, gunOrigin[3]{};
            if (!Bones::GetWorldBone(entity, drawn.obj, view->boneNames[0], axis, origin, index) ||
                !GetTag(drawn, "tag_weapon_right", gunAxis, gunOrigin))
                return std::nullopt;
            return glm::inverse(ToMatrix(gunAxis, gunOrigin)) * ToMatrix(axis, origin);
        }

        // (on the game's thread, for an actor drawn with its gun's magazine on) measures the gun's rig once: the
        // magazine model on the gun, and the "bone" the profiles measure the hands against, the top of its middle
        // (where it goes into the gun), turned as the gun is; the gun's profiles are worked out again with it
        void MeasureRig(const std::string& weapon, const Drawn& drawn, const WeaponPart& part)
        {
            {
                std::lock_guard lock(rigMutex);
                if (rigs.contains(weapon))
                    return;
            }
            const auto onGun = MeasureMagazineOnGun(drawn, part);
            const auto bounds = ModelBounds(part.model);
            if (!onGun || !bounds)
                return;
            const glm::vec3 top((bounds->mins.x + bounds->maxs.x) * 0.5f, (bounds->mins.y + bounds->maxs.y) * 0.5f,
                                bounds->maxs.z);
            const Types::WeaponRig rig{.model = weapon,
                                       .magazineBone = part.tag,
                                       .magazine = glm::translate(glm::mat4(1.0f), glm::vec3(*onGun * glm::vec4(top, 1.0f))),
                                       .launcher = IsLauncher(weapon)};
            {
                std::lock_guard lock(rigMutex);
                rigs[weapon] = rig;
                magazinesOnGun[weapon] = *onGun;
            }
            LOG_DEBUG("T6: {}'s magazine ({}) measured on the gun at {:.1f} {:.1f} {:.1f}, its top at {:.1f} {:.1f} {:.1f}",
                      weapon, part.model, (*onGun)[3].x, (*onGun)[3].y, (*onGun)[3].z, rig.magazine[3].x,
                      rig.magazine[3].y, rig.magazine[3].z);
            Components::ReloadProfiles::ForgetWeapon(weapon);
        }

        // (on the game's thread, for an actor drawn with a launcher whose rocket isn't a part of it) its rig once: the
        // rocket it fires along the tube, its front a little inside the muzzle (tag_flash, on the tube's axis), where
        // the launcher hides it; the "bone" the profiles measure the hands against its back, where the hand pushes it
        void MeasureLauncherRig(const std::string& weapon, const Drawn& drawn, const WeaponPart& rocket)
        {
            {
                std::lock_guard lock(rigMutex);
                if (rigs.contains(weapon))
                    return;
            }
            float gunAxis[3][3]{}, gunOrigin[3]{}, flashAxis[3][3]{}, flashOrigin[3]{};
            const auto bounds = ModelBounds(rocket.model);
            if (!bounds || !GetTag(drawn, "tag_weapon_right", gunAxis, gunOrigin) ||
                !GetTag(drawn, "tag_flash", flashAxis, flashOrigin))
                return;
            const auto muzzle = glm::vec3(glm::inverse(ToMatrix(gunAxis, gunOrigin)) *
                                          glm::vec4(flashOrigin[0], flashOrigin[1], flashOrigin[2], 1.0f));
            const auto across = glm::vec2((bounds->mins.y + bounds->maxs.y) * 0.5f, (bounds->mins.z + bounds->maxs.z) * 0.5f);
            const glm::vec3 front(bounds->maxs.x, across.x, across.y), back(bounds->mins.x, across.x, across.y);
            const auto onGun = glm::translate(glm::mat4(1.0f), muzzle - glm::vec3(LAUNCHER_ROCKET_INSIDE, 0.0f, 0.0f) - front);
            const Types::WeaponRig rig{.model = weapon,
                                       .magazineBone = rocket.tag,
                                       .magazine = glm::translate(glm::mat4(1.0f), glm::vec3(onGun * glm::vec4(back, 1.0f))),
                                       .launcher = true};
            {
                std::lock_guard lock(rigMutex);
                rigs[weapon] = rig;
                magazinesOnGun[weapon] = onGun;
            }
            LOG_DEBUG("T6: {}'s rocket ({}) put in its tube, its back at {:.1f} {:.1f} {:.1f} from the hand's tag", weapon,
                      rocket.model, rig.magazine[3].x, rig.magazine[3].y, rig.magazine[3].z);
            Components::ReloadProfiles::ForgetWeapon(weapon);
        }


        // A gun held in a dead hand. The game's death animations don't keep tag_weapon_right in the hand (the game
        // lets go of a dying player's gun: they move it to the ground in their first frames), so a gun held through a
        // death (Hold, and Drop until it lets go) is drawn on its own each frame where the right hand holds it as the
        // death moves it: from the wrist a hand's length toward the fingers and a little toward the thumb, turned as
        // the wrist is, about on its length (the way T6MVM's Holdgun in wrist places a corpse's gun)
        constexpr float HELD_TOWARD_FINGERS = 12.0f, HELD_TOWARD_THUMB = 5.0f;
        constexpr std::uint32_t HELD_KEY = 0x20000000u;           // | the actor's id
        constexpr std::uint32_t HAND_MAGAZINE_KEY = 0x10000000u;  // | the actor's id
        constexpr std::uint32_t HAND_SHELL_KEY = 0x08000000u;     // | the actor's id

        // Where a shotgun shell is in the left hand's fingers: between the thumb's and the index finger's last bones,
        // its long side along the gun (as the hand pushes it into the tube under the barrel); none for a body without
        // them
        std::optional<glm::mat4> ShellPlace(const Drawn& drawn)
        {
            const auto bone = [&](const char* name) -> std::optional<glm::vec3> {
                float axis[3][3]{}, origin[3]{};
                if (!GetTag(drawn, name, axis, origin))
                    return std::nullopt;
                return glm::vec3(origin[0], origin[1], origin[2]);
            };
            const auto thumb = bone("j_thumb_le_3"), index = bone("j_index_le_3");
            const auto bounds = ModelBounds(SHELL_MODEL);
            float gunAxis[3][3]{}, gunOrigin[3]{};
            if (!thumb || !index || !bounds || !GetTag(drawn, "tag_weapon_right", gunAxis, gunOrigin))
                return std::nullopt;
            const glm::mat3 gun(glm::vec3(gunAxis[0][0], gunAxis[0][1], gunAxis[0][2]),
                                glm::vec3(gunAxis[1][0], gunAxis[1][1], gunAxis[1][2]),
                                glm::vec3(gunAxis[2][0], gunAxis[2][1], gunAxis[2][2]));
            // (its longest side along the gun, the others turned with it the same way round)
            const auto size = bounds->maxs - bounds->mins;
            const int along = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
            glm::mat3 turn{1.0f};
            turn[along] = gun[0];
            turn[(along + 1) % 3] = gun[1];
            turn[(along + 2) % 3] = gun[2];
            glm::mat4 place(turn);
            place[3] = glm::vec4((*thumb + *index) * 0.5f - turn * ((bounds->mins + bounds->maxs) * 0.5f), 1.0f);
            return place;
        }

        bool IsDeath(const Types::ActorClip& clip, const Types::ActorCatalog::Animation* animation)
        {
            return (animation && Components::Actors::GetAnimationCategory(*animation) == "Deaths") ||
                   clip.animation.find("death") != std::string::npos;
        }

        bool HeldPlace(const Drawn& drawn, float (&axis)[3][3], float (&origin)[3])
        {
            float wrist[3][3]{}, at[3]{};
            if (!GetTag(drawn, "j_wrist_ri", wrist, at))
                return false;
            const glm::vec3 from(at[0], at[1], at[2]);
            glm::vec3 place = from;
            // (the direction to the first of a finger's bones the body has)
            const auto toward = [&](std::initializer_list<const char*> names) -> std::optional<glm::vec3> {
                for (const auto name : names)
                {
                    float unused[3][3]{}, bone[3]{};
                    if (!GetTag(drawn, name, unused, bone))
                        continue;
                    const auto direction = glm::vec3(bone[0], bone[1], bone[2]) - from;
                    if (glm::length(direction) > 0.01f)
                        return glm::normalize(direction);
                }
                return std::nullopt;
            };
            const auto fingers = toward({"j_mid_ri_1", "j_ring_ri_1", "j_index_ri_1", "j_mid_ri_2"});
            const auto thumb = toward({"j_thumb_ri_3", "j_thumb_ri_2", "j_thumb_ri_1"});
            static bool logged = false;
            if (!logged)
            {
                logged = true;
                LOG_DEBUG("T6: a held gun goes by the wrist{}{}", fingers ? ", the fingers" : " (no finger bones)",
                          thumb ? " and the thumb" : " (no thumb bones)");
            }
            if (fingers)
                place += *fingers * HELD_TOWARD_FINGERS;
            if (thumb)
                place += *thumb * HELD_TOWARD_THUMB;
            for (int i = 0; i < 3; ++i)
            {
                origin[i] = place[i];
                axis[0][i] = -wrist[0][i];
                axis[1][i] = -wrist[1][i];
                axis[2][i] = wrist[2][i];
            }
            return true;
        }

        // the game's angles (pitch down, yaw, roll) of axes, as Draw takes them
        glm::vec3 AxisToAngles(const float (&axis)[3][3])
        {
            const glm::vec3 forward(axis[0][0], axis[0][1], axis[0][2]);
            const glm::vec3 left(axis[1][0], axis[1][1], axis[1][2]);
            const glm::vec3 up(axis[2][0], axis[2][1], axis[2][2]);
            return {glm::degrees(-std::asin(std::clamp(forward.z, -1.0f, 1.0f))),
                    glm::degrees(std::atan2(forward.y, forward.x)), glm::degrees(std::atan2(left.z, up.z))};
        }

        std::uint32_t ClipTick(const Types::ActorClip& clip, float duration, float fraction)
        {
            const auto seconds = std::max(fraction * duration - clip.offset, 0.0f) / std::max(clip.speed, 0.01f);
            return std::min(clip.start + static_cast<std::uint32_t>(seconds * 1000.0f), clip.End());
        }

        // What of an actor's gun is off it at a tick, and the drops recorded from the drawn DObj as they leave
        // A gun's magazine where the gun has it as drawn: the gun's tag (tag_clip) with the part's offset and turn
        bool MagazinePlace(const Drawn& drawn, const std::string& weapon, const WeaponPart& part, glm::mat3& axes,
                           glm::vec3& origin)
        {
            // (as measured on the gun, see MeasureRig: on tag_weapon_right as the gun hangs from it now)
            std::optional<glm::mat4> onGun;
            {
                std::lock_guard lock(rigMutex);
                if (const auto found = magazinesOnGun.find(weapon); found != magazinesOnGun.end())
                    onGun = found->second;
            }
            if (onGun)
            {
                float gunAxis[3][3]{}, gunOrigin[3]{};
                if (!GetTag(drawn, "tag_weapon_right", gunAxis, gunOrigin))
                    return false;
                const auto world = ToMatrix(gunAxis, gunOrigin) * *onGun;
                axes = glm::mat3(world);
                origin = glm::vec3(world[3]);
                return true;
            }
            float axis[3][3]{}, at[3]{};
            if (!GetTag(drawn, part.tag.c_str(), axis, at))
                return false;
            const glm::mat3 tag(glm::vec3(axis[0][0], axis[0][1], axis[0][2]),
                                glm::vec3(axis[1][0], axis[1][1], axis[1][2]),
                                glm::vec3(axis[2][0], axis[2][1], axis[2][2]));
            axes = tag * glm::mat3(MathUtils::AnglesToAxis(
                             glm::vec3(part.rotations[0], part.rotations[1], part.rotations[2])));
            origin = glm::vec3(at[0], at[1], at[2]) + tag * glm::vec3(part.offsets[0], part.offsets[1], part.offsets[2]);
            return true;
        }

        // a hand's palm, for what it holds (a grenade): from its wrist a little toward the fingers and the thumb, and
        // the wrist's axes
        bool HandPalm(const Drawn& drawn, bool left, glm::vec3& palm, float (&axis)[3][3])
        {
            float at[3]{};
            if (!GetTag(drawn, left ? "j_wrist_le" : "j_wrist_ri", axis, at))
                return false;
            const glm::vec3 wrist(at[0], at[1], at[2]);
            palm = wrist;
            const std::array<std::pair<std::array<std::string, 2>, float>, 2> toward{
                {{{std::string("j_mid_") + (left ? "le" : "ri") + "_1", std::string("j_ring_") + (left ? "le" : "ri") + "_1"},
                  3.5f},
                 {{std::string("j_thumb_") + (left ? "le" : "ri") + "_2",
                   std::string("j_thumb_") + (left ? "le" : "ri") + "_1"},
                  1.5f}}};
            for (const auto& [names, distance] : toward)
                for (const auto& name : names)
                {
                    float unused[3][3]{}, bone[3]{};
                    if (!GetTag(drawn, name.c_str(), unused, bone))
                        continue;
                    const auto way = glm::vec3(bone[0], bone[1], bone[2]) - wrist;
                    if (glm::length(way) > 0.01f)
                        palm += glm::normalize(way) * distance;
                    break;
                }
            return true;
        }

        // the left hand's palm: from the wrist a little toward the fingers and the thumb
        bool LeftPalm(const Drawn& drawn, glm::vec3& palm)
        {
            float axis[3][3]{}, at[3]{};
            if (!GetTag(drawn, "j_wrist_le", axis, at))
                return false;
            const glm::vec3 wrist(at[0], at[1], at[2]);
            palm = wrist;
            for (const auto& [names, distance] :
                 {std::pair{std::array<const char*, 2>{"j_mid_le_1", "j_ring_le_1"}, 3.5f},
                  std::pair{std::array<const char*, 2>{"j_thumb_le_2", "j_thumb_le_1"}, 1.5f}})
                for (const auto name : names)
                {
                    float unused[3][3]{}, bone[3]{};
                    if (!GetTag(drawn, name, unused, bone))
                        continue;
                    const auto toward = glm::vec3(bone[0], bone[1], bone[2]) - wrist;
                    if (glm::length(toward) > 0.01f)
                        palm += glm::normalize(toward) * distance;
                    break;
                }
            return true;
        }

        // where each actor's magazine was the frame before, for how fast it leaves the gun
        std::map<std::uint32_t, std::pair<std::uint32_t, glm::vec3>> lastMagazine;

        // a number from 0 to 1 that's the same each time for the same key and salt
        float Hash01(std::uint32_t key, std::uint32_t salt)
        {
            auto x = key * 0x9E3779B1u ^ (salt + 0x7F4A7C15u);
            x ^= x >> 15;
            x *= 0x2C1B3C6Du;
            x ^= x >> 12;
            x *= 0x297A2D39u;
            x ^= x >> 15;
            return static_cast<float>(x & 0xFFFFFF) / static_cast<float>(0xFFFFFF);
        }

        DropState UpdateDrops(const Types::Actor& actor, std::uint32_t tick)
        {
            DropState state;
            std::set<std::tuple<std::uint32_t, std::uint32_t, int>> live;
            const auto catalog = Components::Actors::GetCatalog();
            if (actor.weapon.empty() || !catalog || actor.models.empty())
            {
                std::erase_if(drops, [&](const auto& entry) { return std::get<0>(entry.first) == actor.id; });
                return state;
            }
            const auto info = weaponInfo.find(actor.weapon);
            const WeaponPart* magazine = nullptr;
            if (info != weaponInfo.end())
                for (const auto& part : info->second.parts)
                    if (part.clip)
                        magazine = &part;
            // (a launcher's rocket that isn't a part of it: the model it fires, in its tube)
            const auto* looseRocket = !magazine && IsLauncher(actor.weapon) ? LauncherRocket(actor.weapon) : nullptr;
            if (looseRocket)
                magazine = looseRocket;
            const auto drawn = drawnModels.find(actor.id);
            // (the magazine on the gun this frame, and how fast it was going: from the frame before, if that was a
            // moment ago)
            glm::mat3 magazineAxes{1.0f};
            glm::vec3 magazineAt{0.0f}, magazineVelocity{0.0f};
            bool magazineSeen = false;
            if (magazine && drawn != drawnModels.end() && drawn->second.obj &&
                MagazinePlace(drawn->second, actor.weapon, *magazine, magazineAxes, magazineAt))
            {
                magazineSeen = true;
                if (const auto last = lastMagazine.find(actor.id);
                    last != lastMagazine.end() && tick > last->second.first && tick - last->second.first <= 100)
                    magazineVelocity =
                        (magazineAt - last->second.second) * (1000.0f / static_cast<float>(tick - last->second.first));
                lastMagazine[actor.id] = {tick, magazineAt};
            }
            const auto record = [&](std::tuple<std::uint32_t, std::uint32_t, int> key, std::uint32_t at,
                                    std::vector<std::string> models, float rest) {
                live.insert(key);
                if (drops.contains(key) || !magazineSeen)
                    return;
                Drop drop;
                drop.models = std::move(models);
                drop.origin = magazineAt;
                drop.axes = magazineAxes;
                float axis[3][3]{};
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        axis[i][j] = magazineAxes[i][j];
                drop.angles = AxisToAngles(axis);
                // (as the hand let go of it: the way it was going, kept to a hand's speed, and a little push down and
                // to the side; a tumble about an axis near its side's, the same each time for the same reload)
                const auto seed = std::get<0>(key) * 131u + std::get<1>(key);
                auto velocity = magazineVelocity;
                if (glm::length(velocity) > 150.0f)
                    velocity = glm::normalize(velocity) * 150.0f;
                const auto side = magazineAxes[1];
                drop.velocity = velocity * 0.6f + glm::vec3(0.0f, 0.0f, -20.0f) +
                                side * ((Hash01(seed, 1) - 0.5f) * 40.0f) +
                                magazineAxes[0] * ((Hash01(seed, 2) - 0.5f) * 20.0f);
                const auto spinAxis = glm::normalize(side + magazineAxes[0] * ((Hash01(seed, 3) - 0.5f) * 0.8f) +
                                                     magazineAxes[2] * ((Hash01(seed, 4) - 0.5f) * 0.4f));
                drop.spin = spinAxis * glm::radians(300.0f + Hash01(seed, 5) * 400.0f) *
                            (Hash01(seed, 6) < 0.5f ? -1.0f : 1.0f);
                const auto hit = Functions::TraceMapSurface(drop.origin + glm::vec3(0.0f, 0.0f, 4.0f),
                                                            drop.origin - glm::vec3(0.0f, 0.0f, 400.0f));
                float feet[3][3]{}, standing[3]{};
                const auto ground = hit ? hit->point.z
                                        : GetTag(drawn->second, "tag_origin", feet, standing) ? standing[2]
                                                                                              : drop.origin.z - 40.0f;
                drop.ground = ground;
                drop.rest = rest;
                drop.tick = at;
                drop.settled = tick > at + 250;
                drop.legs = LegCapsules(drawn->second);
                drops[key] = std::move(drop);
            };
            // (reloads as their profiles measure them: the magazine off the gun, in the hand and falling; those
            // without a profile go by fixed moments below)
            EnsurePoseBoneIds();
            if (looseRocket && drawn != drawnModels.end() && drawn->second.obj)
                MeasureLauncherRig(actor.weapon, drawn->second, *looseRocket);
            else if (magazine && drawn != drawnModels.end() && drawn->second.obj &&
                     std::ranges::any_of(drawn->second.models,
                                         [&](const std::string& name) { return name.starts_with(magazine->model + "@"); }))
                MeasureRig(actor.weapon, drawn->second, *magazine);
            const auto rig = magazine ? RigFor(actor.weapon) : std::nullopt;
            // (what the profiles make of each reload, once each, for the log: a shotgun's shells and a launcher's
            // rocket too, whose guns may have no magazine)
            {
                static std::set<std::string> logged;
                for (const auto& clip : actor.clips)
                {
                    if (!ReloadLogic::IsReloadName(clip.animation))
                        continue;
                    const auto profile =
                        Components::ReloadProfiles::Get(clip.animation, actor.models.front(), actor.weapon);
                    if (!profile)
                        continue;
                    const auto key = std::format("{} {} {}", clip.animation, actor.weapon,
                                                 Components::ReloadProfiles::GetGeneration());
                    if (!logged.insert(key).second)
                        continue;
                    const auto moment = [](const std::optional<Types::ReloadMoment>& m) {
                        return m ? std::format("{:.2f} (source {})", m->time, static_cast<int>(m->source))
                                 : std::string("-");
                    };
                    LOG_DEBUG("T6: reload {} with {}: kind {} (source {}), hand {}, out {}, swap {}, in {}, shells {}, "
                              "grips {}{}, fall {}; {}",
                              clip.animation, actor.weapon, static_cast<int>(profile->kind),
                              static_cast<int>(profile->kindSource), static_cast<int>(profile->hand),
                              moment(profile->out), moment(profile->swap), moment(profile->in), profile->inserts.size(),
                              profile->oldGrip ? "old" : "-", profile->newGrip ? "+new" : "",
                              profile->fall ? std::format("at {:.2f}{}", profile->fall->time,
                                                          profile->fall->fromGun ? " from the gun" : " from the hand")
                                            : std::string("-"),
                              profile->note);
                }
            }
            std::vector<ActorLogic::Reload> reloads;
            if (rig)
                reloads = Components::ReloadProfiles::GetReloads(actor, tick);
            const bool measured = !reloads.empty();
            if (measured)
            {
                const auto magazines = ReloadLogic::GetMagazines(reloads, Components::ReloadProfiles::GetLookup(actor),
                                                                 *rig, tick, MAX_DROPPED_MAGAZINES);
                // (the gun model's transforms the profiles give, and the magazine model on that)
                glm::mat4 part{1.0f};
                {
                    std::lock_guard lock(rigMutex);
                    if (const auto found = magazinesOnGun.find(actor.weapon); found != magazinesOnGun.end())
                        part = found->second;
                }
                state.magazineOut = magazines.state.offGun;
                if (magazines.state.held != ActorLogic::HeldMagazine::None)
                {
                    state.heldMagazine = HeldMagazineDraw{std::string(ReloadLogic::GetHandBone(magazines.hand)),
                                                          magazines.held * part, magazine->model};
                    // (the new one comes out of the pouch rather than out of nowhere: it grows into the fingers
                    // over a moment of the clip, the hand's own speed)
                    if (const auto& swap = reloads.back().swap;
                        magazines.state.held == ActorLogic::HeldMagazine::New && swap && tick >= *swap)
                    {
                        const auto speed = std::max(reloads.back().clip->speed, 0.05f);
                        const auto grown = std::clamp(static_cast<float>(tick - *swap) * speed / NEW_MAGAZINE_GROW_MS,
                                                      0.0f, 1.0f);
                        state.heldMagazine->scale = 0.3f + 0.7f * grown * grown * (3.0f - 2.0f * grown);
                    }
                }
                const auto toMatrix = [](const float (&axis)[3][3], const float (&origin)[3]) {
                    return glm::mat4(glm::vec4(axis[0][0], axis[0][1], axis[0][2], 0.0f),
                                     glm::vec4(axis[1][0], axis[1][1], axis[1][2], 0.0f),
                                     glm::vec4(axis[2][0], axis[2][1], axis[2][2], 0.0f),
                                     glm::vec4(origin[0], origin[1], origin[2], 1.0f));
                };
                const auto groundBelow = [](glm::vec3 point) {
                    const auto hit = Functions::TraceMapSurface(point + glm::vec3(0.0f, 0.0f, 8.0f),
                                                                point - glm::vec3(0.0f, 0.0f, 512.0f));
                    return hit ? hit->point.z : point.z - 40.0f;
                };
                for (const auto& fallen : magazines.fallen)
                {
                    const std::tuple<std::uint32_t, std::uint32_t, int> key{actor.id, fallen.reload->clip->id, 0};
                    live.insert(key);
                    if (drops.contains(key) || !fallen.profile)
                        continue;
                    const auto& profile = *fallen.profile;
                    // (from where the game draws the gun or the hand as it lets go, when that's now; else as the
                    // animation alone has it, for where the actor stood then)
                    std::optional<glm::mat4> drawnMagazine;
                    if (profile.fall && tick >= fallen.start && tick - fallen.start <= 60 && drawn != drawnModels.end() &&
                        drawn->second.obj)
                    {
                        const auto relative = profile.fall->fromGun ? std::optional(rig->magazine)
                                              : profile.oldGrip     ? std::optional(profile.oldGrip->magazine)
                                                                    : std::nullopt;
                        const std::string bone = profile.fall->fromGun
                                                     ? std::string("tag_weapon_right")
                                                     : std::string(ReloadLogic::GetHandBone(profile.hand));
                        float axis[3][3]{}, origin[3]{};
                        if (relative && GetTag(drawn->second, bone.c_str(), axis, origin))
                            drawnMagazine = toMatrix(axis, origin) * *relative;
                    }
                    const auto at = PlaceActor(actor, fallen.start);
                    const auto placement = glm::translate(glm::mat4(1.0f), at.position) *
                                           glm::mat4(MathUtils::AnglesToAxis(glm::vec3(0.0f, at.yaw, 0.0f)));
                    const auto fall = ReloadLogic::PlaceFall(profile, *rig, placement, fallen.reload->clip->speed,
                                                             groundBelow, drawnMagazine);
                    if (!fall)
                        continue;
                    // (the magazine's model as it starts: on the gun model's magazine bone, with the part's place
                    // there; it turns about its thin side as the profile measures, and tumbles a little)
                    const auto start = fall->start * part;
                    Drop drop;
                    drop.models = {magazine->model};
                    drop.origin = glm::vec3(start[3]);
                    drop.axes = glm::mat3(start);
                    drop.velocity = fall->velocity;
                    const auto seed = actor.id * 131u + fallen.reload->clip->id;
                    drop.spin = glm::normalize(glm::vec3(fall->start[1])) * glm::radians(fall->spin) +
                                glm::normalize(glm::vec3(fall->start[0])) *
                                    glm::radians((Hash01(seed, 7) - 0.5f) * 240.0f);
                    drop.ground = fall->ground;
                    drop.rest = RestHeight(magazine->model, MAGAZINE_REST);
                    drop.tick = fallen.start;
                    if (drawn != drawnModels.end() && drawn->second.obj)
                        drop.legs = LegCapsules(drawn->second);
                    drops[key] = std::move(drop);
                }
            }
            // (a shotgun's shells as its profile says each goes in: one in the left hand's fingers from a little before
            // it does, taken from the belt as the hand comes back from it, until it's in)
            for (const auto& clip : actor.clips)
            {
                if (clip.start > tick || tick >= clip.End() || !ReloadLogic::IsReloadName(clip.animation))
                    continue;
                const auto* animation = catalog->FindAnimation(clip.animation);
                const float duration = animation ? animation->duration : 0.0f;
                if (duration <= 0.0f)
                    continue;
                const auto profile =
                    Components::ReloadProfiles::Get(clip.animation, actor.models.front(), actor.weapon);
                if (!profile || profile->kind != Types::ReloadKind::Shells || profile->inserts.empty())
                    continue;
                const auto& inserts = profile->inserts;
                const auto now = ActorLogic::GetTimeInPlay(clip, duration, ActorLogic::GetPlayAt(clip, duration, tick), tick);
                for (std::size_t i = 0; i < inserts.size(); ++i)
                {
                    const auto before = i > 0 ? inserts[i - 1]
                                              : std::max(inserts[0] - (inserts.size() > 1 ? inserts[1] - inserts[0]
                                                                                           : SHELL_FIRST_FETCH),
                                                         0.0f);
                    const auto taken = before + (inserts[i] - before) * SHELL_TAKEN;
                    if (now < taken || now >= inserts[i])
                        continue;
                    const auto grown = std::clamp((now - taken) * duration * 1000.0f / SHELL_GROW_MS, 0.0f, 1.0f);
                    state.handShell = 0.3f + 0.7f * grown * grown * (3.0f - 2.0f * grown);
                }
            }
            for (const auto& clip : actor.clips)
            {
                if (clip.start > tick)
                    continue;
                const auto* animation = catalog->FindAnimation(clip.animation);
                const float duration = animation ? animation->duration : 0.0f;
                if (duration <= 0.0f)
                    continue;
                if (measured && clip.animation.find("reload") != std::string::npos)
                    continue;
                // a reload's magazine (a knife's and a crossbow's have none; a launcher's rocket waits for its profile,
                // as it was fired rather than dropped)
                if (magazine && clip.animation.find("reload") != std::string::npos &&
                    clip.animation.find("knife") == std::string::npos &&
                    clip.animation.find("crossbow") == std::string::npos && !IsLauncher(actor.weapon))
                {
                    const auto profile = Components::ReloadProfiles::Get(clip.animation, actor.models.front(),
                                                                         actor.weapon);
                    if (profile && profile->kind == Types::ReloadKind::None &&
                        profile->kindSource != Types::ReloadSource::None)
                        continue;
                    const auto out = ClipTick(clip, duration, profile && profile->out ? profile->out->time : 0.25f);
                    const auto in = ClipTick(clip, duration, profile && profile->in ? profile->in->time : 0.65f);
                    if (tick >= out)
                    {
                        state.magazineOut |= tick < in;
                        record({actor.id, clip.id, 0}, out, {magazine->model}, RestHeight(magazine->model, MAGAZINE_REST));
                    }
                    // (the new one: in the left hand from a little after the old one leaves (taken from the vest), then
                    // into the gun over the last moment before it goes in)
                    if (in > out)
                    {
                        const auto span = static_cast<float>(in - out);
                        const auto inHand = out + static_cast<std::uint32_t>(span * 0.4f);
                        const auto goingIn = std::max(inHand, in - static_cast<std::uint32_t>(std::min(250.0f, span * 0.3f)));
                        if (tick >= inHand && tick < in)
                            state.handMagazine = HandMagazine{
                                magazine, tick <= goingIn ? 0.0f
                                                          : static_cast<float>(tick - goingIn) /
                                                                static_cast<float>(std::max<std::uint32_t>(in - goingIn, 1))};
                    }
                    continue;
                }
                // a death's gun: dropped as the death begins (the rule), held in the dead hand (Hold), or as the
                // animation has it; not once a clip after it has started (the actor up again). A death of Call of
                // Duty 4's or Modern Warfare 2's has nowhere for it to go until it is dropped (those games took the
                // gun out of the hand as the death began, and their animations leave its bone adrift, the gun
                // shaking in the air beside the body): held until then
                if (!IsDeath(clip, animation) || std::ranges::any_of(actor.clips, [&](const auto& other) {
                        return other.start > clip.start && other.start <= tick;
                    }))
                    continue;
                const bool adrift = clip.animation.starts_with("cod4_") || clip.animation.starts_with("mw2_") ||
                                    clip.animation.starts_with("mw3_");
                if (clip.deathGun == 1)
                {
                    state.gunHeld = true;
                    continue;
                }
                // (3: as the animation has it. The game takes the gun from a player as it dies, and the animations
                // weren't made with it: it hangs by the body, twitching, then lies somewhere)
                if (clip.deathGun == 3)
                    continue;
                // (when: where the animation says the gun is let go, its dropgun notetrack; else as it starts)
                auto release = clip.start;
                for (const auto& note : GetAnimationNotetracks(clip.animation))
                    if (note.name.find("dropgun") != std::string::npos || note.name.find("drop_gun") != std::string::npos)
                    {
                        release = ClipTick(clip, duration, note.time);
                        break;
                    }
                if (tick < release)
                {
                    state.gunHeld = adrift;
                    continue;
                }
                state.gunDropped = true;
                const std::tuple<std::uint32_t, std::uint32_t, int> key{actor.id, clip.id, 1};
                live.insert(key);
                const auto generation = Components::Actors::GetGeneration();
                if (const auto found = drops.find(key); found != drops.end() && found->second.generation == generation)
                    continue;
                // (from where the animation has the gun's bone as it is let go, where the actor stood then: the same
                // wherever the playhead comes from)
                const auto poseAt = [&](std::uint32_t when) -> std::optional<std::pair<glm::mat4, glm::vec3>> {
                    const auto seconds = static_cast<float>(when - clip.start) / 1000.0f * clip.speed + clip.offset;
                    const auto pose = GetAnimationPose(clip.animation, actor.models.front(),
                                                       std::clamp(seconds / duration, 0.0f, 1.0f));
                    if (!pose)
                        return std::nullopt;
                    std::optional<std::size_t> gun, wrist;
                    for (std::size_t b = 0; b < pose->names.size(); ++b)
                        if (pose->names[b] == "tag_weapon_right")
                            gun = b;
                        else if (pose->names[b] == "j_wrist_ri")
                            wrist = b;
                    if (!gun)
                        return std::nullopt;
                    const auto stood = PlaceActor(actor, when);
                    const auto world = glm::translate(glm::mat4(1.0f), stood.position) *
                                       glm::mat4(MathUtils::AnglesToAxis(glm::vec3(0.0f, stood.yaw, 0.0f)));
                    return std::pair(world * PoseLogic::GetTransform(*pose, *gun),
                                     glm::vec3(world * glm::vec4(pose->positions[wrist.value_or(*gun)], 1.0f)));
                };
                const auto left = poseAt(release);
                if (!left)
                    continue;
                Drop drop;
                AddWeapon(drop.models, actor.weapon, actor.attachments, actor.camo, "tag_weapon_right");
                if (drop.models.empty())
                    continue;
                drop.origin = glm::vec3(left->first[3]);
                drop.axes = glm::mat3(glm::normalize(glm::vec3(left->first[0])), glm::normalize(glm::vec3(left->first[1])),
                                      glm::normalize(glm::vec3(left->first[2])));
                float axis[3][3]{};
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        axis[i][j] = drop.axes[i][j];
                drop.angles = AxisToAngles(axis);
                // (it goes on the way the hand was going, kept to a hand's speed, with a tumble that is the same each
                // time for the same death)
                constexpr std::uint32_t MOMENT = 50;
                glm::vec3 velocity{0.0f};
                if (const auto after = poseAt(release + MOMENT))
                    velocity = (after->second - left->second) * (1000.0f / static_cast<float>(MOMENT));
                if (glm::length(velocity) > 150.0f)
                    velocity = glm::normalize(velocity) * 150.0f;
                const auto seed = actor.id * 131u + clip.id + 977u;
                // (let go, not thrown: mostly the way the hand was going, a little up and out from the body so it
                // clears the legs, and to one side or the other; it turns over slowly, more about its length's
                // sides than along it, until the ground takes over)
                const auto stoodAt = PlaceActor(actor, release).position;
                auto out = glm::vec3(glm::vec2(drop.origin - stoodAt), 0.0f);
                out = glm::length(out) > 1.0f ? glm::normalize(out) : drop.axes[0];
                drop.velocity = velocity * 0.7f + glm::vec3(0.0f, 0.0f, 30.0f + Hash01(seed, 7) * 30.0f) +
                                out * (35.0f + Hash01(seed, 8) * 30.0f) +
                                glm::cross(out, glm::vec3(0.0f, 0.0f, 1.0f)) * ((Hash01(seed, 1) - 0.5f) * 60.0f);
                const auto spinAxis =
                    glm::normalize(drop.axes[1] * (Hash01(seed, 3) - 0.5f) * 2.0f + drop.axes[2] * (Hash01(seed, 4) - 0.5f) * 2.0f +
                                   drop.axes[0] * ((Hash01(seed, 2) - 0.5f) * 0.6f) + glm::vec3(0.0f, 0.0f, 0.05f));
                drop.spin = spinAxis * glm::radians(140.0f + Hash01(seed, 5) * 260.0f);
                drop.body = true;
                const auto hit = Functions::TraceMapSurface(drop.origin + glm::vec3(0.0f, 0.0f, 4.0f),
                                                            drop.origin - glm::vec3(0.0f, 0.0f, 400.0f));
                drop.ground = hit ? hit->point.z : PlaceActor(actor, release).position.z;
                drop.rest = RestHeight(drop.models.front(), 1.5f);
                drop.tick = release;
                drop.generation = generation;
                // (its legs as they are, when that is as it lets go)
                if (tick - release <= 100 && drawn != drawnModels.end() && drawn->second.obj)
                    drop.legs = LegCapsules(drawn->second);
                drops[key] = std::move(drop);
            }
            // (those of this actor whose clip has gone, or the playhead went back before, go; and its oldest magazines
            // past the latest few)
            std::erase_if(drops, [&](const auto& entry) {
                return std::get<0>(entry.first) == actor.id && !live.contains(entry.first);
            });
            std::vector<std::pair<std::uint32_t, std::tuple<std::uint32_t, std::uint32_t, int>>> magazines;
            for (const auto& [key, drop] : drops)
                if (std::get<0>(key) == actor.id && std::get<2>(key) == 0)
                    magazines.emplace_back(drop.tick, key);
            std::ranges::sort(magazines, std::greater<>{}, &decltype(magazines)::value_type::first);
            for (std::size_t i = MAX_DROPPED_MAGAZINES; i < magazines.size(); ++i)
                drops.erase(magazines[i].second);
            return state;
        }

        // A drop at a time after it left, as a thing thrown falls: it goes on the way it was going under gravity,
        // tumbling, and where any of it would go into the ground it's lifted out, bounces a little (less each time),
        // slides to a stop and turns onto its side to lie there. Stepped from when it left (the same each time for
        // the same time, so scrubbing shows the same fall), up to SETTLE_SECONDS, when it's lying still.
        constexpr float DROP_STEP = 1.0f / 120.0f, SETTLE_SECONDS = 2.5f;
        constexpr float BOUNCE = 0.3f, BOUNCE_MIN = 30.0f, IMPACT_FRICTION = 0.55f, GROUND_FRICTION = 5.0f;
        constexpr float IMPACT_FLIP = 0.12f;  // radians a second it turns for each unit a second it was going along
        constexpr float LEG_BOUNCE = 0.25f, LEG_FRICTION = 0.8f;
        // A dropped gun falls as a solid thing: a box as large as the model, with the weight spread through it. It
        // goes on the way it was thrown and turning as it was; where a corner of it meets the ground (or one of its
        // actor's legs) it is knocked back from there, which is what tips and tumbles it: landing on its muzzle
        // it falls over onto its side, landing flat it stays. The ground holds what slides over it, and once it is
        // still for a moment it is left there. Stepped from when it left, as SimulateDrop is.
        constexpr float BODY_SETTLE_SECONDS = 5.0f;
        std::pair<glm::vec3, glm::mat3> SimulateBody(const Drop& drop, const Bounds& bounds, float seconds)
        {
            constexpr float STEP = 1.0f / 240.0f;
            constexpr float RESTITUTION = 0.32f, BOUNCE_SPEED = 45.0f, FRICTION = 0.55f;
            constexpr float AIR_TURN_DRAG = 0.15f, GROUND_TURN_DRAG = 2.5f, GROUND_DRAG = 1.2f;
            constexpr float STILL_SPEED = 6.0f, STILL_TURN = 0.8f, STILL_FOR = 0.3f, FLAT = 0.6f;
            constexpr float LEG_RESTITUTION = 0.2f, LEG_FRICTION = 0.3f;
            const auto centre = (bounds.mins + bounds.maxs) * 0.5f;
            const auto half = glm::max((bounds.maxs - bounds.mins) * 0.5f, glm::vec3(0.3f));
            const auto size = half * 2.0f;
            // (of a box of one unit of mass; none of it so thin that it spins like a needle)
            auto inertia = glm::vec3(size.y * size.y + size.z * size.z, size.x * size.x + size.z * size.z,
                                     size.x * size.x + size.y * size.y) /
                           12.0f;
            inertia = glm::max(inertia, glm::vec3(std::max({inertia.x, inertia.y, inertia.z}) * 0.08f));
            const auto inverseInertia = 1.0f / inertia;
            std::array<glm::vec3, 8> corners{};
            for (int corner = 0; corner < 8; ++corner)
                corners[corner] = glm::vec3((corner & 1) ? half.x : -half.x, (corner & 2) ? half.y : -half.y,
                                            (corner & 4) ? half.z : -half.z);
            auto turn = glm::normalize(glm::quat_cast(drop.axes));
            auto position = drop.origin + turn * centre;  // its middle
            auto velocity = drop.velocity;
            auto spin = drop.spin;
            float still = 0.0f;
            bool asleep = false;
            const auto until = std::min(seconds, BODY_SETTLE_SECONDS);
            const auto whole = static_cast<int>(until / STEP);
            for (int stepped = 0; stepped <= whole && !asleep; ++stepped)
            {
                const auto step = stepped < whole ? STEP : until - static_cast<float>(whole) * STEP;
                if (step <= 1e-6f)
                    break;
                velocity.z -= DROP_GRAVITY * step;
                position += velocity * step;
                if (const auto angle = glm::length(spin) * step; angle > 1e-6f)
                    turn = glm::normalize(glm::angleAxis(angle, glm::normalize(spin)) * turn);
                const auto axes = glm::mat3_cast(turn);
                const auto turned = [&](const glm::vec3& torque) {
                    return axes * (inverseInertia * (glm::transpose(axes) * torque));
                };
                // knocked back where a point of it meets something, along that thing's way out, and held by it
                // across that way
                const auto meet = [&](const glm::vec3& arm, const glm::vec3& out, float restitution, float friction) {
                    const auto at = velocity + glm::cross(spin, arm);
                    const auto into = glm::dot(at, out);
                    if (into >= 0.0f)
                        return;
                    const auto give = 1.0f + glm::dot(out, glm::cross(turned(glm::cross(arm, out)), arm));
                    const auto push = -(1.0f + restitution) * into / give;
                    velocity += out * push;
                    spin += turned(glm::cross(arm, out * push));
                    const auto after = velocity + glm::cross(spin, arm);
                    const auto across = after - out * glm::dot(after, out);
                    const auto speed = glm::length(across);
                    if (speed < 1e-4f)
                        return;
                    const auto along = across / speed;
                    const auto slip = 1.0f + glm::dot(along, glm::cross(turned(glm::cross(arm, along)), arm));
                    const auto hold = std::min(speed / slip, friction * push);
                    velocity -= along * hold;
                    spin -= turned(glm::cross(arm, along * hold));
                };
                const glm::vec3 up(0.0f, 0.0f, 1.0f);
                bool touching = false;
                int resting = 0;
                for (int pass = 0; pass < 4; ++pass)
                    for (const auto& corner : corners)
                    {
                        const auto arm = axes * corner;
                        if (position.z + arm.z >= drop.ground)
                            continue;
                        touching = true;
                        const auto falling = -(velocity + glm::cross(spin, arm)).z;
                        meet(arm, up, pass == 0 && falling > BOUNCE_SPEED ? RESTITUTION : 0.0f, FRICTION);
                    }
                float deepest = 0.0f;
                for (const auto& corner : corners)
                {
                    const auto low = position.z + (axes * corner).z;
                    deepest = std::max(deepest, drop.ground - low);
                    resting += low < drop.ground + FLAT;
                }
                position.z += deepest;
                // (off its actor's legs, where they were as it left)
                for (const auto& leg : drop.legs)
                {
                    const auto segment = leg.to - leg.from;
                    const auto length2 = glm::dot(segment, segment);
                    for (const auto& corner : corners)
                    {
                        const auto arm = axes * corner;
                        const auto point = position + arm;
                        const auto along = length2 > 1e-6f
                                               ? std::clamp(glm::dot(point - leg.from, segment) / length2, 0.0f, 1.0f)
                                               : 0.0f;
                        auto out = point - (leg.from + segment * along);
                        const auto distance = glm::length(out);
                        if (distance >= leg.radius || distance < 1e-4f)
                            continue;
                        out /= distance;
                        // (lying on the ground, only sideways: the ground and a boot don't push it back and forth)
                        if (touching)
                        {
                            out.z = 0.0f;
                            if (glm::length(out) < 0.2f)
                                continue;
                            out = glm::normalize(out);
                        }
                        meet(arm, out, LEG_RESTITUTION, LEG_FRICTION);
                        position += out * (leg.radius - distance);
                    }
                }
                if (touching)
                {
                    const auto slow = std::max(0.0f, 1.0f - GROUND_DRAG * step);
                    velocity.x *= slow;
                    velocity.y *= slow;
                    spin *= std::max(0.0f, 1.0f - GROUND_TURN_DRAG * step);
                    // (still, and lying on three of its corners or more: left there)
                    still = glm::length(velocity) < STILL_SPEED && glm::length(spin) < STILL_TURN && resting >= 3
                                ? still + step
                                : 0.0f;
                    asleep = still >= STILL_FOR;
                }
                else
                {
                    spin *= std::max(0.0f, 1.0f - AIR_TURN_DRAG * step);
                    still = 0.0f;
                }
            }
            const auto axes = glm::mat3_cast(turn);
            return {position - axes * centre, axes};
        }

        std::pair<glm::vec3, glm::mat3> SimulateDrop(const Drop& drop, float seconds)
        {
            const auto bounds = ModelBounds(drop.models.front());
            if (drop.body && bounds)
                return SimulateBody(drop, *bounds, seconds);
            const auto lift = [&](const glm::mat3& axes, const glm::vec3& at) {
                return bounds ? LiftAbove(*bounds, axes, at, drop.ground)
                              : std::max(drop.ground + drop.rest - at.z, 0.0f);
            };
            // (points over its bounds, what goes into a leg: its corners, and between them along and up it)
            std::vector<glm::vec3> points;
            if (bounds && !drop.legs.empty())
                for (const auto x : {bounds->mins.x, (bounds->mins.x + bounds->maxs.x) * 0.5f, bounds->maxs.x})
                    for (const auto y : {bounds->mins.y, bounds->maxs.y})
                        for (const auto z : {bounds->mins.z, (bounds->mins.z + bounds->maxs.z) * 0.5f, bounds->maxs.z})
                            points.emplace_back(x, y, z);
            auto position = drop.origin;
            auto velocity = drop.velocity;
            auto spin = drop.spin;
            auto turn = glm::normalize(glm::quat_cast(drop.axes));
            bool landed = false;
            const auto until = std::min(seconds, SETTLE_SECONDS);
            // (whole steps, the same ones each time, then what is left of the last: so it moves every frame however
            // slowly the film plays, not once a step)
            const auto whole = static_cast<int>(until / DROP_STEP);
            for (int stepped = 0; stepped <= whole; ++stepped)
            {
                const auto step = stepped < whole ? DROP_STEP : until - static_cast<float>(whole) * DROP_STEP;
                if (step <= 1e-6f)
                    break;
                velocity.z -= DROP_GRAVITY * step;
                position += velocity * step;
                if (const auto angle = glm::length(spin) * step; angle > 1e-5f)
                    turn = glm::normalize(glm::angleAxis(angle, glm::normalize(spin)) * turn);
                auto axes = glm::mat3_cast(turn);
                if (const auto under = lift(axes, position); under > 0.0f)
                {
                    position.z += under;
                    if (velocity.z < 0.0f)
                    {
                        // (catching on the ground as it hits it, it flips over the way it was going; only as it hits:
                        // lying there it's still)
                        const bool hit = -velocity.z >= BOUNCE_MIN;
                        velocity.z = -velocity.z * BOUNCE;
                        if (velocity.z < BOUNCE_MIN)
                            velocity.z = 0.0f;
                        const glm::vec3 along(velocity.x, velocity.y, 0.0f);
                        spin = spin * 0.5f +
                               (hit ? glm::cross(glm::vec3(0.0f, 0.0f, 1.0f), along) * IMPACT_FLIP : glm::vec3(0.0f));
                        velocity.x *= IMPACT_FRICTION;
                        velocity.y *= IMPACT_FRICTION;
                    }
                    landed = true;
                }
                // (off the legs: out of any it's gone into, bouncing off them a little; lying on the ground, only
                // sideways, so the ground and a boot don't push it back and forth)
                for (const auto& leg : drop.legs)
                {
                    float deepest = 0.0f;
                    glm::vec3 away{0.0f};
                    const auto segment = leg.to - leg.from;
                    const auto length2 = glm::dot(segment, segment);
                    for (const auto& point : points)
                    {
                        const auto p = position + axes * point;
                        const auto along =
                            length2 > 1e-6f ? std::clamp(glm::dot(p - leg.from, segment) / length2, 0.0f, 1.0f) : 0.0f;
                        const auto out = p - (leg.from + segment * along);
                        const auto distance = glm::length(out);
                        if (distance < leg.radius && leg.radius - distance > deepest)
                        {
                            deepest = leg.radius - distance;
                            away = distance > 1e-4f ? out / distance : glm::vec3(0.0f, 0.0f, 1.0f);
                        }
                    }
                    if (deepest <= 0.0f)
                        continue;
                    if (landed)
                    {
                        away.z = 0.0f;
                        if (glm::length(away) < 0.2f)
                        {
                            const auto middle = (leg.from + leg.to) * 0.5f;
                            away = glm::vec3(position.x - middle.x, position.y - middle.y, 0.0f);
                        }
                        if (glm::length(away) < 1e-4f)
                            continue;
                        away = glm::normalize(away);
                    }
                    // (on top of a leg, as a crouching one's thigh, it slides off it as off a rounded thing rather than
                    // lie there: the legs are where they were as it left, so they may not stay under it)
                    auto push = away;
                    if (!landed && away.z > 0.5f)
                    {
                        glm::vec3 side(away.x, away.y, 0.0f);
                        if (glm::length(side) < 0.2f)
                        {
                            const auto across = glm::cross(segment, glm::vec3(0.0f, 0.0f, 1.0f));
                            const auto middle = (leg.from + leg.to) * 0.5f;
                            side = glm::length(across) > 1e-4f
                                       ? glm::normalize(across) * (glm::dot(across, position - middle) >= 0.0f ? 1.0f : -1.0f)
                                       : glm::vec3(1.0f, 0.0f, 0.0f);
                        }
                        push = glm::normalize(glm::normalize(side) + glm::vec3(0.0f, 0.0f, 0.3f));
                    }
                    position += push * deepest;
                    if (const auto into = glm::dot(velocity, away); into < 0.0f)
                    {
                        velocity -= away * (into * (1.0f + LEG_BOUNCE));
                        velocity *= LEG_FRICTION;
                        spin *= 0.7f;
                    }
                }
                if (landed)
                {
                    // (on the ground: it slides to a stop, stops turning and lies on its side, the nearer one)
                    const auto slow = std::max(0.0f, 1.0f - GROUND_FRICTION * step);
                    velocity.x *= slow;
                    velocity.y *= slow;
                    spin *= slow;
                    const glm::vec3 forward = axes[0];
                    const auto yaw = std::atan2(forward.y, forward.x);
                    const auto side = axes[1].z >= 0.0f ? 1.0f : -1.0f;  // (its left up or down, the nearer roll)
                    const auto lying = glm::angleAxis(yaw, glm::vec3(0.0f, 0.0f, 1.0f)) *
                                       glm::angleAxis(side * glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f));
                    turn = glm::normalize(glm::slerp(turn, lying, std::min(1.0f, 6.0f * step)));
                }
            }
            auto axes = glm::mat3_cast(turn);
            position.z += lift(axes, position);
            return {position, axes};
        }

        // the drops, falling from where they left to the ground and lying there on their side
        void DrawDrops(std::uint32_t tick, const std::set<std::uint32_t>& shownActors)
        {
            std::erase_if(drops, [&](const auto& entry) { return !shownActors.contains(std::get<0>(entry.first)); });
            for (const auto& [key, drop] : drops)
            {
                const auto seconds = drop.settled ? std::max(SETTLE_SECONDS, BODY_SETTLE_SECONDS)
                                     : tick > drop.tick ? static_cast<float>(tick - drop.tick) / 1000.0f
                                                        : 0.0f;
                const auto [position, axes] = SimulateDrop(drop, seconds);
                float axis[3][3]{};
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        axis[i][j] = axes[i][j];
                const auto drawKey = 0x40000000u | ((std::get<0>(key) & 0xFFFFu) << 12) |
                                     ((std::get<1>(key) & 0x7FFu) << 1) | static_cast<std::uint32_t>(std::get<2>(key));
                drawing = Drawing::Prop;
                Draw(drawKey, drop.models, position, AxisToAngles(axis), 1.0f);
                drawing = Drawing::Game;
            }
        }

        // Where an actor's gun is drawn now, for its laser: in its hands (its own DObj), in its dead hand (drawn on its
        // own, HELD_KEY) or let go in a death (a drop of its own, the death's: drawn by DrawDrops' key)
        const Drawn* GunDrawn(std::uint32_t actorId, bool held, bool dropped)
        {
            std::uint32_t key = actorId;
            if (held)
                key = HELD_KEY | actorId;
            else if (dropped)
            {
                // (the latest death's gun: its drop has the highest clip)
                std::optional<std::tuple<std::uint32_t, std::uint32_t, int>> latest;
                for (const auto& [dropKey, drop] : drops)
                    if (std::get<0>(dropKey) == actorId && std::get<2>(dropKey) == 1 &&
                        (!latest || std::get<1>(dropKey) > std::get<1>(*latest)))
                        latest = dropKey;
                if (!latest)
                    return nullptr;
                key = 0x40000000u | ((std::get<0>(*latest) & 0xFFFFu) << 12) | ((std::get<1>(*latest) & 0x7FFu) << 1) |
                      static_cast<std::uint32_t>(std::get<2>(*latest));
            }
            const auto found = drawnModels.find(key);
            return found != drawnModels.end() && found->second.drawn ? &found->second : nullptr;
        }

        // An actor's feet as it moves, for its footsteps: each foot's lowest height above where it stands seen so far
        // (its height on the ground), whether it's lifted from it, and where the actor was the frame before
        struct Feet
        {
            std::array<float, 2> ground{};
            std::array<bool, 2> lifted{};
            std::array<bool, 2> seen{};
            glm::vec3 lastPosition{};
            std::uint32_t lastTick = 0;
        };
        std::map<std::uint32_t, Feet> actorFeet;

        // As a person or dog moves (playing on), each foot that comes down (back to its height on the ground after
        // lifting a few units) kicks up the map's footstep effect for the surface under it
        void PlayFootsteps(const Types::Actor& actor, const Drawn& drawn, glm::vec3 position, std::uint32_t tick)
        {
            constexpr float LIFT = 3.0f;     // up this far off its height on the ground, a foot is lifted
            constexpr float DOWN = 1.25f;    // and back within this, it has come down
            constexpr float MIN_SPEED = 25.0f;  // units a second the actor moves at least
            auto& feet = actorFeet[actor.id];
            const auto step = tick > feet.lastTick ? tick - feet.lastTick : 0u;
            const auto speed = step > 0 && feet.lastTick != 0
                                   ? glm::length(glm::vec2(position - feet.lastPosition)) * 1000.0f / static_cast<float>(step)
                                   : 0.0f;
            // (which way it goes, for the dust it kicks up behind it)
            const auto moved = glm::vec2(position - feet.lastPosition);
            feet.lastPosition = position;
            feet.lastTick = tick;
            if (!actor.footsteps || footstepEffects.empty())
                return;
            constexpr std::array<std::array<const char*, 2>, 2> BONES{{{"j_ball_le", "j_ankle_le"},
                                                                       {"j_ball_ri", "j_ankle_ri"}}};
            for (std::size_t foot = 0; foot < 2; ++foot)
            {
                float axis[3][3]{}, origin[3]{};
                if (!GetTag(drawn, BONES[foot][0], axis, origin) && !GetTag(drawn, BONES[foot][1], axis, origin))
                    continue;
                const auto height = origin[2] - position.z;
                // (its height on the ground: the lowest it has been, rising slowly back toward it so a slope or a
                // crouch doesn't keep it from stepping)
                if (!feet.seen[foot])
                {
                    feet.seen[foot] = true;
                    feet.ground[foot] = height;
                }
                feet.ground[foot] = std::min(feet.ground[foot] + 0.02f, height);
                if (height > feet.ground[foot] + LIFT)
                    feet.lifted[foot] = true;
                else if (feet.lifted[foot] && height < feet.ground[foot] + DOWN)
                {
                    feet.lifted[foot] = false;
                    if (speed < MIN_SPEED || step > 250)
                        continue;
                    // the ground under it, and its surface
                    const glm::vec3 at(origin[0], origin[1], origin[2]);
                    const auto hit = Functions::TraceMapSurface(at + glm::vec3(0.0f, 0.0f, 12.0f),
                                                                at - glm::vec3(0.0f, 0.0f, 36.0f));
                    if (!hit || hit->surface >= footstepEffects.size() || !footstepEffects[hit->surface])
                        continue;
                    float facing[3][3]{};
                    AimAxis(facing, hit->normal);
                    const float ground[3] = {hit->point.x, hit->point.y, hit->point.z};
                    // More, Medium and Heavy: the dust a wheel kicks up from that ground as it goes slowly (the RC-XD's,
                    // of dust, snow or concrete; none on water), laid along the way it goes; Heavy also as a wheel
                    // turning sharply throws it, and the footstep again beside it
                    if (actor.footstepDust < 2)
                        continue;
                    const auto kind = Components::KillstreakLogic::GetTreadSurface(hit->surface);
                    if (!kind.empty() && Components::KillstreakLogic::GetSurfaceName(hit->surface) != "water")
                    {
                        float along[3][3]{};
                        const auto way = glm::length(moved) > 0.01f ? glm::normalize(moved)
                                                                    : glm::vec2(std::cos(glm::radians(actor.yaw)),
                                                                                std::sin(glm::radians(actor.yaw)));
                        AimAxis(along, glm::vec3(way, 0.0f));
                        std::vector<std::string_view> suffixes{"_slow"};
                        if (actor.footstepDust >= 3)
                            suffixes.push_back("_peel");
                        for (const auto suffix : suffixes)
                            if (const auto def =
                                    effectDefs.find(std::format("vehicle/treadfx/fx_treadfx_rcbomb_{}{}", kind, suffix));
                                def != effectDefs.end())
                                PlayEffect(def->second, ground, along);
                    }
                    if (actor.footstepDust >= 3)
                    {
                        const float beside[3] = {ground[0] + 3.0f, ground[1] - 2.0f, ground[2]};
                        PlayEffect(footstepEffects[hit->surface], beside, facing);
                    }
                }
            }
        }

        // a shot of the actor's gun: its flash and sound at its muzzle, its casing from its ejection port, and its
        // bullet: a tracer to what it hits, and an impact there
        void Fire(const Types::Actor& actor, const Drawn& drawn, const Types::ActorEvent& event, std::uint32_t shot)
        {
            const auto info = weaponInfo.find(actor.weapon);
            if (info == weaponInfo.end() || !info->second.def)
                return;
            const auto def = info->second.def;
            const void* flash = *reinterpret_cast<const void* const*>(def + WEAPDEF_WORLD_FLASH);
            const char* sound = *reinterpret_cast<const char* const*>(def + WEAPDEF_FIRE_SOUND);
            for (const auto& name : actor.attachments)
            {
                const auto attachment = std::ranges::find(info->second.attachments, name, &WeaponAttachmentInfo::name);
                if (attachment == info->second.attachments.end())
                    continue;
                if (const auto own = *reinterpret_cast<const void* const*>(attachment->unique + UNIQUE_WORLD_FLASH))
                    flash = own;
                const auto ownSound = *reinterpret_cast<const char* const*>(attachment->unique + UNIQUE_FIRE_SOUND);
                if (*reinterpret_cast<const std::int32_t*>(attachment->unique + UNIQUE_SOUND_OVERRIDES) && ownSound &&
                    *ownSound)
                    sound = ownSound;
            }
            float axis[3][3]{}, origin[3]{};
            if (GetTag(drawn, "tag_flash", axis, origin))
            {
                const auto hit = HitShootTarget(actor, origin);
                if (hit)
                    AimAxis(axis, *hit - glm::vec3(origin[0], origin[1], origin[2]));
                PlayEffect(flash, origin, axis);
                PlaySound(sound, origin);
                FireBullet(actor, drawn, event, shot, glm::vec3(origin[0], origin[1], origin[2]),
                           glm::vec3(axis[0][0], axis[0][1], axis[0][2]), hit, sound);
            }
            if (GetTag(drawn, "tag_brass", axis, origin))
                PlayEffect(*reinterpret_cast<const void* const*>(def + WEAPDEF_WORLD_SHELL), origin, axis);
        }

        // A shot of a killstreak's guns: each one's muzzle flash and its weapon's sound, at its muzzle (its weapon's
        // world flash, else a heavy machine gun's; the guns of a killstreak whose weapon the game hasn't loaded fire as
        // an LMG does)
        void FireKillstreak(const Components::KillstreakLogic::Info& info, const Drawn& drawn)
        {
            const std::uint8_t* def = nullptr;
            for (const std::string_view name : {info.weapon, std::string_view("lsat_mp"), std::string_view("mk48_mp"),
                                                std::string_view("hamr_mp")})
                if (const auto found = weaponDefs.find(name); !name.empty() && found != weaponDefs.end())
                {
                    def = found->second;
                    break;
                }
            static std::set<std::string_view> told;
            if (told.insert(info.name).second)
                LOG_DEBUG("T6: the {} fires as {}", info.name, def ? "its weapon (or an LMG)" : "nothing loaded");
            const void* flash = def ? *reinterpret_cast<const void* const*>(def + WEAPDEF_WORLD_FLASH) : nullptr;
            const char* sound = def ? *reinterpret_cast<const char* const*>(def + WEAPDEF_FIRE_SOUND) : nullptr;
            // (most killstreaks' weapons fire without a sound of their own, the game playing a loop instead: an LMG's)
            if (!sound || !*sound)
                for (const auto name : {"lsat_mp", "mk48_mp", "hamr_mp"})
                    if (const auto found = weaponDefs.find(std::string_view(name)); found != weaponDefs.end())
                        if (const auto own = *reinterpret_cast<const char* const*>(found->second + WEAPDEF_FIRE_SOUND);
                            own && *own)
                        {
                            sound = own;
                            break;
                        }
            for (const auto& gun : info.guns)
            {
                const void* own = flash;
                if (!own && !gun.flashEffect.empty())
                    if (const auto found = effectDefs.find(gun.flashEffect); found != effectDefs.end())
                        own = found->second;
                const std::string tag(gun.flash.empty() ? std::string_view("tag_flash") : gun.flash);
                float axis[3][3]{}, origin[3]{};
                if (!GetTag(drawn, tag.c_str(), axis, origin))
                    continue;
                PlayEffect(own, origin, axis);
                PlaySound(sound, origin);
            }
        }

        void PlayEvent(const Types::Actor& actor, const Drawn& drawn, const Types::ActorEvent& event, std::uint32_t shot)
        {
            switch (event.type)
            {
                case Types::ActorEventType::Fire:
                    if (const auto killstreak = Components::KillstreakLogic::FindByModels(actor.models))
                        FireKillstreak(Components::KillstreakLogic::Get(*killstreak), drawn);
                    else
                        Fire(actor, drawn, event, shot);
                    break;
                case Types::ActorEventType::Hit:
                case Types::ActorEventType::Effect:
                {
                    const bool hit = event.type == Types::ActorEventType::Hit;
                    const auto name = event.effect.empty() ? (hit ? std::string(DEFAULT_HIT_EFFECT) : std::string())
                                                           : event.effect;
                    // (another game's name, as the death's blood a Hit dies with: BO2's without its _mp, else its
                    // blood)
                    auto def = effectDefs.find(name);
                    if (def == effectDefs.end() && name.ends_with("_mp"))
                        def = effectDefs.find(std::string_view(name).substr(0, name.size() - 3));
                    // (Black Ops' killstreak effects BO2 hasn't: its nearest)
                    if (def == effectDefs.end())
                    {
                        static const std::map<std::string, std::string, std::less<>> NEAREST{
                            {"maps/mp_maps/fx_mp_exp_rc_bomb", "weapon/qr_drone/fx_exp_qr_drone"},
                            {"explosions/fx_grenadeexp_default", "weapon/qr_drone/fx_exp_qr_drone"},
                            {"weapon/grenade/fx_spark_disabled_weapon_lg", "weapon/grenade/fx_spark_disabled_rc_car"},
                        };
                        if (const auto nearest = NEAREST.find(name); nearest != NEAREST.end())
                            def = effectDefs.find(nearest->second);
                    }
                    if (def == effectDefs.end() && hit)
                        def = effectDefs.find(DEFAULT_HIT_EFFECT);
                    if (def == effectDefs.end())
                    {
                        LOG_DEBUG("T6: actor {}'s event has the effect {}, which the game hasn't", actor.id, name);
                        break;
                    }
                    const auto tag = event.tag.empty() ? (hit ? DEFAULT_HIT_TAG : DEFAULT_EFFECT_TAG) : event.tag.c_str();
                    float axis[3][3]{}, origin[3]{};
                    if (!GetTag(drawn, tag, axis, origin))
                    {
                        // (a bone not found, as on a DObj made this frame: at the actor's chest, facing up)
                        const auto entity = GetEntity(drawn.handle);
                        if (!entity)
                            break;
                        std::memcpy(origin, entity->pose.origin, sizeof(origin));
                        origin[2] += hit ? 48.0f : 0.0f;
                        axis[0][2] = 1.0f;
                        axis[1][1] = 1.0f;
                        axis[2][0] = -1.0f;
                        LOG_DEBUG("T6: actor {}'s bone {} not found for its event; played at its place", actor.id, tag);
                    }
                    // (as many plays as the event says, at its size: the game's blood is thin)
                    const auto plays = std::clamp(event.strength, 1u, 8u);
                    const auto scale = std::clamp(event.scale, 0.1f, 6.0f);
                    for (std::uint32_t play = 0; play < plays; ++play)
                        PlayEffect(def->second, origin, axis, scale);
                    Components::SceneExport::Get().ObserveIrisEffect(name, CopyPoint(origin), CopyPoint(axis[0]),
                                                                      CopyPoint(axis[2]), scale);
                    break;
                }
                default:
                    break;
            }
        }
        // The scene's effects (Add Effect..., on their own, not an actor's): each play of its bar spawned as the
        // timeline passes its begin, from as far back as the playhead is into it; one that loops kept (FX_SpawnEffect)
        // and killed at its play's end, one that plays once let go to end by itself. What was spawned for one ends at
        // once when it changes, is hidden or deleted, and when the playhead jumps (then what is on is spawned again).
        struct SceneEffect
        {
            Types::Actor actor;                                                             // as its plays were spawned
            std::map<std::uint32_t, std::pair<std::int32_t, ActorLogic::EffectPlay>> kept;  // by begin
            std::set<std::uint32_t> begun;  // the begins of the plays spawned since the last jump
        };
        std::map<std::uint32_t, SceneEffect> sceneEffects;
        std::optional<std::uint32_t> sceneEffectsTick;

        void KillEffect(std::int32_t handle, bool immediately)
        {
            typedef void(__cdecl * FX_KillEffect_t)(std::int32_t localClientNum, std::int32_t handle,
                                                    std::int32_t immediately);
            if (handle)
                reinterpret_cast<FX_KillEffect_t>(GetGameAddresses().FX_KillEffect())(0, handle, immediately ? 1 : 0);
        }

        void EndSceneEffect(SceneEffect& effect, bool cut)
        {
            for (const auto& [begin, kept] : effect.kept)
                KillEffect(kept.first, cut);
            effect.kept.clear();
            effect.begun.clear();
        }

        // an effect in the world, from msecBegin; kept: its handle, to kill (else let go, 0)
        std::int32_t SpawnWorldEffect(const void* def, const float (&origin)[3], const float (&axis)[3][3],
                                      std::int32_t msecBegin, bool keep)
        {
            if (!def)
                return 0;
            if (!keep)
            {
                typedef std::int32_t(__cdecl * FX_PlayOrientedEffect_t)(std::int32_t localClientNum, const void* def,
                                                                        std::int32_t startTime, const float* origin,
                                                                        const float(*axis)[3], float scale,
                                                                        std::int32_t);
                reinterpret_cast<FX_PlayOrientedEffect_t>(GetGameAddresses().FX_PlayOrientedEffect())(
                    0, def, msecBegin, origin, axis, 1.0f, 0);
                return 0;
            }
            const auto system = *reinterpret_cast<void* const*>(GetGameAddresses().fx_system());
            if (!system)
                return 0;
            typedef std::int32_t(__cdecl * FX_SpawnEffect_t)(
                void* system, const void* def, std::int32_t msecBegin, const float* origin, const float(*axis)[3],
                std::uint32_t dobjHandle, std::uint32_t bone, std::uint32_t sortOrder, std::uint32_t owner,
                std::uint32_t markEntnum, const float* offset, std::int32_t, std::int32_t, std::int32_t, float scale,
                std::int32_t);
            // (no DObj, bone, sort order or owner: one of the world's, as the game's playfx spawns it)
            static constexpr float NO_OFFSET[3] = {};
            return reinterpret_cast<FX_SpawnEffect_t>(GetGameAddresses().FX_SpawnEffect())(
                system, def, msecBegin, origin, axis, 0x7FF, 0x1FF, 0xFF, 0, 0x3FF, NO_OFFSET, 0, 0, -1, 1.0f, 0);
        }

        void PlaySceneEffects(std::uint32_t tick)
        {
            const auto catalog = Components::Actors::GetCatalog();
            const auto cg = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().cgArray());
            if (!catalog || !cg)
                return;
            const auto time = *reinterpret_cast<const std::int32_t*>(cg + 0x4808C);
            const bool jumped =
                !sceneEffectsTick || tick < *sceneEffectsTick || tick - *sceneEffectsTick > MAX_EVENT_STEP;
            sceneEffectsTick = tick;

            // gone, hidden or changed: what it spawned ends at once; after a jump all of it does
            for (auto it = sceneEffects.begin(); it != sceneEffects.end();)
            {
                const auto actor = std::ranges::find(scene, it->first, &Types::Actor::id);
                const auto& was = it->second.actor;
                if (actor == scene.end() || actor->hidden || actor->effect != was.effect ||
                    actor->position != was.position || actor->yaw != was.yaw)
                {
                    EndSceneEffect(it->second, true);
                    it = sceneEffects.erase(it);
                    continue;
                }
                if (jumped)
                    EndSceneEffect(it->second, true);
                ++it;
            }

            for (const auto& actor : scene)
            {
                if (!actor.effect || actor.hidden)
                    continue;
                const auto def = effectDefs.find(actor.effect->name);
                const auto info = catalog->effectInfo.find(actor.effect->name);
                if (def == effectDefs.end() || info == catalog->effectInfo.end())
                    continue;
                auto& state = sceneEffects[actor.id];
                state.actor = actor;

                // its looping plays that are over end, their particles let finish (or cut at once at the bar's end)
                for (auto it = state.kept.begin(); it != state.kept.end();)
                {
                    const auto& [handle, play] = it->second;
                    if (tick < play.end && tick >= play.begin)
                    {
                        ++it;
                        continue;
                    }
                    KillEffect(handle, play.cut);
                    it = state.kept.erase(it);
                }

                // facing its way: its x axis where it fires, as the game's angles turn it
                const auto turned =
                    MathUtils::AnglesToAxis(glm::vec3(actor.effect->pitch, actor.yaw, actor.effect->roll));
                float axis[3][3];
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        axis[i][j] = turned[i][j];
                const float origin[3] = {actor.position.x, actor.position.y, actor.position.z};
                for (const auto& play : ActorLogic::GetEffectPlays(actor, info->second, tick))
                {
                    if (!state.begun.insert(play.begin).second)
                        continue;
                    const auto msecBegin =
                        time - static_cast<std::int32_t>(std::min(tick - play.begin, ActorLogic::MAX_EFFECT_CATCH_UP));
                    const auto handle = SpawnWorldEffect(def->second, origin, axis, msecBegin, play.kept);
                    if (!play.kept || handle)
                        Components::SceneExport::Get().ObserveIrisEffect(actor.effect->name, CopyPoint(origin),
                                                                          CopyPoint(axis[0]), CopyPoint(axis[2]), 1.0f);
                    if (play.kept && handle)
                        state.kept[play.begin] = {handle, play};
                }
            }
        }

        // What a killstreak's Fire events drop (Components::DropLogic, as Black Ops'): the supply drone's care package,
        // falling to the ground and staying there, and the Lightning Strike's bombs bursting where they land. Kept
        // only so the ground isn't looked for every frame: worked out again as the actors change; the plays begun
        // start again after a jump of the timeline.
        struct FiredDrops
        {
            std::uint32_t generation = 0;  // of core's actors
            std::vector<Components::DropLogic::Drop> drops;
            std::set<std::pair<std::uint32_t, std::size_t>> begun;  // by shot and play
            bool seen = false;
        };
        std::map<std::pair<std::uint32_t, std::uint32_t>, FiredDrops> firedDrops;  // by actor and event
        std::optional<std::uint32_t> firedDropsTick;
        constexpr std::uint32_t FIRED_DROP_KEY = 0x80000000u;  // | the actor, the event and the shot

        void ForgetFiredDrops()
        {
            firedDrops.clear();
            firedDropsTick.reset();
        }

        void PlayFiredDrops(std::uint32_t tick)
        {
            namespace Killstreaks = Components::KillstreakLogic;
            namespace Drops = Components::DropLogic;
            const auto cg = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().cgArray());
            if (!cg)
                return;
            const auto time = *reinterpret_cast<const std::int32_t*>(cg + 0x4808C);
            const bool jumped = !firedDropsTick || tick < *firedDropsTick || tick - *firedDropsTick > MAX_EVENT_STEP;
            firedDropsTick = tick;
            const auto generation = Components::Actors::GetGeneration();
            const auto trace = [](glm::vec3 from, glm::vec3 to) -> std::optional<Drops::Hit> {
                if (const auto hit = Functions::TraceMapSurface(from, to))
                    return Drops::Hit{hit->point, hit->normal};
                return std::nullopt;
            };
            for (auto& [key, fired] : firedDrops)
                fired.seen = false;
            for (const auto& actor : scene)
            {
                const auto killstreak = Killstreaks::FindByModels(actor.models);
                if (!killstreak || actor.hidden)
                    continue;
                const auto& info = Killstreaks::Get(*killstreak);
                if (info.fireDrop != Killstreaks::FireDrop::NapalmBombs && info.fireDrop != Killstreaks::FireDrop::Crate &&
                    info.fireDrop != Killstreaks::FireDrop::Bombs)
                    continue;
                for (const auto& event : actor.events)
                {
                    if (event.type != Types::ActorEventType::Fire)
                        continue;
                    auto& fired = firedDrops[{actor.id, event.id}];
                    fired.seen = true;
                    if (fired.drops.empty() || fired.generation != generation)
                    {
                        const auto place = [&](std::uint32_t at) {
                            auto placement = PlaceActor(actor, at);
                            if (const auto body = Components::Actors::GetVehicleBody(actor, at))
                                placement.position += body->drift;
                            return placement;
                        };
                        fired.drops = Drops::MakeDrops(info, actor, event, place, trace);
                        fired.generation = generation;
                        fired.begun.clear();
                        const auto landed = std::ranges::count_if(
                            fired.drops, [](const Drops::Drop& drop) { return drop.landing.has_value(); });
                        std::size_t plays = 0;
                        for (const auto& drop : fired.drops)
                            plays += drop.plays.size();
                        static std::set<std::tuple<std::uint32_t, std::uint32_t, std::size_t, std::size_t>> told;
                        if (told.insert({actor.id, event.id, fired.drops.size(), static_cast<std::size_t>(landed)}).second)
                            LOG_DEBUG("T6: actor {}'s Fire at {} drops {} ({} land, {} effects){}", actor.id, event.tick,
                                      fired.drops.size(), landed, plays,
                                      fired.drops.empty() ? ""
                                                          : std::format("; the first from ({:.0f}, {:.0f}, {:.0f})",
                                                                        fired.drops.front().release.point.x,
                                                                        fired.drops.front().release.point.y,
                                                                        fired.drops.front().release.point.z));
                    }
                    if (jumped)
                        fired.begun.clear();
                    for (const auto& drop : fired.drops)
                    {
                        if (!drop.model.empty())
                            if (const auto shown = Drops::GetShown(drop, tick))
                            {
                                float axis[3][3]{};
                                for (int i = 0; i < 3; ++i)
                                    for (int j = 0; j < 3; ++j)
                                        axis[i][j] = shown->rotation[i][j];
                                drawing = Drawing::Prop;
                                Draw(FIRED_DROP_KEY | ((actor.id & 0xFFFu) << 14) | ((event.id & 0xFFu) << 6) |
                                         (drop.shot & 0x3Fu),
                                     {std::string(drop.model)}, shown->point, AxisToAngles(axis), 1.0f);
                                drawing = Drawing::Game;
                            }
                        for (std::size_t i = 0; i < drop.plays.size(); ++i)
                        {
                            const auto& play = drop.plays[i];
                            if (tick < play.tick || tick >= play.tick + play.life ||
                                !fired.begun.insert({drop.shot, i}).second)
                                continue;
                            const auto def = effectDefs.find(play.effect);
                            if (def == effectDefs.end())
                            {
                                static std::set<std::string> missed;
                                if (missed.insert(std::string(play.effect)).second)
                                    LOG_DEBUG("T6: a drop's effect {} isn't loaded", play.effect);
                                continue;
                            }
                            const auto turned = MathUtils::AnglesToAxis(play.angles);
                            float axis[3][3]{};
                            for (int a = 0; a < 3; ++a)
                                for (int b = 0; b < 3; ++b)
                                    axis[a][b] = turned[a][b];
                            const float origin[3] = {play.point.x, play.point.y, play.point.z};
                            const auto back = std::min(tick - play.tick, ActorLogic::MAX_EFFECT_CATCH_UP);
                            SpawnWorldEffect(def->second, origin, axis, time - static_cast<std::int32_t>(back), false);
                            LOG_DEBUG("T6: actor {}'s drop plays {} at ({:.0f}, {:.0f}, {:.0f})", actor.id, play.effect,
                                      play.point.x, play.point.y, play.point.z);
                        }
                    }
                }
            }
            std::erase_if(firedDrops, [](const auto& entry) { return !entry.second.seen; });
        }

        // An actor's Grenade events (Components::GrenadeLogic): the grenade on the bone of its hand from the event's
        // tick, thrown after its hold from where the hand is then (as seen a moment before; where the actor stands,
        // chest high, when the timeline lands past the throw without playing through it), flying and bouncing until
        // its fuse is out, then its burst. The flight is kept until the actors change.
        struct ThrownGrenade
        {
            std::uint32_t generation = 0;  // of core's actors
            std::optional<glm::vec3> hand;  // where the hand had it last, and when
            std::uint32_t handTick = 0;
            // the hand's swing, for a throw let go with it: where it was a sample before and how fast it went then, the
            // fastest it has gone, and once it slows from that the tick it let go at and the way it was going
            std::optional<glm::vec3> sample;
            std::uint32_t sampleTick = 0;
            glm::vec3 swing{0.0f};
            float fastest = 0.0f;
            std::uint32_t fastestTick = 0;
            glm::vec3 fastestFrom{0.0f};
            std::optional<std::uint32_t> letGoAt;
            glm::vec3 letGoFrom{0.0f}, letGoWay{0.0f};
            std::optional<Components::GrenadeLogic::Flight> flight;
            float yaw = 0.0f;    // the way it was thrown, degrees
            bool burst = false;  // its burst begun
            bool seen = false;
        };
        std::map<std::pair<std::uint32_t, std::uint32_t>, ThrownGrenade> thrownGrenades;  // by actor and event
        std::optional<std::uint32_t> grenadesTick;
        constexpr std::uint32_t GRENADE_KEY = 0x04000000u;  // | the actor and the event

        void ForgetGrenades()
        {
            thrownGrenades.clear();
            grenadesTick.reset();
        }

        void PlayGrenades(std::uint32_t tick)
        {
            namespace Grenades = Components::GrenadeLogic;
            const auto cg = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().cgArray());
            if (!cg)
                return;
            const auto time = *reinterpret_cast<const std::int32_t*>(cg + 0x4808C);
            const bool jumped = !grenadesTick || tick < *grenadesTick || tick - *grenadesTick > MAX_EVENT_STEP;
            grenadesTick = tick;
            const auto generation = Components::Actors::GetGeneration();
            const auto trace = [](glm::vec3 from, glm::vec3 to) -> std::optional<Components::DropLogic::Hit> {
                if (const auto hit = Functions::TraceMapSurface(from, to))
                    return Components::DropLogic::Hit{hit->point, hit->normal};
                return std::nullopt;
            };
            for (auto& [key, thrown] : thrownGrenades)
                thrown.seen = false;
            for (const auto& actor : scene)
            {
                if (actor.hidden)
                    continue;
                for (const auto& event : actor.events)
                {
                    if (event.type != Types::ActorEventType::Grenade || tick < event.tick)
                        continue;
                    const auto& kind = Grenades::Find(event.grenade);
                    auto& thrown = thrownGrenades[{actor.id, event.id}];
                    thrown.seen = true;
                    if (thrown.generation != generation)
                    {
                        // (the actor changed: its flight worked out again, from the hand if it was seen just now,
                        // and where its hand lets go looked for again)
                        thrown.flight.reset();
                        thrown.letGoAt.reset();
                        thrown.sample.reset();
                        thrown.fastest = 0.0f;
                        thrown.generation = generation;
                    }
                    if (jumped)
                        thrown.burst = false;
                    const auto drawKey = GRENADE_KEY | ((actor.id & 0xFFFFu) << 8) | (event.id & 0xFFu);
                    // when it's let go: after its hold, or with the hand's swing (as found playing through it; five
                    // seconds after the event at the latest)
                    constexpr std::uint32_t SWING_LATEST = 5000, SWING_SAMPLE = 8;
                    constexpr float SWING_SPEED = 250.0f;  // units a second a throw's hand goes at least
                    // (one put down, a claymore, isn't swung: after its hold)
                    const bool swings = event.grenadeAuto && !kind.placed;
                    auto release = !swings          ? event.tick + event.grenadeHold
                                   : thrown.letGoAt ? *thrown.letGoAt
                                                    : event.tick + SWING_LATEST;
                    if (event.grenadeThrown && swings && !thrown.letGoAt && tick < release)
                    {
                        const auto drawn = drawnModels.find(actor.id);
                        float axis[3][3]{};
                        glm::vec3 palm{0.0f};
                        if (drawn != drawnModels.end() && drawn->second.drawn &&
                            HandPalm(drawn->second, event.tag == "j_wrist_le", palm, axis))
                        {
                            // (the hand against the actor: one that runs goes fast with all of it)
                            const auto own = palm - PlaceActor(actor, tick).position;
                            if (jumped || !thrown.sample || tick < thrown.sampleTick)
                            {
                                thrown.sample = own;
                                thrown.sampleTick = tick;
                                thrown.fastest = 0.0f;
                            }
                            else if (tick - thrown.sampleTick >= SWING_SAMPLE)
                            {
                                const auto going =
                                    (own - *thrown.sample) / (static_cast<float>(tick - thrown.sampleTick) / 1000.0f);
                                // (as fast as it goes the way the actor faces: the swing back before a throw is
                                // fast too, and isn't one)
                                const auto ahead = Grenades::GetThrow(
                                    PlaceActor(actor, tick).yaw, 0.0f, 1.0f);
                                const auto speed = glm::dot(going, ahead);
                                if (speed > thrown.fastest)
                                {
                                    // its fastest so far: where it would leave the hand
                                    thrown.fastest = speed;
                                    thrown.swing = going;
                                    thrown.fastestTick = tick;
                                    thrown.fastestFrom = palm;
                                }
                                else if (thrown.fastest > SWING_SPEED && speed < thrown.fastest * 0.85f)
                                {
                                    // (slowing from a throw's speed: it left the hand at its fastest)
                                    thrown.letGoAt = thrown.fastestTick;
                                    thrown.letGoFrom = thrown.fastestFrom;
                                    thrown.letGoWay = thrown.swing;
                                    thrown.flight.reset();
                                    release = *thrown.letGoAt;
                                    LOG_DEBUG("T6: actor {}'s grenade leaves the hand at {} ({} ms after its event), the "
                                              "hand going {:.0f} units/s",
                                              actor.id, release, release - event.tick, thrown.fastest);
                                }
                                thrown.sample = own;
                                thrown.sampleTick = tick;
                            }
                        }
                    }
                    if (!event.grenadeThrown || tick < release)
                    {
                        // in the hand: at its palm, turned as its wrist
                        const auto drawn = drawnModels.find(actor.id);
                        float axis[3][3]{};
                        glm::vec3 palm{0.0f};
                        if (drawn == drawnModels.end() || !drawn->second.drawn ||
                            !HandPalm(drawn->second, event.tag == "j_wrist_le", palm, axis))
                            continue;
                        thrown.hand = palm;
                        thrown.handTick = tick;
                        thrown.flight.reset();
                        drawing = Drawing::Prop;
                        Draw(drawKey, {std::string(kind.held)}, *thrown.hand, AxisToAngles(axis), 1.0f);
                        drawing = Drawing::Game;
                        continue;
                    }
                    if (!thrown.flight)
                    {
                        const auto placement = PlaceActor(actor, release);
                        const auto ahead = Grenades::GetThrow(placement.yaw, 0.0f, 1.0f);
                        const bool swung = swings && thrown.letGoAt.has_value();
                        const bool fromHand =
                            swung || (thrown.hand && thrown.handTick <= release && release - thrown.handTick < 200);
                        const auto from = swung      ? thrown.letGoFrom
                                          : fromHand ? *thrown.hand
                                                     : placement.position + glm::vec3(0.0f, 0.0f, 56.0f) + ahead * 14.0f;
                        // (with the hand's swing: the way it went over the ground, where that's plain; else the way
                        // the actor faces)
                        auto yaw = placement.yaw;
                        if (swung && glm::length(glm::vec2(thrown.letGoWay)) > 100.0f)
                            yaw = glm::degrees(std::atan2(thrown.letGoWay.y, thrown.letGoWay.x));
                        thrown.yaw = yaw;
                        // (one put down: from over the ground a step ahead of the actor, straight down)
                        thrown.flight =
                            kind.placed
                                ? Grenades::Simulate(placement.position + ahead * 26.0f + glm::vec3(0.0f, 0.0f, 24.0f),
                                                     glm::vec3(0.0f), trace, event.grenadeFuse, true)
                                : Grenades::Simulate(from, Grenades::GetThrow(yaw, event.grenadePitch, event.grenadeSpeed),
                                                     trace, event.grenadeFuse, kind.sticks);
                        LOG_DEBUG("T6: actor {}'s {} grenade thrown from ({:.0f}, {:.0f}, {:.0f}){}, lands at ({:.0f}, "
                                  "{:.0f}, {:.0f})",
                                  actor.id, kind.key, from.x, from.y, from.z, fromHand ? " (the hand)" : "",
                                  thrown.flight->End().x, thrown.flight->End().y, thrown.flight->End().z);
                    }
                    const auto since = tick - release;
                    if (since < event.grenadeFuse)
                    {
                        // in the air, tumbling; on the ground rolling as fast as it goes; then lying as its kind
                        // does on what it came to rest on, turned to that over its last moments of moving
                        const auto at = thrown.flight->At(since);
                        const auto turned = thrown.flight->Turned(since);
                        const auto tumbling =
                            glm::quat_cast(MathUtils::AnglesToAxis(glm::vec3(turned, thrown.yaw, turned * 0.5f)));
                        auto facing = tumbling;
                        if (const auto settled = thrown.flight->Settled(since); settled > 0.0f)
                        {
                            const auto up = glm::normalize(thrown.flight->restNormal);
                            auto ahead = Grenades::GetThrow(thrown.yaw, 0.0f, 1.0f);
                            ahead -= up * glm::dot(ahead, up);
                            ahead = glm::length(ahead) > 0.01f
                                        ? glm::normalize(ahead)
                                        : glm::normalize(glm::cross(up, glm::vec3(0.0f, 1.0f, 0.0f)));
                            glm::mat3 rest{1.0f};
                            if (kind.rest == Grenades::Kind::Rest::Lies)
                            {
                                // (its own up along the ground, the way it stopped rolling)
                                const auto along =
                                    glm::angleAxis(glm::radians(thrown.flight->turned.back()), up) * ahead;
                                const auto forward = glm::normalize(glm::cross(up, along));
                                rest = glm::mat3(forward, glm::cross(along, forward), along);
                            }
                            else
                                rest = glm::mat3(ahead, glm::cross(up, ahead), up);
                            facing = glm::slerp(tumbling, glm::quat_cast(rest), settled);
                        }
                        const auto turnedAxes = glm::mat3_cast(facing);
                        float flightAxis[3][3]{};
                        for (int i = 0; i < 3; ++i)
                            for (int j = 0; j < 3; ++j)
                                flightAxis[i][j] = turnedAxes[i][j];
                        // (one that doesn't go off shrinks away over its last moments)
                        constexpr std::uint32_t SHRINK = 500;
                        const auto left = event.grenadeFuse - since;
                        const auto scale = !event.grenadeExplodes && left < SHRINK
                                               ? std::max(static_cast<float>(left) / static_cast<float>(SHRINK), 0.02f)
                                               : 1.0f;
                        drawing = Drawing::Prop;
                        Draw(drawKey, {std::string(kind.flying)}, at, AxisToAngles(flightAxis), scale);
                        drawing = Drawing::Game;
                        continue;
                    }
                    if (!event.grenadeExplodes)
                        continue;
                    // gone off
                    if (since >= event.grenadeFuse + Grenades::BURST_LIFE || std::exchange(thrown.burst, true))
                        continue;
                    const auto at = thrown.flight->End();
                    const float origin[3] = {at.x, at.y, at.z};
                    if (const auto def = effectDefs.find(kind.burst); def != effectDefs.end())
                    {
                        float axis[3][3]{};
                        AimAxis(axis, glm::vec3(0.0f, 0.0f, 1.0f));
                        const auto back = std::min(since - event.grenadeFuse, ActorLogic::MAX_EFFECT_CATCH_UP);
                        SpawnWorldEffect(def->second, origin, axis, time - static_cast<std::int32_t>(back), false);
                    }
                    else
                        LOG_DEBUG("T6: a grenade's effect {} isn't loaded", kind.burst);
                    // (its sound only as the timeline plays past it)
                    if (!kind.sound.empty() && !jumped && since - event.grenadeFuse < MAX_EVENT_STEP)
                        PlaySound(std::string(kind.sound).c_str(), origin);
                }
            }
            std::erase_if(thrownGrenades, [](const auto& entry) { return !entry.second.seen; });
        }

        // The effect browser's preview (Components::Props::GetEffectPreview): the effect of the tile hovered where the
        // camera looks, out of what's there (facing up ahead where there's nothing), as an added one is put; gone at
        // once as the browser stops asking, asks for another, or the camera looks elsewhere. One that loops is kept;
        // one that plays once is played again as it ends (FxEffectDef's life at +0x18, between 1 and 4 s, then a
        // moment). In a paused demo the game's time stands, and its world with it: one that loops shows as it is
        // once going, one that plays once is spawned again each frame older by the time since it began, so it plays
        // all the same
        constexpr std::size_t FX_NON_LOOPING_LIFE = 0x18;
        constexpr std::int32_t PREVIEW_LOOP_AGE = 1500;  // ms, under ActorLogic::MAX_EFFECT_CATCH_UP
        constexpr std::uint64_t PREVIEW_GAP = 300;       // ms between one's plays
        struct PlayingPreview
        {
            std::string effect;
            glm::vec3 origin{0.0f};
            glm::vec3 direction{0.0f};
            std::int32_t handle = 0;      // kept, to kill
            std::uint64_t startedAt = 0;  // when it was first asked for
            std::uint64_t playedAt = 0;   // when it was spawned last
        };
        std::optional<PlayingPreview> playingPreview;
        std::int32_t previewTime = 0;  // the game's time at the frame before

        void StopEffectPreview()
        {
            if (playingPreview)
                KillEffect(playingPreview->handle, true);
            playingPreview.reset();
        }

        void PlayEffectPreview()
        {
            const auto asked = Components::Props::GetEffectPreview();
            const auto catalog = Components::Actors::GetCatalog();
            const auto def = asked ? effectDefs.find(asked->effect) : effectDefs.end();
            const auto cg = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().cgArray());
            if (!asked || !catalog || !cg || def == effectDefs.end())
            {
                StopEffectPreview();
                return;
            }
            const auto time = *reinterpret_cast<const std::int32_t*>(cg + 0x4808C);
            const bool paused = time == std::exchange(previewTime, time);
            if (playingPreview && (playingPreview->effect != asked->effect ||
                                   glm::distance(playingPreview->origin, asked->origin) > 1.0f ||
                                   glm::dot(playingPreview->direction, asked->direction) < 0.9999f))
                StopEffectPreview();
            const auto info = catalog->effectInfo.find(asked->effect);
            const bool loops = info != catalog->effectInfo.end() && ActorLogic::EffectLoops(info->second);
            const auto bytes = static_cast<const std::uint8_t*>(def->second);
            const auto life =
                std::clamp(*reinterpret_cast<const std::int32_t*>(bytes + FX_NON_LOOPING_LIFE), 1000, 4000);
            const auto cycle = static_cast<std::uint64_t>(life) + PREVIEW_GAP;
            const auto now = GetTickCount64();

            // how old it's spawned, ms
            std::int32_t age = 0;
            if (playingPreview)
            {
                if (loops)
                {
                    if (playingPreview->handle)
                        return;
                }
                else if (paused)
                {
                    age = static_cast<std::int32_t>((now - playingPreview->startedAt) % cycle);
                    // (between its plays: none)
                    if (age > life)
                    {
                        KillEffect(playingPreview->handle, true);
                        playingPreview->handle = 0;
                        return;
                    }
                }
                else if (now - playingPreview->playedAt < cycle)
                    return;
                KillEffect(playingPreview->handle, true);
                playingPreview->handle = 0;
            }
            else if (loops && paused)
                age = PREVIEW_LOOP_AGE;

            // out of what the camera looks at, its x axis the surface's normal (as an added one faces); or where it's
            // asked, as it's asked
            glm::vec3 at = asked->origin;
            glm::vec3 forward(0.0f, 0.0f, 1.0f);
            if (asked->exact)
            {
                if (glm::length(asked->direction) > 0.5f)
                    forward = glm::normalize(asked->direction);
            }
            else if (const auto hit =
                         Functions::TraceMapSurface(asked->origin, asked->origin + asked->direction * 8192.0f))
            {
                at = hit->point;
                if (glm::length(hit->normal) > 0.5f)
                    forward = glm::normalize(hit->normal);
            }
            else
                at = Functions::FindPlace(asked->origin, asked->direction, PLACE_AHEAD);
            const glm::vec3 reference =
                std::abs(forward.z) < 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
            const auto left = glm::normalize(glm::cross(reference, forward));
            const auto up = glm::cross(forward, left);
            const float axis[3][3] = {{forward.x, forward.y, forward.z}, {left.x, left.y, left.z}, {up.x, up.y, up.z}};
            const float origin[3] = {at.x, at.y, at.z};

            if (!playingPreview)
                playingPreview = PlayingPreview{.effect = asked->effect,
                                                .origin = asked->origin,
                                                .direction = asked->direction,
                                                .startedAt = now};
            playingPreview->handle = SpawnWorldEffect(def->second, origin, axis, time - age, true);
            playingPreview->playedAt = now;
        }

        // (with a map: the game's effects went with it)
        void ForgetSceneEffects()
        {
            sceneEffects.clear();
            sceneEffectsTick.reset();
            playingPreview.reset();
        }

        void StopSceneEffects()
        {
            for (auto& [id, effect] : sceneEffects)
                EndSceneEffect(effect, true);
            sceneEffects.clear();
            sceneEffectsTick.reset();
            StopEffectPreview();
        }
    }  // namespace

    namespace
    {
        // A killstreak's moving parts: its body leaning over its wheels, its front wheels steering and all of them
        // rolling (VehicleLogic::GetJoints), its guns aimed by its Look events or scanning, its barrels spinning as it
        // fires. T6 has no bone controllers to call (T5's CG_DoControllers), so each killstreak's are the pose of an
        // animation made for it, of those bones alone (each a still full quaternion, PART_TYPE_FULL_QUAT_NO_SIZE),
        // which its DObj's tree plays at full weight; the rotations written each frame before it is drawn. Never
        // freed: a tree going may still have one for a few frames.
        struct PoseAnimation
        {
            std::string name;
            std::vector<std::string> bones;
            std::vector<glm::quat> rests;  // each bone's own rotation, relative to its parent
            std::vector<std::uint16_t> names;
            std::vector<std::int16_t> quats;
            // (the game reads which of its bones have no translation from its bytes, one each after the moving
            // ones' (the skeleton's 0x8E2C13): all of them, by their indices)
            std::vector<std::uint8_t> noTrans;
            std::vector<std::uint8_t> parts = std::vector<std::uint8_t>(PARTS_SIZE);
        };
        std::map<std::uint32_t, std::unique_ptr<PoseAnimation>> poseAnimations;  // by actor id
        std::vector<std::unique_ptr<PoseAnimation>> retiredPoses;

        PoseAnimation* GetPoseAnimation(std::uint32_t actorId, const std::string& model,
                                        const std::vector<std::string>& bones)
        {
            auto& slot = poseAnimations[actorId];
            if (slot && slot->bones != bones)
                retiredPoses.push_back(std::move(slot));
            if (!slot)
            {
                static std::uint32_t made = 0;
                auto pose = std::make_unique<PoseAnimation>();
                pose->name = std::format("iris_pose_{}_{}", actorId, made++);
                pose->bones = bones;
                pose->rests.assign(bones.size(), glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
                pose->names.assign(bones.size(), 0);
                pose->quats.assign(bones.size() * 4, 0);
                for (std::size_t i = 0; i < bones.size(); ++i)
                    pose->quats[i * 4 + 3] = 32767;
                for (std::size_t i = 0; i < bones.size(); ++i)
                    pose->noTrans.push_back(static_cast<std::uint8_t>(i));
                // (its bones' own rotations, from the model)
                if (const auto found = modelPointers.find(model); found != modelPointers.end())
                    if (const auto view = ViewModel(found->second))
                    {
                        const auto rest = GetRestBones(*view);
                        for (std::size_t i = 0; i < bones.size(); ++i)
                        {
                            const auto id = static_cast<std::uint16_t>(ScriptString(bones[i].c_str()));
                            for (std::uint32_t b = 0; b < view->numBones; ++b)
                                if (view->boneNames[b] == id)
                                    pose->rests[i] = rest[b].rotation;
                        }
                    }
                const auto n = static_cast<std::uint8_t>(bones.size());
                auto* p = pose->parts.data();
                Store(p, 0, pose->name.c_str());
                Store(p, 4, static_cast<std::uint16_t>(bones.size()));      // dataByteCount
                Store(p, 6, static_cast<std::uint16_t>(bones.size() * 4));  // dataShortCount
                Store(p, PARTS_NUM_FRAMES, static_cast<std::uint16_t>(1));
                p[PARTS_LOOP] = 1;
                p[0x18 + PART_TYPE_FULL_QUAT_NO_SIZE] = n;
                p[0x18 + PART_TYPE_NO_TRANS] = n;
                p[0x18 + PART_TYPE_ALL] = n;
                p[0x23] = 2;  // asset type: as the people's
                Store(p, PARTS_FRAMERATE, 30.0f);
                Store(p, PARTS_FRAMERATE + 4, 30.0f);  // frequency
                Store(p, 0x40, pose->names.data());
                Store(p, 0x44, pose->noTrans.data());
                Store(p, 0x48, pose->quats.data());
                LOG_DEBUG("T6: made the pose of actor {}'s moving parts: {} bones", actorId, bones.size());
                slot = std::move(pose);
            }
            // (one of the catalog's animations, its bones' names this map's script strings: again once the catalog
            // is made again)
            if (!animationParts.contains(slot->name))
            {
                for (std::size_t i = 0; i < slot->bones.size(); ++i)
                    slot->names[i] = static_cast<std::uint16_t>(ScriptString(slot->bones[i].c_str()));
                std::unique_lock lock(catalogMutex);
                animationParts.emplace(slot->name, slot->parts.data());
            }
            return slot.get();
        }

        // where a Look event looks: the camera, a point, another actor (a little above where it stands)
        std::optional<glm::vec3> FindLookTarget(const Types::ActorEvent& event)
        {
            switch (event.lookTarget)
            {
                case Types::ActorLookTarget::Camera:
                    return Components::CameraManager::Get().GetActiveCamera()->GetPosition();
                case Types::ActorLookTarget::Point:
                    return event.lookPoint;
                case Types::ActorLookTarget::Actor:
                {
                    const auto other = std::ranges::find(scene, event.lookActor, &Types::Actor::id);
                    if (other == scene.end())
                        return std::nullopt;
                    return PlaceActor(*other, Components::Playback::GetActorTick())
                               .position +
                           glm::vec3(0.0f, 0.0f, 40.0f);
                }
                default:
                    return std::nullopt;
            }
        }

        // A killstreak's moving parts at a tick, where it stands and faces: its pose animation shown at full weight
        void PoseKillstreak(const Types::Actor& actor, const Components::KillstreakLogic::Info& info,
                            std::uint32_t tick, glm::vec3 position, float yaw,
                            const std::optional<Components::VehicleLogic::Body>& body, ActorLogic::TreeWeights& shown)
        {
            namespace Vehicles = Components::VehicleLogic;
            // each bone, turned from its own rotation: in its parent's axes (the wheels', so the left and right ones
            // roll alike) or its own (a gun's)
            struct Turn
            {
                std::string bone;
                glm::quat by{1.0f, 0.0f, 0.0f, 0.0f};
                bool inParent = false;
            };
            std::vector<Turn> turns;
            const auto toQuat = [](glm::vec3 angles) { return glm::quat_cast(MathUtils::AnglesToAxis(angles)); };
            for (const auto& joint : Vehicles::GetJoints(info, body.value_or(Vehicles::Body{})))
                turns.push_back({std::string(joint.bone), body ? toQuat(joint.angles) : glm::quat(1, 0, 0, 0), true});
            // its guns: at what its Look events look at (from a little above where it stands, the way it faces),
            // else scanning, else at rest
            const auto look = Components::Actors::GetLook(actor, tick);
            const bool aiming = look.from || look.to;
            const auto from = position + glm::vec3(0.0f, 0.0f, 30.0f);
            const auto unturn = glm::mat3(MathUtils::AnglesToAxis(glm::vec3(0.0f, yaw, 0.0f)));
            for (const auto& gun : info.guns)
            {
                const auto scan = Vehicles::GetIdleAim(gun, actor, tick);
                const auto aimAt = [&](const Types::ActorEvent* event) {
                    const auto target = event ? FindLookTarget(*event) : std::nullopt;
                    return target ? Vehicles::AimAt(gun, glm::transpose(unturn) * (*target - from))
                                  : scan.value_or(Vehicles::Aim{});
                };
                const auto aim = aiming ? Vehicles::Blend(aimAt(look.from), aimAt(look.to), look.turned)
                                        : scan.value_or(Vehicles::Aim{});
                turns.push_back({std::string(gun.yaw), toQuat(glm::vec3(0.0f, aim.yaw, 0.0f))});
                if (!gun.pitch.empty())
                    turns.push_back({std::string(gun.pitch), toQuat(glm::vec3(aim.pitch, 0.0f, 0.0f))});
            }
            if (!info.spin.empty() && !info.guns.empty())
                turns.push_back({std::string(info.spin),
                                 toQuat(glm::vec3(0.0f, 0.0f,
                                                  Vehicles::GetSpin(actor.events, tick, info.guns.front().fireTime)))});
            // its rotors, spinning at their rates by the actor's time: about the bone's own forward, which the models
            // have along the rotor's shaft (up for a main rotor's, to the side for a tail rotor's, up for each of the
            // Dragonfire's four); about another of its axes the blades tumbled end over end
            for (const auto& rotor : info.rotors)
            {
                const auto turned = std::fmod(static_cast<float>(tick) / 1000.0f * rotor.rate, 360.0f);
                turns.push_back({std::string(rotor.bone), toQuat(glm::vec3(0.0f, 0.0f, turned))});
            }
            if (turns.empty() || actor.models.empty())
                return;
            std::vector<std::string> bones;
            for (const auto& turn : turns)
                bones.push_back(turn.bone);
            const auto pose = GetPoseAnimation(actor.id, actor.models.front(), bones);
            for (std::size_t i = 0; i < turns.size(); ++i)
            {
                const auto& rest = pose->rests[i];
                const auto q = glm::normalize(turns[i].inParent ? turns[i].by * rest : rest * turns[i].by);
                const std::array<float, 4> values{q.x, q.y, q.z, q.w};
                for (std::size_t c = 0; c < 4; ++c)
                    pose->quats[i * 4 + c] =
                        static_cast<std::int16_t>(std::lround(std::clamp(values[c], -1.0f, 1.0f) * 32767.0f));
            }
            shown.animations.push_back({.animation = pose->name, .time = 0.0f, .weight = 1.0f});
        }

        // A killstreak's effects that run while it is there (its lights), each bolted to its bone (FX_SpawnEffect
        // with its DObj's handle and the bone's index, as the game's playFxOnTag): spawned once, killed as its row
        // is turned off, its look changes, it is hidden or gone, or its DObj is made again
        struct RunningEffect
        {
            std::string effect;
            std::string tag;
            std::int32_t handle = 0;
            void* obj = nullptr;
            ULONGLONG spawnedAt = 0;
        };

        // whether an effect a handle was given for is still going: the effects system's lookup (0x6883D0, which
        // FX_KillEffect calls at its +0x17) finds none for one ended, killed or cleared (as a film played again from
        // its start clears them all), the handle's slot holding another's or none
        bool IsEffectAlive(std::int32_t handle)
        {
            if (!handle)
                return false;
            typedef void*(__cdecl * FX_EffectFromHandle_t)(void* system, std::int32_t handle);
            static const auto lookUp = []() -> FX_EffectFromHandle_t {
                const auto kill = reinterpret_cast<const std::uint8_t*>(GetGameAddresses().FX_KillEffect());
                if (!kill || kill[0x17] != 0xE8)
                    return nullptr;
                return reinterpret_cast<FX_EffectFromHandle_t>(kill + 0x1C +
                                                               *reinterpret_cast<const std::int32_t*>(kill + 0x18));
            }();
            const auto system = *reinterpret_cast<void* const*>(GetGameAddresses().fx_system());
            // (without the lookup, as before: going)
            return !lookUp || (system && lookUp(system, handle));
        }
        std::map<std::uint32_t, std::vector<RunningEffect>> killstreakEffects;  // by actor id

        // turn: the effect's own axes on the bone's (rows: forward, left, up; the game's offset, an orientation:
        // origin, then the axes), none for the bone's own
        std::int32_t SpawnBoltedEffect(const void* def, const Drawn& drawn, const char* tag,
                                       const float (*turn)[3][3] = nullptr, const float (*shift)[3] = nullptr)
        {
            float axis[3][3]{}, origin[3]{};
            if (!def || !GetTag(drawn, tag, axis, origin) || drawn.models.empty())
                return 0;
            // (the bone's index in the DObj: of its first model, the killstreak's)
            const auto model = modelPointers.find(drawn.models.front());
            if (model == modelPointers.end())
                return 0;
            const auto boneNames = *reinterpret_cast<const std::uint16_t* const*>(model->second + 8);
            const auto count = CountBones(model->second);
            const auto id = static_cast<std::uint16_t>(ScriptString(tag));
            std::uint32_t bone = 0;
            for (std::uint32_t b = 0; boneNames && b < count; ++b)
                if (boneNames[b] == id)
                    bone = b;
            const auto system = *reinterpret_cast<void* const*>(GetGameAddresses().fx_system());
            const auto cg = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().cgArray());
            if (!system || !cg)
                return 0;
            const auto time = *reinterpret_cast<const std::int32_t*>(cg + 0x4808C);
            typedef std::int32_t(__cdecl * FX_SpawnEffect_t)(
                void* system, const void* def, std::int32_t msecBegin, const float* origin, const float(*axis)[3],
                std::uint32_t dobjHandle, std::uint32_t bone, std::uint32_t sortOrder, std::uint32_t owner,
                std::uint32_t markEntnum, const float* offset, std::int32_t, std::int32_t, std::int32_t, float scale,
                std::int32_t);
            // (where it is on the bone: none from it, turned as asked; the game's own is no turn, 0xC8279C)
            float offset[12] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
            if (turn)
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        offset[3 + i * 3 + j] = (*turn)[i][j];
            // (and moved from it: along its own axes)
            if (shift)
                for (int i = 0; i < 3; ++i)
                    offset[i] = (*shift)[i];
            // (begun a while ago, so it's going already: with the film slowed far down or frozen, one begun now
            // takes that long of the film's time to show at all, an exhaust or a light never)
            constexpr std::int32_t BOLTED_AGE = 1500;  // ms, under ActorLogic::MAX_EFFECT_CATCH_UP
            return reinterpret_cast<FX_SpawnEffect_t>(GetGameAddresses().FX_SpawnEffect())(
                system, def, time - BOLTED_AGE, origin, axis, static_cast<std::uint32_t>(drawn.handle), bone, 0xFF, 0,
                0x3FF, offset, 0, 0, -1, 1.0f, 0x40);
        }

        // The bones of a drawn model a tag stands for: itself, or for "*a|b|c" those whose names have the first of
        // a, b, c any has (a jet's engines, named as the game's artists named them), else its origin
        std::vector<std::string> ResolveTags(const Drawn& drawn, std::string_view tag)
        {
            if (!tag.starts_with('*'))
                return {std::string(tag)};
            std::vector<std::string> names;
            const auto model = drawn.models.empty() ? modelPointers.end() : modelPointers.find(drawn.models.front());
            const auto buffer = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().scrStrings());
            if (model != modelPointers.end() && buffer)
            {
                const auto boneNames = *reinterpret_cast<const std::uint16_t* const*>(model->second + 8);
                for (std::uint32_t b = 0; boneNames && b < CountBones(model->second); ++b)
                {
                    const auto text = reinterpret_cast<const char*>(buffer + 24u * boneNames[b] + 4);
                    if (!IsBadReadPtr(text, 1))
                        names.emplace_back(text, strnlen(text, 64));
                }
            }
            for (std::size_t from = 1; from <= tag.size();)
            {
                const auto bar = std::min(tag.find('|', from), tag.size());
                const auto part = tag.substr(from, bar - from);
                std::vector<std::string> found;
                for (const auto& name : names)
                    if (!part.empty() && name.find(part) != std::string::npos)
                        found.push_back(name);
                if (!found.empty())
                    return found;
                from = bar + 1;
            }
            return {"tag_origin"};
        }

        // (an effect's elements as the game has them, once each, for placing it: FxEffectDef's looping and one-shot
        // counts at +8 and +0xA, the array at +0x1C, 0x124 each: flags first, where each is spawned from the effect
        // at +0x38 as three ranges, its type at +0xB8. The jets' afterburners spawn theirs well behind the effect:
        // they're made to be played on the plane's origin.)
        void LogEffectElements(const void* def, std::string_view name)
        {
            static std::set<const void*> logged;
            if (!def || !logged.insert(def).second)
                return;
            const auto base = static_cast<const std::uint8_t*>(def);
            if (IsBadReadPtr(base, 0x20))
                return;
            const int count = *reinterpret_cast<const std::int16_t*>(base + 8) +
                              *reinterpret_cast<const std::int16_t*>(base + 0xA);
            const auto elems = *reinterpret_cast<const std::uint8_t* const*>(base + 0x1C);
            if (count <= 0 || count > 64 || !elems || IsBadReadPtr(elems, static_cast<UINT_PTR>(count) * 0x124))
                return;
            for (int i = 0; i < count; ++i)
            {
                const auto elem = elems + i * 0x124;
                const auto origin = reinterpret_cast<const float*>(elem + 0x38);
                LOG_DEBUG("T6: {} element {}: flags {:#x}, type {}, spawned at {:.1f}+{:.1f} {:.1f}+{:.1f} {:.1f}+{:.1f}",
                          name, i, *reinterpret_cast<const std::uint32_t*>(elem), elem[0xB8], origin[0], origin[1],
                          origin[2], origin[3], origin[4], origin[5]);
            }
        }

        void RunKillstreakEffects(const Types::Actor& actor, const Components::KillstreakLogic::Info& info,
                                  const Drawn& drawn)
        {
            namespace Killstreaks = Components::KillstreakLogic;
            auto& running = killstreakEffects[actor.id];
            // (each on the bones its tag stands for: kept for the DObj, as they don't change with it)
            static std::map<std::pair<const void*, std::string>, std::vector<std::string>, std::less<>> resolved;
            std::vector<std::string> tagNames;  // owns the tags wanted's point into
            tagNames.reserve(64);
            std::vector<Killstreaks::Effect> wanted;
            for (const auto& effect : Killstreaks::GetEffects(info, Killstreaks::GetLook(info, actor.models.front())))
                if (Killstreaks::IsEffectRowOn(actor, effect.row))
                {
                    auto& tags = resolved[{drawn.obj, std::string(effect.tag)}];
                    if (tags.empty())
                    {
                        tags = ResolveTags(drawn, effect.tag);
                        if (effect.tag.starts_with('*'))
                            for (const auto& tag : tags)
                                LOG_DEBUG("T6: actor {}'s {} goes on {} ({})", actor.id, effect.effect, tag, effect.tag);
                    }
                    for (const auto& tag : tags)
                        if (tagNames.size() < tagNames.capacity())
                        {
                            tagNames.push_back(tag);
                            auto on = effect;
                            on.tag = tagNames.back();
                            wanted.push_back(on);
                        }
                }
            // (a helicopter's engine smoke as damaged as it is set to be)
            if (Killstreaks::CanBeDamaged(info))
                if (const auto smoke = Killstreaks::GetDamageEffect(actor.damage); !smoke.empty())
                    wanted.push_back({.effect = smoke, .tag = Killstreaks::DAMAGE_TAG});
            std::erase_if(running, [&](const RunningEffect& effect) {
                // (one the game ended, as playing the film again from its start ends them all, begun again: not
                // more often than twice a second, for one that ends by itself)
                const bool alive = GetTickCount64() - effect.spawnedAt < 500 || IsEffectAlive(effect.handle);
                const bool keep = alive && effect.obj == drawn.obj && std::ranges::any_of(wanted, [&](const auto& want) {
                                      return want.effect == effect.effect && want.tag == effect.tag;
                                  });
                if (!keep)
                    KillEffect(effect.handle, true);
                return !keep;
            });
            for (const auto& want : wanted)
            {
                if (std::ranges::any_of(running, [&](const RunningEffect& effect) {
                        return want.effect == effect.effect && want.tag == effect.tag;
                    }))
                    continue;
                const auto def = effectDefs.find(want.effect);
                if (def == effectDefs.end())
                    continue;
                const std::string tag(want.tag);
                LogEffectElements(def->second, want.effect);
                const auto handle = SpawnBoltedEffect(def->second, drawn, tag.c_str());
                if (!handle)
                    continue;
                running.push_back({std::string(want.effect), tag, handle, drawn.obj, GetTickCount64()});
                LOG_DEBUG("T6: actor {}'s {} on {} (effect {:#x})", actor.id, want.effect, tag, handle);
            }
        }

        // The film's time jumped (played again from its start, a seek back or far ahead): the effects begun before
        // are of another time, the game neither drawing nor updating them till its time is theirs again, so they
        // end and begin again (the next frame)
        std::optional<std::int32_t> lastEffectsTime;
        void RestartEffectsAfterJump()
        {
            const auto cg = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().cgArray());
            if (!cg)
                return;
            const auto time = *reinterpret_cast<const std::int32_t*>(cg + 0x4808C);
            const bool jumped = lastEffectsTime && (time < *lastEffectsTime || time - *lastEffectsTime > 1500);
            lastEffectsTime = time;
            if (!jumped)
                return;
            for (const auto& [id, running] : killstreakEffects)
                for (const auto& effect : running)
                    KillEffect(effect.handle, true);
            killstreakEffects.clear();
            LOG_DEBUG("T6: the film's time jumped: the killstreaks' effects begin again");
        }

        void ForgetKillstreakEffects()
        {
            killstreakEffects.clear();
        }

        // those of actors not drawn this frame end
        void EndKillstreakEffects(const std::set<std::uint32_t>& drawnNow)
        {
            for (auto it = killstreakEffects.begin(); it != killstreakEffects.end();)
            {
                if (drawnNow.contains(it->first))
                {
                    ++it;
                    continue;
                }
                for (const auto& effect : it->second)
                    KillEffect(effect.handle, true);
                it = killstreakEffects.erase(it);
            }
        }

        // The RC-XD's treads (_rcbomb.csc): every TREAD_STEP it drives, the effects of its speed by the ground under
        // it (dust on earth, concrete on hard ground, snow), at its origin
        void PlayTreads(const Types::Actor& actor, const Components::KillstreakLogic::Info& info, const Drawn& drawn,
                        std::uint32_t from, std::uint32_t to)
        {
            namespace Killstreaks = Components::KillstreakLogic;
            namespace Vehicles = Components::VehicleLogic;
            if (info.vehicleClass != Types::VehicleClass::Car ||
                !Killstreaks::IsEffectRowOn(actor, Killstreaks::EffectRow::Treads))
                return;
            for (auto tick = (from / Vehicles::TREAD_STEP + 1) * Vehicles::TREAD_STEP; tick <= to;
                 tick += Vehicles::TREAD_STEP)
            {
                const auto body = Components::Actors::GetVehicleBody(actor, tick);
                if (!body)
                    continue;
                const auto at = PlaceActor(actor, tick).position;
                const auto ground =
                    Functions::TraceMapSurface(at + glm::vec3(0.0f, 0.0f, 8.0f), at - glm::vec3(0.0f, 0.0f, 40.0f));
                auto surface = ground ? Killstreaks::GetTreadSurface(ground->surface) : std::string_view();
                static std::set<std::uint32_t> loggedSurfaces;
                if (ground && loggedSurfaces.insert(ground->surface).second)
                    LOG_DEBUG("T6: the RC-XD's treads on surface {} ({}): {}", ground->surface,
                              Killstreaks::GetSurfaceName(ground->surface), surface.empty() ? "none" : surface);
                if (surface.empty())
                    continue;
                float axis[3][3]{}, origin[3]{};
                if (!GetTag(drawn, "tag_origin", axis, origin))
                    continue;
                for (const auto tread : Vehicles::GetTreads(info, *body))
                    if (const auto def = effectDefs.find(Vehicles::GetTreadEffect(surface, tread));
                        def != effectDefs.end())
                        PlayEffect(def->second, origin, axis);
            }
        }

    }  // namespace

    namespace
    {
        // A car lying on the ground under its four wheels (as T5's, traced from a little above to below each)
        void LayOnGround(const Components::KillstreakLogic::Wheels& wheels, glm::vec3& origin, glm::vec3& angles)
        {
            const auto yaw = glm::radians(angles.y);
            const glm::vec2 forward(std::cos(yaw), std::sin(yaw));
            const glm::vec2 left(-forward.y, forward.x);
            const auto ground = [&](float ahead, float aside) {
                const auto at = glm::vec2(origin) + forward * ahead + left * aside;
                const auto hit = Functions::TraceMap(glm::vec3(at, origin.z + 32.0f), glm::vec3(at, origin.z - 96.0f));
                return hit ? hit->z : origin.z;
            };
            const auto frontLeft = ground(wheels.front, wheels.track);
            const auto frontRight = ground(wheels.front, -wheels.track);
            const auto backLeft = ground(-wheels.back, wheels.track);
            const auto backRight = ground(-wheels.back, -wheels.track);
            angles.x = glm::degrees(
                std::atan2((backLeft + backRight - frontLeft - frontRight) / 2.0f, wheels.front + wheels.back));
            angles.z = glm::degrees(
                std::atan2((frontLeft + backLeft - frontRight - backRight) / 2.0f, 2.0f * std::max(wheels.track, 1.0f)));
            origin.z = (frontLeft + frontRight + backLeft + backRight) / 4.0f;
        }
    }  // namespace

    namespace
    {
        // the bones of actors asked for off the game's thread, looked up at the end of each frame (see GetActorBone)
        std::atomic<DWORD> sceneThread = 0;
        std::mutex actorBoneMutex;
        using ActorBoneKey = std::pair<std::uint32_t, std::string>;
        std::map<ActorBoneKey, Types::TargetBone> actorBones;  // under actorBoneMutex
        std::set<ActorBoneKey> actorBoneRequests;              // under actorBoneMutex

        std::optional<Types::TargetBone> LookUpActorBone(std::uint32_t actorId, const std::string& name)
        {
            const auto found = drawnModels.find(actorId);
            if (found == drawnModels.end() || !found->second.obj || name.empty())
                return std::nullopt;
            float axis[3][3]{}, origin[3]{};
            if (!GetTag(found->second, name.c_str(), axis, origin))
                return std::nullopt;
            const auto entity = GetEntity(found->second.handle);
            Types::TargetBone bone;
            bone.position = glm::vec3(origin[0], origin[1], origin[2]);
            bone.axes = glm::mat3(glm::vec3(axis[0][0], axis[0][1], axis[0][2]),
                                  glm::vec3(axis[1][0], axis[1][1], axis[1][2]),
                                  glm::vec3(axis[2][0], axis[2][1], axis[2][2]));
            bone.origin = entity ? glm::vec3(entity->pose.origin[0], entity->pose.origin[1], entity->pose.origin[2])
                                 : bone.position;
            bone.yaw = entity ? entity->pose.angles[1] : 0.0f;
            return bone;
        }

        // the names of the bones of what an actor is drawn with (its DObj's models, 0x78, numModels at +9; an XModel's
        // bones' count at +4 and their names' script strings at +8), on the game's thread; none while it isn't drawn
        std::vector<std::string> ReadBoneNames(std::uint32_t actorId)
        {
            std::vector<std::string> names;
            const auto found = drawnModels.find(actorId);
            if (found == drawnModels.end() || !found->second.obj)
                return names;
            const auto obj = static_cast<const std::uint8_t*>(found->second.obj);
            const auto models = *reinterpret_cast<const std::uint8_t* const* const*>(obj + 0x78);
            const std::uint32_t count = obj[9];
            for (std::uint32_t m = 0; models && m < count && m < 32; ++m)
            {
                const auto model = models[m];
                if (!model)
                    continue;
                const auto boneNames = *reinterpret_cast<const std::uint16_t* const*>(model + 8);
                const std::uint32_t bones = model[4];
                for (std::uint32_t b = 0; boneNames && b < bones; ++b)
                    if (const auto text = ScriptStringText(boneNames[b]); text && *text)
                        if (std::ranges::find(names, text) == names.end())
                            names.emplace_back(text);
            }
            return names;
        }
        std::mutex propBonesMutex;
        std::map<std::uint32_t, std::pair<std::string, std::vector<std::string>>> propBones;  // by actor id

        // at the end of the frame, the ones asked for off the game's thread
        void LookUpRequestedActorBones()
        {
            std::set<ActorBoneKey> asked;
            {
                std::lock_guard lock(actorBoneMutex);
                asked.swap(actorBoneRequests);
            }
            std::map<ActorBoneKey, Types::TargetBone> found;
            for (const auto& key : asked)
                if (const auto bone = LookUpActorBone(key.first, key.second))
                    found[key] = *bone;
            std::lock_guard lock(actorBoneMutex);
            for (const auto& key : asked)
                actorBones.erase(key);
            actorBones.merge(found);
        }
    }  // namespace

    std::optional<Types::ModelMesh> GetModelMesh(const std::string& model)
    {
        const std::uint8_t* pointer = nullptr;
        {
            std::shared_lock lock(meshModelsMutex);
            const auto found = meshModels.find(model);
            if (found == meshModels.end())
                return std::nullopt;
            pointer = found->second;
        }
        Types::ModelMesh mesh;
        if (!ReadMeshGuarded(pointer, &mesh))
        {
            LOG_DEBUG("T6: {}'s shape couldn't be read", model);
            return std::nullopt;
        }
        // (the first few read, for checking how they're read)
        static std::atomic<int> logged = 0;
        if (logged.fetch_add(1) < 5)
        {
            std::size_t triangles = 0;
            for (const auto& surface : mesh.surfaces)
                triangles += surface.positions.size() / 3;
            const auto& first = mesh.surfaces.front();
            LOG_DEBUG("T6: {}'s shape: {} surfaces, {} triangles; its first corner at {:.1f} {:.1f} {:.1f}, on its "
                      "texture at {:.3f} {:.3f}",
                      model, mesh.surfaces.size(), triangles, first.positions[0].x, first.positions[0].y,
                      first.positions[0].z, first.uvs[0].x, first.uvs[0].y);
        }
        return mesh;
    }

    std::vector<std::string> GetPropBoneNames(std::uint32_t actorId)
    {
        std::lock_guard lock(propBonesMutex);
        const auto found = propBones.find(actorId);
        return found != propBones.end() ? found->second.second : std::vector<std::string>{};
    }

    std::optional<Types::TargetBone> GetActorBone(std::uint32_t actorId, const std::string& name)
    {
        const ActorBoneKey key{actorId, name};
        if (GetCurrentThreadId() == sceneThread.load())
            return LookUpActorBone(actorId, name);
        std::lock_guard lock(actorBoneMutex);
        actorBoneRequests.insert(key);
        const auto found = actorBones.find(key);
        return found != actorBones.end() ? std::optional(found->second) : std::nullopt;
    }

    void AddToScene()
    {
        sceneThread = GetCurrentThreadId();
        EnsurePoseBoneIds();
        // (the film's players' guns as the Players page has them, for what the game already has of the film)
        ReapplyPlayersGuns();
        // (a frame much slower than the ones before, for the log: how long since the last, and how long the actors
        // took of the one before)
        const auto startedAt = std::chrono::steady_clock::now();
        static std::optional<std::chrono::steady_clock::time_point> lastStarted;
        static std::chrono::steady_clock::time_point lastLogged;
        static double lastTook = 0.0;
        if (lastStarted)
        {
            const auto gap = std::chrono::duration<double, std::milli>(startedAt - *lastStarted).count();
            if (gap > 100.0 && gap < 5000.0 && startedAt - lastLogged > std::chrono::seconds(2))
            {
                lastLogged = startedAt;
                LOG_DEBUG("T6: a slow frame: {:.0f} ms since the one before, whose actors took {:.1f} ms", gap,
                          lastTook);
            }
        }
        lastStarted = startedAt;
        struct Took
        {
            std::chrono::steady_clock::time_point from;
            ~Took()
            {
                lastTook = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
            }
        } took{startedAt};

        // (what a multi-pass capture's pass leaves out of the world)
        ApplyPassElements();
        // (none while a pack loads: the models and animations of the one before go)
        if (!loadingPack.empty())
        {
            Components::ExternalPropRenderer::Publish({});
            Components::Props::PublishHeldPoses({});
            return;
        }
        // (those retired long enough, before this frame's are drawn)
        FreeRetired(false);
        if (const auto generation = Components::Actors::GetGeneration(); sceneGeneration != generation)
        {
            sceneGeneration = generation;
            scene = Components::Actors::GetActors();
        }

        const auto tick = Components::Playback::GetActorTick();
        const auto keysTick = Components::Playback::GetTimelineTick();
        // (the events passed since the frame before, as the timeline plays on)
        const bool playEvents = eventTick && tick > *eventTick && tick - *eventTick <= MAX_EVENT_STEP;
        const auto eventsFrom = eventTick.value_or(tick);
        eventTick = tick;
        std::vector<D3D11::ImagePlane> imagePlanes;
        std::vector<Components::ExternalPropRenderer::Instance> external;
        std::optional<std::filesystem::path> film;
        for (const auto& actor : scene)
        {
            if (!actor.placedProp || actor.hidden || tick < actor.placedProp->start || tick >= actor.placedProp->end)
                continue;
            // The Record tab's World only stream omits editor-placed props of either source.
            if (Components::Rendering::GetRenderingFlags() == Types::RenderingFlags_DrawWorld)
                continue;
            const auto keyed = Components::Props::WithKeyedPlacement(actor, keysTick);
            const auto& prop = *keyed.placedProp;
            if (prop.IsImage())
            {
                // a picture of the user's own: no model, drawn over the frame where it stands (or where what it
                // follows is now; not while that isn't there)
                D3D11::ImagePlane plane;
                plane.centre = keyed.position;
                auto axis = MathUtils::AnglesToAxis(glm::vec3(prop.pitch, keyed.yaw, prop.roll));
                // on a prop: at its bone (the one named, else its first), moved by the offset and turned by its
                // Turn along the bone's own axes, so it moves and turns as the prop does
                if (prop.imageTrack.kind == Types::TrackKind::Target &&
                    prop.imageTrack.target.kind == Types::BoneCameraTargetKind::Actor && prop.imageTrack.target.id > 0)
                {
                    const auto on = static_cast<std::uint32_t>(prop.imageTrack.target.id);
                    const auto other = std::ranges::find(scene, on, &Types::Actor::id);
                    if (other == scene.end() || other->hidden)
                        continue;
                    auto bone = LookUpActorBone(on, prop.imageTrack.bone);
                    if (!bone)
                        if (const auto names = ReadBoneNames(on); !names.empty())
                            bone = LookUpActorBone(on, names.front());
                    if (!bone)
                        continue;
                    plane.centre = bone->position + bone->axes * prop.imageOffset;
                    axis = bone->axes * axis;
                }
                plane.file = prop.image;
                plane.right = axis[1];  // (seen from in front, its right is the prop's left)
                plane.up = axis[2];
                plane.width = Types::ActorPlacedProp::IMAGE_WIDTH * prop.scale;
                plane.opacity = prop.imageOpacity;
                plane.brightness = prop.imageBrightness;
                plane.facesCamera = prop.imageFacesCamera;
                plane.wraps = prop.imageWraps && !prop.imageFacesCamera;
                plane.reach = prop.imageReach;
                plane.sceneLight = prop.imageLight;
                plane.stretch = prop.imageLockScale ? 1.0f : prop.imageHeightScale / std::max(prop.scale, 0.001f);
                imagePlanes.push_back(std::move(plane));
                continue;
            }
            if (!prop.externalObj.empty())
            {
                if (!film) film = Theater::GetFilmPath();
                const auto path = Components::ExternalPropPath::Resolve(*film, prop.externalObj);
                if (!path.empty())
                {
                    Components::ExternalPropRenderer::Instance placement{path, keyed.position,
                        MathUtils::AnglesToAxis({prop.pitch, keyed.yaw, prop.roll}), prop.scale, prop.materialTints};
                    for (const auto& [material, image] : prop.materialTextures)
                        placement.materialTextures[material] = Components::ExternalPropPath::Resolve(*film, image);
                    const auto clips = Components::Actors::GetCatalog();
                    const auto sample = [&](const std::string& name) -> std::shared_ptr<const Types::AnimationPose> {
                        if (!clips || name.empty() || prop.clipRig.empty()) return {};
                        const auto& entries = clips->animations;
                        auto it = std::ranges::lower_bound(entries, name, {}, &Types::ActorCatalog::Animation::name);
                        if (it == entries.end() || it->name != name || !(it->duration > 0)) return {};
                        const double cycles = (tick - prop.start) / (1000.0 * it->duration);
                        const float time = static_cast<float>(it->loop ? cycles - std::floor(cycles) : std::min(1.0, cycles));
                        auto pose = GetAnimationPose(name, prop.clipRig, time);
                        return pose ? std::make_shared<Types::AnimationPose>(std::move(*pose)) : nullptr;
                    };
                    placement.basePose = sample(prop.baseClip);
                    placement.upperPose = sample(prop.upperClip);
                    external.push_back(std::move(placement));
                }
                continue;
            }
            drawing = Drawing::Prop;
            Draw(actor.id, {prop.model}, keyed.position, glm::vec3(prop.pitch, keyed.yaw, prop.roll), prop.scale);
            drawing = Drawing::Game;
        }
        D3D11::SetImagePlanes(std::move(imagePlanes));
        // (the props' bones by name, for what is put on them: read once for each prop's model)
        {
            std::lock_guard lock(propBonesMutex);
            std::erase_if(propBones, [&](const auto& entry) {
                return std::ranges::find(scene, entry.first, &Types::Actor::id) == scene.end();
            });
            for (const auto& actor : scene)
            {
                if (!actor.placedProp || actor.placedProp->IsImage())
                    continue;
                auto& kept = propBones[actor.id];
                if (kept.first == actor.placedProp->model && !kept.second.empty())
                    continue;
                kept = {actor.placedProp->model, ReadBoneNames(actor.id)};
            }
        }

        Components::ExternalPropRenderer::Publish(std::move(external));

        // the people (and the others with models): at their place, playing what their clips and legs show now
        const auto previewing = Components::Props::GetAnimationPreview();
        const auto catalogNow = Components::Actors::GetCatalog();
        std::erase_if(actorModels, [&](const auto& entry) {
            return std::ranges::find(scene, entry.first, &Types::Actor::id) == scene.end();
        });
        std::erase_if(animationMasks, [&](const auto& entry) {
            const auto actor = std::ranges::find(scene, entry.first, &Types::Actor::id);
            return actor == scene.end() || !actor->upperBodyOverlay;
        });
        if (previewing != previewedAnimation)
        {
            previewedAnimation = previewing;
            previewStart = GetTickCount64();
        }
        const auto selectedForRelease = Components::Playback::IsPaused() && !previewing
                                            ? Components::Actors::GetSelected()
                                            : std::nullopt;
        std::vector<Components::Props::HeldPose> heldPoses;
        std::set<std::uint32_t> lit;  // the killstreaks drawn, whose effects run on
        std::vector<const Types::Actor*> droppedLasers;  // those whose gun with a laser lies let go
        struct SceneEvent
        {
            const Types::Actor* actor;
            const Types::ActorEvent* event;
            std::uint32_t shot;
        };
        std::vector<SceneEvent> passedEvents;
        for (const auto& actor : scene)
        {
            if (actor.placedProp || actor.light || actor.effect || actor.mortar || actor.models.empty() ||
                !Components::Actors::IsVisible(actor, tick))
                continue;
            const auto placement = PlaceActor(actor, tick);
            const auto layers = Components::Actors::GetLayers(actor, tick, Components::Actors::GetBody(actor));
            auto shown = ActorLogic::WeighLayers(
                layers, [](const std::string&) { return PoseLogic::SpineKind::AtRest; });
            // (Preferences: Moving faces off, the faces stay still)
            const bool movingFaces = PreferencesConfiguration::Get().movingFaces;
            if (!movingFaces)
                shown.faces.clear();
            // (the animation browser's preview on the selected actor: the animation alone, playing from when it was
            // first hovered, over and over)
            // (once hovered a moment: going down the list doesn't make the actor's tree again for each one passed)
            constexpr std::uint64_t PREVIEW_DELAY = 250;
            const bool preview = previewing && Components::Actors::GetSelected() == actor.id &&
                                 animationParts.contains(*previewing) && GetTickCount64() - previewStart >= PREVIEW_DELAY;
            if (preview)
            {
                const auto elapsed = static_cast<float>(GetTickCount64() - previewStart - PREVIEW_DELAY) / 1000.0f;
                shown.animations = {{.animation = *previewing, .time = elapsed, .weight = 1.0f}};
                // (an upper body one over the legs' idle, as a clip of it plays)
                // (a pt_ one over its own stance's legs: crouched, prone or standing, with its gun's)
                if (previewing->starts_with("pt_"))
                    if (const auto legs = StanceUnder(*previewing); animationParts.contains(legs))
                        shown.animations.push_back(
                            {.animation = legs, .time = elapsed, .weight = ActorLogic::LEGS_WEIGHT});
            }
            // (with no clip showing, a person stands in the players' idle, not its model's T of a rest pose)
            if (shown.animations.empty() && Components::Actors::GetActorKind(actor) == Types::ActorKind::Human)
                for (const auto idle : ActorLogic::IDLE_ANIMATIONS)
                    if (animationParts.contains(idle))
                    {
                        shown.animations.push_back({.animation = std::string(idle), .time = 0.0f, .weight = 1.0f});
                        break;
                    }
            OverlayPlayback overlayPlayback{.mask = GetMaskedAnimation(actor)};
            if (const auto& overlay = actor.upperBodyOverlay; overlayPlayback.mask && !preview)
            {
                overlayPlayback.weight = OverlayBlend(tick, overlay->start, overlay->length, overlay->blendIn);
                overlayPlayback.loop = overlay->loop;
                if (overlayPlayback.weight > 0.0f)
                {
                    overlayPlayback.time = overlay->offset + (tick - overlay->start) / 1000.0f * overlay->speed;
                    // Keep the base pose on every channel the masked animation leaves out.
                    const float baseWeight = std::lerp(1.0f, ActorLogic::LEGS_WEIGHT, overlayPlayback.weight);
                    for (auto& entry : shown.animations)
                        entry.weight *= baseWeight;
                }
            }
            // (what it shows, as that changes: for the log)
            {
                std::string names;
                for (const auto& entry : shown.animations)
                    names += std::format("{}{} {:.2f}", names.empty() ? "" : ", ",
                                         entry.clip ? entry.clip->animation : entry.animation, entry.weight);
                if (overlayPlayback.weight > 0.0f)
                    names += std::format(" | overlay {} {:.2f}", actor.upperBodyOverlay->animation,
                                         overlayPlayback.weight);
                // (and its path's points)
                if (actor.movement == Types::ActorMovement::Path)
                {
                    names += " | path";
                    for (const auto& point : actor.path)
                        names += std::format(" ({:.0f} {:.0f} {:.0f})", point.x, point.y, point.z);
                }
                if (auto& last = lastShown[actor.id]; last != names)
                {
                    last = names;
                    LOG_DEBUG("T6: actor {} ({} clips) shows: {}", actor.id, actor.clips.size(),
                              names.empty() ? "nothing" : names);
                }
            }
            // (its gun in its right hand and the one on its back, by their world models: worked out again only as
            // the actors or the catalog change, not each frame)
            auto& own = actorModels[actor.id];
            const bool gunless = Components::Rendering::GetRenderingFlags() == Types::RenderingFlags_DrawPlayers &&
                                 !(Components::Rendering::GetGreenScreenKeeps() & Components::Rendering::GreenScreen_Guns);
            // (its gun's magazine out in a reload, which falls on its own; its gun held in its dead hand, drawn on its own)
            const auto drops = UpdateDrops(actor, tick);
            if (own.generation != sceneGeneration || own.catalog != catalogNow.get() || own.gunless != gunless ||
                own.magazineOut != drops.magazineOut ||
                own.gunHeld != drops.gunHeld || own.gunDropped != drops.gunDropped)
            {
                own.gunHeld = drops.gunHeld;
                own.gunDropped = drops.gunDropped;
                own.generation = sceneGeneration;
                own.catalog = catalogNow.get();
                own.gunless = gunless;
                own.magazineOut = drops.magazineOut;
                own.models = actor.models;
                // (a helicopter's blades standing still left out: its blurred ones spin)
                if (const auto killstreak = Components::KillstreakLogic::FindByModels(actor.models))
                    for (const auto& rotor : Components::KillstreakLogic::Get(*killstreak).rotors)
                        if (!rotor.hide.empty())
                            own.models.push_back(
                                std::format("!{}^0", ScriptString(std::string(rotor.hide).c_str()) & 0xFFFF));
                own.heldModels.clear();
                if (!gunless && !actor.weapon.empty() && drops.gunHeld)
                    AddWeapon(own.heldModels, actor.weapon, actor.attachments, actor.camo, "tag_weapon_right");
                else if (!gunless && !actor.weapon.empty() && !drops.gunDropped)
                    AddWeapon(own.models, actor.weapon, actor.attachments, actor.camo, "tag_weapon_right",
                              !drops.magazineOut, actor.gunOffset, actor.gunAngles);
                if (!gunless && !actor.stowedWeapon.empty())
                {
                    const auto [stowOffset, stowAngles] = StowedPlacement(actor.stowedWeapon);
                    AddWeapon(own.models, actor.stowedWeapon, actor.stowedAttachments, actor.stowedCamo,
                              "tag_stowed_back", true, stowOffset, stowAngles);
                }
            }
            // (its clips' animations, those starting soonest first)
            std::vector<std::string> upcoming;
            {
                std::vector<std::size_t> order(actor.clips.size());
                std::iota(order.begin(), order.end(), std::size_t{0});
                std::ranges::stable_sort(order, {}, [&](std::size_t i) {
                    const auto& clip = actor.clips[i];
                    return clip.start + clip.length < tick ? std::numeric_limits<std::uint32_t>::max() : clip.start;
                });
                for (const auto i : order)
                    if (std::ranges::find(upcoming, actor.clips[i].animation) == upcoming.end())
                        upcoming.push_back(actor.clips[i].animation);
                // (and its face's, so a face changing doesn't make its tree again: the players' faces its Auto has,
                // and those of its Face row)
                if (movingFaces)
                {
                    if (actor.face == Types::ActorFace::Auto)
                        for (const auto face : ActorLogic::FACE_ANIMATIONS)
                            if (std::ranges::find(upcoming, face) == upcoming.end())
                                upcoming.emplace_back(face);
                    for (const auto& clip : actor.faceClips)
                        if (std::ranges::find(upcoming, clip.animation) == upcoming.end())
                            upcoming.push_back(clip.animation);
                }
            }
            // (a killstreak as the game's vehicle code moves it: a car on the ground under its wheels, leaning; a
            // helicopter tilted and drifting where it hovers; the care package falling from its drone)
            auto position = placement.position;
            // (tilted about its feet by its Tilt: up and down, and over)
            glm::vec3 angles(actor.pitch, placement.yaw, actor.roll);
            const auto killstreak = Components::KillstreakLogic::FindByModels(actor.models);
            if (!killstreak && actor.movement == Types::ActorMovement::Path && actor.followGround)
            {
                // Match the path ground range used in Black Ops. Keep authored height where there is no surface.
                const auto hit = Functions::TraceMap(position + glm::vec3(0.0f, 0.0f, 32.0f),
                                                     position - glm::vec3(0.0f, 0.0f, 96.0f));
                if (hit)
                    position.z = hit->z;
            }
            // (one that shoots at another actor faces it)
            if (const auto target = GetShootTarget(actor, tick))
            {
                const auto toward = *target - position;
                if (glm::length(glm::vec2(toward)) > 1.0f)
                    angles.y = glm::degrees(std::atan2(toward.y, toward.x));
            }
            if (killstreak)
            {
                const auto& info = Components::KillstreakLogic::Get(*killstreak);
                const auto body = Components::Actors::GetVehicleBody(actor, tick);
                if (body)
                {
                    if (info.vehicleClass == Types::VehicleClass::Car)
                    {
                        LayOnGround(info.wheels, position, angles);
                        // (its Tilt on top of how the ground has it)
                        angles.x += actor.pitch;
                        angles.z += actor.roll;
                    }
                    else
                    {
                        position += body->drift;
                        angles.x = body->pitch + actor.pitch;
                        angles.z = body->roll + actor.roll;
                    }
                }
                position.z += Components::VehicleLogic::GetDropHeight(actor, tick);
                PoseKillstreak(actor, info, tick, position, angles.y, body, shown);
            }
            // (its left hand on its gun's grip, as the game puts a player's: for a person with the gun in hand, drawn
            // or not, as a pass that leaves the guns out keeps the arms as the others have them)
            std::optional<LeftHand::Input> grip;
            if (!killstreak && !actor.weapon.empty() && !drops.gunHeld && !drops.gunDropped)
                grip = GripFor(actor, shown);
            drawing = Drawing::Person;
            Draw(actor.id, own.models, position, angles, 1.0f, glm::vec3(0.0f, 0.0f, 40.0f), &shown, &upcoming,
                 killstreak ? Components::SceneObject::Killstreaks : Components::SceneObject::Actors, overlayPlayback,
                 grip ? &*grip : nullptr);
            drawing = Drawing::Game;
            if (!actor.props.empty())
                if (const auto owner = drawnModels.find(actor.id); owner != drawnModels.end() && owner->second.drawn)
                    DrawHeldProps(actor, owner->second, tick, keysTick, selectedForRelease == actor.id, heldPoses);
            // (its gun held in its dead hand, where the hand is now)
            if (!own.heldModels.empty())
                if (const auto drawn = drawnModels.find(actor.id); drawn != drawnModels.end() && drawn->second.drawn)
                {
                    float axis[3][3]{}, origin[3]{};
                    if (HeldPlace(drawn->second, axis, origin))
                    {
                        drawing = Drawing::Prop;
                        Draw(HELD_KEY | actor.id, own.heldModels, glm::vec3(origin[0], origin[1], origin[2]),
                             AxisToAngles(axis), 1.0f);
                        drawing = Drawing::Game;
                    }
                }
            // (a measured reload's magazine in the hand: on the hand's bone as it's drawn now, held as the profile
            // measured the hand holding it)
            if (drops.heldMagazine && !gunless)
                if (const auto drawn = drawnModels.find(actor.id); drawn != drawnModels.end() && drawn->second.drawn)
                {
                    float axis[3][3]{}, origin[3]{};
                    if (GetTag(drawn->second, drops.heldMagazine->bone.c_str(), axis, origin))
                    {
                        const glm::mat4 hand(glm::vec4(axis[0][0], axis[0][1], axis[0][2], 0.0f),
                                             glm::vec4(axis[1][0], axis[1][1], axis[1][2], 0.0f),
                                             glm::vec4(axis[2][0], axis[2][1], axis[2][2], 0.0f),
                                             glm::vec4(origin[0], origin[1], origin[2], 1.0f));
                        const auto model = hand * drops.heldMagazine->model;
                        float held[3][3]{};
                        for (int i = 0; i < 3; ++i)
                            for (int j = 0; j < 3; ++j)
                                held[i][j] = model[i][j];
                        drawing = Drawing::Prop;
                        Draw(HAND_MAGAZINE_KEY | actor.id, {drops.heldMagazine->modelName}, glm::vec3(model[3]),
                             AxisToAngles(held), drops.heldMagazine->scale);
                        drawing = Drawing::Game;
                    }
                }
            // (a shotgun shell in the left hand's fingers as the hand loads it)
            if (drops.handShell && !gunless)
                if (const auto drawn = drawnModels.find(actor.id); drawn != drawnModels.end() && drawn->second.drawn)
                    if (const auto place = ShellPlace(drawn->second))
                    {
                        float axis[3][3]{};
                        for (int i = 0; i < 3; ++i)
                            for (int j = 0; j < 3; ++j)
                                axis[i][j] = (*place)[i][j];
                        drawing = Drawing::Prop;
                        Draw(HAND_SHELL_KEY | actor.id, {SHELL_MODEL}, glm::vec3((*place)[3]), AxisToAngles(axis),
                             *drops.handShell);
                        drawing = Drawing::Game;
                    }
            // (a reload's new magazine in its left hand, then going into the gun: held as the gun has it, at the
            // palm, and moved to the gun's own place for it as it goes in)
            if (drops.handMagazine && !gunless)
                if (const auto drawn = drawnModels.find(actor.id); drawn != drawnModels.end() && drawn->second.drawn)
                {
                    glm::mat3 axes{1.0f};
                    glm::vec3 inGun{0.0f}, palm{0.0f};
                    const auto& part = *drops.handMagazine->part;
                    if (MagazinePlace(drawn->second, actor.weapon, part, axes, inGun) && LeftPalm(drawn->second, palm))
                    {
                        const auto t = drops.handMagazine->blend;
                        const auto eased = t * t * (3.0f - 2.0f * t);
                        // (the palm holds it about its middle, below its top where the gun takes it)
                        const auto held = palm - axes[2] * 2.0f;
                        const auto at = glm::mix(held, inGun, eased);
                        float axis[3][3]{};
                        for (int i = 0; i < 3; ++i)
                            for (int j = 0; j < 3; ++j)
                                axis[i][j] = axes[i][j];
                        drawing = Drawing::Prop;
                        Draw(HAND_MAGAZINE_KEY | actor.id, {part.model}, at, AxisToAngles(axis), 1.0f);
                        drawing = Drawing::Game;
                    }
                }
            // (its lights, and the RC-XD's treads as it drives)
            if (killstreak)
                if (const auto drawn = drawnModels.find(actor.id); drawn != drawnModels.end() && drawn->second.drawn)
                {
                    const auto& info = Components::KillstreakLogic::Get(*killstreak);
                    RunKillstreakEffects(actor, info, drawn->second);
                    lit.insert(actor.id);
                    if (playEvents)
                        PlayTreads(actor, info, drawn->second, eventsFrom, tick);
                }
            // (a Laser Sight's beam from the gun)
            if (!gunless && std::ranges::any_of(actor.attachments,
                                                [](const std::string& name) { return name.starts_with("steadyaim"); }))
            {
                // (from wherever the gun is: in its hands, in its dead hand, or let go in a death, which is drawn
                // with the drops, after the actors)
                if (drops.gunDropped)
                    droppedLasers.push_back(&actor);
                else if (const auto gun = GunDrawn(actor.id, drops.gunHeld, false))
                    DrawLaser(*gun, actor.laserColor, 0, actor.laserRange);
            }
            if (playEvents)
                if (const auto drawn = drawnModels.find(actor.id); drawn != drawnModels.end())
                {
                    for (const auto& fired : Components::Actors::GetFiredEvents(actor, eventsFrom, tick))
                        passedEvents.push_back({&actor, fired.event, fired.shot});
                    // (a person's or dog's footsteps as it moves)
                    if (!Components::KillstreakLogic::FindByModels(actor.models))
                        PlayFootsteps(actor, drawn->second, position, tick);
                }
        }

        // Wait for every pose so a shot can resolve its target's bones regardless of actor order.
        for (const auto& [actor, event, shot] : passedEvents)
            if (const auto drawn = drawnModels.find(actor->id); drawn != drawnModels.end() && drawn->second.drawn)
                PlayEvent(*actor, drawn->second, *event, shot);

        // what fell from the actors' guns (only for those drawn this frame)
        {
            std::set<std::uint32_t> shown;
            for (const auto& actor : scene)
                if (const auto drawn = drawnModels.find(actor.id); drawn != drawnModels.end() && drawn->second.drawn)
                    shown.insert(actor.id);
            DrawDrops(tick, shown);
            for (const auto* actor : droppedLasers)
                if (const auto gun = GunDrawn(actor->id, false, true))
                    DrawLaser(*gun, actor->laserColor, 0, actor->laserRange);
        }

        // the scene's effects, on their own, and the effect browser's preview
        Components::Props::PublishHeldPoses(std::move(heldPoses));
        // the scene's effects, on their own
        PlaySceneEffects(tick);
        PlayFiredDrops(tick);
        PlayGrenades(tick);
        PlayEffectPreview();

        // the browser's preview, in front of the camera as a prop put in the scene goes
        if (const auto preview = Components::Props::GetPreview())
        {
            drawing = Drawing::Prop;
            Draw(PREVIEW_KEY, {preview->model}, Functions::FindPlace(preview->origin, preview->direction, PLACE_AHEAD),
                 glm::vec3(0.0f, preview->yaw, 0.0f), 1.0f);
            drawing = Drawing::Game;
        }

        EndKillstreakEffects(lit);
        RestartEffectsAfterJump();
        // those not drawn this frame go
        std::erase_if(drawnModels, [](auto& entry) {
            auto& drawn = entry.second;
            const bool gone = !drawn.drawn;
            drawn.drawn = false;
            if (gone)
                Retire(drawn);
            return gone;
        });
        RefreshOwnHandles();
        LookUpRequestedActorBones();
    }

    std::optional<Types::TargetBone> GetLightAttachment(std::uint32_t actorId, const std::string& bone)
    {
        const auto drawn = drawnModels.find(actorId);
        float axis[3][3]{}, origin[3]{};
        if (drawn == drawnModels.end() || !GetTag(drawn->second, bone.c_str(), axis, origin))
            return std::nullopt;
        const glm::vec3 position(origin[0], origin[1], origin[2]);
        const glm::mat3 axes(glm::vec3(axis[0][0], axis[0][1], axis[0][2]),
                             glm::vec3(axis[1][0], axis[1][1], axis[1][2]),
                             glm::vec3(axis[2][0], axis[2][1], axis[2][2]));
        const auto entity = GetEntity(drawn->second.handle);
        if (!entity)
            return std::nullopt;
        const glm::vec3 root(entity->pose.origin[0], entity->pose.origin[1], entity->pose.origin[2]);
        return Types::TargetBone{position, axes, root, entity->pose.angles[1]};
    }

    void ReleaseAll()
    {
        Components::ExternalPropRenderer::ResetScene();
        Components::Props::PublishHeldPoses({});
        StopSceneEffects();
        for (const auto& [key, drawn] : drawnModels)
            Release(drawn);
        drawnModels.clear();
        RefreshOwnHandles();
        FreeRetired(true);
    }

    std::optional<Types::AnimationPose> GetAnimationPose(std::string_view animation, std::string_view model, float time)
    {
        // (none while a pack loads: the assets go and come)
        if (packBusy)
            return std::nullopt;
        std::shared_lock lock(catalogMutex, std::try_to_lock);
        if (!lock.owns_lock())
            return std::nullopt;
        const auto parts = animationParts.find(animation);
        const auto found = modelPointers.find(model);
        if (parts == animationParts.end() || found == modelPointers.end())
            return std::nullopt;
        // (an upper body pt_ one over its stance's legs, as it plays over them: prone, crouched or standing)
        const bool upperBody = *(parts->second + PARTS_ASSET_TYPE) == ASSET_TYPE_UPPER_BODY;
        const auto stance = upperBody ? StanceUnder(animation) : std::string();
        const auto underParts = upperBody ? animationParts.find(stance) : animationParts.end();
        const auto body = ViewModel(found->second);
        if (!body)
            return std::nullopt;

        std::lock_guard poses(poseMutex);
        const auto key = std::pair(std::string(animation), std::string(model));
        auto it = decodedPoses.find(key);
        if (it == decodedPoses.end())
        {
            if (decodedPoses.size() > 64)
                decodedPoses.clear();
            it = decodedPoses.emplace(key, Decode(parts->second, *body, true)).first;
        }
        if (!it->second)
            return std::nullopt;
        auto& decoded = *it->second;
        const DecodedPose* under = nullptr;
        if (underParts != animationParts.end())
        {
            const auto underKey = std::pair(stance, std::string(model));
            auto below = decodedPoses.find(underKey);
            if (below == decodedPoses.end())
                below = decodedPoses.emplace(underKey, Decode(underParts->second, *body, true)).first;
            if (below->second)
                under = &*below->second;
        }

        const float frame = std::clamp(time, 0.0f, 1.0f) * decoded.numFrames;
        auto pose = PoseAt(decoded, *body, frame, under);
        // (the names of the bones the reload profiles look for, by their script strings: see poseBoneIds)
        for (std::size_t k = 0; k < POSE_BONES.size(); ++k)
            if (const auto id = poseBoneIds[k].load())
                for (std::uint32_t b = 0; b < body->numBones; ++b)
                    if (body->boneNames[b] == id - 1)
                        pose.names[b] = POSE_BONES[k];
        const auto strings = *reinterpret_cast<const std::uint8_t* const*>(GetGameAddresses().scrStrings());
        if (decoded.boneNames.empty() && strings)
        {
            decoded.boneNames.resize(body->numBones);
            for (std::uint32_t i = 0; i < body->numBones; ++i)
            {
                const auto text = reinterpret_cast<const char*>(strings + 24u * body->boneNames[i] + 4);
                if (!IsBadReadPtr(text, 64)) decoded.boneNames[i].assign(text, strnlen(text, 64));
            }
        }
        if (!decoded.boneNames.empty()) pose.names = decoded.boneNames;
        // (tags far off a bone with nothing below them would draw as long lines out of the body: left out)
        constexpr float HELPER_TAG_DISTANCE = 25.0f;
        std::vector<bool> hasChildren(body->numBones);
        for (const auto parent : pose.parents)
            if (parent >= 0)
                hasChildren[parent] = true;
        for (std::uint32_t b = body->numRootBones; b < body->numBones; ++b)
        {
            const auto t = body->trans + (b - body->numRootBones) * body->transStride;
            if (!hasChildren[b] && glm::length(glm::vec3(t[0], t[1], t[2])) > HELPER_TAG_DISTANCE)
                pose.parents[b] = -1;
        }
        return pose;
    }

    std::optional<Types::WeaponRig> GetWeaponRig(std::string_view weapon)
    {
        std::lock_guard lock(rigMutex);
        const auto found = rigs.find(weapon);
        return found != rigs.end() ? found->second : std::nullopt;
    }

    namespace
    {
        // the texture's view, with a reference of our own; none when the game let it go as it was asked
        ID3D11ShaderResourceView* TakeLaserView(const void* image)
        {
            __try
            {
                const auto texture = *static_cast<void* const*>(image);
                if (!IsDrawableTexture(texture))
                    return nullptr;
                ID3D11ShaderResourceView* view = nullptr;
                if (FAILED(static_cast<IUnknown*>(texture)->QueryInterface(__uuidof(ID3D11ShaderResourceView),
                                                                           reinterpret_cast<void**>(&view))))
                    return nullptr;
                return view;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return nullptr;
            }
        }

        // a texture's largest picture as red, green, blue and alpha bytes; none for a format not read here
        std::optional<std::vector<std::uint8_t>> ReadPicture(const std::uint8_t* data, std::uint32_t pitch,
                                                             std::uint32_t width, std::uint32_t height, DXGI_FORMAT format)
        {
            std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4, 0);
            const auto put = [&](std::uint32_t x, std::uint32_t y, std::uint8_t r, std::uint8_t g, std::uint8_t b,
                                 std::uint8_t a) {
                if (x >= width || y >= height)
                    return;
                const auto at = (static_cast<std::size_t>(y) * width + x) * 4;
                pixels[at] = r;
                pixels[at + 1] = g;
                pixels[at + 2] = b;
                pixels[at + 3] = a;
            };
            const bool bc1 = format == DXGI_FORMAT_BC1_UNORM || format == DXGI_FORMAT_BC1_UNORM_SRGB;
            const bool bc3 = format == DXGI_FORMAT_BC3_UNORM || format == DXGI_FORMAT_BC3_UNORM_SRGB;
            if (bc1 || bc3)
            {
                const std::uint32_t blockSize = bc1 ? 8 : 16;
                for (std::uint32_t by = 0; by < (height + 3) / 4; ++by)
                    for (std::uint32_t bx = 0; bx < (width + 3) / 4; ++bx)
                    {
                        const auto block = data + static_cast<std::size_t>(by) * pitch + bx * blockSize + (bc1 ? 0 : 8);
                        const auto c0 = static_cast<std::uint16_t>(block[0] | (block[1] << 8)),
                                   c1 = static_cast<std::uint16_t>(block[2] | (block[3] << 8));
                        const auto expand = [](std::uint16_t c) {
                            return std::array<std::int32_t, 3>{((c >> 11) & 31) * 255 / 31, ((c >> 5) & 63) * 255 / 63,
                                                               (c & 31) * 255 / 31};
                        };
                        const auto a = expand(c0), b = expand(c1);
                        std::array<std::array<std::int32_t, 4>, 4> colours{};
                        colours[0] = {a[0], a[1], a[2], 255};
                        colours[1] = {b[0], b[1], b[2], 255};
                        if (c0 > c1 || bc3)
                        {
                            colours[2] = {(2 * a[0] + b[0]) / 3, (2 * a[1] + b[1]) / 3, (2 * a[2] + b[2]) / 3, 255};
                            colours[3] = {(a[0] + 2 * b[0]) / 3, (a[1] + 2 * b[1]) / 3, (a[2] + 2 * b[2]) / 3, 255};
                        }
                        else
                        {
                            colours[2] = {(a[0] + b[0]) / 2, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2, 255};
                            colours[3] = {0, 0, 0, 0};
                        }
                        const auto picks = static_cast<std::uint32_t>(block[4]) | (block[5] << 8) | (block[6] << 16) |
                                           (static_cast<std::uint32_t>(block[7]) << 24);
                        for (std::uint32_t i = 0; i < 16; ++i)
                        {
                            const auto& colour = colours[(picks >> (i * 2)) & 3];
                            put(bx * 4 + i % 4, by * 4 + i / 4, static_cast<std::uint8_t>(colour[0]),
                                static_cast<std::uint8_t>(colour[1]), static_cast<std::uint8_t>(colour[2]),
                                static_cast<std::uint8_t>(colour[3]));
                        }
                    }
                return pixels;
            }
            const bool rgba = format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            const bool bgra = format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                              format == DXGI_FORMAT_B8G8R8X8_UNORM;
            if (!rgba && !bgra)
                return std::nullopt;
            for (std::uint32_t y = 0; y < height; ++y)
                for (std::uint32_t x = 0; x < width; ++x)
                {
                    const auto pixel = data + static_cast<std::size_t>(y) * pitch + x * 4;
                    put(x, y, pixel[rgba ? 0 : 2], pixel[1], pixel[rgba ? 2 : 0], pixel[3]);
                }
            return pixels;
        }
    }  // namespace

    void OnRenderFrame()
    {
        // (the laser's own picture in white, for a beam of another colour: made once the game has its texture, and
        // tried again now and then until it has)
        static const void* madeFrom = nullptr;
        static std::uint32_t frames = 0;
        // (the game's device made again, a vid_restart's: ours was the old one's)
        static std::uint32_t resets = D3D11::GetResetCount();
        if (const auto now = D3D11::GetResetCount(); now != resets)
        {
            resets = now;
            laserPictureMade = false;
            madeFrom = nullptr;
        }
        const auto image = laserPictureOf.load();
        const auto white = laserWhiteImage.load();
        if (!image || !white || laserPictureMade || (frames++ % 30) != 0)
            return;
        const auto device = D3D11::GetDevice();
        const auto context = D3D11::GetContext();
        if (!device || !context || !Readable(image, GFX_IMAGE_SIZE) || !Readable(white, GFX_IMAGE_SIZE))
            return;
        const auto view = TakeLaserView(image);
        if (!view)
            return;
        ID3D11Resource* resource = nullptr;
        view->GetResource(&resource);
        ID3D11Texture2D* texture = nullptr;
        if (resource)
            resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&texture));
        std::string outcome = "its texture isn't a flat one";
        if (texture && view != madeFrom)
        {
            D3D11_TEXTURE2D_DESC desc{};
            texture->GetDesc(&desc);
            auto readable = desc;
            readable.Usage = D3D11_USAGE_STAGING;
            readable.BindFlags = 0;
            readable.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            readable.MiscFlags = 0;
            ID3D11Texture2D* copy = nullptr;
            outcome = std::format("its texture ({}x{}, format {}) couldn't be read", desc.Width, desc.Height,
                                  static_cast<int>(desc.Format));
            if (desc.SampleDesc.Count == 1 && SUCCEEDED(device->CreateTexture2D(&readable, nullptr, &copy)) && copy)
            {
                context->CopyResource(copy, texture);
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(context->Map(copy, 0, D3D11_MAP_READ, 0, &mapped)) && mapped.pData)
                {
                    auto pixels = ReadPicture(static_cast<const std::uint8_t*>(mapped.pData), mapped.RowPitch, desc.Width,
                                              desc.Height, desc.Format);
                    context->Unmap(copy, 0);
                    std::int32_t brightest = 0;
                    if (pixels)
                        for (std::size_t at = 0; at + 3 < pixels->size(); at += 4)
                        {
                            const auto value = std::max({(*pixels)[at], (*pixels)[at + 1], (*pixels)[at + 2]});
                            (*pixels)[at] = (*pixels)[at + 1] = (*pixels)[at + 2] = value;
                            brightest = std::max<std::int32_t>(brightest, value);
                        }
                    // (nothing in it yet: the game streams its pictures in, and this one may not have come)
                    if (pixels && brightest >= 32)
                    {
                        const bool srgb = desc.Format == DXGI_FORMAT_BC1_UNORM_SRGB ||
                                          desc.Format == DXGI_FORMAT_BC3_UNORM_SRGB ||
                                          desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                                          desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
                        D3D11_TEXTURE2D_DESC made{};
                        made.Width = desc.Width;
                        made.Height = desc.Height;
                        made.MipLevels = 1;
                        made.ArraySize = 1;
                        made.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
                        made.SampleDesc.Count = 1;
                        made.Usage = D3D11_USAGE_IMMUTABLE;
                        made.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                        D3D11_SUBRESOURCE_DATA initial{};
                        initial.pSysMem = pixels->data();
                        initial.SysMemPitch = desc.Width * 4;
                        ID3D11Texture2D* ours = nullptr;
                        ID3D11ShaderResourceView* oursView = nullptr;
                        if (SUCCEEDED(device->CreateTexture2D(&made, &initial, &ours)) && ours &&
                            SUCCEEDED(device->CreateShaderResourceView(ours, nullptr, &oursView)) && oursView)
                        {
                            // (our image: the white one's, which the game draws with as it is, with our texture; kept
                            // for as long as the game runs)
                            std::memcpy(laserPicture.data(), white, GFX_IMAGE_SIZE);
                            *reinterpret_cast<void**>(laserPicture.data()) = oursView;
                            laserPictureMade = true;
                            outcome = std::format("made from its texture ({}x{}, format {}, brightest {})", desc.Width,
                                                  desc.Height, static_cast<int>(desc.Format), brightest);
                        }
                        else
                            outcome = "the white one couldn't be made";
                        if (ours)
                            ours->Release();
                    }
                    else
                        outcome = pixels ? std::format("its texture has nothing in it yet (brightest {})", brightest)
                                         : std::format("its texture's format {} isn't one read here",
                                                       static_cast<int>(desc.Format));
                }
                copy->Release();
            }
        }
        if (view != madeFrom || laserPictureMade)
            LOG_DEBUG("T6: a coloured laser's own picture in white: {}", outcome);
        // (the same texture isn't read again until the game has another there)
        madeFrom = laserPictureMade ? nullptr : view;
        if (texture)
            texture->Release();
        if (resource)
            resource->Release();
        view->Release();
    }

    std::vector<Types::ActorNotetrack> GetAnimationNotetracks(std::string_view animation)
    {
        std::lock_guard lock(notetrackMutex);
        const auto found = animationNotetracks.find(animation);
        return found != animationNotetracks.end() ? found->second : std::vector<Types::ActorNotetrack>{};
    }
}  // namespace IWXMVM::T6::Props
