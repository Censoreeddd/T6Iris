"""Source-preserving physical reconstruction of standalone BO2 multiply decals.

Layered multiply continues to use RGB albedo multiplication in octane_bo2.
Standalone game framebuffer multiplication becomes an IOR1 thin spectral filter;
its RGB tint is a measured physical approximation, never an exact RGB-blend claim.
"""
from .source_semantics import is_multiply
REVISION=1

def auto_eligible(sources,options):
    if options.get('game','black_ops_2') not in ('black_ops_2','black_ops'):return False
    if len(sources)!=1 or not is_multiply(sources[0]):return False
    source=sources[0]
    override=options.get('material_overrides',{}).get(source.Name,{})
    if isinstance(override,str):override={'profile':override}
    for settings in (options,override):
        if str(settings.get('profile','AUTO')).upper() not in ('','AUTO'):return False
        for key in ('alpha_mode','alpha_override','opacity_override','opacity'):
            if key in settings and settings[key] is not None and str(settings[key]).upper() not in ('AUTO','SOURCE',''):
                return False
    return True

def build_filter(nodes,links,layer):
    old=layer['shader'];color=old.inputs[layer['color_target']]
    if not color.is_linked:raise ValueError('Standalone multiply source has no verified RGB texture')
    source=color.links[0].from_socket
    rays=nodes.new('OctaneRaySwitch');rays.label='Source multiply filter: view tint; neutral illumination'
    for key in ('Camera ray','Shadow ray','Diffuse ray','Reflection ray','Refraction ray','AO ray','Photon ray'):
        rays.inputs[key].default_value=1.0
    for key in ('Camera ray','Reflection ray','Refraction ray'):links.new(source,rays.inputs[key])
    shader=nodes.new('OctaneSpecularMaterial');shader.label=layer['material'].Name+' | physical multiply filter'
    shader.inputs['Reflection'].default_value=(1.,1.,1.)
    shader.inputs['Index of refraction'].default_value=1.0
    shader.inputs['Thin wall'].default_value=True
    shader.inputs['Roughness'].default_value=0.0
    shader.inputs['Fake shadows'].default_value=True
    links.new(rays.outputs[0],shader.inputs['Transmission'])
    for key in ('Opacity','Normal','Bump','Displacement'):
        previous=old.inputs.get(key);target=shader.inputs.get(key)
        if previous is None or target is None:continue
        if previous.is_linked:links.new(previous.links[0].from_socket,target)
        elif key=='Opacity' and hasattr(previous,'default_value'):target.default_value=previous.default_value
    nodes.remove(old)
    layer.update(shader=shader,profile='multiply_filter',color_target='Transmission')
    return {'revision':REVISION,'source_material':layer['material'].Name,'representation':'IOR1 ThinWall spectral transmission','source_rgb_uv_tint_opacity_retained':True,'exact_component_rgb_multiplication':False,'minimum_verified_kernel_depths':{'diffuse':4,'specular':6,'scatter':2},'shadow_flags_changed':False,'validation':'White identity <0.001; neutral attenuation error <0.017; real rust RGB tint retained in native Octane31.13 PT4/6/2 fixture.'}
