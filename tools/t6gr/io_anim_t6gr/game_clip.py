"""Place a separately exported SEAnim on one recorded rig at the scene playhead."""
import math
import struct
from pathlib import Path
from types import SimpleNamespace

import bpy
from bpy.props import BoolProperty, StringProperty
from bpy_extras.io_utils import ImportHelper
from bpy_extras.wm_utils.progress_report import ProgressReport
from .rig_display import active_rig as object_rig


def active_rig(context):
    obj = context.active_object
    return object_rig(context) if obj and obj.select_get() and obj.mode in {'OBJECT', 'POSE'} else None


def validate_clip_header(header, modifiers, fmt):
    if header.frameCount < 1 or not math.isfinite(header.framerate) or header.framerate <= 0:
        raise ValueError("The clip has invalid timing")
    supported = {fmt.SEANIM_TYPE.SEANIM_TYPE_RELATIVE, fmt.SEANIM_TYPE.SEANIM_TYPE_ABSOLUTE,
                 fmt.SEANIM_TYPE.SEANIM_TYPE_DELTA}
    if header.animType not in supported or any(modifier not in supported for modifier in modifiers):
        raise ValueError("This SEAnim uses an unsupported animation type or additive modifier")
    if header.dataPresenceFlags & fmt.SEANIM_PRESENCE_FLAGS.SEANIM_PRESENCE_CUSTOM:
        raise ValueError("This clip has custom SEAnim data that SEAnim Support cannot import")


def clip_channels(rig, source, reader, keep_root):
    fmt = reader.SEAnim
    validate_clip_header(source.header, (m.modifier for m in source.boneAnimModifiers), fmt)
    bones = {b.name.lower(): b for b in rig.pose.bones}
    channels, missing = set(), []
    for tag in source.bones:
        name = tag.name.lower()
        if not name and source.header.animType == fmt.SEANIM_TYPE.SEANIM_TYPE_DELTA:
            name = next((root for root in reader.DeltaRootBones if root in bones), '')
        bone = bones.get(name)
        if bone is None:
            missing.append(tag.name or '<delta root>')
            continue
        if keep_root and bone.parent is None:
            continue
        for keys, prop in ((tag.posKeys, 'location'), (tag.rotKeys, 'rotation_quaternion'), (tag.scaleKeys, 'scale')):
            if keys:
                channels.add(bone.path_from_id(prop))
    if missing:
        raise ValueError(f"{len(missing)} clip bones missing on {rig.name}: " + ', '.join(missing[:5]))
    if not channels:
        raise ValueError("No animated channels remain for this rig with the selected root-motion option")
    return channels


def decode_clip(context, rig, filepath, channels, reader):
    # SEAnim Support evaluates a pose, temporarily binds its new action and
    # changes the scene clock. Decode on a clean rig, independent of the
    # target's playing strips, then transfer only the clip's authored channels.
    scene = context.scene
    clock = (scene.render.fps, scene.render.fps_base, scene.frame_start, scene.frame_end,
             scene.frame_current, scene.frame_subframe)
    selection, mode = list(context.selected_objects), rig.mode
    prior_active = context.view_layer.objects.active
    temp = bpy.data.objects.new("T6GR clip import", rig.data)
    action = None
    try:
        if mode != 'OBJECT':
            bpy.ops.object.mode_set(mode='OBJECT')
        scene.collection.objects.link(temp)
        for obj in selection:
            obj.select_set(False)
        temp.select_set(True)
        context.view_layer.objects.active = temp
        context.view_layer.update()
        settings = SimpleNamespace(translation_scale=1.0, frame_offset=0, timing='SOURCE', activate_imported=True)
        with ProgressReport(context.window_manager) as progress:
            progress.enter_substeps(1)
            item = reader.load_seanim(settings, context, progress, filepath)
            progress.leave_substeps()
        action = temp.animation_data.action
        slot = temp.animation_data.action_slot
        if item['status'] != 'success':
            raise ValueError('SEAnim Support could not import all required clip data')
        bag = action.layers[0].strips[0].channelbag(slot)
        for curve in list(bag.fcurves):
            if curve.data_path not in channels:
                bag.fcurves.remove(curve)
        if {curve.data_path for curve in bag.fcurves} != channels:
            raise ValueError('The decoded clip is missing animated channels')
        slot.name_display = rig.name
        action['seanim_source_slot'] = slot.identifier
        action['t6gr_game_clip'] = filepath
        return action, slot
    except Exception:
        if action:
            bpy.data.actions.remove(action)
        raise
    finally:
        if context.object == temp and temp.mode != 'OBJECT':
            bpy.ops.object.mode_set(mode='OBJECT')
        bpy.data.objects.remove(temp, do_unlink=True)
        scene.render.fps, scene.render.fps_base, scene.frame_start, scene.frame_end = clock[:4]
        for obj in selection:
            obj.select_set(True)
        context.view_layer.objects.active = prior_active
        if mode != 'OBJECT' and rig.mode != mode:
            bpy.ops.object.mode_set(mode=mode)
        scene.frame_set(clock[4], subframe=clock[5])


def add_clip(context, filepath, keep_root):
    rig = active_rig(context)
    if rig is None or rig.mode not in {'OBJECT', 'POSE'}:
        raise ValueError("Select a T6GR armature in Object or Pose Mode")
    if 'io_anim_seanim' not in context.preferences.addons:
        raise ValueError("Enable SEAnim Support 0.5.1 in Preferences > Add-ons")
    from io_anim_seanim import bl_info, import_seanim as reader
    if bl_info['version'] < (0, 5, 1):
        raise ValueError("Update SEAnim Support to 0.5.1 or newer")
    ad = rig.animation_data
    if ad is None or ad.use_tweak_mode or not ad.use_nla or any(track.is_solo for track in ad.nla_tracks):
        raise ValueError("Enable NLA playback and exit strip tweaking or solo mode first")
    prior, slot = ad.action, ad.action_slot
    if prior and ('t6gr_source_fps' not in prior or ad.action_blend_type != 'REPLACE'
                  or ad.action_influence != 1 or ad.action_extrapolation != 'HOLD'):
        raise ValueError("Push down the active action in the NLA Editor before adding a game clip")
    source = reader.SEAnim.Anim(filepath)
    channels = clip_channels(rig, source, reader, keep_root)
    scene = context.scene
    start = scene.frame_current + scene.frame_subframe
    scale = scene.render.fps / (scene.render.fps_base * source.header.framerate)
    action, clip_slot = decode_clip(context, rig, filepath, channels, reader)
    created = []
    try:
        if prior:
            # Active actions override all strips. Push the same recorded
            # action and slot onto an identity-timed track before overlaying.
            base = ad.nla_tracks.new(prev=ad.nla_tracks[-1]) if len(ad.nla_tracks) else ad.nla_tracks.new()
            created.append(base)
            base.name = "T6GR | Recorded keys"
            first = prior.frame_range[0]
            strip = base.strips.new(prior.name, math.floor(first), prior)
            strip.action_slot = slot
            strip.frame_start = first
            strip.extrapolation = 'HOLD'
            ad.action = None
        track = ad.nla_tracks.new(prev=ad.nla_tracks[-1]) if len(ad.nla_tracks) else ad.nla_tracks.new()
        created.append(track)
        track.name = "Game clip | " + Path(filepath).stem
        strip = track.strips.new(action.name, math.floor(start), action)
        strip.action_slot = clip_slot
        strip.action_frame_start = 0.0
        strip.action_frame_end = max(1, source.header.frameCount - 1)
        strip.frame_start = start
        strip.scale = scale
        strip.extrapolation = 'NOTHING'
        if abs(strip.scale - scale) > max(0.000001, scale * 0.000001):
            raise ValueError("The source and scene frame rates exceed Blender's NLA scale range")
        scene.frame_set(scene.frame_current, subframe=scene.frame_subframe)
        return strip
    except Exception:
        for track in reversed(created):
            ad.nla_tracks.remove(track)
        ad.action = prior
        if prior:
            ad.action_slot = slot
        bpy.data.actions.remove(action)
        scene.frame_set(scene.frame_current, subframe=scene.frame_subframe)
        raise


class T6GR_OT_add_game_clip(bpy.types.Operator, ImportHelper):
    bl_idname = 't6gr.add_game_clip'
    bl_label = "Add Game Animation (.seanim)"
    bl_description = "Place a compatible SEAnim on the selected T6GR armature at the playhead"
    bl_options = {'UNDO'}
    filename_ext = '.seanim'
    filter_glob: StringProperty(default="*.seanim", options={'HIDDEN'})
    keep_root: BoolProperty(name="Keep recorded root motion", default=True,
                            description="Use the T6GR capture for root bones throughout the clip")

    @classmethod
    def poll(cls, context):
        return active_rig(context) is not None

    def invoke(self, context, event):
        if self.filepath:
            return self.execute(context)
        return ImportHelper.invoke(self, context, event)

    def execute(self, context):
        try:
            strip = add_clip(context, self.filepath, self.keep_root)
        except (ValueError, RuntimeError, OSError, ImportError, struct.error, EOFError, IndexError) as exc:
            self.report({'ERROR'}, str(exc))
            return {'CANCELLED'}
        self.report({'INFO'}, f"Added {strip.name} at frame {strip.frame_start:g}")
        return {'FINISHED'}


class T6GR_FH_game_clip(bpy.types.FileHandler):
    bl_idname = 'T6GR_FH_game_clip'
    bl_label = "T6GR game animation"
    bl_import_operator = 't6gr.add_game_clip'
    bl_file_extensions = '.seanim'

    @classmethod
    def poll_drop(cls, context):
        return context.area and context.area.type in {'VIEW_3D', 'NLA_EDITOR'} and active_rig(context) is not None


def register():
    bpy.utils.register_class(T6GR_OT_add_game_clip)
    bpy.utils.register_class(T6GR_FH_game_clip)


def unregister():
    bpy.utils.unregister_class(T6GR_FH_game_clip)
    bpy.utils.unregister_class(T6GR_OT_add_game_clip)
