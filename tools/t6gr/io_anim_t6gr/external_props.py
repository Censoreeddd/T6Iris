"""Load and share the external OBJ assets placed by Iris."""
import json
import math
from pathlib import Path, PureWindowsPath

import bpy
from mathutils import Matrix


def placement_reference(instance, path, seen):
    identifier = instance.get('id')
    if type(identifier) is not int or not 0 < identifier <= 0xffffffff or identifier in seen:
        raise ValueError('Invalid or duplicate OBJ placement ID.')
    seen.add(identifier)
    name, reference = instance.get('name'), instance.get('obj')
    if (not isinstance(name, str) or '\0' in name or not isinstance(reference, str)
            or not reference or '\0' in reference):
        raise ValueError('Invalid external OBJ name or path.')
    asset = Path(reference)
    if not asset.is_absolute() and PureWindowsPath(reference).is_absolute():
        raise ValueError(f'Cannot resolve the Windows OBJ path on this computer: {reference}')
    asset = (path.parent / asset).resolve()
    if asset.suffix.lower() != '.obj' or not asset.is_file():
        raise ValueError(f'Cannot find the OBJ used by {name}: {asset}')

    tints = instance.get("material_tints", {})
    if not isinstance(tints, dict) or any(
            not isinstance(rgb, list) or len(rgb) != 3 or
            any(type(v) not in (float, int) or not 0 <= v <= 1 for v in rgb)
            for rgb in tints.values()):
        raise ValueError(f'Invalid material tints for {name}.')
    textures = {}
    entries = instance.get("material_textures", {})
    if not isinstance(entries, dict):
        raise ValueError(f'Invalid texture overrides for {name}.')
    for surface, reference in entries.items():
        if not isinstance(reference, str) or not reference or chr(0) in reference:
            raise ValueError(f'Invalid replacement image for {name} / {surface}.')
        image = (path.parent / reference).resolve()
        if not image.is_file():
            raise ValueError(f'Missing replacement image for {name} / {surface}: {image}')
        textures[surface] = image
    return identifier, name, asset, tints, textures


def read_snapshot(filename, recording=None):
    path = Path(filename).resolve()
    with path.open(encoding='utf-8') as stream:
        data = json.load(stream)
    if isinstance(data, dict) and data.get('format') == 'T6Iris.external-prop-motion':
        from .external_motion import read_motion
        return read_motion(data, path, recording)
    if (not isinstance(data, dict) or data.get('format') != 'T6Iris.external-prop-snapshot'
            or type(data.get('version')) is not int or data['version'] != 1
            or not isinstance(data.get('instances'), list)):
        raise ValueError('Choose an OBJ placement snapshot or prop motion file exported from Iris.')
    for field in ('timeline_tick', 'actor_tick'):
        if type(data.get(field)) is not int or not 0 <= data[field] <= 0xffffffff:
            raise ValueError(f'Invalid OBJ placement snapshot field: {field}')

    seen = set()
    placements = []
    for instance in data['instances']:
        if not isinstance(instance, dict):
            raise ValueError('Invalid OBJ placement.')
        identifier, name, asset, tints, textures = placement_reference(instance, path, seen)
        rows = instance.get('world_matrix')
        if (not isinstance(rows, list) or len(rows) != 4
                or any(not isinstance(row, list) or len(row) != 4 for row in rows)
                or any(type(x) not in (float, int) or not math.isfinite(x) for row in rows for x in row)
                or rows[3] != [0, 0, 0, 1]):
            raise ValueError(f'Invalid OBJ world transform for {name}.')
        placements.append((identifier, name, asset, tints, textures, Matrix(rows)))
    return path, data['timeline_tick'], data['actor_tick'], placements


def load_geometry(asset, world_scale):
    before = set(bpy.data.objects)
    result = bpy.ops.wm.obj_import(
        filepath=str(asset), forward_axis='Y', up_axis='Z', use_split_objects=False,
        use_split_groups=False, mtl_name_collision_mode='MAKE_UNIQUE')
    objects = set(bpy.data.objects) - before
    meshes = [obj for obj in objects if obj.type == 'MESH' and len(obj.data.polygons)]
    if result != {'FINISHED'} or len(meshes) != 1:
        raise ValueError(f'Expected one triangle mesh when reading the external OBJ: {asset}')
    source = meshes[0]
    geometry = source.data
    geometry.transform(Matrix.Scale(world_scale, 4) @ source.matrix_world)
    geometry.update()
    for obj in objects - {source}:
        data = obj.data
        bpy.data.objects.remove(obj, do_unlink=True)
        if data and data.users == 0:
            if isinstance(data, bpy.types.Curve):
                bpy.data.curves.remove(data)
            elif isinstance(data, bpy.types.Mesh):
                bpy.data.meshes.remove(data)
    return source


def apply_materials(obj, tints, textures):
    if not tints and not textures:
        return
    if not obj.material_slots:
        # The native OBJ reader assigns unmaterialed surfaces to its Default slot.
        if "Default" not in tints and "Default" not in textures:
            return
        obj.data.materials.append(None)
    for slot in obj.material_slots:
        original = slot.material
        name = original.name if original else "Default"
        surface = name
        if surface not in textures and surface not in tints and name.rpartition(".")[2].isdigit():
            surface = name.rpartition(".")[0]
        image_path = textures.get(surface)
        tint = tints.get(surface)
        if tint is None and image_path is None:
            continue
        tint = tint or (1, 1, 1)
        material = original.copy() if original else bpy.data.materials.new("Default")
        material.name = f"{obj.name} | {name}"
        slot.link = 'OBJECT'
        slot.material = material
        material.diffuse_color = (*[v * t for v, t in zip(material.diffuse_color, tint)], material.diffuse_color[3])
        if image_path and not material.node_tree:
            material.use_nodes = True
        shader = next((node for node in material.node_tree.nodes if node.type == 'BSDF_PRINCIPLED'), None) if material.node_tree else None
        if shader is None:
            continue
        color = shader.inputs['Base Color']
        if image_path:
            source_node = color.links[0].from_node if color.is_linked else None
            if source_node is None or source_node.type != 'TEX_IMAGE':
                source_node = material.node_tree.nodes.new('ShaderNodeTexImage')
            source_node.image = bpy.data.images.load(str(image_path), check_existing=True)
            material.node_tree.links.new(source_node.outputs['Color'], color)
            material.node_tree.links.new(source_node.outputs['Alpha'], shader.inputs['Alpha'])
        if tuple(tint) == (1, 1, 1):
            continue
        if color.is_linked:
            source = color.links[0].from_socket
            mix = material.node_tree.nodes.new('ShaderNodeMixRGB')
            mix.blend_type = 'MULTIPLY'
            mix.inputs[0].default_value = 1
            mix.inputs[2].default_value = (*tint, 1)
            material.node_tree.links.new(source, mix.inputs[1])
            material.node_tree.links.new(mix.outputs[0], color)
        else:
            color.default_value = (*[v * t for v, t in zip(color.default_value, tint)], color.default_value[3])


def create_instance(templates, collection, master, identifier, name, asset, world_scale):
    if asset in templates:
        obj = bpy.data.objects.new(name or asset.stem, templates[asset])
    else:
        obj = load_geometry(asset, world_scale)
        templates[asset] = obj.data
        for old in list(obj.users_collection):
            old.objects.unlink(obj)
        obj.name = name or asset.stem
    collection.objects.link(obj)
    obj.parent = master
    obj['iris_prop_id'] = identifier
    obj['iris_obj'] = str(asset)
    return obj


def import_snapshot(snapshot, take_collection, master, world_scale):
    filename, timeline_tick, actor_tick, placements = snapshot
    collection = bpy.data.collections.new('OBJ placements')
    take_collection.children.link(collection)
    collection['iris_snapshot'] = str(filename)
    collection['iris_timeline_tick'] = timeline_tick
    collection['iris_actor_tick'] = actor_tick
    templates = {}
    for identifier, name, asset, tints, textures, pose in placements:
        obj = create_instance(templates, collection, master, identifier, name, asset, world_scale)
        apply_materials(obj, tints, textures)
        pose = pose.copy()
        pose.translation = pose.translation * world_scale
        obj.matrix_local = pose
    return {'instances': len(placements), 'assets': len(templates), 'timeline_tick': timeline_tick,
            'actor_tick': actor_tick, 'collection': collection.name, 'snapshot': str(filename)}
