"""The map's world mesh, read the way C2M reads it: with the game's own normals, vertex colours and decal UVs.

The Unlinker's GfxWorld dump holds, for each static surface, the vertex records the game draws it with (36 bytes in
``.vd0``) and, for a surface that blends several materials, the extra UV sets of its decal layers (``.vd1``). Both are
read here in bulk with numpy, so a map with a million triangles is read in a second or two instead of a minute of
per-triangle Python, and nothing the game stores about a vertex is thrown away:

    vd0 record (36 bytes)   0  position, 3 x float32
                           12  binormal sign, float32
                           16  colour RGBA, 4 x uint8 (the blend weights of a layered surface)
                           20  UV0, 2 x float16
                           24  normal, signed 10:10:10:2 over 511
                           28  tangent, the same packing
                           32  lightmap coordinates
    vd1, per vertex         one float16 x2 UV per decal layer (UV1, UV2, UV3), then 4 bytes more per decal that
                           blends normal maps (see layer_data)

The record layout and the vd1 strides were checked against the same map exported by C2M. Positions keep the game's
axes and are scaled by ``unit_scale``; a dump's V runs the other way from Blender's, so every V is flipped.
"""

from __future__ import annotations

import numpy as np

from native_oat import bo2_material
from native_oat.bo2_material import LAYER_ATTRIBUTE, Book, layers_of

RECORD = 36
UV_ATTRIBUTE_PREFIX = "UV"


def _ints(surfaces, key):
    return np.fromiter((int(surface[key]) for surface in surfaces), dtype=np.int64, count=len(surfaces))


def _unpack_normals(raw):
    """Signed 10:10:10:2 packed vectors (an (n, 4) uint8 array) as unit float32 vectors."""
    packed = np.ascontiguousarray(raw).view("<u4").reshape(-1).astype(np.int64)
    out = np.empty((len(packed), 3), dtype=np.float32)
    for axis in range(3):
        field = (packed >> (10 * axis)) & 0x3FF
        out[:, axis] = np.where(field >= 512, field - 1024, field) / 511.0
    length = np.linalg.norm(out, axis=1)
    flat = length < 1e-6
    out[flat] = (0.0, 0.0, 1.0)
    length[flat] = 1.0
    return out / length[:, None]


def layer_data(name):
    """(bytes per vertex, decal UV sets) of the layer data the game stores for a surface of this material.

    A generated material is named '*<ids>(base:decal:decal)' with an 'n' after the id of each layer that has a normal
    map ('*11n_58n(a:b)'). Every decal's UV takes 4 bytes, all of them first; a decal that has a normal map to blend
    with the base layer's normal map takes 4 more behind them (the decal's tangent, which Blender works out itself).
    Checked on every one of the 147 vertex arrays of mp_carrier."""
    layers = layers_of(name)
    if len(layers) < 2:
        return 0, 0
    flags = []
    if name.startswith("*") and "(" in name:
        flags = [token.endswith("n") for token in name[1:name.index("(")].split("_")]
    decals = len(layers) - 1
    stride = 0
    for number in range(decals):
        both = bool(flags and flags[0] and number + 1 < len(flags) and flags[number + 1])
        stride += 8 if both else 4
    return stride, min(decals, 3)


def _halves(raw):
    return np.ascontiguousarray(raw).view("<f2").reshape(len(raw), -1).astype(np.float32)


class World:
    """The decoded static surfaces: welded vertices, triangles and what each vertex carries."""


def read_world(dump, unit_scale):
    data = dump.data
    surfaces = data["surfaces"][:int(data["staticSurfaceCount"])]
    materials = data["materials"]
    if not surfaces:
        raise ValueError("GfxWorld dump contains no static world triangles")
    o0, o1, first, triangles, vertex_count, material = (
        _ints(surfaces, key) for key in ("o0", "o1", "bi", "tc", "vc", "m"))
    indices = np.frombuffer(dump.indices, dtype="<u2")
    vd0 = np.frombuffer(dump.vd0, dtype=np.uint8)
    vd1 = np.frombuffer(dump.vd1, dtype=np.uint8)
    if (o0 < 0).any() or (vertex_count < 0).any():
        raise ValueError("Invalid vertex range on a static surface")
    if (first < 0).any() or (triangles < 0).any() or ((first + triangles * 3) > len(indices)).any():
        raise ValueError("Invalid index range on a static surface")
    if materials and ((material < 0).any() or (material >= len(materials)).any()):
        raise ValueError("Invalid material index on a static surface")

    counts = triangles * 3
    total = int(counts.sum())
    if total == 0:
        raise ValueError("GfxWorld dump contains no static world triangles")
    surface_of = np.repeat(np.arange(len(surfaces)), counts)
    starts = np.cumsum(counts) - counts
    local = np.arange(total, dtype=np.int64) - np.repeat(starts, counts)
    vertex = indices[np.repeat(first, counts) + local].astype(np.int64)
    # Some surfaces list a vertex count of zero while sharing another surface's vertex array.
    limit = vertex_count[surface_of]
    if ((limit > 0) & (vertex >= limit)).any():
        raise ValueError("GfxWorld triangle index is outside its firstVertex/vertexCount range")
    corner = vertex.reshape(-1, 3)
    solid = (corner[:, 0] != corner[:, 1]) & (corner[:, 1] != corner[:, 2]) & (corner[:, 0] != corner[:, 2])
    skipped = int((~solid).sum())
    tri_surface = surface_of.reshape(-1, 3)[:, 0][solid]
    vertex = corner[solid].reshape(-1)
    surface_of = np.repeat(tri_surface, 3)

    names = [str(row.get("name", "")) for row in materials]
    shapes = [layer_data(name) for name in names] or [(0, 0)]
    material_stride = np.array([shape[0] for shape in shapes], dtype=np.int64)
    material_decals = np.array([shape[1] for shape in shapes], dtype=np.int64)
    stride1 = material_stride[material[surface_of]]
    off0 = o0[surface_of] + vertex * RECORD
    if (off0 + RECORD > len(vd0)).any():
        raise ValueError("GfxWorld vertex overruns vd0")
    off1 = np.where(stride1 > 0, o1[surface_of] + vertex * stride1, -1)
    broken = (off1 >= 0) & (off1 + stride1 > len(vd1))
    off1[broken] = -1
    stride1[broken] = 0

    key = off0 * (1 << 28) + (off1 + 1)
    unique, where, welded = np.unique(key, return_index=True, return_inverse=True)
    count = len(unique)
    record = vd0[off0[where][:, None] + np.arange(RECORD)[None, :]]
    world = World()
    world.positions = np.ascontiguousarray(record[:, 0:12]).view("<f4").reshape(count, 3).astype(np.float32)
    if not np.isfinite(world.positions).all():
        raise ValueError("Non-finite GfxWorld vertex position")
    world.positions *= np.float32(unit_scale)
    world.colour = record[:, 16:20].astype(np.float32) / 255.0
    uv0 = _halves(record[:, 20:24])
    uv0[~np.isfinite(uv0)] = 0.0
    uv0[:, 1] = 1.0 - uv0[:, 1]
    world.uv = [uv0]
    world.normals = _unpack_normals(record[:, 24:28])
    world.layer_uvs = []
    layer_stride = stride1[where]
    layer_offset = off1[where]
    decals_here = np.where(layer_stride > 0, material_decals[material[surface_of]][where], 0)
    for layer in range(3):
        wanted = (decals_here > layer) & (layer_offset >= 0)
        if not wanted.any():
            break
        uv = np.zeros((count, 2), dtype=np.float32)
        rows = np.nonzero(wanted)[0]
        raw = vd1[(layer_offset[rows] + 4 * layer)[:, None] + np.arange(4)[None, :]]
        values = _halves(raw)
        values[~np.isfinite(values)] = 0.0
        values[:, 1] = 1.0 - values[:, 1]
        uv[rows] = values
        world.layer_uvs.append(uv)
    # The game draws a triangle as (a, b, c); Blender's front face is the other way round.
    world.triangles = np.ascontiguousarray(welded.reshape(-1, 3)[:, [0, 2, 1]]).astype(np.int32)
    world.triangle_material = material[tri_surface].astype(np.int32)
    world.layer_stride = layer_stride
    world.skipped_degenerate = skipped
    return world


def _material_slots(dump, book, label):
    """One Blender material per distinct stack of layers; returns (materials, slot of each dump material, report)."""
    from native_oat.cutout import fix_material, fix_shaded_material

    built, order, slot_of = {}, [], []
    cutouts, shadow_only, invisible = [], [], []
    for number, row in enumerate(dump.data["materials"]):
        name = str(row.get("name") or "OAT material %d" % number)
        stack = book.stack(name, row)
        key = tuple((position, layer.name.casefold(), layer.techset, layer.color, layer.normal, layer.spec)
                    for position, layer in stack)
        if key not in built:
            material = bo2_material.build_material(book, name, stack)
            material.diffuse_color = (0.38, 0.38, 0.38, 1.0)
            material["oat_material"] = name
            material["oat_color_map"] = row.get("colorMap", "")
            material["oat_normal_map"] = row.get("normalMap", "")
            material["oat_specular_map"] = row.get("specularMap", "")
            if material.get("t6gr_source") == "json":
                changes = fix_shaded_material(material)
            else:
                changes = fix_material(material)
            if "alpha" in changes or material.get("t6gr_cutout_alpha"):
                cutouts.append(material.name)
            if "shadow_only" in changes:
                shadow_only.append(material.name)
            if "invisible" in changes or material.get("t6gr_invisible"):
                invisible.append(material.name)
            built[key] = len(order)
            order.append(material)
        slot_of.append(built[key])
    return order, slot_of, {"cutouts": cutouts, "shadow_only": shadow_only, "invisible": invisible}


def compose_world(dump, bpy, *, collection=None, unit_scale=0.0254, texture_root=None, material_roots=()):
    """Create the static world as one object in Blender's Z-up space; returns (object, report)."""
    world = read_world(dump, unit_scale)
    roots = [root for root in [texture_root, *material_roots] if root]
    book = Book(roots, [texture_root] if texture_root else [], dump.data["materials"])
    order, slot_of, special = _material_slots(dump, book, dump.name)
    if not order:
        fallback = bpy.data.materials.new("OAT GfxWorld | unassigned material")
        fallback.diffuse_color = (0.38, 0.38, 0.38, 1.0)
        order = [fallback]
        slot_of = [0]

    vertices, triangles = len(world.positions), len(world.triangles)
    mesh = bpy.data.meshes.new("OAT GfxWorld | " + dump.name)
    mesh.vertices.add(vertices)
    mesh.vertices.foreach_set("co", world.positions.reshape(-1))
    mesh.loops.add(triangles * 3)
    mesh.loops.foreach_set("vertex_index", world.triangles.reshape(-1))
    mesh.polygons.add(triangles)
    mesh.polygons.foreach_set("loop_start", np.arange(0, triangles * 3, 3, dtype=np.int32))
    mesh.update(calc_edges=True)
    loops = world.triangles.reshape(-1)
    sets = [("UV0", world.uv[0])] + [("UV%d" % (number + 1), uv) for number, uv in enumerate(world.layer_uvs)]
    for name, uv in sets:
        layer = mesh.uv_layers.new(name=name)
        layer.uv.foreach_set("vector", np.ascontiguousarray(uv[loops]).reshape(-1))
    colour = mesh.color_attributes.new(LAYER_ATTRIBUTE, "FLOAT_COLOR", "POINT")
    colour.data.foreach_set("color", world.colour.reshape(-1))
    # The game's own normals: hard edges stay hard and curved walls stay smooth, which averaging faces cannot know.
    mesh.normals_split_custom_set_from_vertices(world.normals)
    for material in order:
        mesh.materials.append(material)
    slots = np.asarray(slot_of, dtype=np.int32)[world.triangle_material]
    mesh.polygons.foreach_set("material_index", slots)
    mesh.update()

    obj = bpy.data.objects.new("OAT GfxWorld | " + dump.name, mesh)
    if collection is None:
        collection = bpy.context.scene.collection
    collection.objects.link(obj)
    mesh["oat_gfxworld_source"] = str(dump.json_path)
    mesh["oat_world_scale"] = float(unit_scale)
    obj["oat_gfxworld_source"] = str(dump.json_path)
    obj["oat_world_scale"] = float(unit_scale)
    obj["oat_static_surface_count"] = int(dump.data["staticSurfaceCount"])
    obj["oat_brush_surface_count_skipped"] = len(dump.data["surfaces"]) - int(dump.data["staticSurfaceCount"])
    obj["oat_static_model_placements_not_composed"] = len(dump.data.get("staticModels", []))
    layered = int((world.layer_stride > 0).sum())
    report = {
        **dump.summary(),
        "world_vertices": vertices,
        "world_triangles": triangles,
        "world_materials_built": len(order),
        "world_layered_vertices": layered,
        "world_uv_maps": [name for name, _ in sets],
        "material_json_layers": len(book.json_layers),
        "dump_only_layers": len(book.dump_layers),
        "unknown_layers": sorted(book.unknown_layers)[:40],
        "missing_color_maps": sorted(book.images.missing)[:200],
        "missing_images": len(book.images.missing),
        "cutout_materials": len(special["cutouts"]),
        "shadow_only_materials": special["shadow_only"],
        "invisible_materials": special["invisible"],
        "game_normals": True,
    }
    return obj, report
