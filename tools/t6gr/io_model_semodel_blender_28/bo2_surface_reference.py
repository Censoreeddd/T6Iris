"""Native fixture-calibrated BRDF/F0 conversion; source channels preserved."""
import json
from .bo2_lens import math_node

ALT={'mtl_t6_wpn_sniper_ballista_camo1','mtl_t6_wpn_sniper_ballista_camo2','mtl_t6_wpn_sniper_ballista_scope_camo2'}

def apply(material,derive_alt_f0=False):
    if not material.get('bo2_camo_profile') or not material.node_tree:return None
    profile=json.loads(material['bo2_camo_profile']);tree=material.node_tree
    shader=tree.nodes.get('Afterlife physical surface')
    if not shader:raise ValueError('Missing Afterlife source physical surface')
    shader.inputs['BSDF model'].default_value='GGX (energy preserving)'
    shader.inputs['Metallic'].default_value=0.0
    result=dict(material=material.name,source=profile['base_material'],bsdf='GGX (energy preserving)',f0_variant=False)
    if not derive_alt_f0 or profile['base_material'] not in ALT:return result
    if material.get('bo2_alt_f0_candidate'):return result
    nodes,links=tree.nodes,tree.links
    source=nodes.get('Source specular square to linear')
    if source is None:raise ValueError('Source squared specular RGB is required')
    channels=[]
    for i in range(3):
        channel=nodes.new('OctaneChannelPicker');channel.inputs['Conversion'].default_value='No conversion';channel.inputs['Channel'].default_value=str(i+1)
        channel.label='Source F0 '+str(i);links.new(source.outputs[0],channel.inputs['Input']);channels.append(channel.outputs[0])
    def binary(op,a,b,label):return math_node(nodes,links,op,a,b,True,label)
    maximum=binary('Maximum value',binary('Maximum value',channels[0],channels[1],'Source F0 maxRG'),channels[2],'Source F0 maxRGB')
    # Native IOR texture supports1..10 meaningF0<=((10-1)/(10+1))^2.
    # Clamp only thephysicalIOR conversion, retainRGB tint ratio separately.
    safe=binary('Maximum value',maximum,.000001,'Avoid source F0 zero division')
    capped=binary('Minimum value',safe,(9/11)**2,'F0 limited to native IOR10')
    root=binary('Exponential [a^b]',capped,.5,'sqrt source F0')
    ior=binary('Divide',binary('Add',1.,root,'IOR numerator1+sqrtF0'),binary('Subtract',1.,root,'IOR denominator1-sqrtF0'),'Equivalent dielectric IOR from source F0')
    tint=binary('Divide',source.outputs[0],safe,'Source RGB F0 tint divided by max channel')
    links.new(ior,shader.inputs['Dielectric IOR']);links.new(tint,shader.inputs['Specular'])
    material['bo2_alt_f0_candidate']=True
    material['bo2_alt_f0_fixture_validated']=True
    material['bo2_alt_f0_candidate_note']='Source F0 drives IOR and normalized specular tint, preventing a second defaultIOR1.5 Fresnel attenuation. Native physical BRDF approximation for only known ALT surfaces; selected from an isolated native A/B against the supplied game reference. Full-scene comparison remains pending.'
    result['f0_variant']=True
    return result

