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
            if (held.empty())
                return;
            const auto game = Mod::GetGameInterface();
            if (!game || game->GetGameState() == Types::GameState::MainMenu)
                return;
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
        if (std::ranges::find(added, name) != added.end())
        {
            why = "Already in the list";
            return false;
        }
        if (!Mod::GetGameInterface()->GetDvarInfo(name))
        {
            why = "The game has no dvar of that name with a number, switch or color (text dvars: use a Game .cfg)";
            return false;
        }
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

    void ReleaseFog()
    {
        Load();
        bool any = LetGo(FOG_SWITCH);
        for (const auto& row : FOG_ROWS)
            any |= LetGo(row.dvar);
        if (any)
            Save();
    }
}  // namespace IWXMVM::Components::DvarControls
