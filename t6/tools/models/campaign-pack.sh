#!/bin/bash
# Writes the campaign's named people (CampaignPeople.hpp's table) to T6iris-campaign-models.bin, which goes next to the
# game's .exe (t6mpv43.exe): their full bodies on the multiplayer skeleton, the campaign's face rig kept in the skeleton.
#
#   ./campaign-pack.sh out.bin /path/to/the/game/zone/all
#
# (the zones: faction_cd_mp.ff, which has the donor skeleton, and the mission zones angola, angola_2, karma_2, panama,
# panama_3, nicaragua, blackout, la_1, pakistan and monsoon; WORK=<folder> as for build.sh)
# The images are left to T6iris, which reads them from the game's archives (sp.ipak and the rest) as the film plays.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
out="${1:?usage: campaign-pack.sh out.bin zone-folder}"
Z="${2:?usage: campaign-pack.sh out.bin zone-folder}"
exec "$here/build.sh" "$out" "$Z/faction_cd_mp.ff" c_mul_mp_cordis_smg_fb \
    "$Z/angola.ff" "" --whole-heads --face-weights c_afr_savimbi_fb c_usa_angola_hudson_fb c_usa_angola_woods_fb \
    --zone "$Z/angola_2.ff" c_usa_angola_hudson_wet_fb \
    --zone "$Z/karma_2.ff" c_mul_defalco_karma_cin_fb c_usa_unioninsp_harper_cin_fb c_usa_unioninsp_harper_scar_cin_fb \
        c_usa_unioninsp_salazar_cin_fb \
    --zone "$Z/panama_3.ff" c_mul_menendez_drugged_fb c_usa_masonjr_child_fb \
    --zone "$Z/nicaragua.ff" c_mul_menendez_young_scar_fb c_mul_menendez_young_scar_flipped_fb \
        c_mul_menendez_young_scar_rage_fb c_usa_nicaragua_hudson_fb c_usa_nicaragua_woods_fb \
    --zone "$Z/blackout.ff" c_usa_cc_briggs_fb c_usa_cia_combat_salazar_fb \
    --zone "$Z/la_1.ff" c_usa_cia_combat_masonjr_fb c_usa_gov_treassec_cin_fb \
    --zone "$Z/panama.ff" c_usa_milcas_mcknight_fb c_usa_milcas_woods_fb c_usa_milcas_mason_fb c_usa_seal80s_mason_fb \
    --zone "$Z/pakistan.ff" c_usa_cia_combat_salazar_wt_fb \
    --zone "$Z/monsoon.ff" c_usa_seal6_assault_haper_wt_fb c_usa_seal6_assault_salazar_wt_fb
