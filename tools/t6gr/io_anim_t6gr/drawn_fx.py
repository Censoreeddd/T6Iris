"""Rebuild recorded, CPU-expanded BO2 sprite quads as animated meshes."""

from collections import defaultdict
from itertools import groupby
import json
import math
from pathlib import Path
import os
import re
import struct


def rows(path):
    with path.open("rb") as stream:
        while line := stream.readline(1 << 20):
            if not line.endswith(b"\n") and len(line) == 1 << 20:
                raise ValueError("Oversized FX capture record")
            if line.strip():
                yield json.loads(line)


class DegenerateQuad(ValueError):
    """A sprite quad with no area. There is nothing to draw, so leaving it out loses nothing."""


def decode(row, scale, legacy):
    if row.get("source_type") not in (0, 1, 2, 4):
        raise ValueError("unsupported primitive")
    if legacy and (not all(row.get(k) is True for k in ("vertices_valid", "indices_valid", "references_valid")) or
                   row.get("shader_expanded_representation") or row.get("element_flags", 0) & 0x10000 or
                   row.get("vertex_stride") != 32):
        raise ValueError("unavailable expanded geometry")
    raw = row["vertices_u32"]
    if len(raw) != 4 or any(len(vertex) != 8 for vertex in raw):
        raise ValueError("unexpected vertex layout")
    indices = [value - row.get("base_vertex_index", 0) for value in row["indices"]]
    if len(indices) != 6 or any(index not in range(4) for index in indices):
        raise ValueError("invalid triangle indices")
    points, uvs, colors = [], [], []
    for vertex in raw:
        position = struct.unpack("<3f", struct.pack("<3I", *vertex[:3]))
        uv = struct.unpack("<2e", struct.pack("<I", vertex[5]))
        if not all(math.isfinite(value) for value in (*position, *uv)):
            raise ValueError("nonfinite vertex")
        blue, green, red, alpha = struct.pack("<I", vertex[4])
        points.append(tuple(value * scale for value in position))
        uvs.append(uv)
        colors.append(tuple(value / 255 for value in (red, green, blue, alpha)))
    from mathutils import Vector
    for triangle in (indices[:3], indices[3:]):
        a, b, c = (Vector(points[index]) for index in triangle)
        if (b - a).cross(c - a).length_squared < 1e-20:
            raise DegenerateQuad("degenerate triangle")
    return points, uvs, colors, indices


# Sprites whose picture was not exported are drawn as plain soft puffs, so the effect has to read from its
# colour alone. The game's soft-sprite materials (..._ds64, ..._ds128) are recorded with a constant dark-blue
# placeholder instead of their real colour; tint those by what the effect is called.
BLOOD_TINT = (0.62, 0.03, 0.03)
WATER_TINT = (0.78, 0.86, 0.92)
SPRITE_TINTS = (
    (("blood", "gore"), BLOOD_TINT),
    (("water", "splash", "mist", "foam", "rain", "drip"), WATER_TINT),
    (("dirt", "debris", "clump", "dust", "sand", "mud", "rock"), (0.38, 0.30, 0.22)),
    (("fire", "flame", "ember", "spark", "muzzle", "explo"), (1.0, 0.58, 0.20)),
    (("smk", "smoke", "steam", "gas"), (0.42, 0.42, 0.42)),
)
NEUTRAL_TINT = (0.5, 0.5, 0.5)


def is_placeholder_color(color):
    red, green, blue, _ = color
    return red == 0 and green == 0 and blue <= 64 / 255


def sprite_tint(material_name):
    name = material_name.lower()
    for words, tint in SPRITE_TINTS:
        if any(word in name for word in words):
            return tint
    return NEUTRAL_TINT


def tint_colors(material_name, colors, spray=False):
    """Swap the placeholder colour for the effect's own tint; the recorded fade (alpha) is kept.

    spray: the sprite sits in a blood spray (see blood_index), so a water-like picture there is blood."""
    if not colors or not all(is_placeholder_color(color) for color in colors):
        return colors
    tint = sprite_tint(material_name)
    if spray and tint == WATER_TINT:
        tint = BLOOD_TINT
    red, green, blue = tint
    return [(red, green, blue, color[3]) for color in colors]


# A hit spawns one effect whose elements share a place and a time: blood bursts, a mist and splashes drawn with the
# game's water pictures, flesh and dirt chunks. All of its soft sprites are recorded with the same placeholder
# colour, so a water-like sprite that sits inside the blood bursts (within BLOOD_REACH metres, BLOOD_WINDOW frames)
# is part of that spray and is tinted like the blood instead of like water.
BLOOD_WORDS = ("blood", "gore")
BLOOD_REACH = 2.5
BLOOD_WINDOW = 15


def _cell(point):
    return tuple(math.floor(value / BLOOD_REACH) for value in point)


def _centre(points):
    return tuple(sum(point[axis] for point in points) / len(points) for axis in range(3))


def blood_index(path, legacy, scale=0.0254):
    """Cell -> [(frame, centre)] of the recorded blood sprites."""
    index = defaultdict(list)
    for row in rows(path):
        if not any(word in row.get("material", "").lower() for word in BLOOD_WORDS):
            continue
        try:
            points = decode(row, scale, legacy)[0]
            frame = row["frame"]
        except (KeyError, TypeError, ValueError, struct.error, OverflowError):
            continue
        centre = _centre(points)
        index[_cell(centre)].append((frame, centre))
    return index


def near_blood(index, frame, points):
    centre = _centre(points)
    x, y, z = _cell(centre)
    for dx in (-1, 0, 1):
        for dy in (-1, 0, 1):
            for dz in (-1, 0, 1):
                for other_frame, other in index.get((x + dx, y + dy, z + dz), ()):
                    if abs(other_frame - frame) <= BLOOD_WINDOW and math.dist(other, centre) <= BLOOD_REACH:
                        return True
    return False


# A recorded sprite names its material (gfx_fxt_bio_bloodburst_b_ds64) but not its picture. The picture is the
# extracted zone image of the same name without the gfx_ prefix and the shader suffixes: fxt_bio_bloodburst_b.dds.
# The suffixes only pick a blend or fade mode (ds64/ds128 soft depth, z40/z120 depth fade, gr, eo, add), and
# "mov" marks a scrolling copy of the still effect (fxt_mov_smk_scattered draws fxt_smk_scattered).
MATERIAL_PREFIXES = ("gfx_", "mtl_")
PICTURE_ONLY_WORDS = ("mov",)
MAX_SUFFIX_WORDS = 3
MIN_PICTURE_WORDS = 3
ADDITIVE = re.compile(r"(?:^|_)add(?:_|$)", re.IGNORECASE)
# Light flares and shafts are added to the scene in the game whatever their name says.
LIGHT_SPRITE = re.compile(r"light_(?:ray|flare|glow|burst|beam)|flare", re.IGNORECASE)
# A picture with no transparent texel and a dark body (fire licks, flares, light rays) is meant to be added: its
# black adds nothing. Drawn as a normal sprite it becomes a grey disc or square.
GLOW_MIN_ALPHA = 0.98
GLOW_MAX_BODY = 0.35
MAX_MEASURED_PIXELS = 2048 * 2048


def picture_index(texture_root):
    """Lower-case name -> path of the effect pictures (fxt_*.dds) in extracted zones.

    texture_root is one extracted zone folder, or several joined with os.pathsep; the first zone with a picture
    wins. The effects' pictures live in common_mp, not in the map's own zone."""
    index = {}
    if not texture_root:
        return index
    for entry in str(texture_root).split(os.pathsep):
        if not entry:
            continue
        root = Path(entry)
        for folder in (root / "images", root):
            if folder.is_dir():
                for path in sorted(folder.glob("fxt_*.dds")):
                    index.setdefault(path.stem.casefold(), path)
    return index


def _picture_candidates(words):
    """The word lists a material name can stand for: the whole name, then with up to MAX_SUFFIX_WORDS shader words cut."""
    for dropped in range(MAX_SUFFIX_WORDS + 1):
        kept = words[:len(words) - dropped]
        if len(kept) < MIN_PICTURE_WORDS and dropped:
            break
        yield kept


def _grouped_picture(index, kept):
    """The picture the game files under a group word its material leaves out, or None.

    The muzzle flash is drawn with gfx_fxt_gas_flash, but its picture is fxt_fire_gas_flash: the one extra word
    (fire) sits between the fxt_ prefix and the rest of the name. Only a single, unambiguous picture counts."""
    if kept[0] != "fxt" or len(kept) < MIN_PICTURE_WORDS:
        return None
    tail = "_" + "_".join(kept[1:])
    found = [path for name, path in index.items()
             if name.startswith("fxt_") and name.endswith(tail) and name.count("_") == len(kept)]
    return found[0] if len(found) == 1 else None


def sprite_picture(index, material_name):
    """The picture file a recorded sprite material draws, or None when the zone has no such picture."""
    if not index or not material_name:
        return None
    name = material_name.casefold().replace("\\", "/").rsplit("/", 1)[-1]
    for prefix in MATERIAL_PREFIXES:
        if name.startswith(prefix):
            name = name[len(prefix):]
    candidates = list(_picture_candidates(name.split("_")))
    for kept in candidates:
        for candidate in ("_".join(kept), "_".join(word for word in kept if word not in PICTURE_ONLY_WORDS)):
            if candidate in index:
                return index[candidate]
    for kept in candidates:
        found = _grouped_picture(index, kept)
        if found is not None:
            return found
    return None


MATERIAL_FIELD = re.compile(rb'"material"\s*:\s*"([^"]*)"')


def sprite_materials(path):
    """The material names the recorded sprites are drawn with, read without decoding a single quad (a 50 MB capture
    takes a tenth of a second). The build uses it to see which effect pictures a take still lacks."""
    names = set()
    with Path(path).open("rb") as stream:
        while line := stream.readline(1 << 20):
            match = MATERIAL_FIELD.search(line)
            if match:
                names.add(match.group(1).decode("utf-8", "replace"))
    return names


def is_additive(material_name):
    return bool(ADDITIVE.search(material_name or "") or LIGHT_SPRITE.search(material_name or ""))


_glow_pictures = {}


def glow_picture(image):
    """True when the picture is drawn by adding it to the scene (see GLOW_MIN_ALPHA)."""
    if image.name not in _glow_pictures:
        _glow_pictures[image.name] = _measure_glow(image)
    return _glow_pictures[image.name]


def _measure_glow(image):
    width, height = image.size
    if not width or not height or width * height > MAX_MEASURED_PIXELS:
        return False
    import numpy

    pixels = numpy.empty(width * height * 4, dtype=numpy.float32)
    image.pixels.foreach_get(pixels)
    pixels = pixels.reshape(-1, 4)
    return bool(pixels[:, 3].min() >= GLOW_MIN_ALPHA and pixels[:, :3].mean() <= GLOW_MAX_BODY)


# Cycles stops a ray after 8 see-through hits by default. Smoke and fire stack hundreds of sprites, so a ray
# that crosses more than that is cut off inside the cloud and the cloud renders solid black (about a tenth of
# the frame in smoke-heavy shots). 64 matches a 512 limit to within 0.2% of pixels at no measurable cost.
TRANSPARENT_DEPTH = 64


def deepen_transparency(scene, depth=TRANSPARENT_DEPTH):
    cycles = getattr(scene, "cycles", None)
    if cycles is None or scene.render.engine != "CYCLES":
        return None
    if cycles.transparent_max_bounces < depth:
        cycles.transparent_max_bounces = depth
    return cycles.transparent_max_bounces


def quad_corners(indices):
    """Unit-square coordinates for a quad's four vertices, walked round its edge."""
    corners = [(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)]
    first, second = indices[:3], indices[3:]
    shared = [index for index in first if index in second]
    apart = [index for index in first if index not in second] + [index for index in second if index not in first]
    if len(shared) != 2 or len(apart) != 2:
        return corners
    ordered = [apart[0], shared[0], apart[1], shared[1]]
    result = [None] * 4
    for index, corner in zip(ordered, corners):
        result[index] = corner
    return result


def legacy_materials(root):
    materials, images = {}, {}
    manifest = root / "fx-textures.jsonl"
    if manifest.is_file():
        texture_root = (root / "fx-textures").resolve()
        for row in rows(manifest):
            if row.get("status") != "exported" or not isinstance(row.get("file"), str):
                continue
            path = (texture_root / row["file"]).resolve()
            if path.is_relative_to(texture_root) and path.is_file():
                images[(row.get("image_address"), row.get("image_name"))] = path
    metadata = root / "fx-asset-metadata.jsonl"
    if metadata.is_file():
        for row in rows(metadata):
            for element in row.get("elements", ()):
                for material in element.get("visuals", ()):
                    if not material.get("address") or not material.get("read_valid"):
                        continue
                    textures = material.get("textures", [])
                    image = textures[0].get("image", {}) if len(textures) == 1 and textures[0].get("semantic") == 2 else {}
                    value = (material.get("name", ""), images.get((image.get("address"), image.get("name"))))
                    address = material["address"]
                    materials[address] = value if materials.get(address, value) == value else ("", None)
    return materials


def material(name, image_path, renderer):
    import bpy

    mat = bpy.data.materials.new(name or "Unresolved BO2 FX")
    mat.use_nodes = True
    mat["t6gr_source_appearance_verified"] = False
    nodes, links = mat.node_tree.nodes, mat.node_tree.links
    nodes.clear()
    output = nodes.new("ShaderNodeOutputMaterial")
    image = bpy.data.images.load(str(image_path), check_existing=True) if image_path else None
    if image is not None and image.packed_file is None:
        image.pack()
    if renderer == "OCTANE":
        shader = nodes.new("OctaneDiffuseMaterial")
        links.new(shader.outputs[0], output.inputs["Surface"])
        shader.inputs["Diffuse"].default_value = (0.35, 0.35, 0.35)
        if image:
            uv = nodes.new("OctaneMeshUVProjection")
            uv.inputs["UV set"].default_value = 1
            emission = nodes.new("OctaneTextureEmission")
            emission.inputs["Power"].default_value = 1
            emission.inputs["Double sided"].default_value = True
            shader.inputs["Diffuse"].default_value = (0, 0, 0)
            links.new(emission.outputs[0], shader.inputs["Emission"])
            for node_type, target in (("OctaneRGBImage", emission.inputs["Texture"]),
                                      ("OctaneAlphaImage", shader.inputs["Opacity"])):
                tex = nodes.new(node_type)
                tex.image = image
                links.new(uv.outputs[0], tex.inputs["Projection"])
                links.new(tex.outputs[0], target)
        return mat

    colors = nodes.new("ShaderNodeVertexColor")
    colors.layer_name = "BO2 Color"
    diffuse, alpha = colors.outputs["Color"], colors.outputs["Alpha"]
    if image:
        tex = nodes.new("ShaderNodeTexImage")
        tex.image = image
        color_mix = nodes.new("ShaderNodeMixRGB")
        color_mix.blend_type = "MULTIPLY"
        color_mix.inputs[0].default_value = 1.0
        links.new(diffuse, color_mix.inputs[1])
        links.new(tex.outputs["Color"], color_mix.inputs[2])
        diffuse = color_mix.outputs[0]
        alpha_mix = nodes.new("ShaderNodeMath")
        alpha_mix.operation = "MULTIPLY"
        links.new(alpha, alpha_mix.inputs[0])
        links.new(tex.outputs["Alpha"], alpha_mix.inputs[1])
        alpha = alpha_mix.outputs[0]
    else:
        # No texture was exported for this sprite, so fade its quad out to a soft round puff.
        quad = nodes.new("ShaderNodeUVMap")
        quad.uv_map = "BO2 Quad"
        distance = nodes.new("ShaderNodeVectorMath")
        distance.operation = "DISTANCE"
        distance.inputs[1].default_value = (0.5, 0.5, 0.0)
        falloff = nodes.new("ShaderNodeMapRange")
        falloff.interpolation_type = "SMOOTHSTEP"
        falloff.inputs["From Min"].default_value = 0.5
        falloff.inputs["From Max"].default_value = 0.0
        links.new(quad.outputs["UV"], distance.inputs[0])
        links.new(distance.outputs["Value"], falloff.inputs["Value"])
        alpha_mix = nodes.new("ShaderNodeMath")
        alpha_mix.operation = "MULTIPLY"
        links.new(alpha, alpha_mix.inputs[0])
        links.new(falloff.outputs["Result"], alpha_mix.inputs[1])
        alpha = alpha_mix.outputs[0]
    emission = nodes.new("ShaderNodeEmission")
    transparent = nodes.new("ShaderNodeBsdfTransparent")
    if is_additive(name) or (image is not None and glow_picture(image)):
        # Additive effects (fire, glows) only add light to what is behind them. The game draws them with the
        # vertex colour doubled, so the neutral grey it records (127) leaves the picture at full strength.
        boost = nodes.new("ShaderNodeMixRGB")
        boost.blend_type = "MULTIPLY"
        boost.inputs[0].default_value = 1.0
        boost.inputs[2].default_value = (2.0, 2.0, 2.0, 1.0)
        links.new(diffuse, boost.inputs[1])
        links.new(boost.outputs[0], emission.inputs["Color"])
        links.new(alpha, emission.inputs["Strength"])
        glow = nodes.new("ShaderNodeAddShader")
        links.new(transparent.outputs[0], glow.inputs[0])
        links.new(emission.outputs[0], glow.inputs[1])
        links.new(glow.outputs[0], output.inputs["Surface"])
        return mat
    mix = nodes.new("ShaderNodeMixShader")
    links.new(diffuse, emission.inputs["Color"])
    links.new(alpha, mix.inputs[0])
    links.new(transparent.outputs[0], mix.inputs[1])
    links.new(emission.outputs[0], mix.inputs[2])
    links.new(mix.outputs[0], output.inputs["Surface"])
    return mat


def sprite_file(take):
    path = take.parent / "fx-sprites.jsonl"
    if path.is_file():
        return path, False
    path = take.parent.parent / "fx-native-quads.jsonl"
    return (path, True) if path.is_file() else (None, False)


def import_drawn_fx(take, result, renderer, *, frame_offset=None, step=1.0, parent_collection=None,
                    texture_root=None):
    import bpy

    path, legacy = sprite_file(take)
    if path is None:
        return None
    source_materials = legacy_materials(path.parent) if legacy else {}
    # Recorded pictures come from the extracted zone; Octane keeps its own untextured look.
    pictures = {} if legacy or renderer == "OCTANE" else picture_index(texture_root)
    resolved = {}
    mats = {}
    blood = blood_index(path, legacy)
    collection = bpy.data.collections.new("T6GR Drawn FX")
    (parent_collection or bpy.context.scene.collection).children.link(collection)
    if frame_offset is None:
        frame_offset = bpy.context.scene.frame_start
    report = {"quads": 0, "frames": 0, "skipped": 0, "degenerate": 0, "untextured_quads": 0, "textured_quads": 0}
    current = -1
    for frame, records in groupby(rows(path), key=lambda row: row["frame"]):
        if type(frame) is not int or frame < current:
            raise ValueError("FX capture frames must be in recording order")
        current = frame
        if not 0 <= frame < result["recording"].frame_count:
            report["skipped"] += sum(1 for _ in records)
            continue
        groups = defaultdict(list)
        for row in records:
            try:
                quad = decode(row, 0.0254, legacy)
            except DegenerateQuad:
                # Zero-area quads (an effect's first and last instants) are normal: not a problem to report.
                report["degenerate"] += 1
                continue
            except (KeyError, TypeError, ValueError, struct.error, OverflowError):
                report["skipped"] += 1
                continue
            name = row.get("material", "")
            if name not in resolved:
                resolved[name] = sprite_picture(pictures, name)
            key = (name, resolved[name])
            if legacy and row.get("material_selection_valid"):
                key = source_materials.get(row.get("selected_material_address"), key)
            points, quad_uv, quad_color, indices = quad
            if resolved[name] is not None and key[1] is resolved[name]:
                # The recorded V counts down from the top of the picture; Blender counts up from the bottom.
                quad_uv = [(u, 1.0 - v) for u, v in quad_uv]
            spray = bool(blood) and sprite_tint(key[0] or "") == WATER_TINT and near_blood(blood, frame, points)
            groups[key].append((points, quad_uv, tint_colors(key[0] or "", quad_color, spray), indices))
        if not groups:
            continue
        name = f"BO2 FX | Sample {frame}"
        mesh = bpy.data.meshes.new(name)
        vertices, uvs, corners, colors, faces, face_materials = [], [], [], [], [], []
        for material_index, (key, quads) in enumerate(groups.items()):
            if key not in mats:
                mats[key] = material(*key, renderer)
            mesh.materials.append(mats[key])
            report["untextured_quads" if key[1] is None else "textured_quads"] += len(quads)
            for points, quad_uv, quad_color, indices in quads:
                offset = len(vertices)
                faces.extend(tuple(offset + i for i in side) for side in (indices[:3], indices[3:]))
                face_materials.extend((material_index, material_index))
                vertices.extend(points)
                uvs.extend(quad_uv)
                corners.extend(quad_corners(indices))
                colors.extend(quad_color)
            report["quads"] += len(quads)
        mesh.from_pydata(vertices, [], faces)
        mesh.update()
        mesh.polygons.foreach_set("material_index", face_materials)
        uv_layer = mesh.uv_layers.new(name="UVMap")
        color_layer = mesh.color_attributes.new(name="BO2 Color", type="FLOAT_COLOR", domain="POINT")
        for loop in mesh.loops:
            uv_layer.data[loop.index].uv = uvs[loop.vertex_index]
        vertex_of_loop = [0] * len(mesh.loops)
        mesh.loops.foreach_get("vertex_index", vertex_of_loop)
        mesh.uv_layers.new(name="BO2 Quad").data.foreach_set(
            "uv", [value for index in vertex_of_loop for value in corners[index]])
        for index, color in enumerate(colors):
            color_layer.data[index].color_srgb = color
        obj = bpy.data.objects.new(name, mesh)
        collection.objects.link(obj)
        obj.parent = result["master"]
        time = frame_offset + frame * step
        for setting in ("hide_render", "hide_viewport"):
            for sample, hidden in ((time - step, True), (time, False), (time + step, True)):
                setattr(obj, setting, hidden)
                obj.keyframe_insert(data_path=setting, frame=sample)
        report["frames"] += 1
    if report["quads"]:
        report["transparent_max_bounces"] = deepen_transparency(bpy.context.scene)
    return report
