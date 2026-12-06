"""Read and compose the experimental OAT T6 GfxWorld raw dump schema.

The input is the patched OAT JSON index plus its adjacent ``.vd0``, ``.vd1``
and ``.idx`` blobs. This is not a general BO2 BSP parser or material importer.
"""

from __future__ import annotations

import json
import math
import struct
from pathlib import Path


VERTEX_STRIDE = 36
POSITION_OFFSET = 0
UV_HALF_OFFSET = 20


class GfxWorldDump:
    """Validated view of one patched ``*.gfxworld.json`` dump."""

    def __init__(self, json_path, *, vd0_path=None, vd1_path=None, index_path=None):
        self.json_path = Path(json_path).resolve()
        self.data = json.loads(self.json_path.read_text(encoding="utf-8"))
        stem = self.json_path.with_suffix("")
        self.vd0_path = Path(vd0_path).resolve() if vd0_path else Path(str(stem) + ".vd0")
        self.vd1_path = Path(vd1_path).resolve() if vd1_path else Path(str(stem) + ".vd1")
        self.index_path = Path(index_path).resolve() if index_path else Path(str(stem) + ".idx")
        self.vd0 = self._read_blob(self.vd0_path)
        self.vd1 = self._read_blob(self.vd1_path)
        self.indices = self._read_blob(self.index_path)
        self._validate_header()

    @staticmethod
    def _read_blob(path):
        if not path.is_file():
            raise FileNotFoundError("Missing OAT GfxWorld sidecar: " + str(path))
        return path.read_bytes()

    def _validate_header(self):
        required = ("vertexCount", "vertexDataSize0", "vertexDataSize1", "indexCount",
                    "surfaceCount", "staticSurfaceCount", "materials", "surfaces")
        missing = [key for key in required if key not in self.data]
        if missing:
            raise ValueError("Not the patched OAT GfxWorld schema; missing " + ", ".join(missing))
        expected = {
            "vd0": int(self.data["vertexDataSize0"]),
            "vd1": int(self.data["vertexDataSize1"]),
            "idx": int(self.data["indexCount"]) * 2,
        }
        actual = {"vd0": len(self.vd0), "vd1": len(self.vd1), "idx": len(self.indices)}
        for name, size in expected.items():
            if size != actual[name]:
                raise ValueError("GfxWorld %s size mismatch: JSON says %d bytes, sidecar has %d" %
                                 (name, size, actual[name]))
        if len(self.data["surfaces"]) != int(self.data["surfaceCount"]):
            raise ValueError("GfxWorld surfaceCount does not match the JSON surfaces array")
        if int(self.data["staticSurfaceCount"]) > len(self.data["surfaces"]):
            raise ValueError("staticSurfaceCount exceeds the surfaces array")

    @property
    def name(self):
        return str(self.data.get("name") or self.data.get("baseName") or self.json_path.stem)

    def summary(self):
        static_count = int(self.data["staticSurfaceCount"])
        return {
            "name": self.name,
            "vertices": int(self.data["vertexCount"]),
            "surface_count": int(self.data["surfaceCount"]),
            "static_surfaces": static_count,
            "inline_brush_surfaces_skipped": len(self.data["surfaces"]) - static_count,
            "static_model_placements_not_composed": len(self.data.get("staticModels", [])),
            "brush_models_not_composed": len(self.data.get("brushModels", [])),
            "material_count": len(self.data["materials"]),
        }

    def _read_geometry(self, unit_scale, uv_offset, stride):
        if stride < 12 or uv_offset < 0 or uv_offset + 4 > stride:
            raise ValueError("Invalid OAT vertex stride or UV offset")
        positions, uvs, faces, material_indices = [], [], [], []
        by_offset = {}
        materials = self.data["materials"]
        surfaces = self.data["surfaces"][:int(self.data["staticSurfaceCount"])]
        index_count = len(self.indices) // 2
        for surface_number, surface in enumerate(surfaces):
            vertex_offset = int(surface["o0"])
            vertex_count = int(surface["vc"])
            tri_count = int(surface["tc"])
            base_index = int(surface["bi"])
            material_index = int(surface["m"])
            if vertex_offset < 0 or vertex_count < 0:
                raise ValueError("Invalid vertex range on static surface %d" % surface_number)
            if base_index < 0 or tri_count < 0 or base_index + tri_count * 3 > index_count:
                raise ValueError("Invalid index range on static surface %d" % surface_number)
            if materials and not 0 <= material_index < len(materials):
                raise ValueError("Invalid material index on static surface %d" % surface_number)
            for triangle in range(tri_count):
                raw = struct.unpack_from("<3H", self.indices, (base_index + triangle * 3) * 2)
                # Rush uses zero for some surfaces that share a vertex array.
                if vertex_count and any(index >= vertex_count for index in raw):
                    raise ValueError("GfxWorld triangle index is outside its firstVertex/vertexCount range")
                if len(set(raw)) != 3:
                    continue
                face = []
                for index in raw:
                    offset = vertex_offset + index * stride
                    if offset + stride > len(self.vd0):
                        raise ValueError("GfxWorld vertex overruns vd0 on static surface %d" % surface_number)
                    if offset not in by_offset:
                        position = struct.unpack_from("<3f", self.vd0, offset + POSITION_OFFSET)
                        u, v = struct.unpack_from("<2e", self.vd0, offset + uv_offset)
                        if not all(math.isfinite(value) for value in (*position, u, v)):
                            raise ValueError("Non-finite GfxWorld vertex at byte %d" % offset)
                        by_offset[offset] = len(positions)
                        positions.append(tuple(value * unit_scale for value in position))
                        uvs.append((u, 1.0 - v))
                    face.append(by_offset[offset])
                faces.append((face[0], face[2], face[1]))
                material_indices.append(material_index if materials else 0)
        return positions, uvs, faces, material_indices

    def compose_world_mesh(self, bpy, *, collection=None, unit_scale=0.0254,
                           vertex_stride=VERTEX_STRIDE, uv_offset=UV_HALF_OFFSET, texture_root=None,
                           material_roots=()):
        """Create the static world mesh in Blender's Z-up space.

        The vertex layout this tool's Unlinker writes is read in bulk, with its normals, vertex colours and decal UVs
        and with each material built from the game's own shader data (world.py). A dump with another layout, or one
        the bulk reader cannot make sense of, falls back to the position-and-UV0 reader below.
        """
        if not math.isfinite(unit_scale) or unit_scale <= 0:
            raise ValueError("unit_scale must be finite and positive")
        if vertex_stride == VERTEX_STRIDE and uv_offset == UV_HALF_OFFSET:
            from native_oat.world import compose_world

            try:
                return compose_world(self, bpy, collection=collection, unit_scale=unit_scale,
                                     texture_root=texture_root, material_roots=material_roots)
            except Exception as error:  # the older reader below still makes a map of it
                import traceback

                traceback.print_exc()
                print("T6GR: the full world reader failed (%s); using the basic one" % error, flush=True)
        return self._compose_basic(bpy, collection=collection, unit_scale=unit_scale, vertex_stride=vertex_stride,
                                   uv_offset=uv_offset, texture_root=texture_root)

    def _compose_basic(self, bpy, *, collection=None, unit_scale=0.0254,
                       vertex_stride=VERTEX_STRIDE, uv_offset=UV_HALF_OFFSET, texture_root=None):
        """Positions and UV0 only, one colour-map material per world material."""
        positions, uvs, faces, polygon_materials = self._read_geometry(unit_scale, uv_offset, vertex_stride)
        if not faces:
            raise ValueError("GfxWorld dump contains no static world triangles")

        mesh = bpy.data.meshes.new("OAT GfxWorld | " + self.name)
        mesh.from_pydata(positions, [], faces)
        mesh.update()
        mesh["oat_gfxworld_source"] = str(self.json_path)
        mesh["oat_vertex_stride"] = int(vertex_stride)
        mesh["oat_uv_half_offset"] = int(uv_offset)
        mesh["oat_world_scale"] = float(unit_scale)

        uv_layer = mesh.uv_layers.new(name="OAT UV0")
        vertex_indices = [0] * len(mesh.loops)
        mesh.loops.foreach_get("vertex_index", vertex_indices)
        uv_values = []
        for vertex_index in vertex_indices:
            uv_values.extend(uvs[vertex_index])
        uv_layer.data.foreach_set("uv", uv_values)

        textures = {}
        if texture_root is not None:
            for path in Path(texture_root).resolve().rglob("*.dds"):
                key = path.stem.casefold()
                if key in textures:
                    raise ValueError("Ambiguous map texture: " + path.stem)
                textures[key] = path
        from native_oat.cutout import fix_material

        material_slots = []
        missing_images = set()
        cutouts, shadow_only, invisible = [], [], []
        for material_index, source in enumerate(self.data["materials"]):
            material = bpy.data.materials.new(source.get("name") or "OAT material %d" % material_index)
            material.diffuse_color = (0.38, 0.38, 0.38, 1.0)
            material["oat_material"] = source.get("name", "")
            material["oat_color_map"] = source.get("colorMap", "")
            material["oat_normal_map"] = source.get("normalMap", "")
            material["oat_specular_map"] = source.get("specularMap", "")
            material.use_nodes = True
            nodes = material.node_tree.nodes
            links = material.node_tree.links
            shader = nodes.get("Principled BSDF")
            shader.inputs["Base Color"].default_value = material.diffuse_color
            color_name = source.get("colorMap")
            if color_name:
                # A leading comma marks a picture the map zone only refers to (the dump's name for the owner's asset).
                path = textures.get(Path(color_name.lstrip(",")).name.casefold())
                if path is None:
                    missing_images.add(color_name)
                else:
                    image = bpy.data.images.load(str(path), check_existing=True)
                    if image.packed_file is None:
                        image.pack()
                    node = nodes.new("ShaderNodeTexImage")
                    node.image = image
                    links.new(node.outputs["Color"], shader.inputs["Base Color"])
            changes = fix_material(material)
            if "alpha" in changes:
                cutouts.append(material.name)
            if "shadow_only" in changes:
                shadow_only.append(material.name)
            if "invisible" in changes:
                invisible.append(material.name)
            material_slots.append(material)
            mesh.materials.append(material)
        if not material_slots:
            fallback = bpy.data.materials.new("OAT GfxWorld | unassigned material")
            fallback.diffuse_color = (0.38, 0.38, 0.38, 1.0)
            mesh.materials.append(fallback)
        for polygon, material_index in zip(mesh.polygons, polygon_materials):
            polygon.material_index = min(material_index, len(mesh.materials) - 1)
            polygon.use_smooth = True

        obj = bpy.data.objects.new("OAT GfxWorld | " + self.name, mesh)
        if collection is None:
            collection = bpy.context.scene.collection
        collection.objects.link(obj)
        obj["oat_gfxworld_source"] = str(self.json_path)
        obj["oat_world_scale"] = float(unit_scale)
        obj["oat_static_surface_count"] = int(self.data["staticSurfaceCount"])
        obj["oat_brush_surface_count_skipped"] = len(self.data["surfaces"]) - int(self.data["staticSurfaceCount"])
        obj["oat_static_model_placements_not_composed"] = len(self.data.get("staticModels", []))
        return obj, {**self.summary(), "missing_color_maps": sorted(missing_images),
                     "cutout_materials": len(cutouts), "shadow_only_materials": shadow_only,
                     "invisible_materials": invisible}
