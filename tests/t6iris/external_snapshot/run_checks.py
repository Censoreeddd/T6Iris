"""Export a true keyed placement fixture. Optionally exercise it through the installable Blender add-on."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='Prepared source including its third-party dependencies')
    parser.add_argument('slate', type=Path, help='Iris_Slate.obj in the sample folder')
    parser.add_argument('snapshot', type=Path, help='Destination of the generated JSON')
    parser.add_argument('--blender', type=Path, help='Blender 5.2 executable')
    parser.add_argument('--addon', type=Path, help='T6GR importer ZIP')
    parser.add_argument('--take', type=Path, help='T6GR sample')
    args = parser.parse_args()
    if any([args.blender, args.addon, args.take]) and not all([args.blender, args.addon, args.take]):
        parser.error('Supply --blender, --addon and --take together')
    root = args.source.resolve()
    tests = Path(__file__).resolve().parent
    core = root / 'core/src'
    vendor = root / 'core/third-party'
    includes = [root/'tests/actors-tests', core, vendor/'glm', vendor/'json/single_include']
    with tempfile.TemporaryDirectory() as tmp_name:
        tmp = Path(tmp_name)
        # The file's UIManager/ImGui portion needs a running Windows game. Compile its actual angle basis here.
        original = (core/'Utilities/MathUtils.cpp').read_text(encoding='utf-8')
        basis = original[original.index('constexpr int32_t PITCH'):original.index('glm::vec3 AxisToAngles')]
        angles = tmp/'angles.cpp'
        angles.write_text('#include "StdInclude.hpp"\n#include "Utilities/GLMExtensions.hpp"\n'
                          'namespace IWXMVM::MathUtils {\n' + basis + '\n}\n')
        files = [tests/'native_snapshot.cpp', angles, *(core/'Components'/f'{unit}.cpp' for unit in
                 ('PropLogic', 'KeyframeLogic', 'RuntimeProperties'))]
        binary = tmp/('external_snapshot.exe' if os.name == 'nt' else 'external_snapshot')
        if os.name == 'nt':
            compile_cmd = ['cl', '/nologo', '/std:c++20', '/utf-8', '/EHsc', '/DNOMINMAX',
                           *[f'/I{folder}' for folder in includes], *files, f'/Fe:{binary}']
        else:
            compile_cmd = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O0', '-include', 'ranges', '-include', 'utility', '-include', 'numeric',
                           *[f'-I{folder}' for folder in includes], *files, '-o', binary]
        subprocess.run(compile_cmd, cwd=tmp, check=True)
        args.snapshot.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run([binary, args.slate.resolve(), args.snapshot.resolve()], check=True)
        if args.blender:
            env = dict(os.environ, BLENDER_USER_RESOURCES=str(tmp/'profile'))
            subprocess.run([args.blender.resolve(), '-b', '-t', '2', '--factory-startup', '--python-exit-code', '93',
                            '--python', tests/'blender_snapshot.py', '--', args.addon.resolve(), args.take.resolve(),
                            args.snapshot.resolve()], env=env, check=True)


if __name__ == '__main__':
    main()
