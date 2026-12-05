"""Give imported BO2 materials the transparency Blender's importers leave out.

The OAT glTF export and the GfxWorld dump describe a surface by its colour map
alone, so every leaf card, fence, decal and window arrives opaque: transparent
texels draw as whatever RGB sits under them (black cards, dark slabs).  The
material's technique, which says whether alpha is a cutout, is not exported, so
this works from the image instead.

BO2 packs two kinds of data into a colour map's alpha channel:

* a combined image (``~~-g<colour>-rgb&~-r<gloss>-a~<hash>``) keeps the gloss map
  there, so its alpha is never transparency;
* a single-source image (``~-g<name>.dds``) keeps its own alpha, which is a
  cutout or blend when it holds clear or partly clear texels.

A weapon's colour map (``~-gmtl_t6_wpn_*_col.dds``) is the exception to that
second rule: its alpha is the camo mask, white where a camo paints the gun and
black where worn metal shows through.  With the camo off the game blends in a
neutral grey (``weapon_camo_neutral``, 50% for every channel), which leaves the
colour map unchanged, so the right look is the colour map's RGB with no
transparency at all.

``tree_shadowcaster`` style materials exist only to cast shadows in the game.
They are kept as shadow-ray-only geometry: invisible to the camera and to
bounce light, but still shadowing the scene.
"""

import re

CLEAR_BELOW = 0.1       # alpha under this reads as fully transparent
BLENDED_BELOW = 0.9     # alpha between CLEAR_BELOW and this reads as translucent
CLEAR_SHARE = 0.01      # share of clear texels that makes an image a cutout
BLENDED_SHARE = 0.05    # share of translucent texels that makes it a blend

SHADOW_ONLY = re.compile(r"shadow[ _]?caster", re.IGNORECASE)
NO_ALPHA = re.compile(r"no[ _]?alpha|opaque", re.IGNORECASE)
# Weapon and attachment surfaces, whose alpha is a camo mask; sight lenses and
# reticles are the parts of those models that really are see-through.
CAMO_MASK = re.compile(r"_(?:wpn|attach)_", re.IGNORECASE)
SEE_THROUGH_PART = re.compile(r"reticle|_ret[_.]|lens|glass|hologram", re.IGNORECASE)

_measured = {}


def packs_gloss(image_name):
    return image_name.startswith("~~")


def holds_camo_mask(*names):
    """True when any of the names is a weapon surface that keeps a camo mask in alpha."""
    return any(
        name and CAMO_MASK.search(name) and not SEE_THROUGH_PART.search(name) for name in names
    )


def has_transparency(image):
    """True when the image's own alpha channel is a cutout or a blend."""
    key = image.name
    if key not in _measured:
        _measured[key] = _measure(image)
    return _measured[key]


def _measure(image):
    width, height = image.size
    if packs_gloss(image.name) or width == 0 or height == 0:
        return False
    import numpy

    pixels = numpy.empty(width * height * 4, dtype=numpy.float32)
    image.pixels.foreach_get(pixels)
    alpha = pixels[3::4]
    clear = float((alpha < CLEAR_BELOW).mean())
    blended = float(((alpha >= CLEAR_BELOW) & (alpha <= BLENDED_BELOW)).mean())
    return clear >= CLEAR_SHARE or blended >= BLENDED_SHARE


def _colour_texture(shader):
    """The image texture that feeds Base Color, through any mix or math nodes."""
    pending = [shader.inputs["Base Color"]]
    seen = set()
    while pending:
        socket = pending.pop(0)
        for link in socket.links:
            node = link.from_node
            if node.name in seen:
                continue
            seen.add(node.name)
            if node.type == "TEX_IMAGE":
                return node
            pending.extend(node.inputs)
    return None


def _shadow_only(material):
    """Show the surface to shadow rays only; everything else sees through it."""
    tree = material.node_tree
    nodes, links = tree.nodes, tree.links
    output = next((node for node in nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    if output is None or not output.inputs["Surface"].links:
        return False
    surface = output.inputs["Surface"]
    source = surface.links[0].from_socket
    light_path = nodes.new("ShaderNodeLightPath")
    clear = nodes.new("ShaderNodeBsdfTransparent")
    mix = nodes.new("ShaderNodeMixShader")
    links.new(light_path.outputs["Is Shadow Ray"], mix.inputs[0])
    links.new(clear.outputs[0], mix.inputs[1])
    links.new(source, mix.inputs[2])
    links.new(mix.outputs[0], surface)
    material["t6gr_shadow_only"] = True
    return True


def fix_material(material):
    """Wire cutout alpha and hide shadow-only cards; returns what was changed."""
    tree = getattr(material, "node_tree", None)
    if tree is None:
        return []
    shader = next((node for node in tree.nodes if node.type == "BSDF_PRINCIPLED"), None)
    if shader is None or shader.inputs["Alpha"].is_linked:
        return []
    changes = []
    texture = None if NO_ALPHA.search(material.name) else _colour_texture(shader)
    if texture is not None and texture.image is not None and holds_camo_mask(material.name, texture.image.name):
        material["t6gr_camo_mask"] = True
        texture = None
    if texture is not None and texture.image is not None and has_transparency(texture.image):
        tree.links.new(texture.outputs["Alpha"], shader.inputs["Alpha"])
        material["t6gr_cutout_alpha"] = True
        changes.append("alpha")
    if SHADOW_ONLY.search(material.name) and _shadow_only(material):
        changes.append("shadow_only")
    return changes
