#pragma once
#include <algorithm>
#include <array>
#include <string_view>

// The campaign's named people that actors can be made of: full-body models of the campaign's mission zones, which the
// model pack tool puts on the multiplayer skeleton (T6iris-campaign-models.bin, in Plugins\T6iris\packs) and T6iris
// builds in memory, as the multiplayer factions' characters. The character browser lists them together under
// Campaign, each named for the mission whose zone it is of ("Woods (Angola)"), as it lists the multiplayer people under
// their maps.
//
// Nothing here knows the game: it is a table, so a test can run it. A model of the pack that isn't in it is listed on
// the film's map by its own name, as any other model of the game.
namespace IWXMVM::T6::CampaignPeople
{
    struct Mission
    {
        std::string_view ref;   // its zone's name, shared by the zones of its parts ("angola" of angola and angola_2)
        std::string_view name;  // what the picker calls it
    };
    // in the order the picker lists them: the 1980s' missions, then those of 2025
    inline constexpr std::array<Mission, 8> MISSIONS{{
        {"angola", "Angola"},
        {"nicaragua", "Nicaragua"},
        {"panama", "Panama"},
        {"pakistan", "Pakistan"},
        {"karma", "Karma"},
        {"monsoon", "Monsoon"},
        {"blackout", "Blackout"},
        {"la", "Los Angeles"},
    }};

    struct Person
    {
        std::string_view model;    // the model's name
        std::string_view name;     // what the picker calls it: the person, and the outfit where the mission has several
        std::string_view mission;  // the ref of the Mission it is listed under
        std::string_view also;     // the other mission whose zone has the model too, said in its hint; or empty
    };
    // The models of the pack (what tools/models writes from the game's zones), by their missions
    inline constexpr std::array<Person, 26> PEOPLE{{
        {"c_usa_angola_woods_fb", "Woods", "angola", ""},
        {"c_usa_angola_hudson_fb", "Hudson", "angola", ""},
        {"c_usa_angola_hudson_wet_fb", "Hudson (wet)", "angola", ""},
        {"c_afr_savimbi_fb", "Savimbi", "angola", ""},

        {"c_usa_nicaragua_woods_fb", "Woods", "nicaragua", ""},
        {"c_usa_nicaragua_hudson_fb", "Hudson", "nicaragua", ""},
        {"c_mul_menendez_young_scar_fb", "Menendez (young, scarred)", "nicaragua", ""},
        {"c_mul_menendez_young_scar_flipped_fb", "Menendez (young, scarred, mirrored)", "nicaragua", ""},
        {"c_mul_menendez_young_scar_rage_fb", "Menendez (young, enraged)", "nicaragua", ""},

        {"c_usa_milcas_woods_fb", "Woods (military casual)", "panama", ""},
        {"c_usa_milcas_mason_fb", "Mason (military casual)", "panama", ""},
        {"c_usa_seal80s_mason_fb", "Mason (SEAL)", "panama", ""},
        {"c_usa_milcas_mcknight_fb", "McKnight (military casual)", "panama", ""},
        {"c_mul_menendez_drugged_fb", "Menendez (drugged)", "panama", ""},
        {"c_usa_masonjr_child_fb", "David Mason (child)", "panama", ""},

        {"c_usa_cia_combat_salazar_wt_fb", "Salazar (CIA combat, wet)", "pakistan", ""},

        {"c_usa_unioninsp_harper_cin_fb", "Harper (union inspector)", "karma", ""},
        {"c_usa_unioninsp_harper_scar_cin_fb", "Harper (union inspector, scarred)", "karma", ""},
        {"c_usa_unioninsp_salazar_cin_fb", "Salazar (union inspector)", "karma", ""},
        {"c_mul_defalco_karma_cin_fb", "Defalco", "karma", "Pakistan"},

        {"c_usa_seal6_assault_haper_wt_fb", "Harper (SEAL assault, wet)", "monsoon", ""},
        {"c_usa_seal6_assault_salazar_wt_fb", "Salazar (SEAL assault, wet)", "monsoon", ""},

        {"c_usa_cc_briggs_fb", "Briggs", "blackout", ""},
        {"c_usa_cia_combat_salazar_fb", "Salazar (CIA combat)", "blackout", "Yemen"},

        {"c_usa_cia_combat_masonjr_fb", "David Mason (CIA combat)", "la", "Pakistan"},
        {"c_usa_gov_treassec_cin_fb", "Treasury Secretary", "la", ""},
    }};

    // The person a model is; none for a model that isn't one of the table's
    inline const Person* Find(std::string_view model)
    {
        const auto found = std::ranges::find(PEOPLE, model, &Person::model);
        return found != PEOPLE.end() ? &*found : nullptr;
    }

    inline const Mission* FindMission(std::string_view ref)
    {
        const auto found = std::ranges::find(MISSIONS, ref, &Mission::ref);
        return found != MISSIONS.end() ? &*found : nullptr;
    }
}  // namespace IWXMVM::T6::CampaignPeople
