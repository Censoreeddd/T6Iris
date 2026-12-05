"""Compile the production sampler and transition inspector without linking a BO2 game client."""
from argparse import ArgumentParser
from pathlib import Path
import os
import subprocess
import tempfile


def definition(path, signature):
    source = path.read_text(encoding="utf-8")
    start = source.index(signature)
    return source[start:source.index("\n    }", start) + 6]


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="source tree containing core/src")
    parser.add_argument("--imgui", type=Path, help="directory containing the build's imgui.h and imconfig.h")
    args = parser.parse_args()
    core = args.root / "core/src"
    sample = definition(core / "Components/ActorLogic.cpp", "    std::size_t Sample(")
    review = definition(core / "UI/Components/ActorsMenu.cpp", "    static void DrawBlendReview(")

    with tempfile.TemporaryDirectory() as temp:
        output = Path(temp)
        (output / "ActorFunctions.inc").write_text(
            "namespace IWXMVM::ActorLogic {\n" + sample + "\n}\nnamespace IWXMVM::UI {\n" + review + "\n}\n"
        )
        command = [os.environ.get("CXX", "c++"), "-std=c++20", "-Wall", "-Wextra", "-Werror", "-pedantic",
                   "-I", temp]
        if args.imgui:
            command += ["-DUSE_IMGUI_HEADER", "-I", str(args.imgui)]
        executable = output / "actor-transition-tests"
        subprocess.run([*command, str(Path(__file__).with_name("ActorTransitionTests.cpp")), "-o", str(executable)],
                       check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
