#!/bin/bash
# Writes the Zombies' animations to T6iris-zombie-animations.bin, which goes in Plugins\T6iris\packs (or next to the game's
# .exe, t6mpv43.exe): the regular zombies' (walk, run, sprint, attack, crawl, climbing out of the ground, over a
# window, the boards, taunts, deaths) and the turned player's, from the Zombies maps' zones. Not the bosses' (Brutus,
# the Mechz, the Denizens, the Sloth, the ghosts, the Leapers, the Screechers, and the crawlers' held by the Sloth),
# whose skeletons are their own or whose scenes need them.
#
#   ./zombie-animations.sh out.bin /path/to/the/game/zone/all
#
# (the zones: so_zclassic_zm_transit, zm_transit, zm_transit_dr, zm_nuked, zm_highrise, zm_prison, so_zclassic_zm_buried
# and zm_tomb; WORK=<folder> as for build.sh) The animations keep the game's names: ai_zombie_walk_v1, pb_zombie_run_v1...
set -e
here="$(cd "$(dirname "$0")" && pwd)"
out="${1:?usage: zombie-animations.sh out.bin zone-folder}"
Z="${2:?usage: zombie-animations.sh out.bin zone-folder}"
OUT="$out" exec bash "$here/build.sh" \
    --only ai_zombie_,pb_zombie_ \
    --skip ai_zombie_sloth_,ai_zombie_mech_,ai_zombie_avogadro_,ai_zombie_ghost_,ai_zombie_cellbreaker_,ai_zombie_leaper_,ai_zombie_screecher_,ai_zombie_crawler_pickup_by_sloth,ai_zombie_crawler_putdown_by_sloth,ai_zombie_crawler_sloth \
    "$Z/so_zclassic_zm_transit.ff" "$Z/zm_transit.ff" "$Z/zm_transit_dr.ff" "$Z/zm_nuked.ff" "$Z/zm_highrise.ff" \
    "$Z/zm_prison.ff" "$Z/so_zclassic_zm_buried.ff" "$Z/zm_tomb.ff"
