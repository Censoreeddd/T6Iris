"""Compile the timeline's actual navigation and popup with the fork’s pinned Dear ImGui."""
from argparse import ArgumentParser
from pathlib import Path
import os
import subprocess
import tempfile


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Prepared T6 Iris source with its submodules")
    parser.add_argument("--overlay", type=Path, help="Use amended source files from a separate tree")
    parser.add_argument("--keys-only", action="store_true", help="Check keyboard navigation without a UI")
    args = parser.parse_args()
    changed = (args.overlay or args.source).resolve()
    core = args.source.resolve() / "core/src"
    ui = changed / "core/src/UI"
    source = (ui / "Components/Timeline.cpp").read_text(encoding="utf8")
    imgui = args.source.resolve() / "core/third-party/imgui"
    with tempfile.TemporaryDirectory() as folder:
        out = Path(folder)
        def extract(target, start, end):
            begin = source.index(start)
            (out / target).write_text(source[begin:source.index(end, begin)], encoding="utf8")
        extract("navigation.inc", "        const auto itemTicks = []", "        const auto nudge = ")
        frozen = (core / "Components/FrozenSpans.cpp").read_text(encoding="utf8")
        (out / "frozen.inc").write_text(frozen[frozen.index("namespace IWXMVM::"):], encoding="utf8")
        cmd = [os.environ.get("CXX", "c++"), "-std=c++20", "-Werror", "-Wno-deprecated-enum-enum-conversion",
               "-I", str(out), "-I", str(ui.parent), "-I", str(core)]
        test = Path(__file__).with_name("marker_navigation.cpp")
        if not args.keys_only:
            extract("popup.inc", "    void TimelineFrame::DrawMarkerSearch()", "    void TimelineFrame::DrawRuler()")
            cmd += ["-DWITH_IMGUI", "-DIMGUI_ENABLE_TEST_ENGINE", "-I", str(imgui)]
            cmd += [str(imgui / fname) for fname in ("imgui.cpp", "imgui_draw.cpp", "imgui_widgets.cpp", "imgui_tables.cpp")]
        executable = out / "navigation-test"
        subprocess.run([*cmd, str(test), "-o", str(executable)], check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
