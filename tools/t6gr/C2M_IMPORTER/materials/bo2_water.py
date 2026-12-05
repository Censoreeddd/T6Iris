"""Cargo cod7watershore: original three moving normal bands in source units.

The raster shader's depth/foam and runtime Gerstner uniforms are not exported.
Native GGX/refraction is a physical approximation, not the baked game probe.
"""
import json,math
import bpy
from .source_semantics import source_vector
from . import octane_controls

NAMES={'water_ocean_mp_dockside','water_ocean_mp_dockside_distant'}
UV_NAME='C2M Cargo ocean world XY'

def uv_parameters(control,rate,seconds):
    kx,ky,dx,dy=control
    # Dedicated UV is source world(X,Y), no geometry V flip. Image sampling V
    # must be1-gameV; a negative texture-V scale handles image row convention.
    return (1/kx,-1/ky),(-seconds*rate*dx/kx,(1-seconds*rate*dy)/ky)

def matches(source):
    return getattr(source,'SourceName',source.Name) in NAMES and source.TechSet=='cod7watershore'

def build(nodes,links,shader,source,resolver,options,issues,flip_normal_y=True):
    from .octane_bo2 import _normal_math,_enum
    name=getattr(source,'SourceName',source.Name)
    textures={t.TexType.lower():t.Name for t in source.Textures}
    for key in ('normalmaplo','normalmaphi'):
        if key not in textures or not resolver.resolve(textures[key]):raise FileNotFoundError('Original Cargo water normal missing: '+str(textures.get(key,key)))
    projection=nodes.new('OctaneMeshUVProjection');projection.label='Cargo ocean world XY (configured after geometry)'
    projection.inputs['UV set'].default_value=1;projection['c2m_water_world_uv']=True
    scroll=source_vector(source,'normalUVscroll_0123',4);strength=source_vector(source,'normalScaleLoHi',4)
    if not scroll or not strength:raise ValueError('Original Cargo water normal constants missing')
    scene=bpy.context.scene
    bands=[];inputs=[]
    for index,role,rate in ((0,'normalmaplo',scroll[0]),(2,'normalmaphi',scroll[2]),(3,'normalmaphi',scroll[3])):
        control=source_vector(source,'normalUVcontrol'+str(index),4)
        if not control or min(control[:2])<=0:raise ValueError('Invalid source water normal UV control')
        kx,ky,dx,dy=control
        transform=nodes.new('OctaneUVTilingAndOffset');transform.name='Cargo ocean UV band'+str(index);transform.label='Original ocean normal band'+str(index)
        transform.inputs['UV tiling'].default_value=uv_parameters(control,rate,0)[0]
        # Simple arithmetic scene-property drivers are unbounded and survive a
        # later T6GR FPS/range change. No external scripts or Python callbacks.
        zero=uv_parameters(control,rate,0)[1];one=uv_parameters(control,rate,1)[1]
        for axis in range(2):
            curve=transform.inputs['UV offset'].driver_add('default_value',axis)
            driver=curve.driver;driver.type='SCRIPTED'
            for variable,path in (('fps','render.fps'),('base','render.fps_base')):
                item=driver.variables.new();item.name=variable;item.type='SINGLE_PROP';item.targets[0].id_type='SCENE';item.targets[0].id=scene;item.targets[0].data_path=path
            driver.expression=f'{zero[axis]!r}+(frame-1)*base/fps*{one[axis]-zero[axis]!r}'
        path=resolver.resolve(textures[role]);image=nodes.new('OctaneRGBImage');image.label='Original '+role+' band'+str(index)
        octane_controls.assign_image(image,bpy.data.images.load(path,check_existing=True));image.a_filename=path;image.a_initial_color_space_selected=True
        image.inputs['Color space'].ocio_color_space_name=' Non-Color data'
        links.new(projection.outputs[0],image.inputs['Projection']);links.new(transform.outputs[0],image.inputs['UV transform'])
        raw=image.outputs[0]
        if options.get('cargo_water_export_green_inverted',True):
            restore=nodes.new('OctaneChannelInverter');restore.label='Restore original BC5 green from C2M TGA band'+str(index);restore.inputs['Invert green channel'].default_value=True;links.new(raw,restore.inputs['Input']);raw=restore.outputs[0]
        scale,bias=(strength[0],strength[1]) if index==0 else (strength[2],strength[3])
        value=_normal_math(nodes,links,'Multiply',raw,(scale,scale,0),'Source ocean RG strength band'+str(index))
        # Bias is negative; subtract positive constants so RGB values never clamp.
        value=_normal_math(nodes,links,'Subtract',value,(-bias,-bias,0),'Source ocean signed RG band'+str(index))
        inputs.append(value);bands.append(dict(index=index,scale=list(control[:2]),scroll_uv_per_second=[rate*dx,rate*dy],source_image=path))
    combined=_normal_math(nodes,links,'Add',inputs[0],inputs[1],'Ocean low plus high2')
    combined=_normal_math(nodes,links,'Add',combined,inputs[2],'Ocean plus high3')
    combined=_normal_math(nodes,links,'Add',combined,(0,0,1),'Ocean source tangent Z1')
    normal=nodes.new('OctaneUnaryMathOperation');normal.label='Normalize original three-band ocean normal'
    if hasattr(normal,'a_texture_value_type_enum'):normal.a_texture_value_type_enum='vector3'
    _enum(normal.inputs['Operation'],'Normalize');links.new(combined,normal.inputs['Argument'])
    encoded=_normal_math(nodes,links,'Add',normal.outputs[0],(1,1,1),'Ocean encode signed normal')
    encoded=_normal_math(nodes,links,'Multiply',encoded,(.5,.5,.5),'Ocean encode normal RGB')
    if options.get('cargo_water_world_y_flip',False):
        inverse=nodes.new('OctaneChannelInverter');inverse.label='Explicit ocean world-normal Y override';inverse.inputs['Invert green channel'].default_value=True;links.new(encoded,inverse.inputs['Input']);encoded=inverse.outputs[0]
    links.new(encoded,shader.inputs['Normal'])
    shader.inputs['BSDF model'].default_value='GGX (energy preserving)';shader.inputs['Metallic'].default_value=0
    shader.inputs['Albedo'].default_value=(0,0,0);shader.inputs['Transmission type'].default_value='Specular'
    clear=nodes.new('OctaneRGBColor');clear.a_value=(1,1,1);clear.label='Water transmission (no invented blue tint)';links.new(clear.outputs[0],shader.inputs['Transmission'])
    control=source_vector(source,'controlVar0',4)
    f0=control[2];ior=(1+math.sqrt(f0))/(1-math.sqrt(f0));primary=math.sqrt(2/(control[0]+2))
    shader.inputs['Dielectric IOR'].default_value=float(options.get('water_ior',ior))
    explicit=options.get('water_roughness_explicit',False)
    rough=float(options.get('water_roughness',primary)) if explicit else primary
    shader.inputs['Roughness'].default_value=rough;shader.inputs['Specular'].default_value=1
    density=float(options.get('cargo_water_absorption_distance',0))
    if density>0:
        # Optional half-space approximation only; depth tint isn't measured optical data.
        shallow=source_vector(source,'waterColorShallow',3);delta=source_vector(source,'waterColorDeepDelta',3)
        coefficients=[-math.log(max(.0001,min(.9999,a+b)))/density for a,b in zip(shallow,delta)]
        maximum=max(coefficients);medium=nodes.new('OctaneAbsorption');medium.label='Optional source-color absorption approximation'
        medium.inputs['Density'].default_value=maximum;medium.inputs['Absorption'].default_value=tuple(v/maximum for v in coefficients);medium.inputs['Invert absorption'].default_value=False;links.new(medium.outputs[0],shader.inputs['Medium'])
    from .bo2_water_color import apply as restore_source_body
    color_report=restore_source_body(nodes,links,shader,source,resolver,options)
    report=dict(source=name,normal_bands=bands,source_f0=f0,ior=shader.inputs['Dielectric IOR'].default_value,
        source_primary_roughness=primary,roughness=rough,absorption_reference_distance=density,animation='Unbounded simple drivers using current scene FPS/base, fixed timeline origin1',
        retained_source_textures=[dict(role=t.TexType,name=t.Name,resolved_path=resolver.resolve(t.Name)) for t in source.Textures],
        retained_source_settings=dict(source.Settings),
        world_basis='UV=gameWorldXY; negative textureV handles image origin; exporterG restored before world-normal reconstruction; no generic finalgreen inversion',
        color_composition=color_report,
        limits=['Runtime Gerstner vertex waves unavailable','Screen-depth/shore foam and scattering not reconstructed','Physical live reflections replace baked game reflection probe','Capture does not preserve absolute gameTime; source scroll speed uses scene-relative phase'])
    shader['c2m_water_source']=name;shader['c2m_water_recipe']=json.dumps(report)
    issues.emit('material_approximation','Original Cargo ocean normal textures, world scales and source scroll restored; native GGX/refraction approximates source water. Runtime Gerstner and depth/foam effects remain source-data limits.',material=name,severity='WARNING')
    return dict(shader=shader,profile='water_surface',color_target='Albedo',alpha=None,material=source,projection=projection,surface_report=None)

def configure_scene(scene,collection=None):
    objects=list(collection.all_objects) if collection else list(scene.objects)
    water=[ob for ob in objects if ob.type=='MESH' and any(m and m.node_tree and any(n.get('c2m_water_source') for n in m.node_tree.nodes) for m in ob.data.materials)]
    if not water:return []
    target=max(len(ob.data.uv_layers) for ob in water)+1
    existing=[ob.data.uv_layers.find(UV_NAME) for ob in water]
    if all(index>=0 for index in existing) and len(set(existing))==1:target=existing[0]+1
    if target>10:raise ValueError('Cargo water requires a free native UV set(up to10)')
    report=[]
    for ob in water:
        if ob.data.users>1:ob.data=ob.data.copy()
        original_active=next((layer.name for layer in ob.data.uv_layers if layer.active_render),None)
        ob['c2m_water_original_render_uv']=original_active or ''
        while len(ob.data.uv_layers)<target:ob.data.uv_layers.new(name=UV_NAME if len(ob.data.uv_layers)==target-1 else 'Cargo water UV padding')
        uv=ob.data.uv_layers[target-1];uv.name=UV_NAME;uv.active_render=True
        for loop in ob.data.loops:
            p=ob.matrix_world@ob.data.vertices[loop.vertex_index].co
            uv.data[loop.index].uv=(p.x/.0254,p.y/.0254)
        for material in ob.data.materials:
            if not material or not material.node_tree:continue
            for n in material.node_tree.nodes:
                if n.get('c2m_water_world_uv'):n.inputs['UV set'].default_value=target
        report.append(dict(object=ob.name,uv_set=target,loops=len(ob.data.loops),original_render_uv=original_active,
            original_uv_layers_retained=True,world_units='Original COD inches; Blender meters divided by0.0254',
            tangent_basis='Render UV uses dedicated positive worldXY basis for the reconstructed world-normal; UV editor selection and original layer values remain intact'))
    return report
