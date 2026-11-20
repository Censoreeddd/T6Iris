#include "StdInclude.hpp"
#include "Props.hpp"

#include "Addresses.hpp"
#include "Functions.hpp"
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
            std::vector<std::string> models;
            std::int32_t handle = 0;
            void* obj = nullptr;
            bool drawn = false;
        };
        std::map<std::uint32_t, Drawn> drawnModels;  // by actor id
        std::map<std::uint32_t, std::vector<std::string>> failedModels;  // by actor id: what wasn't found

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

        // Draws models (the first the body, the others sharing its bones) at a place, their DObj made the first time
        // (and again once the game has freed it, as it frees the client's DObjs with a map)
        void Draw(std::uint32_t key, const std::vector<std::string>& names, glm::vec3 origin, glm::vec3 angles,
                  float scale, glm::vec3 lightingOffset = glm::vec3(0.0f, 0.0f, 32.0f))
        {
            auto found = drawnModels.find(key);
            if (found != drawnModels.end() &&
                (found->second.models != names || GetClientDObj(found->second.handle) != found->second.obj))
            {
                Release(found->second);
                drawnModels.erase(found);
                found = drawnModels.end();
            }
            if (found == drawnModels.end())
            {
                if (names.empty() || names.size() > 8)
                    return;
                // (one of another map's stays out: the catalog says, without going through the assets each frame)
                const auto catalog = Components::Actors::GetCatalog();
                if (!catalog)
                    return;
                // (models not loaded, tried before: not looked for each frame)
                if (const auto failed = failedModels.find(key); failed != failedModels.end() && failed->second == names)
                    return;
                failedModels[key] = names;
                std::array<DObjModel, 8> models{};
                std::uint32_t bones = 0;
                std::uint16_t count = 0;
                for (std::size_t i = 0; i < names.size(); ++i)
                {
                    if (!std::ranges::binary_search(catalog->props, names[i]))
                        return;
                    const auto model = FindModel(names[i]);
                    if (!model)
                        return;
                    // (the game counts every model's bones, shared or not: those past its most are left off)
                    if (bones + CountBones(model) > MAX_DOBJ_BONES)
                    {
                        if (i == 0)
                            return;
                        LOG_WARN("T6: {} left off {}: {} bones would be more than the game's {}", names[i],
                                 names.front(), bones + CountBones(model), MAX_DOBJ_BONES);
                        continue;
                    }
                    models[count++].model = model;
                    bones += CountBones(model);
                }
                const auto handle = FindFreeHandle();
                if (!handle)
                    return;
                failedModels.erase(key);

                typedef void*(__cdecl * Com_ClientDObjCreate_t)(DObjModel * models, std::uint16_t numModels, void* tree,
                                                               int handle, int localClientNum);
                const auto obj = reinterpret_cast<Com_ClientDObjCreate_t>(GetGameAddresses().Com_ClientDObjCreate())(
                    models.data(), count, nullptr, *handle, 0);
                if (!obj)
                    return;
                const auto entity = GetEntity(*handle);
                std::memset(entity, 0, ENTITY_SIZE);
                *reinterpret_cast<std::int32_t*>(entity + ENTITY_NUMBER) = *handle;
                found = drawnModels.emplace(key, Drawn{names, *handle, obj}).first;
                LOG_DEBUG("T6: made {} ({} bones in all) on handle {:#x}", names.front(), bones, *handle);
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
            const glm::vec3 lighting = origin + lightingOffset;
            const float zeros[2] = {};
            reinterpret_cast<R_AddDObjToScene_t>(GetGameAddresses().R_AddDObjToScene())(
                drawn.obj, entity, drawn.handle, 0, &lighting.x, &zeros[0], &zeros[1], -1, -1, nullptr, 0.0f,
                std::max(scale, 0.01f), 0);
            drawn.drawn = true;

            if (!loggedFirst)
            {
                loggedFirst = true;
                LOG_DEBUG("T6: drawing {} at ({:.0f}, {:.0f}, {:.0f})", names.front(), origin.x, origin.y, origin.z);
            }
        }
    }  // namespace

    void OnFilmStarted()
    {
        // (the game freed the DObjs with the last map)
        drawnModels.clear();
        failedModels.clear();
        sceneGeneration.reset();
        loggedFirst = false;

        auto catalog = std::make_shared<Types::ActorCatalog>();
        std::optional<std::uint8_t> mapZone;
        ForEachAsset([&](const XAssetEntry& entry) {
            if (entry.type == ASSET_TYPE_CLIPMAP_MP && !mapZone)
                mapZone = entry.zoneIndex;
        });
        std::set<std::string> names, mapNames;
        std::map<std::string, std::uint32_t> bonesOf;
        ForEachAsset([&](const XAssetEntry& entry) {
            if (entry.type != ASSET_TYPE_XMODEL)
                return;
            const auto name = GetAssetName(entry);
            // (a model with too many bones for a DObj can't be one; ',' starts the names of the defaults' copies)
            if (!name || !*name || *name == ',' || CountBones(entry.header) > MAX_DOBJ_BONES)
                return;
            names.emplace(name);
            bonesOf[name] = CountBones(entry.header);
            if (mapZone && entry.zoneIndex == *mapZone)
                mapNames.emplace(name);
        });
        catalog->props.assign(names.begin(), names.end());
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
        for (const auto& model : catalog->models)
        {
            using Kind = Types::ActorCatalog::ModelKind;
            if (model.kind != Kind::Body && model.kind != Kind::FullBody)
                continue;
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
            catalog->characters.push_back(std::move(character));
        }
        catalog->mapProps.assign(mapNames.begin(), mapNames.end());
        LOG_INFO("T6: {} models loaded for props, {} of them the map's (zone {}); {} character models, {} characters",
                 catalog->props.size(), catalog->mapProps.size(), mapZone ? std::to_string(*mapZone) : "not found",
                 catalog->models.size(), catalog->characters.size());
        for (const auto& model : catalog->models)
            LOG_DEBUG("T6: character model {} ({} bones)", model.name, model.bones);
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
            Draw(actor.id, {prop.model}, keyed.position, glm::vec3(prop.pitch, keyed.yaw, prop.roll), prop.scale);
        }

        // the people (and the others with models): at their place, in their models' rest pose for now (no animations)
        for (const auto& actor : scene)
        {
            if (actor.placedProp || actor.light || actor.effect || actor.mortar || actor.models.empty() ||
                !Components::Actors::IsVisible(actor, tick))
                continue;
            const auto placement = Components::Actors::EvaluatePlacement(actor, tick);
            Draw(actor.id, actor.models, placement.position, glm::vec3(0.0f, placement.yaw, 0.0f), 1.0f,
                 glm::vec3(0.0f, 0.0f, 40.0f));
        }

        // the browser's preview, in front of the camera as a prop put in the scene goes
        if (const auto preview = Components::Props::GetPreview())
            Draw(PREVIEW_KEY, {preview->model}, Functions::FindPlace(preview->origin, preview->direction, PLACE_AHEAD),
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
