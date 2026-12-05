"""Independent renderer adapters for the three texture paths in SEModel."""
import hashlib
import json
import os
import re
from array import array
from pathlib import Path

import bpy
from .cod_shader import new_shader
from .node_layout import organize_nodes
from . import octane_controls
from . import bo2_lens


def octane_available():
    return bpy.types.Node.bl_rna_get_subclass('OctaneUniversalMaterial') is not None


class TextureResolver:
    def __init__(self, model_path, folder, report):
        self.model_path = os.path.abspath(model_path)
        self.folder = bpy.path.abspath(folder) if folder else ''
        self.report = report
        self.index = {}
        self.images = {}
        self.alpha_ranges = {}
        if self.folder:
            try:
                self.index = {name.casefold(): os.path.join(self.folder, name)
                              for name in os.listdir(self.folder)
                              if os.path.isfile(os.path.join(self.folder, name))}
            except OSError as exc:
                report.issue('texture_folder', path=self.folder, cause=str(exc))
        for image in bpy.data.images:
            key = image.get('semodel_image_key')
            if image.source == 'FILE' and image.filepath and key:
                try:
                    identity = json.loads(key)
                    if identity['color_space'] == image.colorspace_settings.name and identity['path'] == os.path.normcase(bpy.path.abspath(image.filepath)):
                        self.images[key] = image
                except (ValueError, KeyError, TypeError):
                    pass

    def resolve(self, reference, material, role):
        if not reference:
            return None
        native = reference.replace('\\', os.sep).replace('/', os.sep)
        name = os.path.basename(native).casefold()
        if 'identitynormal' in name and role == 'normal':
            self.report.issue('source_constant', material=material, role=role,
                              reference=reference, interpretation='flat normal')
            return None
        if name.startswith(('$black', '$white')):
            self.report.issue('source_constant', material=material, role=role,
                              reference=reference, interpretation='black' if '$black' in name else 'white')
            return {'constant': 0.0 if '$black' in name else 1.0}
        path = native if os.path.isabs(native) else os.path.join(os.path.dirname(self.model_path), native)
        path = os.path.abspath(path)
        if not os.path.isfile(path):
            path = self.index.get(name, path)
        if not os.path.isfile(path):
            self.report.issue('missing_texture', material=material, role=role,
                              reference=reference, attempted_path=path)
            return None
        stat = os.stat(path)
        return {'path': path, 'size': stat.st_size, 'mtime_ns': stat.st_mtime_ns}

    def image(self, path, color_space, role='DATA'):
        stat = os.stat(path)
        key = json.dumps(dict(path=os.path.normcase(os.path.abspath(path)), color_space=color_space,
                              role=role, size=stat.st_size, mtime_ns=stat.st_mtime_ns), sort_keys=True)
        if key not in self.images:
            image = bpy.data.images.load(path, check_existing=False)
            image.colorspace_settings.name = color_space
            image.alpha_mode = 'CHANNEL_PACKED'
            image['semodel_image_key'] = key
            self.images[key] = image
            self.report.counts['images_loaded'] += 1
        return self.images[key]

    def alpha_range(self, reference):
        if not reference or 'path' not in reference:
            return None
        path = reference['path']
        if path not in self.alpha_ranges:
            image = self.image(path, 'Non-Color', 'ALPHA')
            count = len(image.pixels)
            if image.channels < 4 or not count:
                self.alpha_ranges[path] = (1.0, 1.0)
            else:
                pixels = array('f', [0.0]) * count
                image.pixels.foreach_get(pixels)
                alpha = pixels[3::4]
                self.alpha_ranges[path] = (float(min(alpha)), float(max(alpha)))
        return self.alpha_ranges[path]


def _profile(name, requested):
    if requested != 'AUTO':
        return requested
    folded = name.casefold()
    # Exact known BO2 optical surface; do not reinterpret arbitrary lens names.
    if folded == 'mtl_t6_wpn_sniper_ballista_lens':
        return bo2_lens.PROFILE
    if 'glass' in folded and not any(t in folded for t in ('fiberglass', 'broken', 'shatter')):
        return 'GLASS_THIN'
    if any(t in folded for t in ('water', 'pool_surface')):
        return 'WATER_SURFACE'
    if re.search(r'(?:^|[^a-z0-9])(?:grass|leaf|leaves|foliage|cutout|chainlink|fur|decal)\d*(?:$|[^a-z0-9])', folded):
        return 'CUTOUT'
    return 'OPAQUE'


def _alpha_mode(requested, profile, role, report, name, resolver, reference):
    if requested != 'AUTO':
        return requested
    if role == 'diffuse' and profile == 'CUTOUT':
        alpha_range = resolver.alpha_range(reference)
        if alpha_range is not None and alpha_range[0] < 0.999:
            report.issue('approximation', material=name, feature='cutout opacity inferred from material name and verified nonopaque diffuse alpha',
                         alpha_range=alpha_range, source_texture=reference['path'])
            return 'OPACITY'
        report.issue('cutout_without_alpha', material=name,
                     feature='Cutout name hint has no nonopaque diffuse alpha; opacity left unconnected', alpha_range=alpha_range)
        return 'IGNORE'
    report.issue('unverified_channel', material=name, role=role,
                 feature='Alpha meaning is not recorded by SEModel; left unconnected. Choose an explicit alpha mode to use it.')
    return 'IGNORE'


def build_material(source, resolver, options, report, closed=False, uv_name='UVSet_0'):
    refs = {role: resolver.resolve(getattr(source.inputData, field), source.name, role)
            for role, field in (('diffuse', 'diffuseMap'), ('normal', 'normalMap'), ('specular', 'specularMap'))}
    profile = _profile(source.name, options['material_profile'])
    known_lens = profile == bo2_lens.PROFILE
    if known_lens:
        refs=bo2_lens.resolve_refs(resolver,refs)
    if options['material_profile'] == 'AUTO' and profile != 'OPAQUE':
        report.issue('approximation', material=source.name, feature='Known BO2 Ballista optical lens profile' if source.name.casefold() == 'mtl_t6_wpn_sniper_ballista_lens' else 'material profile inferred from name', profile=profile)
    if profile in ('GLASS_SOLID', 'WATER_VOLUME') and not closed:
        report.issue('unsupported_geometry', material=source.name, profile=profile,
                     cause='Open or nonmanifold surface; volume absorption disabled and surface profile used')
        profile = 'GLASS_THIN' if profile == 'GLASS_SOLID' else 'WATER_SURFACE'
    diffuse_request='OPACITY' if known_lens and options['diffuse_alpha']=='AUTO' else options['diffuse_alpha']
    specular_request='GLOSS' if known_lens and options['specular_alpha']=='AUTO' else options['specular_alpha']
    diffuse_alpha = _alpha_mode(diffuse_request, profile, 'diffuse', report, source.name, resolver, refs['diffuse']) if refs['diffuse'] else 'IGNORE'
    specular_alpha = _alpha_mode(specular_request, profile, 'specular', report, source.name, resolver, refs['specular']) if refs['specular'] else 'IGNORE'
    settings = {key: value for key, value in options.items() if key not in ('texture_folder', 'set_octane_engine', 'source_units')}
    settings['builder_version'] = 9
    key = hashlib.sha256(json.dumps({'schema': 3, 'source': resolver.model_path, 'material': source.name,
                                    'textures': refs, 'settings': settings, 'profile': profile,
                                    'closed': closed, 'uv_name': uv_name}, sort_keys=True).encode()).hexdigest()
    for existing in bpy.data.materials:
        if existing.get('semodel_cache_key') == key:
            expected_node = 'OctaneUniversalMaterial' if options['material_type'] == 'OCTANE' else 'ShaderNodeGroup'
            usable = existing.node_tree and any(n.bl_idname == expected_node for n in existing.node_tree.nodes)
            outputs = [n for n in existing.node_tree.nodes if n.bl_idname in ('ShaderNodeOutputMaterial', 'OctaneEditorMaterialOutputNode')] if existing.node_tree else []
            usable = usable and any(n.inputs.get('Surface') and n.inputs['Surface'].is_linked for n in outputs)
            if not usable:
                report.issue('reused_material_not_usable', material=existing.name,
                             cause='Cached graph no longer matches requested renderer; a new material is created without overwriting it')
                continue
            report.counts['materials_reused'] += 1
            return existing
    material = bpy.data.materials.new(source.name + (' [Octane]' if options['material_type'] == 'OCTANE' else ' [COD Shader]'))
    material.use_nodes = True
    material['semodel_source'] = resolver.model_path
    material['semodel_source_material'] = source.name
    material['semodel_renderer'] = options['material_type']
    material['semodel_profile'] = profile
    material['semodel_source_textures'] = json.dumps(refs)
    material['semodel_alpha_modes'] = json.dumps({'diffuse': diffuse_alpha, 'specular': specular_alpha})
    nodes, links = material.node_tree.nodes, material.node_tree.links
    nodes.clear()
    octane = options['material_type'] == 'OCTANE'
    # Native Octane supports Blender's material output. Its custom editor output
    # expects an Octane node tree and raises callbacks on a ShaderNodeTree in 5.2.
    output = nodes.new('ShaderNodeOutputMaterial')
    output.location = (520, 0)
    shader = nodes.new('OctaneUniversalMaterial') if octane else new_shader(nodes,uv_name)
    shader.inputs['Roughness'].default_value = 0.5
    shader.inputs['Metallic'].default_value = 0.0
    shader.location = (160, 0); shader.label = source.name + ' — ' + profile
    links.new(shader.outputs[0], output.inputs['Surface'])
    transparent = profile.startswith('GLASS') or profile.startswith('WATER')
    water = profile.startswith('WATER')
    ior = options['water_ior'] if water else options['glass_ior']
    roughness = options['water_roughness'] if water else options['glass_roughness']
    if transparent:
        if octane:
            shader.inputs['Albedo'].default_value = (0, 0, 0)
            shader.inputs['Dielectric IOR'].default_value = ior
            shader.inputs['Transmission type'].default_value = 'Thin wall' if profile == 'GLASS_THIN' else 'Specular'
            shader.inputs['Roughness'].default_value = roughness
            color = nodes.new('OctaneRGBColor'); color.a_value = (1, 1, 1)
            links.new(color.outputs[0], shader.inputs['Transmission'])
        else:
            shader.inputs['IOR'].default_value = ior
            shader.inputs['Transmission Weight'].default_value = 1.0
            shader.inputs['Roughness'].default_value = roughness
            material.surface_render_method = 'DITHERED'
            material.use_raytrace_refraction = True
            report.issue('renderer_setup', material=source.name,
                         feature='EEVEE glass/water refraction also requires scene Raytracing enabled; scene settings were not changed')
            if profile == 'GLASS_THIN':
                report.issue('approximation', material=source.name, feature='Principled transmission on thin surface; no thickness inferred')
    if profile == 'CUTOUT' and hasattr(material, 'surface_render_method'):
        material.surface_render_method = 'DITHERED'
    if octane:
        # Octane 32.1 reliably resolves numbered mesh UV sets; named UV
        # attributes can silently sample the wrong coordinate on SEModels.
        uv = nodes.new('OctaneMeshUVProjection')
        uv.inputs['UV set'].default_value = int(uv_name.rsplit('_', 1)[-1]) + 1
        uv.label = 'SEModel ' + uv_name
        transform = octane_controls.uv_transform(nodes, source.name)
    else:
        uv = nodes.new('ShaderNodeUVMap'); uv.uv_map = uv_name
    uv.location = (-920, 0)
    def texture(role, alpha=False):
        ref = refs[role]
        if not ref or 'path' not in ref:
            return None
        is_data = known_lens or role != 'diffuse' or alpha
        if octane:
            node = nodes.new('OctaneAlphaImage' if alpha else 'OctaneRGBImage')
            octane_controls.assign_image(node, resolver.image(ref['path'], 'Non-Color' if is_data else 'sRGB', 'ALPHA' if alpha else role.upper()))
            node.a_filename = ref['path']; node.a_reload = True
            node.a_initial_color_space_selected = True
            if 'Projection' in node.inputs:
                links.new(uv.outputs[0], node.inputs['Projection'])
            octane_controls.image_transform(material.node_tree, node, transform)
            socket = node.inputs.get('Color space')
            if socket is not None:
                socket.ocio_color_space_name = ' Non-Color data' if is_data else ' sRGB'
        else:
            node = nodes.new('ShaderNodeTexImage')
            image_role = 'ALPHA' if alpha else role.upper()
            node.image = resolver.image(ref['path'], 'Non-Color' if is_data else 'sRGB', image_role)
            links.new(uv.outputs[0], node.inputs['Vector'])
        node.location = (-640, -240 * len([n for n in nodes if n.bl_idname.endswith('Image')]))
        node.label = role + (' alpha' if alpha else '') + ': ' + os.path.basename(ref['path'])
        return node.outputs[0] if octane or not alpha else node.outputs['Alpha']
    def inverse(socket):
        if octane:
            node = nodes.new('OctaneInvertTexture'); links.new(socket, node.inputs['Texture']); return node.outputs[0]
        node = nodes.new('ShaderNodeMath'); node.operation = 'SUBTRACT'; node.inputs[0].default_value = 1
        links.new(socket, node.inputs[1]); return node.outputs[0]
    diffuse = texture('diffuse')
    if known_lens and diffuse is not None:
        diffuse=bo2_lens.square(nodes,links,diffuse,octane,'Source lens color RGB squared to linear')
        if not octane:material.surface_render_method='DITHERED'
    color_target = shader.inputs['Transmission' if transparent else 'Albedo'] if octane else shader.inputs['Base Color']
    if diffuse:
        if octane:
            diffuse = octane_controls.color_adjust(nodes, links, diffuse, source.name)
        links.new(diffuse, color_target)
        if transparent:
            report.issue('approximation', material=source.name, feature='source diffuse texture used as transmission tint; inspect decorative/opaque details')
    elif refs['diffuse'] and 'constant' in refs['diffuse']:
        value = refs['diffuse']['constant']; color_target.default_value = ((value,)*3 if octane else (value,)*3+(1,))
    for role, mode in (('diffuse', diffuse_alpha), ('specular', specular_alpha)):
        if mode == 'IGNORE':
            continue
        alpha = texture(role, alpha=True)
        if alpha is not None:
            if known_lens and role=='diffuse' and mode=='OPACITY':
                alpha=bo2_lens.opacity(nodes,links,alpha,octane)
            if mode == 'OPACITY':links.new(alpha, shader.inputs['Opacity' if octane else 'Alpha'])
            elif mode == 'GLOSS':
                rough = bo2_lens.roughness(nodes,links,alpha,octane) if known_lens else inverse(alpha)
                rough.node.label = 'Source lens gloss to GGX roughness (approximate)' if known_lens else 'Source gloss alpha to roughness (1 - gloss)'
                if octane:
                    rough = octane_controls.roughness_adjust(nodes, links, rough, source.name)
                links.new(rough, shader.inputs['Roughness'])
    normal = texture('normal')
    if normal is not None:
        if options['normal_y'] == 'DIRECTX':
            if octane:
                inverter = nodes.new('OctaneChannelInverter'); inverter.inputs['Invert green channel'].default_value = True
                links.new(normal, inverter.inputs['Input']); normal = inverter.outputs[0]
            else:
                separate = nodes.new('ShaderNodeSeparateColor'); combine = nodes.new('ShaderNodeCombineColor')
                invert_y = nodes.new('ShaderNodeMath'); invert_y.operation = 'SUBTRACT'; invert_y.inputs[0].default_value = 1
                links.new(normal, separate.inputs[0]); links.new(separate.outputs[1], invert_y.inputs[1])
                links.new(separate.outputs[0], combine.inputs[0]); links.new(invert_y.outputs[0], combine.inputs[1]); links.new(separate.outputs[2], combine.inputs[2])
                normal = combine.outputs[0]
        if octane:
            normal = octane_controls.normal_strength(nodes, links, normal, source.name)
        links.new(normal, shader.inputs['Normal' if octane else 'Normal Map'])
    specular = texture('specular')
    if specular is not None:
        if known_lens:
            specular=bo2_lens.square(nodes,links,specular,octane,'Source lens specular RGB squared to linear')
            if octane:specular=bo2_lens.math_node(nodes,links,'Multiply',specular,.2,True,'Approximate source environment reflection0.2')
        links.new(specular, shader.inputs['Specular' if octane else 'Specular Color'])
    if known_lens:bo2_lens.mark(material,report)
    if transparent and closed and profile in ('GLASS_SOLID', 'WATER_VOLUME') and options['absorption_density'] > 0:
        medium = nodes.new('OctaneAbsorption' if octane else 'ShaderNodeVolumeAbsorption')
        medium.inputs['Density'].default_value = options['absorption_density']
        color = tuple(options['absorption_color'])
        if octane:
            medium.inputs['Absorption'].default_value = color
            links.new(medium.outputs[0], shader.inputs['Medium'])
        else:
            medium.inputs['Color'].default_value = (*color, 1)
            links.new(medium.outputs[0], output.inputs['Volume'])
    elif options['absorption_density'] > 0:
        report.issue('volume_skipped', material=source.name, cause='Absorption requires an explicit solid/volume profile and closed geometry')
    material['semodel_octane_material'] = octane
    organize_nodes(material.node_tree)
    # Publish the cache key only after every requested node has been built.
    # A failed conversion must not become a reusable white/partial material.
    material['semodel_cache_key'] = key
    material['semodel_build_complete'] = True
    report.counts['materials_created'] += 1
    return material

