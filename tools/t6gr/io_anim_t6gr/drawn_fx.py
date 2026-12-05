"""Rebuild recorded, CPU-expanded BO2 sprite quads as animated meshes."""

from collections import defaultdict
from itertools import groupby
import json
import math
from pathlib import Path
import struct


def rows(path):
    with path.open("rb") as stream:
        while line := stream.readline(1 << 20):
            if not line.endswith(b"\n") and len(line) == 1 << 20:
                raise ValueError("Oversized FX capture record")
            if line.strip():
                yield json.loads(line)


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
            raise ValueError("degenerate triangle")
    return points, uvs, colors, indices


# Sprites whose picture was not exported are drawn as plain soft puffs, so the effect has to read from its
# colour alone. The game's soft-sprite materials (..._ds64, ..._ds128) are recorded with a constant dark-blue
# placeholder instead of their real colour; tint those by what the effect is called.
SPRITE_TINTS = (
    (("blood", "gore"), (0.50, 0.02, 0.02)),
    (("water", "splash", "mist", "foam", "rain", "drip"), (0.78, 0.86, 0.92)),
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


def tint_colors(material_name, colors):
    """Swap the placeholder colour for the effect's own tint; the recorded fade (alpha) is kept."""
    if not colors or not all(is_placeholder_color(color) for color in colors):
        return colors
    red, green, blue = sprite_tint(material_name)
    return [(red, green, blue, color[3]) for color in colors]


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


def import_drawn_fx(take, result, renderer, *, frame_offset=None, step=1.0, parent_collection=None):
    import bpy

    path, legacy = sprite_file(take)
    if path is None:
        return None
    source_materials = legacy_materials(path.parent) if legacy else {}
    mats = {}
    collection = bpy.data.collections.new("T6GR Drawn FX")
    (parent_collection or bpy.context.scene.collection).children.link(collection)
    if frame_offset is None:
        frame_offset = bpy.context.scene.frame_start
    report = {"quads": 0, "frames": 0, "skipped": 0, "untextured_quads": 0}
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
            except (KeyError, TypeError, ValueError, struct.error, OverflowError):
                report["skipped"] += 1
                continue
            key = (row.get("material", ""), None)
            if legacy and row.get("material_selection_valid"):
                key = source_materials.get(row.get("selected_material_address"), key)
            points, quad_uv, quad_color, indices = quad
            groups[key].append((points, quad_uv, tint_colors(key[0] or "", quad_color), indices))
        if not groups:
            continue
        name = f"BO2 FX | Sample {frame}"
        mesh = bpy.data.meshes.new(name)
        vertices, uvs, corners, colors, faces, face_materials = [], [], [], [], [], []
        for material_index, (key, quads) in enumerate(groups.items()):
            if key not in mats:
                mats[key] = material(*key, renderer)
            mesh.materials.append(mats[key])
            report["untextured_quads"] += len(quads) if key[1] is None else 0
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
