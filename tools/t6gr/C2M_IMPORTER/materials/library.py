"""Optional, local .blend material templates with explicit texture bindings.

Templates match a full source material name, a layered name joined by ::, or
techset:<source technique>. Each use is copied; artist materials are untouched.
Only nodes explicitly tagged with c2m_texture_role are rebound to map textures.
"""
import os
import bpy
from .material_utils import load_blender_image, record
from .source_semantics import texture_role


def _shader_types(tree, seen=None):
    seen = set() if seen is None else seen
    if tree is None or tree.as_pointer() in seen:
        return set()
    seen.add(tree.as_pointer())
    result = {node.bl_idname for node in tree.nodes}
    for node in tree.nodes:
        result.update(_shader_types(getattr(node, 'node_tree', None), seen))
    return result


class MaterialLibrary:
    def __init__(self, path, use_octane, resolver, diagnostics, uv_names=None):
        self.materials = {}
        self.cache = {}
        self.use_octane = use_octane
        self.resolver = resolver
        self.diagnostics = diagnostics
        self.uv_names = uv_names or {}
        if not path:
            return
        self.path = bpy.path.abspath(path)
        if not os.path.isfile(self.path) or not self.path.casefold().endswith('.blend'):
            raise FileNotFoundError('Choose an existing .blend material library')
        with bpy.data.libraries.load(self.path, link=False) as (source, destination):
            names = list(source.materials)
            destination.materials = list(names)
        self.materials = dict(zip(names, destination.materials))

    def material_for(self, names, sources):
        if not self.materials:
            return None
        candidates = ['::'.join(names)]
        if len(names) == 1 and names[0] in sources:
            candidates += [names[0], 'techset:' + sources[names[0]].TechSet]
        match = next((name for name in candidates if name in self.materials), None)
        if match is None:
            return None
        key = tuple(names)
        if key in self.cache:
            return self.cache[key]
        template = self.materials[match]
        kinds = _shader_types(template.node_tree)
        octane = any(kind.startswith('Octane') and 'Material' in kind for kind in kinds)
        blender = any(kind.startswith('ShaderNodeBsdf') or kind=='ShaderNodeEmission' for kind in kinds)
        outputs = [node for node in template.node_tree.nodes if node.type == 'OUTPUT_MATERIAL'] if template.node_tree else []
        if not outputs or not any(node.inputs['Surface'].is_linked for node in outputs) or not (octane if self.use_octane else blender):
            record(self.diagnostics, 'custom_material_incompatible', 'Custom template has no connected shader compatible with the selected renderer; generated material used.',template=match,severity='WARNING')
            return None
        material = template.copy()
        material.name = 'C2M Custom | ' + '::'.join(names)
        trees=[material.node_tree]
        copied_groups={}
        for tree in trees:
            for node in tree.nodes:
                group=getattr(node,'node_tree',None)
                if group is None:
                    continue
                pointer=group.as_pointer()
                if pointer not in copied_groups:
                    copied_groups[pointer]=group.copy()
                    trees.append(copied_groups[pointer])
                node.node_tree=copied_groups[pointer]
        for node in (node for tree in trees for node in tree.nodes):
            role = node.get('c2m_texture_role')
            if not role:
                continue
            layer = int(node.get('c2m_layer', 1)) - 1
            if layer < 0 or layer >= len(names):
                raise ValueError('Custom material texture layer is out of range: ' + node.name)
            source = sources[names[layer]]
            def matches(texture):
                semantic=texture_role(source,texture)
                return semantic == role or (role == 'colorMap' and semantic in ('colorOpacity','colorGloss'))
            texture = next((texture for texture in source.Textures if matches(texture)), None)
            path = self.resolver.resolve(texture.Name) if texture else None
            if path is None:
                record(self.diagnostics,'custom_texture_unresolved','Tagged custom texture node could not be matched; template image is retained.',template=match,role=role,severity='WARNING')
                continue
            color = role.startswith('color') and node.bl_idname != 'OctaneAlphaImage'
            if node.bl_idname == 'ShaderNodeTexImage':
                node.image = load_blender_image(path,'COLOR' if color else 'DATA',self.resolver)
                projection=node.id_data.nodes.new('ShaderNodeUVMap')
                projection.uv_map=self.uv_names.get(names[layer],names[layer])
                node.id_data.links.new(projection.outputs[0],node.inputs['Vector'])
            elif node.bl_idname in ('OctaneRGBImage','OctaneAlphaImage'):
                node.image = bpy.data.images.load(path,check_existing=True)
                node.a_filename = path
                node.a_reload = True
                node.a_initial_color_space_selected = True
                node.inputs['Color space'].ocio_color_space_name = ' sRGB' if color else ' Non-Color data'
                projection=node.id_data.nodes.new('OctaneMeshUVProjection')
                projection.inputs['UV set'].default_value=layer+1
                node.id_data.links.new(projection.outputs[0],node.inputs['Projection'])
            else:
                raise ValueError('Texture binding tags belong on image nodes: ' + node.name)
        material['c2m_custom_library'] = self.path
        material['c2m_custom_template'] = match
        record(self.diagnostics,'custom_material_used','Compatible custom material template applied.',template=match,source_materials=list(names),severity='INFO')
        self.cache[key] = material
        return material
