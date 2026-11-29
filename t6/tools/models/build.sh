#!/bin/bash
# Builds t6xmodelpack against OpenAssetTools on Linux (x64) and writes a character of BO2's zones to a model pack
# (T6iris-campaign-models.bin, next to t6mp.exe), on the multiplayer skeleton of the donor model:
#
#   ./build.sh out.bin /path/zone/all/faction_cd_mp.ff c_mul_mp_cordis_smg_fb /path/zone/all/nicaragua.ff "" \
#              c_usa_nicaragua_woods_fb
#
# (the animations' build.sh next to this one makes OpenAssetTools: WORK=<its folder> reuses that build)
# (images: the ipak list is where their pixels are read from, as sp.ipak; "" leaves them to T6iris, which reads sp.ipak itself)
set -e
here="$(cd "$(dirname "$0")" && pwd)"
work="${WORK:-$here/../animations/build}"
O="$work/OpenAssetTools"
L="$O/build/lib/Release_x64"
if [ ! -f "$L/libZoneLoading.a" ]; then
    echo "OpenAssetTools isn't built in $work: run ../animations/build.sh first" >&2
    exit 1
fi
g++ -std=c++23 -O2 -w -DARCH_x64 -I"$O/src/Common" -I"$O/src/ZoneCommon" -I"$O/src/ZoneLoading" -I"$O/src/Utils" \
    -I"$O/src/Cryptography" -I"$O/build/src/ZoneCode" -I"$O/thirdparty/zlib" "$here/t6xmodelpack.cpp" \
    -o "$work/t6xmodelpack" -L"$L" -lZoneLoading -lZoneCommon -lCryptography -lCommon -lUtils -lXMemCompress -llzx \
    -lminilzo -lsalsa20 -llibtomcrypt -llibtommath -lzlib -lpthread
"$work/t6xmodelpack" "$@"
