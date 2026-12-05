import bpy,bmesh
from .source_semantics import is_glass as source_is_glass, is_multiply, source_vector, texture_role, is_unlit, emission_strength
from .node_compat import add_group_socket, get_group_socket, principled_input, set_blend_mode, set_transmission_mode
from .material_utils import get_resolver, load_blender_image, record, measure
import os
import array
from math import *
from mathutils import *

def _helper_group(kind):
    return next((group for group in bpy.data.node_groups if group.get('c2m_bo2_helper') == kind), None)


def createRevealMix():
    existing = _helper_group('RevealMix')
    if existing is not None:
        return existing
    # Create a group
    node_group = bpy.data.node_groups.new("C2M BO2 RevealMix", 'ShaderNodeTree')
    node_group['c2m_bo2_helper'] = 'RevealMix'
    nodes = node_group.nodes
    links = node_group.links
    # Create output node
    node_outputs = nodes.new('NodeGroupOutput')
    node_outputs.location = (400, -50)
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketFloat', 'ALPHA')

    node_inputs = nodes.new('NodeGroupInput')
    node_inputs.location = (-400, 100)
    add_group_socket(node_group, 'INPUT', 'NodeSocketFloat', 'REVEAL')

    node_subtract = nodes.new('ShaderNodeMath')
    node_subtract.operation = "SUBTRACT"
    node_subtract.location = (-200, 100)
    node_subtract.inputs[1].default_value = 1.0
    links.new(node_inputs.outputs['REVEAL'], node_subtract.inputs[0])

    node_vertexColor = nodes.new('ShaderNodeVertexColor')
    node_vertexColor.layer_name = 'c2m_blend_weights'
    node_vertexColor.location = (-400, -100)

    node_multiply = nodes.new('ShaderNodeMath')
    node_multiply.operation = "MULTIPLY"
    node_multiply.location = (-200, -100)
    node_multiply.inputs[1].default_value = 2.0
    links.new(node_vertexColor.outputs[1], node_multiply.inputs[0])

    node_add = nodes.new('ShaderNodeMath')
    node_add.location = (0, 0)
    links.new(node_subtract.outputs[0], node_add.inputs[0])
    links.new(node_multiply.outputs[0], node_add.inputs[1])

    node_clamp = nodes.new('ShaderNodeClamp')
    node_clamp.location = (200, 0)
    links.new(node_add.outputs[0], node_clamp.inputs[0])
    links.new(node_clamp.outputs[0], node_outputs.inputs['ALPHA'])
def createNodeGroup(codMaterial, images_path, normal_y="DIRECTX", diagnostics=None, profiler=None):
    resolver = get_resolver(images_path)
    # Create a group
    node_group = bpy.data.node_groups.new(codMaterial.Name, 'ShaderNodeTree')
    nodes = node_group.nodes
    links = node_group.links
    # Create output node
    group_outputs = nodes.new('NodeGroupOutput')
    group_outputs.location = (600,-250)
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Base Color')
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketFloat', 'Alpha')
    group_outputs.inputs['Alpha'].default_value = 1.0
    # if "reveal" in codMaterial.TechSet or "_mask" in codMaterial.TechSet:
    #     node_multiply = nodes.new('ShaderNodeMath')
    #     node_multiply.operation = 'MULTIPLY'
    #     node_multiply.location = (100, -600)
    
    loc_y = 100

    node_uv = nodes.new('ShaderNodeUVMap')
    node_uv.uv_map = codMaterial.Name
    node_uv.location = (-800, -400)
    node_mapping = nodes.new('ShaderNodeMapping')
    node_mapping.vector_type = "TEXTURE"
    node_mapping.location = (-600, -400)
    links.new(node_uv.outputs[0], node_mapping.inputs[0])
    # If material has multiply decal, we don't support it yet
    # Add images
    for texture in codMaterial.Textures:
        texture_kind=texture_role(codMaterial,texture)
        if "$black" in texture.Name or "identitynormal" in texture.Name:
            continue
        with measure(profiler, 'texture_lookup'):
            imagePath = resolver.resolve(texture.Name)
        if not imagePath:
            record(diagnostics, 'missing_texture', 'Declared source texture file was not found.', material=getattr(codMaterial, 'SourceName', codMaterial.Name), texture=texture.Name, texture_type=texture.TexType, expected_directory=resolver.directory, severity='ERROR')
            continue
        role = 'COLOR' if texture_kind.lower().startswith('color') else 'DATA'
        with measure(profiler, 'texture_loading'):
            blender_image = load_blender_image(imagePath, role, resolver)
        
        # Create image node
        node_image = nodes.new('ShaderNodeTexImage')
        # Assign image
        node_image.image = blender_image
        node_image.image.alpha_mode = "CHANNEL_PACKED"
        node_image.name = texture.TexType
        if texture_kind.startswith("color"):
            node_image.image.colorspace_settings.name = "sRGB"
            node_image.location = (-250, loc_y)
            links.new(node_image.outputs[0], group_outputs.inputs['Base Color'])
            if texture_kind == "colorOpacity":
                links.new(node_image.outputs[1], group_outputs.inputs['Alpha'])
            elif texture_kind == "colorGloss":
                node_invert = nodes.new('ShaderNodeInvert')
                node_invert.location = (100, loc_y)
                links.new(node_image.outputs[1], node_invert.inputs['Color'])
                add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Roughness')
                links.new(node_invert.outputs[0], group_outputs.inputs['Roughness'])

            loc_y -= 300
        # normalMap
        elif texture_kind == "normalMap":
            add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Normal')
            node_image.location = (-250, loc_y)
            normal_output = node_image.outputs[0]
            if normal_y == 'DIRECTX':
                separate = nodes.new('ShaderNodeSeparateColor')
                combine = nodes.new('ShaderNodeCombineColor')
                invert_green = nodes.new('ShaderNodeMath')
                invert_green.operation = 'SUBTRACT'
                invert_green.inputs[0].default_value = 1.0
                links.new(normal_output, separate.inputs[0])
                links.new(separate.outputs[1], invert_green.inputs[1])
                links.new(separate.outputs[0], combine.inputs[0])
                links.new(invert_green.outputs[0], combine.inputs[1])
                links.new(separate.outputs[2], combine.inputs[2])
                normal_output = combine.outputs[0]
            links.new(normal_output, group_outputs.inputs['Normal'])


            loc_y -= 300
        # specularMap
        elif texture_kind.startswith("spec"):
            add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Specular')
            add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Roughness')
            node_image.location = (-250, loc_y)
            node_invert = nodes.new('ShaderNodeInvert')
            node_invert.location = (100, loc_y)
            links.new(node_image.outputs[1], node_invert.inputs[1])
            links.new(node_invert.outputs[0], group_outputs.inputs['Roughness'])
            if (texture_kind == "specGloss"):
                sepRGB_node = nodes.new('ShaderNodeSeparateColor')
                sepRGB_node.location = (50, loc_y)
                links.new(node_image.outputs[0], sepRGB_node.inputs[0])
                links.new(sepRGB_node.outputs[1], group_outputs.inputs['Specular'])
            else:
                links.new(node_image.outputs[0], group_outputs.inputs['Specular'])

            loc_y -= 300
        else:
            record(diagnostics, 'unsupported_feature', 'Source texture is retained as an unconnected data node; its shader operation is not inferred.', material=getattr(codMaterial, 'SourceName', codMaterial.Name), texture=texture.Name, texture_type=texture.TexType, severity='WARNING')

        links.new(node_mapping.outputs[0], node_image.inputs[0])

    for key, socket_name in (('colorTint','Base Color'),('specColorTint','Specular')):
        tint=source_vector(codMaterial,key)
        if tint is None or socket_name not in group_outputs.inputs:
            continue
        socket=group_outputs.inputs[socket_name]
        if not socket.is_linked:
            continue
        original=socket.links[0].from_socket
        multiply=nodes.new('ShaderNodeMixRGB')
        multiply.blend_type='MULTIPLY'
        multiply.inputs[0].default_value=1.0
        multiply.inputs[2].default_value=(*tint,1.0)
        multiply.label='Source '+key
        multiply.location=(300,-500)
        links.new(original,multiply.inputs[1])
        links.new(multiply.outputs[0],socket)
    return node_group
def createMaterial(matList, map_materials, options=None, diagnostics=None):
    options = options or {}
    # Make material name
    materialName = "::".join(matList)
    # Create new material
    material = bpy.data.materials.new(name=materialName)
    set_blend_mode(material, 'CLIP')
    material.use_nodes=True
    nodes=material.node_tree.nodes
    links=material.node_tree.links
    # Remove all nodes
    for node in nodes:
        nodes.remove(node)
    # Add output node
    material_output = nodes.new('ShaderNodeOutputMaterial')
    # Principled BSDF Node
    principled_node = nodes.new('ShaderNodeBsdfPrincipled')
    principled_node.location = (650, -100)
    #principled_input(principled_node, 'Specular').default_value = 0.0
    # Normal Map node
    normal_node = nodes.new('ShaderNodeNormalMap')
    normal_node.location = (400, -150)
    normal_node.inputs['Strength'].default_value = 0.0
    links.new(normal_node.outputs[0], principled_node.inputs["Normal"])
    # principled_node.inputs["Roughness"].default_value = 0.0
    source = map_materials[matList[0]]
    source_name = getattr(source, 'SourceName', source.Name).casefold()
    is_water = 'cod7water' in source.TechSet.casefold() or source_name.startswith('water_pool')
    is_glass = source_is_glass(source)
    if len(matList) == 1 and (is_glass or is_water):
        set_transmission_mode(material)
        record(diagnostics, 'render_requirement', 'EEVEE transmission requires scene Raytracing; current scene render settings are preserved.', material=getattr(source, 'SourceName', source.Name), severity='INFO')
        principled_input(principled_node, 'Transmission').default_value = 1.0
        principled_node.inputs['IOR'].default_value = options.get('water_ior', 1.333) if is_water else options.get('glass_ior', 1.52)
        principled_node.inputs['Base Color'].default_value = (1.0, 1.0, 1.0, 1.0)
        principled_node.inputs['Roughness'].default_value = options.get('water_roughness', 0.03) if is_water else options.get('glass_roughness', 0.03)
    elif not source.Textures and any(token in source.TechSet.casefold() for token in ('transparent', 'caustic')):
        principled_node.inputs['Alpha'].default_value = 0.0
        record(diagnostics, 'unsupported_feature', 'Textureless transparent/effect source is explicitly transparent; animated effect is not reconstructed.', material=source.Name, techset=source.TechSet, severity='WARNING')
    material_output.location = (1000, -100)
    location_x = -500
    location_y = 0
    # Create mix material
    if len(matList)>1:
        # Add vertex color nodes
        vertex_node = nodes.new('ShaderNodeVertexColor')
        vertex_node.layer_name = 'c2m_blend_weights'
        vertex_node.location = (-500, 150)
        sepRGB_node = nodes.new('ShaderNodeSeparateColor')
        sepRGB_node.location = (-300, 150)
        links.new(vertex_node.outputs[0], sepRGB_node.inputs[0])
        # Lists for our shader nodes & mix nodes
        group_nodes = []
        blend_nodes = []
        # Loop over materials
        for index, mat in enumerate(matList):
            codMaterial = map_materials[mat]
            # Get material node group
            node_group = nodes.new('ShaderNodeGroup')
            node_group.node_tree = bpy.data.node_groups[mat]
            node_group.location = (location_x,location_y)
            # Add to list
            group_nodes.append(node_group)
            # Set up decal nodes
            if index != 0:
                # Create Mix node
                blend_node = nodes.new('ShaderNodeGroup')
                if is_multiply(codMaterial):
                    blend_node.node_tree = _helper_group('MultiplyTextures')
                else:
                    blend_node.node_tree = _helper_group('BlendTextures')
                blend_node.location = (-325 + -(location_y), 0)
                blend_nodes.append(blend_node)
            # If decal 1-3
            if 0 < index < 4:
                if not is_multiply(codMaterial):
                    if index != 3:
                        links.new(sepRGB_node.outputs[index], blend_nodes[index-1].inputs['Vertex Alpha'])
                    else:
                        links.new(vertex_node.outputs[1], blend_nodes[index-1].inputs['Vertex Alpha'])
                    
                for output in group_nodes[index].outputs:
                    if output.name != "Alpha":
                        links.new(group_nodes[index].outputs[output.name], blend_nodes[index-1].inputs["{0}_2".format(output.name)])
                links.new(group_nodes[index].outputs['Alpha'], blend_nodes[index-1].inputs['Alpha'])
            if index == 1:
                for output in group_nodes[0].outputs:
                    if output.name != "Alpha":
                        links.new(group_nodes[0].outputs[output.name], blend_nodes[index-1].inputs["{0}_1".format(output.name)])
            elif 1 < index < 5:
                for output in blend_nodes[index-2].outputs:
                    if output.name != "Alpha":
                        links.new(blend_nodes[index-2].outputs[output.name], blend_nodes[index-1].inputs["{0}_1".format(output.name)])

            location_y -= 200
        
        for output in blend_node.outputs:
            if output.name != "Normal":
                links.new(blend_node.outputs[output.name], principled_input(principled_node, output.name))
            else:
                links.new(blend_node.outputs[output.name], normal_node.inputs[1])
                normal_node.inputs['Strength'].default_value = 1.0
        links.new(group_nodes[0].outputs['Alpha'], principled_node.inputs['Alpha'])
    else:
        node_group = nodes.new('ShaderNodeGroup')
        node_group.node_tree = bpy.data.node_groups[matList[0]]
        node_group.location = (location_x,location_y)
        for output in node_group.outputs:
            if output.name != "Normal":
                if not source.Textures and output.name in ('Base Color', 'Alpha') and (is_glass or is_water or 'transparent' in source.TechSet.casefold() or 'caustic' in source.TechSet.casefold()):
                    continue
                links.new(node_group.outputs[output.name], principled_input(principled_node, output.name))
            else:
                links.new(node_group.outputs[output.name], normal_node.inputs[1])
                normal_node.inputs['Strength'].default_value = 1.0
        
    if len(matList)==1 and is_unlit(source):
        base=principled_node.inputs['Base Color']
        emission=principled_input(principled_node,'Emission')
        if base.is_linked:
            links.new(base.links[0].from_socket,emission)
        else:
            emission.default_value=base.default_value
        principled_node.inputs['Emission Strength'].default_value=emission_strength(source)
        record(diagnostics,'material_approximation','Game unlit shader uses editable emission; intensity is not physically calibrated.',material=getattr(source,'SourceName',source.Name),severity='INFO')
    links.new(principled_node.outputs[0], material_output.inputs[0])

    return material

def createMixGroup():
    existing = _helper_group('BlendTextures')
    if existing is not None:
        return existing
    # Create a group
    node_group = bpy.data.node_groups.new("C2M BO2 BlendTextures", 'ShaderNodeTree')
    node_group['c2m_bo2_helper'] = 'BlendTextures'
    # Create input & output nodes
    group_outputs = node_group.nodes.new('NodeGroupOutput')
    group_outputs.location = (500,0)
    group_inputs = node_group.nodes.new('NodeGroupInput')
    group_inputs.location = (-1000,0)
    # Add outputs
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Base Color')
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Normal')
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Specular')
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Roughness')
    # Add inputs
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Base Color_1')
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Base Color_2')
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Normal_1')
    get_group_socket(node_group, 'INPUT', 'Normal_1').default_value = [0.5, 0.5, 1.0, 1.0]
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Normal_2')
    get_group_socket(node_group, 'INPUT', 'Normal_2').default_value = [0.5, 0.5, 1.0, 1.0]
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Specular_1')
    get_group_socket(node_group, 'INPUT', 'Specular_1').default_value = [0.5, 0.5, 0.5, 1.0]
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Specular_2')
    get_group_socket(node_group, 'INPUT', 'Specular_2').default_value = [0.5, 0.5, 0.5, 1.0]
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Roughness_1')
    get_group_socket(node_group, 'INPUT', 'Roughness_1').default_value = [0.5, 0.5, 0.5, 1.0]
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Roughness_2')
    get_group_socket(node_group, 'INPUT', 'Roughness_2').default_value = [0.5, 0.5, 0.5, 1.0]
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Vertex Alpha')
    add_group_socket(node_group, 'INPUT', 'NodeSocketFloat', 'Alpha')
    get_group_socket(node_group, 'INPUT', 'Alpha').default_value = 1.0
    # Multiply node for alpha + vertex color
    node_multiply1 = node_group.nodes.new('ShaderNodeMath')
    node_multiply1.operation = "MULTIPLY"
    node_multiply1.location = (-800, 0)
    node_multiply1.inputs[1].default_value = 3.0
    node_multiply2 = node_group.nodes.new('ShaderNodeMath')
    node_multiply2.operation = "MULTIPLY"
    node_multiply2.location = (-600, 0)
    node_group.links.new(group_inputs.outputs['Vertex Alpha'], node_multiply1.inputs[0])
    node_group.links.new(node_multiply1.outputs[0], node_multiply2.inputs[0])
    node_group.links.new(group_inputs.outputs['Alpha'], node_multiply2.inputs[1])
    node_clamp = node_group.nodes.new('ShaderNodeClamp')
    node_clamp.location = (-400, 0)
    node_group.links.new(node_multiply2.outputs[0], node_clamp.inputs[0])
    # Color MIX
    mix_color = node_group.nodes.new('ShaderNodeMixRGB')
    mix_color.location = (0, 0)
    mix_color.label = "MixCOLOR"
    node_group.links.new(group_inputs.outputs['Base Color_1'], mix_color.inputs['Color1'])
    node_group.links.new(group_inputs.outputs['Base Color_2'], mix_color.inputs['Color2'])
    node_group.links.new(node_clamp.outputs[0], mix_color.inputs[0])
    node_group.links.new(mix_color.outputs[0], group_outputs.inputs['Base Color'])
    # Normal MIX
    mix_normal = node_group.nodes.new('ShaderNodeMixRGB')
    mix_normal.location = (0, -200)
    mix_normal.label = "MixNORMAL"
    node_group.links.new(group_inputs.outputs['Normal_1'], mix_normal.inputs['Color1'])
    node_group.links.new(group_inputs.outputs['Normal_2'], mix_normal.inputs['Color2'])
    node_group.links.new(node_clamp.outputs[0], mix_normal.inputs[0])
    node_group.links.new(mix_normal.outputs[0], group_outputs.inputs['Normal'])
    # Specular MIX
    mix_specular = node_group.nodes.new('ShaderNodeMixRGB')
    mix_specular.location = (0, -400)
    mix_specular.label = "MixSPECULAR"
    node_group.links.new(group_inputs.outputs['Specular_1'], mix_specular.inputs['Color1'])
    node_group.links.new(group_inputs.outputs['Specular_2'], mix_specular.inputs['Color2'])
    node_group.links.new(node_clamp.outputs[0], mix_specular.inputs[0])
    node_group.links.new(mix_specular.outputs[0], group_outputs.inputs['Specular'])
    # Roughness MIX
    mix_roughness = node_group.nodes.new('ShaderNodeMixRGB')
    mix_roughness.location = (0, -600)
    mix_roughness.label = "MixROUGHNESS"
    node_group.links.new(group_inputs.outputs['Roughness_1'], mix_roughness.inputs['Color1'])
    node_group.links.new(group_inputs.outputs['Roughness_2'], mix_roughness.inputs['Color2'])
    node_group.links.new(node_clamp.outputs[0], mix_roughness.inputs[0])
    node_group.links.new(mix_roughness.outputs[0], group_outputs.inputs['Roughness'])

def createMixMultiplyGroup():
    existing = _helper_group('MultiplyTextures')
    if existing is not None:
        return existing
    # Create a group
    node_group = bpy.data.node_groups.new("C2M BO2 MultiplyTextures", 'ShaderNodeTree')
    node_group['c2m_bo2_helper'] = 'MultiplyTextures'
    # Create input & output nodes
    group_outputs = node_group.nodes.new('NodeGroupOutput')
    group_outputs.location = (500,0)
    group_inputs = node_group.nodes.new('NodeGroupInput')
    group_inputs.location = (-1000,0)
    # Add outputs
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Base Color')
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Normal')
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Specular')
    add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Roughness')
    # Add inputs
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Base Color_1')
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Base Color_2')
    add_group_socket(node_group, 'INPUT', 'NodeSocketVector', 'Normal_1')
    get_group_socket(node_group, 'INPUT', 'Normal_1').default_value = [0.5, 0.5, 1.0]
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Specular_1')
    get_group_socket(node_group, 'INPUT', 'Specular_1').default_value = [0.5, 0.5, 0.5, 1.0]
    add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'Roughness_1')
    get_group_socket(node_group, 'INPUT', 'Roughness_1').default_value = [0.5, 0.5, 0.5, 1.0]
    add_group_socket(node_group, 'INPUT', 'NodeSocketFloat', 'Alpha')
    get_group_socket(node_group, 'INPUT', 'Alpha').default_value = 1.0
    # Color MIX
    mix_color = node_group.nodes.new('ShaderNodeMixRGB')
    mix_color.location = (0, 0)
    mix_color.label = "MixCOLOR"
    mix_color.blend_type = "MULTIPLY"
    node_group.links.new(group_inputs.outputs['Alpha'], mix_color.inputs[0])
    node_group.links.new(group_inputs.outputs['Base Color_1'], mix_color.inputs['Color1'])
    node_group.links.new(group_inputs.outputs['Base Color_2'], mix_color.inputs['Color2'])
    node_group.links.new(mix_color.outputs[0], group_outputs.inputs['Base Color'])

    node_group.links.new(group_inputs.outputs['Normal_1'], group_outputs.inputs['Normal'])
    node_group.links.new(group_inputs.outputs['Specular_1'], group_outputs.inputs['Specular'])
    node_group.links.new(group_inputs.outputs['Roughness_1'], group_outputs.inputs['Roughness'])
