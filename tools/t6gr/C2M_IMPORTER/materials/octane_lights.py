"""C2M lights using the installed Octane Blender add-on's native setup."""

from math import degrees
import math


def world_has_daylight(scene):
    """Only follow the active lighting output, never disconnected world nodes."""
    tree = scene.world.node_tree if scene.world and scene.world.use_nodes else None
    if tree is None:
        return False
    outputs = [n for n in tree.nodes if n.bl_idname in ('OctaneEditorWorldOutputNode', 'ShaderNodeOutputWorld') and getattr(n, 'is_active_output', True)]
    pending = [l.from_node for n in outputs for key in ('Environment', 'Surface') if key in n.inputs for l in n.inputs[key].links]
    visited = set()
    while pending:
        node = pending.pop()
        if node.as_pointer() in visited:
            continue
        visited.add(node.as_pointer())
        if node.bl_idname == 'OctaneDaylightEnvironment':
            return True
        pending.extend(l.from_node for socket in node.inputs for l in socket.links)
    return False



def configure_light(light_object, source, power_scale=1.0):
    # This is the same setup routine used by Octane 32.1's Quick Add lights.
    from octane.nodes.base_node_tree import NodeTreeHandler

    data = light_object.data
    spot_size, spot_blend = getattr(data, "spot_size", 0.0), getattr(data, "spot_blend", 0.0)
    if data.type == 'POINT':
        data.octane.octane_point_light_type = 'Sphere'
        # CoD's source radius is not a measured physical emitter diameter.
        # Preserve it as metadata instead of making a many-metre light bulb.
        data.shadow_soft_size = 0.025
    elif data.type == 'SUN':
        data.octane.octane_directional_light_type = 'Directional'
    data.use_nodes = True
    NodeTreeHandler.update_new_light(light_object)

    if data.type == 'SPOT':
        data.spot_size, data.spot_blend = spot_size, spot_blend
    nodes = data.node_tree.nodes
    emission = next((n for n in nodes if n.bl_idname == 'OctaneTextureEmission'), None)
    if emission is None:
        raise RuntimeError('Octane did not create its Texture Emission light shader.')

    rgb = tuple(max(0.0, float(c)) for c in source.Color[:3])
    peak = max(1.0, *rgb)
    emission.label = 'CoD light — edit color, Power and Distribution'
    emission.inputs['Texture'].default_value = tuple(c / peak for c in rgb)
    # Source intensity is not calibrated power. Keep relative differences but
    # avoid multiplying every game light by 500, which clips the Cargo scene.
    relative = max(0.0, float(source.Color[3])) * peak
    base = 0.5 if data.type == 'SUN' else (15.0 if data.type == 'SPOT' else 5.0)
    ceiling = 2.0 if data.type == 'SUN' else 100.0
    emission.inputs['Power'].default_value = min(ceiling, base * relative ** 0.5) * power_scale
    emission.inputs['Surface brightness'].default_value = False
    emission.inputs['Cast shadows'].default_value = True

    for node in nodes:
        if node.bl_idname == 'OctaneSpotlight':
            node.inputs['Cone angle'].default_value = min(180.0, degrees(spot_size))
            node.inputs['Hardness'].default_value = max(0.0, min(1.0, 1.0 - spot_blend))
            node.label = 'CoD cone — replace Distribution with IES if desired'
        elif node.bl_idname == 'OctaneVolumetricSpotlight':
            node.source_type = 'Automatic'
            node.inputs['Cone hardness'].default_value = max(0.0, min(1.0, 1.0 - spot_blend))
            node.inputs['Enable barn doors'].default_value = False

    import bpy
    if data.type == 'SUN' and world_has_daylight(bpy.context.scene):
        light_object.hide_render = True
        light_object.hide_viewport = True
        data['c2m_disabled_reason'] = 'Connected Octane daylight already supplies the sun; enable this source SUN only for a replacement lighting setup.'
    data['c2m_octane_light'] = True
    data['c2m_source_color_intensity'] = list(source.Color)
    data['c2m_source_radius_game_units'] = float(source.Radius)
    data['c2m_source_attenuation'] = float(source.dAttenuation)
    data['c2m_power_is_photometrically_calibrated'] = False
    data['c2m_ies_profile'] = 'Not provided by C2M'
    return light_object
