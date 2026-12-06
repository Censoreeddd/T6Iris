"""BO2 materials for the exported map, built the way C2M builds them.

C2M reads each material's shader (its techset) and textures from the game and turns them into Blender nodes: a colour
map, a normal map, a specular map whose alpha is the gloss, and, for a surface that blends several materials, the
vertex colour that says how much of each layer shows. The Unlinker this tool already runs can write the same facts
(``materials/<name>.json``: the techset name, each texture's role and picture, the render state), so the map does not
have to guess them from its pictures any more.

This module reads those files and builds one Blender material per distinct stack of layers:

* the first layer is the surface's own material; each further layer is a decal that is mixed in by one channel of the
  surface's vertex colour (green, blue, alpha), through the decal's own UV map (UV1, UV2, UV3), exactly as C2M's
  BlendTextures group does;
* a layer whose techset is a multiply decal darkens what is under it instead of being mixed;
* the colour map's alpha is opacity for a cutout or blended techset, the gloss for an ``x0`` one, and nothing else;
* an alpha-tested material is cut at the game's threshold, so its edges are as hard as in the game and cost Cycles
  no stochastic transparency.

A material the Unlinker did not write (one a lender zone owns, or a dump made before it wrote them) is built from the
world dump's own entry, which names only the base layer's colour, normal and specular maps.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass, field
from pathlib import Path

import bpy

LAYER_ATTRIBUTE = "t6gr_layers"  # the vertex colour that holds a layered surface's blend weights
NORMAL_GROUP = "T6GR BO2 Normal Map"

_CUTOUT = re.compile(r"(?:^|_)[bt]0c0")
_GLOSS = re.compile(r"(?:^|_)r0c0(?:[a-z]\d)*x0(?:_|$)")
_MULTIPLY = re.compile(r"(?:^|_)m0c0")
_NOT_GLASS = ("broken", "shatter", "decal_glass", "fiberglass")
_GLASS_BLEND = re.compile(r"(?:^|_)b0c0")
_ALPHA_TEST = {"ge128": 0.5, "ge255": 0.99, "gt0": 0.05}


def layers_of(name):
    """The material names a surface's material is made of: 'wpc/a' for a plain one, ['wpc/a', 'wpc/b'] for the
    generated '*12n_8(wpc/a:wpc/b)'."""
    name = name.lstrip(",")
    if name.startswith("*") and "(" in name and name.endswith(")"):
        parts = [part for part in name[name.index("(") + 1:-1].split(":") if part]
        if parts:
            return parts
    return [name]


def short_name(name):
    return name.lstrip(",").replace("\\", "/").rsplit("/", 1)[-1]


def material_files(roots):
    """{name: path} of the material files in the ``materials`` folder of every root.

    The name is the file's path under ``materials`` without its suffix, in lower case with forward slashes, which is the
    material's own name (``wpc/a`` is ``materials/wpc/a.json``). The first root that has a name keeps it."""
    found = {}
    for root in roots:
        folder = Path(root) / "materials"
        if not folder.is_dir():
            continue
        for path in sorted(folder.rglob("*.json")):
            found.setdefault(path.relative_to(folder).with_suffix("").as_posix().casefold(), path)
    return found


def composite_key(name):
    """The material file of a generated, layered material: ``generated/_57n_95`` for ``*57n_95(wpc/a:wpc/b)``. The
    file names the pictures of every layer, so a layer whose own material is in no zone is still known."""
    name = name.lstrip(",")
    if name.startswith("*") and "(" in name and name.endswith(")"):
        return ("generated/_" + name[1:name.index("(")]).casefold()
    return None


_DECAL_TOKEN = re.compile(r"^([a-z])(\d)c(\d)(?:[a-z]\d)*$")


def split_techset(techset):
    """(the base layer's techset, {layer number: that decal's token}) of a layered material's techset.

    ``lit_sm_r0c0n0x0_b1c1s1_m2c2`` is a base layer ``lit_sm_r0c0n0x0``, a blended decal ``b1c1s1`` (colour and
    specular) and a multiply decal ``m2c2``. The number after the letter says which layer the token is about."""
    base, decals = [], {}
    for token in techset.split("_"):
        found = _DECAL_TOKEN.match(token)
        if found and found.group(2) == found.group(3) and int(found.group(2)) > 0:
            decals[int(found.group(2))] = token
        else:
            base.append(token)
    return "_".join(base), decals


@dataclass
class Layer:
    """What one material says about itself."""
    name: str
    techset: str = ""
    color: str = ""
    normal: str = ""
    spec: str = ""
    camera_region: str = ""
    alpha_test: str = "disabled"
    blend: str = ""          # "", "alpha", "add" or "multiply": how the game puts it over what is behind it
    constants: dict = field(default_factory=dict)
    source: str = "dump"     # "json" when the Unlinker wrote the material, "dump" when only the world dump names it


@dataclass
class Look:
    kind: str = "opaque"     # opaque, cutout, blend, multiply, add, unlit, glass, water, invisible
    alpha: str = "none"      # what the colour map's alpha holds: none, opacity, gloss
    cut: float | None = None  # alpha-test threshold, None for smooth alpha


def _main_state(js):
    """The render state the game draws the material with: the one most of its techniques share."""
    states = js.get("stateBits") or []
    entries = [entry for entry in (js.get("stateBitsEntry") or [])[2:] if isinstance(entry, int) and entry >= 0]
    if not states or not entries:
        return {}
    index = max(set(entries), key=entries.count)
    return states[index] if index < len(states) else {}


def _blend_of(state):
    source, target = str(state.get("srcBlendRgb", "")), str(state.get("dstBlendRgb", ""))
    if source == "destcolor" and target == "zero":
        return "multiply"
    if target == "one" and source in ("one", "srcalpha"):
        return "add"
    if source == "srcalpha" and target == "invsrcalpha":
        return "alpha"
    return ""


def layer_from_json(name, js):
    layer = Layer(name=name, techset=str(js.get("techniqueSet") or ""), source="json",
                  camera_region=str(js.get("cameraRegion") or ""))
    roles = {}
    for texture in js.get("textures") or []:
        role = str(texture.get("semantic") or texture.get("name") or "")
        image = str(texture.get("image") or "").lstrip(",")
        if image and not image.startswith("$") and role not in roles:
            roles[role] = image
    layer.color = roles.get("colorMap", "")
    layer.normal = roles.get("normalMap", "")
    layer.spec = roles.get("specularMap", "")
    state = _main_state(js)
    layer.alpha_test = str(state.get("alphaTest") or "disabled")
    layer.blend = _blend_of(state)
    for constant in js.get("constants") or []:
        if constant.get("name") and isinstance(constant.get("literal"), list):
            layer.constants[constant["name"]] = constant["literal"]
    return layer


def layer_from_dump(name, row):
    return Layer(name=name,
                 color=str(row.get("colorMap") or "").lstrip(","),
                 normal=str(row.get("normalMap") or "").lstrip(","),
                 spec=str(row.get("specularMap") or "").lstrip(","))


def layers_from_composite(names, js):
    """The layers of a layered material, from the one generated file that holds them all.

    Its textures are named after the layer they belong to (``colorMap``, ``colorMap1``, ``normalMap1``,
    ``specularMap2``...; the first layer has no number) and its techset says how each decal is put on."""
    base_techset, decals = split_techset(str(js.get("techniqueSet") or ""))
    pictures = {}
    for texture in js.get("textures") or []:
        image = str(texture.get("image") or "").lstrip(",")
        if image and not image.startswith("$"):
            pictures.setdefault(str(texture.get("name") or ""), image)
    state = _main_state(js)
    constants = {}
    for constant in js.get("constants") or []:
        if constant.get("name") and isinstance(constant.get("literal"), list):
            constants[constant["name"]] = constant["literal"]
    layers = []
    for number, name in enumerate(names):
        suffix = "" if number == 0 else str(number)
        layer = Layer(name=name, source="json", color=pictures.get("colorMap" + suffix, ""),
                      normal=pictures.get("normalMap" + suffix, ""), spec=pictures.get("specularMap" + suffix, ""))
        if number == 0:
            layer.techset = base_techset
            layer.camera_region = str(js.get("cameraRegion") or "")
            layer.alpha_test = str(state.get("alphaTest") or "disabled")
            layer.blend = _blend_of(state)
            layer.constants = constants
        else:
            token = decals.get(number, "")
            # The decal's own letters with the layer number set to 0 are what a single material's techset says.
            layer.techset = re.sub(r"(?<=[a-z])\d", "0", token)
            if token.startswith("m"):
                layer.blend = "multiply"
            elif token or layer.color.startswith("~-g"):
                layer.blend = "alpha"
            if token.startswith("t"):
                layer.alpha_test = "ge128"  # a tested decal is cut at the game's usual threshold
        layers.append(layer)
    return layers


def look_of(layer):
    """What kind of surface the material is, from its techset first (C2M's rules) and its render state second."""
    technique = layer.techset.casefold()
    name = short_name(layer.name).casefold()
    if re.search(r"(?:^|_)global_invisible", name):
        return Look("invisible")
    if layer.source == "dump":
        # Only the pictures are known. A combined picture keeps the gloss in its alpha.
        return Look("opaque", "gloss" if layer.color.startswith("~~") else "none")
    if technique == "multiply" or _MULTIPLY.search(technique) or "multiply" in technique or layer.blend == "multiply":
        return Look("multiply")
    if "cod7water" in technique or name.startswith("water_pool"):
        return Look("water")
    if "unlit" in technique or layer.camera_region in ("emissive", "emissiveOpaque", "emissiveFx"):
        smooth = "blend" in technique or layer.blend == "alpha"
        return Look("unlit", "opacity" if smooth else "none")
    glassy = "glass" in name + " " + technique and not any(token in name for token in _NOT_GLASS)
    if glassy and (_GLASS_BLEND.search(technique) or "glass" in technique):
        return Look("glass")
    cut = _ALPHA_TEST.get(layer.alpha_test)
    if _CUTOUT.search(technique) or "treecanopy" in technique or cut is not None:
        return Look("cutout" if cut is not None else "blend", "opacity", cut)
    if layer.blend == "alpha" or layer.camera_region in ("litTrans", "emissiveTrans"):
        return Look("blend", "opacity")
    if _GLOSS.search(technique):
        return Look("opaque", "gloss")
    if layer.color.startswith("~~"):
        return Look("opaque", "gloss")
    return Look("opaque")


class Images:
    """The pictures of one extracted map, found by file name, each loaded once per way it is read."""

    def __init__(self, roots):
        self.index = {}
        for root in roots:
            root = Path(root)
            folder = root / "images" if (root / "images").is_dir() else root
            for path in sorted(folder.rglob("*.dds")):
                self.index.setdefault(path.stem.casefold(), path)
        self.loaded = {}
        self.missing = set()

    def has(self, name):
        return bool(name) and Path(name.lstrip(",")).name.casefold() in self.index

    def get(self, name, colour):
        """The Blender image of picture `name`, as colour (sRGB) or as data, or None when the dump has no such file."""
        if not name:
            return None
        key = (name.casefold(), colour)
        if key in self.loaded:
            return self.loaded[key]
        path = self.index.get(Path(name.lstrip(",")).name.casefold())
        if path is None:
            self.missing.add(name)
            self.loaded[key] = None
            return None
        image = bpy.data.images.load(str(path), check_existing=False)
        if not colour:
            image.name = image.name + " (data)"
        image.colorspace_settings.name = "sRGB" if colour else "Non-Color"
        image.alpha_mode = "CHANNEL_PACKED"
        if image.packed_file is None:
            image.pack()
        self.loaded[key] = image
        return image


class Book:
    """The map's materials: the Unlinker's files where it wrote them, the world dump's entries where it did not."""

    def __init__(self, material_roots, image_roots, dump_rows):
        self.material_roots = [Path(root) for root in material_roots]
        self.rows = {str(row.get("name", "")).lstrip(",").casefold(): row for row in dump_rows}
        self.images = Images(image_roots)
        self._files = None
        self.layers = {}
        self.built = {}
        self.json_layers = set()
        self.dump_layers = set()
        self.unknown_layers = set()

    def _file_index(self):
        if self._files is None:
            self._files = material_files(self.material_roots)
        return self._files

    def layer(self, name):
        key = name.lstrip(",").casefold()
        if key in self.layers:
            return self.layers[key]
        layer = None
        path = self._file_index().get(key)
        if path is not None:
            try:
                layer = layer_from_json(name.lstrip(","), json.loads(path.read_text(encoding="utf-8-sig")))
                self.json_layers.add(key)
            except (OSError, ValueError):
                layer = None
        if layer is None:
            row = self.rows.get(key)
            if row is not None:
                layer = layer_from_dump(name.lstrip(","), row)
                self.dump_layers.add(key)
            else:
                self.unknown_layers.add(key)
        self.layers[key] = layer
        return layer

    def _json(self, path):
        try:
            return json.loads(path.read_text(encoding="utf-8-sig"))
        except (OSError, ValueError):
            return None

    def stack(self, name, row):
        """The layers of a world material, as far as they are known. A layered material's own generated file names
        every layer's pictures and how each decal is put on; failing that, each layer's material file is read, and
        the world dump's own entry stands in for the first layer, since it names the first layer's pictures."""
        names = layers_of(name)
        key = composite_key(name) if len(names) > 1 else None
        path = self._file_index().get(key) if key else None
        js = self._json(path) if path is not None else None
        if js is not None:
            layers = layers_from_composite(names, js)
            self._heal(layers[0], row)
            self.json_layers.update(layer_name.casefold() for layer_name in names)
            return list(enumerate(layers))
        stack = []
        for position, layer_name in enumerate(names):
            layer = self.layer(layer_name)
            if layer is None and position == 0:
                layer = layer_from_dump(layer_name, row)
                self.dump_layers.add(layer_name.casefold())
            elif layer is not None and position == 0 and layer.source == "json":
                self._heal(layer, row)
            if layer is not None:
                stack.append((position, layer))
        return stack

    def _heal(self, layer, row):
        """A material file can name a picture the extraction does not hold. The world dump names the first layer's
        pictures itself, so one of those that is on disk takes its place and the surface is never left bare. Only a
        picture the file names is replaced (the dump's entry of a layered material can name a decal's specular map,
        so it never adds a map the shader does not use), and a colour map the file leaves out is taken from the dump."""
        for attribute, key in (("color", "colorMap"), ("normal", "normalMap"), ("spec", "specularMap")):
            named = str(row.get(key) or "").lstrip(",")
            current = getattr(layer, attribute)
            if not named or not self.images.has(named):
                continue
            if (current and not self.images.has(current)) or (attribute == "color" and not current):
                setattr(layer, attribute, named)


def normal_group():
    """Flip the green channel of a BO2 normal map: the game's are DirectX style, Blender reads OpenGL style."""
    group = bpy.data.node_groups.get(NORMAL_GROUP)
    if group is not None:
        return group
    group = bpy.data.node_groups.new(NORMAL_GROUP, "ShaderNodeTree")
    group.interface.new_socket(name="Color", in_out="INPUT", socket_type="NodeSocketColor")
    group.interface.new_socket(name="Color", in_out="OUTPUT", socket_type="NodeSocketColor")
    nodes, links = group.nodes, group.links
    source = nodes.new("NodeGroupInput")
    target = nodes.new("NodeGroupOutput")
    split = nodes.new("ShaderNodeSeparateColor")
    flip = nodes.new("ShaderNodeMath")
    flip.operation = "SUBTRACT"
    flip.inputs[0].default_value = 1.0
    join = nodes.new("ShaderNodeCombineColor")
    source.location, split.location, flip.location, join.location, target.location = (
        (-400, 0), (-200, 0), (0, -100), (200, 0), (400, 0))
    links.new(source.outputs[0], split.inputs["Color"])
    links.new(split.outputs["Green"], flip.inputs[1])
    links.new(split.outputs["Red"], join.inputs["Red"])
    links.new(flip.outputs[0], join.inputs["Green"])
    links.new(split.outputs["Blue"], join.inputs["Blue"])
    links.new(join.outputs[0], target.inputs[0])
    return group


class _Maps:
    """The sockets one layer offers: colour, alpha, normal colour, specular and roughness; None for what it lacks."""
    color = alpha = normal = spec = rough = None


def _tex(nodes, links, image, uv, x, y, label):
    node = nodes.new("ShaderNodeTexImage")
    node.image = image
    node.label = label
    node.location = (x, y)
    links.new(uv.outputs["UV"], node.inputs["Vector"])
    return node


def _layer_maps(graph, book, layer, look, uv_name, column, row):
    nodes, links = graph
    maps = _Maps()
    uv = nodes.new("ShaderNodeUVMap")
    uv.uv_map = uv_name
    uv.location = (column - 300, row)
    colour = book.images.get(layer.color, True)
    if colour is not None:
        node = _tex(nodes, links, colour, uv, column, row, layer.name + " colour")
        maps.color = node.outputs["Color"]
        if look.alpha == "opacity":
            maps.alpha = node.outputs["Alpha"]
            if look.cut is not None:
                cut = nodes.new("ShaderNodeMath")
                cut.operation = "GREATER_THAN"
                cut.inputs[1].default_value = look.cut
                cut.location = (column + 300, row)
                links.new(maps.alpha, cut.inputs[0])
                maps.alpha = cut.outputs[0]
        elif look.alpha == "gloss":
            rough = nodes.new("ShaderNodeMath")
            rough.operation = "SUBTRACT"
            rough.inputs[0].default_value = 1.0
            rough.location = (column + 300, row - 60)
            links.new(node.outputs["Alpha"], rough.inputs[1])
            maps.rough = rough.outputs[0]
    normal = book.images.get(layer.normal, False)
    if normal is not None:
        node = _tex(nodes, links, normal, uv, column, row - 280, layer.name + " normal")
        flip = nodes.new("ShaderNodeGroup")
        flip.node_tree = normal_group()
        flip.location = (column + 300, row - 280)
        links.new(node.outputs["Color"], flip.inputs[0])
        maps.normal = flip.outputs[0]
    spec = book.images.get(layer.spec, False)
    if spec is not None:
        node = _tex(nodes, links, spec, uv, column, row - 560, layer.name + " specular")
        maps.spec = node.outputs["Color"]
        if maps.rough is None:
            rough = nodes.new("ShaderNodeMath")
            rough.operation = "SUBTRACT"
            rough.inputs[0].default_value = 1.0
            rough.location = (column + 300, row - 560)
            links.new(node.outputs["Alpha"], rough.inputs[1])
            maps.rough = rough.outputs[0]
    return maps


def _mix(graph, factor, first, second, x, y, blend="MIX", label=""):
    nodes, links = graph
    node = nodes.new("ShaderNodeMixRGB")
    node.blend_type = blend
    node.label = label
    node.location = (x, y)
    if isinstance(factor, (int, float)):
        node.inputs["Fac"].default_value = factor
    else:
        links.new(factor, node.inputs["Fac"])
    for name, value in (("Color1", first), ("Color2", second)):
        if hasattr(value, "node"):
            links.new(value, node.inputs[name])
        else:
            node.inputs[name].default_value = value
    return node.outputs[0]


def _constant_tint(layer, key):
    value = layer.constants.get(key)
    if not value or len(value) < 3:
        return None
    rgb = tuple(float(part) for part in value[:3])
    return None if all(abs(part - 1.0) < 1e-3 for part in rgb) else (*rgb, 1.0)


def build_material(book, name, stack):
    """One Blender material for a stack of (position, Layer); the first layer decides what kind of surface it is."""
    material = bpy.data.materials.new(name)
    material.use_nodes = True
    tree = material.node_tree
    nodes, links = tree.nodes, tree.links
    nodes.clear()
    graph = (nodes, links)
    output = nodes.new("ShaderNodeOutputMaterial")
    output.location = (1400, 0)
    shader = nodes.new("ShaderNodeBsdfPrincipled")
    shader.location = (1100, 0)
    base_layer = stack[0][1]
    base_look = look_of(base_layer)
    material["t6gr_look"] = base_look.kind
    material["t6gr_layers"] = " : ".join(layer.name for _, layer in stack)
    material["t6gr_techset"] = base_layer.techset
    material["t6gr_source"] = "json" if all(layer.source == "json" for _, layer in stack) else "dump"
    if base_look.kind == "invisible":
        clear = nodes.new("ShaderNodeBsdfTransparent")
        clear.location = (1100, -200)
        links.new(clear.outputs[0], output.inputs["Surface"])
        nodes.remove(shader)
        material["t6gr_invisible"] = True
        return material

    weights = None
    if len(stack) > 1:
        weight_node = nodes.new("ShaderNodeVertexColor")
        weight_node.layer_name = LAYER_ATTRIBUTE
        weight_node.location = (-700, 400)
        split = nodes.new("ShaderNodeSeparateColor")
        split.location = (-500, 400)
        links.new(weight_node.outputs["Color"], split.inputs["Color"])
        # Decal 1 shows by green, decal 2 by blue, decal 3 by alpha: the channels C2M reads.
        weights = {1: split.outputs["Green"], 2: split.outputs["Blue"], 3: weight_node.outputs["Alpha"]}

    color = alpha = normal = spec = rough = None
    for position, layer in stack:
        look = look_of(layer)
        maps = _layer_maps(graph, book, layer, look, "UV%d" % min(position, 3), -300, -position * 900)
        if position == 0:
            color, alpha, normal, spec, rough = maps.color, maps.alpha, maps.normal, maps.spec, maps.rough
            tint = _constant_tint(layer, "colorTint")
            if tint is not None and color is not None:
                color = _mix(graph, 1.0, color, tint, 300, 0, "MULTIPLY", "colorTint")
            continue
        if maps.color is None:
            continue
        if look.kind == "multiply":
            if color is not None:
                color = _mix(graph, 1.0, color, maps.color, 500 + position * 150, 200, "MULTIPLY", layer.name)
            continue
        weight = weights.get(min(position, 3)) if weights else None
        if weight is None:
            continue
        # C2M's BlendTextures: the vertex weight, tripled, times the layer's own alpha, clamped.
        scaled = nodes.new("ShaderNodeMath")
        scaled.operation = "MULTIPLY"
        scaled.inputs[1].default_value = 3.0
        scaled.use_clamp = maps.alpha is None
        scaled.location = (300 + position * 150, 400)
        links.new(weight, scaled.inputs[0])
        factor = scaled.outputs[0]
        if maps.alpha is not None:
            times = nodes.new("ShaderNodeMath")
            times.operation = "MULTIPLY"
            times.use_clamp = True
            times.location = (450 + position * 150, 400)
            links.new(factor, times.inputs[0])
            links.new(maps.alpha, times.inputs[1])
            factor = times.outputs[0]
        if color is not None:
            color = _mix(graph, factor, color, maps.color, 600 + position * 150, 0, "MIX", layer.name)
        if maps.normal is not None:
            normal = maps.normal if normal is None else _mix(
                graph, factor, normal, maps.normal, 600 + position * 150, -280, "MIX", layer.name + " normal")
        if maps.spec is not None:
            spec = maps.spec if spec is None else _mix(
                graph, factor, spec, maps.spec, 600 + position * 150, -560, "MIX", layer.name + " specular")
        if maps.rough is not None:
            rough = maps.rough if rough is None else _mix(
                graph, factor, rough, maps.rough, 600 + position * 150, -700, "MIX", layer.name + " gloss")

    kind = base_look.kind
    if color is not None:
        links.new(color, shader.inputs["Base Color"])
    else:
        shader.inputs["Base Color"].default_value = (0.38, 0.38, 0.38, 1.0)
    if rough is not None:
        links.new(rough, shader.inputs["Roughness"])
    else:
        shader.inputs["Roughness"].default_value = 0.8
    if spec is not None:
        links.new(spec, shader.inputs["Specular IOR Level"])
    if normal is not None:
        bump = nodes.new("ShaderNodeNormalMap")
        bump.uv_map = "UV0"
        bump.location = (900, -300)
        links.new(normal, bump.inputs["Color"])
        links.new(bump.outputs["Normal"], shader.inputs["Normal"])
    if alpha is not None:
        links.new(alpha, shader.inputs["Alpha"])
        material["t6gr_cutout_alpha"] = kind == "cutout"
    material["t6gr_alpha_cut"] = base_look.cut if base_look.cut is not None else -1.0
    if kind == "glass" or kind == "water":
        shader.inputs["Transmission Weight"].default_value = 1.0
        shader.inputs["IOR"].default_value = 1.333 if kind == "water" else 1.52
        shader.inputs["Roughness"].default_value = 0.03
        if shader.inputs["Base Color"].is_linked:
            for link in list(shader.inputs["Base Color"].links):
                links.remove(link)
        shader.inputs["Base Color"].default_value = (1.0, 1.0, 1.0, 1.0)
        for link in list(shader.inputs["Alpha"].links):
            links.remove(link)
    elif kind == "unlit":
        source = shader.inputs["Base Color"]
        if source.is_linked:
            links.new(source.links[0].from_socket, shader.inputs["Emission Color"])
        shader.inputs["Emission Strength"].default_value = 1.0
        material["t6gr_unlit"] = True
    if len(stack) == 1 and kind == "multiply":
        # A decal on its own multiplies what is behind it: a Transparent BSDF tinted by the picture does that.
        clear = nodes.new("ShaderNodeBsdfTransparent")
        clear.location = (1100, -250)
        if color is not None:
            links.new(color, clear.inputs["Color"])
        links.new(clear.outputs[0], output.inputs["Surface"])
        nodes.remove(shader)
        material["t6gr_multiply_decal"] = True
        return material
    links.new(shader.outputs["BSDF"], output.inputs["Surface"])
    return material
