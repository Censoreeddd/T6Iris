"""Verified Cargo source channels, with an explicit optional damp-floor finish.

Only names AND compact techniques listed in cargo_surface_profiles.json qualify.
No metalness/rust mask is invented; source color, specular and gloss supply wear.
"""
import json
from pathlib import Path
from functools import lru_cache

@lru_cache(maxsize=1)
def profiles():
    return json.loads((Path(__file__).parent/'cargo_surface_profiles.json').read_text())

def match(source):
    name=getattr(source,'SourceName',source.Name)
    entry=profiles()['profiles'].get(name)
    return entry if entry and entry['techset']==source.TechSet else None

def math_node(nodes,links,operation,a,b,label):
    n=nodes.new('OctaneBinaryMathOperation');n.label=label
    short=operation.rsplit('|',1)[-1]
    for candidate in (operation,short,'Functions|'+short,'Comparison|'+short):
        try:n.inputs['Operation'].default_value=candidate;break
        except (TypeError,ValueError):pass
    else:raise ValueError('Unsupported native math operation '+operation)
    for value,socket in ((a,n.inputs['Argument A']),(b,n.inputs['Argument B'])):
        if hasattr(value,'is_output'):links.new(value,socket)
        else:
            c=nodes.new('OctaneGreyscaleColor');c.a_value=value;c.label=label+' constant';links.new(c.outputs[0],socket)
    return n.outputs[0]

def _square_image(nodes,links,image,label):
    destinations=[l.to_socket for l in list(image.outputs[0].links)]
    image.inputs['Color space'].ocio_color_space_name=' Non-Color data'
    square=math_node(nodes,links,'Multiply',image.outputs[0],image.outputs[0],label)
    for destination in destinations:links.new(square,destination)
    return square

def _ior_from_f0(nodes,links,shader,f0):
    channels=[]
    for i in range(3):
        n=nodes.new('OctaneChannelPicker');n.label='Source F0 channel'+str(i)
        n.inputs['Conversion'].default_value='No conversion';n.inputs['Channel'].default_value=str(i+1)
        links.new(f0,n.inputs['Input']);channels.append(n.outputs[0])
    op=lambda k,a,b,label:math_node(nodes,links,k,a,b,label)
    maximum=op('Maximum value',op('Maximum value',channels[0],channels[1],'Source F0 maxRG'),channels[2],'Source F0 maxRGB')
    safe=op('Maximum value',maximum,.000001,'Safe source F0 normalization')
    capped=op('Minimum value',safe,(9/11)**2,'Native IOR10 source F0 limit')
    root=op('Exponential [a^b]',capped,.5,'sqrt source F0')
    ior=op('Divide',op('Add',1,root,'IOR numerator'),op('Subtract',1,root,'IOR denominator'),'Source F0 equivalent dielectric IOR')
    tint=op('Divide',f0,safe,'Source F0 normalized specular tint')
    links.new(ior,shader.inputs['Dielectric IOR']);links.new(tint,shader.inputs['Specular'])

def _source_roughness(nodes,links,gloss):
    op=lambda k,a,b,label:math_node(nodes,links,k,a,b,label)
    exponent=op('Exponential [a^b]',2,op('Multiply',gloss,13,'Verified map gloss exponent13'),'Verified map Blinn exponent')
    alpha2=op('Divide',2,op('Add',exponent,2,'Blinn GGX normalization'),'Equivalent GGX roughness squared')
    return op('Exponential [a^b]',alpha2,.5,'Source gloss converted to GGX roughness')

def _same_projection(node,projection):
    socket=node.inputs.get('Projection')
    return bool(socket and socket.is_linked and socket.links[0].from_node==projection)

def _damp(nodes,links,shader,gloss):
    op=lambda k,a,b,label:math_node(nodes,links,k,a,b,label)
    # Explicit art direction: a thin water-like finish, not uniform chrome.
    coverage=op('Add',.25,op('Multiply',gloss,.65,'Damp coverage source-gloss variation'),'Optional damp-floor coverage') if gloss is not None else None
    if coverage is not None:links.new(coverage,shader.inputs['Coating'])
    else:shader.inputs['Coating'].default_value=(.65,.65,.65)
    shader.inputs['Coating IOR'].default_value=1.333
    if gloss is not None:
        rough=op('Add',.03,op('Multiply',op('Subtract',1,gloss,'Damp inverse source gloss'),.07,'Damp reflection variation'),'Optional damp coating roughness')
        links.new(rough,shader.inputs['Coating roughness'])
    else:shader.inputs['Coating roughness'].default_value=.07
    normal=shader.inputs['Normal']
    if normal.is_linked:
        flat=nodes.new('OctaneRGBColor');flat.a_value=(.5,.5,1);flat.label='Damp film flat tangent normal'
        mix=nodes.new('OctaneMixTexture');mix.label='Damp film retains15percent surface normal';mix.inputs['Amount'].default_value=.15
        links.new(flat.outputs[0],mix.inputs['First texture']);links.new(normal.links[0].from_socket,mix.inputs['Second texture']);links.new(mix.outputs[0],shader.inputs['Coating normal'])
    albedo=shader.inputs['Albedo']
    if albedo.is_linked:
        dark=op('Multiply',albedo.links[0].from_socket,.85,'Optional damp-floor subtle darkening')
        links.new(dark,albedo)

def apply(nodes,links,shader,source,projection,options=None):
    options=options or {}
    if not options.get('cargo_source_surface',True):return None
    if options.get('game','black_ops_2')!='black_ops_2':return None
    entry=match(source)
    if not entry:return None
    if shader.inputs['Transmission'].is_linked:return None
    damp=options.get('cargo_floor_finish','SOURCE')=='DAMP' and entry['family']=='floor'
    if shader.get('c2m_source_surface_revision'):
        if damp and not shader.get('c2m_damp_floor'):
            gloss=next((n.outputs[0] for n in nodes if n.bl_idname=='OctaneAlphaImage' and 'gloss' in n.label.lower() and _same_projection(n,projection)),None)
            _damp(nodes,links,shader,gloss);shader['c2m_damp_floor']=True
        return dict(name=entry['name'],family=entry['family'],already_applied=True,damp=damp)
    images=[n for n in nodes if n.bl_idname=='OctaneRGBImage' and _same_projection(n,projection)]
    color=next((n for n in images if n.label.split(':',1)[0].lower() in ('colormap','colorgloss')),None)
    specular=next((n for n in images if n.label.split(':',1)[0].lower()=='specularmap'),None)
    gloss_node=next((n for n in nodes if n.bl_idname=='OctaneAlphaImage' and 'gloss' in n.label.lower() and _same_projection(n,projection)),None)
    shader.inputs['BSDF model'].default_value='GGX (energy preserving)'
    shader.inputs['Metallic'].default_value=0
    if color is not None:_square_image(nodes,links,color,'Verified source map base RGB squared')
    allow_ior=bool(options.get('cargo_surface_allow_ior',True))
    paint_scale=1.0
    if specular is not None and allow_ior:
        _square_image(nodes,links,specular,'Verified source map specular RGB squared')
        f0=shader.inputs['Specular'].links[0].from_socket
        if entry['family']=='container':
            paint_scale=float(options.get('cargo_container_reflectivity_scale',.25))
            if not 0<paint_scale<=1:raise ValueError('Container reflectivity calibration must be in(0,1]')
            f0=math_node(nodes,links,'Multiply',f0,paint_scale,'Physical painted-container F0 calibration')
        _ior_from_f0(nodes,links,shader,f0)
    elif specular is None:
        # ColorGloss shader has F0=.04; do not treat albedo as a metalness map.
        shader.inputs['Dielectric IOR'].default_value=1.5
        shader.inputs['Specular'].default_value=1 if gloss_node is not None else 0
    gloss=gloss_node.outputs[0] if gloss_node else None
    if gloss is not None:
        rough=_source_roughness(nodes,links,gloss)
        socket=shader.inputs['Roughness']
        control=socket.links[0].from_node if socket.is_linked else None
        if control and control.bl_idname=='OctaneColorCorrection':links.new(rough,control.inputs['Input'])
        else:links.new(rough,socket)
    if damp:_damp(nodes,links,shader,gloss)
    shader['c2m_source_surface_revision']=2;shader['c2m_damp_floor']=damp
    shader['c2m_container_f0_calibration']=paint_scale
    shader['c2m_surface_reference_note']='Source world/model RGB-square and2^(13alpha) verified in Cargo shaders; native GGX approximation. Separate-spec painted containers use F0x0.25 physical-paint calibration, preserving pixel variation without inventing a metalness/rust mask. Damp coating is an explicit creative override.'
    return dict(name=entry['name'],family=entry['family'],techset=source.TechSet,raw_rgb_squared=color is not None,
        source_f0_ior=specular is not None and allow_ior,layered_f0_deferred=specular is not None and not allow_ior,
        source_gloss=gloss is not None,damp=damp,container_f0_calibration=paint_scale,native_render_validated=False)
