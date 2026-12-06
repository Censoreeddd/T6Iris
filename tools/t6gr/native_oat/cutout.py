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

``global_invisible`` is the game's "draw nothing" material (the switched-off half
of a ceiling light, the missing glass of a damaged panel).  Its colour map is a
flat black, so left alone it would draw as black patches; it is made fully clear.

The export has no emission either, so a light fixture's lit face renders as a
flat diffuse disc under the sky (the grey ovals on mp_express's ceiling).  A
lamp's colour map paints that face pure white, so for materials named like a
light the near-white texels are made to glow and everything else is left alone.
"""

import re

CLEAR_BELOW = 0.1       # alpha under this reads as fully transparent
BLENDED_BELOW = 0.9     # alpha between CLEAR_BELOW and this reads as translucent
CLEAR_SHARE = 0.01      # share of clear texels that makes an image a cutout
BLENDED_SHARE = 0.05    # share of translucent texels that makes it a blend

SHADOW_ONLY = re.compile(r"shadow[ _]?caster", re.IGNORECASE)
NO_ALPHA = re.compile(r"no[ _]?alpha|opaque", re.IGNORECASE)
INVISIBLE = re.compile(r"(?:^|/)global_invisible(?:\.\d+)?$", re.IGNORECASE)
# Weapon and attachment surfaces, whose alpha is a camo mask; sight lenses and
# reticles are the parts of those models that really are see-through.
CAMO_MASK = re.compile(r"_(?:wpn|attach)_", re.IGNORECASE)
SEE_THROUGH_PART = re.compile(r"reticle|_ret[_.]|lens|glass|hologram", re.IGNORECASE)

# Light fixtures.  The name picks the material, the picture picks the lit part: a lamp whose map has no near-white
# area gets no glow, and an "unlit" or switched-off variant gets none either.
LIGHT_FIXTURE = re.compile(
    r"(?:^|[_/ ])(?:lights?|lamps?|bulbs?|neon|lantern|lanterns|sconce|chandelier)(?:[_. ]|$)|ceiling_dish",
    re.IGNORECASE,
)
UNLIT_FIXTURE = re.compile(r"unlit|(?:^|[_/ ])(?:off|broken|dead|dark)(?:[_. ]|$)", re.IGNORECASE)
GLOW_FROM = 0.85        # brightness where a texel starts to glow ...
GLOW_TO = 0.98          # ... and where it glows fully
GLOW_SHARE = 0.01       # share of near-white texels that makes a picture a lit face
GLOW_STRENGTH = 6.0     # emission of a fully lit texel; the sky behind the scene is 3.6

# A colour map the dump left out (a few kiosk screens, a "$black" panel) arrives as a Blender image with no pixels,
# which draws magenta.  The game's own flat pictures keep their colour; any other gap becomes a plain dark grey.
BUILT_IN_COLOUR = {"$black": 0.0, "$white": 1.0, "$gray": 0.5, "$grey": 0.5}
MISSING_COLOUR = 0.18

_measured = {}
_glowing = {}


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


def texture_behind(socket):
    """The image texture that feeds a socket, through any mix, math or normal-map nodes."""
    pending = [socket]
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


def _colour_texture(shader):
    """The image texture that feeds Base Color."""
    return texture_behind(shader.inputs["Base Color"])


def _missing_colour(material, shader):
    """Replace a colour map that has no pixels with a plain colour; True when it did."""
    texture = _colour_texture(shader)
    image = texture.image if texture is not None else None
    if image is None or image.source != "FILE" or image.packed_file or (image.size[0] and image.size[1]):
        return False
    level = BUILT_IN_COLOUR.get(image.name.split(".")[0].casefold(), MISSING_COLOUR)
    socket = shader.inputs["Base Color"]
    for link in list(socket.links):
        material.node_tree.links.remove(link)
    socket.default_value = (level, level, level, 1.0)
    material["t6gr_missing_colour"] = True
    return True


def has_glow(image):
    """True when the picture has a near-white area, the lit face of a lamp."""
    key = image.name
    if key not in _glowing:
        _glowing[key] = _measure_glow(image)
    return _glowing[key]


def _measure_glow(image):
    width, height = image.size
    if width == 0 or height == 0:
        return False
    import numpy

    pixels = numpy.empty(width * height * 4, dtype=numpy.float32)
    image.pixels.foreach_get(pixels)
    # The alpha of a combined image is its gloss map, so only the colour channels count.
    return float((pixels.reshape(-1, 4)[:, :3].min(axis=1) >= GLOW_TO).mean()) >= GLOW_SHARE


def _glow(material, shader, texture):
    """Emit the colour map's near-white texels, in their own colour."""
    tree = material.node_tree
    nodes, links = tree.nodes, tree.links
    grey = nodes.new("ShaderNodeRGBToBW")
    ramp = nodes.new("ShaderNodeMapRange")
    ramp.clamp = True
    ramp.inputs["From Min"].default_value = GLOW_FROM
    ramp.inputs["From Max"].default_value = GLOW_TO
    ramp.inputs["To Min"].default_value = 0.0
    ramp.inputs["To Max"].default_value = GLOW_STRENGTH
    links.new(texture.outputs["Color"], grey.inputs["Color"])
    links.new(grey.outputs["Val"], ramp.inputs["Value"])
    links.new(texture.outputs["Color"], shader.inputs["Emission Color"])
    links.new(ramp.outputs["Result"], shader.inputs["Emission Strength"])
    material["t6gr_glow"] = True


def _missing_normal(material):
    """Cut a normal map that has no pixels; True when it did.

    An image the dump does not have draws magenta, and a normal map fed magenta tilts every normal: the part it
    belongs to renders dark or black. Left unconnected the Normal Map node reads its own flat default, so the part
    keeps the surface's normal."""
    tree = material.node_tree
    cut = False
    for node in tree.nodes:
        if node.type != "NORMAL_MAP" or not node.inputs["Color"].is_linked:
            continue
        texture = texture_behind(node.inputs["Color"])
        image = texture.image if texture is not None else None
        if image is None or image.source != "FILE" or image.packed_file or (image.size[0] and image.size[1]):
            continue
        for link in list(node.inputs["Color"].links):
            tree.links.remove(link)
        cut = True
    if cut:
        material["t6gr_missing_normal"] = True
    return cut


def directx_normals(material):
    """Turn the green channel of every normal map over; returns how many maps it did.

    The game's normal maps are DirectX style (green points down the picture) and Blender reads OpenGL style, so an
    unchanged map lights every bump the wrong way round. This is the convention C2M and the SEModel importer here use.
    A map that is already behind the flip is left alone."""
    from native_oat.bo2_material import NORMAL_GROUP, normal_group

    tree = material.node_tree
    changed = 0
    for node in list(tree.nodes):
        if node.type != "NORMAL_MAP" or not node.inputs["Color"].is_linked:
            continue
        link = node.inputs["Color"].links[0]
        source = link.from_node
        if source.type == "GROUP" and source.node_tree is not None and source.node_tree.name.startswith(NORMAL_GROUP):
            continue
        flip = tree.nodes.new("ShaderNodeGroup")
        flip.node_tree = normal_group()
        flip.label = "DirectX to OpenGL normal"
        flip.location = (node.location.x - 220, node.location.y)
        from_socket = link.from_socket
        tree.links.remove(link)
        tree.links.new(from_socket, flip.inputs[0])
        tree.links.new(flip.outputs[0], node.inputs["Color"])
        changed += 1
    if changed:
        material["t6gr_directx_normals"] = True
    return changed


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


def _invisible(material):
    """Draw nothing for this surface, to the camera and to shadow rays alike."""
    tree = material.node_tree
    output = next((node for node in tree.nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    if output is None:
        return False
    clear = tree.nodes.new("ShaderNodeBsdfTransparent")
    tree.links.new(clear.outputs[0], output.inputs["Surface"])
    material["t6gr_invisible"] = True
    return True


def fix_shaded_material(material):
    """What a material built from the game's own shader data still needs from its name: shadow-only cards and lamps.

    The techset says what is a cutout, so no picture is read for that; a lamp's lit face is the one thing only its
    picture shows."""
    tree = getattr(material, "node_tree", None)
    shader = next((node for node in tree.nodes if node.type == "BSDF_PRINCIPLED"), None) if tree else None
    if shader is None:
        return []
    changes = []
    if _missing_normal(material):
        changes.append("missing_normal")
    if SHADOW_ONLY.search(material.name) and _shadow_only(material):
        changes.append("shadow_only")
    if (LIGHT_FIXTURE.search(material.name) and not UNLIT_FIXTURE.search(material.name)
            and not CAMO_MASK.search(material.name) and not shader.inputs["Emission Strength"].is_linked):
        colour = _colour_texture(shader)
        if colour is not None and colour.image is not None and has_glow(colour.image):
            _glow(material, shader, colour)
            changes.append("glow")
    return changes


def fix_material(material):
    """Wire cutout alpha, hide shadow-only and invisible cards; returns what was changed."""
    tree = getattr(material, "node_tree", None)
    if tree is None:
        return []
    shader = next((node for node in tree.nodes if node.type == "BSDF_PRINCIPLED"), None)
    if shader is None:
        return []
    if INVISIBLE.search(material.name) and _invisible(material):
        return ["invisible"]
    changes = []
    if _missing_normal(material):
        changes.append("missing_normal")
    if directx_normals(material):
        changes.append("normal_flip")
    if shader.inputs["Alpha"].is_linked:
        return changes
    if _missing_colour(material, shader):
        changes.append("missing_colour")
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
    if (LIGHT_FIXTURE.search(material.name) and not UNLIT_FIXTURE.search(material.name)
            and not CAMO_MASK.search(material.name) and not shader.inputs["Emission Strength"].is_linked):
        colour = _colour_texture(shader)
        if colour is not None and colour.image is not None and has_glow(colour.image):
            _glow(material, shader, colour)
            changes.append("glow")
    return changes
