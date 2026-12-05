"""Restore Cargo's opaque water-body composition from original shader data."""
import bpy
from . import octane_controls
from .source_semantics import source_vector
from .bo2_surface import math_node

def apply(nodes,links,shader,source,resolver,options):
    from .octane_bo2 import _enum
    def op(kind,a,b,label):return math_node(nodes,links,kind,a,b,label)
    def rgb(value,label):
        maximum=max(1.,max(value));n=nodes.new('OctaneRGBColor');n.label=label;n.a_value=tuple(max(0,v)/maximum for v in value)
        return op('Multiply',n.outputs[0],maximum,label+' source scale') if maximum>1 else n.outputs[0]
    def mix(a,b,amount,label):
        n=nodes.new('OctaneMixTexture');n.label=label;links.new(a,n.inputs['First texture']);links.new(b,n.inputs['Second texture']);links.new(amount,n.inputs['Amount']);return n.outputs[0]
    def picker(value,channel,label):
        n=nodes.new('OctaneChannelPicker');n.label=label;n.inputs['Channel'].default_value=str(channel);n.inputs['Conversion'].default_value='No conversion';links.new(value,n.inputs['Input']);return n.outputs[0]
    def image(role,projection,alpha=False,transform=None):
        texture=next(t for t in source.Textures if t.TexType.lower()==role)
        path=resolver.resolve(texture.Name)
        if not path:raise FileNotFoundError('Original Cargo ocean color asset missing: '+texture.Name)
        n=nodes.new('OctaneAlphaImage' if alpha else 'OctaneRGBImage');n.label='Original ocean '+role+(' alpha' if alpha else '')
        octane_controls.assign_image(n,bpy.data.images.load(path,check_existing=True));n.a_filename=path;n.a_initial_color_space_selected=True
        n.inputs['Color space'].ocio_color_space_name=' Non-Color data';links.new(projection.outputs[0],n.inputs['Projection'])
        if transform:links.new(transform.outputs[0],n.inputs['UV transform'])
        return n.outputs[0],path
    control_uv=nodes.new('OctaneMeshUVProjection');control_uv.label='Original ocean control-map UV';control_uv.inputs['UV set'].default_value=1
    control,control_path=image('controlmap',control_uv)
    depth=picker(control,2,'Original ocean depth control G')
    coverage,_=image('controlmap',control_uv,alpha=True)
    shallow=source_vector(source,'waterColorShallow',3);delta=source_vector(source,'waterColorDeepDelta',3)
    scatter=source_vector(source,'waterColorShallowScatter',3);scatter_delta=source_vector(source,'waterColorDeepScatterDelta',3)
    deep=tuple(a+b for a,b in zip(shallow,delta));deep_scatter=tuple(a+b for a,b in zip(scatter,scatter_delta))
    body=mix(rgb(shallow,'Source shallow water RGB'),rgb(deep,'Source deep water RGB'),depth,'Source depth-driven water color')
    diffuse=mix(rgb(scatter,'Source shallow scatter RGB'),rgb(deep_scatter,'Source deep scatter RGB'),depth,'Source depth-driven scatter color')
    # Native normal/ray utilities use the same World basis, avoiding a second
    # tangent conversion of the already reconstructed wave normal.
    normal=nodes.new('OctaneNormal');normal.inputs['Normal type'].default_value='Shading';normal.inputs['Coordinate system'].default_value='World'
    ray=nodes.new('OctaneRayDirection');ray.inputs['View direction'].default_value=False;ray.inputs['Coordinate system'].default_value='World'
    dot=nodes.new('OctaneBinaryMathOperation');dot.a_texture_value_type_enum='vector3';_enum(dot.inputs['Operation'],'Dot product');dot.label='Ocean shading normal dot view';links.new(normal.outputs[0],dot.inputs['Argument A']);links.new(ray.outputs[0],dot.inputs['Argument B'])
    clamp=nodes.new('OctaneClampTexture');clamp.label='Ocean clamped N dot V';links.new(dot.outputs[0],clamp.inputs['Input texture'])
    control0=source_vector(source,'controlVar0',4);f0=control0[2]
    fresnel=op('Add',f0,op('Multiply',op('Exponential [a^b]',op('Subtract',1,clamp.outputs[0],'Ocean1-NdotV'),5,'Source Schlick power5'),1-f0,'Source Fresnel complement'),'Source ocean Fresnel')
    body=mix(diffuse,body,fresnel,'Source view-dependent water body')
    world_uv=next(n for n in nodes if n.get('c2m_water_world_uv'))
    shore=source_vector(source,'shoreUVcontrol',4)
    transform=nodes.new('OctaneUVTilingAndOffset');transform.label='Original underwater shore-map world scale'
    transform.inputs['UV tiling'].default_value=(1/shore[0],-1/shore[1]);transform.inputs['UV offset'].default_value=(-shore[2]/shore[0],(1-shore[3])/shore[1])
    shore_rgb,shore_path=image('shoremap',world_uv,transform=transform)
    shore_linear=op('Multiply',shore_rgb,shore_rgb,'Original shore RGB squared')
    shore_tinted=mix(shore_linear,op('Multiply',shore_linear,
        mix(rgb(shallow,'Source shore shallow RGB'),rgb(deep,'Source shore deep RGB'),depth,'Source shore depth tint'),
        'Source underwater shore tint'),coverage,'Source control-A underwater tint blend')
    combined=mix(shore_tinted,body,coverage,'Source control-A shore versus water-body blend')
    ambient=source_vector(source,'customLightmapShadowColor',3)
    combined=op('Multiply',combined,rgb(ambient,'Original ocean ambient-shadow RGB'),'Source ocean colored body ambient term')
    for socket_name in ('Transmission','Medium'):
        for link in list(shader.inputs[socket_name].links):links.remove(link)
    black=nodes.new('OctaneRGBColor');black.label='Opaque game water: zero transmission';black.a_value=(0,0,0)
    links.new(black.outputs[0],shader.inputs['Transmission'])
    links.new(combined,shader.inputs['Albedo'])
    shader['c2m_water_color_model']='Opaque source control/depth/scatter/shore composition; live native Fresnel reflection approximation. No clear under-surface rays.'
    return dict(model=shader['c2m_water_color_model'],source_control=control_path,source_shore=shore_path,
        shallow_rgb=shallow,deep_rgb=deep,scatter_shallow_rgb=scatter,scatter_deep_rgb=deep_scatter,
        source_ambient_shadow_rgb=ambient,transmission=False,
        limits=['Live reflection replaces original RGB-squared baked probe x15/15.5/15','Native lighting approximates source ambient/direct-light combination','Normal-based shore-map distortion and screen-space foam remain unimplemented'])
