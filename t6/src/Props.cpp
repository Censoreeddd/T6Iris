#include "StdInclude.hpp"
#include "Props.hpp"

#include "Addresses.hpp"
#include "Components/Actors.hpp"
#include "Components/Playback.hpp"
#include "Components/Props.hpp"
#include "Mod.hpp"

namespace IWXMVM::T6::Props
{
    namespace
    {
        // the assets (T6's XAssetType: xmodelpieces, physpreset, physconstraints, destructibledef, xanim, xmodel, ...
        // col_map_mp at 12, from the names at 0xD4A8F0)
        constexpr std::int32_t ASSET_TYPE_XMODEL = 5;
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
        // DObjCreate (0x8DB490) drops out of the film with a DObj of more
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

        // the client's entities: 1,792 of them, each with its pose at the start
        constexpr std::size_t ENTITY_SIZE = 0x380;
        constexpr std::size_t POSE_ORIGIN = 0x2C;
        constexpr std::size_t POSE_ANGLES = 0x38;
        constexpr std::size_t ENTITY_NUMBER = 0x1DC;
        // the handles props take, from the top of the client's entities (those the game gives its own client
        // entities start well under them)
        constexpr std::int32_t TOP_HANDLE = 0x6FF;
        constexpr std::int32_t MAX_HANDLES = 64;

        // a prop's place on the ground when it's put in the scene: in front of the camera, without a trace of the map
        constexpr float PLACE_AHEAD = 120.0f;

        // the preview's key among the drawn models
        constexpr std::uint32_t PREVIEW_KEY = 0xFFFFFFFF;

        struct Drawn
        {
            std::string model;
            std::int32_t handle = 0;
            void* obj = nullptr;
            bool drawn = false;
        };
        std::map<std::uint32_t, Drawn> drawnModels;  // by actor id

        std::optional<std::uint32_t> sceneGeneration;
        std::vector<Types::Actor> scene;
        bool loggedFirst = false;

        void* GetClientDObj(std::int32_t handle)
        {
            typedef void*(__cdecl * Com_GetClientDObj_t)(int handle, int localClientNum);
            return reinterpret_cast<Com_GetClientDObj_t>(GetGameAddresses().Com_GetClientDObj())(handle, 0);
        }

        std::uint8_t* GetEntity(std::int32_t handle)
        {
            const auto entities = *reinterpret_cast<std::uint8_t* const*>(GetGameAddresses().cgEntities());
            return entities ? entities + static_cast<std::size_t>(handle) * ENTITY_SIZE : nullptr;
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

        const void* FindModel(const std::string& name)
        {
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
            if (drawn.obj && GetClientDObj(drawn.handle) == drawn.obj)
                reinterpret_cast<Com_SafeClientDObjFree_t>(GetGameAddresses().Com_SafeClientDObjFree())(drawn.handle, 0);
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

        // Draws a model at a place, its DObj made the first time (and again once the game has freed it, as it frees the
        // client's DObjs with a map)
        void Draw(std::uint32_t key, const std::string& name, glm::vec3 origin, glm::vec3 angles, float scale)
        {
            auto found = drawnModels.find(key);
            if (found != drawnModels.end() &&
                (found->second.model != name || GetClientDObj(found->second.handle) != found->second.obj))
            {
                Release(found->second);
                drawnModels.erase(found);
                found = drawnModels.end();
            }
            if (found == drawnModels.end())
            {
                // (one of another map's stays out: the catalog says, without going through the assets each frame)
                const auto catalog = Components::Actors::GetCatalog();
                if (!catalog || !std::ranges::binary_search(catalog->props, name))
                    return;
                const auto model = FindModel(name);
                if (!model || CountBones(model) > MAX_DOBJ_BONES)
                    return;
                const auto handle = FindFreeHandle();
                if (!handle)
                    return;

                typedef void*(__cdecl * Com_ClientDObjCreate_t)(DObjModel * models, std::uint16_t numModels, void* tree,
                                                               int handle, int localClientNum);
                DObjModel models[1]{};
                models[0].model = model;
                const auto obj = reinterpret_cast<Com_ClientDObjCreate_t>(GetGameAddresses().Com_ClientDObjCreate())(
                    models, 1, nullptr, *handle, 0);
                if (!obj)
                    return;
                const auto entity = GetEntity(*handle);
                std::memset(entity, 0, ENTITY_SIZE);
                *reinterpret_cast<std::int32_t*>(entity + ENTITY_NUMBER) = *handle;
                found = drawnModels.emplace(key, Drawn{name, *handle, obj}).first;
                LOG_DEBUG("T6: made the prop {} ({} bones) on handle {:#x}", name, CountBones(model), *handle);
            }

            auto& drawn = found->second;
            const auto entity = GetEntity(drawn.handle);
            if (!entity)
                return;
            std::memcpy(entity + POSE_ORIGIN, &origin.x, sizeof(float) * 3);
            std::memcpy(entity + POSE_ANGLES, &angles.x, sizeof(float) * 3);

            // as the client's general entities are (0x7A1DD0): lit from a little above where it stands
            typedef void(__cdecl * R_AddDObjToScene_t)(void* obj, void* pose, int entnum, std::uint32_t renderFlags,
                                                       const float* lightingOrigin, const float* a, const float* b,
                                                       int c, int d, void* e, float f, float scale, int g);
            const glm::vec3 lighting = origin + glm::vec3(0.0f, 0.0f, 32.0f);
            const float zeros[2] = {};
            reinterpret_cast<R_AddDObjToScene_t>(GetGameAddresses().R_AddDObjToScene())(
                drawn.obj, entity, drawn.handle, 0, &lighting.x, &zeros[0], &zeros[1], -1, -1, nullptr, 0.0f,
                std::max(scale, 0.01f), 0);
            drawn.drawn = true;

            if (!loggedFirst)
            {
                loggedFirst = true;
                LOG_DEBUG("T6: drawing the prop {} at ({:.0f}, {:.0f}, {:.0f})", name, origin.x, origin.y, origin.z);
            }
        }
    }  // namespace

    void OnFilmStarted()
    {
        // (the game freed the DObjs with the last map)
        drawnModels.clear();
        sceneGeneration.reset();
        loggedFirst = false;

        auto catalog = std::make_shared<Types::ActorCatalog>();
        std::optional<std::uint8_t> mapZone;
        ForEachAsset([&](const XAssetEntry& entry) {
            if (entry.type == ASSET_TYPE_CLIPMAP_MP && !mapZone)
                mapZone = entry.zoneIndex;
        });
        std::set<std::string> names, mapNames;
        ForEachAsset([&](const XAssetEntry& entry) {
            if (entry.type != ASSET_TYPE_XMODEL)
                return;
            const auto name = GetAssetName(entry);
            // (a model with too many bones for a DObj can't be one; ',' starts the names of the defaults' copies)
            if (!name || !*name || *name == ',' || CountBones(entry.header) > MAX_DOBJ_BONES)
                return;
            names.emplace(name);
            if (mapZone && entry.zoneIndex == *mapZone)
                mapNames.emplace(name);
        });
        catalog->props.assign(names.begin(), names.end());
        catalog->mapProps.assign(mapNames.begin(), mapNames.end());
        LOG_INFO("T6: {} models loaded for props, {} of them the map's (zone {})", catalog->props.size(),
                 catalog->mapProps.size(), mapZone ? std::to_string(*mapZone) : "not found");
        Components::Actors::SetCatalog(std::move(catalog));
    }

    void AddToScene()
    {
        if (const auto generation = Components::Actors::GetGeneration(); sceneGeneration != generation)
        {
            sceneGeneration = generation;
            scene = Components::Actors::GetActors();
        }

        const auto tick = Components::Playback::GetActorTick();
        const auto keysTick = Components::Playback::GetTimelineTick();
        for (const auto& actor : scene)
        {
            if (!actor.placedProp || actor.hidden || tick < actor.placedProp->start || tick >= actor.placedProp->end)
                continue;
            const auto keyed = Components::Props::WithKeyedPlacement(actor, keysTick);
            const auto& prop = *keyed.placedProp;
            Draw(actor.id, prop.model, keyed.position, glm::vec3(prop.pitch, keyed.yaw, prop.roll), prop.scale);
        }

        // the browser's preview, in front of the camera as a prop put in the scene goes
        if (const auto preview = Components::Props::GetPreview())
            Draw(PREVIEW_KEY, preview->model, preview->origin + glm::normalize(preview->direction) * PLACE_AHEAD,
                 glm::vec3(0.0f, preview->yaw, 0.0f), 1.0f);

        // those not drawn this frame go
        std::erase_if(drawnModels, [](auto& entry) {
            auto& drawn = entry.second;
            const bool gone = !drawn.drawn;
            drawn.drawn = false;
            if (gone)
                Release(drawn);
            return gone;
        });
    }

    void ReleaseAll()
    {
        for (const auto& [key, drawn] : drawnModels)
            Release(drawn);
        drawnModels.clear();
    }
}  // namespace IWXMVM::T6::Props
