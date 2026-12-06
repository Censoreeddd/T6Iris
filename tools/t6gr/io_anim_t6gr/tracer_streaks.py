"""Draw the recorded bullet tracers so they show in a render.

The take records each tracer the game spawns as a start and an end point (the engine events of kind player_tracer),
but not the streak itself, which the game draws with its own effect. add_tracer_guides only shows that path as a line
in the viewport. Here every tracer is also drawn as a short, bright streak that flies from the muzzle to where the bullet
landed, so a firing player is not just a muzzle flash. The look (length, thickness, colour, speed) is an approximation
of the game's tracer, not a copy of it.

The geometry and timing are plain functions; only draw() needs Blender."""
import math

# What a tracer looks like. All distances are metres.
SPEED = 300.0             # how fast the streak flies
LENGTH = 1.5              # how long it is in flight
RADIUS = 0.02             # how thick its bright end is
COLOR = (1.0, 0.62, 0.2)
STRENGTH = 8.0
SIDES = 6
# A tracer longer than this is not a bullet path but a bad capture: it is left out.
MOST_RANGE = 2000.0


def flight(distance, fps, speed=SPEED, length=LENGTH):
    """[(seconds after the shot, tail, head)] along the path, one entry per scene frame, until the streak is gone.

    The streak grows out of the muzzle (its tail waits there until it is `length` long), flies to the end of the
    path, and then its tail runs on to that end. tail and head are distances from the start of the path."""
    if not (distance > 0 and fps > 0 and speed > 0 and length > 0 and math.isfinite(distance)):
        return []
    gone = (distance + length) / speed
    steps = int(math.floor(gone * fps)) + 1
    rows = []
    for index in range(steps + 1):
        seconds = index / fps
        head = min(distance, speed * seconds)
        tail = min(distance, max(0.0, speed * seconds - length))
        rows.append((seconds, tail, head))
        if tail >= distance:
            break
    return rows


def tracers(engine_events):
    """[(sample, start, end)] of the recorded player tracers (positions in game inches)."""
    found = []
    for row in engine_events or ():
        event = row.get('event') or {}
        if event.get('kind') != 'player_tracer':
            continue
        start, end = event.get('start'), event.get('end')
        if (isinstance(start, (list, tuple)) and isinstance(end, (list, tuple)) and len(start) == 3 and len(end) == 3
                and all(isinstance(v, (int, float)) and math.isfinite(v) for v in (*start, *end))):
            found.append((row['frame'], tuple(start), tuple(end)))
    return found


def streak_mesh(bpy, sides=SIDES, radius=RADIUS):
    """A cone one metre long: the bright base (a hexagon) at the origin, the point one metre behind it on -Z."""
    mesh = bpy.data.meshes.new('T6GR Tracer')
    ring = [(radius * math.cos(2 * math.pi * i / sides), radius * math.sin(2 * math.pi * i / sides), 0.0)
            for i in range(sides)]
    vertices = ring + [(0.0, 0.0, -1.0)]
    faces = [tuple(reversed(range(sides)))] + [(i, (i + 1) % sides, sides) for i in range(sides)]
    mesh.from_pydata(vertices, [], faces)
    mesh.update()
    return mesh


def streak_material(bpy):
    material = bpy.data.materials.new('T6GR Tracer')
    material.use_nodes = True
    material.diffuse_color = (*COLOR, 1.0)
    nodes, links = material.node_tree.nodes, material.node_tree.links
    nodes.clear()
    emission = nodes.new('ShaderNodeEmission')
    emission.inputs['Color'].default_value = (*COLOR, 1.0)
    emission.inputs['Strength'].default_value = STRENGTH
    output = nodes.new('ShaderNodeOutputMaterial')
    links.new(emission.outputs[0], output.inputs['Surface'])
    return material


def draw(collection, parent, engine_events, world_scale, frame_offset, step, fps):
    """Add one flying streak per recorded tracer. Returns a small report, or None when there is nothing to draw.

    The keys are inserted with linear interpolation (a streak moves at a steady speed); the user's own default for
    new keys is put back afterwards."""
    import bpy

    edit = bpy.context.preferences.edit
    previous = edit.keyframe_new_interpolation_type
    edit.keyframe_new_interpolation_type = 'LINEAR'
    try:
        return _draw(collection, parent, engine_events, world_scale, frame_offset, step, fps)
    finally:
        edit.keyframe_new_interpolation_type = previous


def _draw(collection, parent, engine_events, world_scale, frame_offset, step, fps):
    import bpy
    from mathutils import Vector

    found = tracers(engine_events)
    if not found:
        return None
    holder = bpy.data.collections.new('Iris Tracers')
    collection.children.link(holder)
    mesh, material = streak_mesh(bpy), streak_material(bpy)
    mesh.materials.append(material)
    drawn = 0
    for number, (sample, start, end) in enumerate(found):
        origin = Vector(start) * world_scale
        path = Vector(end) * world_scale - origin
        distance = path.length
        if not 0 < distance <= MOST_RANGE:
            continue
        rows = flight(distance, fps)
        if not rows:
            continue
        direction = path / distance
        first = frame_offset + sample * step
        obj = bpy.data.objects.new('Iris Tracer | Sample %d | %d' % (sample, number), mesh)
        holder.objects.link(obj)
        obj.parent = parent
        obj.rotation_mode = 'QUATERNION'
        obj.rotation_quaternion = direction.to_track_quat('Z', 'Y')
        if hasattr(obj, 'visible_shadow'):
            obj.visible_shadow = False
        for property_name, hidden in (('hide_render', True), ('hide_viewport', True)):
            setattr(obj, property_name, hidden)
            obj.keyframe_insert(data_path=property_name, frame=first - 1)
        for seconds, tail, head in rows:
            frame = first + seconds * fps
            obj.location = origin + direction * head
            obj.scale = (1.0, 1.0, max(head - tail, 1e-6))
            obj.keyframe_insert(data_path='location', frame=frame)
            obj.keyframe_insert(data_path='scale', frame=frame)
            if seconds == 0:
                obj.hide_render = obj.hide_viewport = False
                obj.keyframe_insert(data_path='hide_render', frame=frame)
                obj.keyframe_insert(data_path='hide_viewport', frame=frame)
        last = first + rows[-1][0] * fps
        obj.hide_render = obj.hide_viewport = True
        obj.keyframe_insert(data_path='hide_render', frame=last + 1)
        obj.keyframe_insert(data_path='hide_viewport', frame=last + 1)
        drawn += 1
    if not drawn:
        bpy.data.collections.remove(holder)
        return None
    return {'streaks': drawn, 'speed_m_s': SPEED, 'length_m': LENGTH, 'approximate': True}
