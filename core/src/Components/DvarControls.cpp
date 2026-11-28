#include "StdInclude.hpp"
#include "DvarControls.hpp"
#include "D3D11.hpp"

#include "Events.hpp"
#include "Mod.hpp"
#include "Utilities/PathUtils.hpp"
#include "nlohmann/json.hpp"

namespace IWXMVM::Components::DvarControls
{
    namespace
    {
        std::vector<std::string> added;
        std::map<std::string, std::array<float, 4>, std::less<>> held;
        bool loaded = false;
        std::vector<std::string> droppedStartup;
        FogState fogState;
        bool fogApplied = false;

        std::filesystem::path File()
        {
            return PathUtils::GetModPath() / "dvars.json";
        }

        RetroState retroState;
        SpecularState specularState;
        std::optional<std::int32_t> specularTweaksBefore;
        std::optional<std::int32_t> specularHeroBefore;
        bool retroApplied = false;
        // the fogs kept by name (the Fog section's presets), with the dvars
        std::vector<std::pair<std::string, Types::Fog>> fogPresets;

        nlohmann::json FogToJson(const Types::Fog& fog)
        {
            return {{"start", fog.start},
                    {"halfDistance", fog.halfDistance},
                    {"baseHeight", fog.baseHeight},
                    {"halfHeight", fog.halfHeight},
                    {"color", {fog.color.x, fog.color.y, fog.color.z}},
                    {"sunColor", {fog.sunColor.x, fog.sunColor.y, fog.sunColor.z}},
                    {"sunPitch", fog.sunPitch},
                    {"sunYaw", fog.sunYaw},
                    {"sunInnerAngle", fog.sunInnerAngle},
                    {"sunOuterAngle", fog.sunOuterAngle},
                    {"opacity", fog.opacity},
                    {"sunOpacity", fog.sunOpacity},
                    {"brightness", fog.brightness},
                    {"sunBrightness", fog.sunBrightness}};
        }

        void FogFromJson(const nlohmann::json& node, Types::Fog& fog)
        {
            const auto colour = [&](const char* name, glm::vec3& value) {
                if (node.contains(name) && node[name].is_array() && node[name].size() == 3)
                    for (int i = 0; i < 3; ++i)
                        value[i] = node[name][i].is_number() ? node[name][i].get<float>() : value[i];
            };
            fog.start = node.value("start", fog.start);
            fog.halfDistance = node.value("halfDistance", fog.halfDistance);
            fog.baseHeight = node.value("baseHeight", fog.baseHeight);
            fog.halfHeight = node.value("halfHeight", fog.halfHeight);
            colour("color", fog.color);
            colour("sunColor", fog.sunColor);
            fog.sunPitch = node.value("sunPitch", fog.sunPitch);
            fog.sunYaw = node.value("sunYaw", fog.sunYaw);
            fog.sunInnerAngle = node.value("sunInnerAngle", fog.sunInnerAngle);
            fog.sunOuterAngle = node.value("sunOuterAngle", fog.sunOuterAngle);
            fog.opacity = node.value("opacity", fog.opacity);
            fog.sunOpacity = node.value("sunOpacity", fog.sunOpacity);
            fog.brightness = node.value("brightness", fog.brightness);
            fog.sunBrightness = node.value("sunBrightness", fog.sunBrightness);
        }

        void Save()
        {
            nlohmann::json root;
            root["added"] = added;
            auto values = nlohmann::json::object();
            for (const auto& [name, value] : held)
                values[name] = std::vector<float>(value.begin(), value.end());
            root["held"] = values;
            root["fog"] = FogToJson(fogState.fog);
            root["fog"]["on"] = fogState.on;
            root["fog"]["set"] = fogState.set;
            auto presets = nlohmann::json::array();
            for (const auto& [name, fog] : fogPresets)
            {
                auto node = FogToJson(fog);
                node["name"] = name;
                presets.push_back(node);
            }
            root["fogPresets"] = presets;
            root["specular"] = {{"on", specularState.on},
                                {"specular", specularState.specular},
                                {"diffuse", specularState.diffuse}};
            root["retro"] = {{"on", retroState.on},
                             {"blockyTextures", retroState.blockyTextures},
                             {"textureDetail", retroState.textureDetail},
                             {"modelSimplicity", retroState.modelSimplicity}};
            try
            {
                std::ofstream file(File());
                file << root.dump(2);
            }
            catch (const std::exception& error)
            {
                LOG_WARN("The dvars' list couldn't be saved: {}", error.what());
            }
        }

        void Load()
        {
            if (std::exchange(loaded, true))
                return;
            try
            {
                std::ifstream file(File());
                if (!file)
                    return;
                const auto root = nlohmann::json::parse(file);
                if (root.contains("added") && root["added"].is_array())
                    for (const auto& name : root["added"])
                        if (name.is_string() && std::ranges::find(added, name.get<std::string>()) == added.end())
                            added.push_back(name.get<std::string>());
                bool dropped = false;
                if (root.contains("held") && root["held"].is_object())
                    for (const auto& [name, values] : root["held"].items())
                    {
                        if (!values.is_array())
                            continue;
                        std::array<float, 4> value{};
                        for (std::size_t i = 0; i < values.size() && i < value.size(); ++i)
                            value[i] = values[i].is_number() ? values[i].get<float>() : 0.0f;
                        // (the renderer's start-up settings an earlier build held: never again)
                        constexpr std::array<std::string_view, 6> NEVER{"r_aasamples", "r_aaalpha", "r_ssao",
                                                                       "r_texFilterMipMode", "r_texFilterAnisoMin",
                                                                       "r_texFilterAnisoMax"};
                        if (std::ranges::find(NEVER, name) != NEVER.end())
                        {
                            dropped = true;
                            droppedStartup.push_back(name);
                            continue;
                        }
                        held[name] = value;
                    }
                if (root.contains("fog") && root["fog"].is_object())
                {
                    const auto& node = root["fog"];
                    fogState.on = node.value("on", false);
                    fogState.set = node.value("set", fogState.on);
                    FogFromJson(node, fogState.fog);
                }
                if (root.contains("specular") && root["specular"].is_object())
                {
                    const auto& node = root["specular"];
                    specularState.on = node.value("on", false);
                    specularState.specular = std::clamp(node.value("specular", 1.0f), 0.0f, 10.0f);
                    specularState.diffuse = std::clamp(node.value("diffuse", 1.0f), 0.0f, 4.0f);
                }
                if (root.contains("retro") && root["retro"].is_object())
                {
                    const auto& node = root["retro"];
                    retroState.on = node.value("on", false);
                    retroState.blockyTextures = node.value("blockyTextures", true);
                    retroState.textureDetail = std::clamp(node.value("textureDetail", 4), 0, 6);
                    retroState.modelSimplicity = std::clamp(node.value("modelSimplicity", 4.0f), 1.0f, 8.0f);
                }
                fogPresets.clear();
                if (root.contains("fogPresets") && root["fogPresets"].is_array())
                    for (const auto& node : root["fogPresets"])
                        if (node.is_object() && node.contains("name") && node["name"].is_string())
                        {
                            Types::Fog fog;
                            FogFromJson(node, fog);
                            fogPresets.emplace_back(node["name"].get<std::string>(), fog);
                        }
                // (written again without them, so the game's start doesn't put its settings back a second time)
                if (dropped)
                    Save();
            }
            catch (const std::exception& error)
            {
                LOG_WARN("The dvars' list couldn't be read: {}", error.what());
            }
        }
    }  // namespace

    void Initialize()
    {
        Load();
        // (each frame: the game's script sets its fog again as a film starts, and a dvar's own code can too)
        Events::RegisterListener(EventType::OnFrame, [] {
            const auto game = Mod::GetGameInterface();
            if (!game || game->GetGameState() == Types::GameState::MainMenu)
            {
                fogApplied = false;
                return;
            }
            // (the fog: the editor's each frame while it is on, the film's own back once as it goes off)
            if (fogState.on)
                game->SetFog(fogState.fog);
            else if (fogApplied)
                game->SetFog(std::nullopt);
            fogApplied = fogState.on;
            for (const auto& [name, value] : held)
                game->SetDvarValue(name, value);
            // the Specular section's: the game takes the two strengths from their dvars while r_primaryLightUseTweaks
            // is on (0x72BC80, for what it lights as its people: r_heroLighting), as it was before once it goes off
            if (const auto tweaks = game->GetDvar("r_primaryLightUseTweaks"); tweaks && tweaks->value)
            {
                const bool on = specularState.on && game->GetGameState() == Types::GameState::InDemo;
                const auto specular = game->GetDvar("r_primaryLightTweakSpecularStrength");
                const auto diffuse = game->GetDvar("r_primaryLightTweakDiffuseStrength");
                if (on && specular && specular->value && diffuse && diffuse->value)
                {
                    if (!specularTweaksBefore)
                    {
                        specularTweaksBefore = tweaks->value->int32 & 0xFF;
                        const auto hero = game->GetDvar("r_heroLighting");
                        LOG_INFO("The Specular section's strengths are the lights' now (r_primaryLightUseTweaks was {}, "
                                 "r_heroLighting is {})",
                                 *specularTweaksBefore, hero && hero->value ? hero->value->int32 & 0xFF : -1);
                    }
                    tweaks->value->int32 = 1;
                    // (the game takes them only with its people's lighting on)
                    if (const auto hero = game->GetDvar("r_heroLighting"); hero && hero->value)
                    {
                        if (!specularHeroBefore)
                            specularHeroBefore = hero->value->int32 & 0xFF;
                        hero->value->int32 = 1;
                    }
                    specular->value->floating_point = specularState.specular;
                    diffuse->value->floating_point = specularState.diffuse;
                }
                else if (specularTweaksBefore)
                {
                    tweaks->value->int32 = *specularTweaksBefore;
                    specularTweaksBefore.reset();
                    if (const auto hero = game->GetDvar("r_heroLighting"); hero && hero->value && specularHeroBefore)
                        hero->value->int32 = *specularHeroBefore;
                    specularHeroBefore.reset();
                }
            }
            // the Retro look: the picture's and the textures' (D3D11's), and the models at their simplest, as they
            // were before once it goes off
            {
                const bool on = retroState.on && game->GetGameState() == Types::GameState::InDemo;
                D3D11::SetRetro({.pixelSize = 1,
                                 .blockyTextures = on && retroState.blockyTextures,
                                 .textureDetail = on ? retroState.textureDetail : 0});
                // (the models simpler sooner are the game's own to do: see its Props' XModelGetLodForDist_Hook)
            }
        });
    }

    const std::vector<std::string>& GetDroppedStartupDvars()
    {
        Load();
        return droppedStartup;
    }

    const std::vector<std::string>& GetAdded()
    {
        Load();
        return added;
    }

    bool Add(std::string name, std::string& why)
    {
        Load();
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.back())))
            name.pop_back();
        while (!name.empty() && std::isspace(static_cast<unsigned char>(name.front())))
            name.erase(name.begin());
        if (name.empty())
            return false;
        // (a value after the name, as the console takes it: set and held)
        std::vector<float> numbers;
        if (const auto space = name.find_first_of(" \t"); space != std::string::npos)
        {
            std::istringstream rest(name.substr(space));
            name.erase(space);
            for (float number = 0.0f; rest >> number;)
                numbers.push_back(number);
        }
        const auto info = Mod::GetGameInterface()->GetDvarInfo(name);
        if (!info)
        {
            why = std::format("The game has no dvar \"{}\" with a number, switch or color (text dvars: use a Game .cfg)",
                              name);
            return false;
        }
        const bool listed = std::ranges::find(added, name) != added.end();
        if (listed && numbers.empty())
        {
            why = "Already in the list";
            return false;
        }
        if (!numbers.empty())
        {
            auto value = info->value;
            for (std::size_t i = 0; i < numbers.size() && i < static_cast<std::size_t>(info->count); ++i)
                value[i] = numbers[i];
            held[name] = value;
            Mod::GetGameInterface()->SetDvarValue(name, value);
        }
        if (!listed)
            added.push_back(std::move(name));
        Save();
        return true;
    }

    void Remove(std::string_view name)
    {
        Release(name);
        std::erase(added, name);
        Save();
    }

    std::optional<std::array<float, 4>> GetHeld(std::string_view name)
    {
        Load();
        const auto found = held.find(name);
        return found != held.end() ? std::optional(found->second) : std::nullopt;
    }

    void Hold(std::string_view name, const std::array<float, 4>& value)
    {
        Load();
        held[std::string(name)] = value;
        Mod::GetGameInterface()->SetDvarValue(name, value);
        Save();
    }

    namespace
    {
        bool LetGo(std::string_view name)
        {
            const auto found = held.find(name);
            if (found == held.end())
                return false;
            held.erase(found);
            if (const auto info = Mod::GetGameInterface()->GetDvarInfo(name))
                Mod::GetGameInterface()->SetDvarValue(name, info->reset);
            return true;
        }
    }  // namespace

    void Release(std::string_view name)
    {
        Load();
        if (LetGo(name))
            Save();
    }

    namespace
    {
        // a value as a config writes it, for a dvar of this kind: numbers, or one of a list's names (or its number,
        // as "3_HBAO" has it before the name)
        std::optional<std::array<float, 4>> ParseValue(const Types::DvarInfo& info, std::string_view text)
        {
            auto value = info.value;
            if (info.kind == Types::DvarInfo::Kind::Enum)
            {
                const auto lower = [](std::string_view from) {
                    std::string to(from);
                    std::ranges::transform(to, to.begin(), [](unsigned char c) { return std::tolower(c); });
                    return to;
                };
                const auto wanted = lower(text);
                for (std::size_t i = 0; i < info.options.size(); ++i)
                    if (lower(info.options[i]) == wanted)
                    {
                        value[0] = static_cast<float>(i);
                        return value;
                    }
                if (!text.empty() && std::isdigit(static_cast<unsigned char>(text.front())))
                {
                    const auto index = static_cast<std::size_t>(std::atoi(std::string(text).c_str()));
                    if (index < info.options.size())
                    {
                        value[0] = static_cast<float>(index);
                        return value;
                    }
                }
                // (a part of a name, as "HBAO" of "3_HBAO")
                for (std::size_t i = 0; i < info.options.size(); ++i)
                    if (!info.options[i].empty() && wanted.find(lower(info.options[i])) != std::string::npos)
                    {
                        value[0] = static_cast<float>(i);
                        return value;
                    }
                return std::nullopt;
            }
            std::istringstream numbers{std::string(text)};
            int read = 0;
            for (float number = 0.0f; read < info.count && numbers >> number; ++read)
                value[read] = number;
            return read > 0 ? std::optional(value) : std::nullopt;
        }
    }  // namespace

    std::size_t ApplyConfig(std::string_view text)
    {
        std::size_t set = 0;
        for (std::size_t from = 0; from < text.size();)
        {
            auto end = text.find('\n', from);
            if (end == std::string_view::npos)
                end = text.size();
            std::string line(text.substr(from, end - from));
            from = end + 1;
            if (const auto comment = line.find("//"); comment != std::string::npos)
                line.erase(comment);
            // (several commands on a line, each to its semicolon)
            for (std::size_t at = 0; at < line.size();)
            {
                auto stop = line.find(';', at);
                if (stop == std::string::npos)
                    stop = line.size();
                std::istringstream words(line.substr(at, stop - at));
                at = stop + 1;
                std::string name;
                if (!(words >> name))
                    continue;
                std::string lower(name);
                std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return std::tolower(c); });
                if (lower == "set" || lower == "seta" || lower == "sets" || lower == "setu" || lower == "setdvar")
                    if (!(words >> name))
                        continue;
                std::string value;
                std::getline(words, value);
                std::erase(value, '"');
                while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
                    value.erase(value.begin());
                while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())))
                    value.pop_back();
                if (value.empty())
                    continue;
                const auto info = Mod::GetGameInterface()->GetDvarInfo(name);
                const auto parsed = info ? ParseValue(*info, value) : std::nullopt;
                if (parsed && Mod::GetGameInterface()->SetDvarValue(name, *parsed))
                    ++set;
            }
        }
        return set;
    }

    std::size_t ApplyBasic()
    {
        Load();
        std::size_t set = 0;
        for (const auto& basic : BASIC)
        {
            const auto info = Mod::GetGameInterface()->GetDvarInfo(basic.name);
            const auto value = info ? ParseValue(*info, basic.value) : std::nullopt;
            if (!value)
            {
                LOG_DEBUG("Basic dvar {} \"{}\": {}", basic.name, basic.value,
                          info ? "its value isn't one the dvar takes" : "not a dvar of this game with a control");
                continue;
            }
            held[std::string(basic.name)] = *value;
            Mod::GetGameInterface()->SetDvarValue(basic.name, *value);
            ++set;
        }
        Save();
        return set;
    }

    void ReleaseBasic()
    {
        Load();
        bool any = false;
        for (const auto& basic : BASIC)
            any |= LetGo(basic.name);
        if (any)
            Save();
    }

    const FogState& GetFog()
    {
        Load();
        return fogState;
    }

    void SetFog(const FogState& state)
    {
        Load();
        fogState = state;
        Save();
    }

    const SpecularState& GetSpecular()
    {
        Load();
        return specularState;
    }

    void SetSpecular(const SpecularState& state)
    {
        Load();
        specularState = state;
        Save();
    }

    bool HasSpecular()
    {
        const auto game = Mod::GetGameInterface();
        return game && game->GetDvar("r_primaryLightUseTweaks") && game->GetDvar("r_primaryLightTweakSpecularStrength");
    }

    const RetroState& GetRetro()
    {
        Load();
        return retroState;
    }

    void SetRetro(const RetroState& state)
    {
        Load();
        retroState = state;
        Save();
    }

    const std::vector<std::pair<std::string, Types::Fog>>& GetFogPresets()
    {
        Load();
        return fogPresets;
    }

    void SaveFogPreset(const std::string& name, const Types::Fog& fog)
    {
        Load();
        const auto found = std::ranges::find(fogPresets, name, [](const auto& preset) { return preset.first; });
        if (found != fogPresets.end())
            found->second = fog;
        else
            fogPresets.emplace_back(name, fog);
        Save();
    }

    void DeleteFogPreset(const std::string& name)
    {
        Load();
        std::erase_if(fogPresets, [&](const auto& preset) { return preset.first == name; });
        Save();
    }
}  // namespace IWXMVM::Components::DvarControls
