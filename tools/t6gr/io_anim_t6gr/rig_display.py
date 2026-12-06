"""Display recorded armatures with the original T6GR spherical joint markers."""

import bmesh
import bpy


def _joint_shape():
    for obj in bpy.data.objects:
        if obj.type == 'MESH' and obj.get('t6gr_control_shape') == 'SEModel Joint':
            return obj

    # Airyz's importer used a three-subdivision icosphere at every joint.
    # Keep one unlinked mesh for the whole file; pose bones own its references.
    mesh = bpy.data.meshes.new('T6GR SEModel Joint')
    bm = bmesh.new()
    try:
        bmesh.ops.create_icosphere(bm, subdivisions=3, radius=1)
        bm.to_mesh(mesh)
    finally:
        bm.free()
    shape = bpy.data.objects.new(mesh.name, mesh)
    shape['t6gr_control_shape'] = 'SEModel Joint'
    return shape


BONE_COLLECTION = 'T6GR bones'


def hide_bones(rig):
    """Keep a skeleton working but out of the viewport.

    A game character has a hundred bones and a gun nearly as many; drawn, they bury the model. Bones in a switched-off
    bone collection are not drawn, cannot be picked and still skin the mesh and take keyframes, so the rig behaves as
    it did. Edit T6GR Rig switches the collection back on.
    """
    armature = rig.data
    collection = armature.collections_all.get(BONE_COLLECTION)
    if collection is None:
        collection = armature.collections.new(BONE_COLLECTION)
    for bone in armature.bones:
        collection.assign(bone)
    collection.is_visible = False


def show_bones(rig):
    for collection in rig.data.collections_all:
        collection.is_visible = True


def configure_rig_display(rig):
    show_bones(rig)
    # Match the original size relative to the rest skeleton, including the
    # model origin in the bounds. The rest bones themselves drive skinning.
    low, high = [0.0] * 3, [0.0] * 3
    for bone in rig.data.bones:
        for axis, value in enumerate(bone.head_local):
            low[axis] = min(low[axis], value)
            high[axis] = max(high[axis], value)
    extent = sum(upper - lower for upper, lower in zip(high, low))
    # The legacy metre import applied a 0.394 object scale after making
    # its radius-two sphere. Express the corresponding floor in local units.
    units = rig.get('semodel_unit_scale', 1.0) or 1.0
    radius = 2 * max(0.000394 / units, extent / 600.0)

    rig.show_in_front = True
    rig.data.display_type = 'STICK'
    rig.data.show_bone_custom_shapes = True
    shape = None
    for bone in rig.pose.bones:
        old = bone.custom_shape
        if old and not (old.get('semodel_shared_bone_visual')
                        or old.get('t6gr_control_shape') in {'Link', 'Joint', 'SEModel Joint'}):
            continue
        if shape is None:
            shape = _joint_shape()
        bone.custom_shape = shape
        bone.use_custom_shape_bone_size = False
        bone.custom_shape_rotation_euler = (0, 0, 0)
        bone.custom_shape_translation = (0, 0, 0)
        bone.custom_shape_scale_xyz = (radius,) * 3


def active_rig(context):
    obj = context.active_object
    rig = obj.find_armature() if obj and obj.type == 'MESH' else obj
    if rig and rig.type == 'ARMATURE' and 't6gr_track_key' in rig:
        return rig
    return None


class T6GR_OT_edit_rig(bpy.types.Operator):
    bl_idname = 't6gr.edit_rig'
    bl_label = 'Edit T6GR Rig'
    bl_description = 'Show the joint controls and enter Pose Mode on the selected T6GR rig or skinned mesh'
    bl_options = {'REGISTER', 'UNDO'}

    @classmethod
    def poll(cls, context):
        return context.mode in {'OBJECT', 'POSE'} and active_rig(context) is not None

    def execute(self, context):
        rig = active_rig(context)
        if (rig.get('t6gr_rig_visibility_version') and rig.parent and rig.animation_data
                and any(not fc.driver.is_valid for fc in rig.animation_data.drivers
                        if fc.data_path == 'hide_viewport')):
            from .rig_visibility import refresh_visibility
            refresh_visibility(context.view_layer, rig.parent, [rig, *rig.children])
            context.view_layer.update()
        if not rig.visible_get(view_layer=context.view_layer) or rig.hide_select:
            self.report({'WARNING'}, 'Select a visible, selectable actor at a frame when its rig is present')
            return {'CANCELLED'}
        configure_rig_display(rig)
        if context.space_data and context.space_data.type == 'VIEW_3D':
            context.space_data.overlay.show_overlays = True
            context.space_data.overlay.show_bones = True
        if context.mode == 'OBJECT':
            for obj in context.selected_objects:
                obj.select_set(False)
            rig.select_set(True)
            context.view_layer.objects.active = rig
            bpy.ops.object.mode_set(mode='POSE')
        return {'FINISHED'}


def edit_rig_menu(self, context):
    if active_rig(context):
        self.layout.operator(T6GR_OT_edit_rig.bl_idname, icon='ARMATURE_DATA')
