#!/bin/bash
# Builds bin/iwxanimpack.exe, the Windows (32-bit) build of iwxanimpack that T6iris runs to write Call of Duty 4's
# and Modern Warfare 2's animations from a game folder its user picks (Components::ForeignAnimations), with MinGW on
# Linux (i686-w64-mingw32-g++ 13 or later), statically linked. Run build.sh first: it fetches OpenAssetTools and
# generates its zone code, which this compiles the parts for those two games of (with iwxanimpack-loaders.cpp in
# place of its table of every game's loaders).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
work="${WORK:-$here/build}"
O="$work/OpenAssetTools"
[ -d "$O/build/src/ZoneCode" ] || { echo "run build.sh first (no $O/build/src/ZoneCode)"; exit 1; }
W="$work/windows"
mkdir -p "$W/obj" "$W/inc"
echo '#include <windows.h>' > "$W/inc/Windows.h"  # (as OpenAssetTools spells it)
cd "$W"
python3 - "$O" "$here" <<'PY'
import glob, os, re, sys
O, here = sys.argv[1], sys.argv[2]
def sources(project):
    make = os.path.join(O, 'build', project, 'Makefile')
    return [os.path.normpath(os.path.join(os.path.dirname(make), m.group(1)))
            for m in (re.match(r'^\$\(OBJDIR\)/\S+\.o: (\S+)$', l.strip()) for l in open(make)) if m]
def ours(path):
    game = re.search(r'/Game/([A-Za-z0-9]+)/', path)
    return not game or game.group(1) in ('IW3', 'IW4')
files = []
for project in ('src/Utils', 'src/ZoneCommon', 'src/ZoneLoading', 'src/Cryptography', 'src/XMemCompress'):
    files += [(p, 'cxx') for p in sources(project) if ours(p) and not p.endswith('Loading/IZoneLoaderFactory.cpp')]
files += [(p, 'cxx') for p in sources('src/Common')]
files += [(p, 'cxx') for p in sources('src/ZoneCode') if ours(p) and ('_load_db' in p or '_mark_db' in p)]
for project, kind in (('thirdparty/zlib', 'c'), ('thirdparty/libtomcrypt', 'tomcrypt'), ('thirdparty/libtommath', 'c'),
                      ('thirdparty/salsa20', 'c'), ('thirdparty/lzx', 'c'), ('thirdparty/minilzo', 'c')):
    files += [(p, kind if p.endswith('.c') else 'cxx') for p in sources(project)]
files += [(os.path.join(here, 'iwxanimpack-loaders.cpp'), 'cxx'), (os.path.join(here, 'iwxanimpack.cpp'), 'main')]
include = ' '.join('-I' + os.path.join(O, d) for d in (
    'build/premake', 'src/ZoneCommon', 'src/Utils', 'src/XMemCompress', 'src/Common', 'thirdparty/json/single_include',
    'thirdparty/zlib', 'src/Parser', 'src/ObjCommon', 'build/src/ObjCommon', 'src/Cryptography', 'src/ZoneCode',
    'build/src/ZoneCode', 'src/ZoneLoading', 'thirdparty/lzx', 'thirdparty/libtomcrypt/src/headers',
    'thirdparty/libtommath', 'thirdparty/salsa20', 'thirdparty/minilzo'))
define = ('-DARCH_x86 -DNDEBUG -D__STDC_LIB_EXT1__ -D__STDC_WANT_LIB_EXT1__=1 -D_CRT_SECURE_NO_WARNINGS '
          '-D_CRT_NONSTDC_NO_DEPRECATE -DJSON_DIAGNOSTICS=1 -DHAS_NLOHMANN_JSON -DZLIB_CONST -DLTM_DESC')
objects, rules, main = [], [], None
for i, (path, kind) in enumerate(files):
    obj = f'obj/{i}_{os.path.basename(path)}.o'
    if kind == 'main':
        main = obj
    else:
        objects.append(obj)
    if kind in ('cxx', 'main'):
        rules.append(f'{obj}: {path}\n\t$(CXX) -std=c++23 -O2 -w $(DEF) $(INC) -c $< -o $@')
    else:
        extra = ' -DLTC_SOURCE -DLTC_NO_TEST -DLTC_NO_PROTOTYPES' if kind == 'tomcrypt' else ''
        rules.append(f'{obj}: {path}\n\t$(CC) -O2 -w $(DEF){extra} $(INC) -c $< -o $@')
open('Makefile', 'w').write('\n'.join([
    'CXX=i686-w64-mingw32-g++', 'CC=i686-w64-mingw32-gcc', f'INC=-Iinc {include}', f'DEF={define}',
    'OBJS=' + ' '.join(objects), f'MAIN={main}',
    # (through an archive, so that what the tool doesn't use isn't linked)
    'iwxanimpack.exe: $(OBJS) $(MAIN)\n\trm -f liball.a\n\ti686-w64-mingw32-ar rcs liball.a $(OBJS)\n'
    '\t$(CXX) -O2 -static -s -o $@ $(MAIN) -Wl,--start-group liball.a -Wl,--end-group',
    *rules]) + '\n')
PY
make -j"$(nproc)" iwxanimpack.exe
mkdir -p "$here/bin"
cp iwxanimpack.exe "$here/bin/iwxanimpack.exe"
ls -l "$here/bin/iwxanimpack.exe"
