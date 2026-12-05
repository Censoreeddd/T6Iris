"""Compact one isolated T6GR import without dropping source motion samples.

No automatic execution, saving, rendering, or changes to installed add-ons.
Call compact_collection(bpy, collection, master), then save a NEW file only
when the returned verification passed. Original .blend remains untouched.
"""
import json
import math
from array import array
from pathlib import Path


def fcurves(action, slot):
    for layer in action.layers:
        for strip in layer.strips:
            if strip.type == 'KEYFRAME':
                bag = strip.channelbag(slot)
                if bag:
                    yield from bag.fcurves


def finalize_owner(owner, source_end, scene_offset, step, source_start=0):
    ad = owner.animation_data
    action, slot = ad.action, ad.action_slot
    track = ad.nla_tracks.new()
    track.name = 'T6GR | Source samples'
    strip = track.strips.new(action.name, int(math.floor(scene_offset)), action)
    strip.action_slot = slot
    strip.action_frame_start = source_start
    strip.action_frame_end = source_end
    strip.frame_start = scene_offset + (source_start-1)*step
    strip.scale = step
    strip.repeat = 1
    strip.blend_type = 'REPLACE'
    strip.extrapolation = 'HOLD'
    strip.influence = 1
    strip.blend_in = strip.blend_out = 0
    strip.use_auto_blend = False
    strip.use_animated_influence = strip.use_animated_time = False
    ad.action = None
    ad.use_nla = True
    action['t6gr_compact_source_samples'] = True
    return strip


def _snapshot(bpy, objects):
    deps = bpy.context.evaluated_depsgraph_get()
    data, switches = {}, []
    for obj in objects:
        evaluated = obj.evaluated_get(deps)
        data[obj.name+' | object world'] = array('f',(v for row in evaluated.matrix_world for v in row))
        if obj.type == 'ARMATURE':
            for bone in evaluated.pose.bones:
                world = evaluated.matrix_world @ bone.matrix
                data[obj.name+' | bone '+bone.name+' world'] = array('f',(v for row in world for v in row))
        if obj.type == 'CAMERA':
            data[obj.name+' | lens'] = array('f',[evaluated.data.lens])
        switches.append((obj.name, bool(evaluated.hide_render),
                         tuple((m.name, bool(m.show_render)) for m in evaluated.modifiers),
                         tuple((k, bool(evaluated[k])) for k in ('t6gr_missing','t6gr_camera_hidden')
                               if k in evaluated)))
    return data, switches


def _force_viewport_evaluation(bpy, objects):
    """Expose evaluation-only objects without changing render visibility.

    Hidden viewport objects may have stale matrix_world on evaluated_get.
    Temporarily mute only hide_viewport animation/driver channels, leaving
    hide_render, POV custom properties, and render modifiers untouched.
    Returns original flags and a restoration closure.
    """
    object_flags = [(o, bool(o.hide_viewport), bool(o.hide_get())) for o in objects]
    initial_world = {o.name:list(v for row in o.matrix_world for v in row)
                     for o in objects if o.name == 'c_chn_mp_pla_assault_fb_LOD0_mesh_0.008'}
    curve_flags = []
    seen = set()
    for obj in objects:
        ad = obj.animation_data
        if not ad:
            continue
        curves = list(ad.drivers)
        if ad.action:
            curves.extend(fcurves(ad.action,ad.action_slot))
        for fc in curves:
            if fc.data_path == 'hide_viewport' and fc.as_pointer() not in seen:
                seen.add(fc.as_pointer())
                curve_flags.append((fc,fc.mute))
                fc.mute = True
    chosen = set(objects)
    collection_flags, layer_flags = [], []
    def visit(layer):
        relevant = bool(chosen.intersection(layer.collection.objects))
        for child in layer.children:
            relevant = visit(child) or relevant
        if relevant:
            layer_flags.append((layer,layer.exclude,layer.hide_viewport))
            layer.exclude = False
            layer.hide_viewport = False
            col = layer.collection
            collection_flags.append((col,col.hide_viewport))
            col.hide_viewport = False
        return relevant
    visit(bpy.context.view_layer.layer_collection)
    bpy.context.view_layer.update()
    for obj,_,_ in object_flags:
        obj.hide_viewport = False
        obj.hide_set(False)
    bpy.context.view_layer.update()
    diagnostic_name = 'c_chn_mp_pla_assault_fb_LOD0_mesh_0.008'
    diagnostics = []
    for obj,hide_viewport,hide_get in object_flags:
        if obj.name == diagnostic_name:
            diagnostics.append({'object':obj.name,'original_hide_viewport':hide_viewport,
                'original_hide_get':hide_get,'hide_render':bool(obj.hide_render),
                'parent':obj.parent.name if obj.parent else None,
                'parent_type':obj.parent_type,'parent_bone':obj.parent_bone,
                'basis':list(v for row in obj.matrix_basis for v in row),
                'world_before_viewport_refresh':initial_world.get(obj.name),
                'world':list(v for row in obj.matrix_world for v in row),
                'parent_world':list(v for row in obj.parent.matrix_world for v in row) if obj.parent else None})
    for diagnostic in diagnostics:
        diagnostic['collection_viewport_flags'] = [
            {'collection':c.name,'original_hide_viewport':h} for c,h in collection_flags]
        diagnostic['layer_viewport_flags'] = [
            {'collection':l.collection.name,'original_exclude':e,'original_hide_viewport':h}
            for l,e,h in layer_flags]
    def restore():
        for fc,mute in curve_flags:
            fc.mute = mute
        for obj,hide_viewport,hide_get in object_flags:
            obj.hide_viewport = hide_viewport
            obj.hide_set(hide_get)
        for col,hidden in reversed(collection_flags):
            col.hide_viewport = hidden
        for layer,exclude,hidden in reversed(layer_flags):
            layer.exclude,layer.hide_viewport = exclude,hidden
    return diagnostics,restore


def compact_collection(bpy, collection, master, tolerance=0.0005, report_path=None):
    scene = bpy.context.scene
    report_name = master.get('t6gr_report')
    if not report_name or report_name not in bpy.data.texts:
        raise ValueError('T6GR report metadata required; refusing to guess timing')
    report = json.loads(bpy.data.texts[report_name].as_string())
    frames = int(report['frames'])
    source_fps = float(master['t6gr_source_fps'])
    scene_fps = float(report['scene_fps'])
    step = scene_fps / source_fps
    objects = sorted(list(collection.all_objects), key=lambda o:o.name)
    owners = []
    for obj in objects:
        if obj.type == 'CAMERA':
            # Keep POV transform and lens keys on their exact scene clock.
            # FOV jumps expose float precision in NLA time remapping, while
            # these small camera actions do not drive the memory pressure.
            continue
        for owner in (obj, obj.data if obj.type == 'CAMERA' else None):
            if owner and owner.animation_data and owner.animation_data.action:
                owners.append(owner)
    offsets = {float(o.animation_data.action['t6gr_frame_offset']) for o in owners
               if 't6gr_frame_offset' in o.animation_data.action}
    if len(offsets) != 1:
        raise ValueError('Expected one unambiguous recorded frame offset')
    offset = offsets.pop()
    plans, transitions, motion_owners = [], set(), []
    action_ids = set()
    for owner in owners:
        ad = owner.animation_data
        action, slot = ad.action, ad.action_slot
        if ad.nla_tracks or action.as_pointer() in action_ids:
            raise ValueError('Existing NLA/shared bound actions need separate handling: '+owner.name)
        action_ids.add(action.as_pointer())
        if len(action.layers) != 1 or len(action.layers[0].strips) != 1:
            raise ValueError('Layered action not supported: '+action.name)
        owner_curves = list(fcurves(action,slot))
        all_constant = all({k.interpolation for k in fc.keyframe_points} == {'CONSTANT'} for fc in owner_curves)
        if all_constant:
            # Preserve original scene-clock float key boundaries exactly.
            for fc in owner_curves:
                transitions.update(k.co.x for k in fc.keyframe_points)
            continue
        if any({k.interpolation for k in fc.keyframe_points} == {'CONSTANT'} for fc in owner_curves):
            raise ValueError('Mixed motion/visibility action requires separate channels: '+action.name)
        motion_owners.append(owner)
        for fc in owner_curves:
            keys = fc.keyframe_points
            modes = {k.interpolation for k in keys}
            if (not keys or fc.sampled_points or fc.modifiers or fc.driver or fc.mute
                    or modes not in ({'LINEAR'},{'CONSTANT'})
                    or fc.extrapolation != 'CONSTANT'):
                raise ValueError('Edited/unsupported curve: '+action.name+' '+fc.data_path)
            coords = array('f',[0.0])*(len(keys)*2)
            keys.foreach_get('co',coords)
            for i in range(0,len(coords),2):
                source = (coords[i]-offset)/step+1
                nearest = round(source)
                if abs(source-nearest) > tolerance or nearest < 0 or nearest > frames+1:
                    raise ValueError('Off-source-grid key: '+action.name+' '+fc.data_path+' '+str(source))
                if modes == {'CONSTANT'}:
                    transitions.add(coords[i])
            # Hold only curve identity; avoid duplicating the entire key dataset.
            plans.append((fc,modes == {'CONSTANT'}))
    end = offset+(frames-1)*step
    times = {offset+(end-offset)*i/19 for i in range(20)}
    boundary_times = {offset-step-step*.001, offset-step,
                      offset-step*.001, offset, end,
                      end+step*.001, end+step, end+step+step*.001}
    times.update(boundary_times)
    for t in sorted(transitions):
        if offset <= t <= end:
            times.update((max(offset,t-step*.001),t,min(end,t+step*.001)))
    # Limit transition checks to bounded representative early/middle/late events.
    times = sorted(times)
    if len(times)>80:
        times = sorted({times[round(i*(len(times)-1)/79)] for i in range(80)} | boundary_times)
    def settime(t):
        integer = math.floor(t)
        scene.frame_set(integer,subframe=t-integer)
        bpy.context.view_layer.update()
    old = scene.frame_current+scene.frame_subframe
    baseline = []
    viewport_diagnostics,restore_viewport = _force_viewport_evaluation(bpy,objects)
    try:
        for t in times:
            settime(t)
            baseline.append(_snapshot(bpy,objects))
        before_keys = sum(len(fc.keyframe_points) for fc,_ in plans)
        for fc,constant in plans:
            coords = array('f',[0.0])*(len(fc.keyframe_points)*2)
            fc.keyframe_points.foreach_get('co',coords)
            for i in range(0,len(coords),2):
                coords[i] = round((coords[i]-offset)/step+1)
            fc.keyframe_points.foreach_set('co',coords)
            fc.update()
            if not constant:
                # A short-lived actor need not acquire a full-take sample
                # array. Constant extrapolation holds its endpoint poses.
                first = max(1, int(round(fc.keyframe_points[0].co.x)))
                last = min(frames, int(round(fc.keyframe_points[-1].co.x)))
                last = max(first,last)
                # Public RNA API uses an EXCLUSIVE end (unlike BKE storage).
                fc.convert_to_samples(start=first,end=last+1)
                if (len(fc.sampled_points) != last-first+1
                        or fc.sampled_points[0].co.x != first
                        or fc.sampled_points[-1].co.x != last):
                    raise RuntimeError('DO NOT SAVE: sampled endpoint/count mismatch '+fc.data_path)
        strips = [finalize_owner(o,frames+1,offset,step) for o in motion_owners]
        error, mismatches, worst = 0.0, [], []
        for t,(expected,flags) in zip(times,baseline):
            settime(t)
            actual,newflags = _snapshot(bpy,objects)
            if expected.keys()!=actual.keys():
                raise RuntimeError('Evaluated bone/channel count changed')
            local_error, label, component = 0.0, '', -1
            for name, values in expected.items():
                for index,(a,b) in enumerate(zip(values,actual[name])):
                    delta = abs(a-b)
                    if delta > local_error:
                        local_error, label, component = delta, name, index
            error = max(error,local_error)
            worst.append({'frame':t,'error':local_error,'channel':label,'matrix_component':component,
                          'before':expected[label][component] if label else None,
                          'after':actual[label][component] if label else None})
            if flags != newflags:
                mismatches.append(t)
        result = {'passed':error<0.001 and not mismatches,'max_error':error,
                  'switch_mismatch_frames':mismatches,'checked_times':times,
                  'objects':len(objects),'armatures':sum(o.type=='ARMATURE' for o in objects),
                  'owners':len(owners),'curves':len(plans),'before_keys':before_keys,
                  'motion_owners':len(motion_owners),'unchanged_constant_owners':len(owners)-len(motion_owners),
                  'unchanged_camera_objects':[o.name for o in objects if o.type=='CAMERA'],
                  'after_keys':sum(len(fc.keyframe_points) for fc,_ in plans),
                  'sample_points':sum(len(fc.sampled_points) for fc,_ in plans),
                  'source_fps':source_fps,'scene_fps':scene_fps,'source_frames':frames,
                  'scene_frame_offset':offset,'blender':bpy.app.version_string,
                  'viewport_evaluation_audit':viewport_diagnostics,
                  'largest_errors':sorted(worst,key=lambda item:item['error'],reverse=True)[:20]}
        target = Path(report_path) if report_path else Path(__file__).with_name('compact-motion-verification.json')
        target.write_text(json.dumps(result,indent=2))
        if not result['passed']:
            raise RuntimeError('DO NOT SAVE: compact verification failed '+json.dumps(result))
        return result
    finally:
        restore_viewport()
        settime(old)
