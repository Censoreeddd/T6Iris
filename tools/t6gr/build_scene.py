"""Build a T6GR scene from a recorded take and the locally installed BO2 zones."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from urllib.parse import unquote

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
from native_oat.bo2_material import composite_key, layer_from_json, layers_from_composite, layers_of, material_files
from native_oat.build_scene import build
from native_oat.glb_adapter import gltf_document, index_gltf_models
from io_anim_t6gr.drawn_fx import picture_index, sprite_materials, sprite_picture
from io_anim_t6gr.reader import Recording


# The Unlinker opens <language>_base.ipak for fifteen languages (base.ipak and en_base.ipak are the only ones an English
# install has). These are the language codes it tries, and the extra IPAKs go in under them.
IPAK_SLOTS = ("fr", "fc", "ge", "as", "it", "sp", "br", "ru", "po", "ko", "ja", "cz", "fj", "bp", "ms")
EXTRA_IPAK = re.compile(r"(dlc\d+|patch_mp|mp_.+)", re.IGNORECASE)

# The log line that lists recorded models no zone of the game has a mesh for. build_take.ps1 shows it in the status.
LEFT_OUT = "T6GR: left out (no zone of the game has them): "
# The zones of a language folder (the english one beside zone/all) only hold text, never a model.
LANGUAGE_ZONE = re.compile(r"(?:en|fr|fc|ge|as|it|sp|br|ru|po|ko|ja|cz|fj|bp|ms)_", re.IGNORECASE)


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


def dump_materials(helper, zone, cache):
    """The material files the Unlinker writes for `zone` (its shader names, textures and decal layers), kept in a folder
    of the cache of their own. The folder holds a ``materials`` directory; it is made once per zone file and reused.

    This is a separate, small pass on purpose: the model and picture dumps stay exactly as they were, a cache made
    before this existed needs nothing redone, and an Unlinker that cannot write materials only costs the map its
    shader detail. Returns the folder, or None (with a note) when the files could not be written. Never raises."""
    try:
        info = zone.stat()
        identity = ("materials", str(zone.resolve()), info.st_size, info.st_mtime_ns, helper.stat().st_mtime_ns)
        dest = cache / ("materials-" + hashlib.sha256(repr(identity).encode()).hexdigest()[:24])
        if not dest.is_dir():
            with tempfile.TemporaryDirectory(dir=cache) as temp:
                output = Path(temp) / "assets"
                subprocess.run([str(helper), "--no-color", "--include-assets", "material", "-o", str(output), str(zone)],
                               check=True, timeout=900)
                output.mkdir(exist_ok=True)  # a zone without materials still gets a (finished) folder
                try:
                    output.rename(dest)
                except OSError:
                    if not dest.is_dir():
                        raise
        return dest if (dest / "materials").is_dir() else None
    except (OSError, subprocess.SubprocessError) as error:
        print("T6GR: could not read the materials of %s (its surfaces keep to plain colour maps): %s"
              % (zone.name, str(error)[:160]), flush=True)
        return None


_WORLDS = {}


def world_data(path):
    """The parsed GfxWorld dump, read once per build (it is a large file and three steps need it)."""
    key = str(path)
    if key not in _WORLDS:
        _WORLDS[key] = json.loads(Path(path).read_bytes().decode("utf-8-sig"))
    return _WORLDS[key]


def described_layers(name, files):
    """The layers of the world material `name` that the material files `files` (see material_files) describe.

    A layered material has one generated file that names every layer's pictures and how each decal is put on, so
    when it is there all of its layers are described, even those whose own material is in no zone. Otherwise each
    layer counts when it has a file of its own."""
    layers = [layer for layer in layers_of(name) if layer and not layer.startswith("$")]
    if len(layers_of(name)) > 1 and composite_key(name) in files:
        return {layer.casefold() for layer in layers}
    return {layer.casefold() for layer in layers if layer.casefold() in files}


def unseen_layers(world, roots):
    """The layer materials of the world's surfaces that no material file of `roots` describes. The engine's own
    ($-named) materials have no file and are not counted."""
    files = material_files(roots)
    missing = set()
    for row in world_data(world).get("materials", []):
        name = str(row.get("name") or "")
        known = described_layers(name, files)
        for layer in layers_of(name):
            if layer and not layer.startswith("$") and layer.casefold() not in known:
                missing.add(layer.casefold())
    return missing


def map_material_roots(helper, zone, cache, map_assets, world):
    """The folders that hold the material files describing the map's surfaces, and the zones that supplied them.

    The map's own material files come first. A surface layer a shared zone owns (the generic concrete and metal of
    common_mp) is not in the map's dump, so common_mp's materials are written as well when the map needs any. Returns
    (folders, [zone files besides the map whose materials were used]). Never stops the build: with no material files a
    map is built from the base picture of each surface, as it was before."""
    roots, owners = [], []
    try:
        own = map_assets if (map_assets / "materials").is_dir() else dump_materials(helper, zone, cache)
        if own is not None:
            roots.append(own)
        missing = unseen_layers(world, roots)
        common = zone.parent / "common_mp.ff"
        if missing and own is not None and common != zone and common.is_file():
            extra = dump_materials(helper, common, cache)
            if extra is not None and missing & material_files([extra]).keys():
                roots.append(extra)
                owners.append(common)
        if roots:
            left = unseen_layers(world, roots)
            print("T6GR: %d map material layer(s) described by the game's material files%s"
                  % (len(layers_in_world(world)) - len(left),
                     "; %d not found (they keep their base picture)" % len(left) if left else ""), flush=True)
    except Exception as error:
        print("T6GR: could not gather the map's material files (surfaces keep to plain colour maps): %s" % error,
              flush=True)
    return roots, owners


def layers_in_world(world):
    """Every layer material the world's surfaces are made of, the engine's own ($-named) ones left out."""
    names = set()
    for row in world_data(world).get("materials", []):
        for layer in layers_of(str(row.get("name") or "")):
            if layer and not layer.startswith("$"):
                names.add(layer.casefold())
    return names


def layer_pictures(world, roots):
    """The picture file names the world's material layers draw with (colour, normal and specular maps), read from the
    material files in `roots`: the generated file of a layered material when there is one, else each layer's own."""
    files = material_files(roots)
    wanted = set()
    seen = set()
    for row in world_data(world).get("materials", []):
        name = str(row.get("name") or "")
        if name in seen:
            continue
        seen.add(name)
        names = layers_of(name)
        found = []
        path = files.get(composite_key(name)) if len(names) > 1 else None
        if path is not None:
            try:
                found = layers_from_composite(names, json.loads(path.read_text(encoding="utf-8-sig")))
            except (OSError, ValueError):
                found = []
        if not found:
            for layer in names:
                path = files.get(layer.casefold())
                if path is None:
                    continue
                try:
                    found.append(layer_from_json(layer, json.loads(path.read_text(encoding="utf-8-sig"))))
                except (OSError, ValueError):
                    continue
        for layer in found:
            for image in (layer.color, layer.normal, layer.spec):
                if image and not image.startswith("$"):
                    wanted.add(Path(image).name + ".dds")
    return wanted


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


def share_model_images(roots, wanted, extra_roots=()):
    """Put every image a recorded model names into the images folder of the zone that owns the model.

    OAT writes a model's images as ../images/<name> beside the model, in its own zone's dump. A material can name an
    image that a different zone owns, though: the FBI characters use c_gen_arm_rim_mask_c.dds and c_gen_arm_clean_n.dds
    from common_mp. Blender's glTF importer then logs "Missing image file" and leaves that texture off. Each such image
    is copied in from whichever extracted zone has it. `extra_roots` are zones that only lend pictures (the models in
    them are not used). Returns the names that no extracted zone has."""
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
                # $identitynormalmap.dds and the like are the engine's own pictures. A zone that does not have one
                # leaves it off, and the importer already copes with that.
                sources = roots if image.startswith("$") else [*roots, *extra_roots]
                source = next((root / "images" / image for root in sources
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


# Zones that lend pictures to the models of other zones. OAT writes a material's textures into a model only when the zone
# it extracts owns the material. common_mp only refers to the frag grenade, Peacekeeper and tritium materials, which
# patch_mp owns, and code_post_gfx_mp owns the scope pictures the optic materials name.
PICTURE_ZONES = ("patch_mp", "code_post_gfx_mp")


def read_glb(path):
    """The JSON document of a GLB v2 file, and every byte after its JSON chunk (the binary buffer)."""
    raw = Path(path).read_bytes()
    if len(raw) < 20:
        raise ValueError("Truncated GLB header: " + str(path))
    magic, version, total = struct.unpack_from("<4sII", raw, 0)
    size, kind = struct.unpack_from("<I4s", raw, 12)
    if magic != b"glTF" or version != 2 or total != len(raw) or kind != b"JSON" or 20 + size > len(raw):
        raise ValueError("Unsupported or invalid GLB v2: " + str(path))
    return json.loads(raw[20:20 + size].decode("utf-8")), raw[20 + size:]


def write_glb(path, document, tail):
    """Write a GLB v2 with this JSON document ahead of `tail`, replacing the file in one step."""
    path = Path(path)
    body = json.dumps(document, separators=(",", ":")).encode("utf-8")
    body += b" " * (-len(body) % 4)
    data = b"".join((struct.pack("<4sII", b"glTF", 2, 20 + len(body) + len(tail)),
                     struct.pack("<I4s", len(body), b"JSON"), body, tail))
    with tempfile.TemporaryDirectory(dir=path.parent) as temp:
        staged = Path(temp) / path.name
        staged.write_bytes(data)
        staged.replace(path)


def picture_names(material_name):
    """The file names of the colour map and the normal map the game gives a material, as (colours, normals).

    A weapon's material mc/mtl_t6_wpn_grenade_frag is drawn with ~-gmtl_t6_wpn_grenade_frag_col.dds and
    mtl_t6_wpn_grenade_frag_nml.dds; a character's mtl_c_gen_mp_datapad with ~-gc_gen_mp_datapad_c.dds and
    c_gen_mp_datapad_n.dds."""
    base = material_name.rsplit("/", 1)[-1]
    stem = base[4:] if base.lower().startswith("mtl_") else base
    return (("~-g%s_col.dds" % base, "~-g%s_c.dds" % stem, "~-g%s_c.dds" % base),
            ("%s_nml.dds" % base, "%s_n.dds" % stem, "%s_n.dds" % base))


def glb_json(path):
    """The JSON document of a GLB v2, read without loading its binary buffer."""
    with open(path, "rb") as stream:
        head = stream.read(20)
        if len(head) < 20:
            raise ValueError("Truncated GLB header: " + str(path))
        magic, version, _ = struct.unpack_from("<4sII", head, 0)
        size, kind = struct.unpack_from("<I4s", head, 12)
        if magic != b"glTF" or version != 2 or kind != b"JSON":
            raise ValueError("Unsupported or invalid GLB v2: " + str(path))
        body = stream.read(size)
    if len(body) != size:
        raise ValueError("Truncated GLB JSON chunk: " + str(path))
    return json.loads(body.decode("utf-8").rstrip(" \0\t\r\n"))


def drawn_materials(roots, wanted, pictures):
    """How the models of `roots` draw the materials in `wanted` (casefolded names): {name: (colour, normal or None)}.

    Some materials are drawn with pictures that are not named after them: the V-78 VTOL's mtl_veh_t6_v78_vtol_interior
    uses veh_t6_v78_int_c.dds, and the hunter-killer drone's unlit material uses its body's colour map. The zone that
    owns a material writes its pictures into every model that uses it, so one of that zone's models shows them.
    `pictures` maps each file name that some root has (casefolded) to its real spelling; a picture nobody has is not
    offered, and neither are the engine's own ($-named) pictures."""
    found = {}
    for models in index_gltf_models(roots).values():
        for model in models:
            if model.suffix.casefold() != ".glb" or re.search(r"_lod[1-9]\d*$", model.stem, re.IGNORECASE):
                continue
            try:
                document = glb_json(model)
            except (OSError, ValueError):
                continue
            images, textures = document.get("images", []), document.get("textures", [])

            def picture(slot):
                try:
                    uri = unquote(images[textures[slot["index"]]["source"]]["uri"])
                except (KeyError, IndexError, TypeError):
                    return None
                name = uri.removeprefix("../images/")
                if name == uri or name.startswith("$") or Path(name).name != name:
                    return None
                return pictures.get(name.casefold())

            for material in document.get("materials", []):
                key = str(material.get("name", "")).casefold()
                if key not in wanted or key in found:
                    continue
                colour = picture((material.get("pbrMetallicRoughness") or {}).get("baseColorTexture"))
                if colour is not None:
                    found[key] = (colour, picture(material.get("normalTexture")))
    return found


def texture_gaps(roots, wanted):
    """The materials of the recorded models that their GLB gives no colour map: {model path: [(index, name), ...]}.

    OAT leaves the textures out of a material that the zone only refers to. The frag grenade is then drawn plain white
    and the datapad on a soldier's wrist plain grey. Some materials have no picture to find, such as an eye's clear
    cornea or the player's emblem, so a gap is not always fixable."""
    gaps = {}
    index = index_gltf_models(roots)
    for name in sorted(wanted):
        for model in index.get(name, []):
            if model.suffix.casefold() != ".glb":
                continue
            try:
                document = gltf_document(model)
            except (OSError, ValueError) as error:
                print("T6GR: could not read %s to look for missing textures: %s" % (model.name, error), flush=True)
                continue
            for number, material in enumerate(document.get("materials", [])):
                colour = (material.get("pbrMetallicRoughness") or {}).get("baseColorTexture")
                if colour is None and material.get("name"):
                    gaps.setdefault(model, []).append((number, material["name"]))
    return gaps


def attach_missing_textures(gaps, roots):
    """Give each material in `gaps` the pictures the game names after it, from whichever of `roots` has them.

    Rewrites the model's GLB (a cached copy), so running it again finds nothing left to do. The pictures themselves are
    copied beside the model afterwards by share_model_images. Returns "model: material" for each material fixed."""
    pictures = {}
    for root in roots:
        try:
            entries = list(os.scandir(Path(root) / "images"))
        except OSError:
            continue
        for entry in entries:
            if entry.is_file() and not re.search(r"[%#?\s]", entry.name):
                pictures.setdefault(entry.name.casefold(), entry.name)
    fixed = []
    plan = {}
    for model, materials in gaps.items():
        plan[model] = []
        for number, material_name in materials:
            colours, normals = picture_names(material_name)
            colour = next((pictures[n.casefold()] for n in colours if n.casefold() in pictures), None)
            normal = next((pictures[n.casefold()] for n in normals if n.casefold() in pictures), None)
            plan[model].append([number, material_name, colour, normal])
    # A material whose pictures are not named after it is drawn as the zone that owns it draws it.
    leftover = {entry[1].casefold() for entries in plan.values() for entry in entries if entry[2] is None}
    if leftover:
        drawn = drawn_materials(roots, leftover, pictures)
        for entries in plan.values():
            for entry in entries:
                if entry[2] is None and entry[1].casefold() in drawn:
                    entry[2], entry[3] = drawn[entry[1].casefold()]
    for model, entries in plan.items():
        found = [(number, colour, normal) for number, _, colour, normal in entries if colour is not None]
        if not found:
            continue
        try:
            document, tail = read_glb(model)
        except (OSError, ValueError) as error:
            print("T6GR: could not read %s to add its textures: %s" % (model.name, error), flush=True)
            continue
        images = document.setdefault("images", [])
        textures = document.setdefault("textures", [])

        def texture_for(file_name):
            uri = "../images/" + file_name
            image = next((i for i, entry in enumerate(images) if entry.get("uri") == uri), None)
            if image is None:
                images.append({"uri": uri})
                image = len(images) - 1
            texture = next((i for i, entry in enumerate(textures) if entry.get("source") == image), None)
            if texture is None:
                textures.append({"source": image})
                texture = len(textures) - 1
            return texture

        for number, colour, normal in found:
            material = document["materials"][number]
            pbr = material.setdefault("pbrMetallicRoughness", {})
            pbr["baseColorTexture"] = {"index": texture_for(colour)}
            pbr.setdefault("metallicFactor", 0.0)
            if normal is not None and "normalTexture" not in material:
                material["normalTexture"] = {"index": texture_for(normal)}
            fixed.append("%s: %s" % (model.stem.removesuffix("_lod0"), material.get("name", number)))
        try:
            write_glb(model, document, tail)
        except OSError as error:
            print("T6GR: could not add textures to %s: %s" % (model.name, error), flush=True)
            fixed = [entry for entry in fixed if not entry.startswith(model.stem.removesuffix("_lod0") + ": ")]
    return fixed


def picture_zones(helper, zone, cache):
    """The extracted dumps of the zones that lend pictures (PICTURE_ZONES). Never stops the build."""
    found = []
    for name in PICTURE_ZONES:
        lender = zone.parent / (name + ".ff")
        if lender == zone or not lender.is_file():
            continue
        try:
            found.append(extract(helper, lender, cache))
        except Exception as error:
            print("T6GR: could not extract %s for model pictures (they may stay off): %s" % (lender.name, error),
                  flush=True)
    return found


def complete_model_pictures(helper, zone, cache, roots, wanted, fx_roots=()):
    """Make the pictures the recorded models' materials need available beside the models.

    First the images a GLB already names are copied in from whichever zone has them. When some are still missing, or a
    material has no texture at all, the patch zones are extracted as well and lend theirs. Returns the image names that
    no zone has."""
    absent = share_model_images(roots, wanted)
    try:
        gaps = texture_gaps(roots, wanted)
        if absent or gaps:
            lenders = [*fx_roots, *picture_zones(helper, zone, cache)]
            fixed = attach_missing_textures(gaps, [*roots, *lenders])
            if fixed:
                print("T6GR: gave textures to materials their zone only refers to: " + ", ".join(fixed), flush=True)
            absent = share_model_images(roots, wanted, lenders)
    except Exception as error:
        # The pictures are an improvement on a scene that builds without them, so never stop the build for them.
        print("T6GR: could not lend the models their missing pictures (they may stay plain): %s" % error, flush=True)
    return absent


def link_file(source, dest):
    """Put `source` at `dest`: a hard link when the disk allows one, otherwise a copy. An existing `dest` is kept."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    try:
        os.link(source, dest)
        return
    except FileExistsError:
        return
    except OSError:
        pass
    if dest.is_file():
        return
    with tempfile.TemporaryDirectory(dir=dest.parent) as temp:
        staged = Path(temp) / dest.name
        shutil.copyfile(source, staged)
        staged.replace(dest)


def lend_map_assets(map_assets, world, lenders, material_roots=()):
    """Give a map the pictures and prop models its own zone only refers to.

    A map's materials and props can use assets that another zone owns: the parking garage sign and the carrier's aircraft
    pictures belong to common_mp, and so does the V-78 VTOL that Nightclub places. The Unlinker leaves such assets out of
    the map's dump, so the props came out with missing pictures and one prop came out missing altogether. The map's dump
    gets a hard link to each one that a lending zone has. Assets the map owns are never replaced.
    Returns {"models": [...], "images": [...], "absent": [...], "textured": [...], "unplaced": [...]}: what was linked,
    the pictures nobody has, the prop materials that were given pictures ("model: material") and the placed props that
    no zone looked at has a model for."""
    data = world_data(world)
    placed = {row["model"].lstrip(",").casefold() for row in data.get("staticModels", []) if row.get("model")}
    own = index_gltf_models([map_assets])
    lent = index_gltf_models(lenders) if lenders else {}
    models = []
    for name in sorted(placed - own.keys()):
        found = lent.get(name, [])
        if len(found) != 1 or found[0].suffix.casefold() != ".glb":
            continue
        export = next((folder for folder in found[0].parents if folder.name.casefold() == "model_export"), None)
        if export is not None:
            link_file(found[0], map_assets / "model_export" / found[0].relative_to(export))
            models.append(name)
    index = index_gltf_models([map_assets]) if models else own
    # A prop the map owns can still use a material that another zone owns, and the Unlinker then leaves that material's
    # pictures out of the prop (the Pegasus drone's body, the riot shield). Such a material gets the pictures the game
    # names after it; their files are linked in below, with the props' other pictures.
    textured = []
    if lenders:
        gaps = texture_gaps([map_assets], placed)
        if gaps:
            textured = attach_missing_textures(gaps, [map_assets, *lenders])
    # The pictures: those the world's materials draw with (a leading comma marks one the zone only refers to), those
    # their layers and decals draw with, and those the placed props name.
    wanted = set()
    for row in data.get("materials", []):
        name = Path((row.get("colorMap") or "").lstrip(",")).name
        if name:
            wanted.add(name + ".dds")
    if material_roots:
        wanted |= layer_pictures(world, material_roots)
    for name in placed:
        for model in index.get(name, []):
            wanted.update(model_image_names(model))
    images, absent = [], []
    for image in sorted(wanted):
        # $black.dds and the like are the engine's own pictures, which the importer draws as flat colours.
        if image.startswith("$") or (map_assets / "images" / image).is_file():
            continue
        source = next((root / "images" / image for root in lenders if (root / "images" / image).is_file()), None)
        if source is None:
            absent.append(image)
            continue
        link_file(source, map_assets / "images" / image)
        images.append(image)
    unplaced = sorted(placed - index.keys())
    return {"models": models, "images": images, "absent": absent, "textured": textured, "unplaced": unplaced}


def lending_zone(helper, zone, cache):
    """The extracted dump of common_mp, the zone every multiplayer map shares: its generic props and pictures are left out
    of a map's own dump. Returns [] when it is the map's own zone or is not there. Never stops the build."""
    common = zone.parent / "common_mp.ff"
    if common == zone or not common.is_file():
        return []
    try:
        return [extract(helper, common, cache)]
    except Exception as error:
        print("T6GR: could not extract common_mp for the map's missing props and pictures (they may stay off): %s"
              % error, flush=True)
        return []


def complete_map_assets(helper, zone, cache, map_assets, world, lenders, material_roots=()):
    """lend_map_assets, asking the shared zone (common_mp) and then the patch zones when something is still missing.
    Zones are only extracted when the map needs them, and an extraction is kept for the next build. Never stops the
    build."""
    result = {"models": [], "images": [], "absent": [], "textured": [], "unplaced": []}
    try:
        result = lend_map_assets(map_assets, world, lenders, material_roots)
        asked = list(lenders)
        for ask, needed in ((lambda: lending_zone(helper, zone, cache), lambda: result["absent"] or result["unplaced"]),
                            (lambda: picture_zones(helper, zone, cache), lambda: result["absent"])):
            if not needed():
                continue
            more = [root for root in ask() if root not in asked]
            if not more:
                continue
            asked.extend(more)
            again = lend_map_assets(map_assets, world, asked, material_roots)
            result = {"models": result["models"] + again["models"], "images": result["images"] + again["images"],
                      "absent": again["absent"], "textured": result["textured"] + again["textured"],
                      "unplaced": again["unplaced"]}
    except Exception as error:
        print("T6GR: could not borrow the map's missing pictures and props (they may stay missing): %s" % error,
              flush=True)
        return result
    if result["models"] or result["images"]:
        print("T6GR: the map borrowed %d prop model(s) (%s) and %d picture(s) from the shared zones"
              % (len(result["models"]), ", ".join(result["models"][:6]), len(result["images"])), flush=True)
    if result["textured"]:
        print("T6GR: gave textures to %d map prop material(s) their zone only refers to (%s)"
              % (len(result["textured"]), ", ".join(result["textured"][:6])), flush=True)
    if result["absent"]:
        shown = result["absent"][:12]
        print("T6GR: no extracted zone has these map pictures (they stay off): " + ", ".join(shown)
              + (" and %d more" % (len(result["absent"]) - len(shown)) if len(result["absent"]) > len(shown) else ""),
              flush=True)
    return result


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


def pictureless_sprites(sprites, roots):
    """The sprite materials of the capture `sprites` (fx-sprites.jsonl) that no picture in `roots` is drawn with."""
    index = picture_index(os.pathsep.join(str(root) for root in roots))
    return sorted(name for name in sprite_materials(sprites) if name and sprite_picture(index, name) is None)


def patch_effect_zones(helper, zone, cache, sprites, roots):
    """The patch zones that hold effect pictures the take's sprites are drawn with and `roots` lack.

    The muzzle flash, the flame that licks out of a barrel and a few smoke puffs are drawn with pictures the title
    update ships in patch_mp, not with the ones common_mp or the map own. Without them every shot is a plain
    grey puff. The zones are only extracted (once, the dump is cached) when the take has a sprite that needs them,
    and only the ones that supply at least one such picture are returned. Never stops the build."""
    try:
        if not sprites.is_file():
            return []
        needed = pictureless_sprites(sprites, roots)
        if not needed:
            return []
        found = []
        for root in picture_zones(helper, zone, cache):
            index = picture_index(str(root))
            if any(sprite_picture(index, name) for name in needed):
                found.append(root)
        left = pictureless_sprites(sprites, [*roots, *found])
        if left:
            shown = left[:6]
            print("T6GR: no zone has pictures for these effect sprites (they are drawn as plain puffs): "
                  + ", ".join(shown) + (" and %d more" % (len(left) - len(shown)) if len(left) > len(shown) else ""),
                  flush=True)
        return found
    except Exception as error:
        print("T6GR: could not look for the muzzle flash and other patch effect pictures (they may stay plain): %s"
              % error, flush=True)
        return []


def list_owned_models(helper, candidate, timeout=None):
    """(the models `candidate` owns, why none could be listed or ""). The Unlinker lists a reference with a leading
    comma; only the zone that owns a model can write its mesh, so references are ignored."""
    result = subprocess.run([str(helper), "--no-color", "--skip-obj", "--list", str(candidate)],
                            capture_output=True, text=True, errors="replace", timeout=timeout)
    owned = {line[8:].strip().casefold() for line in result.stdout.splitlines()
             if line.startswith("xmodel, ") and not line[8:].startswith(",")}
    note = ""
    if not owned and result.returncode:
        lines = (result.stderr + "\n" + result.stdout).splitlines()
        note = next((line.strip() for line in lines if line.strip()), "")[:160] or "exit code %d" % result.returncode
    return owned, note


def other_zone_files(zone):
    """Zones kept in folders beside zone\\all, where a client or a mod puts its own: the Redacted client's patch_redacted.ff
    is in zone\\redacted. Language folders are left out."""
    files = []
    try:
        folders = sorted(zone.parent.parent.iterdir(), key=lambda p: p.name.casefold())
        for folder in folders:
            if not folder.is_dir() or folder.resolve() == zone.parent.resolve():
                continue
            found = sorted(folder.glob("*.ff"), key=lambda p: p.name.casefold())
            if found and not all(LANGUAGE_ZONE.match(p.name) for p in found):
                files.extend(found)
    except OSError:
        pass
    return files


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
        owned, _ = list_owned_models(helper, candidate)
        if owned & missing:
            root = extract(helper, candidate, cache)
            roots.append(root)
            missing -= index_gltf_models([root]).keys()
    # What no zone of the game owns may be in a zone a client or mod keeps beside them. Trying those never stops the
    # build: a zone the Unlinker cannot read (a client's own format) is noted in the log and the models are left out.
    unreadable = []
    for candidate in (other_zone_files(zone) if missing else []):
        if not missing:
            break
        try:
            owned, note = list_owned_models(helper, candidate, timeout=120)
            if owned & missing:
                root = extract(helper, candidate, cache)
                roots.append(root)
                missing -= index_gltf_models([root]).keys()
            elif note:
                unreadable.append("%s\\%s (%s)" % (candidate.parent.name, candidate.name, note))
        except (OSError, subprocess.SubprocessError) as error:
            unreadable.append("%s\\%s (%s)" % (candidate.parent.name, candidate.name, str(error)[:120]))
    # Some models belong to no zone of the game: the guns a client or a server mod adds (Redacted's MSR and PPSh, a
    # server's custom weapons) live in that mod's own files. No mesh can be written for them, and one such gun held by
    # another player must not cost the whole scene. Leave them out and say so (the status line shows this line).
    omitted = set(missing)
    if omitted:
        print(LEFT_OUT + ", ".join(sorted(omitted)), flush=True)
        if unreadable:
            print("T6GR: these zones could not be read, so they may hold the left-out models: " + "; ".join(unreadable),
                  flush=True)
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
    fx_roots = effect_picture_zones(helper, zone, cache, [map_assets] + roots)
    absent = [name for name in complete_model_pictures(helper, zone, cache, roots, wanted - omitted, fx_roots)
              if not name.startswith("$")]
    if absent:
        print("T6GR: no extracted zone has these model images (they stay off): " + ", ".join(absent), flush=True)
    # The surfaces' shaders: the game's material files say what each layer of a surface is and which pictures it draws
    # with. A zone whose materials the map used (common_mp) also lends the pictures of those materials.
    material_roots, material_owners = map_material_roots(helper, zone, cache, map_assets, worlds[0])
    lenders = [*fx_roots, *roots[1:]]
    for owner in material_owners:
        try:
            lender = extract(helper, owner, cache)
            if lender not in lenders:
                lenders.append(lender)
        except Exception as error:
            print("T6GR: could not extract %s for the map's material pictures (they may stay off): %s"
                  % (owner.name, error), flush=True)
    complete_map_assets(helper, zone, cache, map_assets, worlds[0], lenders, material_roots)
    sprite_roots = [*fx_roots, *patch_effect_zones(helper, zone, cache, take.parent / "fx-sprites.jsonl",
                                                   [map_assets, *roots, *fx_roots])]
    build(take, worlds[0], roots, take.parent / "scene.blend", renderer=args.renderer,
          texture_root=map_assets, cache_root=cache / "blender-maps", fx_roots=sprite_roots, omit_models=omitted,
          material_roots=material_roots)


if __name__ == "__main__":
    main()
