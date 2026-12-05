#!/bin/bash
# Builds bin/iwxanimpack.exe, the Windows (32-bit) build of iwxanimpack that T6iris runs to write Call of Duty 4's,
# Modern Warfare 2's, Modern Warfare 3's and Black Ops' animations from a game folder its user picks
# (Components::ForeignAnimations), with MinGW on Linux (i686-w64-mingw32-g++ 13 or later), statically linked. Run
# build.sh first: it fetches OpenAssetTools and builds it for Linux. This compiles the parts for those four games of
# it (with iwxanimpack-loaders.cpp in place of its
# table of every game's loaders), and generates their zone code again for a 32-bit program: what build.sh's 64-bit
# generator writes looks pointers up, which the 32-bit loaders (ARCH_x86) don't record ("Zone referenced offset ...
# which is larger than its size" from every zone).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
work="${WORK:-$here/build}"
O="$work/OpenAssetTools"
[ -d "$O/build/src/ZoneCode" ] || { echo "run build.sh first (no $O/build/src/ZoneCode)"; exit 1; }
# (a change of ours to it, if build.sh hasn't made it: what is read from a zone never goes past the end of its block)
git -C "$O" apply --check "$here/oat-bounds.patch" 2>/dev/null && git -C "$O" apply "$here/oat-bounds.patch"
W="$work/windows"
mkdir -p "$W/obj" "$W/inc"
echo '#include <windows.h>' > "$W/inc/Windows.h"  # (as OpenAssetTools spells it)
cd "$W"
# the zone code generator as a 32-bit program's (ARCH_x86 is what it goes by), and the two games' code from it
python3 - "$O" <<'PY'
import os, re, sys
O = sys.argv[1]
def sources(project):
    make = os.path.join(O, 'build', project, 'Makefile')
    return [os.path.normpath(os.path.join(os.path.dirname(make), m.group(1)))
            for m in (re.match(r'^\$\(OBJDIR\)/\S+\.o: (\S+)$', l.strip()) for l in open(make)) if m]
files = [p for project in ('src/ZoneCodeGenerator', 'src/ZoneCodeGeneratorLib', 'src/Parser', 'src/Utils')
         for p in sources(project)]
makes = ''.join(open(os.path.join(O, 'build', p, 'Makefile')).read()
                for p in ('src/ZoneCodeGenerator', 'src/ZoneCodeGeneratorLib'))
include = ' '.join('-I' + os.path.normpath(os.path.join(O, 'build/src/ZoneCodeGenerator', i[2:]))
                   for i in sorted(set(re.findall(r'-I\S+', makes))))
objects = [f'genobj/{i}_{os.path.basename(p)}.o' for i, p in enumerate(files)]
rules = [f'{o}: {p}\n\tg++ -std=c++23 -O1 -w -DARCH_x86 -DNDEBUG -D__STDC_LIB_EXT1__ -D__STDC_WANT_LIB_EXT1__=1 '
         f'{include} -c $< -o $@' for o, p in zip(objects, files)]
open('Makefile.generator', 'w').write('ZoneCodeGenerator32: ' + ' '.join(objects) + '\n\tg++ -o $@ $^ -lpthread\n' +
                                      '\n'.join(rules) + '\n')
PY
mkdir -p genobj
make -j"$(nproc)" -f Makefile.generator ZoneCodeGenerator32
for game in IW3 IW4 IW5 T5; do
    mkdir -p "gen/Game/$game"
    ./ZoneCodeGenerator32 --no-color -h "$O/src/ZoneCode/Game/$game/${game}_ZoneCode.h" \
        -c "$O/src/ZoneCode/Game/$game/${game}_Commands.txt" -o "gen/Game/$game" -g ZoneLoad -g ZoneMark > /dev/null
done
python3 - "$O" "$here" <<'PY'
import glob, os, re, sys
O, here = sys.argv[1], sys.argv[2]
def sources(project):
    make = os.path.join(O, 'build', project, 'Makefile')
    return [os.path.normpath(os.path.join(os.path.dirname(make), m.group(1)))
            for m in (re.match(r'^\$\(OBJDIR\)/\S+\.o: (\S+)$', l.strip()) for l in open(make)) if m]
def ours(path):
    game = re.search(r'/Game/([A-Za-z0-9]+)/', path)
    # (not the 64-bit zone code its projects list: gen/ has it for a 32-bit program, and it's what has to be linked)
    if '/build/src/ZoneCode/' in path:
        return False
    return not game or game.group(1) in ('IW3', 'IW4', 'IW5', 'T5')
files = []
for project in ('src/Utils', 'src/ZoneCommon', 'src/ZoneLoading', 'src/Cryptography', 'src/XMemCompress'):
    files += [(p, 'cxx') for p in sources(project) if ours(p) and not p.endswith('Loading/IZoneLoaderFactory.cpp')]
files += [(p, 'cxx') for p in sources('src/Common')]
files += [(os.path.abspath(p), 'cxx') for p in glob.glob('gen/Game/*/XAssets/*/*_db.cpp')]
for project, kind in (('thirdparty/zlib', 'c'), ('thirdparty/libtomcrypt', 'tomcrypt'), ('thirdparty/libtommath', 'c'),
                      ('thirdparty/salsa20', 'c'), ('thirdparty/lzx', 'c'), ('thirdparty/minilzo', 'c')):
    files += [(p, kind if p.endswith('.c') else 'cxx') for p in sources(project)]
files += [(os.path.join(here, 'iwxanimpack-loaders.cpp'), 'cxx'), (os.path.join(here, 'iwxanimpack.cpp'), 'main')]
include = ' '.join('-I' + os.path.join(O, d) for d in (
    'build/premake', 'src/ZoneCommon', 'src/Utils', 'src/XMemCompress', 'src/Common', 'thirdparty/json/single_include',
    'thirdparty/zlib', 'src/Parser', 'src/ObjCommon', 'build/src/ObjCommon', 'src/Cryptography', 'src/ZoneCode',
    'src/ZoneLoading', 'thirdparty/lzx', 'thirdparty/libtomcrypt/src/headers',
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
    'CXX=i686-w64-mingw32-g++', 'CC=i686-w64-mingw32-gcc', f'INC=-Iinc -Igen {include}', f'DEF={define}',
    'OBJS=' + ' '.join(objects), f'MAIN={main}',
    # (through an archive, so that what the tool doesn't use isn't linked)
    'iwxanimpack.exe: $(OBJS) $(MAIN)\n\trm -f liball.a\n\ti686-w64-mingw32-ar rcs liball.a $(OBJS)\n'
    '\t$(CXX) -O2 -static -s -Wl,--large-address-aware -Wl,--stack,33554432 -o $@ $(MAIN) -Wl,--start-group liball.a -Wl,--end-group',
    *rules]) + '\n')
PY
make -j"$(nproc)" iwxanimpack.exe
mkdir -p "$here/bin"
cp iwxanimpack.exe "$here/bin/iwxanimpack.exe"
ls -l "$here/bin/iwxanimpack.exe"
