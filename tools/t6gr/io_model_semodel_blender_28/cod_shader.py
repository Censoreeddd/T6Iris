"""Editable COD material for Cycles and EEVEE using Blender 5's BSDF API."""
import bpy
from .node_layout import organize_nodes

def shader_group(uv_name):
    for tree in bpy.data.node_groups:
        if tree.get('cod_shader_version')==1 and tree.get('cod_shader_uv')==uv_name:
            return tree
    tree=bpy.data.node_groups.new('COD Shader 5.2 | '+uv_name,'ShaderNodeTree')
    tree['cod_shader_version']=1;tree['cod_shader_uv']=uv_name
    specs=[('Base Color','NodeSocketColor',(.8,.8,.8,1)),
           ('Specular Color','NodeSocketColor',(.5,.5,.5,1)),
           ('Specular Strength','NodeSocketFloat',1.0),
           ('Roughness','NodeSocketFloat',.5),('Metallic','NodeSocketFloat',0.0),
           ('Normal Map','NodeSocketColor',(.5,.5,1,1)),('Normal Strength','NodeSocketFloat',1.0),
           ('Alpha','NodeSocketFloat',1.0),('IOR','NodeSocketFloat',1.5),
           ('Transmission Weight','NodeSocketFloat',0.0),
           ('Emission Color','NodeSocketColor',(0,0,0,1)),('Emission Strength','NodeSocketFloat',0.0)]
    for name,kind,default in specs:
        socket=tree.interface.new_socket(name=name,in_out='INPUT',socket_type=kind)
        socket.default_value=default
        if kind=='NodeSocketFloat':
            socket.min_value=0
            socket.max_value=1 if name in ('Roughness','Metallic','Alpha','Transmission Weight') else 10
    tree.interface.new_socket(name='BSDF',in_out='OUTPUT',socket_type='NodeSocketShader')
    nodes,links=tree.nodes,tree.links
    inputs=nodes.new('NodeGroupInput');output=nodes.new('NodeGroupOutput')
    bsdf=nodes.new('ShaderNodeBsdfPrincipled');bsdf.label='COD surface — Cycles / EEVEE'
    for name in ('Base Color','Roughness','Metallic','Alpha','IOR','Transmission Weight','Emission Color','Emission Strength'):
        links.new(inputs.outputs[name],bsdf.inputs[name])
    normal=nodes.new('ShaderNodeNormalMap');normal.uv_map=uv_name;normal.label='Tangent normal detail'
    links.new(inputs.outputs['Normal Map'],normal.inputs['Color']);links.new(inputs.outputs['Normal Strength'],normal.inputs['Strength'])
    links.new(normal.outputs['Normal'],bsdf.inputs['Normal'])
    luminance=nodes.new('ShaderNodeRGBToBW');luminance.label='Legacy specular intensity'
    links.new(inputs.outputs['Specular Color'],luminance.inputs[0])
    strength=nodes.new('ShaderNodeMath');strength.operation='MULTIPLY';strength.label='Editable reflection strength'
    links.new(luminance.outputs[0],strength.inputs[0]);links.new(inputs.outputs['Specular Strength'],strength.inputs[1])
    links.new(strength.outputs[0],bsdf.inputs['Specular IOR Level'])
    separate=nodes.new('ShaderNodeSeparateColor');separate.label='Preserve specular hue'
    links.new(inputs.outputs['Specular Color'],separate.inputs[0])
    max_rg=nodes.new('ShaderNodeMath');max_rg.operation='MAXIMUM'
    links.new(separate.outputs[0],max_rg.inputs[0]);links.new(separate.outputs[1],max_rg.inputs[1])
    max_rgb=nodes.new('ShaderNodeMath');max_rgb.operation='MAXIMUM'
    links.new(max_rg.outputs[0],max_rgb.inputs[0]);links.new(separate.outputs[2],max_rgb.inputs[1])
    floor=nodes.new('ShaderNodeMath');floor.operation='MAXIMUM';floor.inputs[1].default_value=.000001
    links.new(max_rgb.outputs[0],floor.inputs[0])
    reciprocal=nodes.new('ShaderNodeMath');reciprocal.operation='DIVIDE';reciprocal.inputs[0].default_value=1
    links.new(floor.outputs[0],reciprocal.inputs[1])
    tint=nodes.new('ShaderNodeVectorMath');tint.operation='SCALE';tint.label='Specular tint without double darkening'
    links.new(inputs.outputs['Specular Color'],tint.inputs[0]);links.new(reciprocal.outputs[0],tint.inputs['Scale'])
    links.new(tint.outputs[0],bsdf.inputs['Specular Tint'])
    links.new(bsdf.outputs[0],output.inputs[0]);organize_nodes(tree)
    return tree

def new_shader(nodes,uv_name):
    node=nodes.new('ShaderNodeGroup');node.node_tree=shader_group(uv_name)
    node.label='COD Shader — Cycles / EEVEE';node.width=300
    return node
