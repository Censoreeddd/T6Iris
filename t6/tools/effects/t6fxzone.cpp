// Writes the effects of BO2 map zones (.ff) that the game doesn't always have loaded to a zone of their own, which
// T6iris loads with a film's map: the effects, and what they draw with (materials, images, technique sets, models,
// physics presets), each once. What a zone the game always has loaded (the base zones) has too is referenced, not
// written again.
//
// Built against OpenAssetTools (https://github.com/Laupetin/OpenAssetTools, GPL-3.0): see build.sh.
//
// Usage: t6fxzone out.ff [--list] [--bare] [--only <substr>]... --base zone.ff... --from zone.ff...
#include "Game/T6/T6.h"
#include "Game/IGame.h"
#include "Zone/Zone.h"
#include "ZoneLoading.h"
#include "ZoneWriting.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace T6;

namespace
{
    const IGame* game = nullptr;
    std::vector<std::unique_ptr<Zone>> kept;  // the zones read, alive while theirs are written
    std::set<std::pair<asset_type_t, std::string>> base;  // what the game always has
    std::map<asset_type_t, std::size_t> added, referenced;

    std::string TypeName(asset_type_t type)
    {
        return std::string(game->GetAssetTypeName(type).value_or("?"));
    }

    std::string Real(const std::string& name)
    {
        return !name.empty() && name[0] == ',' ? name.substr(1) : name;
    }

    // what the game stops at when two zones both have one (DB_LinkXAssetEntry, 0x7FD8C0): none of these may be written
    bool Tolerated(asset_type_t type)
    {
        switch (type)
        {
            case ASSET_TYPE_PHYSPRESET:
            case ASSET_TYPE_PHYSCONSTRAINTS:
            case ASSET_TYPE_DESTRUCTIBLEDEF:
            case ASSET_TYPE_XANIMPARTS:
            case ASSET_TYPE_XMODEL:
            case ASSET_TYPE_MATERIAL:
            case ASSET_TYPE_TECHNIQUE_SET:
            case ASSET_TYPE_IMAGE:
            case ASSET_TYPE_LIGHT_DEF:
            case ASSET_TYPE_FX:
                return true;
            default:
                return false;
        }
    }

    template<typename AssetT> XAssetInfoGeneric* MakeReference(Zone& zone, const std::string& name)
    {
        auto* stub = zone.Memory().Alloc<typename AssetT::Type>();
        std::memset(stub, 0, sizeof(typename AssetT::Type));
        const auto referenceName = "," + name;
        AssetName<AssetT>(*stub) = zone.Memory().Dup(referenceName.c_str());
        return zone.m_pools.AddAsset(AssetT::EnumEntry, referenceName, stub, {}, {}, {});
    }

    XAssetInfoGeneric* Reference(Zone& zone, asset_type_t type, const std::string& name)
    {
        if (auto* existing = zone.m_pools.GetAssetOrAssetReference(type, name))
            return existing;
        ++referenced[type];
        switch (type)
        {
            case ASSET_TYPE_PHYSPRESET: return MakeReference<AssetPhysPreset>(zone, name);
            case ASSET_TYPE_PHYSCONSTRAINTS: return MakeReference<AssetPhysConstraints>(zone, name);
            case ASSET_TYPE_DESTRUCTIBLEDEF: return MakeReference<AssetDestructibleDef>(zone, name);
            case ASSET_TYPE_XANIMPARTS: return MakeReference<AssetXAnim>(zone, name);
            case ASSET_TYPE_XMODEL: return MakeReference<AssetXModel>(zone, name);
            case ASSET_TYPE_MATERIAL: return MakeReference<AssetMaterial>(zone, name);
            case ASSET_TYPE_TECHNIQUE_SET: return MakeReference<AssetTechniqueSet>(zone, name);
            case ASSET_TYPE_IMAGE: return MakeReference<AssetImage>(zone, name);
            case ASSET_TYPE_LIGHT_DEF: return MakeReference<AssetLightDef>(zone, name);
            case ASSET_TYPE_FX: return MakeReference<AssetFx>(zone, name);
            default: return nullptr;
        }
    }

    // an asset of a zone read, with what it needs before it, into the zone written; null where it can't go
    XAssetInfoGeneric* Add(Zone& zone, XAssetInfoGeneric* info)
    {
        const auto name = Real(info->m_name);
        if (auto* existing = zone.m_pools.GetAssetOrAssetReference(info->m_type, name))
            return existing;
        if (!Tolerated(info->m_type))
        {
            std::fprintf(stderr, "can't carry a %s (%s)\n", TypeName(info->m_type).c_str(), info->m_name.c_str());
            return nullptr;
        }
        // (one the zone it's from only names, or the game always has: named here too)
        if (info->IsReference() || base.contains({info->m_type, name}))
            return Reference(zone, info->m_type, name);

        std::vector<XAssetInfoGeneric*> dependencies;
        for (auto* dependency : info->m_dependencies)
        {
            auto* carried = Add(zone, dependency);
            if (!carried)
                return nullptr;
            dependencies.push_back(carried);
        }
        for (const auto used : info->m_used_script_strings)
            zone.m_script_strings.AddOrGetScriptString(info->m_zone->m_script_strings.CValue(used));
        ++added[info->m_type];
        return zone.m_pools.AddAsset(std::make_unique<XAssetInfoGeneric>(
            info->m_type, info->m_name, info->m_ptr, std::move(dependencies), info->m_used_script_strings,
            info->m_indirect_asset_references, info->m_zone));
    }
}  // namespace

int main(int argc, char** argv)
{
    if (argc < 4)
    {
        std::cerr << "usage: t6fxzone out.ff [--list] [--bare] [--only <substr>]... --base zone.ff... --from zone.ff...\n";
        return 2;
    }
    game = IGame::GetGameById(GameId::T6);
    const std::filesystem::path out = argv[1];
    const auto zoneName = out.stem().string();
    bool list = false, bare = false;
    std::vector<std::string> only, bases, sources;
    std::vector<std::string>* into = nullptr;
    for (int arg = 2; arg < argc; ++arg)
    {
        const std::string text = argv[arg];
        if (text == "--bare")
            bare = true;
        else if (text == "--list")
            list = true;
        else if (text == "--only" && arg + 1 < argc)
            only.push_back(argv[++arg]);
        else if (text == "--base")
            into = &bases;
        else if (text == "--from")
            into = &sources;
        else if (into)
            into->push_back(text);
    }

    const auto load = [](const std::string& path) -> Zone* {
        auto zone = ZoneLoading::LoadZone(path, std::nullopt);
        if (!zone)
        {
            std::cerr << path << ": " << zone.error() << "\n";
            return nullptr;
        }
        kept.push_back(std::move(*zone));
        return kept.back().get();
    };

    for (const auto& path : bases)
    {
        const auto* zone = load(path);
        if (!zone)
            return 1;
        std::size_t count = 0;
        for (const auto* info : zone->m_pools)
            if (!info->IsReference())
            {
                base.insert({info->m_type, info->m_name});
                ++count;
            }
        std::fprintf(stderr, "base %s: %zu assets\n", zone->m_name.c_str(), count);
    }

    Zone written(zoneName, 0, GameId::T6, GamePlatform::PC);
    std::size_t effects = 0;
    for (const auto& path : sources)
    {
        auto* zone = load(path);
        if (!zone)
            return 1;
        std::size_t here = 0;
        for (auto* info : zone->m_pools)
        {
            if (info->m_type != ASSET_TYPE_FX || info->IsReference() || base.contains({info->m_type, info->m_name}))
                continue;
            if (written.m_pools.GetAssetOrAssetReference(info->m_type, info->m_name))
                continue;
            if (!only.empty() && std::ranges::none_of(only, [&](const std::string& part) {
                    return info->m_name.find(part) != std::string::npos;
                }))
                continue;
            if (!Add(written, info))
            {
                std::fprintf(stderr, "%s: %s left out\n", zone->m_name.c_str(), info->m_name.c_str());
                continue;
            }
            ++here;
            if (list)
                std::printf("%s\t%s\n", zone->m_name.c_str(), info->m_name.c_str());
        }
        effects += here;
        std::fprintf(stderr, "%s: %zu effects of its own\n", zone->m_name.c_str(), here);
    }

    std::fprintf(stderr, "%s: %zu effects;", zoneName.c_str(), effects);
    for (const auto& [type, count] : added)
        std::fprintf(stderr, " %s=%zu", TypeName(type).c_str(), count);
    std::fprintf(stderr, "; named only:");
    for (const auto& [type, count] : referenced)
        std::fprintf(stderr, " %s=%zu", TypeName(type).c_str(), count);
    std::fprintf(stderr, "\n");

    std::ofstream file(out, std::ios::binary);
    if (!file || !ZoneWriting::WriteZone(file, written))
    {
        std::cerr << "couldn't write " << out << "\n";
        return 1;
    }
    file.close();
    // The game's reader passes over a signed zone's header after the magic and version even in an unsigned one
    // (0x608bc2 in t6mpv43: the chunks start 0x12C further on either way; a zone as OpenAssetTools writes it, its
    // chunks straight after the version, crashed it there): "PHEEBs71", a u32, the zone's name in 32 bytes and the
    // signature's 256, which nothing checks in an unsigned one. OpenAssetTools reads the zone back without it
    // (--bare).
    if (!bare)
    {
        std::ifstream in(out, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        in.close();
        std::vector<char> auth(0x12C, 0);
        std::memcpy(auth.data(), "PHEEBs71", 8);
        std::memcpy(auth.data() + 12, zoneName.data(), std::min<std::size_t>(zoneName.size(), 31));
        bytes.insert(bytes.begin() + 12, auth.begin(), auth.end());
        // (the file's size a multiple of 0x40 again, as the game's own are: its reader never finished one that
        // wasn't)
        bytes.resize((bytes.size() + 0x3F) & ~std::size_t(0x3F), 0);
        std::ofstream(out, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    std::fprintf(stderr, "wrote %s (%ju bytes)\n", out.string().c_str(),
                 static_cast<std::uintmax_t>(std::filesystem::file_size(out)));
    return 0;
}
