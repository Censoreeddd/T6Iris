"""Experimental OAT GLB joint audit and T6GR bone-track adapter.

The current supported importer uses SEModel. This module is isolated so the
OAT GLB route can be evaluated without changing that importer.
"""

from __future__ import annotations

import hashlib
import json
import os
import struct
from pathlib import Path

from native_oat import skin
from native_oat.cutout import fix_material


def gltf_document(path):
    """Read JSON from a .gltf or GLB v2 without depending on Blender."""
    path = Path(path)
    raw = path.read_bytes()
    if path.suffix.casefold() != ".glb":
        return json.loads(raw.decode("utf-8-sig"))
    if len(raw) < 20:
        raise ValueError("Truncated GLB header: " + str(path))
    magic, version, total_length = struct.unpack_from("<4sII", raw, 0)
    if magic != b"glTF" or version != 2 or total_length != len(raw):
        raise ValueError("Unsupported or invalid GLB v2: " + str(path))
    offset = 12
    while offset + 8 <= len(raw):
        size, chunk_type = struct.unpack_from("<I4s", raw, offset)
        offset += 8
        end = offset + size
        if end > len(raw):
            raise ValueError("GLB chunk overruns the file: " + str(path))
        if chunk_type == b"JSON":
            return json.loads(raw[offset:end].decode("utf-8").rstrip(" \0\t\r\n"))
        offset = end
    raise ValueError("GLB has no JSON chunk: " + str(path))


def gltf_joint_names(path):
    """Return the union of node names referenced by glTF skin joint lists."""
    document = gltf_document(path)
    nodes = document.get("nodes", [])
    names = set()
    for skin in document.get("skins", []):
        for node_index in skin.get("joints", []):
            if not isinstance(node_index, int) or not 0 <= node_index < len(nodes):
                raise ValueError("Invalid skin joint node index in " + str(path))
            name = nodes[node_index].get("name")
            if name:
                names.add(name)
    return names


def required_bones(recording, model_id):
    ids = set()
    for key, track in recording.tracks.items():
        if key[2] == model_id:
            ids.update(track["bones"])
    return {recording.bones[bone_id] for bone_id in ids}


def audit_glb_for_model(recording, model_id, path):
    expected = required_bones(recording, model_id)
    actual = gltf_joint_names(path)
    missing = sorted(expected - actual)
    return {
        "model_id": model_id,
        "model_name": recording.models[model_id],
        "path": str(Path(path).resolve()),
        "required_bones": sorted(expected),
        "glb_skin_joints": sorted(actual),
        "missing_bones": missing,
        "compatible_by_name": bool(expected) and not missing,
        "rigid_or_unskinned": not actual,
        "note": ("GLB joint name coverage only; transforms, rest pose, axes and units still need in-Blender verification."
                 if not missing else "The GLB cannot receive all recorded T6GR bone channels by exact name."),
    }


def index_gltf_models(roots):
    """Index exact names and OpenAssetTools' highest detail model exports."""
    result = {}
    for root in roots:
        root = Path(root)
        if not root.is_dir():
            continue
        for directory, _, filenames in os.walk(root):
            for filename in filenames:
                path = Path(directory, filename)
                if path.suffix.casefold() not in (".glb", ".gltf"):
                    continue
                stem = path.stem.casefold()
                export_folder = next((folder for folder in path.parents
                                      if folder.name.casefold() == "model_export"), None)
                if export_folder is not None and stem.endswith("_lod0"):
                    relative = path.relative_to(export_folder)
                    stem = relative.with_name(stem.removesuffix("_lod0")).as_posix().casefold()
                matches = result.setdefault(stem, [])
                if path not in matches:
                    matches.append(path)
    return result


def _link_object(obj, collection):
    for old in list(obj.users_collection):
        if old != collection:
            old.objects.unlink(obj)
    if collection not in obj.users_collection:
        collection.objects.link(obj)


def _clone_objects(objects, collection):
    """Copy a GLB object hierarchy, sharing mesh data but isolating armatures."""
    clones = {}
    for source in objects:
        clone = source.copy()
        if source.type == "ARMATURE" and source.data:
            clone.data = source.data.copy()
        elif source.data:
            clone.data = source.data
        if clone.animation_data:
            clone.animation_data_clear()
        collection.objects.link(clone)
        clones[source] = clone
    for source, clone in clones.items():
        world = source.matrix_world.copy()
        clone.parent = clones.get(source.parent)
        clone.matrix_world = world
        for modifier in clone.modifiers:
            if modifier.type == "ARMATURE" and modifier.object in clones:
                modifier.object = clones[modifier.object]
    return clones


def _bone_shapes(objects):
    """The objects the importer made only to draw the skeletons' bones with."""
    return {bone.custom_shape for obj in objects if obj.type == "ARMATURE" and obj.pose is not None
            for bone in obj.pose.bones if bone.custom_shape is not None}


def quiet_rigs(objects):
    """Leave the imported skeletons working and out of the way; return the objects without the importer's helpers.

    Blender's glTF importer draws every bone as an icosphere (one shared object, referenced by each bone) and keeps the
    skeleton in front of the model. A character has about a hundred bones, so each one arrives wrapped in a hundred
    balls that the viewport has to draw on every redraw and that hide the model. The bones keep skinning and keying
    exactly as before; they are only no longer drawn until Edit T6GR Rig asks for them."""
    import bpy
    from io_anim_t6gr.rig_display import hide_bones

    shapes = _bone_shapes(objects)
    for obj in objects:
        if obj.type != "ARMATURE":
            continue
        for bone in obj.pose.bones:
            bone.custom_shape = None
        obj.show_in_front = False
        obj.data.display_type = "STICK"
        obj.data.show_bone_custom_shapes = False
        hide_bones(obj)
    kept = [obj for obj in objects if obj not in shapes]
    for shape in shapes:
        mesh = shape.data if shape.type == "MESH" else None
        bpy.data.objects.remove(shape, do_unlink=True)
        if mesh is not None and mesh.users == 0:
            bpy.data.meshes.remove(mesh)
    for collection in list(bpy.data.collections):
        if collection.name.startswith("glTF_not_exported") and not collection.objects and not collection.children:
            bpy.data.collections.remove(collection)
    return kept


def strip_static_rigs(collection):
    """Remove the skeletons from a prop that stands still, and return how many it removed.

    A map's static models are never posed, so a skinned prop's armature, armature modifier and vertex groups can only
    cost time: an extra object to draw and to evaluate for each of them. The glTF importer builds the mesh in the
    pose the skeleton rests in, which is the pose the skin leaves it in with no animation, so the mesh stays where
    and what it was. A rig it cannot take apart safely is left alone."""
    import bpy
    from native_oat.viewport import world_matrix

    removed = 0
    for rig in [obj for obj in collection.objects if obj.type == "ARMATURE"]:
        skinned = [obj for obj in collection.objects if obj.type == "MESH"
                   and any(modifier.type == "ARMATURE" and modifier.object == rig for modifier in obj.modifiers)]
        worlds = {obj: world_matrix(obj) for obj in skinned}
        children = [obj for obj in collection.objects if obj.parent == rig and obj not in skinned]
        if any(matrix is None for matrix in worlds.values()) or any(world_matrix(obj) is None for obj in children):
            continue
        worlds.update({obj: world_matrix(obj) for obj in children})
        for obj in skinned:
            for modifier in [item for item in obj.modifiers if item.type == "ARMATURE" and item.object == rig]:
                obj.modifiers.remove(modifier)
            obj.vertex_groups.clear()
        for obj, matrix in worlds.items():
            obj.parent = None
            obj.matrix_parent_inverse.identity()
            obj.matrix_basis = matrix
        armature = rig.data
        bpy.data.objects.remove(rig, do_unlink=True)
        if armature is not None and armature.users == 0:
            bpy.data.armatures.remove(armature)
        removed += 1
    return removed


def _import_gltf_model(path, collection):
    import bpy
    import tempfile

    before = set(bpy.data.objects)
    export_folder = next((folder for folder in path.parents if folder.name.casefold() == "model_export"), None)
    if path.suffix.casefold() == ".glb" and export_folder and path.parent != export_folder:
        # OAT writes ../images for every model, including namespaced models
        # one or more directories below model_export.
        raw = path.read_bytes()
        length, chunk_type = struct.unpack_from("<I4s", raw, 12)
        if chunk_type != b"JSON":
            raise ValueError("Invalid OAT GLB header: " + str(path))
        document = json.loads(raw[20:20 + length])
        for image in document.get("images", []):
            uri = image.get("uri", "")
            if uri.startswith("../images/"):
                target = export_folder.parent / "images" / uri.removeprefix("../images/")
                image["uri"] = Path(os.path.relpath(target, path.parent)).as_posix()
        chunk = json.dumps(document, separators=(",", ":")).encode("utf-8")
        chunk += b" " * (-len(chunk) % 4)
        remainder = raw[20 + length:]
        with tempfile.NamedTemporaryFile(dir=path.parent, suffix=".glb", delete=False) as stream:
            fixed = Path(stream.name)
            stream.write(struct.pack("<4sIII4s", b"glTF", 2, 20 + len(chunk) + len(remainder), len(chunk), b"JSON"))
            stream.write(chunk)
            stream.write(remainder)
        try:
            bpy.ops.import_scene.gltf(filepath=str(fixed))
        finally:
            fixed.unlink(missing_ok=True)
    else:
        bpy.ops.import_scene.gltf(filepath=str(path))
    objects = [obj for obj in bpy.data.objects if obj not in before]
    if not objects:
        raise RuntimeError("Blender imported no objects from OAT GLB: " + str(path))
    for obj in objects:
        _link_object(obj, collection)
    # The importer's bone icospheres would render as white balls at the origin of every rigged model, and drawn they
    # bury it. They are removed and the bones are hidden (quiet_rigs).
    objects = quiet_rigs(objects)
    materials = {}
    for obj in objects:
        for slot in obj.material_slots:
            if slot.material is not None:
                materials.setdefault(slot.material.name, slot.material)
    # Skin materials arrive with mask images as their colour (see skin.py). Only the game's character models are
    # touched; a prop with "arm" or "head" in a material name is not a person.
    if skin.is_character(path.stem):
        skin.fix_materials(materials.values(), _image_folders(path, export_folder))
    # The export carries no alpha mode, so cutout textures arrive opaque.
    for material in materials.values():
        fix_material(material)
    return objects


# Zones' images folders other than the model's own; shared character maps (eyes, arms, mouths) are looked up in them
# when the model's zone lacks them. import_t6gr_glb_tracks fills it in from the models it indexes.
shared_image_folders = []


def _image_folders(path, export_folder):
    own = (export_folder.parent if export_folder is not None else path.parent.parent) / "images"
    return [own] + [folder for folder in shared_image_folders if folder != own]


# A game skeleton can carry helper joints that never skin the mesh, and OAT leaves them out of the GLB: the
# campaign soldier c_usa_cia_combat_masonjr_fb records pelvis, torso_stabilizer, back_low, back_mid, neck, head
# and shoulder next to the 125 j_* bones that do the skinning. Poses are keyed by bone name, so a recorded bone the
# GLB lacks has nothing to drive and is skipped. A skeleton that lacks more than this share is a different
# model, and still stops the build.
IGNORED_MISSING_SHARE = 0.10


def _choose_rig(objects, expected, model_name, audit=None):
    rigs = [obj for obj in objects if obj.type == "ARMATURE"]
    if not rigs:
        raise RuntimeError("OAT GLB has no imported armature for T6GR model " + model_name)
    ranked = sorted(((len(expected & {bone.name for bone in rig.pose.bones}), rig) for rig in rigs),
                    key=lambda row: row[0], reverse=True)
    rig = ranked[0][1]
    actual = {bone.name for bone in rig.pose.bones}
    missing = sorted(expected - actual)
    if missing:
        if len(missing) > len(expected) * IGNORED_MISSING_SHARE:
            raise RuntimeError("T6GR bone names missing from OAT GLB %s: %s" %
                               (model_name, ", ".join(missing)))
        if audit is not None:
            audit["ignored_missing_bones"] = missing
            audit["note"] = ("%d recorded helper bone(s) are not in the GLB and are skipped; the other %d bones "
                             "are keyed by exact name." % (len(missing), len(expected) - len(missing)))
    return rig


def _rig_omitted_root(context, collection, model_path, model_name, expected, meshes):
    import bpy

    export_folder = next((folder for folder in model_path.parents
                          if folder.name.casefold() == "model_export"), None)
    if export_folder is None:
        return None
    metadata = export_folder.parent / "xmodel" / (model_name + ".json")
    if not metadata.is_file() or len(expected) != 1 or not meshes:
        return None
    description = json.loads(metadata.read_text(encoding="utf-8"))
    root_name = description.get("rootBoneName")
    if root_name is None and description.get("type") == "rigid" and len(expected) == 1:
        # A rigid model has a single bone, and OAT names it in the xmodel JSON only for some models (the hunter-killer
        # drone's has no name). The one bone the take recorded for such a model is that bone.
        root_name = next(iter(expected))
    if expected != {root_name}:
        return None
    rig = bpy.data.objects.new(model_name + " | Rigid", bpy.data.armatures.new(model_name))
    collection.objects.link(rig)
    context.view_layer.objects.active = rig
    rig.select_set(True)
    bpy.ops.object.mode_set(mode="EDIT")
    bone = rig.data.edit_bones.new(root_name)
    bone.tail.y = 1.0
    bpy.ops.object.mode_set(mode="OBJECT")
    for mesh in meshes:
        world = mesh.matrix_world.copy()
        mesh.parent = rig
        mesh.matrix_world = world
        group = mesh.vertex_groups.new(name=root_name)
        group.add(list(range(len(mesh.data.vertices))), 1.0, "REPLACE")
        modifier = mesh.modifiers.new("T6GR Rigid Skin", "ARMATURE")
        modifier.object = rig
    # The single bone only carries the model's animation, so it is kept out of the viewport like every other rig's bones.
    from io_anim_t6gr.rig_display import hide_bones
    rig.show_in_front = False
    rig.data.display_type = "STICK"
    hide_bones(rig)
    return rig


# A take now and then has no entry for a model on a single frame, with the model there on the frames either side.
# Shown as it is, the model blinks out for that frame: a first-person gun or a placed actor flickers all through
# playback. In the four takes looked at, a hole is either 1 frame or 48 to 78 frames long (0.19 to 0.31 s at 250 fps)
# and never between. Holes up to FILL_GAP_SECONDS are bridged: the model stays visible and takes the pose between its
# neighbours. Longer holes are left as recorded.
FILL_GAP_SECONDS = 0.04


def _frames_shown(frames, fps):
    """The frames a track's model is visible on: those it was recorded on, plus the short holes between them."""
    limit = max(1, int(fps * FILL_GAP_SECONDS))
    shown = set(frames)
    ordered = sorted(shown)
    for before, after in zip(ordered, ordered[1:]):
        if 1 < after - before <= limit + 1:
            shown.update(range(before + 1, after))
    return shown


def _animate_track(recording, key, root, meshes, master, *, world_scale=0.0254,
                   model_units="INCH", frame_offset=0.0, frame_step=1.0):
    import numpy as np
    from io_anim_t6gr.importer import bind, curve_clock, curves, pose_layout, sample_rig

    unit_scale = {"RAW": 1.0, "CM": 0.01, "INCH": 0.0254, "M": 1.0}[model_units]
    if root.type != "ARMATURE":
        raise RuntimeError("T6GR bone tracks require a rigged OAT GLB")
    layout = pose_layout(root)
    if not layout:
        raise RuntimeError("Imported OAT GLB armature contains no pose bones")
    frames = recording.tracks[key]["frames"]
    if not frames:
        return
    label = "%s_%d_%s_%d" % (key[0], key[1], recording.models[key[2]], key[3])
    action = bind(root, label + " | T6GR bones")
    root.parent = master
    root["t6gr_model_name"] = recording.models[key[2]]
    root["t6gr_track_key"] = json.dumps(key)
    root["t6gr_source_fps"] = recording.fps
    root["t6gr_glb_model_units"] = model_units
    root["t6gr_world_scale"] = world_scale

    # OAT's GLB writer leaves XModel positions in source game units; Blender's
    # glTF import restores the game Z-up basis. INCH matches the T6GR world clock.
    root.scale = tuple(value * unit_scale for value in root.scale)
    translation_factor = world_scale / unit_scale
    buffer = bytearray(len(layout) * len(frames) * 40)
    for _ in sample_rig(recording, key, layout, translation_factor, buffer):
        pass
    channels = np.frombuffer(buffer, dtype=np.float32).reshape(len(layout), len(frames), 10)
    times = frame_offset + np.asarray(frames, dtype=np.float64) * frame_step
    clock = curve_clock(action, times)
    for (_, base, _, _, _), values in zip(layout, channels):
        curves(root, action, base + ".location", times, values[:, :3], clock=clock)
        curves(root, action, base + ".rotation_quaternion", times, values[:, 3:7], clock=clock)
        if not np.allclose(np.asarray(values[:, 7:], dtype=np.float64), 1.0, atol=1e-5):
            curves(root, action, base + ".scale", times, values[:, 7:], clock=clock)
    del channels, buffer

    present = _frames_shown(frames, recording.fps)
    switches = {frame_offset - frame_step: True}
    previous = False
    for frame in range(recording.frame_count + 1):
        visible = frame in present
        if visible != previous:
            switches[frame_offset + frame * frame_step] = not visible
        previous = visible
    for mesh in meshes:
        visibility = bind(mesh, mesh.name + " | T6GR presence")
        curves(mesh, visibility, "hide_viewport", list(switches), list(switches.values()), True)
        curves(mesh, visibility, "hide_render", list(switches), list(switches.values()), True)


def _model_shape(path):
    """What makes a model file this model and not another: its mesh data, skeleton and node tree, as a comparable
    value, or None for a file this cannot read. Materials and pictures are left out on purpose. The export patches
    pictures into the cached files afterwards, so two copies of one model can differ there and nowhere else."""
    path = Path(path)
    if path.suffix.casefold() != ".glb":
        return None
    try:
        raw = path.read_bytes()
        document, binary, offset = None, b"", 12
        while offset + 8 <= len(raw):
            size, kind = struct.unpack_from("<I4s", raw, offset)
            offset += 8
            if kind == b"JSON":
                document = json.loads(raw[offset:offset + size].decode("utf-8").rstrip(" \0\t\r\n"))
            elif kind == b"BIN\0":
                binary = raw[offset:offset + size]
            offset += size
    except (OSError, ValueError, struct.error):
        return None
    if document is None:
        return None
    parts = {key: document.get(key) for key in ("scene", "scenes", "nodes", "skins", "meshes", "accessors",
                                                "bufferViews", "buffers", "animations")}
    return hashlib.sha256(binary).hexdigest(), json.dumps(parts, sort_keys=True)


def _textured_materials(path):
    try:
        materials = gltf_document(path).get("materials", [])
    except (OSError, ValueError):
        return 0
    return sum(1 for material in materials
               if (material.get("pbrMetallicRoughness") or {}).get("baseColorTexture") is not None)


def _one_model_file(name, candidates):
    """The file a recorded model name stands for.

    Several zones of the game can hold the same model: the PMC soldiers are in faction_pmc_mp and faction_multiteam_mp,
    and the FBI hands in faction_fbi_mp and faction_multiteam_mp. The export extracts every zone that owns a model the
    take needs, so a take with those soldiers and hands has two copies of each. Copies with the same mesh data,
    skeleton and node tree are one model and the one with the most coloured materials is used (the first when equal).
    Files that differ are two models with one name, and that stops the build."""
    if len(candidates) == 1:
        return candidates[0]
    shapes = [_model_shape(path) for path in candidates]
    if shapes[0] is not None and all(shape == shapes[0] for shape in shapes[1:]):
        return max(candidates, key=_textured_materials)
    raise RuntimeError("Ambiguous OAT GLB basename for %s (the files differ): %s" %
                       (name, ", ".join(str(path) for path in candidates)))


def import_t6gr_glb_tracks(context, recording, glb_roots, collection, master, *,
                           world_scale=0.0254, model_units="INCH", frame_offset=0.0,
                           frame_step=1.0, omit=()):
    """Import every T6GR model from OAT GLB and key its matching bone tracks.

    The function fails closed on missing model files, on two different files for one model name, unskinned GLBs,
    or bone-name gaps; it never silently drops a recorded actor. The one exception is a model the caller names in
    `omit`: the caller has found that no zone of the game has a mesh for it (a gun a mod adds, say), says so itself,
    and its tracks are left out. They come back in the result's "omitted" ({model name: track count}).
    """
    import bpy

    left_out = {name.casefold() for name in omit}
    index = index_gltf_models(glb_roots)
    shared_image_folders[:] = sorted({
        export_folder.parent / "images"
        for paths in index.values() for model in paths
        for export_folder in [next((f for f in model.parents if f.name.casefold() == "model_export"), None)]
        if export_folder is not None
    })
    model_ids = sorted({key[2] for key in recording.tracks if recording.models[key[2]].casefold() not in left_out})
    omitted = {}
    for key in recording.tracks:
        name = recording.models[key[2]]
        if name.casefold() in left_out:
            omitted[name] = omitted.get(name, 0) + 1
    templates = {}
    reports = []
    for model_id in model_ids:
        name = recording.models[model_id]
        candidates = index.get(name.casefold(), [])
        if not candidates:
            raise FileNotFoundError("No OAT .glb/.gltf asset found for T6GR model " + name)
        path = _one_model_file(name, candidates)
        expected = required_bones(recording, model_id)
        audit = audit_glb_for_model(recording, model_id, path)
        reports.append(audit)
        objects = _import_gltf_model(path, collection)
        shapes = _bone_shapes(objects)
        meshes = [obj for obj in objects if obj.type == "MESH" and obj not in shapes]
        rig = None
        if audit["rigid_or_unskinned"]:
            rig = _rig_omitted_root(context, collection, path, name, expected, meshes)
            if rig is not None:
                objects.append(rig)
                audit.update(restored_rigid_root=True, missing_bones=[], compatible_by_name=True)
        if rig is None:
            rig = _choose_rig(objects, expected, name, audit)
        templates[model_id] = {"path": path, "objects": objects, "rig": rig, "meshes": meshes}

    instances = []
    model_track_counts = {}
    for key in recording.tracks:
        model_id = key[2]
        if recording.models[model_id].casefold() in left_out:
            continue
        template = templates[model_id]
        count = model_track_counts.get(model_id, 0)
        model_track_counts[model_id] = count + 1
        if count == 0:
            objects = template["objects"]
            rig = template["rig"]
            meshes = template["meshes"]
        else:
            clones = _clone_objects(template["objects"], collection)
            objects = list(clones.values())
            rig = clones[template["rig"]]
            meshes = [clones[obj] for obj in template["meshes"]]
        _animate_track(recording, key, rig, meshes, master, world_scale=world_scale,
                       model_units=model_units, frame_offset=frame_offset, frame_step=frame_step)
        instances.append({"key": key, "root": rig, "objects": objects, "meshes": meshes})
    return {"instances": instances, "audits": reports, "omitted": omitted}
