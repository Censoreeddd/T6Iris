import bpy
from .node_compat import add_group_socket, get_group_socket, principled_input, set_blend_mode, set_transmission_mode
import os
from .material_settings import*
from .material_utils import get_resolver, load_blender_image, record, measure

def createBasicMaterial(codMaterial, images_path, normal_y='DIRECTX', diagnostics=None, profiler=None, options=None):
    options = options or {}
    resolver = options.get('resolver') or get_resolver(images_path)
    # Make material name
    materialName = codMaterial.Name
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
    principled_node.location = (500, -100)
    material_output.location = (850, -100)
    source_name = getattr(codMaterial, 'SourceName', codMaterial.Name).casefold()
    is_water = 'cod7water' in codMaterial.TechSet.casefold() or source_name.startswith('water_pool')
    is_glass = 'glass' in (codMaterial.TechSet.casefold() + ' ' + source_name) and not any(token in source_name for token in ('fiberglass', 'broken', 'shatter', 'decal_glass'))
    if is_glass or is_water:
        set_transmission_mode(material)
        record(diagnostics, 'render_requirement', 'EEVEE transmission requires scene Raytracing; current scene render settings are preserved.', material=getattr(codMaterial, 'SourceName', codMaterial.Name), severity='INFO')
        principled_input(principled_node, 'Transmission').default_value = 1.0
        principled_node.inputs['IOR'].default_value = options.get('water_ior', 1.333) if is_water else options.get('glass_ior', 1.52)
        principled_node.inputs['Roughness'].default_value = options.get('water_roughness', 0.03) if is_water else options.get('glass_roughness', 0.03)
        principled_node.inputs['Base Color'].default_value = (1.0, 1.0, 1.0, 1.0)
    elif not codMaterial.Textures and any(token in codMaterial.TechSet.casefold() for token in ('transparent', 'caustic')):
        principled_node.inputs['Alpha'].default_value = 0.0
        record(diagnostics, 'unsupported_feature', 'Textureless source transparent/effect shader is explicitly transparent; animation is not reconstructed.', material=getattr(codMaterial, 'SourceName', codMaterial.Name), techset=codMaterial.TechSet, severity='WARNING')
    # Create material
    loc_y = 100
    # Add images
    for texture in codMaterial.Textures:
        if "$black" in texture.Name or "identitynormal" in texture.Name:
            continue
        with measure(profiler, 'texture_lookup'):
            imagePath = resolver.resolve(texture.Name)
        if not imagePath:
            record(diagnostics, 'missing_texture', 'Declared source texture file was not found.', material=getattr(codMaterial, 'SourceName', codMaterial.Name), texture=texture.Name, texture_type=texture.TexType, expected_directory=resolver.directory, severity='ERROR')
            if texture.TexType.casefold().startswith('color'):
                principled_node.inputs['Base Color'].default_value = (1.0, 0.0, 1.0, 1.0)
            continue
        with measure(profiler, 'texture_loading'):
            blender_image = load_blender_image(imagePath, 'COLOR' if texture.TexType.casefold().startswith('color') else 'DATA', resolver)
        
        # Create image node
        node_image = nodes.new('ShaderNodeTexImage')
        # Assign image
        node_image.image = blender_image
        node_image.image.alpha_mode = "CHANNEL_PACKED"
        node_image.name = texture.TexType

        # colorMap
        if "color" in texture.TexType:
            node_image.location = (-250, loc_y)
            node_image.image.colorspace_settings.name = "sRGB"
            links.new(node_image.outputs[0], principled_node.inputs['Base Color'])
            if texture.TexType == "colorOpacity":
                links.new(node_image.outputs[1], principled_node.inputs['Alpha'])
            elif texture.TexType == "colorGloss":
                node_invert = nodes.new('ShaderNodeInvert')
                node_invert.location = (100, loc_y)
                links.new(node_image.outputs[1], node_invert.inputs['Color'])
                links.new(node_invert.outputs[0], principled_node.inputs['Roughness'])

            loc_y -= 300
        # normalMap
        elif texture.TexType == "normalMap":
            node_image.location = (-250, loc_y)
            # Normal Map node
            normal_node = nodes.new('ShaderNodeNormalMap')
            normal_node.location = (50, loc_y)
            normal_node.inputs['Strength'].default_value = 1.0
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
            links.new(normal_output, normal_node.inputs[1])
            links.new(normal_node.outputs[0], principled_node.inputs['Normal'])

            loc_y -= 300
        # specularMap
        elif texture.TexType == "specularMap":
            node_image.location = (-250, loc_y)
            node_invert = nodes.new('ShaderNodeInvert')
            node_invert.location = (50, loc_y)
            links.new(node_image.outputs[0], principled_input(principled_node, 'Specular'))
            links.new(node_image.outputs[1], node_invert.inputs[1])
            links.new(node_invert.outputs[0], principled_node.inputs['Roughness'])
            loc_y -= 300

        else:
            node_image.hide = True
            record(diagnostics, 'unsupported_feature', 'Source texture is retained as an unconnected data node; its shader operation is not inferred.', material=getattr(codMaterial, 'SourceName', codMaterial.Name), texture=texture.Name, texture_type=texture.TexType, severity='WARNING')
    links.new(principled_node.outputs[0], material_output.inputs[0])
    return material
    
