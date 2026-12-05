"""Small compatibility helpers for node group APIs across Blender releases."""


def add_group_socket(node_group, direction, socket_type, name):
    return node_group.interface.new_socket(
        name=name, in_out=direction, socket_type=socket_type)


def get_group_socket(node_group, direction, name):
    for item in node_group.interface.items_tree:
        if (item.item_type == 'SOCKET' and item.in_out == direction and
                item.name == name):
            return item
    raise KeyError("Node group %r has no %s socket named %r" %
                   (node_group.name, direction.lower(), name))


def principled_input(node, name):
    """Resolve legacy Principled BSDF socket names in Blender 5.x."""
    aliases = {
        'Specular': 'Specular IOR Level',
        'Transmission': 'Transmission Weight',
        'Subsurface': 'Subsurface Weight',
        'Emission': 'Emission Color',
        'Coat': 'Coat Weight',
        'Sheen': 'Sheen Weight',
    }
    return node.inputs.get(aliases.get(name, name)) or node.inputs.get(name)


def set_blend_mode(material, mode):
    """Map legacy alpha modes to Blender 4.2+ surface render methods."""
    if hasattr(material, 'surface_render_method'):
        material.surface_render_method = 'BLENDED' if mode == 'BLEND' else 'DITHERED'
    elif hasattr(material, 'blend_method'):
        material.blend_method = mode


def set_transmission_mode(material):
    """Enable EEVEE's raytraced material path without changing scene settings."""
    set_blend_mode(material, 'CLIP')
    if hasattr(material, 'use_raytrace_refraction'):
        material.use_raytrace_refraction = True
    elif hasattr(material, 'use_screen_refraction'):
        material.use_screen_refraction = True
    material['c2m_eevee_requires_raytracing'] = True
