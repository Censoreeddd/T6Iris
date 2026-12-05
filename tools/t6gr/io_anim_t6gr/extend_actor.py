"""Keep a captured actor visible for a user-editable interval on its NLA timeline."""
from contextlib import ExitStack
import math

import bpy
from bpy.props import StringProperty

from .rig_display import active_rig
from .sampled_motion import fcurves


HOLD = 't6gr_actor_hold'
START = 't6gr_hold_start'
MISSING = '["t6gr_missing"]'
POV = '["t6gr_camera_hidden"]'


def _previous_value(curve, end):
    # All importer visibility curves are constant on the exact scene clock.
    return next((float(point.co.y) for point in reversed(curve.keyframe_points[:])
                 if point.co.x < end), 0.0)


def _variable(driver, name, owner, path):
    variable = driver.variables.new()
    variable.name = name
    variable.type = 'SINGLE_PROP'
    variable.targets[0].id_type = owner.id_type
    variable.targets[0].id = owner
    variable.targets[0].data_path = path
    return variable


def _property(owner, name, value, rollback):
    if name in owner:
        raise ValueError('An existing property uses the name ' + name)
    owner[name] = value
    rollback.callback(owner.__delitem__, name)


def _keyed(action, slot, path, points):
    layer = action.layers[0] if action.layers else action.layers.new('Recorded visibility')
    strip = layer.strips[0] if layer.strips else layer.strips.new(type='KEYFRAME')
    curve = strip.channelbag(slot, ensure=True).fcurves.new(path)
    for time, value in points:
        curve.keyframe_points.insert(time, value).interpolation = 'CONSTANT'
    return curve


def _held_driver(obj, path, rig, value, rollback, recorded=None):
    if recorded is None:
        curve = obj.animation_data.drivers.find(path)
        if curve is None:
            raise ValueError('The recorded visibility driver is missing on ' + obj.name)
        driver = curve.driver
        if driver.expression not in {'missing', 'missing or (pov and not show_body)'}:
            raise ValueError('The visibility driver has been customized on ' + obj.name)
        source = driver.expression
        rollback.callback(setattr, driver, 'expression', source)
    else:
        if obj.animation_data.drivers.find(path):
            raise ValueError('The visibility driver has been customized on ' + obj.name)
        driver = obj.driver_add(path).driver
        rollback.callback(obj.driver_remove, path)
        _variable(driver, 'recorded', obj, recorded)
        source = 'recorded'
    switch = _variable(driver, 'hold', rig, '["' + HOLD + '"]')
    rollback.callback(driver.variables.remove, switch)
    driver.expression = f'{value} if hold > 0.5 else ({source})'


def _prepare_mesh(obj, rig, end, rollback):
    ad = obj.animation_data
    action, slot = ad.action, ad.action_slot
    # These actions contain small visibility channels only. Keep the original
    # intact and operate on a private copy, including in linked duplicates.
    copy = action.copy()
    rollback.callback(bpy.data.actions.remove, copy)
    def restore():
        ad.action = action
        ad.action_slot = slot
    rollback.callback(restore)
    ad.action = copy
    ad.action_slot = next(s for s in copy.slots if s.identifier == slot.identifier)
    channels = list(fcurves(copy, ad.action_slot))
    camera = next((f for f in channels if f.data_path == POV), None)
    end_hidden = 'not show_body' if camera and _previous_value(camera, end) else '0'
    for i, fc in enumerate(channels):
        path = fc.data_path
        if path in {'hide_viewport', 'hide_render'}:
            value = '0'
        elif path.startswith('modifiers["Recorded visibility | ') and path.endswith(('.show_viewport', '.show_render')):
            value = str(int(bool(_previous_value(fc, end))))
        else:
            continue
        # Preserve the original F-Curve at full precision, including gaps.
        name = 't6gr_hold_recorded_' + str(i)
        _property(obj, name, False, rollback)
        proxy = '["' + name + '"]'
        fc.data_path = proxy
        _held_driver(obj, path, rig, value, rollback, proxy)
    if camera:
        for path in ('hide_viewport', 'hide_render'):
            _held_driver(obj, path, rig, end_hidden, rollback)
    obj.update_tag()
    return end_hidden


def _legacy_rig_visibility(rig, presence, camera, end_hidden, rollback):
    # Older imports key the meshes alone. Put a copy of those switches on
    # the armature datablock, independent of its pose action and child meshes.
    data = rig.data
    if data.users != 1 or data.animation_data and data.animation_data.action:
        raise ValueError('The older rig uses shared or animated armature data')
    ad = data.animation_data_create()
    action = bpy.data.actions.new(rig.name[:44] + ' | Rig presence')
    rollback.callback(bpy.data.actions.remove, action)
    rollback.callback(setattr, ad, 'action', None)
    slot = action.slots.new(id_type=data.id_type, name=data.name)
    ad.action, ad.action_slot = action, slot
    driver = rig.driver_add('hide_viewport').driver
    rollback.callback(rig.driver_remove, 'hide_viewport')
    for name, fc in [('missing', presence), ('pov', camera)]:
        if fc is None:
            continue
        prop = 't6gr_legacy_' + name
        _property(data, prop, False, rollback)
        path = '["' + prop + '"]'
        _keyed(action, slot, path, [tuple(k.co) for k in fc.keyframe_points])
        _variable(driver, name, data, path)
    driver.expression = 'missing'
    if camera:
        _variable(driver, 'show_body', rig.parent, '["t6gr_show_pov_body"]')
        driver.expression = 'missing or (pov and not show_body)'
    _held_driver(rig, 'hide_viewport', rig, end_hidden, rollback)
    data.update_tag()


def _setup(rig, target, rollback):
    meshes = [o for o in rig.children if o.type == 'MESH' and o.find_armature() == rig]
    if not meshes:
        raise ValueError('The rig has no imported character meshes')
    end = None
    legacy_presence = legacy_camera = None
    for mesh in meshes:
        ad = mesh.animation_data
        if not ad or not ad.action or not ad.action_slot or ad.nla_tracks:
            raise ValueError('Expected the recorded mesh visibility action on ' + mesh.name)
        channels = {f.data_path: f for f in fcurves(ad.action, ad.action_slot)}
        fc = channels.get(MISSING) or channels.get('hide_render')
        if not fc or len(fc.keyframe_points) < 2 or fc.keyframe_points[-1].co.y < .5:
            raise ValueError('Cannot find the end of the recorded actor on ' + mesh.name)
        if end is not None and fc.keyframe_points[-1].co.x != end:
            raise ValueError('The model parts have different recorded end frames')
        end = fc.keyframe_points[-1].co.x
        legacy_presence, legacy_camera = fc, channels.get(POV)
    if target < end:
        raise ValueError(f'Move the playhead to frame {math.ceil(end)} or later')
    _property(rig, HOLD, 0.0, rollback)
    rig.id_properties_ui(HOLD).update(default=0.0, min=0.0, max=1.0)
    _property(rig, START, end, rollback)
    end_states = {_prepare_mesh(mesh, rig, end, rollback) for mesh in meshes}
    if len(end_states) != 1:
        raise ValueError('The model parts have inconsistent recorded camera visibility')
    end_hidden = end_states.pop()
    if rig.animation_data.drivers.find('hide_viewport'):
        _held_driver(rig, 'hide_viewport', rig, end_hidden, rollback)
    else:
        _legacy_rig_visibility(rig, legacy_presence, legacy_camera, end_hidden, rollback)
    return end


def extend_actor(context, rig):
    if not rig or rig.type != 'ARMATURE' or 't6gr_track_key' not in rig:
        raise ValueError('Choose an imported T6GR rig')
    scene, ad = context.scene, rig.animation_data
    if not ad or ad.use_tweak_mode or not ad.use_nla or any(t.is_solo for t in ad.nla_tracks):
        raise ValueError('Enable NLA playback and leave tweak or solo mode first')
    target = scene.frame_current + scene.frame_subframe
    with ExitStack() as rollback:
        start = rig[START] if START in rig else _setup(rig, target, rollback)
        if target < start:
            raise ValueError(f'Move the playhead to frame {math.ceil(start)} or later')
        holds = [s for t in ad.nla_tracks for s in t.strips if s.type == 'CLIP' and s.action and s.action.get('t6gr_hold_action')]
        if len(holds) > 1:
            raise ValueError('Resize the desired Hold strip in the NLA Editor')
        if holds:
            strip = holds[0]
            start = strip.frame_start
            if target < start:
                raise ValueError('Move the playhead past the start of the Hold strip')
            rollback.callback(setattr, strip, 'frame_end', strip.frame_end)
            track = next(t for t in ad.nla_tracks if strip in t.strips[:])
            for item in (track, strip):
                rollback.callback(setattr, item, 'mute', item.mute)
                item.mute = False
        else:
            action = bpy.data.actions.new(rig.name[:42] + ' | Hold')
            rollback.callback(bpy.data.actions.remove, action)
            action['t6gr_hold_action'] = True
            slot = action.slots.new(id_type='OBJECT', name=rig.name)
            _keyed(action, slot, '["' + HOLD + '"]', [(0, 1.0), (1, 1.0)])
            track = ad.nla_tracks.new(prev=ad.nla_tracks[-1]) if ad.nla_tracks else ad.nla_tracks.new()
            rollback.callback(ad.nla_tracks.remove, track)
            track.name = 'T6GR | Actor hold'
            strip = track.strips.new('Hold final pose', math.floor(start), action)
            strip.action_slot = slot
            strip.extrapolation = 'NOTHING'
            strip.frame_start = start
        # The recorded action already holds its exact last sample. This strip
        # only enables visibility, allowing authored pose clips on top of it.
        strip.frame_end = max(start + .01, target)
        rollback.callback(setattr, scene, 'frame_end', scene.frame_end)
        scene.frame_end = max(scene.frame_end, math.ceil(target))
        rig.update_tag()
        context.view_layer.update()
        scene.frame_set(scene.frame_current, subframe=scene.frame_subframe)
        rollback.pop_all()
    return strip


def _search_rigs(self, context, text):
    term = text.casefold()
    return sorted(o.name for o in context.view_layer.objects
                  if o.type == 'ARMATURE' and 't6gr_track_key' in o and term in o.name.casefold())


class T6GR_OT_extend_actor(bpy.types.Operator):
    bl_idname = 't6gr.extend_actor'
    bl_label = 'Extend Actor to Playhead'
    bl_description = 'Keep the final recorded pose visible through this frame. Trim or mute the Hold strip in the NLA Editor'
    bl_options = {'REGISTER', 'UNDO'}

    actor: StringProperty(name='Actor rig', search=_search_rigs, options={'SKIP_SAVE'})

    def invoke(self, context, event):
        rig = active_rig(context)
        if rig:
            self.actor = rig.name
            return self.execute(context)
        return context.window_manager.invoke_props_dialog(self)

    def execute(self, context):
        rig = context.view_layer.objects.get(self.actor) if self.actor else active_rig(context)
        try:
            strip = extend_actor(context, rig)
        except (ValueError, RuntimeError) as exc:
            self.report({'WARNING'}, str(exc))
            return {'CANCELLED'}
        self.report({'INFO'}, f'{rig.name} held through frame {strip.frame_end:g}')
        return {'FINISHED'}
