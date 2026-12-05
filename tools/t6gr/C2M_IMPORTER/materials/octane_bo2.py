"""Native Octane material builder for Call of Duty C2M imports."""

import os
import json
import re
import math

import bpy
from .node_layout import organize_nodes
from . import octane_controls
from . import bo2_surface
from . import bo2_decals
from . import bo2_water
from .source_semantics import is_glass, is_multiply, texture_role, is_unlit, emission_strength, emission_profile, is_single_layer_screen, is_layered_screen, source_vector
from .material_utils import begin_import, get_resolver, source_signature, record, measure, uv_name


def is_available():
    try:
        return bpy.types.Node.bl_rna_get_subclass("OctaneUniversalMaterial") is not None
    except (AttributeError, TypeError):
        return hasattr(bpy.types, "OctaneUniversalMaterial")


def _find_image(images_path, texture_name):
    return get_resolver(images_path).resolve(texture_name) if texture_name else None


def _image_node(nodes, path, node_type, label, y, color_space=None, projection=None, transform=None):
    node = nodes.new(node_type)
    node.label = label
    node.location = (-700, y)
    octane_controls.assign_image(node, bpy.data.images.load(path, check_existing=True))
    node.a_filename = path
    node.a_reload = True
    if color_space and "Color space" in node.inputs:
        # Octane's built-in selectors include a leading space. Plain names
        # are looked up as OCIO entries and can resolve to an empty transform.
        node.inputs["Color space"].ocio_color_space_name = {
            'sRGB': ' sRGB', 'Linear sRGB': ' Non-Color data',
            'COLOR': ' sRGB', 'DATA': ' Non-Color data',
        }[color_space]
    if hasattr(node, 'a_initial_color_space_selected'):
        node.a_initial_color_space_selected = True
    if projection is not None:
        node.id_data.links.new(projection.outputs[0], node.inputs['Projection'])
    if transform is not None:
        octane_controls.image_transform(node.id_data, node, transform)
    return node


def repair_material_color_spaces(material):
    changed = 0
    if not material.node_tree:
        return changed
    for node in material.node_tree.nodes:
        if node.bl_idname in ('OctaneRGBImage', 'OctaneAlphaImage') and node.image is None and node.a_filename:
            path = bpy.path.abspath(node.a_filename)
            if os.path.isfile(path):
                node.image = bpy.data.images.load(path, check_existing=True)
                changed += 1
        socket = node.inputs.get('Color space')
        if socket is None or not hasattr(socket, 'ocio_color_space_name'):
            continue
        if hasattr(node, 'a_initial_color_space_selected'):
            node.a_initial_color_space_selected = True
        replacement = {'sRGB': ' sRGB', 'Linear sRGB': ' Non-Color data'}.get(socket.ocio_color_space_name)
        if replacement:
            socket.ocio_color_space_name = replacement
            changed += 1
    return changed


def repair_imported_color_spaces():
    return sum(repair_material_color_spaces(material) for material in bpy.data.materials
               if material.get('c2m_octane_material') or material.get('semodel_octane_material'))


def _constant(nodes, value, label):
    node = nodes.new('OctaneGreyscaleColor' if isinstance(value, (float, int)) else 'OctaneRGBColor')
    node.a_value = value
    node.label = label
    return node.outputs[0]


def _input_texture(nodes, socket, fallback, label):
    if socket.is_linked:
        return socket.links[0].from_socket
    value = getattr(socket, 'default_value', fallback)
    if not isinstance(value, (float, int)):
        try:
            value = tuple(value)[:3]
        except TypeError:
            value = fallback
    return _constant(nodes, value, label)


def _enum(socket, value):
    # Octane removes menu-group prefixes from enum identifiers at registration.
    for candidate in (value, 'Functions|' + value):
        try:
            socket.default_value = candidate
            return
        except (TypeError, ValueError):
            continue
    raise ValueError('Octane socket %s does not support %s' % (socket.name, value))


def _inverse(nodes, links, source, label):
    node = nodes.new('OctaneUnaryMathOperation')
    node.label = label
    _enum(node.inputs['Operation'], 'Invert [1-x]')
    links.new(source, node.inputs['Argument'])
    return node.outputs[0]


def _multiply(nodes, links, first, second=None, scale=1.0, label='Multiply'):
    node = nodes.new('OctaneMultiplyTexture')
    node.label = label
    links.new(first, node.inputs['Texture 1'])
    if second is not None:
        links.new(second, node.inputs['Texture 2'])
    else:
        node.inputs['Texture 2'].default_value = scale
    return node.outputs[0]


def _mix(nodes, links, first, second, amount, label):
    node = nodes.new('OctaneMixTexture')
    node.label = label
    links.new(first, node.inputs['First texture'])
    links.new(second, node.inputs['Second texture'])
    links.new(amount, node.inputs['Amount'])
    return node.outputs[0]



def _normal_math(nodes, links, operation, first, second, label):
    """Native signed vector arithmetic; never clamp or gamma-correct normals."""
    node = nodes.new('OctaneBinaryMathOperation')
    node.a_texture_value_type_enum = 'vector3'
    node.label = label
    _enum(node.inputs['Operation'], operation)
    for socket, value in ((node.inputs['Argument A'], first), (node.inputs['Argument B'], second)):
        if not hasattr(value, 'node'):
            value = _constant(nodes, value, label + ' constant')
        links.new(value, socket)
    return node.outputs[0]


def _rnm_normal(nodes, links, base, detail):
    """Reoriented Normal Mapping in tangent space, with a flat-input identity.

    t = 2*base + (-1,-1,0)
    u = 2*detail * (-1,-1,1) + (1,1,-1)
    r = normalize(t * dot(t,u) / t.z - u)
    Return encoded [0,1] tangent RGB, preserving both maps' handedness.
    """
    t = _normal_math(nodes, links, 'Multiply', base, (2.,2.,2.), 'RNM base decode scale')
    t = _normal_math(nodes, links, 'Subtract', t, (1.,1.,0.), 'RNM base tangent frame')
    sign = _normal_math(nodes, links, 'Subtract', (0.,0.,2.), (2.,2.,0.), 'RNM detail axis signs')
    offset = _normal_math(nodes, links, 'Subtract', (1.,1.,0.), (0.,0.,1.), 'RNM detail decode offset')
    u = _normal_math(nodes, links, 'Multiply', detail, sign, 'RNM detail decode scale')
    u = _normal_math(nodes, links, 'Add', u, offset, 'RNM detail tangent vector')
    dot = _normal_math(nodes, links, 'Dot product', t, u, 'RNM tangent dot product')
    z = nodes.new('OctaneChannelPicker')
    z.label = 'RNM base Z'
    z.inputs['Channel'].default_value = '3'
    links.new(t, z.inputs['Input'])
    factor = _normal_math(nodes, links, 'Divide', dot, z.outputs[0], 'RNM reorientation factor')
    r = _normal_math(nodes, links, 'Multiply', t, factor, 'RNM reorient detail')
    r = _normal_math(nodes, links, 'Subtract', r, u, 'RNM combined tangent normal')
    normal = nodes.new('OctaneUnaryMathOperation')
    normal.label = 'RNM unit tangent normal'
    _enum(normal.inputs['Operation'], 'Normalize')
    links.new(r, normal.inputs['Argument'])
    encoded = _normal_math(nodes, links, 'Add', normal.outputs[0], (1.,1.,1.), 'RNM encode offset')
    return _normal_math(nodes, links, 'Multiply', encoded, (.5,.5,.5), 'RNM encoded detail normal')


def _is_glass(material):
    return is_glass(material)


def _profile(material, options):
    override = options.get('material_overrides', {}).get(material.Name, {})
    if isinstance(override, str):
        override = {'profile': override}
    if override.get('profile'):
        return override['profile'], override
    name, techset = material.Name.casefold(), material.TechSet.casefold()
    if _is_glass(material):
        return 'glass', override
    if 'caustic' in techset:
        return 'unsupported_caustics', override
    if not material.Textures and 'transparent' in techset:
        return 'transparent', override
    if ('cod7water' in techset or name.startswith('water_pool') or
            name.startswith('water_surface') or name.endswith('_water_surface')):
        return 'water_surface', override
    if 'puddle' in name:
        return 'wet_decal', override
    return 'opaque', override


class _Issues:
    def __init__(self, diagnostics):
        self.diagnostics = diagnostics
        self.items = []

    def emit(self, category, message, **context):
        item = dict(category=category, message=message, **context)
        self.items.append(item)
        record(self.diagnostics, category, message, **context)


def _screen_layers(nodes, links, material, resolver, projection, y, issues):
    """Editable static alpha composite for BO2's three-layer screen artwork.

    This restores the exported artwork, not the proprietary animated shader.
    Layer 1 is the foreground, Layer 3 the backing artwork. Source texture alpha
    remains linear and controls composition, not the physical screen's opacity.
    """
    textures = {t.TexType.casefold(): t for t in material.Textures}
    result = _constant(nodes, (0.0, 0.0, 0.0), 'Screen backing')
    handled = set()
    for index in (3, 2, 1):
        texture = textures.get('layer%dmap' % index)
        if texture is None:
            continue
        path = resolver.resolve(texture.Name)
        if path is None:
            issues.emit('missing_texture', 'Screen layer texture was not found.', material=material.Name,
                        texture=texture.Name, texture_type=texture.TexType, severity='ERROR')
            continue
        prefix = 'Layer%d' % index
        scale = source_vector(material, prefix+'Scale', 2) or (1.0, 1.0)
        origin = source_vector(material, prefix+'Origin', 2) or (0.0, 0.0)
        offset = source_vector(material, prefix+'Offset', 2) or (0.0, 0.0)
        transform = octane_controls.uv_transform(nodes, prefix + ' static artwork')
        # Octane's transform moves the texture; BO2's values transform UVs.
        # Invert the axis-aligned source mapping around its exported origin.
        if all(abs(value) > 1e-8 for value in scale):
            transform.inputs['Scale'].default_value = tuple(1/value for value in scale)
            transform.inputs['Translation'].default_value = tuple(
                -(origin[i]*(1-scale[i])+offset[i])/scale[i] for i in range(2))
            handled.update(prefix+key for key in ('Scale', 'Origin', 'Offset'))
        rgb = _image_node(nodes, path, 'OctaneRGBImage', prefix+' | source color', y,
                          color_space='COLOR', projection=projection, transform=transform)
        alpha = _image_node(nodes, path, 'OctaneAlphaImage', prefix+' | source opacity', y-170,
                            color_space='DATA', projection=projection, transform=transform)
        if index in (1, 2):
            # Foreground labels must disappear outside their artwork bounds.
            # Wrapping would repeat buttons/text across the entire display.
            for axis in ('U', 'V'):
                alpha.inputs['Border mode (%s)' % axis].default_value = 'Black color'
        amount = (source_vector(material, prefix+'Alpha', 1) or (1.0,))[0]
        weight = _multiply(nodes, links, alpha.outputs[0], scale=max(0.0,min(1.0,amount)), label=prefix+' opacity')
        result = _mix(nodes, links, result, rgb.outputs[0], weight, prefix+' over background')
        handled.add(prefix+'Alpha')
        y -= 400
    issues.emit('material_approximation',
                'Screen artwork restored as editable static layers. Animated bobble, scrolling, rotation and view-dependent depth are not reconstructed.',
                material=material.Name, techset=material.TechSet, severity='WARNING')
    return result, handled


def _add_cod_material(nodes, links, cod_material, images_path, flip_normal_y, y_offset,
                      options=None, issues=None, profiler=None, uv_index=1):
    options = options or {}
    issues = issues or _Issues(None)
    resolver = options.get('resolver') or get_resolver(images_path)
    profile, override = _profile(cod_material, options)
    settings = dict(options, **override)
    shader = nodes.new('OctaneUniversalMaterial')
    shader.label = cod_material.Name
    shader.location = (-80, y_offset)
    shader.inputs['Roughness'].default_value = 0.5
    shader.inputs['Metallic'].default_value = 0.0
    if profile=='water_surface' and bo2_water.matches(cod_material) and not override.get('profile'):
        return bo2_water.build(nodes,links,shader,cod_material,resolver,settings,issues,flip_normal_y)
    color_target = 'Albedo'
    if profile in ('glass', 'water_surface'):
        color_target = 'Transmission'
        shader.inputs['Albedo'].default_value = (0.0, 0.0, 0.0)
        ior = settings.get('water_ior', 1.333) if profile == 'water_surface' else settings.get('glass_ior', 1.52)
        shader.inputs['Dielectric IOR'].default_value = ior
        shader.inputs['Roughness'].default_value = settings.get('water_roughness', 0.03) if profile == 'water_surface' else settings.get('glass_roughness', 0.03)
        mode = settings.get('glass_mode', 'AUTO')
        shader.inputs['Transmission type'].default_value = 'Specular' if profile == 'water_surface' or mode == 'SOLID' else 'Thin wall'
        links.new(_constant(nodes, (1.0, 1.0, 1.0), 'Editable clear transmission'), shader.inputs['Transmission'])
        if profile == 'glass' and mode == 'AUTO':
            issues.emit('material_approximation', 'Glass uses editable thin-window defaults; source does not specify a measured solid volume.', material=cod_material.Name, techset=cod_material.TechSet, severity='INFO')
        if profile == 'water_surface':
            issues.emit('material_approximation', 'Water is an editable refractive surface without a volume medium or invented wave texture.', material=cod_material.Name, techset=cod_material.TechSet, severity='WARNING')
        density = float(settings.get('glass_absorption_density', 0.0))
        if profile == 'glass' and mode == 'SOLID' and settings.get('geometry_closed') is True and density > 0:
            medium = nodes.new('OctaneAbsorption')
            medium.label = 'User-requested solid-glass absorption'
            medium.inputs['Density'].default_value = density
            medium.inputs['Absorption'].default_value = tuple(settings.get('glass_absorption_color', (0.98, 0.98, 0.98)))
            links.new(medium.outputs[0], shader.inputs['Medium'])
        elif density > 0:
            issues.emit('unsupported_volume', 'Absorption was not applied because a closed solid volume was not verified.', material=cod_material.Name, severity='WARNING')
    elif profile in ('transparent', 'unsupported_caustics'):
        shader.inputs['Opacity'].default_value = 0.0
        if profile == 'unsupported_caustics':
            issues.emit('unsupported_feature', 'Animated projected caustics are not reconstructed; the effect surface is explicitly transparent, not replaced by an opaque white material.', material=cod_material.Name, techset=cod_material.TechSet, severity='WARNING')
        else:
            issues.emit('material_approximation', 'Textureless source transparent techset is represented by zero opacity.', material=cod_material.Name, techset=cod_material.TechSet, severity='INFO')
    elif 'water' in cod_material.TechSet.casefold():
        issues.emit('unsupported_feature', 'Special water-wall animation is not reconstructed; the available base texture is retained.', material=cod_material.Name, techset=cod_material.TechSet, severity='WARNING')

    projection = nodes.new('OctaneMeshUVProjection')
    projection.label = 'Source UV layer %d: %s' % (uv_index, cod_material.Name)
    projection.inputs['UV set'].default_value = uv_index
    projection['c2m_source_uv_name'] = uv_name(cod_material.Name)
    projection.location = (-1100, y_offset)
    transform = octane_controls.uv_transform(nodes, cod_material.Name)
    y = y_offset + 200
    alpha = None
    color = None
    declared_color = False
    missing_color = False
    layered_screen = is_layered_screen(cod_material)
    screen_handled = set()
    source_handled = set()
    detail_normal = None
    if layered_screen:
        color, screen_handled = _screen_layers(nodes, links, cod_material, resolver, projection, y, issues)
        declared_color = True
        links.new(color, shader.inputs[color_target])
    for texture in cod_material.Textures:
        if layered_screen and texture.TexType.casefold() in ('layer1map', 'layer2map', 'layer3map'):
            continue
        kind = texture_role(cod_material,texture).casefold()
        if '$black' in texture.Name.casefold() or 'identitynormal' in texture.Name.casefold():
            continue
        declared_color |= kind in ('colormap', 'coloropacity', 'colorgloss')
        with measure(profiler, 'texture_lookup'):
            path = resolver.resolve(texture.Name)
        if path is None:
            missing_color |= kind in ('colormap', 'coloropacity', 'colorgloss')
            issues.emit('missing_texture', 'Declared source texture file was not found.', material=cod_material.Name, texture=texture.Name, texture_type=texture.TexType, expected_directory=resolver.directory, severity='ERROR')
            continue
        texture_transform = transform
        normal_detail = kind == 'detailmap' and bool(re.search(r'(?:^|_)[a-z0-9]*d0[a-z0-9]*(?:_|$)', cod_material.TechSet.casefold()))
        if normal_detail:
            scale = source_vector(cod_material, 'detailScale', 2)
            if scale is None or any(not math.isfinite(v) or abs(v) <= 1e-8 for v in scale):
                issues.emit('unsupported_setting', 'Normal detail requires a finite nonzero source detailScale.', material=cod_material.Name, setting='detailScale', severity='WARNING')
                normal_detail = False
            else:
                texture_transform = octane_controls.uv_transform(nodes, cod_material.Name + ' | source normal detail')
                texture_transform.inputs['Scale'].default_value = tuple(1./v for v in scale)
                texture_transform['c2m_source_detail_scale'] = scale
                source_handled.add('detailScale')
        node_type = 'OctaneRGBImage'
        image = _image_node(nodes, path, node_type, texture.TexType + ': ' + os.path.basename(path), y,
                            color_space='COLOR' if kind in ('colormap', 'coloropacity', 'colorgloss', 'colordetailmap') else 'DATA', projection=projection, transform=texture_transform)
        y -= 170
        if kind in ('colormap', 'coloropacity', 'colorgloss'):
            color = octane_controls.color_adjust(nodes, links, image.outputs[0], cod_material.Name)
            links.new(color, shader.inputs[color_target])
            if kind == 'coloropacity':
                opacity_image = _image_node(nodes, path, 'OctaneAlphaImage', 'Raw source opacity alpha', y, color_space='DATA', projection=projection, transform=transform)
                y -= 170
                alpha = opacity_image.outputs[0]
                links.new(alpha, shader.inputs['Opacity'])
            elif kind == 'colorgloss':
                gloss = _image_node(nodes, path, 'OctaneAlphaImage', 'Raw source gloss alpha', y, color_space='DATA', projection=projection, transform=transform)
                y -= 170
                links.new(_inverse(nodes, links, gloss.outputs[0], 'Scalar roughness = 1 - gloss'), shader.inputs['Roughness'])
        elif kind == 'normalmap':
            normal = image.outputs[0]
            if flip_normal_y:
                inverter = nodes.new('OctaneChannelInverter')
                inverter.label = 'DirectX normal: invert green once'
                inverter.inputs['Invert green channel'].default_value = True
                links.new(normal, inverter.inputs['Input'])
                normal = inverter.outputs[0]
            links.new(normal, shader.inputs['Normal'])
        elif normal_detail:
            detail_normal = image.outputs[0]
            if flip_normal_y:
                inverter = nodes.new('OctaneChannelInverter')
                inverter.label = 'DirectX detail normal: invert green once'
                inverter.inputs['Invert green channel'].default_value = True
                links.new(detail_normal, inverter.inputs['Input'])
                detail_normal = inverter.outputs[0]
        elif kind.startswith('spec'):
            specular = image.outputs[0]
            if kind == 'specgloss':
                picker = nodes.new('OctaneChannelPicker')
                picker.inputs['Channel'].default_value = '2'
                links.new(specular, picker.inputs['Input'])
                specular = picker.outputs[0]
            links.new(specular, shader.inputs['Specular'])
            gloss = _image_node(nodes, path, 'OctaneAlphaImage', 'Raw source specular alpha gloss', y, color_space='DATA', projection=projection, transform=transform)
            y -= 170
            links.new(_inverse(nodes, links, gloss.outputs[0], 'Scalar roughness = 1 - source gloss'), shader.inputs['Roughness'])
        else:
            image.hide = True
            issues.emit('unsupported_feature', 'Source texture is retained as an unconnected data node; its shader operation is not inferred.', material=cod_material.Name, texture=texture.Name, texture_type=texture.TexType, severity='WARNING')

    if detail_normal is not None:
        base_normal = _input_texture(nodes, shader.inputs['Normal'], (.5,.5,1.), 'Flat source tangent normal')
        links.new(_rnm_normal(nodes, links, base_normal, detail_normal), shader.inputs['Normal'])

    for channel, control in (('Roughness', octane_controls.roughness_adjust),
                             ('Normal', octane_controls.normal_strength)):
        socket = shader.inputs[channel]
        if socket.is_linked:
            adjusted = control(nodes, links, socket.links[0].from_socket, cod_material.Name)
            links.new(adjusted, socket)

    if missing_color and color is None:
        shader.inputs['Albedo'].default_value = (1.0, 0.0, 1.0)
        issues.emit('failed_material', 'Source color texture could not be loaded; a labelled magenta error surface identifies the failure.', material=cod_material.Name, severity='ERROR')
    elif not declared_color and profile == 'opaque':
        shader.inputs['Albedo'].default_value = (1.0, 0.0, 1.0)
        issues.emit('unsupported_feature', 'Textureless nontransparent source shader has no supported color input; explicit diagnostic surface used.', material=cod_material.Name, techset=cod_material.TechSet, severity='ERROR')

    # Tint is specified as a source value, not guessed from the material name.
    for key, target in [('colorTint', color_target), ('specColorTint', 'Specular')]:
        if key not in cod_material.Settings:
            continue
        try:
            tint = tuple(float(v) for v in cod_material.Settings[key].split()[:3])
            if len(tint) != 3:
                raise ValueError
            current = _input_texture(nodes, shader.inputs[target], (1.0, 1.0, 1.0), 'Default source color')
            tinted = _multiply(nodes, links, current, _constant(nodes, tint, 'Source ' + key), label='Source color tint')
            links.new(tinted, shader.inputs[target])
        except ValueError:
            issues.emit('unsupported_setting', 'Invalid source color tint was retained in metadata.', material=cod_material.Name, setting=key, value=cod_material.Settings[key], severity='WARNING')
    handled = {'colorTint', 'specColorTint'} | screen_handled | source_handled
    if (is_unlit(cod_material) or layered_screen) and color is not None:
        emission = nodes.new('OctaneTextureEmission')
        category, _, illuminate = emission_profile(cod_material)
        emission.label = 'BO2 ' + category + ' (relative radiance)'
        strength = emission_strength(cod_material)
        handled.add('hdrAmount' if is_single_layer_screen(cod_material) or layered_screen else 'scaleRGB')
        links.new(_input_texture(nodes, shader.inputs[color_target], (1.,1.,1.), 'Source unlit color'), emission.inputs['Texture'])
        emission.inputs['Power'].default_value = strength
        emission.inputs['Surface brightness'].default_value = True
        for visibility in ('Visible on diffuse', 'Visible on scattering volumes'):
            if visibility in emission.inputs:
                emission.inputs[visibility].default_value = illuminate
        links.new(emission.outputs[0], shader.inputs['Emission'])
        issues.emit('material_approximation', 'Game unlit color is represented by editable Octane emission; exported intensity is a relative starting value, not calibrated light output.',material=cod_material.Name,severity='INFO')
    for key, value in cod_material.Settings.items():
        if key not in handled:
            issues.emit('unsupported_setting', 'Source shader setting has no verified conversion.', material=cod_material.Name, setting=key, value=value, severity='WARNING')

    surface_report=bo2_surface.apply(nodes,links,shader,cod_material,projection,settings) if profile=='opaque' else None
    if surface_report:
        shader['c2m_source_surface_report']=json.dumps(surface_report)
    return dict(shader=shader, profile=profile, color_target=color_target, alpha=alpha,
                material=cod_material, projection=projection,surface_report=surface_report)


def _blend_weight(nodes, links, layer_index, alpha, attribute_name):
    if layer_index in (1, 2):
        attribute = nodes.new('OctaneColorVertexAttribute')
        attribute.inputs['Name'].default_value = attribute_name
        picker = nodes.new('OctaneChannelPicker')
        picker.inputs['Channel'].default_value = str(layer_index + 1)
        links.new(attribute.outputs[0], picker.inputs['Input'])
        weight = picker.outputs[0]
    elif layer_index == 3:
        attribute = nodes.new('OctaneGreyscaleVertexAttribute')
        attribute.inputs['Name'].default_value = attribute_name + '_alpha'
        weight = attribute.outputs[0]
    else:
        weight = _constant(nodes, 1.0, 'Unsupported layer weight default')
    weight = _multiply(nodes, links, weight, scale=3.0, label='CoD vertex blend gain (3)')
    if alpha is not None:
        weight = _multiply(nodes, links, weight, alpha, label='CoD vertex weight times source opacity')
    clamp = nodes.new('OctaneClampTexture')
    clamp.label = 'CoD blend weight: clamp(3 * vertex * alpha)'
    links.new(weight, clamp.inputs['Input texture'])
    clamp.inputs['Minimum'].default_value = 0.0
    clamp.inputs['Maximum'].default_value = 1.0
    return clamp.outputs[0]


def create_material(material_names, map_materials, images_path, normal_y='DIRECTX',
                    vertex_color_name='c2m_blend_weights', options=None, diagnostics=None, profiler=None):
    """Build supported source channels without mutating any same-name material."""
    options = dict(options or {})
    options['emission_policy_revision'] = '0.3.3'
    options['native_controls_revision'] = 1
    options['normal_detail_revision'] = 1
    options['standalone_multiply_revision'] = bo2_decals.REVISION
    options['cargo_surface_revision'] = 2
    options['cargo_water_revision'] = 2
    options['cargo_water_driver_scene'] = bpy.context.scene.name_full
    # Layered materials mix Specular but not IOR; do not mix normalized F0
    # tints with a base-only IOR. Preserve their existing specular convention.
    options['cargo_surface_allow_ior'] = len(material_names)==1
    options['layered_screen_revision'] = 2
    options['resolver'] = options.get('resolver') or get_resolver(images_path)
    resolver = options['resolver']
    sources = [map_materials[name] for name in material_names]
    cache_key = source_signature(sources, 'OCTANE', images_path, normal_y, options, vertex_color_name)
    cached = resolver.materials.get(cache_key)
    if cached is not None:
        repair_material_color_spaces(cached)
        for issue in json.loads(cached.get('c2m_issues_json', '[]')):
            record(diagnostics, issue['category'], issue['message'], **{k: v for k, v in issue.items() if k not in ('category', 'message')})
        return cached
    if not is_available():
        raise RuntimeError('Octane Universal Material is unavailable. Enable the Octane add-on first.')
    material = bpy.data.materials.new(name='C2M Octane | ' + '::'.join(material_names))
    material.use_nodes = True
    material.use_backface_culling = False
    nodes, links = material.node_tree.nodes, material.node_tree.links
    nodes.clear()
    issues = _Issues(diagnostics)
    try:
        layers = [_add_cod_material(nodes, links, source, images_path, normal_y == 'DIRECTX', -index * 520,
                                    options, issues, profiler, uv_index=index + 1) for index, source in enumerate(sources)]
        filter_report = None
        if bo2_decals.auto_eligible(sources, options):
            filter_report = bo2_decals.build_filter(nodes, links, layers[0])
            issues.emit('material_approximation', 'Standalone game multiply decal uses a source-textured IOR1 thin spectral filter; physical tint differs from exact framebuffer RGB multiplication. Verified with PT diffuse4/specular6.', material=sources[0].Name, severity='INFO')
        base = layers[0]
        shader = base['shader']
        color_target = base['color_target']
        for index, layer in enumerate(layers[1:], start=1):
            foreground = layer['shader']
            if is_multiply(layer['material']):
                previous = _input_texture(nodes, shader.inputs[color_target], (0.8, 0.8, 0.8), 'Base color')
                color = _input_texture(nodes, foreground.inputs[layer['color_target']], (1.0, 1.0, 1.0), 'Multiply layer color')
                multiplied = _multiply(nodes, links, previous, color, label='CoD multiply: ' + material_names[index])
                if layer['alpha'] is not None:
                    multiplied = _mix(nodes, links, previous, multiplied, layer['alpha'], 'Multiply decal source opacity')
                links.new(multiplied, shader.inputs[color_target])
            else:
                if index > 3:
                    issues.emit('unsupported_feature', 'Source has more blend layers than the verified RGB/alpha weight channels support.', material=material_names[index], layer=index, severity='ERROR')
                weight = _blend_weight(nodes, links, index, layer['alpha'], vertex_color_name)
                channels = [(color_target, layer['color_target'], (0.8, 0.8, 0.8)),
                            ('Normal', 'Normal', (0.5, 0.5, 1.0)),
                            ('Specular', 'Specular', (0.5, 0.5, 0.5)),
                            ('Roughness', 'Roughness', 0.5)]
                for target, source_target, fallback in channels:
                    previous = _input_texture(nodes, shader.inputs[target], fallback, 'Base ' + target)
                    current = _input_texture(nodes, foreground.inputs[source_target], fallback, 'Layer ' + target)
                    result = _mix(nodes, links, previous, current, weight, 'CoD layer %d %s' % (index, target))
                    links.new(result, shader.inputs[target])
            nodes.remove(foreground)
        output = nodes.new('ShaderNodeOutputMaterial')
        output.location = (1000, 0)
        links.new(shader.outputs[0], output.inputs['Surface'])
        material['c2m_octane_material'] = True
        material['c2m_renderer'] = 'OCTANE'
        material['c2m_material_cache_key'] = cache_key
        material['c2m_source_id'] = str(options.get('source_id', resolver.directory))
        material['c2m_source_materials'] = json.dumps(material_names)
        material['c2m_source_techsets'] = ', '.join(source.TechSet for source in sources)
        material['c2m_source_surface_types'] = json.dumps({source.Name:getattr(source,'SurfType','') for source in sources})
        material['c2m_source_blending'] = json.dumps({source.Name:getattr(source,'Blending',None) for source in sources})
        material['c2m_source_settings'] = json.dumps({source.Name: source.Settings for source in sources})
        material['c2m_source_surface_reports'] = json.dumps([layer['surface_report'] for layer in layers if layer.get('surface_report')])
        material['c2m_raw_source_settings'] = json.dumps({source.Name:getattr(source,'RawSettings',[]) for source in sources})
        material['c2m_material_profiles'] = ', '.join(layer['profile'] for layer in layers)
        material['c2m_normal_y'] = normal_y
        if filter_report is not None:
            material['c2m_standalone_multiply_filter'] = json.dumps(filter_report)
        material['c2m_layer_model'] = 'texture-channel mix; clamp(3 * vertex * opacity); base cutout preserved'
        if filter_report is not None:
            material['c2m_layer_model'] = 'Standalone source-textured IOR1 thin spectral filter; source UV/tint/opacity retained; physical RGB tint approximation'
        material['c2m_channel_semantics'] = ('colorOpacity alpha: opacity; colorGloss alpha: gloss; '
            'specularMap alpha: legacy gloss interpretation; normalMap RGB: tangent-space normal. '
            'Packed-channel interpretation follows the original importer and is not reconstructed from pixel color.')
        material['c2m_issues_json'] = json.dumps(issues.items)
        material['c2m_conversion_status'] = 'FAILED' if any(x.get('severity') == 'ERROR' for x in issues.items) else 'APPROXIMATE' if issues.items else 'SUPPORTED'
        organize_nodes(material.node_tree)
        resolver.materials[cache_key] = material
        return material
    except Exception:
        bpy.data.materials.remove(material)
        raise


def repair_numbered_uvs(material):
    """Bind source layer order directly; named UV lookup fails in Octane 32.1."""
    if not material.node_tree or not material.get('c2m_octane_material'):
        return 0
    sources = json.loads(material.get('c2m_source_materials', '[]'))
    names = [uv_name(name) for name in sources]
    tree = material.node_tree
    count = 0
    for node in list(tree.nodes):
        if node.bl_idname != 'OctaneUVVertexAttribute':
            continue
        name = node.inputs['Name'].default_value
        if name not in names:
            continue
        layer = names.index(name) + 1
        destination_links = [link.to_socket for link in node.outputs[0].links]
        if not destination_links:
            continue
        replacement = tree.nodes.new('OctaneMeshUVProjection')
        replacement.inputs['UV set'].default_value = layer
        replacement['c2m_source_uv_name'] = name
        replacement.label = 'Source UV layer %d: %s' % (layer, sources[layer - 1])
        replacement.location = node.location
        for socket in destination_links:
            tree.links.new(replacement.outputs[0], socket)
        tree.nodes.remove(node)
        count += 1
    return count


def balance_existing_daylight(scene, power=0.2, exposure=0.3, highlight_compression=0.8):
    """Adjust existing native daylight only; do not replace the world or kernel."""
    if not scene.world or not scene.world.node_tree:
        return 0
    changed = 0
    for node in scene.world.node_tree.nodes:
        if node.bl_idname == 'OctaneDaylightEnvironment' and 'Power' in node.inputs:
            node.inputs['Power'].default_value = power
            changed += 1
    if changed:
        from octane.utils import utility
        camera, _ = utility.find_active_imager_data(scene) if scene.camera else (scene.oct_view_cam, "VIEW_3D")
        imager = camera.imager
        imager.exposure = exposure
        imager.highlight_compression = highlight_compression
        # Custom raw/composite output AOVs can bypass the camera imager.
        # Change the preview selection only; leave export nodes untouched.
        for layer in scene.view_layers:
            tree = utility.find_active_render_aov_node_tree(layer)
            output = tree.active_output_node if tree else None
            if output is not None and hasattr(output, 'preview_render_pass'):
                output.enum_preview_render_pass_items(layer)
                output.preview_render_pass = 'Beauty'
    return changed

