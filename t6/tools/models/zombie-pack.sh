#!/bin/bash
# Writes the zombies' people (ZombiePeople.hpp's table) to T6iris-zombie-models.bin, which goes in Plugins\T6iris\packs
# (or next to the game's .exe, t6mpv43.exe): the playable survivors of each zombies map, and its zombies with their heads
# and hats (which the game holds on their bodies as models of their own) joined on, all on the multiplayer skeleton.
#
#   ./zombie-pack.sh out.bin /path/to/the/game/zone/all
#
# (the zones: faction_cd_mp.ff, which has the donor skeleton, and so_zclassic_zm_transit, zm_transit_dr, zm_nuked,
# zm_highrise, so_zclassic_zm_prison, zm_prison, so_zclassic_zm_buried and zm_tomb; WORK=<folder> as for build.sh)
# A model written "body+head+hat=name" is the body with those joined on, named name (see t6xmodelpack.cpp). Mob of the
# Dead's and Origins' survivors have the campaign's face rig, so they are built with its flags.
# The images are left to T6iris, which reads them from the game's archives (zm.ipak and the rest) as the film plays.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
out="${1:?usage: zombie-pack.sh out.bin zone-folder}"
Z="${2:?usage: zombie-pack.sh out.bin zone-folder}"
exec bash "$here/build.sh" "$out" "$Z/faction_cd_mp.ff" c_mul_mp_cordis_smg_fb \
    "$Z/so_zclassic_zm_transit.ff" "" \
        c_zom_player_oldman_fb c_zom_player_engineer_fb c_zom_player_reporter_fb c_zom_player_farmgirl_fb \
        c_zom_zombie1_body01+c_zom_zombie_head_a=c_zom_zombie1_body01_h1_fb \
        c_zom_zombie1_body02+c_zom_zombie_head_k=c_zom_zombie1_body02_h2_fb \
        c_zom_zombie2_body01+c_zom_zombie_head_l=c_zom_zombie2_body01_h3_fb \
        c_zom_zombie2_body02+c_zom_zombie_head_n=c_zom_zombie2_body02_h4_fb \
        c_zom_zombie2_body03+c_zom_zombie_head_a=c_zom_zombie2_body03_h1_fb \
        c_zom_zombie3_body01+c_zom_zombie_head_k=c_zom_zombie3_body01_h2_fb \
        c_zom_zombie3_body02+c_zom_zombie_head_l=c_zom_zombie3_body02_h3_fb \
        c_zom_zombie3_body03+c_zom_zombie_head_n=c_zom_zombie3_body03_h4_fb \
        c_zom_zombie3_body04+c_zom_zombie_head_a=c_zom_zombie3_body04_h1_fb \
        c_zom_zombie3_body05+c_zom_zombie_head_k=c_zom_zombie3_body05_h2_fb \
    --zone "$Z/zm_transit_dr.ff" \
        c_zom_player_cdc_dlc1_fb c_zom_player_cia_dlc1_fb c_zom_player_zombie_fb \
    --zone "$Z/zm_nuked.ff" \
        c_zom_player_cdc_fb c_zom_player_cia_fb \
        c_zom_dlc0_zom_haz_body1+c_zom_dlc0_zom_haz_head_mask=c_zom_dlc0_zom_haz_body1_h1_fb \
        c_zom_dlc0_zom_haz_body2+c_zom_dlc0_zom_haz_head_mask=c_zom_dlc0_zom_haz_body2_h1_fb \
        c_zom_dlc0_zom_sol_body1+c_zom_dlc0_zom_head1=c_zom_dlc0_zom_sol_body1_h1_fb \
        c_zom_dlc0_zom_sol_body1+c_zom_dlc0_zom_head3=c_zom_dlc0_zom_sol_body1_h3_fb \
        c_zom_dlc0_zom_solciv_body1+c_zom_dlc0_zom_head2=c_zom_dlc0_zom_solciv_body1_h2_fb \
        c_zom_dlc0_zom_solciv_body1+c_zom_dlc0_zom_head4=c_zom_dlc0_zom_solciv_body1_h4_fb \
    --zone "$Z/zm_highrise.ff" \
        c_zom_player_oldman_dlc1_fb c_zom_player_engineer_dlc1_fb c_zom_player_reporter_dlc1_fb \
        c_zom_player_farmgirl_dlc1_fb \
        c_zom_zombie_civ_shorts_body+c_zom_zombie_chinese_head1=c_zom_zombie_civ_shorts_body_h1_fb \
        c_zom_zombie_civ_shorts_body2+c_zom_zombie_chinese_head2=c_zom_zombie_civ_shorts_body2_h2_fb \
        c_zom_zombie_civ_shorts_body3+c_zom_zombie_chinese_head3=c_zom_zombie_civ_shorts_body3_h3_fb \
        c_zom_zombie_civ_shorts_body4+c_zom_zombie_chinese_head4=c_zom_zombie_civ_shorts_body4_h4_fb \
        c_zom_zombie_civ_shorts_body5+c_zom_zombie_chinese_head1=c_zom_zombie_civ_shorts_body5_h1_fb \
        c_zom_zombie_civ_shorts_body6+c_zom_zombie_chinese_head2=c_zom_zombie_civ_shorts_body6_h2_fb \
        c_zom_zombie_scientist_body+c_zom_zombie_chinese_head3=c_zom_zombie_scientist_body_h3_fb \
        c_zom_zombie_soldier_body+c_zom_zombie_chinese_head3_helmet=c_zom_zombie_soldier_body_h5_fb \
    --zone "$Z/so_zclassic_zm_prison.ff" \
        --whole-heads --face-weights c_zom_player_oleary_fb c_zom_player_deluca_fb c_zom_player_handsome_fb \
        c_zom_player_arlington_fb --no-whole-heads --no-face-weights \
    --zone "$Z/zm_prison.ff" \
        c_zom_guard_body+c_zom_zombie_mask_head+c_zom_guard_hat=c_zom_guard_body_h1t1_fb \
        c_zom_guard_body+c_zom_zombie_slackjaw_head+c_zom_guard_hat=c_zom_guard_body_h2t1_fb \
        c_zom_inmate_body1+c_zom_zombie_barbwire_head=c_zom_inmate_body1_h3_fb \
        c_zom_inmate_body1+c_zom_zombie_hellcatraz_head=c_zom_inmate_body1_h4_fb \
        c_zom_inmate_body2+c_zom_zombie_slackjaw_head=c_zom_inmate_body2_h2_fb \
        c_zom_inmate_body2+c_zom_zombie_mask_head=c_zom_inmate_body2_h1_fb \
    --zone "$Z/so_zclassic_zm_buried.ff" \
        c_zom_player_reporter_dam_fb \
        c_zom_zombie_buried_civilian_body1+c_zom_zombie_buried_male_head1+c_zom_zombie_buried_civilian_hats1=c_zom_zombie_buried_civilian_body1_h1t1_fb \
        c_zom_zombie_buried_civilian_body2+c_zom_zombie_buried_male_head2+c_zom_zombie_buried_civilian_hats2=c_zom_zombie_buried_civilian_body2_h2t2_fb \
        c_zom_zombie_buried_civilian_body3+c_zom_zombie_buried_male_head3+c_zom_zombie_buried_civilian_hats3=c_zom_zombie_buried_civilian_body3_h3t3_fb \
        c_zom_zombie_buried_civilian_body4+c_zom_zombie_buried_male_head1+c_zom_zombie_buried_civilian_hats4=c_zom_zombie_buried_civilian_body4_h1t4_fb \
        c_zom_zombie_buried_civilian_body5+c_zom_zombie_buried_male_head2+c_zom_zombie_buried_male_hair3=c_zom_zombie_buried_civilian_body5_h2r3_fb \
        c_zom_zombie_buried_miner_body1+c_zom_zombie_buried_male_head1+c_zom_zombie_buried_miner_hats1=c_zom_zombie_buried_miner_body1_h1t1_fb \
        c_zom_zombie_buried_miner_body2+c_zom_zombie_buried_male_head2+c_zom_zombie_buried_miner_hats2=c_zom_zombie_buried_miner_body2_h2t2_fb \
        c_zom_zombie_buried_miner_body3+c_zom_zombie_buried_male_head3+c_zom_zombie_buried_male_hair1=c_zom_zombie_buried_miner_body3_h3r1_fb \
        c_zom_zombie_buried_sgirl_body1+c_zom_zombie_buried_sgirl_head1+c_zom_zombie_buried_sgirl_hair1=c_zom_zombie_buried_sgirl_body1_h1r1_fb \
        c_zom_zombie_buried_sgirl_body2+c_zom_zombie_buried_sgirl_head2+c_zom_zombie_buried_sgirl_hair2=c_zom_zombie_buried_sgirl_body2_h2r2_fb \
        c_zom_zombie_buried_sgirl_body3+c_zom_zombie_buried_sgirl_head1+c_zom_zombie_buried_sgirl_hair1_2=c_zom_zombie_buried_sgirl_body3_h1r3_fb \
    --zone "$Z/zm_tomb.ff" \
        c_zom_tomb_german_player_fb \
        c_zom_tomb_crusader_body_1a+c_zom_tomb_crusader_head1+c_zom_tomb_crusader_hat_1=c_zom_tomb_crusader_body_1a_h1t1_fb \
        c_zom_tomb_crusader_body_1c+c_zom_tomb_crusader_head2+c_zom_tomb_crusader_hat_1=c_zom_tomb_crusader_body_1c_h2t1_fb \
        c_zom_tomb_crusader_body_2b+c_zom_tomb_crusader_head1+c_zom_tomb_crusader_hat_2=c_zom_tomb_crusader_body_2b_h1t2_fb \
        c_zom_tomb_crusader_body_2c+c_zom_tomb_crusader_head2+c_zom_tomb_crusader_hat_2=c_zom_tomb_crusader_body_2c_h2t2_fb \
        c_zom_tomb_crusader_body_zc+c_zom_tomb_crusader_headz=c_zom_tomb_crusader_body_zc_hz_fb \
        c_zom_tomb_german_body_1a+c_zom_tomb_german_head1+c_zom_tomb_german_hat_1=c_zom_tomb_german_body_1a_h1t1_fb \
        c_zom_tomb_german_body_1b+c_zom_tomb_german_head2+c_zom_tomb_german_hat_2=c_zom_tomb_german_body_1b_h2t2_fb \
        c_zom_tomb_german_body_3c+c_zom_tomb_german_head3+c_zom_tomb_german_hat_3=c_zom_tomb_german_body_3c_h3t3_fb \
        --whole-heads --face-weights c_zom_tomb_dempsey_fb c_zom_tomb_nikolai_fb c_zom_tomb_richtofen_fb \
        c_zom_tomb_takeo_fb --no-whole-heads --no-face-weights
