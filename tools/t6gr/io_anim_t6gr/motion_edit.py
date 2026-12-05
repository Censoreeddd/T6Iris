"""Prepare editable copies of captured motion while retaining strip timing."""
from array import array

import bpy

from .rig_display import active_rig
from .sampled_motion import fcurves


def prepare_keys(rig):
    ad = rig.animation_data
    if not ad or ad.use_tweak_mode:
        raise ValueError('Leave NLA Tweak Mode before preparing recorded keys')
    strips = [s for track in ad.nla_tracks for s in track.strips
              if s.type == 'CLIP' and s.action and s.action.get('t6gr_compact_source_samples')]
    if len(strips) != 1:
        raise ValueError('Select a rig with one compact T6GR source strip')
    strip = strips[0]
    if strip.action_slot is None:
        raise ValueError('The recorded strip has no action slot')
    original = strip.action
    slot = strip.action_slot
    editable = original.copy()
    try:
        copied_slot = next(s for s in editable.slots if s.identifier == slot.identifier)
        point_count = 0
        for fc in fcurves(editable, copied_slot):
            points = fc.sampled_points
            if not points:
                continue
            count = len(points)
            expected = array('f', [0]) * (count * 2)
            points.foreach_get('co', expected)
            fc.convert_to_keyframes(start=int(expected[0]), end=int(expected[-2]) + 1)
            actual = array('f', [0]) * (count * 2)
            if len(fc.keyframe_points) != count:
                raise ValueError('Blender changed the number of recorded points')
            fc.keyframe_points.foreach_get('co', actual)
            if actual != expected:
                raise ValueError('Blender changed the coordinates of recorded points')
            point_count += count
        if not point_count:
            raise ValueError('The selected rig has no sampled motion')
        del editable['t6gr_compact_source_samples']
        editable['t6gr_source_action'] = original.name
        editable.name = rig.name[:44] + ' | Recorded Keys'
        strip.action = editable
        strip.action_slot = copied_slot
    except Exception:
        if strip.action != original:
            strip.action = original
            strip.action_slot = slot
        bpy.data.actions.remove(editable)
        raise
    original.use_fake_user = True
    return point_count


class T6GR_OT_prepare_keys(bpy.types.Operator):
    bl_idname = 't6gr.prepare_recorded_keys'
    bl_label = 'Make Recorded Keys Editable'
    bl_description = 'Copy the source strip to editable keys, retaining the original Action and strip timing'
    bl_options = {'REGISTER', 'UNDO'}

    @classmethod
    def poll(cls, context):
        return active_rig(context) is not None

    def execute(self, context):
        try:
            count = prepare_keys(active_rig(context))
        except (ValueError, RuntimeError) as exc:
            self.report({'WARNING'}, str(exc))
            return {'CANCELLED'}
        self.report({'INFO'}, f'{count:,} keys ready. Select the recorded strip in the NLA Editor and press Tab to edit.')
        return {'FINISHED'}


class T6GR_OT_show_tracks(bpy.types.Operator):
    bl_idname = 't6gr.show_tracks'
    bl_label = 'Show Animation Strips'
    bl_description = 'Show the selected rig in the existing Timeline, Dope Sheet or NLA Editor'

    def execute(self, context):
        rig = active_rig(context)
        area = max((a for a in context.screen.areas if a.type in {'DOPESHEET_EDITOR', 'NLA_EDITOR'}),
                   key=lambda a: a.width * a.height, default=None)
        if rig is None or area is None:
            self.report({'WARNING'}, 'Select a T6GR rig and open a Timeline or NLA Editor first')
            return {'CANCELLED'}
        if rig != context.active_object:
            rig.select_set(True)
            context.view_layer.objects.active = rig
        area.type = 'NLA_EDITOR'
        area.spaces.active.dopesheet.show_only_selected = True
        region = next(r for r in area.regions if r.type == 'WINDOW')
        with context.temp_override(area=area, region=region):
            bpy.ops.nla.view_all()
        return {'FINISHED'}


class T6GR_PT_animation(bpy.types.Panel):
    bl_idname = 'T6GR_PT_animation'
    bl_label = 'Recorded Animation'
    bl_space_type = 'VIEW_3D'
    bl_region_type = 'UI'
    bl_category = 'T6GR'

    @classmethod
    def poll(cls, context):
        return active_rig(context) is not None or any('t6gr_report' in obj for obj in context.view_layer.objects)

    def draw(self, context):
        self.layout.operator('t6gr.extend_actor')
        rig = active_rig(context)
        if not rig:
            return
        if rig.get('t6gr_iris_actor'):
            self.layout.label(text=rig['t6gr_iris_actor'], icon='ARMATURE_DATA')
        self.layout.operator('t6gr.edit_rig')
        self.layout.operator('t6gr.show_tracks')
        self.layout.operator('t6gr.prepare_recorded_keys')
        self.layout.operator('t6gr.add_game_clip')
