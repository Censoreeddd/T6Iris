#pragma once
#include <algorithm>
#include <array>
#include <string_view>

// The zombies' people that actors can be made of: the survivors the players are on each map, and the zombies, from the
// zombies maps' zones, which the model pack tool puts on the multiplayer skeleton (T6iris-zombie-models.bin, in
// Plugins\T6iris\packs) and T6iris builds in memory, as the campaign's people. A zombie's head and hat are models of
// their own in the game (it holds them on its body); the pack has each zombie as one model with its head and hat
// joined on, so a body is listed once for each head it has here. The character picker lists each map's under its name
// ("Tranzit (Zombies)").
//
// Nothing here knows the game: it is a table, so a test can run it. A model of the pack that isn't in it is listed on
// the film's map by its own name, as any other model of the game.
namespace IWXMVM::T6::ZombiePeople
{
    struct Map
    {
        std::string_view ref;   // the name this table gives it ("transit")
        std::string_view name;  // what the picker calls it
    };
    // in the order the picker lists them: the order the maps came out in
    inline constexpr std::array<Map, 6> MAPS{{
        {"transit", "Tranzit"},
        {"nuked", "Nuketown"},
        {"highrise", "Die Rise"},
        {"prison", "Mob of the Dead"},
        {"buried", "Buried"},
        {"tomb", "Origins"},
    }};

    struct Person
    {
        std::string_view model;  // the model's name
        std::string_view name;   // what the picker calls it
        std::string_view map;    // the ref of the Map it is listed under
        std::string_view also;   // the other map whose zone has the model too, said in its hint; or empty
        bool zombie;             // a zombie (its body with a head and a hat joined on), not a survivor
        std::string_view look;   // what a zombie is made of, said in its hint
    };
    // The models of the pack (what tools/models writes from the game's zones), by their maps
    inline constexpr std::array<Person, 72> PEOPLE{{
        // Tranzit
        {"c_zom_player_oldman_fb", "Russman", "transit", "Buried", false, ""},
        {"c_zom_player_engineer_fb", "Stuhlinger", "transit", "Buried", false, ""},
        {"c_zom_player_reporter_fb", "Marlton", "transit", "", false, ""},
        {"c_zom_player_farmgirl_fb", "Misty", "transit", "Buried", false, ""},
        {"c_zom_player_cdc_dlc1_fb", "CDC agent (Grief)", "transit", "", false, ""},
        {"c_zom_player_cia_dlc1_fb", "CIA agent (Grief)", "transit", "", false, ""},
        {"c_zom_player_zombie_fb", "Turned player", "transit", "", false, ""},
        {"c_zom_zombie1_body01_h1_fb", "Zombie 1", "transit", "", true, "c_zom_zombie1_body01 with c_zom_zombie_head_a"},
        {"c_zom_zombie1_body02_h2_fb", "Zombie 2", "transit", "", true, "c_zom_zombie1_body02 with c_zom_zombie_head_k"},
        {"c_zom_zombie2_body01_h3_fb", "Zombie 3", "transit", "", true, "c_zom_zombie2_body01 with c_zom_zombie_head_l"},
        {"c_zom_zombie2_body02_h4_fb", "Zombie 4", "transit", "", true, "c_zom_zombie2_body02 with c_zom_zombie_head_n"},
        {"c_zom_zombie2_body03_h1_fb", "Zombie 5", "transit", "", true, "c_zom_zombie2_body03 with c_zom_zombie_head_a"},
        {"c_zom_zombie3_body01_h2_fb", "Zombie 6", "transit", "", true, "c_zom_zombie3_body01 with c_zom_zombie_head_k"},
        {"c_zom_zombie3_body02_h3_fb", "Zombie 7", "transit", "", true, "c_zom_zombie3_body02 with c_zom_zombie_head_l"},
        {"c_zom_zombie3_body03_h4_fb", "Zombie 8", "transit", "", true, "c_zom_zombie3_body03 with c_zom_zombie_head_n"},
        {"c_zom_zombie3_body04_h1_fb", "Zombie 9", "transit", "", true, "c_zom_zombie3_body04 with c_zom_zombie_head_a"},
        {"c_zom_zombie3_body05_h2_fb", "Zombie 10", "transit", "", true, "c_zom_zombie3_body05 with c_zom_zombie_head_k"},

        // Nuketown
        {"c_zom_player_cdc_fb", "CDC agent", "nuked", "", false, ""},
        {"c_zom_player_cia_fb", "CIA agent", "nuked", "", false, ""},
        {"c_zom_dlc0_zom_haz_body1_h1_fb", "Hazmat zombie 1", "nuked", "", true, "c_zom_dlc0_zom_haz_body1 with c_zom_dlc0_zom_haz_head_mask"},
        {"c_zom_dlc0_zom_haz_body2_h1_fb", "Hazmat zombie 2", "nuked", "", true, "c_zom_dlc0_zom_haz_body2 with c_zom_dlc0_zom_haz_head_mask"},
        {"c_zom_dlc0_zom_sol_body1_h1_fb", "Soldier zombie 1", "nuked", "", true, "c_zom_dlc0_zom_sol_body1 with c_zom_dlc0_zom_head1"},
        {"c_zom_dlc0_zom_sol_body1_h3_fb", "Soldier zombie 2", "nuked", "", true, "c_zom_dlc0_zom_sol_body1 with c_zom_dlc0_zom_head3"},
        {"c_zom_dlc0_zom_solciv_body1_h2_fb", "Civilian soldier zombie 1", "nuked", "", true, "c_zom_dlc0_zom_solciv_body1 with c_zom_dlc0_zom_head2"},
        {"c_zom_dlc0_zom_solciv_body1_h4_fb", "Civilian soldier zombie 2", "nuked", "", true, "c_zom_dlc0_zom_solciv_body1 with c_zom_dlc0_zom_head4"},

        // Die Rise
        {"c_zom_player_oldman_dlc1_fb", "Russman", "highrise", "", false, ""},
        {"c_zom_player_engineer_dlc1_fb", "Stuhlinger", "highrise", "", false, ""},
        {"c_zom_player_reporter_dlc1_fb", "Marlton", "highrise", "", false, ""},
        {"c_zom_player_farmgirl_dlc1_fb", "Misty", "highrise", "", false, ""},
        {"c_zom_zombie_civ_shorts_body_h1_fb", "Civilian zombie 1", "highrise", "", true, "c_zom_zombie_civ_shorts_body with c_zom_zombie_chinese_head1"},
        {"c_zom_zombie_civ_shorts_body2_h2_fb", "Civilian zombie 2", "highrise", "", true, "c_zom_zombie_civ_shorts_body2 with c_zom_zombie_chinese_head2"},
        {"c_zom_zombie_civ_shorts_body3_h3_fb", "Civilian zombie 3", "highrise", "", true, "c_zom_zombie_civ_shorts_body3 with c_zom_zombie_chinese_head3"},
        {"c_zom_zombie_civ_shorts_body4_h4_fb", "Civilian zombie 4", "highrise", "", true, "c_zom_zombie_civ_shorts_body4 with c_zom_zombie_chinese_head4"},
        {"c_zom_zombie_civ_shorts_body5_h1_fb", "Civilian zombie 5", "highrise", "", true, "c_zom_zombie_civ_shorts_body5 with c_zom_zombie_chinese_head1"},
        {"c_zom_zombie_civ_shorts_body6_h2_fb", "Civilian zombie 6", "highrise", "", true, "c_zom_zombie_civ_shorts_body6 with c_zom_zombie_chinese_head2"},
        {"c_zom_zombie_scientist_body_h3_fb", "Scientist zombie", "highrise", "", true, "c_zom_zombie_scientist_body with c_zom_zombie_chinese_head3"},
        {"c_zom_zombie_soldier_body_h5_fb", "Soldier zombie", "highrise", "", true, "c_zom_zombie_soldier_body with c_zom_zombie_chinese_head3_helmet"},

        // Mob of the Dead
        {"c_zom_player_oleary_fb", "Finn O'Leary", "prison", "", false, ""},
        {"c_zom_player_deluca_fb", "Sal DeLuca", "prison", "", false, ""},
        {"c_zom_player_handsome_fb", "Billy Handsome", "prison", "", false, ""},
        {"c_zom_player_arlington_fb", "Albert Arlington", "prison", "", false, ""},
        {"c_zom_guard_body_h1t1_fb", "Guard zombie 1", "prison", "", true, "c_zom_guard_body with c_zom_zombie_mask_head and c_zom_guard_hat"},
        {"c_zom_guard_body_h2t1_fb", "Guard zombie 2", "prison", "", true, "c_zom_guard_body with c_zom_zombie_slackjaw_head and c_zom_guard_hat"},
        {"c_zom_inmate_body1_h3_fb", "Inmate zombie 1", "prison", "", true, "c_zom_inmate_body1 with c_zom_zombie_barbwire_head"},
        {"c_zom_inmate_body1_h4_fb", "Inmate zombie 2", "prison", "", true, "c_zom_inmate_body1 with c_zom_zombie_hellcatraz_head"},
        {"c_zom_inmate_body2_h2_fb", "Inmate zombie 3", "prison", "", true, "c_zom_inmate_body2 with c_zom_zombie_slackjaw_head"},
        {"c_zom_inmate_body2_h1_fb", "Inmate zombie 4", "prison", "", true, "c_zom_inmate_body2 with c_zom_zombie_mask_head"},

        // Buried
        {"c_zom_player_reporter_dam_fb", "Marlton (damaged)", "buried", "", false, ""},
        {"c_zom_zombie_buried_civilian_body1_h1t1_fb", "Civilian zombie 1", "buried", "", true, "c_zom_zombie_buried_civilian_body1 with c_zom_zombie_buried_male_head1 and c_zom_zombie_buried_civilian_hats1"},
        {"c_zom_zombie_buried_civilian_body2_h2t2_fb", "Civilian zombie 2", "buried", "", true, "c_zom_zombie_buried_civilian_body2 with c_zom_zombie_buried_male_head2 and c_zom_zombie_buried_civilian_hats2"},
        {"c_zom_zombie_buried_civilian_body3_h3t3_fb", "Civilian zombie 3", "buried", "", true, "c_zom_zombie_buried_civilian_body3 with c_zom_zombie_buried_male_head3 and c_zom_zombie_buried_civilian_hats3"},
        {"c_zom_zombie_buried_civilian_body4_h1t4_fb", "Civilian zombie 4", "buried", "", true, "c_zom_zombie_buried_civilian_body4 with c_zom_zombie_buried_male_head1 and c_zom_zombie_buried_civilian_hats4"},
        {"c_zom_zombie_buried_civilian_body5_h2r3_fb", "Civilian zombie 5", "buried", "", true, "c_zom_zombie_buried_civilian_body5 with c_zom_zombie_buried_male_head2 and c_zom_zombie_buried_male_hair3"},
        {"c_zom_zombie_buried_miner_body1_h1t1_fb", "Miner zombie 1", "buried", "", true, "c_zom_zombie_buried_miner_body1 with c_zom_zombie_buried_male_head1 and c_zom_zombie_buried_miner_hats1"},
        {"c_zom_zombie_buried_miner_body2_h2t2_fb", "Miner zombie 2", "buried", "", true, "c_zom_zombie_buried_miner_body2 with c_zom_zombie_buried_male_head2 and c_zom_zombie_buried_miner_hats2"},
        {"c_zom_zombie_buried_miner_body3_h3r1_fb", "Miner zombie 3", "buried", "", true, "c_zom_zombie_buried_miner_body3 with c_zom_zombie_buried_male_head3 and c_zom_zombie_buried_male_hair1"},
        {"c_zom_zombie_buried_sgirl_body1_h1r1_fb", "Saloon girl zombie 1", "buried", "", true, "c_zom_zombie_buried_sgirl_body1 with c_zom_zombie_buried_sgirl_head1 and c_zom_zombie_buried_sgirl_hair1"},
        {"c_zom_zombie_buried_sgirl_body2_h2r2_fb", "Saloon girl zombie 2", "buried", "", true, "c_zom_zombie_buried_sgirl_body2 with c_zom_zombie_buried_sgirl_head2 and c_zom_zombie_buried_sgirl_hair2"},
        {"c_zom_zombie_buried_sgirl_body3_h1r3_fb", "Saloon girl zombie 3", "buried", "", true, "c_zom_zombie_buried_sgirl_body3 with c_zom_zombie_buried_sgirl_head1 and c_zom_zombie_buried_sgirl_hair1_2"},

        // Origins
        {"c_zom_tomb_dempsey_fb", "Dempsey", "tomb", "", false, ""},
        {"c_zom_tomb_nikolai_fb", "Nikolai", "tomb", "", false, ""},
        {"c_zom_tomb_richtofen_fb", "Richtofen", "tomb", "", false, ""},
        {"c_zom_tomb_takeo_fb", "Takeo", "tomb", "", false, ""},
        {"c_zom_tomb_german_player_fb", "German soldier", "tomb", "", false, ""},
        {"c_zom_tomb_crusader_body_1a_h1t1_fb", "Crusader zombie 1", "tomb", "", true, "c_zom_tomb_crusader_body_1a with c_zom_tomb_crusader_head1 and c_zom_tomb_crusader_hat_1"},
        {"c_zom_tomb_crusader_body_1c_h2t1_fb", "Crusader zombie 2", "tomb", "", true, "c_zom_tomb_crusader_body_1c with c_zom_tomb_crusader_head2 and c_zom_tomb_crusader_hat_1"},
        {"c_zom_tomb_crusader_body_2b_h1t2_fb", "Crusader zombie 3", "tomb", "", true, "c_zom_tomb_crusader_body_2b with c_zom_tomb_crusader_head1 and c_zom_tomb_crusader_hat_2"},
        {"c_zom_tomb_crusader_body_2c_h2t2_fb", "Crusader zombie 4", "tomb", "", true, "c_zom_tomb_crusader_body_2c with c_zom_tomb_crusader_head2 and c_zom_tomb_crusader_hat_2"},
        {"c_zom_tomb_crusader_body_zc_hz_fb", "Crusader zombie 5", "tomb", "", true, "c_zom_tomb_crusader_body_zc with c_zom_tomb_crusader_headz"},
        {"c_zom_tomb_german_body_1a_h1t1_fb", "German zombie 1", "tomb", "", true, "c_zom_tomb_german_body_1a with c_zom_tomb_german_head1 and c_zom_tomb_german_hat_1"},
        {"c_zom_tomb_german_body_1b_h2t2_fb", "German zombie 2", "tomb", "", true, "c_zom_tomb_german_body_1b with c_zom_tomb_german_head2 and c_zom_tomb_german_hat_2"},
        {"c_zom_tomb_german_body_3c_h3t3_fb", "German zombie 3", "tomb", "", true, "c_zom_tomb_german_body_3c with c_zom_tomb_german_head3 and c_zom_tomb_german_hat_3"},
    }};

    // The person a model is; none for a model that isn't one of the table's
    inline const Person* Find(std::string_view model)
    {
        const auto found = std::ranges::find(PEOPLE, model, &Person::model);
        return found != PEOPLE.end() ? &*found : nullptr;
    }

    inline const Map* FindMap(std::string_view ref)
    {
        const auto found = std::ranges::find(MAPS, ref, &Map::ref);
        return found != MAPS.end() ? &*found : nullptr;
    }
}  // namespace IWXMVM::T6::ZombiePeople
