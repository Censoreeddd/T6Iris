"""Compile held-prop scene, attachment, inspector and release code with a replayable game boundary fixture."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile


def definition(source, signature):
    start = source.index(signature)
    depth = 0
    for i in range(source.index("{", start), len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if not depth:
                return source[start:i + 1]
    raise ValueError(f"Incomplete definition {signature}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Prepared T6 Iris project")
    parser.add_argument("--dependencies", type=Path, help="Full source to supply headers when testing a sparse overlay")
    args = parser.parse_args()
    deps = args.dependencies or args.source
    files = {
        "core/src/Components/ActorLogic.cpp": {
            "scene.inc": ["void Normalize(Types::Actor& actor)", "glm::vec3 VectorFromJson(", "nlohmann::json PropsToJson(",
                          "std::vector<Types::ActorProp> PropsFromJson(", "Types::Actor MakeProp(",
                          "std::string GetPropBaseName("]},
        "core/src/Components/Actors.cpp": {"release.inc": ["std::optional<std::uint32_t> ReleaseHeldProp(", "bool HandOffProp("]},
        "core/src/Components/Props.cpp": {"samples.inc": ["void PublishHeldPoses(", "std::optional<HeldPose> GetHeldPose("]},
        "core/src/Components/Props.hpp": {"pose.inc": ["struct HeldPose\n"]},
        "t6/src/Props.cpp": {"draw.inc": ["std::uint64_t HeldModelKey(", "void DrawHeldProps("]},
        "core/src/Utilities/MathUtils.cpp": {"math.inc": ["glm::mat3x3 AnglesToAxis(", "glm::vec3 NearestAngles("]},
        "core/src/UI/Components/ActorsMenu.cpp": {"inspector.inc": ["static void DrawHeldPropTiming("]},
    }
    with tempfile.TemporaryDirectory() as tmp:
        temp = Path(tmp)
        for rel, groups in files.items():
            path = args.source / rel
            code = (path if path.is_file() else deps / rel).read_text()
            for name, signatures in groups.items():
                (temp / name).write_text("\n".join(definition(code, s) for s in signatures))
        vendor = deps / "core/third-party"
        exe = temp / "held_prop_tests"
        command = [os.environ.get("CXX", "c++"), "-std=c++20", "-O1", "-g", "-fsanitize=undefined",
                   "-DGLM_ENABLE_EXPERIMENTAL", "-I", str(temp), "-I", str(args.source / "core/src"),
                   "-I", str(deps / "core/src"), "-I", str(vendor / "glm"), "-I", str(vendor / "json/single_include"),
                   "-I", str(vendor / "imgui"), str(Path(__file__).with_name("held_prop_tests.cpp")), "-o", str(exe)]
        subprocess.run(command, check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
