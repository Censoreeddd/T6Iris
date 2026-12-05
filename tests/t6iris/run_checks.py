"""Compile the portable editor regression checks and run the T6 packaging tests."""

import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parents[1]


def main():
    compiler = shutil.which("cl" if os.name == "nt" else "c++")
    if not compiler:
        sys.exit("Start the Visual Studio Developer Command Prompt or install a C++20 compiler.")
    includes = [ROOT / "core/src", ROOT / "core/third-party/json/single_include"]
    with tempfile.TemporaryDirectory() as directory:
        for test in sorted(TESTS.glob("*_test.cpp")):
            program = Path(directory) / (test.stem + (".exe" if os.name == "nt" else ""))
            if os.name == "nt":
                flags = ["/nologo", "/W4", "/std:c++20", "/EHsc", "/utf-8", "/DNOMINMAX",
                         *[f"/I{path}" for path in includes], str(test), f"/Fe:{program}"]
            else:
                flags = ["-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                         *[f"-I{path}" for path in includes], str(test), "-o", str(program)]
            subprocess.run([compiler, *flags], check=True, cwd=directory)
            subprocess.run([str(program)], check=True, cwd=directory)
            print(f"Passed {test.stem}", flush=True)
    subprocess.run([sys.executable, str(TESTS / "test_package_t6.py")], check=True)


if __name__ == "__main__":
    main()
