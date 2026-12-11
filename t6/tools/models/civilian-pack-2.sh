#!/bin/bash
# Writes the rest of the campaign's civilians (CivilianPeople.hpp's table, those of its second half) to
# T6iris-civilian-models-2.bin, which goes in Plugins\T6iris\packs beside T6iris-civilian-models.bin (civilian-pack.sh's):
# Karma's club men (eight styles of dress, three of each), the club's other women (short dresses, bra and pants, skirt and
# pants) and its light crowd, the hotel's staff (bouncers, hotel workers, receptionists, bag handlers, a demolition
# worker and the IT manager) and the VTOL pilots, Monsoon's scientists and Isaac, Nicaragua's coke workers (men)
# and Josefina; each one body with the head (and the clothes) the game puts on it joined on, all on the multiplayer skeleton.
#
#   ./civilian-pack-2.sh out.bin /path/to/the/game/zone/all
#
# (the zones: faction_cd_mp.ff, which has the donor skeleton, and the gump zones karma_gump_club, karma_gump_checkin,
# karma_gump_construction, monsoon_gump_interior, nicaragua_gump_bunker and nicaragua_gump_josefina, where these
# people's models are, and karma, karma_2, monsoon and nicaragua, the missions' own zones, which define the materials the
# gump zones' models only name (--refs); WORK=<folder> as for build.sh)
# A model written "body+head=name" is the body with those joined on, named name (see t6xmodelpack.cpp); with
# --face-weights a joined head keeps its face's bones, so the face moves with the game's face animations. The game
# puts a civilian together in its character scripts (character/c_mul_civ_club_male_ls_h1.gsc, and the xmodelalias lists
# they pick a body and a head from, at random): the table here is a few of each character's looks. The children
# (c_mul_civ_haitian_*) are left out, and the club men's jacket and dress shirt (c_mul_civ_club_male_jacket_dressshirt_*)
# whose heads are in another zone than their bodies, and the go-go dancer (c_mul_jinan_gogo_*): the campaign draws her as
# a hologram, her materials have the default white texture and nothing else, and she came out a white figure.
# The images are left to T6iris, which reads them from the game's archives (sp.ipak and the rest) as the film plays.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
out="${1:?usage: civilian-pack-2.sh out.bin zone-folder}"
Z="${2:?usage: civilian-pack-2.sh out.bin zone-folder}"
exec bash "$here/build.sh" "$out" "$Z/faction_cd_mp.ff" c_mul_mp_cordis_smg_fb \
    "$Z/karma_gump_club.ff" "" --refs "$Z/karma.ff,$Z/karma_2.ff,$Z/monsoon.ff,$Z/nicaragua.ff" --whole-heads --face-weights \
        c_mul_civ_club_male_tshirt_1+c_mul_civ_club_male_head1=c_mul_civ_club_male_tshirt_1_h1_fb \
        c_mul_civ_club_male_tshirt_3+c_mul_civ_club_male_head5=c_mul_civ_club_male_tshirt_3_h5_fb \
        c_mul_civ_club_male_tshirt_5+c_mul_civ_club_male_head7=c_mul_civ_club_male_tshirt_5_h7_fb \
        c_mul_civ_club_male_jacket_tshirt_1+c_mul_civ_club_male_head8=c_mul_civ_club_male_jacket_tshirt_1_h8_fb \
        c_mul_civ_club_male_jacket_tshirt_4+c_mul_civ_club_male_head9=c_mul_civ_club_male_jacket_tshirt_4_h9_fb \
        c_mul_civ_club_male_jacket_tshirt_5+c_mul_civ_club_male_head10=c_mul_civ_club_male_jacket_tshirt_5_h10_fb \
        c_mul_civ_club_male_jacket_rolled_tshirt_1+c_mul_civ_club_male_head1=c_mul_civ_club_male_jacket_rolled_tshirt_1_h1_fb \
        c_mul_civ_club_male_jacket_rolled_tshirt_2+c_mul_civ_club_male_head5=c_mul_civ_club_male_jacket_rolled_tshirt_2_h5_fb \
        c_mul_civ_club_male_jacket_rolled_tshirt_3+c_mul_civ_club_male_head7=c_mul_civ_club_male_jacket_rolled_tshirt_3_h7_fb \
        c_mul_civ_club_male_longsleeve_1+c_mul_civ_club_male_head8=c_mul_civ_club_male_longsleeve_1_h8_fb \
        c_mul_civ_club_male_longsleeve_2+c_mul_civ_club_male_head9=c_mul_civ_club_male_longsleeve_2_h9_fb \
        c_mul_civ_club_male_longsleeve_3+c_mul_civ_club_male_head10=c_mul_civ_club_male_longsleeve_3_h10_fb \
        c_mul_civ_club_male_longsleeve_vest_2+c_mul_civ_club_male_head1=c_mul_civ_club_male_longsleeve_vest_2_h1_fb \
        c_mul_civ_club_male_longsleeve_vest_4+c_mul_civ_club_male_head5=c_mul_civ_club_male_longsleeve_vest_4_h5_fb \
        c_mul_civ_club_male_longsleeve_vest_5+c_mul_civ_club_male_head7=c_mul_civ_club_male_longsleeve_vest_5_h7_fb \
        c_mul_civ_club_male_midsleeve_1+c_mul_civ_club_male_head8=c_mul_civ_club_male_midsleeve_1_h8_fb \
        c_mul_civ_club_male_midsleeve_3+c_mul_civ_club_male_head9=c_mul_civ_club_male_midsleeve_3_h9_fb \
        c_mul_civ_club_male_midsleeve_4+c_mul_civ_club_male_head10=c_mul_civ_club_male_midsleeve_4_h10_fb \
        c_mul_civ_club_male_midsleeve_vest_1+c_mul_civ_club_male_head1=c_mul_civ_club_male_midsleeve_vest_1_h1_fb \
        c_mul_civ_club_male_midsleeve_vest_2+c_mul_civ_club_male_head5=c_mul_civ_club_male_midsleeve_vest_2_h5_fb \
        c_mul_civ_club_male_midsleeve_vest_5+c_mul_civ_club_male_head7=c_mul_civ_club_male_midsleeve_vest_5_h7_fb \
        c_mul_civ_club_male_rolled_dressshirt_vest_1+c_mul_civ_club_male_head8=c_mul_civ_club_male_rolled_dressshirt_vest_1_h8_fb \
        c_mul_civ_club_male_rolled_dressshirt_vest_3+c_mul_civ_club_male_head9=c_mul_civ_club_male_rolled_dressshirt_vest_3_h9_fb \
        c_mul_civ_club_male_rolled_dressshirt_vest_5+c_mul_civ_club_male_head10=c_mul_civ_club_male_rolled_dressshirt_vest_5_h10_fb \
        c_mul_civ_club_short_dress1_1+c_mul_civ_club_female_head1=c_mul_civ_club_short_dress1_1_h1_fb \
        c_mul_civ_club_short_dress1_3+c_mul_civ_club_female_head2=c_mul_civ_club_short_dress1_3_h2_fb \
        c_mul_civ_club_short_dress2_1+c_mul_civ_club_female_head3=c_mul_civ_club_short_dress2_1_h3_fb \
        c_mul_civ_club_short_dress2_5+c_mul_civ_club_female_head4=c_mul_civ_club_short_dress2_5_h4_fb \
        c_mul_civ_club_short_dress3_2+c_mul_civ_club_female_head5=c_mul_civ_club_short_dress3_2_h5_fb \
        c_mul_civ_club_short_dress3_4+c_mul_civ_club_female_head1=c_mul_civ_club_short_dress3_4_h1_fb \
        c_mul_civ_club_short_dress4_2+c_mul_civ_club_female_head2=c_mul_civ_club_short_dress4_2_h2_fb \
        c_mul_civ_club_short_dress4_5+c_mul_civ_club_female_head3=c_mul_civ_club_short_dress4_5_h3_fb \
        c_mul_civ_club_bra_pants_1+c_mul_civ_club_female_head4=c_mul_civ_club_bra_pants_1_h4_fb \
        c_mul_civ_club_bra_pants_3+c_mul_civ_club_female_head5=c_mul_civ_club_bra_pants_3_h5_fb \
        c_mul_civ_club_bra_pants_5+c_mul_civ_club_female_head1=c_mul_civ_club_bra_pants_5_h1_fb \
        c_mul_civ_club_skirt_pants_1+c_mul_civ_club_female_head2=c_mul_civ_club_skirt_pants_1_h2_fb \
        c_mul_civ_club_skirt_pants_3+c_mul_civ_club_female_head3=c_mul_civ_club_skirt_pants_3_h3_fb \
        c_mul_civ_club_skirt_pants_5+c_mul_civ_club_female_head4=c_mul_civ_club_skirt_pants_5_h4_fb \
        c_mul_civ_club_female_light1_1+c_mul_civ_club_female_light_head1=c_mul_civ_club_female_light1_1_h1_fb \
        c_mul_civ_club_female_light2_2+c_mul_civ_club_female_light_head2=c_mul_civ_club_female_light2_2_h2_fb \
        c_mul_civ_club_female_light3_1+c_mul_civ_club_female_light_head4=c_mul_civ_club_female_light3_1_h4_fb \
        c_mul_civ_club_female_light6_1+c_mul_civ_club_female_light_head5=c_mul_civ_club_female_light6_1_h5_fb \
        c_mul_civ_club_female_light7_1+c_mul_civ_club_female_light_head1=c_mul_civ_club_female_light7_1_h1_fb \
        c_mul_civ_club_female_light10_1+c_mul_civ_club_female_light_head2=c_mul_civ_club_female_light10_1_h2_fb \
        c_mul_civ_club_male_light1_1+c_mul_civ_club_male_light_head1=c_mul_civ_club_male_light1_1_h1_fb \
        c_mul_civ_club_male_light4_1+c_mul_civ_club_male_light_head2=c_mul_civ_club_male_light4_1_h2_fb \
        c_mul_civ_club_male_light7_1+c_mul_civ_club_male_light_head3=c_mul_civ_club_male_light7_1_h3_fb \
        c_mul_civ_club_male_light8_2+c_mul_civ_club_male_light_head4=c_mul_civ_club_male_light8_2_h4_fb \
        c_mul_civ_club_male_light9_1+c_mul_civ_club_male_light_head5=c_mul_civ_club_male_light9_1_h5_fb \
        c_mul_civ_club_male_light10_1+c_mul_civ_club_male_light_head1=c_mul_civ_club_male_light10_1_h1_fb \
        c_mul_civ_club_male_light12_1+c_mul_civ_club_male_light_head2=c_mul_civ_club_male_light12_1_h2_fb \
        c_mul_jinan_bouncer_body+c_mul_jinan_bouncer_head1=c_mul_jinan_bouncer_body_h1_fb \
        c_mul_jinan_bouncer_body+c_mul_jinan_bouncer_head2=c_mul_jinan_bouncer_body_h2_fb \
        c_mul_al_jinan_bellhop_body+c_mul_jinan_genworker_head2=c_mul_al_jinan_bellhop_body_h2_fb \
        c_mul_al_jinan_bellhop_body+c_mul_jinan_genworker_head3=c_mul_al_jinan_bellhop_body_h3_fb \
        c_mul_al_jinan_bellhop_body+c_mul_jinan_genworker_head5=c_mul_al_jinan_bellhop_body_h5_fb \
    --zone "$Z/karma_gump_checkin.ff" \
        c_mul_al_jinan_receptionist_body+c_mul_civ_club_female_head1=c_mul_al_jinan_receptionist_body_h1_fb \
        c_mul_al_jinan_receptionist_body+c_mul_civ_club_female_head2=c_mul_al_jinan_receptionist_body_h2_fb \
        c_mul_jinan_baghandler_body+c_mul_jinan_baghandler_head2=c_mul_jinan_baghandler_body_h2_fb \
        c_mul_jinan_baghandler_body+c_mul_jinan_baghandler_head3=c_mul_jinan_baghandler_body_h3_fb \
        c_mul_jinan_baghandler_body+c_mul_jinan_baghandler_head5=c_mul_jinan_baghandler_body_h5_fb \
        c_mul_vtol_pilot_body+c_mul_vtol_pilot_head1=c_mul_vtol_pilot_body_h1_fb \
        c_mul_vtol_pilot_body_blk+c_mul_vtol_pilot_head2=c_mul_vtol_pilot_body_blk_h2_fb \
        c_mul_jinan_demoworker_bscatter_off_fb \
    --zone "$Z/karma_gump_construction.ff" \
        c_mul_jinan_it_highres_fb \
    --zone "$Z/monsoon_gump_interior.ff" \
        c_mul_scientists_shirt1_1_blk+c_mul_scientists_head1=c_mul_scientists_shirt1_1_blk_h1_fb \
        c_mul_scientists_shirt2_1+c_mul_scientists_head2=c_mul_scientists_shirt2_1_h2_fb \
        c_mul_scientists_shirt1_1_asn+c_mul_scientists_head3=c_mul_scientists_shirt1_1_asn_h3_fb \
        c_mul_scientists_shirt2_1_asn+c_mul_scientists_head4=c_mul_scientists_shirt2_1_asn_h4_fb \
        c_mul_scientists_jacket1+c_mul_scientists_issac_head_cin=c_mul_scientists_jacket1_hcin_fb \
    --zone "$Z/nicaragua_gump_bunker.ff" \
        c_mul_civ_cwrkr_male_body1_1+c_mul_civ_cwrkr_male_head1=c_mul_civ_cwrkr_male_body1_1_h1_fb \
        c_mul_civ_cwrkr_male_body1_3+c_mul_civ_cwrkr_male_head2=c_mul_civ_cwrkr_male_body1_3_h2_fb \
        c_mul_civ_cwrkr_male_body2_1+c_mul_civ_cwrkr_male_head3=c_mul_civ_cwrkr_male_body2_1_h3_fb \
        c_mul_civ_cwrkr_male_body2_3+c_mul_civ_cwrkr_male_head1=c_mul_civ_cwrkr_male_body2_3_h1_fb \
        c_mul_civ_cwrkr_male_body3_1+c_mul_civ_cwrkr_male_head2=c_mul_civ_cwrkr_male_body3_1_h2_fb \
        c_mul_civ_cwrkr_male_body3_3+c_mul_civ_cwrkr_male_head3=c_mul_civ_cwrkr_male_body3_3_h3_fb \
    --zone "$Z/nicaragua_gump_josefina.ff" \
        c_mul_josefina_scrd_fb
