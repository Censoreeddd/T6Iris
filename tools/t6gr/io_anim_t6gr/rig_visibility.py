"""Viewport-only rig presence, independent of recorded or replacement poses.

Presence is keyed on the take's master, on the exact scene clock. Drivers
read that ancestor rather than a child mesh (which would create a dependency
cycle through the mesh's armature modifier). No frame handlers are needed.
"""


def refresh_visibility(view_layer, master, objects):
    # A modal import yields to redraw while the take still has only some of
    # its custom properties. Blender can cache that incomplete evaluated ID
    # and mark drivers that read later properties invalid until recompiled.
    master.update_tag()
    drivers = []
    for obj in objects:
        if obj.animation_data:
            visibility = [fc.driver for fc in obj.animation_data.drivers
                          if fc.data_path in {'hide_viewport', 'hide_render'}]
            if visibility:
                obj.update_tag()
                drivers.extend(visibility)
    view_layer.update()
    for driver in drivers:
        if not driver.is_valid:
            driver.expression = driver.expression


def animate_rig_visibility(root, master, action, key, present, camera_hidden,
                           frame_count, offset, step, curves):
    if root.type != 'ARMATURE':
        return False
    if root.animation_data and any(
            fc.data_path == 'hide_viewport' for fc in root.animation_data.drivers):
        raise ValueError('Rig already has a viewport visibility driver: ' + root.name)

    suffix = '_'.join(str(int(value)) for value in key)
    missing = 't6gr_rig_missing_' + suffix
    pov = 't6gr_rig_pov_' + suffix
    has_pov = any(camera_hidden.values())
    channels = [(missing, True, lambda frame: frame not in present)]
    if has_pov:
        channels.append((pov, False, lambda frame: camera_hidden.get(frame, False)))
        if 't6gr_show_pov_body' not in master:
            master['t6gr_show_pov_body'] = False
            master.id_properties_ui('t6gr_show_pov_body').update(
                description='Show the recorded third-person body when editing from another camera')

    for name, initial, value_at in channels:
        master[name] = initial
        master.id_properties_ui(name).update(
            description='Recorded skeleton visibility for ' + root.name)
        switches = {offset-step: initial}
        previous = initial
        for frame in range(frame_count+1):
            current = value_at(frame)
            if current != previous:
                switches[offset+frame*step] = current
            previous = current
        curves(master, action, '["'+name+'"]',
               list(switches), list(switches.values()), True)

    driver = root.driver_add('hide_viewport').driver
    driver.type = 'SCRIPTED'
    driver.expression = 'missing or (pov and not show_body)' if has_pov else 'missing'
    inputs = [('missing', missing)]
    if has_pov:
        inputs.extend((('pov', pov), ('show_body', 't6gr_show_pov_body')))
    for name, property_name in inputs:
        variable = driver.variables.new()
        variable.name = name
        variable.type = 'SINGLE_PROP'
        variable.targets[0].id = master
        variable.targets[0].data_path = '["'+property_name+'"]'
    root['t6gr_rig_visibility_version'] = 1
    return True
