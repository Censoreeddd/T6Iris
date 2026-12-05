"""Character skin, eye and mouth materials.

OpenAssetTools writes a character's skin materials with a mask image where the colour map belongs: a head carries
c_usa_dmason_head_m.dds (a white face-and-beard mask), an arm c_gen_arm_rim_mask_c.dds (a white 32x32 square), an eye
c_gen_eye_rim_mask_c.dds, a mouth a black square, and the glass layer over the eye c_gen_eye_color_a.dds. Drawn as
base colour they give a white skull with black patches.

The real colour maps sit in the same zone's images folder as ~-g<name>_c.dds, named after the material or after its
normal map, so they are found by name and swapped in. A part whose colour map is not in the zone gets the one from
another zone when it is a shared one (c_gen_eye_*, c_gen_arm_*, c_gen_insidemouth), and otherwise a plain colour
instead of the mask. The eye's glass layer is made clear, so the iris shows through.
"""

from __future__ import annotations

import re
from pathlib import Path

from native_oat.cutout import texture_behind

COLOUR_IMAGE = "~-g%s_c.dds"
COLOUR_PREFIXES = ("~-g", "~~")     # images that already are colour maps (or colour with gloss in alpha)
SKIN_WORDS = frozenset(("head", "face", "neck", "skin", "arm", "arms", "larm", "rarm", "hand", "hands"))
MOUTH_WORDS = frozenset(("insidemouth", "mouth", "tongue", "teeth"))
# Words a material name may carry after the name of the image it is drawn with.
VARIANT_WORDS = frozenset(("tns", "s", "hero"))
# The name the game's eye colour maps use for a colour the materials spell out.
EYE_COLOUR_ALIAS = {"darkbrown": "drbrown"}

MASK_IMAGE = re.compile(r"(?:^|_)(?:rim_?mask|norim|mask)(?:_|\.)|_m\.dds$|(?:^|_)color_a\.", re.IGNORECASE)
MASK_SUFFIX = re.compile(r"_m$", re.IGNORECASE)
NORMAL_SUFFIX = re.compile(r"(?:_n(?:_com|_str)?|_nml|_normal|_tns_com|_tns_str)$", re.IGNORECASE)
COPY_SUFFIX = re.compile(r"\.\d{3}$")

# Linear colours for a part whose colour map is nowhere to be found.
PLAIN_COLOUR = {
    "skin": (0.45, 0.24, 0.16, 1.0),
    "eye": (0.80, 0.78, 0.74, 1.0),
    "mouth": (0.12, 0.03, 0.03, 1.0),
}


CHARACTER_MODEL = re.compile(r"^c_[a-z]{2,4}_", re.IGNORECASE)


def is_character(model_name):
    """True for the game's character models: c_usa_..., c_mul_..., c_chn_..."""
    return CHARACTER_MODEL.match(model_name) is not None


def _words(material_name):
    name = COPY_SUFFIX.sub("", material_name).rsplit("/", 1)[-1]
    if name.startswith("mtl_"):
        name = name[4:]
    return name, name.split("_")


def _kind(words):
    bare = {word.rstrip("0123456789") for word in words}
    if "cornea" in bare:
        return "cornea"
    if "eye" in bare:
        return "eye"
    if bare & MOUTH_WORDS:
        return "mouth"
    if bare & SKIN_WORDS:
        return "skin"
    return None


def _image_stem(image):
    """The image's file name without its extension, copy suffix and role suffix."""
    name = COPY_SUFFIX.sub("", image.name)
    return name[:-4] if name.lower().endswith(".dds") else name


def _candidate_stems(name, words, kind, normal, base):
    stems = []

    def add(stem):
        if stem and stem not in stems:
            stems.append(stem)
            if not stem.startswith("c_"):
                stems.append("c_" + stem)

    parts = list(words)
    if kind == "eye":
        # mtl_gen_eye_iris_blue is drawn with c_gen_eye_blue.
        parts = [EYE_COLOUR_ALIAS.get(word, word) for word in parts if word != "iris"]
    add("_".join(parts))
    if normal is not None:
        add(NORMAL_SUFFIX.sub("", _image_stem(normal)))
    if base is not None and MASK_SUFFIX.search(_image_stem(base)):
        add(MASK_SUFFIX.sub("", _image_stem(base)))
    while len(parts) > 3 and parts[-1] in VARIANT_WORDS:
        parts.pop()
        add("_".join(parts))
    return stems


def find_colour_map(stems, folders):
    """The first ~-g<stem>_c.dds found, trying every stem in the first folder before the next folder."""
    for folder in folders:
        for stem in stems:
            path = Path(folder, COLOUR_IMAGE % stem)
            if path.is_file():
                return path
    return None


def _clear(material, shader, texture):
    if texture is not None:
        for link in list(shader.inputs["Base Color"].links):
            material.node_tree.links.remove(link)
    shader.inputs["Base Color"].default_value = (1.0, 1.0, 1.0, 1.0)
    shader.inputs["Alpha"].default_value = 0.0
    material["t6gr_clear_glass"] = True


def _set_plain(material, shader, kind, texture):
    if texture is not None:
        for link in list(shader.inputs["Base Color"].links):
            material.node_tree.links.remove(link)
    shader.inputs["Base Color"].default_value = PLAIN_COLOUR[kind]
    material["t6gr_plain_colour"] = kind


def _set_image(material, shader, texture, path):
    import bpy

    image = bpy.data.images.load(str(path), check_existing=True)
    if not image.packed_file:
        image.pack()
    if texture is None:
        nodes, links = material.node_tree.nodes, material.node_tree.links
        texture = nodes.new("ShaderNodeTexImage")
        texture.location = (shader.location[0] - 400, shader.location[1])
        links.new(texture.outputs["Color"], shader.inputs["Base Color"])
    texture.image = image
    material["t6gr_colour_map"] = path.name


def fix_material(material, folders):
    """Give a character skin, eye or mouth material its colour map; returns what was done."""
    tree = getattr(material, "node_tree", None)
    shader = None if tree is None else next((node for node in tree.nodes if node.type == "BSDF_PRINCIPLED"), None)
    if shader is None or shader.inputs["Alpha"].is_linked:
        return []
    name, words = _words(material.name)
    kind = _kind(words)
    texture = texture_behind(shader.inputs["Base Color"])
    base = texture.image if texture is not None else None
    if kind == "cornea":
        _clear(material, shader, texture)
        return ["clear"]
    base_file = _image_stem(base) + ".dds" if base is not None else ""
    if base_file.startswith(COLOUR_PREFIXES):
        return []
    if base is not None and kind is None and not MASK_IMAGE.search(base_file):
        return []                       # an ordinary texture on something that is not a character part
    if base is None and kind is None:
        return []
    normal_texture = texture_behind(shader.inputs["Normal"])
    normal = normal_texture.image if normal_texture is not None else None
    path = find_colour_map(_candidate_stems(name, words, kind, normal, base), folders)
    if path is not None:
        _set_image(material, shader, texture, path)
        return ["colour_map"]
    if kind is not None:
        _set_plain(material, shader, kind, texture)
        return ["plain_colour"]
    return []


def fix_materials(materials, folders):
    """Fix every material; prints one line saying what was done."""
    folders = [folder for folder in folders if folder is not None and Path(folder).is_dir()]
    done = {}
    for material in materials:
        for change in fix_material(material, folders):
            done.setdefault(change, []).append(COPY_SUFFIX.sub("", material.name).rsplit("/", 1)[-1])
    if done:
        print("T6GR skin: " + "; ".join("%s: %s" % (change, ", ".join(names)) for change, names in sorted(done.items())))
    return done
