#include "StdInclude.hpp"
#include "Passes.hpp"

#include <map>
#include <variant>

#include "Functions.hpp"
#include "Structures.hpp"

namespace IWXMVM::T6::Passes
{
    namespace
    {
        // as Components::PassType and VisibleElements
        enum PassType : std::int32_t
        {
            DEFAULT = 0,
            DEPTH = 1,
            NORMAL = 2,
        };
        enum Elements : std::int32_t
        {
            EVERYTHING = 0,
            WORLD_AND_PLAYERS = 1,
            ONLY_GUN = 2,
            ONLY_WORLD = 3,
            ONLY_PLAYERS = 4,
        };

        // a dvar a pass sets: a number (bool, int, enum, float) or a colour
        struct Setting
        {
            std::string_view name;
            float number = 0.0f;
            std::optional<glm::vec3> color;
            bool required = false;  // the pass can't be drawn without it
        };

        // the game's values from before the passes, by dvar
        struct Saved
        {
            std::optional<float> number;
            std::optional<glm::vec3> color;
        };
        std::map<std::string, Saved> saved;

        void RestoreAll()
        {
            for (const auto& [name, value] : saved)
            {
                if (value.color)
                    Functions::SetDvarVec3(name, *value.color);
                else if (value.number)
                    Functions::SetDvarNumber(name, *value.number);
            }
            saved.clear();
        }

        // the dvars of a pass; an error when it can't be drawn
        std::variant<std::vector<Setting>, std::string> GetSettings(std::int32_t type, std::int32_t elements)
        {
            std::vector<Setting> settings;
            switch (type)
            {
                case DEFAULT:
                    break;
                case DEPTH:
                    settings.push_back({.name = "r_zbufferDebug", .number = 1.0f, .required = true});
                    break;
                case NORMAL:
                    settings.push_back({.name = "r_debugShader", .number = 1.0f, .required = true});
                    break;
                default:
                    return std::string("Black Ops II can't draw this pass type");
            }
            switch (elements)
            {
                case EVERYTHING:
                    break;
                case WORLD_AND_PLAYERS:
                    settings.push_back({.name = "cg_drawGun", .number = 0.0f});
                    break;
                case ONLY_WORLD:
                    settings.push_back({.name = "cg_drawGun", .number = 0.0f});
                    settings.push_back({.name = "r_sceneents_model", .number = 0.0f, .required = true});
                    break;
                case ONLY_PLAYERS:
                    settings.push_back({.name = "cg_drawGun", .number = 0.0f});
                    settings.push_back({.name = "r_add_bsp", .number = 0.0f, .required = true});
                    settings.push_back({.name = "r_add_staticmodel", .number = 0.0f});
                    settings.push_back({.name = "fx_draw", .number = 0.0f});
                    settings.push_back({.name = "r_clearColor", .color = glm::vec3(0.0f, 1.0f, 0.0f)});
                    break;
                case ONLY_GUN:
                    return std::string("Only Gun isn't drawn in Black Ops II yet");
                default:
                    return std::string("Black Ops II can't draw these elements");
            }
            return settings;
        }
    }  // namespace

    std::string Set(std::optional<std::pair<std::int32_t, std::int32_t>> pass)
    {
        if (!pass)
        {
            RestoreAll();
            return {};
        }

        const auto found = GetSettings(pass->first, pass->second);
        if (const auto error = std::get_if<std::string>(&found))
            return *error;
        const auto& settings = std::get<std::vector<Setting>>(found);
        for (const auto& setting : settings)
        {
            if (setting.required && !Functions::FindDvar(setting.name))
                return std::format("the game has no {} dvar", setting.name);
        }

        // (the dvars of the pass before back first, so each pass is the game's look with its own changes)
        RestoreAll();
        for (const auto& setting : settings)
        {
            const std::string name(setting.name);
            if (!Functions::FindDvar(name))
            {
                LOG_WARN("T6: no {} dvar for the pass", name);
                continue;
            }
            Saved before;
            if (setting.color)
            {
                before.color = Functions::GetDvarVec3(name);
                if (!before.color || !Functions::SetDvarVec3(name, *setting.color))
                    LOG_WARN("T6: couldn't set {} for the pass", name);
            }
            else
            {
                before.number = Functions::GetDvarNumber(name);
                if (!before.number || !Functions::SetDvarNumber(name, setting.number))
                    LOG_WARN("T6: couldn't set {} for the pass", name);
            }
            saved.emplace(name, before);
        }
        LOG_INFO("T6: pass {} / {} drawn ({} dvars)", pass->first, pass->second, settings.size());
        return {};
    }
}  // namespace IWXMVM::T6::Passes
