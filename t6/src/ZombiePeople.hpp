#pragma once
#include <algorithm>
#include <array>
#include <string_view>

// The zombies of the zombies maps that actors can be made of, from the maps' zones, which the model pack tool puts on
// the multiplayer skeleton (T6iris-zombie-models.bin, in Plugins\T6iris\packs) and T6iris builds in memory, as the
// campaign's people. A zombie's head and hat are models of their own in the game (it holds them on its body); the pack
// has each zombie as one model with its head and hat joined on, so a body is listed once for each head it has here.
// The character picker lists them all under one heading, "Zombies", in the order the maps came out in; a zombie's name
// says its map.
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
        std::string_view map;    // the ref of the Map it is of
        std::string_view look;   // its body and what is joined on it, said in its hint; empty for a model of one piece
    };
    // The models of the pack (what tools/models writes from the game's zones), by their maps
    inline constexpr std::array<Person, 50> PEOPLE{{
        // Tranzit
        {"c_zom_zombie1_body01_h1_fb", "Tranzit zombie 1", "transit", "c_zom_zombie1_body01 with c_zom_zombie_head_a"},
        {"c_zom_zombie1_body02_h2_fb", "Tranzit zombie 2", "transit", "c_zom_zombie1_body02 with c_zom_zombie_head_k"},
        {"c_zom_zombie2_body01_h3_fb", "Tranzit zombie 3", "transit", "c_zom_zombie2_body01 with c_zom_zombie_head_l"},
        {"c_zom_zombie2_body02_h4_fb", "Tranzit zombie 4", "transit", "c_zom_zombie2_body02 with c_zom_zombie_head_n"},
        {"c_zom_zombie2_body03_h1_fb", "Tranzit zombie 5", "transit", "c_zom_zombie2_body03 with c_zom_zombie_head_a"},
        {"c_zom_zombie3_body01_h2_fb", "Tranzit zombie 6", "transit", "c_zom_zombie3_body01 with c_zom_zombie_head_k"},
        {"c_zom_zombie3_body02_h3_fb", "Tranzit zombie 7", "transit", "c_zom_zombie3_body02 with c_zom_zombie_head_l"},
        {"c_zom_zombie3_body03_h4_fb", "Tranzit zombie 8", "transit", "c_zom_zombie3_body03 with c_zom_zombie_head_n"},
        {"c_zom_zombie3_body04_h1_fb", "Tranzit zombie 9", "transit", "c_zom_zombie3_body04 with c_zom_zombie_head_a"},
        {"c_zom_zombie3_body05_h2_fb", "Tranzit zombie 10", "transit", "c_zom_zombie3_body05 with c_zom_zombie_head_k"},
        {"c_zom_player_zombie_fb", "Tranzit turned zombie", "transit", ""},
        // Nuketown
        {"c_zom_dlc0_zom_haz_body1_h1_fb", "Nuketown hazmat zombie 1", "nuked", "c_zom_dlc0_zom_haz_body1 with c_zom_dlc0_zom_haz_head_mask"},
        {"c_zom_dlc0_zom_haz_body2_h1_fb", "Nuketown hazmat zombie 2", "nuked", "c_zom_dlc0_zom_haz_body2 with c_zom_dlc0_zom_haz_head_mask"},
        {"c_zom_dlc0_zom_sol_body1_h1_fb", "Nuketown soldier zombie 1", "nuked", "c_zom_dlc0_zom_sol_body1 with c_zom_dlc0_zom_head1"},
        {"c_zom_dlc0_zom_sol_body1_h3_fb", "Nuketown soldier zombie 2", "nuked", "c_zom_dlc0_zom_sol_body1 with c_zom_dlc0_zom_head3"},
        {"c_zom_dlc0_zom_solciv_body1_h2_fb", "Nuketown civilian soldier zombie 1", "nuked", "c_zom_dlc0_zom_solciv_body1 with c_zom_dlc0_zom_head2"},
        {"c_zom_dlc0_zom_solciv_body1_h4_fb", "Nuketown civilian soldier zombie 2", "nuked", "c_zom_dlc0_zom_solciv_body1 with c_zom_dlc0_zom_head4"},
        // Die Rise
        {"c_zom_zombie_civ_shorts_body_h1_fb", "Die Rise civilian zombie 1", "highrise", "c_zom_zombie_civ_shorts_body with c_zom_zombie_chinese_head1"},
        {"c_zom_zombie_civ_shorts_body2_h2_fb", "Die Rise civilian zombie 2", "highrise", "c_zom_zombie_civ_shorts_body2 with c_zom_zombie_chinese_head2"},
        {"c_zom_zombie_civ_shorts_body3_h3_fb", "Die Rise civilian zombie 3", "highrise", "c_zom_zombie_civ_shorts_body3 with c_zom_zombie_chinese_head3"},
        {"c_zom_zombie_civ_shorts_body4_h4_fb", "Die Rise civilian zombie 4", "highrise", "c_zom_zombie_civ_shorts_body4 with c_zom_zombie_chinese_head4"},
        {"c_zom_zombie_civ_shorts_body5_h1_fb", "Die Rise civilian zombie 5", "highrise", "c_zom_zombie_civ_shorts_body5 with c_zom_zombie_chinese_head1"},
        {"c_zom_zombie_civ_shorts_body6_h2_fb", "Die Rise civilian zombie 6", "highrise", "c_zom_zombie_civ_shorts_body6 with c_zom_zombie_chinese_head2"},
        {"c_zom_zombie_scientist_body_h3_fb", "Die Rise scientist zombie", "highrise", "c_zom_zombie_scientist_body with c_zom_zombie_chinese_head3"},
        {"c_zom_zombie_soldier_body_h5_fb", "Die Rise soldier zombie", "highrise", "c_zom_zombie_soldier_body with c_zom_zombie_chinese_head3_helmet"},
        // Mob of the Dead
        {"c_zom_guard_body_h1t1_fb", "Mob of the Dead guard zombie 1", "prison", "c_zom_guard_body with c_zom_zombie_mask_head and c_zom_guard_hat"},
        {"c_zom_guard_body_h2t1_fb", "Mob of the Dead guard zombie 2", "prison", "c_zom_guard_body with c_zom_zombie_slackjaw_head and c_zom_guard_hat"},
        {"c_zom_inmate_body1_h3_fb", "Mob of the Dead inmate zombie 1", "prison", "c_zom_inmate_body1 with c_zom_zombie_barbwire_head"},
        {"c_zom_inmate_body1_h4_fb", "Mob of the Dead inmate zombie 2", "prison", "c_zom_inmate_body1 with c_zom_zombie_hellcatraz_head"},
        {"c_zom_inmate_body2_h2_fb", "Mob of the Dead inmate zombie 3", "prison", "c_zom_inmate_body2 with c_zom_zombie_slackjaw_head"},
        {"c_zom_inmate_body2_h1_fb", "Mob of the Dead inmate zombie 4", "prison", "c_zom_inmate_body2 with c_zom_zombie_mask_head"},
        // Buried
        {"c_zom_zombie_buried_civilian_body1_h1t1_fb", "Buried civilian zombie 1", "buried", "c_zom_zombie_buried_civilian_body1 with c_zom_zombie_buried_male_head1 and c_zom_zombie_buried_civilian_hats1"},
        {"c_zom_zombie_buried_civilian_body2_h2t2_fb", "Buried civilian zombie 2", "buried", "c_zom_zombie_buried_civilian_body2 with c_zom_zombie_buried_male_head2 and c_zom_zombie_buried_civilian_hats2"},
        {"c_zom_zombie_buried_civilian_body3_h3t3_fb", "Buried civilian zombie 3", "buried", "c_zom_zombie_buried_civilian_body3 with c_zom_zombie_buried_male_head3 and c_zom_zombie_buried_civilian_hats3"},
        {"c_zom_zombie_buried_civilian_body4_h1t4_fb", "Buried civilian zombie 4", "buried", "c_zom_zombie_buried_civilian_body4 with c_zom_zombie_buried_male_head1 and c_zom_zombie_buried_civilian_hats4"},
        {"c_zom_zombie_buried_civilian_body5_h2r3_fb", "Buried civilian zombie 5", "buried", "c_zom_zombie_buried_civilian_body5 with c_zom_zombie_buried_male_head2 and c_zom_zombie_buried_male_hair3"},
        {"c_zom_zombie_buried_miner_body1_h1t1_fb", "Buried miner zombie 1", "buried", "c_zom_zombie_buried_miner_body1 with c_zom_zombie_buried_male_head1 and c_zom_zombie_buried_miner_hats1"},
        {"c_zom_zombie_buried_miner_body2_h2t2_fb", "Buried miner zombie 2", "buried", "c_zom_zombie_buried_miner_body2 with c_zom_zombie_buried_male_head2 and c_zom_zombie_buried_miner_hats2"},
        {"c_zom_zombie_buried_miner_body3_h3r1_fb", "Buried miner zombie 3", "buried", "c_zom_zombie_buried_miner_body3 with c_zom_zombie_buried_male_head3 and c_zom_zombie_buried_male_hair1"},
        {"c_zom_zombie_buried_sgirl_body1_h1r1_fb", "Buried saloon girl zombie 1", "buried", "c_zom_zombie_buried_sgirl_body1 with c_zom_zombie_buried_sgirl_head1 and c_zom_zombie_buried_sgirl_hair1"},
        {"c_zom_zombie_buried_sgirl_body2_h2r2_fb", "Buried saloon girl zombie 2", "buried", "c_zom_zombie_buried_sgirl_body2 with c_zom_zombie_buried_sgirl_head2 and c_zom_zombie_buried_sgirl_hair2"},
        {"c_zom_zombie_buried_sgirl_body3_h1r3_fb", "Buried saloon girl zombie 3", "buried", "c_zom_zombie_buried_sgirl_body3 with c_zom_zombie_buried_sgirl_head1 and c_zom_zombie_buried_sgirl_hair1_2"},
        // Origins
        {"c_zom_tomb_crusader_body_1a_h1t1_fb", "Origins crusader zombie 1", "tomb", "c_zom_tomb_crusader_body_1a with c_zom_tomb_crusader_head1 and c_zom_tomb_crusader_hat_1"},
        {"c_zom_tomb_crusader_body_1c_h2t1_fb", "Origins crusader zombie 2", "tomb", "c_zom_tomb_crusader_body_1c with c_zom_tomb_crusader_head2 and c_zom_tomb_crusader_hat_1"},
        {"c_zom_tomb_crusader_body_2b_h1t2_fb", "Origins crusader zombie 3", "tomb", "c_zom_tomb_crusader_body_2b with c_zom_tomb_crusader_head1 and c_zom_tomb_crusader_hat_2"},
        {"c_zom_tomb_crusader_body_2c_h2t2_fb", "Origins crusader zombie 4", "tomb", "c_zom_tomb_crusader_body_2c with c_zom_tomb_crusader_head2 and c_zom_tomb_crusader_hat_2"},
        {"c_zom_tomb_crusader_body_zc_hz_fb", "Origins crusader zombie 5", "tomb", "c_zom_tomb_crusader_body_zc with c_zom_tomb_crusader_headz"},
        {"c_zom_tomb_german_body_1a_h1t1_fb", "Origins German zombie 1", "tomb", "c_zom_tomb_german_body_1a with c_zom_tomb_german_head1 and c_zom_tomb_german_hat_1"},
        {"c_zom_tomb_german_body_1b_h2t2_fb", "Origins German zombie 2", "tomb", "c_zom_tomb_german_body_1b with c_zom_tomb_german_head2 and c_zom_tomb_german_hat_2"},
        {"c_zom_tomb_german_body_3c_h3t3_fb", "Origins German zombie 3", "tomb", "c_zom_tomb_german_body_3c with c_zom_tomb_german_head3 and c_zom_tomb_german_hat_3"},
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
