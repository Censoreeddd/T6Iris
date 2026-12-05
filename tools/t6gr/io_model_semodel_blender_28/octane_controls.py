"""Editable native Octane controls; identity defaults preserve source channels."""

import os

_image_info = {}


def assign_image(node, image):
    """Reuse file-format metadata, keeping Octane's image helper and reload path.

    Octane normally asks its server for the same file's channel formats on every
    node assignment. Large maps reuse files in many layered materials. The reply
    depends only on the file, and contains no pixels or per-node color settings.
    """
    path = image.filepath_from_user()
    try:
        stat = os.stat(path)
        key = (os.path.normcase(os.path.abspath(path)), stat.st_size, stat.st_mtime_ns)
    except OSError:
        node.image = image
        return
    cached = _image_info.get(key)
    if cached and hasattr(node, 'last_image_name'):
        node.a_channel_format_enum_items_str = cached
        node.a_channel_format = 'Automatic'
        # The normal image callback still sets up the image helper and tags the
        # tree; only its redundant update_image_info request is skipped.
        node.last_image_name = image.name
    node.image = image
    info = getattr(node, 'a_channel_format_enum_items_str', '')
    if info:
        _image_info[key] = info


def uv_transform(nodes, label):
    node = nodes.new('Octane2DTransformation')
    node.label = label + ' | UV scale / rotate / offset'
    node.inputs['Scale'].default_value = (1.0, 1.0)
    node.inputs['Rotation'].default_value = 0.0
    node.inputs['Translation'].default_value = (0.0, 0.0)
    return node


def image_transform(tree, image, transform):
    tree.links.new(transform.outputs[0], image.inputs['UV transform'])


def color_adjust(nodes, links, source, label):
    node = nodes.new('OctaneColorCorrection')
    node.label = label + ' | color adjustment'
    links.new(source, node.inputs['Input'])
    return node.outputs[0]


def roughness_adjust(nodes, links, source, label):
    node = nodes.new('OctaneColorCorrection')
    node.label = label + ' | roughness (Gamma 1 = source)'
    links.new(source, node.inputs['Input'])
    # Identity correction; source gloss conversion belongs before this node.
    return node.outputs[0]


def normal_strength(nodes, links, source, label):
    flat = nodes.new('OctaneRGBColor')
    flat.label = label + ' | flat tangent normal'
    flat.a_value = (0.5, 0.5, 1.0)
    node = nodes.new('OctaneMixTexture')
    node.label = label + ' | normal strength (0 flat, 1 source)'
    node.inputs['Amount'].default_value = 1.0
    links.new(flat.outputs[0], node.inputs['First texture'])
    links.new(source, node.inputs['Second texture'])
    return node.outputs[0]
