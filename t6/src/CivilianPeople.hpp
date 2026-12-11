#pragma once
#include <algorithm>
#include <array>
#include <string_view>

// The campaign's civilians that actors can be made of: the crowds of its missions (Panama's and Pakistan's villagers and
// townspeople, Nicaragua's coke workers and Josefina, Karma's club women and men, its VIP guests and the hotel's staff and
// pilots, Monsoon's scientists, the Red Cross's doctors and nurse), from the missions' zones, which the model pack tool
// puts on the multiplayer skeleton (T6iris-civilian-models.bin and T6iris-civilian-models-2.bin, in Plugins\T6iris\packs)
// and T6iris builds in memory, as the campaign's named people. The game puts a civilian together from models of their
// own, a body, a head and sometimes clothes or legs (its character scripts pick them from lists, at random); the packs
// have each person as one model with those joined on, the head's face bones kept so that the face moves with the face
// animations, and a few looks of each of the game's characters are in the table. The character picker lists them all
// under one heading, "Civilians", in the order of this table; a person's name says where they are from.
//
// Nothing here knows the game: it is a table, so a test can run it. A model of the packs that isn't in it is listed on the
// film's map by its own name, as any other model of the game.
namespace IWXMVM::T6::CivilianPeople
{
    struct Place
    {
        std::string_view ref;   // the name this table gives it ("panama")
        std::string_view name;  // what the picker calls it
    };
    // in the order the picker lists them: that of the campaign's missions (CampaignPeople::MISSIONS)
    inline constexpr std::array<Place, 5> PLACES{{
        {"nicaragua", "Nicaragua"},
        {"panama", "Panama"},
        {"pakistan", "Pakistan"},
        {"karma", "Karma"},
        {"monsoon", "Monsoon"},
    }};

    struct Person
    {
        std::string_view model;  // the model's name
        std::string_view name;   // what the picker calls it
        std::string_view place;  // the ref of the Place it is of
        std::string_view look;   // its body and what is joined on it, said in its hint
    };
    // The models of the packs (what tools/models writes from the game's zones), by their places
    inline constexpr std::array<Person, 142> PEOPLE{{
        // Nicaragua
        {"c_mul_civ_cwrkr_female_body1_1_h1_fb", "Nicaragua coke worker (woman) 1", "nicaragua", "c_mul_civ_cwrkr_female_body1_1 with c_mul_civ_cwrkr_female_head1"},
        {"c_mul_civ_cwrkr_female_body1_2_h1_fb", "Nicaragua coke worker (woman) 2", "nicaragua", "c_mul_civ_cwrkr_female_body1_2 with c_mul_civ_cwrkr_female_head1"},
        {"c_mul_civ_cwrkr_female_body1_3_h1_fb", "Nicaragua coke worker (woman) 3", "nicaragua", "c_mul_civ_cwrkr_female_body1_3 with c_mul_civ_cwrkr_female_head1"},
        {"c_mul_civ_cwrkr_female_body2_1_h1_fb", "Nicaragua coke worker (woman) 4", "nicaragua", "c_mul_civ_cwrkr_female_body2_1 with c_mul_civ_cwrkr_female_head1"},
        {"c_mul_civ_cwrkr_female_body2_2_h1_fb", "Nicaragua coke worker (woman) 5", "nicaragua", "c_mul_civ_cwrkr_female_body2_2 with c_mul_civ_cwrkr_female_head1"},
        {"c_mul_civ_cwrkr_female_body2_3_h1_fb", "Nicaragua coke worker (woman) 6", "nicaragua", "c_mul_civ_cwrkr_female_body2_3 with c_mul_civ_cwrkr_female_head1"},
        {"c_mul_civ_cwrkr_male_body1_1_h1_fb", "Nicaragua coke worker (man) 1", "nicaragua", "c_mul_civ_cwrkr_male_body1_1 with c_mul_civ_cwrkr_male_head1"},
        {"c_mul_civ_cwrkr_male_body1_3_h2_fb", "Nicaragua coke worker (man) 2", "nicaragua", "c_mul_civ_cwrkr_male_body1_3 with c_mul_civ_cwrkr_male_head2"},
        {"c_mul_civ_cwrkr_male_body2_1_h3_fb", "Nicaragua coke worker (man) 3", "nicaragua", "c_mul_civ_cwrkr_male_body2_1 with c_mul_civ_cwrkr_male_head3"},
        {"c_mul_civ_cwrkr_male_body2_3_h1_fb", "Nicaragua coke worker (man) 4", "nicaragua", "c_mul_civ_cwrkr_male_body2_3 with c_mul_civ_cwrkr_male_head1"},
        {"c_mul_civ_cwrkr_male_body3_1_h2_fb", "Nicaragua coke worker (man) 5", "nicaragua", "c_mul_civ_cwrkr_male_body3_1 with c_mul_civ_cwrkr_male_head2"},
        {"c_mul_civ_cwrkr_male_body3_3_h3_fb", "Nicaragua coke worker (man) 6", "nicaragua", "c_mul_civ_cwrkr_male_body3_3 with c_mul_civ_cwrkr_male_head3"},
        {"c_mul_josefina_scrd_fb", "Josefina", "nicaragua", "c_mul_josefina_scrd_fb"},
        // Panama
        {"c_pan_civ_male_body1_1_h1_fb", "Panama man 1", "panama", "c_pan_civ_male_body1_1 with c_pan_civ_male_head1"},
        {"c_pan_civ_male_body1_2_h2_fb", "Panama man 2", "panama", "c_pan_civ_male_body1_2 with c_pan_civ_male_head2"},
        {"c_pan_civ_male_body1_3_h3_fb", "Panama man 3", "panama", "c_pan_civ_male_body1_3 with c_pan_civ_male_head3"},
        {"c_pan_civ_male_body2_1_h2_fb", "Panama man 4", "panama", "c_pan_civ_male_body2_1 with c_pan_civ_male_head2"},
        {"c_pan_civ_male_body2_2_h3_fb", "Panama man 5", "panama", "c_pan_civ_male_body2_2 with c_pan_civ_male_head3"},
        {"c_pan_civ_male_body2_3_h1_fb", "Panama man 6", "panama", "c_pan_civ_male_body2_3 with c_pan_civ_male_head1"},
        {"c_pan_civ_male_body3_1_h3_fb", "Panama man 7", "panama", "c_pan_civ_male_body3_1 with c_pan_civ_male_head3"},
        {"c_pan_civ_male_body3_2_h1_fb", "Panama man 8", "panama", "c_pan_civ_male_body3_2 with c_pan_civ_male_head1"},
        {"c_pan_civ_male_body3_3_h2_fb", "Panama man 9", "panama", "c_pan_civ_male_body3_3 with c_pan_civ_male_head2"},
        {"c_pan_civ_female_body1_1_h1_fb", "Panama woman 1", "panama", "c_pan_civ_female_body1_1 with c_pan_civ_female_head1"},
        {"c_pan_civ_female_body1_2_h2_fb", "Panama woman 2", "panama", "c_pan_civ_female_body1_2 with c_pan_civ_female_head2"},
        {"c_pan_civ_female_body1_3_h1_fb", "Panama woman 3", "panama", "c_pan_civ_female_body1_3 with c_pan_civ_female_head1"},
        {"c_pan_civ_female_body2_1_h2_fb", "Panama woman 4", "panama", "c_pan_civ_female_body2_1 with c_pan_civ_female_head2"},
        {"c_pan_civ_female_body2_2_h1_fb", "Panama woman 5", "panama", "c_pan_civ_female_body2_2 with c_pan_civ_female_head1"},
        {"c_pan_civ_female_body2_3_h2_fb", "Panama woman 6", "panama", "c_pan_civ_female_body2_3 with c_pan_civ_female_head2"},
        {"c_mul_redcross_doctor_body_h1_fb", "Red Cross doctor 1", "panama", "c_mul_redcross_doctor_body with c_mul_redcross_doctor_head1"},
        {"c_mul_redcross_doctor_body_blk_h2_fb", "Red Cross doctor 2", "panama", "c_mul_redcross_doctor_body_blk with c_mul_redcross_doctor_head2"},
        {"c_mul_redcross_nurse_body_h1_fb", "Red Cross nurse", "panama", "c_mul_redcross_nurse_body with c_mul_redcross_nurse_head1"},
        // Pakistan
        {"c_pak_civ_male_body1_1_h1_fb", "Pakistan man 1", "pakistan", "c_pak_civ_male_body1_1 with c_pak_civ_male_head1"},
        {"c_pak_civ_male_body1_2_h2_fb", "Pakistan man 2", "pakistan", "c_pak_civ_male_body1_2 with c_pak_civ_male_head2"},
        {"c_pak_civ_male_body1_3_h3_fb", "Pakistan man 3", "pakistan", "c_pak_civ_male_body1_3 with c_pak_civ_male_head3"},
        {"c_pak_civ_male_body2_1_h2_fb", "Pakistan man 4", "pakistan", "c_pak_civ_male_body2_1 with c_pak_civ_male_head2"},
        {"c_pak_civ_male_body2_2_h3_fb", "Pakistan man 5", "pakistan", "c_pak_civ_male_body2_2 with c_pak_civ_male_head3"},
        {"c_pak_civ_male_body2_3_h1_fb", "Pakistan man 6", "pakistan", "c_pak_civ_male_body2_3 with c_pak_civ_male_head1"},
        // Karma
        {"c_mul_civ_club_long_dress1_1_h1_fb", "Karma club woman 1", "karma", "c_mul_civ_club_long_dress1_1 with c_mul_civ_club_female_head1"},
        {"c_mul_civ_club_long_dress1_2_h2_fb", "Karma club woman 2", "karma", "c_mul_civ_club_long_dress1_2 with c_mul_civ_club_female_head2"},
        {"c_mul_civ_club_long_dress1_3_h3_fb", "Karma club woman 3", "karma", "c_mul_civ_club_long_dress1_3 with c_mul_civ_club_female_head3"},
        {"c_mul_civ_club_long_dress2_1_h4_fb", "Karma club woman 4", "karma", "c_mul_civ_club_long_dress2_1 with c_mul_civ_club_female_head4"},
        {"c_mul_civ_club_long_dress2_4_h5_fb", "Karma club woman 5", "karma", "c_mul_civ_club_long_dress2_4 with c_mul_civ_club_female_head5"},
        {"c_mul_civ_club_long_dress2_5_h1_fb", "Karma club woman 6", "karma", "c_mul_civ_club_long_dress2_5 with c_mul_civ_club_female_head1"},
        {"c_mul_civ_club_long_dress3_2_h2_fb", "Karma club woman 7", "karma", "c_mul_civ_club_long_dress3_2 with c_mul_civ_club_female_head2"},
        {"c_mul_civ_club_long_dress3_3_h3_fb", "Karma club woman 8", "karma", "c_mul_civ_club_long_dress3_3 with c_mul_civ_club_female_head3"},
        {"c_mul_civ_club_long_dress3_4_h4_fb", "Karma club woman 9", "karma", "c_mul_civ_club_long_dress3_4 with c_mul_civ_club_female_head4"},
        {"c_mul_civ_club_long_dress4_1_h5_fb", "Karma club woman 10", "karma", "c_mul_civ_club_long_dress4_1 with c_mul_civ_club_female_head5"},
        {"c_mul_civ_club_long_dress4_2_h1_fb", "Karma club woman 11", "karma", "c_mul_civ_club_long_dress4_2 with c_mul_civ_club_female_head1"},
        {"c_mul_civ_club_long_dress4_5_h2_fb", "Karma club woman 12", "karma", "c_mul_civ_club_long_dress4_5 with c_mul_civ_club_female_head2"},
        {"c_mul_civ_rich_female_body1_1_c1_h1_fb", "Karma guest woman 1", "karma", "c_mul_civ_rich_female_body1_1 with c_mul_civ_rich_female_clothes1_1 and c_mul_civ_rich_female_head1"},
        {"c_mul_civ_rich_female_body1_1_c2_h1_fb", "Karma guest woman 2", "karma", "c_mul_civ_rich_female_body1_1 with c_mul_civ_rich_female_clothes1_2 and c_mul_civ_rich_female_head1"},
        {"c_mul_civ_rich_female_body1_2_c3_h2_fb", "Karma guest woman 3", "karma", "c_mul_civ_rich_female_body1_2 with c_mul_civ_rich_female_clothes1_3 and c_mul_civ_rich_female_head2"},
        {"c_mul_civ_rich_female_body1_2_c4_h2_fb", "Karma guest woman 4", "karma", "c_mul_civ_rich_female_body1_2 with c_mul_civ_rich_female_clothes1_4 and c_mul_civ_rich_female_head2"},
        {"c_mul_civ_rich_female_body1_3_c5_h3_fb", "Karma guest woman 5", "karma", "c_mul_civ_rich_female_body1_3 with c_mul_civ_rich_female_clothes1_5 and c_mul_civ_rich_female_head3"},
        {"c_mul_civ_rich_female_body1_3_c6_h3_fb", "Karma guest woman 6", "karma", "c_mul_civ_rich_female_body1_3 with c_mul_civ_rich_female_clothes1_6 and c_mul_civ_rich_female_head3"},
        {"c_mul_civ_rich_female_body1_4_c7_h4_fb", "Karma guest woman 7", "karma", "c_mul_civ_rich_female_body1_4 with c_mul_civ_rich_female_clothes1_7 and c_mul_civ_rich_female_head4"},
        {"c_mul_civ_rich_female_body1_4_c8_h4_fb", "Karma guest woman 8", "karma", "c_mul_civ_rich_female_body1_4 with c_mul_civ_rich_female_clothes1_8 and c_mul_civ_rich_female_head4"},
        {"c_mul_civ_rich_female_body1_5_c9_h5_fb", "Karma guest woman 9", "karma", "c_mul_civ_rich_female_body1_5 with c_mul_civ_rich_female_clothes1_9 and c_mul_civ_rich_female_head5"},
        {"c_mul_civ_rich_female_body1_5_c1_h5_fb", "Karma guest woman 10", "karma", "c_mul_civ_rich_female_body1_5 with c_mul_civ_rich_female_clothes1_1 and c_mul_civ_rich_female_head5"},
        {"c_mul_civ_rich_male_upper1_1_l1_h1_fb", "Karma guest man 1", "karma", "c_mul_civ_rich_male_upper1_1 with c_mul_civ_rich_male_lower1_1 and c_mul_civ_club_male_head1"},
        {"c_mul_civ_rich_male_upper1_3_l2_h7_fb", "Karma guest man 2", "karma", "c_mul_civ_rich_male_upper1_3 with c_mul_civ_rich_male_lower1_2 and c_mul_civ_club_male_head7"},
        {"c_mul_civ_rich_male_upper2_2_l2_h1_fb", "Karma guest man 3", "karma", "c_mul_civ_rich_male_upper2_2 with c_mul_civ_rich_male_lower1_2 and c_mul_civ_club_male_head1"},
        {"c_mul_civ_rich_male_upper2_4_l3_h7_fb", "Karma guest man 4", "karma", "c_mul_civ_rich_male_upper2_4 with c_mul_civ_rich_male_lower1_3 and c_mul_civ_club_male_head7"},
        {"c_mul_civ_rich_male_asn_upper1_3_l3_h5_fb", "Karma guest man 5", "karma", "c_mul_civ_rich_male_asn_upper1_3 with c_mul_civ_rich_male_lower1_3 and c_mul_civ_club_male_head5"},
        {"c_mul_civ_rich_male_asn_upper1_5_l4_h5_fb", "Karma guest man 6", "karma", "c_mul_civ_rich_male_asn_upper1_5 with c_mul_civ_rich_male_lower1_4 and c_mul_civ_club_male_head5"},
        {"c_mul_civ_rich_male_asn_upper2_4_l4_h5_fb", "Karma guest man 7", "karma", "c_mul_civ_rich_male_asn_upper2_4 with c_mul_civ_rich_male_lower1_4 and c_mul_civ_club_male_head5"},
        {"c_mul_civ_rich_male_asn_upper2_1_l5_h5_fb", "Karma guest man 8", "karma", "c_mul_civ_rich_male_asn_upper2_1 with c_mul_civ_rich_male_lower1_5 and c_mul_civ_club_male_head5"},
        {"c_mul_civ_rich_male_blk_upper1_5_l5_h6_fb", "Karma guest man 9", "karma", "c_mul_civ_rich_male_blk_upper1_5 with c_mul_civ_rich_male_lower1_5 and c_mul_civ_club_male_head6"},
        {"c_mul_civ_rich_male_blk_upper1_2_l1_h6_fb", "Karma guest man 10", "karma", "c_mul_civ_rich_male_blk_upper1_2 with c_mul_civ_rich_male_lower1_1 and c_mul_civ_club_male_head6"},
        {"c_mul_civ_rich_male_blk_upper2_1_l1_h6_fb", "Karma guest man 11", "karma", "c_mul_civ_rich_male_blk_upper2_1 with c_mul_civ_rich_male_lower1_1 and c_mul_civ_club_male_head6"},
        {"c_mul_civ_rich_male_blk_upper2_3_l2_h6_fb", "Karma guest man 12", "karma", "c_mul_civ_rich_male_blk_upper2_3 with c_mul_civ_rich_male_lower1_2 and c_mul_civ_club_male_head6"},
        {"c_mul_civ_club_male_tshirt_1_h1_fb", "Karma club man (T-shirt) 1", "karma", "c_mul_civ_club_male_tshirt_1 with c_mul_civ_club_male_head1"},
        {"c_mul_civ_club_male_tshirt_3_h5_fb", "Karma club man (T-shirt) 2", "karma", "c_mul_civ_club_male_tshirt_3 with c_mul_civ_club_male_head5"},
        {"c_mul_civ_club_male_tshirt_5_h7_fb", "Karma club man (T-shirt) 3", "karma", "c_mul_civ_club_male_tshirt_5 with c_mul_civ_club_male_head7"},
        {"c_mul_civ_club_male_jacket_tshirt_1_h8_fb", "Karma club man (jacket and T-shirt) 1", "karma", "c_mul_civ_club_male_jacket_tshirt_1 with c_mul_civ_club_male_head8"},
        {"c_mul_civ_club_male_jacket_tshirt_4_h9_fb", "Karma club man (jacket and T-shirt) 2", "karma", "c_mul_civ_club_male_jacket_tshirt_4 with c_mul_civ_club_male_head9"},
        {"c_mul_civ_club_male_jacket_tshirt_5_h10_fb", "Karma club man (jacket and T-shirt) 3", "karma", "c_mul_civ_club_male_jacket_tshirt_5 with c_mul_civ_club_male_head10"},
        {"c_mul_civ_club_male_jacket_rolled_tshirt_1_h1_fb", "Karma club man (jacket and rolled T-shirt) 1", "karma", "c_mul_civ_club_male_jacket_rolled_tshirt_1 with c_mul_civ_club_male_head1"},
        {"c_mul_civ_club_male_jacket_rolled_tshirt_2_h5_fb", "Karma club man (jacket and rolled T-shirt) 2", "karma", "c_mul_civ_club_male_jacket_rolled_tshirt_2 with c_mul_civ_club_male_head5"},
        {"c_mul_civ_club_male_jacket_rolled_tshirt_3_h7_fb", "Karma club man (jacket and rolled T-shirt) 3", "karma", "c_mul_civ_club_male_jacket_rolled_tshirt_3 with c_mul_civ_club_male_head7"},
        {"c_mul_civ_club_male_longsleeve_1_h8_fb", "Karma club man (long sleeve) 1", "karma", "c_mul_civ_club_male_longsleeve_1 with c_mul_civ_club_male_head8"},
        {"c_mul_civ_club_male_longsleeve_2_h9_fb", "Karma club man (long sleeve) 2", "karma", "c_mul_civ_club_male_longsleeve_2 with c_mul_civ_club_male_head9"},
        {"c_mul_civ_club_male_longsleeve_3_h10_fb", "Karma club man (long sleeve) 3", "karma", "c_mul_civ_club_male_longsleeve_3 with c_mul_civ_club_male_head10"},
        {"c_mul_civ_club_male_longsleeve_vest_2_h1_fb", "Karma club man (long sleeve and vest) 1", "karma", "c_mul_civ_club_male_longsleeve_vest_2 with c_mul_civ_club_male_head1"},
        {"c_mul_civ_club_male_longsleeve_vest_4_h5_fb", "Karma club man (long sleeve and vest) 2", "karma", "c_mul_civ_club_male_longsleeve_vest_4 with c_mul_civ_club_male_head5"},
        {"c_mul_civ_club_male_longsleeve_vest_5_h7_fb", "Karma club man (long sleeve and vest) 3", "karma", "c_mul_civ_club_male_longsleeve_vest_5 with c_mul_civ_club_male_head7"},
        {"c_mul_civ_club_male_midsleeve_1_h8_fb", "Karma club man (mid sleeve) 1", "karma", "c_mul_civ_club_male_midsleeve_1 with c_mul_civ_club_male_head8"},
        {"c_mul_civ_club_male_midsleeve_3_h9_fb", "Karma club man (mid sleeve) 2", "karma", "c_mul_civ_club_male_midsleeve_3 with c_mul_civ_club_male_head9"},
        {"c_mul_civ_club_male_midsleeve_4_h10_fb", "Karma club man (mid sleeve) 3", "karma", "c_mul_civ_club_male_midsleeve_4 with c_mul_civ_club_male_head10"},
        {"c_mul_civ_club_male_midsleeve_vest_1_h1_fb", "Karma club man (mid sleeve and vest) 1", "karma", "c_mul_civ_club_male_midsleeve_vest_1 with c_mul_civ_club_male_head1"},
        {"c_mul_civ_club_male_midsleeve_vest_2_h5_fb", "Karma club man (mid sleeve and vest) 2", "karma", "c_mul_civ_club_male_midsleeve_vest_2 with c_mul_civ_club_male_head5"},
        {"c_mul_civ_club_male_midsleeve_vest_5_h7_fb", "Karma club man (mid sleeve and vest) 3", "karma", "c_mul_civ_club_male_midsleeve_vest_5 with c_mul_civ_club_male_head7"},
        {"c_mul_civ_club_male_rolled_dressshirt_vest_1_h8_fb", "Karma club man (rolled dress shirt and vest) 1", "karma", "c_mul_civ_club_male_rolled_dressshirt_vest_1 with c_mul_civ_club_male_head8"},
        {"c_mul_civ_club_male_rolled_dressshirt_vest_3_h9_fb", "Karma club man (rolled dress shirt and vest) 2", "karma", "c_mul_civ_club_male_rolled_dressshirt_vest_3 with c_mul_civ_club_male_head9"},
        {"c_mul_civ_club_male_rolled_dressshirt_vest_5_h10_fb", "Karma club man (rolled dress shirt and vest) 3", "karma", "c_mul_civ_club_male_rolled_dressshirt_vest_5 with c_mul_civ_club_male_head10"},
        {"c_mul_civ_club_short_dress1_1_h1_fb", "Karma club woman (short dress 1) 1", "karma", "c_mul_civ_club_short_dress1_1 with c_mul_civ_club_female_head1"},
        {"c_mul_civ_club_short_dress1_3_h2_fb", "Karma club woman (short dress 1) 2", "karma", "c_mul_civ_club_short_dress1_3 with c_mul_civ_club_female_head2"},
        {"c_mul_civ_club_short_dress2_1_h3_fb", "Karma club woman (short dress 2) 1", "karma", "c_mul_civ_club_short_dress2_1 with c_mul_civ_club_female_head3"},
        {"c_mul_civ_club_short_dress2_5_h4_fb", "Karma club woman (short dress 2) 2", "karma", "c_mul_civ_club_short_dress2_5 with c_mul_civ_club_female_head4"},
        {"c_mul_civ_club_short_dress3_2_h5_fb", "Karma club woman (short dress 3) 1", "karma", "c_mul_civ_club_short_dress3_2 with c_mul_civ_club_female_head5"},
        {"c_mul_civ_club_short_dress3_4_h1_fb", "Karma club woman (short dress 3) 2", "karma", "c_mul_civ_club_short_dress3_4 with c_mul_civ_club_female_head1"},
        {"c_mul_civ_club_short_dress4_2_h2_fb", "Karma club woman (short dress 4) 1", "karma", "c_mul_civ_club_short_dress4_2 with c_mul_civ_club_female_head2"},
        {"c_mul_civ_club_short_dress4_5_h3_fb", "Karma club woman (short dress 4) 2", "karma", "c_mul_civ_club_short_dress4_5 with c_mul_civ_club_female_head3"},
        {"c_mul_civ_club_bra_pants_1_h4_fb", "Karma club woman (bra and pants) 1", "karma", "c_mul_civ_club_bra_pants_1 with c_mul_civ_club_female_head4"},
        {"c_mul_civ_club_bra_pants_3_h5_fb", "Karma club woman (bra and pants) 2", "karma", "c_mul_civ_club_bra_pants_3 with c_mul_civ_club_female_head5"},
        {"c_mul_civ_club_bra_pants_5_h1_fb", "Karma club woman (bra and pants) 3", "karma", "c_mul_civ_club_bra_pants_5 with c_mul_civ_club_female_head1"},
        {"c_mul_civ_club_skirt_pants_1_h2_fb", "Karma club woman (skirt and pants) 1", "karma", "c_mul_civ_club_skirt_pants_1 with c_mul_civ_club_female_head2"},
        {"c_mul_civ_club_skirt_pants_3_h3_fb", "Karma club woman (skirt and pants) 2", "karma", "c_mul_civ_club_skirt_pants_3 with c_mul_civ_club_female_head3"},
        {"c_mul_civ_club_skirt_pants_5_h4_fb", "Karma club woman (skirt and pants) 3", "karma", "c_mul_civ_club_skirt_pants_5 with c_mul_civ_club_female_head4"},
        {"c_mul_civ_club_female_light1_1_h1_fb", "Karma club woman (light 1)", "karma", "c_mul_civ_club_female_light1_1 with c_mul_civ_club_female_light_head1"},
        {"c_mul_civ_club_female_light2_2_h2_fb", "Karma club woman (light 2)", "karma", "c_mul_civ_club_female_light2_2 with c_mul_civ_club_female_light_head2"},
        {"c_mul_civ_club_female_light3_1_h4_fb", "Karma club woman (light 3)", "karma", "c_mul_civ_club_female_light3_1 with c_mul_civ_club_female_light_head4"},
        {"c_mul_civ_club_female_light6_1_h5_fb", "Karma club woman (light 6)", "karma", "c_mul_civ_club_female_light6_1 with c_mul_civ_club_female_light_head5"},
        {"c_mul_civ_club_female_light7_1_h1_fb", "Karma club woman (light 7)", "karma", "c_mul_civ_club_female_light7_1 with c_mul_civ_club_female_light_head1"},
        {"c_mul_civ_club_female_light10_1_h2_fb", "Karma club woman (light 10)", "karma", "c_mul_civ_club_female_light10_1 with c_mul_civ_club_female_light_head2"},
        {"c_mul_civ_club_male_light1_1_h1_fb", "Karma club man (light 1)", "karma", "c_mul_civ_club_male_light1_1 with c_mul_civ_club_male_light_head1"},
        {"c_mul_civ_club_male_light4_1_h2_fb", "Karma club man (light 4)", "karma", "c_mul_civ_club_male_light4_1 with c_mul_civ_club_male_light_head2"},
        {"c_mul_civ_club_male_light7_1_h3_fb", "Karma club man (light 7)", "karma", "c_mul_civ_club_male_light7_1 with c_mul_civ_club_male_light_head3"},
        {"c_mul_civ_club_male_light8_2_h4_fb", "Karma club man (light 8)", "karma", "c_mul_civ_club_male_light8_2 with c_mul_civ_club_male_light_head4"},
        {"c_mul_civ_club_male_light9_1_h5_fb", "Karma club man (light 9)", "karma", "c_mul_civ_club_male_light9_1 with c_mul_civ_club_male_light_head5"},
        {"c_mul_civ_club_male_light10_1_h1_fb", "Karma club man (light 10)", "karma", "c_mul_civ_club_male_light10_1 with c_mul_civ_club_male_light_head1"},
        {"c_mul_civ_club_male_light12_1_h2_fb", "Karma club man (light 12)", "karma", "c_mul_civ_club_male_light12_1 with c_mul_civ_club_male_light_head2"},
        {"c_mul_jinan_bouncer_body_h1_fb", "Karma bouncer 1", "karma", "c_mul_jinan_bouncer_body with c_mul_jinan_bouncer_head1"},
        {"c_mul_jinan_bouncer_body_h2_fb", "Karma bouncer 2", "karma", "c_mul_jinan_bouncer_body with c_mul_jinan_bouncer_head2"},
        {"c_mul_jinan_gogo_body_h1_fb", "Karma go-go dancer", "karma", "c_mul_jinan_gogo_body with c_mul_jinan_gogo_head1"},
        {"c_mul_al_jinan_bellhop_body_h2_fb", "Karma hotel worker 1", "karma", "c_mul_al_jinan_bellhop_body with c_mul_jinan_genworker_head2"},
        {"c_mul_al_jinan_bellhop_body_h3_fb", "Karma hotel worker 2", "karma", "c_mul_al_jinan_bellhop_body with c_mul_jinan_genworker_head3"},
        {"c_mul_al_jinan_bellhop_body_h5_fb", "Karma hotel worker 3", "karma", "c_mul_al_jinan_bellhop_body with c_mul_jinan_genworker_head5"},
        {"c_mul_al_jinan_receptionist_body_h1_fb", "Karma receptionist 1", "karma", "c_mul_al_jinan_receptionist_body with c_mul_civ_club_female_head1"},
        {"c_mul_al_jinan_receptionist_body_h2_fb", "Karma receptionist 2", "karma", "c_mul_al_jinan_receptionist_body with c_mul_civ_club_female_head2"},
        {"c_mul_jinan_baghandler_body_h2_fb", "Karma bag handler 1", "karma", "c_mul_jinan_baghandler_body with c_mul_jinan_baghandler_head2"},
        {"c_mul_jinan_baghandler_body_h3_fb", "Karma bag handler 2", "karma", "c_mul_jinan_baghandler_body with c_mul_jinan_baghandler_head3"},
        {"c_mul_jinan_baghandler_body_h5_fb", "Karma bag handler 3", "karma", "c_mul_jinan_baghandler_body with c_mul_jinan_baghandler_head5"},
        {"c_mul_vtol_pilot_body_h1_fb", "Karma VTOL pilot 1", "karma", "c_mul_vtol_pilot_body with c_mul_vtol_pilot_head1"},
        {"c_mul_vtol_pilot_body_blk_h2_fb", "Karma VTOL pilot 2", "karma", "c_mul_vtol_pilot_body_blk with c_mul_vtol_pilot_head2"},
        {"c_mul_jinan_demoworker_bscatter_off_fb", "Karma demolition worker", "karma", "c_mul_jinan_demoworker_bscatter_off_fb"},
        {"c_mul_jinan_it_highres_fb", "Karma IT manager", "karma", "c_mul_jinan_it_highres_fb"},
        // Monsoon
        {"c_mul_scientists_shirt1_1_blk_h1_fb", "Monsoon scientist 1", "monsoon", "c_mul_scientists_shirt1_1_blk with c_mul_scientists_head1"},
        {"c_mul_scientists_shirt2_1_h2_fb", "Monsoon scientist 2", "monsoon", "c_mul_scientists_shirt2_1 with c_mul_scientists_head2"},
        {"c_mul_scientists_shirt1_1_asn_h3_fb", "Monsoon scientist 3", "monsoon", "c_mul_scientists_shirt1_1_asn with c_mul_scientists_head3"},
        {"c_mul_scientists_shirt2_1_asn_h4_fb", "Monsoon scientist 4", "monsoon", "c_mul_scientists_shirt2_1_asn with c_mul_scientists_head4"},
        {"c_mul_scientists_jacket1_hcin_fb", "Isaac (scientist)", "monsoon", "c_mul_scientists_jacket1 with c_mul_scientists_issac_head_cin"},
    }};

    // The person a model is; none for a model that isn't one of the table's
    inline const Person* Find(std::string_view model)
    {
        const auto found = std::ranges::find(PEOPLE, model, &Person::model);
        return found != PEOPLE.end() ? &*found : nullptr;
    }

    inline const Place* FindPlace(std::string_view ref)
    {
        const auto found = std::ranges::find(PLACES, ref, &Place::ref);
        return found != PLACES.end() ? &*found : nullptr;
    }
}  // namespace IWXMVM::T6::CivilianPeople
