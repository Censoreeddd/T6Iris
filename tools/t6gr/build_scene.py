"""Build a T6GR scene from a recorded take and the locally installed BO2 zones."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
from native_oat.build_scene import build
from native_oat.glb_adapter import gltf_document, index_gltf_models
from io_anim_t6gr.reader import Recording


# The Unlinker opens <language>_base.ipak for fifteen languages (base.ipak and en_base.ipak are the only ones an English
# install has). These are the language codes it tries, and the extra IPAKs go in under them.
IPAK_SLOTS = ("fr", "fc", "ge", "as", "it", "sp", "br", "ru", "po", "ko", "ja", "cz", "fj", "bp", "ms")
EXTRA_IPAK = re.compile(r"(dlc\d+|patch_mp|mp_.+)", re.IGNORECASE)


def ipak_overlay(zone_dir, cache):
    """Make the Unlinker open the multiplayer DLC and patch IPAKs it never opens by itself.

    A zone's pictures can be streamed from IPAK files. The Unlinker opens base, mp and so, and then only the IPAKs the
    zone's own key pairs name. A Revolution DLC map (dlc1) names none, and the winter, desert and wet-weather
    soldiers are in the DLC 3 and 4 files that only their maps name: their pictures then fail to export ("Could not
    find data for image") and the model or map comes out with plain colours. So the DLC and patch IPAKs are linked
    into a folder under the <language>_base.ipak names, which an English install lacks, and that folder goes to the
    Unlinker with --search-path. Hard links, so nothing is copied. Returns (folder, signature of what is linked), or
    (None, ()) when there is nothing to add or the links can't be made; the build then goes on as it always did."""
    wanted = [path for path in sorted(zone_dir.glob("*.ipak"), key=lambda path: path.name.casefold())
              if EXTRA_IPAK.fullmatch(path.stem)][:len(IPAK_SLOTS)]
    if not wanted:
        return None, ()
    folder = cache / "ipak-overlay"
    linked = []
    try:
        folder.mkdir(parents=True, exist_ok=True)
        names = {f"{slot}_base.ipak": ipak for slot, ipak in zip(IPAK_SLOTS, wanted)}
        for stale in folder.glob("*.ipak"):
            if stale.name not in names:
                stale.unlink()
        for name, ipak in names.items():
            link = folder / name
            if not (link.is_file() and os.path.samefile(link, ipak)):
                if link.exists() or link.is_symlink():
                    link.unlink()
                os.link(ipak, link)
            info = ipak.stat()
            linked.append((name, ipak.name, info.st_size, info.st_mtime_ns))
    except OSError as error:
        print("T6GR: could not link the DLC IPAKs for the Unlinker (DLC pictures may stay missing): %s" % error,
              flush=True)
        return None, ()
    return folder, tuple(linked)


def extract(helper, zone, cache, world=False):
    info = zone.stat()
    overlay, linked = ipak_overlay(zone.parent, cache)
    identity = (str(zone.resolve()), info.st_size, info.st_mtime_ns, helper.stat().st_mtime_ns, world)
    if linked:
        identity += (linked,)
    key = hashlib.sha256(repr(identity).encode()).hexdigest()
    dest = cache / key
    if not dest.is_dir():
        with tempfile.TemporaryDirectory(dir=cache) as temp:
            output = Path(temp) / "assets"
            command = [str(helper), "--no-color"]
            if overlay is not None:
                command += ["--search-path", str(overlay)]
            command += ["--include-assets", "gfxworld,xmodel,image" if world else "xmodel,image",
                        "--model-format", "GLB", "--image-format", "DDS", "-o", str(output), str(zone)]
            subprocess.run(command, check=True)
            try:
                output.rename(dest)
            except OSError:
                if not dest.is_dir():
                    raise
    return dest


def model_image_names(model):
    """File names of the images a model GLB reads. OAT writes them as ../images/<name>."""
    names = []
    for image in gltf_document(model).get("images", []):
        uri = unquote(image.get("uri", ""))
        if uri.startswith("../images/"):
            name = uri.removeprefix("../images/")
            path = Path(name)
            inside = name and not path.anchor and ".." not in path.parts
            if inside and name not in names:
                names.append(name)
    return names


def share_model_images(roots, wanted):
    """Put every image a recorded model names into the images folder of the zone that owns the model.

    OAT writes a model's images as ../images/<name> beside the model, in its own zone's dump. A material can name an
    image that a different zone owns, though: the FBI characters use c_gen_arm_rim_mask_c.dds and c_gen_arm_clean_n.dds
    from common_mp. Blender's glTF importer then logs "Missing image file" and leaves that texture off. Each such image
    is copied in from whichever extracted zone has it. Returns the names that no extracted zone has."""
    index = index_gltf_models(roots)
    absent = set()
    for name in sorted(wanted):
        for model in index.get(name, []):
            export = next((folder for folder in model.parents if folder.name.casefold() == "model_export"), None)
            if export is None:
                continue
            images = export.parent / "images"
            for image in model_image_names(model):
                dest = images / image
                if dest.is_file():
                    continue
                source = next((root / "images" / image for root in roots
                               if (root / "images" / image).is_file()), None)
                if source is None:
                    absent.add(image)
                    continue
                dest.parent.mkdir(parents=True, exist_ok=True)
                with tempfile.TemporaryDirectory(dir=dest.parent) as temp:
                    staged = Path(temp) / dest.name
                    shutil.copyfile(source, staged)
                    staged.replace(dest)
    return sorted(absent)


def has_effect_pictures(root):
    images = root / "images"
    return images.is_dir() and next(images.glob("fxt_*.dds"), None) is not None


def effect_picture_zones(helper, zone, cache, roots):
    """Extra zones to read effect pictures from. Blood, smoke and water sprites are drawn with fxt_*.dds images that
    common_mp owns, not the map. A take that records a weapon has common_mp among the roots already; one that does
    not gets it here (it is cached after the first extraction). Never stops the build: without the pictures the
    sprites are drawn as plain soft puffs."""
    if any(has_effect_pictures(root) for root in roots):
        return []
    common = zone.parent / "common_mp.ff"
    if zone == common or not common.is_file():
        return []
    try:
        root = extract(helper, common, cache)
    except Exception as error:
        print("T6GR: could not extract common_mp for the effect pictures (effects stay untextured): %s" % error,
              flush=True)
        return []
    return [root] if has_effect_pictures(root) else []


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
    absent = share_model_images(roots, wanted)
    if absent:
        print("T6GR: no extracted zone has these model images (they stay off): " + ", ".join(absent), flush=True)
    build(take, worlds[0], roots, take.parent / "scene.blend", renderer=args.renderer,
          texture_root=map_assets, cache_root=cache / "blender-maps",
          fx_roots=effect_picture_zones(helper, zone, cache, [map_assets] + roots))


if __name__ == "__main__":
    main()
