#include "StdInclude.hpp"
#include "DvarControls.hpp"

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
        FogState fogState;
        bool fogApplied = false;

        std::filesystem::path File()
        {
            return PathUtils::GetModPath() / "dvars.json";
        }

        void Save()
        {
            nlohmann::json root;
            root["added"] = added;
            auto values = nlohmann::json::object();
            for (const auto& [name, value] : held)
                values[name] = std::vector<float>(value.begin(), value.end());
            root["held"] = values;
            const auto& fog = fogState.fog;
            root["fog"] = {{"on", fogState.on},
                           {"start", fog.start},
                           {"halfDistance", fog.halfDistance},
                           {"baseHeight", fog.baseHeight},
                           {"halfHeight", fog.halfHeight},
                           {"color", {fog.color.x, fog.color.y, fog.color.z}},
                           {"brightness", fog.brightness},
                           {"sunColor", {fog.sunColor.x, fog.sunColor.y, fog.sunColor.z}},
                           {"sunPitch", fog.sunPitch},
                           {"sunYaw", fog.sunYaw},
                           {"sunInnerAngle", fog.sunInnerAngle},
                           {"sunOuterAngle", fog.sunOuterAngle},
                           {"opacity", fog.opacity}};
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
                if (root.contains("held") && root["held"].is_object())
                    for (const auto& [name, values] : root["held"].items())
                    {
                        if (!values.is_array())
                            continue;
                        std::array<float, 4> value{};
                        for (std::size_t i = 0; i < values.size() && i < value.size(); ++i)
                            value[i] = values[i].is_number() ? values[i].get<float>() : 0.0f;
                        held[name] = value;
                    }
                if (root.contains("fog") && root["fog"].is_object())
                {
                    const auto& node = root["fog"];
                    auto& fog = fogState.fog;
                    const auto colour = [&](const char* name, glm::vec3& value) {
                        if (node.contains(name) && node[name].is_array() && node[name].size() == 3)
                            for (int i = 0; i < 3; ++i)
                                value[i] = node[name][i].is_number() ? node[name][i].get<float>() : value[i];
                    };
                    fogState.on = node.value("on", false);
                    fog.start = node.value("start", fog.start);
                    fog.halfDistance = node.value("halfDistance", fog.halfDistance);
                    fog.baseHeight = node.value("baseHeight", fog.baseHeight);
                    fog.halfHeight = node.value("halfHeight", fog.halfHeight);
                    colour("color", fog.color);
                    fog.brightness = node.value("brightness", fog.brightness);
                    colour("sunColor", fog.sunColor);
                    fog.sunPitch = node.value("sunPitch", fog.sunPitch);
                    fog.sunYaw = node.value("sunYaw", fog.sunYaw);
                    fog.sunInnerAngle = node.value("sunInnerAngle", fog.sunInnerAngle);
                    fog.sunOuterAngle = node.value("sunOuterAngle", fog.sunOuterAngle);
                    fog.opacity = node.value("opacity", fog.opacity);
                }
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
        });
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
}  // namespace IWXMVM::Components::DvarControls
