"""Keep each recording's objects together without changing parenting or motion."""
import bpy

GROUPS = ('Camera', 'Players', 'Viewmodel', 'Other Entities')

def organize_take(collection, master, camera, instances):
    existing = list(collection.children_recursive)
    groups = {}
    for label in GROUPS:
        group = bpy.data.collections.new(label)
        group['t6gr_group'] = label
        collection.children.link(group)
        groups[label] = group

    def move(obj, group):
        if obj.name not in group.objects:
            group.objects.link(obj)
        for owner in list(obj.users_collection):
            if owner != group:
                owner.objects.unlink(obj)

    move(camera, groups['Camera'])
    counts = dict.fromkeys(GROUPS, 0)
    counts['Camera'] = 1
    for key, instance in instances.items():
        label = 'Players' if key[0] == 0 else ('Viewmodel' if key[0] == 3 else 'Other Entities')
        move(instance['root'], groups[label])
        for mesh in instance['meshes']:
            move(mesh, groups[label])
        counts[label] += 1
    # The shared loader initially creates one collection per source model.
    # Remove only the newly imported containers that this move emptied.
    for previous in reversed(existing):
        if not previous.objects and not previous.children:
            bpy.data.collections.remove(previous)
    master['t6gr_collection_layout'] = 1
    return {'version':1, 'groups':counts}
