"""Drive the Record tab's saved-take panel using the pinned Dear ImGui."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('source', type=Path, help='Prepared Iris checkout with populated dependencies')
parser.add_argument('--overlay', type=Path, help='Optional checkout containing the updated CaptureMenu.cpp')
args = parser.parse_args()
root = args.source.resolve()
imgui = root / 'core/third-party/imgui'
core = root / 'core/src'
menu = (args.overlay or root).resolve() / 'core/src/UI/Components/CaptureMenu.cpp'
test = Path(__file__).resolve().with_name('saved_take_ui.cpp')

def extract(path, first, after):
    source = path.read_text(encoding='utf-8')
    start = source.index(first)
    return source[start:source.index(after, start)]

with tempfile.TemporaryDirectory() as dirname:
    tmp = Path(dirname)
    (tmp/'panel.inc').write_text(extract(menu, '        struct SavedTakePanel', '        struct ShotRangePanel'), encoding='utf-8')
    (tmp/'settings.inc').write_text(extract(core/'Components/CaptureManager.hpp', '    enum class OutputFormat', '    // the FFmpeg'), encoding='utf-8')
    exe = tmp/'saved-take-ui'
    cpp = [str(imgui/file) for file in ('imgui.cpp', 'imgui_draw.cpp', 'imgui_widgets.cpp', 'imgui_tables.cpp')]
    subprocess.run([os.environ.get('CXX','c++'), '-std=c++20', '-O0', '-Wno-deprecated-enum-enum-conversion',
                    '-DIMGUI_ENABLE_TEST_ENGINE', '-I', str(imgui), '-I', str(tmp), *cpp, str(test), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
