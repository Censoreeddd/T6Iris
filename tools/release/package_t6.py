"""Stage a compiled x86 T6 Iris plugin in its matching runtime distribution."""

import argparse
import errno
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path
from zipfile import ZIP_DEFLATED, BadZipFile, ZipFile

PLUGIN = "Plugins/T6iris.Red32n"
REQUIRED = {PLUGIN, "Plugins/T6iris/ffmpeg.exe", "T6iris-campaign-animations.bin",
            "INSTALL.txt", "LICENSE.txt", "THIRD-PARTY.txt"}
BUILD_INFO = "T6Iris-T6GR-build.json"


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify_plugin(path):
    with path.open("rb") as binary:
        header = binary.read(64)
        if len(header) != 64 or header[:2] != b"MZ":
            raise ValueError("The build output has no Windows executable header.")
        binary.seek(struct.unpack_from("<I", header, 60)[0])
        pe = binary.read(26)
        if len(pe) != 26 or pe[:4] != b"PE\0\0":
            raise ValueError("The build output has no PE signature.")
        machine, = struct.unpack_from("<H", pe, 4)
        flags, magic = struct.unpack_from("<HH", pe, 22)
        if machine != 0x14C or not flags & 0x2000 or magic != 0x10B:
            raise ValueError("The T6 target must produce a Win32 (x86) DLL.")


def package(source, runtime, output, base_version=None, update_preview=False):
    version_header = (source / "core/src/Version.hpp").read_text(encoding="utf-8-sig")
    match = re.search(r'\bIWXMVM_VERSION\s*=\s*"([^"]+)"', version_header)
    if match is None:
        raise ValueError("Cannot identify the checkout's Iris version in core/src/Version.hpp.")
    version = match.group(1)
    plugin = source / "t6/bin/Win32/Release/T6iris.Red32n"
    verify_plugin(plugin)
    blender = source / "tools/t6gr"
    blender_modules = ("io_anim_t6gr", "io_model_semodel_blender_28", "native_oat", "oat")
    builder_files = (blender / "build_scene.py", blender / "build_take.ps1")
    if not all(path.is_file() for path in builder_files):
        raise ValueError("The T6GR map-to-Blender build requires both build_scene.py and build_take.ps1.")
    for module in blender_modules:
        entrypoint = "Unlinker.exe" if module == "oat" else "__init__.py"
        if not (blender / module / entrypoint).is_file():
            raise ValueError(f"Missing Blender scene builder dependency: {module}")
    if output.exists():
        raise FileExistsError(f"Choose a new output filename. {output} already exists.")
    with ZipFile(runtime) as template:
        members = {}
        for member in template.infolist():
            name = member.filename.replace("\\", "/")
            if member.is_dir() or name.endswith("/"):
                continue
            if any(p in ("", ".", "..") or ":" in p for p in name.split("/")):
                raise ValueError(f"Invalid archive path: {name}")
            if name.casefold() in members:
                raise ValueError(f"Duplicate archive path: {name}")
            members[name.casefold()] = (name, member)
        missing = [name for name in sorted(REQUIRED) if name.casefold() not in members]
        if missing:
            raise ValueError("The runtime ZIP is missing " + ", ".join(missing))
        install = template.read(members["install.txt"][1]).decode("utf-8-sig")
        release = re.search(r"^New in (\d+(?:\.\d+)+)\b", install, re.M | re.I)
        if not release or release.group(1) != (base_version or version):
            detected = release.group(1) if release else "unknown"
            raise ValueError(f"Runtime release {detected} and expected base {base_version or version} differ. "
                             "Use the matching runtime. For an intentionally re-versioned fork, "
                             "supply its independently confirmed parent with --base-version.")
        previous_build = members.get(BUILD_INFO.casefold())
        if previous_build is not None:
            if not update_preview:
                raise ValueError("This is already a T6GR preview. Use --update-preview to replace its plugin and Blender builder safely.")
            try:
                previous = json.loads(template.read(previous_build[1]).decode("utf-8-sig"))
            except (UnicodeDecodeError, json.JSONDecodeError) as error:
                raise ValueError("The existing T6GR preview manifest is unreadable.") from error
            expected = base_version or version
            if previous.get("source_version") != expected or previous.get("runtime_version") != expected:
                raise ValueError("The existing preview is not based on the matching runtime release.")
        elif update_preview:
            raise ValueError("--update-preview needs an existing T6GR preview ZIP with a build manifest.")
        commit = None
        if (source / ".git").exists() and shutil.which("git"):
            rev = subprocess.run(["git", "-C", str(source), "rev-parse", "--verify", "HEAD"],
                                 capture_output=True, text=True)
            if rev.returncode == 0:
                commit = rev.stdout.strip()
        info = {
            "project": "T6Iris-T6GR",
            "source_version": version,
            "checkout_head": commit,
            "runtime_version": release.group(1),
            "runtime_sha256": sha256(runtime),
            "plugin_sha256": sha256(plugin),
        }
        # Complete and verify the ZIP before exposing the requested filename.
        output.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=output.parent) as temp:
            staged = Path(temp) / "staged.zip"
            with ZipFile(staged, "w", compression=ZIP_DEFLATED, compresslevel=4) as result:
                for name, member in members.values():
                    lowered = name.casefold()
                    module_prefixes = tuple(
                        f"Plugins/T6iris/t6gr/{module}/".casefold() for module in blender_modules
                    )
                    if (lowered == PLUGIN.casefold() or lowered == BUILD_INFO.casefold()
                            or lowered in {"plugins/t6iris/t6gr/build_scene.py", "plugins/t6iris/t6gr/build_take.ps1"}
                            or lowered.startswith(module_prefixes)):
                        continue
                    with template.open(member) as incoming, result.open(name, "w") as outgoing:
                        shutil.copyfileobj(incoming, outgoing)
                result.write(plugin, PLUGIN)
                result.write(blender / "build_scene.py", "Plugins/T6iris/t6gr/build_scene.py")
                result.write(blender / "build_take.ps1", "Plugins/T6iris/t6gr/build_take.ps1")
                for module in blender_modules:
                    for file in sorted((blender / module).rglob("*")):
                        relative = file.relative_to(blender)
                        if file.is_file() and "__pycache__" not in relative.parts and file.suffix != ".pyc":
                            result.write(file, "Plugins/T6iris/t6gr/" + relative.as_posix())
                result.writestr(BUILD_INFO, json.dumps(info, indent=2) + "\n")
            with ZipFile(staged) as check:
                bad = check.testzip()
                if bad:
                    raise ValueError(f"ZIP integrity check failed for {bad}")
            if os.name == "nt":
                # Windows rename refuses an existing destination, including on exFAT.
                os.rename(staged, output)
            else:
                try:
                    os.link(staged, output)
                except OSError as error:
                    if error.errno not in (errno.EPERM, errno.ENOTSUP, errno.ENOSYS):
                        raise
                    with output.open("xb") as target:
                        try:
                            with staged.open("rb") as data:
                                shutil.copyfileobj(data, target)
                            target.flush()
                        except BaseException:
                            output.unlink(missing_ok=True)
                            raise
    return info


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="T6 Iris checkout containing the new VS Release x86 build")
    parser.add_argument("runtime", type=Path, help="Original runtime ZIP from the same source baseline")
    parser.add_argument("output", type=Path, help="New ZIP path")
    parser.add_argument("--base-version", help="Confirmed upstream parent for a fork with its own version string")
    parser.add_argument("--update-preview", action="store_true",
                        help="Replace the plugin and Blender builder in a matching earlier T6GR preview ZIP")
    args = parser.parse_args()
    try:
        info = package(args.source, args.runtime, args.output, args.base_version, args.update_preview)
    except (OSError, ValueError, BadZipFile) as error:
        parser.exit(1, f"{error}\n")
    print(f"{args.output}\nPlugin SHA-256: {info['plugin_sha256']}")


if __name__ == "__main__":
    main()
