#!/bin/bash
# Writes the campaign's civilians (CivilianPeople.hpp's table) to T6iris-civilian-models.bin, which goes in
# Plugins\T6iris\packs (or next to the game's .exe, t6mpv43.exe): the people the missions' crowds are made of (Panama's and
# Pakistan's villagers and townspeople, Nicaragua's coke workers, Karma's club women and VIP guests, the Red Cross), each
# one body with the head (and the clothes, or the legs) the game puts on it joined on, all on the multiplayer skeleton.
#
#   ./civilian-pack.sh out.bin /path/to/the/game/zone/all
#
# (the zones: faction_cd_mp.ff, which has the donor skeleton, and the mission zones panama, panama_2, nicaragua, pakistan
# and karma_2; WORK=<folder> as for build.sh)
# A model written "body+head+clothes=name" is the body with those joined on, named name (see t6xmodelpack.cpp); with
# --face-weights a joined head keeps its face's bones, so the face moves with the game's face animations. The game
# puts a civilian together in its character scripts (character/c_pan_civ_male_1.gsc and the xmodelalias lists they
# pick a body and a head from, at random): the table here is a few of each character's looks, each head with a body.
# The images are left to T6iris, which reads them from the game's archives (sp.ipak and the rest) as the film plays.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
out="${1:?usage: civilian-pack.sh out.bin zone-folder}"
Z="${2:?usage: civilian-pack.sh out.bin zone-folder}"
exec bash "$here/build.sh" "$out" "$Z/faction_cd_mp.ff" c_mul_mp_cordis_smg_fb \
    "$Z/panama.ff" "" --whole-heads --face-weights \
        c_pan_civ_male_body1_1+c_pan_civ_male_head1=c_pan_civ_male_body1_1_h1_fb \
        c_pan_civ_male_body1_2+c_pan_civ_male_head2=c_pan_civ_male_body1_2_h2_fb \
        c_pan_civ_male_body1_3+c_pan_civ_male_head3=c_pan_civ_male_body1_3_h3_fb \
        c_pan_civ_male_body2_1+c_pan_civ_male_head2=c_pan_civ_male_body2_1_h2_fb \
        c_pan_civ_male_body2_2+c_pan_civ_male_head3=c_pan_civ_male_body2_2_h3_fb \
        c_pan_civ_male_body2_3+c_pan_civ_male_head1=c_pan_civ_male_body2_3_h1_fb \
        c_pan_civ_male_body3_1+c_pan_civ_male_head3=c_pan_civ_male_body3_1_h3_fb \
        c_pan_civ_male_body3_2+c_pan_civ_male_head1=c_pan_civ_male_body3_2_h1_fb \
        c_pan_civ_male_body3_3+c_pan_civ_male_head2=c_pan_civ_male_body3_3_h2_fb \
        c_pan_civ_female_body1_1+c_pan_civ_female_head1=c_pan_civ_female_body1_1_h1_fb \
        c_pan_civ_female_body1_2+c_pan_civ_female_head2=c_pan_civ_female_body1_2_h2_fb \
        c_pan_civ_female_body1_3+c_pan_civ_female_head1=c_pan_civ_female_body1_3_h1_fb \
        c_pan_civ_female_body2_1+c_pan_civ_female_head2=c_pan_civ_female_body2_1_h2_fb \
        c_pan_civ_female_body2_2+c_pan_civ_female_head1=c_pan_civ_female_body2_2_h1_fb \
        c_pan_civ_female_body2_3+c_pan_civ_female_head2=c_pan_civ_female_body2_3_h2_fb \
    --zone "$Z/panama_2.ff" \
        c_mul_redcross_doctor_body+c_mul_redcross_doctor_head1=c_mul_redcross_doctor_body_h1_fb \
        c_mul_redcross_doctor_body_blk+c_mul_redcross_doctor_head2=c_mul_redcross_doctor_body_blk_h2_fb \
        c_mul_redcross_nurse_body+c_mul_redcross_nurse_head1=c_mul_redcross_nurse_body_h1_fb \
    --zone "$Z/nicaragua.ff" \
        c_mul_civ_cwrkr_female_body1_1+c_mul_civ_cwrkr_female_head1=c_mul_civ_cwrkr_female_body1_1_h1_fb \
        c_mul_civ_cwrkr_female_body1_2+c_mul_civ_cwrkr_female_head1=c_mul_civ_cwrkr_female_body1_2_h1_fb \
        c_mul_civ_cwrkr_female_body1_3+c_mul_civ_cwrkr_female_head1=c_mul_civ_cwrkr_female_body1_3_h1_fb \
        c_mul_civ_cwrkr_female_body2_1+c_mul_civ_cwrkr_female_head1=c_mul_civ_cwrkr_female_body2_1_h1_fb \
        c_mul_civ_cwrkr_female_body2_2+c_mul_civ_cwrkr_female_head1=c_mul_civ_cwrkr_female_body2_2_h1_fb \
        c_mul_civ_cwrkr_female_body2_3+c_mul_civ_cwrkr_female_head1=c_mul_civ_cwrkr_female_body2_3_h1_fb \
    --zone "$Z/pakistan.ff" \
        c_pak_civ_male_body1_1+c_pak_civ_male_head1=c_pak_civ_male_body1_1_h1_fb \
        c_pak_civ_male_body1_2+c_pak_civ_male_head2=c_pak_civ_male_body1_2_h2_fb \
        c_pak_civ_male_body1_3+c_pak_civ_male_head3=c_pak_civ_male_body1_3_h3_fb \
        c_pak_civ_male_body2_1+c_pak_civ_male_head2=c_pak_civ_male_body2_1_h2_fb \
        c_pak_civ_male_body2_2+c_pak_civ_male_head3=c_pak_civ_male_body2_2_h3_fb \
        c_pak_civ_male_body2_3+c_pak_civ_male_head1=c_pak_civ_male_body2_3_h1_fb \
    --zone "$Z/karma_2.ff" \
        c_mul_civ_club_long_dress1_1+c_mul_civ_club_female_head1=c_mul_civ_club_long_dress1_1_h1_fb \
        c_mul_civ_club_long_dress1_2+c_mul_civ_club_female_head2=c_mul_civ_club_long_dress1_2_h2_fb \
        c_mul_civ_club_long_dress1_3+c_mul_civ_club_female_head3=c_mul_civ_club_long_dress1_3_h3_fb \
        c_mul_civ_club_long_dress2_1+c_mul_civ_club_female_head4=c_mul_civ_club_long_dress2_1_h4_fb \
        c_mul_civ_club_long_dress2_4+c_mul_civ_club_female_head5=c_mul_civ_club_long_dress2_4_h5_fb \
        c_mul_civ_club_long_dress2_5+c_mul_civ_club_female_head1=c_mul_civ_club_long_dress2_5_h1_fb \
        c_mul_civ_club_long_dress3_2+c_mul_civ_club_female_head2=c_mul_civ_club_long_dress3_2_h2_fb \
        c_mul_civ_club_long_dress3_3+c_mul_civ_club_female_head3=c_mul_civ_club_long_dress3_3_h3_fb \
        c_mul_civ_club_long_dress3_4+c_mul_civ_club_female_head4=c_mul_civ_club_long_dress3_4_h4_fb \
        c_mul_civ_club_long_dress4_1+c_mul_civ_club_female_head5=c_mul_civ_club_long_dress4_1_h5_fb \
        c_mul_civ_club_long_dress4_2+c_mul_civ_club_female_head1=c_mul_civ_club_long_dress4_2_h1_fb \
        c_mul_civ_club_long_dress4_5+c_mul_civ_club_female_head2=c_mul_civ_club_long_dress4_5_h2_fb \
        c_mul_civ_rich_female_body1_1+c_mul_civ_rich_female_clothes1_1+c_mul_civ_rich_female_head1=c_mul_civ_rich_female_body1_1_c1_h1_fb \
        c_mul_civ_rich_female_body1_1+c_mul_civ_rich_female_clothes1_2+c_mul_civ_rich_female_head1=c_mul_civ_rich_female_body1_1_c2_h1_fb \
        c_mul_civ_rich_female_body1_2+c_mul_civ_rich_female_clothes1_3+c_mul_civ_rich_female_head2=c_mul_civ_rich_female_body1_2_c3_h2_fb \
        c_mul_civ_rich_female_body1_2+c_mul_civ_rich_female_clothes1_4+c_mul_civ_rich_female_head2=c_mul_civ_rich_female_body1_2_c4_h2_fb \
        c_mul_civ_rich_female_body1_3+c_mul_civ_rich_female_clothes1_5+c_mul_civ_rich_female_head3=c_mul_civ_rich_female_body1_3_c5_h3_fb \
        c_mul_civ_rich_female_body1_3+c_mul_civ_rich_female_clothes1_6+c_mul_civ_rich_female_head3=c_mul_civ_rich_female_body1_3_c6_h3_fb \
        c_mul_civ_rich_female_body1_4+c_mul_civ_rich_female_clothes1_7+c_mul_civ_rich_female_head4=c_mul_civ_rich_female_body1_4_c7_h4_fb \
        c_mul_civ_rich_female_body1_4+c_mul_civ_rich_female_clothes1_8+c_mul_civ_rich_female_head4=c_mul_civ_rich_female_body1_4_c8_h4_fb \
        c_mul_civ_rich_female_body1_5+c_mul_civ_rich_female_clothes1_9+c_mul_civ_rich_female_head5=c_mul_civ_rich_female_body1_5_c9_h5_fb \
        c_mul_civ_rich_female_body1_5+c_mul_civ_rich_female_clothes1_1+c_mul_civ_rich_female_head5=c_mul_civ_rich_female_body1_5_c1_h5_fb \
        c_mul_civ_rich_male_upper1_1+c_mul_civ_rich_male_lower1_1+c_mul_civ_club_male_head1=c_mul_civ_rich_male_upper1_1_l1_h1_fb \
        c_mul_civ_rich_male_upper1_3+c_mul_civ_rich_male_lower1_2+c_mul_civ_club_male_head7=c_mul_civ_rich_male_upper1_3_l2_h7_fb \
        c_mul_civ_rich_male_upper2_2+c_mul_civ_rich_male_lower1_2+c_mul_civ_club_male_head1=c_mul_civ_rich_male_upper2_2_l2_h1_fb \
        c_mul_civ_rich_male_upper2_4+c_mul_civ_rich_male_lower1_3+c_mul_civ_club_male_head7=c_mul_civ_rich_male_upper2_4_l3_h7_fb \
        c_mul_civ_rich_male_asn_upper1_3+c_mul_civ_rich_male_lower1_3+c_mul_civ_club_male_head5=c_mul_civ_rich_male_asn_upper1_3_l3_h5_fb \
        c_mul_civ_rich_male_asn_upper1_5+c_mul_civ_rich_male_lower1_4+c_mul_civ_club_male_head5=c_mul_civ_rich_male_asn_upper1_5_l4_h5_fb \
        c_mul_civ_rich_male_asn_upper2_4+c_mul_civ_rich_male_lower1_4+c_mul_civ_club_male_head5=c_mul_civ_rich_male_asn_upper2_4_l4_h5_fb \
        c_mul_civ_rich_male_asn_upper2_1+c_mul_civ_rich_male_lower1_5+c_mul_civ_club_male_head5=c_mul_civ_rich_male_asn_upper2_1_l5_h5_fb \
        c_mul_civ_rich_male_blk_upper1_5+c_mul_civ_rich_male_lower1_5+c_mul_civ_club_male_head6=c_mul_civ_rich_male_blk_upper1_5_l5_h6_fb \
        c_mul_civ_rich_male_blk_upper1_2+c_mul_civ_rich_male_lower1_1+c_mul_civ_club_male_head6=c_mul_civ_rich_male_blk_upper1_2_l1_h6_fb \
        c_mul_civ_rich_male_blk_upper2_1+c_mul_civ_rich_male_lower1_1+c_mul_civ_club_male_head6=c_mul_civ_rich_male_blk_upper2_1_l1_h6_fb \
        c_mul_civ_rich_male_blk_upper2_3+c_mul_civ_rich_male_lower1_2+c_mul_civ_club_male_head6=c_mul_civ_rich_male_blk_upper2_3_l2_h6_fb
