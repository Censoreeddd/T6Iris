"""Keeps the exported scene light enough to move around in.

A BO2 map has thousands of props, and every object Blender has to draw costs time on every redraw, on screen or not.
The glTF importer hands over each prop as a root empty plus one mesh object per material, so a bush with two
materials that stands three hundred times is nine hundred objects, and its placeholders make it twelve hundred. This
module folds a prop's parts into one mesh object. Triangles, materials, normals, UVs, colour attributes and positions
stay as they were, so a render comes out the same; only the number of objects Blender has to keep track of is smaller.
"""

from __future__ import annotations

import bmesh
import bpy
from mathutils import Matrix

_TOLERANCE = 1e-6


def world_matrix(obj):
    """Where `obj` sits, worked out from its own transform and its parents'.

    The stored matrix_world is only as fresh as the last time Blender evaluated the object, and a prop's source
    collection is never in a scene to be evaluated. None when the chain cannot be followed (a bone parent, a loop)."""
    matrix = Matrix.Identity(4)
    chain = []
    current = obj
    while current is not None:
        if len(chain) > 64 or (current.parent is not None and current.parent_type != "OBJECT"):
            return None
        chain.append(current)
        current = current.parent
    for item in reversed(chain):
        if item.parent is not None:
            matrix = matrix @ item.matrix_parent_inverse
        matrix = matrix @ item.matrix_basis
    return matrix


def _is_identity(matrix):
    return matrix is not None and all(
        abs(matrix[row][column] - (1.0 if row == column else 0.0)) <= _TOLERANCE
        for row in range(4) for column in range(4))


def _plain(obj):
    return not (obj.animation_data or obj.constraints or obj.modifiers or obj.hide_viewport or obj.hide_render)


def _layout(mesh):
    """The attributes and UV maps a mesh carries. Parts that differ in them cannot be merged without one of them
    gaining a layer it never had, and a shader that reads a missing colour attribute draws something else than one
    that reads a filled one."""
    return (tuple(sorted((attribute.name, attribute.domain, attribute.data_type) for attribute in mesh.attributes
                         if not attribute.name.startswith("."))),
            tuple(layer.name for layer in mesh.uv_layers))


def _foldable(objects):
    """Whether a prop's objects are only a root empty or two and meshes at the origin: nothing a merge could change."""
    meshes = [obj for obj in objects if obj.type == "MESH"]
    if not meshes or any(obj.type not in {"MESH", "EMPTY"} for obj in objects):
        return False
    for obj in objects:
        if not _plain(obj) or not _is_identity(world_matrix(obj)):
            return False
    for obj in meshes:
        mesh = obj.data
        if (obj.vertex_groups or mesh.shape_keys is not None or mesh.users != 1 or not len(mesh.polygons)
                or any(slot.link != "DATA" for slot in obj.material_slots)):
            return False
    return len({_layout(obj.data) for obj in meshes}) == 1


def _copy_defaults(source, target):
    """Make `target` pick the same colour attribute and UV map as `source` when a shader names none.

    A mesh built from a bmesh starts with neither chosen. A material's Color Attribute node with no name then finds
    no colour at all, and the prop renders darker than it did."""
    colours, wanted = source.color_attributes, target.color_attributes
    names = [attribute.name for attribute in wanted]
    if 0 <= colours.render_color_index < len(colours) and colours[colours.render_color_index].name in names:
        wanted.render_color_index = names.index(colours[colours.render_color_index].name)
    if 0 <= colours.active_color_index < len(colours) and colours[colours.active_color_index].name in names:
        wanted.active_color_index = names.index(colours[colours.active_color_index].name)
    layers = target.uv_layers
    if 0 <= source.uv_layers.active_index < len(layers):
        layers.active_index = source.uv_layers.active_index
    if 0 <= source.uv_layers.active_render_index < len(layers):
        layers.active_render_index = source.uv_layers.active_render_index


def merge_prop_parts(collection, name):
    """Replace the objects of a prop's source collection by one mesh object named `name`.

    Returns how many objects it replaced, 0 when the prop was left as it was: a single mesh with no empty around it,
    a rig, anything animated, or anything not at the origin, which a merge would have to bake in."""
    objects = list(collection.objects)
    if len(objects) < 2 or not _foldable(objects):
        return 0
    meshes = [obj for obj in objects if obj.type == "MESH"]
    materials = []

    def slot_of(material):
        if material not in materials:
            materials.append(material)
        return materials.index(material)

    merged = bpy.data.meshes.new(name)
    builder = bmesh.new()
    try:
        for obj in meshes:
            # A mesh with no material slot draws with the first one of the merged mesh, which is not its own.
            slots = [slot_of(slot.material) for slot in obj.material_slots] or [slot_of(None)]
            first = len(builder.faces)
            builder.from_mesh(obj.data)
            builder.faces.ensure_lookup_table()
            for face in builder.faces[first:]:
                face.material_index = slots[min(face.material_index, len(slots) - 1)]
        builder.to_mesh(merged)
    finally:
        builder.free()
    expected = sum(len(obj.data.polygons) for obj in meshes)
    if len(merged.polygons) != expected or len(merged.vertices) != sum(len(obj.data.vertices) for obj in meshes):
        bpy.data.meshes.remove(merged)
        return 0
    for material in materials:
        merged.materials.append(material)
    _copy_defaults(meshes[0].data, merged)
    folded = bpy.data.objects.new(name, merged)
    collection.objects.link(folded)
    meshes_to_drop = [obj.data for obj in meshes]
    # Children before their parents, so removing an object never leaves another one pointing at a gone parent.
    for obj in sorted(objects, key=lambda item: len(list(_ancestors(item))), reverse=True):
        bpy.data.objects.remove(obj, do_unlink=True)
    for mesh in meshes_to_drop:
        if mesh.users == 0:
            bpy.data.meshes.remove(mesh)
    return len(objects)


def _ancestors(obj):
    parent = obj.parent
    while parent is not None:
        yield parent
        parent = parent.parent
