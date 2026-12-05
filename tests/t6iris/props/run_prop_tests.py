"""Compile the native prop curve test and actual viewport actions against a scene-boundary fixture on any C++20 host."""
import argparse
from pathlib import Path
import subprocess
import tempfile

def extract(path, signature, out):
    text = path.read_text()
    start = text.index(signature)
    assert text.count(signature) == 1
    level = 0
    for pos in range(text.index('{', start), len(text)):
        if text[pos] == '{':
            level += 1
        elif text[pos] == '}':
            level -= 1
            if level == 0:
                out.write_text(text[start:pos + 1])
                return
    raise ValueError(f"Incomplete function in {path}")

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Patched T6 Iris source root")
    parser.add_argument("--types", type=Path, help="Directory containing upstream Keyframe.hpp")
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()
    core = args.source / "core/src"
    with tempfile.TemporaryDirectory() as name:
        d = Path(name)
        extract(core/"Components/PropLogic.cpp", "Types::Keyframe CopyKey(", d/"copy_key.inc")
        extract(args.source/"tests/actors-tests/PropTests.cpp", 'TEST("a duplicated prop owns', d/"test_key.inc")
        extract(core/"UI/ActorActions.cpp", "void DuplicatePropPose(", d/"pose.inc")
        extract(core/"UI/ActorActions.cpp", "void DuplicateBeside(", d/"beside.inc")
        subprocess.run([args.cxx, "-std=c++20", "-O2", "-fsanitize=undefined", "-I", str(d), "-I",
                        str(args.types or core/"Types"), str(Path(__file__).with_name("prop_harness.cpp")),
                        "-o", str(d/"prop_tests")], check=True)
        subprocess.run([str(d/"prop_tests")], check=True)
        print("Passed native curve-copy test and viewport prop action fixtures")
