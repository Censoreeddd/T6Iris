"""Blender CLI entry point for the experimental native-OAT T6GR scene path."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import sys
import time
import traceback
import uuid
from pathlib import Path

import addon_utils
import bpy

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from native_oat.bo2_material import material_files
from native_oat.gfxworld import GfxWorldDump
from native_oat.glb_adapter import import_t6gr_glb_tracks, index_gltf_models, _import_gltf_model, strip_static_rigs
from native_oat.viewport import merge_prop_parts

def _status(folder, message):
    temporary = folder / "native-oat-build.partial"
    temporary.write_text(message + "\n", encoding="utf-8")
    os.replace(temporary, folder / "native-oat-build.txt")
    print(message, flush=True)


def _enable_gltf_importer():
    if not hasattr(bpy.ops.import_scene, "gltf"):
        for module in ("io_scene_gltf2",):
            try:
                addon_utils.enable(module, default_set=True)
            except Exception:
                pass
    if not hasattr(bpy.ops.import_scene, "gltf"):
        raise RuntimeError("Blender's glTF 2.0 importer is unavailable")


def _convert_octane_materials():
    from octane.utils.converters.common import convert_beside_cycles_nodes

    materials = {slot.material for obj in bpy.data.objects if obj.type == "MESH"
                 for slot in obj.material_slots if slot.material and slot.material.node_tree}
    converted, skipped = 0, []
    for material in sorted(materials, key=lambda item: item.name):
        if convert_beside_cycles_nodes(material):
            converted += 1
        else:
            skipped.append(material.name)
    if not converted:
        raise RuntimeError("Octane did not convert any T6GR materials")
    return {"materials_converted": converted, "unconverted_materials": skipped}


def _add_default_lighting(scene, parent):
    """Give the scene a sky and a sun.

    The exported scene has no world and no lights of its own (BO2's lighting is not reconstructed), so a rendered view
    of it is black. The sky is a world named T6GR Sky and the sun a light named T6GR Sun inside a T6GR lighting
    collection, so they can be edited, hidden or deleted without touching anything else. A scene that already has a
    world is left alone."""
    import math

    if scene.world is not None:
        return None
    elevation = math.radians(50.0)
    rotation = math.radians(35.0)
    world = bpy.data.worlds.new("T6GR Sky")
    nodes = world.node_tree.nodes
    sky = nodes.new("ShaderNodeTexSky")
    sky.sun_disc = False  # the sun light below is the sun; the sky's own disc would light the scene twice
    sky.sun_elevation = elevation
    sky.sun_rotation = rotation
    world.node_tree.links.new(sky.outputs["Color"], nodes["Background"].inputs["Color"])
    scene.world = world
    collection = bpy.data.collections.new("T6GR lighting")
    parent.children.link(collection)
    light = bpy.data.lights.new("T6GR Sun", "SUN")
    light.energy = 4.0
    light.angle = math.radians(0.53)
    sun = bpy.data.objects.new("T6GR Sun", light)
    # A sun light shines down its -Z axis. This rotation sends it the way the sky's own sun would.
    sun.rotation_euler = (math.pi / 2 - elevation, 0.0, math.pi - rotation)
    collection.objects.link(sun)
    return {"world": world.name, "sun": sun.name, "sun_strength": light.energy,
            "sun_elevation_degrees": math.degrees(elevation)}


def _place_static_models(dump, target, model_index, world_scale):
    from mathutils import Matrix, Vector

    sources = {}
    missing = set()
    count = 0
    placed = {}
    sizes = {}  # per model: the objects its source collection held as imported and as merged
    skeletons = 0
    for placement in dump.data.get("staticModels", []):
        # A leading comma marks a model the map's zone only refers to (another zone owns it); its file is found by the name.
        name = placement["model"].lstrip(",")
        candidates = model_index.get(name.casefold(), [])
        if len(candidates) != 1:
            missing.add(name)
            continue
        if name not in sources:
            sources[name] = bpy.data.collections.new("T6GR prop | " + name)
            _import_gltf_model(candidates[0], sources[name])
            imported = len(sources[name].objects)
            # A static prop has no use for a skeleton, and a skinned one cannot be merged with it.
            skeletons += strip_static_rigs(sources[name])
            # One mesh object per prop instead of a root empty plus one per material: every placement of the prop is
            # that many fewer objects for Blender to draw on every redraw.
            merge_prop_parts(sources[name], name)
            sizes[name] = (imported, len(sources[name].objects))
        instance = bpy.data.objects.new(name, None)
        instance.instance_type = "COLLECTION"
        instance.instance_collection = sources[name]
        # The empty only says where the prop stands. Hidden in the viewport it is one more object per prop that
        # Blender does not have to draw; the prop itself still shows and renders.
        instance.show_instancer_for_viewport = False
        target.objects.link(instance)
        placed[name] = placed.get(name, 0) + 1
        axes = Matrix(tuple(placement[f"axis{i}"] for i in range(3))).transposed()
        instance.matrix_world = (
            Matrix.Translation(Vector(placement["origin"]) * world_scale)
            @ axes.to_4x4() @ Matrix.Scale(placement["scale"] * world_scale, 4)
        )
        count += 1
    materials = {slot.material for source in sources.values() for obj in source.objects
                 for slot in obj.material_slots if slot.material}
    as_imported = sum(sizes[name][0] * number for name, number in placed.items())
    merged = sum(sizes[name][1] * number for name, number in placed.items())
    print("Static models: %d placed, %d objects to draw instead of %d as imported" % (count, merged, as_imported),
          flush=True)
    return {"static_models_placed": count, "missing_static_models": sorted(missing),
            "prop_skeletons_removed": skeletons,
            "prop_models_merged": sum(1 for before, after in sizes.values() if after < before),
            "prop_objects_as_imported": as_imported,
            "prop_objects_merged": merged,
            "prop_cutout_materials": sum(1 for material in materials if material.get("t6gr_cutout_alpha")),
            "prop_shadow_only_materials": sorted(m.name for m in materials if m.get("t6gr_shadow_only")),
            "prop_invisible_materials": sorted(m.name for m in materials if m.get("t6gr_invisible"))}


def _compose_map(dump, parent, *, cache_root, world_scale, vertex_stride, uv_offset, texture_root,
                 static_model_root=None, material_roots=()):
    name = "T6GR Map"
    model_index = index_gltf_models([static_model_root]) if static_model_root else {}
    cache = None
    if cache_root:
        # The converter's own code decides what a cached map holds, so it names the cache's generation: a file of an
        # older generation can never be read again and is removed once a new one is written (see prune_map_cache).
        generation = hashlib.sha256()
        generation.update(repr((bpy.app.version, world_scale, vertex_stride, uv_offset)).encode())
        for path in (Path(__file__), Path(__file__).with_name("glb_adapter.py"),
                     Path(__file__).with_name("cutout.py"), Path(__file__).with_name("viewport.py"),
                     Path(__file__).with_name("world.py"), Path(__file__).with_name("bo2_material.py"),
                     Path(sys.modules[GfxWorldDump.__module__].__file__)):
            if path.is_file():
                with path.open("rb") as stream:
                    generation.update(hashlib.file_digest(stream, "sha256").digest())
        generation = generation.hexdigest()[:10]
        digest = hashlib.sha256(generation.encode())
        for path in (dump.json_path, dump.vd0_path, dump.vd1_path, dump.index_path):
            if not path.is_file():
                continue
            with path.open("rb") as stream:
                digest.update(hashlib.file_digest(stream, "sha256").digest())
        # The pictures, models and material files are told apart by name, size and modified time. That is what the
        # extraction cache itself goes by, and reading every picture of a map back just to hash it cost seconds a build.
        def signature(label, path):
            info = path.stat()
            digest.update(repr((label, info.st_size, info.st_mtime_ns)).encode())

        for material, path in sorted(material_files([root for root in (texture_root, *material_roots) if root]).items()):
            signature(material, path)
        if texture_root:
            for path in sorted(Path(texture_root).rglob("*.dds")):
                signature(path.stem.casefold(), path)
        for asset in sorted({row["model"].lstrip(",").casefold() for row in dump.data.get("staticModels", [])}):
            for path in sorted(model_index.get(asset, [])):
                signature(asset, path)
        cache = Path(cache_root).resolve() / ("%s-%s.blend" % (generation, digest.hexdigest()[:40]))
        if cache.is_file():
            with bpy.data.libraries.load(str(cache)) as (source, target):
                if name not in source.collections:
                    raise ValueError("Invalid T6GR map cache: " + str(cache))
                target.collections = [name]
            collection = target.collections[0]
            parent.children.link(collection)
            return json.loads(collection["t6gr_map_report"])

    collection = bpy.data.collections.new(name)
    parent.children.link(collection)
    _, report = dump.compose_world_mesh(
        bpy, collection=collection, unit_scale=world_scale,
        vertex_stride=vertex_stride, uv_offset=uv_offset, texture_root=texture_root,
        material_roots=[root for root in material_roots if root]
    )
    if static_model_root:
        props = bpy.data.collections.new("Static models")
        collection.children.link(props)
        report.update(_place_static_models(dump, props, model_index, world_scale))
        report["static_model_placements_not_composed"] -= report["static_models_placed"]
    if cache:
        cache.parent.mkdir(parents=True, exist_ok=True)
        collection["t6gr_map_report"] = json.dumps(report)
        staged = cache.with_name(uuid.uuid4().hex + ".blend")
        try:
            bpy.data.libraries.write(str(staged), {collection}, fake_user=True, compress=True)
            os.replace(staged, cache)
        finally:
            staged.unlink(missing_ok=True)
        prune_map_cache(cache.parent, generation)
    return report


_CACHED_MAP = re.compile(r"^(?:(?P<generation>[0-9a-f]{10})-[0-9a-f]{40}|[0-9a-f]{64})\.blend$")
_LEFTOVER = re.compile(r"^[0-9a-f]{32}\.blend$")


def prune_map_cache(folder, generation, *, leftover_seconds=24 * 3600):
    """Remove the cached maps that this converter can no longer read, so the folder does not grow by a copy of every map
    with each update (a map is about a hundred megabytes).

    A cached map belongs to the generation of converter code that wrote it; only files named like the cache's own
    (``<generation>-<digest>.blend``, or the bare digests older versions wrote) and of another generation are removed,
    and so are half-written files left by an interrupted build that are a day old. Anything else in the folder is
    left alone. Never raises: a file that is in use is simply kept."""
    now = time.time()
    removed = 0
    try:
        entries = list(Path(folder).iterdir())
    except OSError:
        return 0
    for path in entries:
        try:
            if not path.is_file():
                continue
            found = _CACHED_MAP.match(path.name)
            stale = found is not None and found.group("generation") != generation
            if not stale and _LEFTOVER.match(path.name):
                stale = now - path.stat().st_mtime > leftover_seconds
            if stale:
                path.unlink()
                removed += 1
        except OSError:
            continue
    if removed:
        print("T6GR: removed %d cached map(s) written by an older version of the converter" % removed, flush=True)
    return removed


def build(take_path, gfxworld_path, glb_roots, output_path, *, world_scale=0.0254,
          vertex_stride=36, uv_offset=20, renderer="CYCLES", texture_root=None, cache_root=None, fx_roots=None,
          omit_models=(), material_roots=()):
    t6gr_root = Path(__file__).resolve().parent.parent
    if str(t6gr_root) not in sys.path:
        sys.path.insert(0, str(t6gr_root))
    from io_anim_t6gr.importer import import_recording
    from io_anim_t6gr.reader import Recording

    take_path = Path(take_path).resolve()
    gfxworld_path = Path(gfxworld_path).resolve()
    output_path = Path(output_path).resolve()
    recording = Recording(str(take_path))
    dump = GfxWorldDump(gfxworld_path)
    glb_roots = [Path(path).resolve() for path in glb_roots]
    if renderer not in ("CYCLES", "OCTANE"):
        raise ValueError("Unsupported renderer: " + renderer)

    bpy.ops.wm.read_homefile(use_empty=True)
    if renderer == "CYCLES":
        bpy.context.scene.render.engine = "CYCLES"
        # The rendered viewport is what a scene this size is slowest in. Cycles falls back to the CPU on its own when
        # Blender's preferences have no GPU set up, so this costs nothing where there is none.
        bpy.context.scene.cycles.device = "GPU"
    else:
        try:
            addon_utils.enable("octane", default_set=True)
            bpy.context.scene.render.engine = "octane"
        except Exception as error:
            raise RuntimeError("Octane was requested but its Blender integration is unavailable") from error
    _enable_gltf_importer()

    scene = bpy.context.scene
    scene_collection = bpy.data.collections.new("T6GR Native OAT | " + dump.name)
    scene.collection.children.link(scene_collection)
    take_collection = bpy.data.collections.new("T6GR GLB actors and camera")
    scene_collection.children.link(take_collection)

    _status(output_path.parent, "Composing patched OAT GfxWorld static surfaces")
    map_report = _compose_map(
        dump, scene_collection, cache_root=cache_root, world_scale=world_scale,
        vertex_stride=vertex_stride, uv_offset=uv_offset, texture_root=texture_root,
        static_model_root=texture_root, material_roots=list(material_roots),
    )
    _status(output_path.parent, "Importing T6GR camera track")
    camera_result = import_recording(
        bpy.context, str(take_path), [], categories=[], scene_effects=True, preset="CUSTOM",
        timing="SOURCE", motion_storage="SAMPLED", world_scale=world_scale,
        model_units="INCH", material_type="OCTANE" if renderer == "OCTANE" else "BLENDER",
        fx_texture_root=os.pathsep.join(dict.fromkeys(
            str(Path(path).resolve()) for path in [texture_root, *(fx_roots or []), *glb_roots] if path))
    )
    master = camera_result["master"]
    camera_result["camera"].name = "T6GR POV"

    _status(output_path.parent, "Importing and bone-matching OAT GLB actor models")
    actor_result = import_t6gr_glb_tracks(
        bpy.context, recording, glb_roots, take_collection, master,
        world_scale=world_scale, model_units="INCH", frame_step=1.0, omit=omit_models
    )
    if actor_result["omitted"]:
        # Said in the scene as well as the build log, so nobody wonders where a recorded gun went.
        scene["t6gr_omitted_models"] = ", ".join(sorted(actor_result["omitted"]))
    octane_report = None
    if renderer == "OCTANE":
        _status(output_path.parent, "Converting assembly materials to Octane")
        octane_report = _convert_octane_materials()
    lighting = None
    if renderer == "CYCLES":
        _status(output_path.parent, "Adding the default sky and sun")
        lighting = _add_default_lighting(scene, scene_collection)
    report = {
        "experimental": True,
        "take": str(take_path),
        "gfxworld": str(gfxworld_path),
        "renderer_requested": renderer,
        "world_scale": world_scale,
        "map": map_report,
        "capture": camera_result["report"],
        "octane": octane_report,
        "lighting": lighting,
        "actors": actor_result["audits"],
        "actor_tracks_imported": len(actor_result["instances"]),
        "omitted_models": actor_result["omitted"],
        "limitations": [
            "Inline brush-model surfaces are not composed.",
            "Map materials are built from the game's own material files (shader name, colour, normal and specular maps, "
            "decal layers mixed by vertex colour as C2M does) and report missing images; a material the Unlinker did "
            "not write falls back to its colour map alone.",
            "BO2 lightmaps are not reconstructed.",
            "GLB joint-name coverage is checked, but actual Rush rest-pose, axis, unit, and renderer validation remains required.",
        ] + (["The default sky and sun are placeholders; BO2's own lighting is not reproduced."] if lighting else []),
    }
    report_path = output_path.with_suffix(".native-oat-report.json")
    report_path.write_text(json.dumps(report, indent=2), encoding="utf-8")
    scene.name = "T6GR Native OAT | " + dump.name
    recipe = take_path.parent.parent / "Pass 0.iris-take.json"
    if not camera_result["report"].get("resolution") and recipe.is_file():
        size = json.loads(recipe.read_text(encoding="utf-8-sig")).get("capture", {}).get("output_size")
        if (isinstance(size, list) and len(size) == 2
                and all(type(value) is int and 4 <= value <= 65536 for value in size)):
            scene.render.resolution_x, scene.render.resolution_y = size
    scene.render.resolution_percentage = 100
    scene.frame_start = 0
    scene.frame_end = recording.frame_count - 1
    scene.camera = camera_result["camera"]
    temporary = output_path.with_name(output_path.stem + ".partial.blend")
    temporary.unlink(missing_ok=True)
    if "FINISHED" not in bpy.ops.wm.save_as_mainfile(filepath=str(temporary), compress=True):
        raise RuntimeError("Blender failed to save the experimental scene")
    os.replace(temporary, output_path)
    _status(output_path.parent, "Saved experimental scene; see " + report_path.name)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("take", type=Path)
    parser.add_argument("gfxworld_json", type=Path)
    parser.add_argument("output_blend", type=Path)
    parser.add_argument("--glb-root", action="append", required=True,
                        help="OAT model export folder; repeat for additional roots")
    parser.add_argument("--renderer", choices=("CYCLES", "OCTANE"), default="CYCLES")
    parser.add_argument("--texture-root", type=Path, help="Directory containing exported map DDS images")
    parser.add_argument("--material-root", action="append", default=[], type=Path,
                        help="Folder holding a materials directory the Unlinker wrote; repeat for more")
    parser.add_argument("--map-cache", type=Path, help="Reusable directory for built Blender maps")
    parser.add_argument("--world-scale", type=float, default=0.0254)
    parser.add_argument("--vertex-stride", type=int, default=36)
    parser.add_argument("--uv-offset", type=int, default=20)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    output = args.output_blend.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    try:
        build(args.take, args.gfxworld_json, args.glb_root, output,
              world_scale=args.world_scale, vertex_stride=args.vertex_stride,
              uv_offset=args.uv_offset, renderer=args.renderer, texture_root=args.texture_root,
              cache_root=args.map_cache, material_roots=args.material_root)
    except Exception as error:
        _status(output.parent, "Native OAT scene build failed: " + str(error))
        traceback.print_exc()
        raise


if __name__ == "__main__":
    main()
