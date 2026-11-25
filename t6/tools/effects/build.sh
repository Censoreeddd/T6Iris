#!/bin/bash
# Builds t6fxzone against OpenAssetTools on Linux (x64), and writes the multiplayer maps' own effects from BO2's
# zone/all to t6iris_fx.ff, which goes in the game's zone/all folder: T6iris loads it with each demo's map, and the
# effect browser shows them as "Other maps".
#
#   ./build.sh /path/to/bo2/zone/all
set -e
here="$(cd "$(dirname "$0")" && pwd)"
zones="${1:?the game\'s zone/all folder}"
work="${WORK:-$here/build}"
mkdir -p "$work"
cd "$work"
if [ ! -d OpenAssetTools ]; then
    git clone --depth 1 https://github.com/Laupetin/OpenAssetTools.git
    git -C OpenAssetTools submodule update --init --depth 1 thirdparty/libtomcrypt thirdparty/libtommath \
        thirdparty/zlib thirdparty/json thirdparty/lz4 thirdparty/stb thirdparty/catch2
    mkdir -p OpenAssetTools/thirdparty/eigen  # (only its model writing needs it)
fi
if [ ! -x premake/bin/release/premake5 ]; then
    git clone --depth 1 -b v5.0.0-beta8 https://github.com/premake/premake-core.git premake
    make -C premake -f Bootstrap.mak linux
fi
cd OpenAssetTools
../premake/bin/release/premake5 gmake
make -C build config=release_x64 ZoneWriting ZoneLoading ZoneCommon Common Utils Cryptography XMemCompress lzx \
    minilzo salsa20 libtomcrypt libtommath zlib -j"$(nproc)"
O="$PWD"
L="$O/build/lib/Release_x64"
g++ -std=c++23 -O2 -w -DARCH_x64 -DNDEBUG -D__STDC_LIB_EXT1__ -DHAS_NLOHMANN_JSON -DZLIB_CONST \
    -I"$O/build/premake" -I"$O/src/ZoneCommon" -I"$O/src/Utils" -I"$O/src/XMemCompress" -I"$O/src/Common" \
    -I"$O/thirdparty/json/single_include" -I"$O/src/Parser" -I"$O/src/ObjCommon" -I"$O/build/src/ObjCommon" \
    -I"$O/src/Cryptography" -I"$O/src/ZoneCode" -I"$O/build/src/ZoneCode" -I"$O/src/ZoneLoading" \
    -I"$O/src/ZoneWriting" -I"$O/thirdparty/zlib" "$here/t6fxzone.cpp" -o "$work/t6fxzone" \
    -Wl,--start-group "$L"/*.a -Wl,--end-group -lpthread
cd "$here"
# (what the game always has loaded isn't written again, only named)
"$work/t6fxzone" "$here/t6iris_fx.ff" \
    --base "$zones/common_mp.ff" "$zones/common_patch_mp.ff" "$zones/code_post_gfx_mp.ff" "$zones/patch_mp.ff" \
    --from "$zones"/mp_*.ff
