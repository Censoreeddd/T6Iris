"""Shared-mesh instances visible to Octane's viewport object filter."""
import bpy


def use_linked_meshes(instance, destination, diagnostics=None):
    """Retain the placement empty and share prototype mesh/material data.

    Octane 32.1 filters collection-instance children using the hidden prototype's
    viewport visibility. Visible linked objects avoid that filter without
    copying any mesh or material, changing transforms, or exposing prototypes.
    """
    if instance.get('c2m_instance_backend') == 'LINKED_MESH':
        return 0
    source = instance.instance_collection
    if source is None:
        return 0
    created = []
    try:
        # Blender invalidates the recursive collection iterator when a new
        # object is linked elsewhere in the scene. Snapshot it before copying.
        for prototype in list(source.all_objects):
            if prototype.type != 'MESH':
                continue
            obj = prototype.copy()
            created.append(obj)
            obj.name = instance.name + ' / ' + prototype.name
            destination.objects.link(obj)
            obj.parent = instance
            obj.matrix_parent_inverse.identity()
            obj.matrix_basis = prototype.matrix_world.copy()
            obj.hide_render = False
            obj.hide_viewport = False
            obj['c2m_linked_instance_surface'] = True
            obj['c2m_instance_owner'] = instance.name
            obj['c2m_source_surface_object'] = prototype.name
            # Object.copy retains the mesh pointer and therefore all material
            # slots, UV layers, custom normals, vertex colors and user edits.
            assert obj.data == prototype.data
        if created:
            instance.instance_type = 'NONE'
            instance['c2m_instance_backend'] = 'LINKED_MESH'
            instance['c2m_source_collection'] = source.name
            if diagnostics:
                diagnostics.counts['linked_instance_surfaces'] = diagnostics.counts.get('linked_instance_surfaces', 0) + len(created)
        return len(created)
    except Exception:
        for obj in created:
            bpy.data.objects.remove(obj, do_unlink=True)
        raise


def repair_scene_instances(scene):
    count = surfaces = 0
    for instance in list(scene.objects):
        if instance.instance_type != 'COLLECTION' or not instance.instance_collection:
            continue
        if 'c2m_source_instance_index' not in instance:
            continue
        destination = next(iter(instance.users_collection), None)
        if destination is not None:
            added = use_linked_meshes(instance, destination)
            count += bool(added)
            surfaces += added
    return count, surfaces
