"""Compile the cue-sheet exporter with the project's real actor model and tick conversion."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='Prepared T6 Iris source')
    args = parser.parse_args()
    root = args.source.resolve()
    includes = [root / 'tests/actors-tests', root / 'core/src', root / 'core/third-party/glm',
                root / 'core/third-party/json/single_include', root / 'core/third-party/magic_enum/include']
    files = [Path(__file__).with_name('actor_cues_test.cpp').resolve(), root / 'core/src/Components/FrozenSpans.cpp']
    with tempfile.TemporaryDirectory() as temp:
        output = Path(temp) / ('actor_cues.exe' if os.name == 'nt' else 'actor_cues')
        if os.name == 'nt':
            command = ['cl', '/std:c++20', '/nologo', '/EHsc', '/DNOMINMAX', '/utf-8',
                       *[f'/I{i}' for i in includes], *files, f'/Fe:{output}']
        else:
            command = [os.environ.get('CXX', 'c++'), '-std=c++20', '-O1',
                       *['-I' + str(i) for i in includes], *files, '-o', output]
        subprocess.run(command, cwd=temp, check=True)
        subprocess.run([output, temp], check=True)


if __name__ == '__main__':
    main()
