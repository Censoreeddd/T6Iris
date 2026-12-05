"""Build a T6GR scene from a recorded take and the locally installed BO2 zones."""
import argparse
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
from native_oat.build_scene import build
from native_oat.glb_adapter import index_gltf_models
from io_anim_t6gr.reader import Recording


def extract(helper, zone, cache, world=False):
    info = zone.stat()
    key = hashlib.sha256(repr((str(zone.resolve()), info.st_size, info.st_mtime_ns,
                               helper.stat().st_mtime_ns, world)).encode()).hexdigest()
    dest = cache / key
    if not dest.is_dir():
        with tempfile.TemporaryDirectory(dir=cache) as temp:
            output = Path(temp) / "assets"
            subprocess.run([str(helper), "--no-color", "--include-assets",
                            "gfxworld,xmodel,image" if world else "xmodel,image",
                            "--model-format", "GLB", "--image-format", "DDS", "-o", str(output), str(zone)], check=True)
            try:
                output.rename(dest)
            except OSError:
                if not dest.is_dir():
                    raise
    return dest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("take", "zone", "helper", "cache"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("renderer", choices=("CYCLES", "OCTANE"))
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    take, zone, helper, cache = (getattr(args, name).resolve() for name in ("take", "zone", "helper", "cache"))
    cache.mkdir(parents=True, exist_ok=True)
    recording = Recording(str(take))
    wanted = {recording.models[key[2]].casefold() for key in recording.tracks}
    map_assets = extract(helper, zone, cache, world=True)
    worlds = list(map_assets.rglob("*.gfxworld.json"))
    if len(worlds) != 1:
        raise RuntimeError(f"Expected one render world for {zone.name}, found {len(worlds)}")
    roots = [map_assets]
    missing = wanted - index_gltf_models(roots).keys()
    # Unlinker lists reference entries with a leading comma. Only the zone that
    # owns a model can write its mesh, so ignore references while choosing zones.
    priority = {"common_mp": 0, "common_zm": 1, "common": 2}
    candidates = sorted(zone.parent.glob("*.ff"), key=lambda p: (
        priority.get(p.stem, 3 if p.stem.startswith("faction_") else 4), p.name.casefold()))
    for candidate in candidates:
        if not missing:
            break
        if candidate == zone:
            continue
        result = subprocess.run([str(helper), "--no-color", "--skip-obj", "--list", str(candidate)],
                                capture_output=True, text=True, errors="replace")
        owned = {line[8:].strip().casefold() for line in result.stdout.splitlines()
                 if line.startswith("xmodel, ") and not line[8:].startswith(",")}
        if owned & missing:
            root = extract(helper, candidate, cache)
            roots.append(root)
            missing -= index_gltf_models([root]).keys()
    if missing:
        raise RuntimeError("Could not export recorded model(s): " + ", ".join(sorted(missing)))
    # A world zone can refer to the stock neutral normal map owned by common_mp.
    neutral_name = "global_normal_flat_16x16.dds"
    neutral_dest = map_assets / "images" / neutral_name
    if neutral_dest.parent.is_dir() and not neutral_dest.exists():
        for root in roots[1:]:
            neutral_source = root / "images" / neutral_name
            if neutral_source.is_file():
                with tempfile.TemporaryDirectory(dir=neutral_dest.parent) as temp:
                    staged = Path(temp) / neutral_name
                    shutil.copyfile(neutral_source, staged)
                    staged.replace(neutral_dest)
                break
    build(take, worlds[0], roots, take.parent / "scene.blend", renderer=args.renderer,
          texture_root=map_assets, cache_root=cache / "blender-maps")


if __name__ == "__main__":
    main()
