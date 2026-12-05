"""Exact known BO2 lens source channels, with explicitly approximate Octane BRDF."""
from pathlib import Path
import json,hashlib
PROFILE='BO2_BALLISTA_LENS'

def resolve_refs(resolver,refs):
    root=Path(__file__).resolve().parent/'assets'/'bo2_ballista_lens'
    manifest=json.loads((root/'manifest.json').read_text())
    for name,sha in manifest['bundled_asset_sha256'].items():
        if hashlib.sha256((root/name).read_bytes()).hexdigest()!=sha:raise ValueError('Modified/incomplete BO2 lens asset '+name)
    mapping={t['name']:t['image']+'.png' for t in manifest['source_material']['textures']}
    filenames={'diffuse':mapping['Color_Map'],'normal':manifest['normal_cache'],'specular':mapping['SpecularAndGloss']}
    result={}
    for role,name in filenames.items():
        # An explicit user texture folder remains authoritative when supplied.
        if resolver.folder and refs.get(role) and 'path' in refs[role]:
            result[role]=refs[role];continue
        custom=resolver.index.get(name.casefold()) if resolver.folder else None
        result[role]=resolver.resolve(custom or str(root/name),'mtl_t6_wpn_sniper_ballista_lens',role)
    return result

def math_node(nodes,links,operation,a,b,octane,label):
    if octane:
        n=nodes.new('OctaneBinaryMathOperation')
        # Native31 uses flat enum labels;32 organizes them into categories.
        short=operation.rsplit('|',1)[-1]
        for candidate in (operation,short,'Functions|'+short,'Comparison|'+short):
            try:n.inputs['Operation'].default_value=candidate;break
            except (TypeError,ValueError):pass
        else:raise ValueError('Unsupported native Octane math operation '+operation)
        sockets=(n.inputs['Argument A'],n.inputs['Argument B'])
    else:
        n=nodes.new('ShaderNodeMath');n.operation={'Multiply':'MULTIPLY','Exponential [a^b]':'POWER','Add':'ADD','Divide':'DIVIDE'}[operation];sockets=(n.inputs[0],n.inputs[1])
    n.label=label
    for value,socket in zip((a,b),sockets):
        if hasattr(value,'is_output'):links.new(value,socket)
        elif octane:
            constant=nodes.new('OctaneGreyscaleColor');constant.a_value=value
            links.new(constant.outputs[0],socket)
        else:socket.default_value=value
    return n.outputs[0]

def square(nodes,links,value,octane,label):
    # Non-Octane color math needs vector multiplication rather than luminance.
    if not octane:
        n=nodes.new('ShaderNodeVectorMath');n.operation='MULTIPLY';n.label=label
        links.new(value,n.inputs[0]);links.new(value,n.inputs[1]);return n.outputs[0]
    return math_node(nodes,links,'Multiply',value,value,True,label)

def opacity(nodes,links,alpha,octane):
    return math_node(nodes,links,'Exponential [a^b]',alpha,.5,octane,'Source lens opacity sqrt(Color_Map alpha)')

def roughness(nodes,links,gloss,octane):
    mul=lambda a,b,label:math_node(nodes,links,'Multiply',a,b,octane,label)
    exponent=math_node(nodes,links,'Exponential [a^b]',2,mul(gloss,13,'Source lens gloss exponent13'),octane,'Source lens Blinn exponent')
    denominator=math_node(nodes,links,'Add',exponent,2,octane,'Blinn/GGX normalization')
    squared=math_node(nodes,links,'Divide',2,denominator,octane,'Equivalent GGX roughness squared')
    return math_node(nodes,links,'Exponential [a^b]',squared,.5,octane,'Approximate GGX roughness from source gloss')

def mark(material,report):
    material['bo2_lens_source_verified']=True
    material['bo2_lens_reflection_amount']=.2
    material['bo2_lens_specular_amount']=1.
    material['bo2_lens_render_validated']=False
    material['bo2_lens_fixture_validated']=True
    material['bo2_lens_implementation_note']='Original color/normal/specular-gloss; source RGB square and sqrt alpha. Universal alpha surface approximates raster blending; reflection0.2 scales native specular, while BO2 applies0.2 to environment only. Native GGX differs from BO2 BRDF.'
    report.issue('approximation',material=material.name,feature=material['bo2_lens_implementation_note'])
