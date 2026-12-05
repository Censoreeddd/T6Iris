import bpy,bmesh
import os
import array
from math import *
from mathutils import *
from .materials.basic import *
from .materials.node_compat import add_group_socket

try:
    from .materials import octane_bo2
except ImportError:
    octane_bo2 = None

def createMap(c2m_map, image_path, settings):
    """
    General functions used to create a map
    """
    if settings.material_type == 'Octane Universal':
        from .server_runtime import ensure_ready
        ensure_ready()
    import hashlib, copy
    from .diagnostics import ImportDiagnostics
    diagnostics = getattr(settings, 'diagnostics', None) or ImportDiagnostics(getattr(settings,'source_path',c2m_map.Name))
    settings.diagnostics = diagnostics
    diagnostics.counts['source_file_version'] = getattr(c2m_map,'FileVersion',1)
    if getattr(c2m_map,'EntityInstances',None):
        entity_text=bpy.data.texts.new('C2M '+c2m_map.Name+' source entities')
        entity_text.write(getattr(c2m_map,'EntityText',''))
        diagnostics.record('retained_entity_data','Entity model placements are retained in source metadata; only explicit static/dynamic placements are instantiated to avoid duplicate map props.',severity='INFO',count=len(c2m_map.EntityInstances))
    use_octane = settings.material_type == 'Octane Universal'
    material_options = dict(getattr(settings,'material_options',{}))
    material_options['emission_policy_revision'] = '0.3.3'
    material_options.update(game=c2m_map.Version,source_id=getattr(settings,'source_path',c2m_map.Name))
    material_options.update(scene_fps=bpy.context.scene.render.fps/bpy.context.scene.render.fps_base,scene_frame_start=bpy.context.scene.frame_start)
    from .materials.material_utils import begin_import, source_signature, uv_name
    material_options['resolver']=begin_import(image_path)
    from .materials.library import MaterialLibrary
    file_signature=source_signature(list(c2m_map.Materials.values()),settings.material_type,image_path,settings.normal_y,material_options)
    namespace='C2M_'+hashlib.sha256((file_signature+'|'+str(os.path.getmtime(material_options['source_id']) if os.path.isfile(material_options['source_id']) else '')).encode()).hexdigest()[:12]+'::'
    standard_names={name:'C2M_B_'+namespace[4:16]+'_'+hashlib.sha256(name.encode()).hexdigest()[:10] for name in c2m_map.Materials}
    custom_library=MaterialLibrary(getattr(settings,'material_library',''),use_octane,material_options['resolver'],diagnostics,standard_names)
    standard_map={}
    for name,material in c2m_map.Materials.items():
        clone=copy.copy(material);clone.Name=standard_names[name];clone.SourceName=name;standard_map[clone.Name]=clone
    standard_materials={m.get('c2m_standard_cache_key'):m for m in bpy.data.materials if m.get('c2m_standard_cache_key')}
    def NormalFlipYNodeGroup():
        # Create a group
        node_group = bpy.data.node_groups.new("DirectXNormalMap", 'ShaderNodeTree')
        nodes = node_group.nodes
        links = node_group.links
        # Create input/output nodes
        group_inputs = nodes.new('NodeGroupInput')
        group_inputs.location = (0, -250)
        group_outputs = nodes.new('NodeGroupOutput')
        group_outputs.location = (600, -250)
        add_group_socket(node_group, 'INPUT', 'NodeSocketColor', 'DirectXNormal')
        add_group_socket(node_group, 'OUTPUT', 'NodeSocketColor', 'Normal')

        # Separate DX Normal
        sepRGB_node = nodes.new('ShaderNodeSeparateColor')
        sepRGB_node.location = (150, -250)
        links.new(group_inputs.outputs[0], sepRGB_node.inputs[0])
        # Invert node for Y channel
        node_invert = nodes.new('ShaderNodeInvert')
        node_invert.location = (250, 0)
        links.new(sepRGB_node.outputs[1], node_invert.inputs[1])
        # Make new RGB with inverted Y
        combRGB_node = nodes.new('ShaderNodeCombineColor')
        node_invert.location = (450, -250)
        links.new(sepRGB_node.outputs[0], combRGB_node.inputs[0])
        links.new(node_invert.outputs[0], combRGB_node.inputs[1])
        links.new(sepRGB_node.outputs[2], combRGB_node.inputs[2])
        links.new(combRGB_node.outputs[0], group_outputs.inputs[0])
    def createMesh(meshObject, parent, map_materials, game, source_index=0):
        meshCollection = bpy.data.collections.new(meshObject.Name or 'Unnamed source model')
        parent.children.link(meshCollection)
        for surface_index, surface in enumerate(meshObject.Surfaces):
            if not surface.Materials or any(name not in map_materials for name in surface.Materials):
                diagnostics.record('invalid_material_reference', 'Surface references no usable source material', severity='ERROR', model=meshObject.Name, surface=surface.Name, materials=surface.Materials)
                continue
            with diagnostics.measure('geometry'):
                surf_sortkey = map_materials[surface.Materials[0]].SortKey
                faces=[]; used={}
                for face_index, face in enumerate(surface.Faces):
                    if len(face)!=3 or len(set(face))!=3 or any(i<0 or i>=len(meshObject.Vertices) for i in face):
                        diagnostics.record('invalid_face', 'Invalid triangle omitted', severity='ERROR', model=meshObject.Name, surface=surface.Name, face=face_index)
                        continue
                    for index in face:
                        if index not in used: used[index]=len(used)
                    faces.append(tuple(used[i] for i in face))
                if not faces:
                    diagnostics.record('empty_surface', 'No usable triangles', severity='ERROR', model=meshObject.Name, surface=surface.Name)
                    continue
                indices=list(used)
                vertices=[]
                for i in indices:
                    vertex=[inch2meter(v) for v in meshObject.Vertices[i]]
                    if surf_sortkey>0:
                        normal=meshObject.Normals[i]
                        # Preserve the established decal placement independently of renderer.
                        vertex=[v+0.025-surf_sortkey*normal[k]*0.001 for k,v in enumerate(vertex)]
                    vertices.append(vertex)
                data=bpy.data.meshes.new(surface.Name)
                data.from_pydata(vertices, [], faces)
                obj=bpy.data.objects.new(surface.Name,data)
                # C2M supplies static geometry. Do not inherit a user-wide
                # Reshapable default and resend the map as deforming geometry.
                if hasattr(obj, 'octane'):
                    obj.octane.object_mesh_type = 'Scatter'
                else:
                    obj['octane'] = {'object_mesh_type': 'Scatter'}
                obj['c2m_source_model_index']=source_index
                obj['c2m_source_surface_index']=surface_index
                obj['c2m_source_model_name']=meshObject.Name
                obj['c2m_source_surface_name']=surface.Name
                meshCollection.objects.link(obj)
                source_loops=[indices[loop.vertex_index] for loop in data.loops]
                for layer_index, material_name in enumerate(surface.Materials):
                    layer_name=standard_names.get(material_name,material_name) if not use_octane else uv_name(material_name)
                    layer=data.uv_layers.new(name=layer_name)
                    values=[];reported_invalid=set()
                    for i in source_loops:
                        if i>=len(meshObject.UVs) or layer_index>=len(meshObject.UVs[i]):
                            raise ValueError('Missing UV layer %d on %s/%s vertex %d' % (layer_index,meshObject.Name,surface.Name,i))
                        source_uv=meshObject.UVs[i][layer_index]
                        repaired=list(source_uv)
                        for component,value in enumerate(source_uv):
                            if not isfinite(value):
                                primary=meshObject.UVs[i][0][component]
                                repaired[component]=primary if isfinite(primary) else 0.0
                                diagnostics.counts['uv_components_repaired']=diagnostics.counts.get('uv_components_repaired',0)+1
                        if repaired!=list(source_uv):
                            diagnostics.counts['uv_corners_repaired']=diagnostics.counts.get('uv_corners_repaired',0)+1
                            if i not in reported_invalid:
                                diagnostics.record('invalid_source_uv','Nonfinite source UV component replaced with corresponding primary UV component, or zero if primary is invalid; valid components preserved',severity='ERROR',model=meshObject.Name,surface=surface.Name,layer=layer_index,material=material_name,source_vertex=i,source_uv=[v if isfinite(v) else str(v) for v in source_uv],render_uv=repaired)
                                reported_invalid.add(i)
                        values.extend(repaired)
                    layer.data.foreach_set('uv',values)
                color=data.color_attributes.new(name='c2m_blend_weights',type='FLOAT_COLOR',domain='CORNER')
                values=[];alpha=[]
                for i in source_loops:
                    rgba=tuple(meshObject.Colors[i]) if i<len(meshObject.Colors) else (1.0,1.0,1.0,1.0)
                    values.extend(rgba);alpha.append(rgba[3])
                color.data.foreach_set('color',values)
                data.color_attributes.active_color=color
                attr=data.attributes.new('c2m_blend_weights_alpha','FLOAT','CORNER')
                attr.data.foreach_set('value',alpha)
                data.polygons.foreach_set('use_smooth',[True]*len(data.polygons))
                # Keep independent corner normal spaces, as in the original
                # triangle-separated importer. Shared smooth fans can collapse
                # valid source normals on folded/back-to-back game surfaces.
                # Indexed positions stay shared; supplied normals retain the
                # original smooth shading across these normal-space boundaries.
                sharp=data.attributes.get('sharp_edge') or data.attributes.new('sharp_edge','BOOLEAN','EDGE')
                sharp.data.foreach_set('value',[True]*len(data.edges))
                normals=[meshObject.Normals[i] for i in source_loops]
                data.normals_split_custom_set(normals)
                data.update()
                diagnostics.counts['surfaces_created']=diagnostics.counts.get('surfaces_created',0)+1
                diagnostics.counts['triangles_created']=diagnostics.counts.get('triangles_created',0)+len(data.polygons)
                diagnostics.counts['vertices_created']=diagnostics.counts.get('vertices_created',0)+len(data.vertices)
            if settings.import_materials:
                with diagnostics.measure('materials'):
                    if use_octane:
                        material=octane_bo2.create_material(surface.Materials,map_materials,image_path,settings.normal_y,'c2m_blend_weights',options=material_options,diagnostics=diagnostics,profiler=diagnostics)
                    else:
                        names=[standard_names[name] for name in surface.Materials]
                        key='::'.join(names[:1] if settings.material_type=='simple (Wavefront OBJ)' else names)
                        material=standard_materials.get(key)
                        if material is None:
                            if settings.material_type=='simple (Wavefront OBJ)':
                                name=names[0]
                                material=bpy.data.materials.get(name)
                                if material is None:
                                    createBasicMaterial(standard_map[name],image_path,settings.normal_y,diagnostics,diagnostics,material_options)
                                    material=bpy.data.materials.get(name)
                            else:
                                material=bpy.data.materials.get(key)
                                if material is None:
                                    if game in ('black_ops_2','black_ops'):
                                        material=createMaterial(names,standard_map,options=material_options,diagnostics=diagnostics)
                                    elif game in ('modern_warfare_rm','world_war_2','infinite_warfare','modern_warfare_4','advanced_warfare','modern_warfare_2_rm'):
                                        material=createMaterial(names,standard_map)
                                    else:
                                        source_material=standard_map[names[0]]
                                        if 'emissive' in source_material.TechSet and 'lit' not in source_material.TechSet and game=='black_ops_3':
                                            createEmissiveMaterial(source_material)
                                        else:createMaterial(source_material)
                                        material=bpy.data.materials.get(names[0])
                            if material is None:raise RuntimeError('Material construction failed: '+key)
                            material['c2m_standard_cache_key']=key
                            material['c2m_source_materials']='::'.join(surface.Materials)
                            material.name='C2M Blender '+hashlib.sha256(key.encode()).hexdigest()[:12]+' '+surface.Materials[0][:24]
                            standard_materials[key]=material
                    data.materials.append(material)
                    custom_material=custom_library.material_for(surface.Materials,map_materials)
                    if custom_material is not None:
                        data.materials[0]=custom_material
                    if not material.node_tree or not any(n.bl_idname in ('OctaneUniversalMaterial','OctaneSpecularMaterial','ShaderNodeBsdfPrincipled') for n in material.node_tree.nodes):
                        diagnostics.record('unusable_material','Surface material has no usable shader',severity='ERROR',surface=surface.Name,material=material.name)
        return meshCollection
    def createInstance(instanceObject, index, blender_obj, col):
        # Create instance object
        instance_obj = bpy.data.objects.new(name="{0}_{1}".format(instanceObject.Name, index), object_data=None)
        instance_obj['c2m_source_instance_index']=index
        instance_obj['c2m_source_model_name']=instanceObject.Name
        if hasattr(instanceObject,'InstanceKind'):
            instance_obj['c2m_instance_kind']=instanceObject.InstanceKind
            instance_obj['c2m_destroyed_model']=getattr(instanceObject,'DestroyedName','')
            instance_obj['c2m_source_health']=getattr(instanceObject,'Health',0.0)
        # Loop over mesh surfaces
        if blender_obj != None:
            instance_obj.instance_collection = blender_obj
            instance_obj.instance_type = 'COLLECTION'
            col.objects.link(instance_obj)
            if use_octane:
                from .instances import use_linked_meshes
                use_linked_meshes(instance_obj,col,diagnostics)
        else:
            instance_obj.empty_display_size = 0.75
            instance_obj.empty_display_type = 'SPHERE' 
            col.objects.link(instance_obj)
        # Place model instance accordingly
        instance_obj.location = (inch2meter(instanceObject.Position[0]),
                                 inch2meter(instanceObject.Position[1]),
                                 inch2meter(instanceObject.Position[2]))
        if (instanceObject.Rotation_mode == 0):
            instance_obj.rotation_mode = 'QUATERNION'
            instance_obj.rotation_quaternion = instanceObject.Rotation
        elif(instanceObject.Rotation_mode == 1):
            instance_obj.rotation_euler = instanceObject.Rotation_euler
        instance_obj.scale = instanceObject.Scale
        
        return instance_obj
    def createLight(codLight):
        # Create data for light
        light_data = bpy.data.lights.new(name=codLight.Type, type=codLight.Type)
        light_data.color = [codLight.Color[0], codLight.Color[1], codLight.Color[2]]
        light_data.energy = codLight.Color[3] * 16
        # Apply base settings
        if codLight.Type == "SUN":  
            if hasattr(light_data, "shadow_cascade_max_distance"):
                light_data.shadow_cascade_max_distance = 1000
        elif codLight.Type == "SPOT":
            #light_data.use_shadow = False
            light_data.shadow_soft_size = codLight.Radius * 0.0254
            if hasattr(light_data, "shadow_buffer_clip_start"):
                light_data.shadow_buffer_clip_start = 1.0
            if hasattr(light_data, "use_custom_distance"):
                light_data.use_custom_distance = True
            if codLight.dAttenuation != 0.0 and hasattr(light_data, "cutoff_distance"):
                light_data.cutoff_distance = codLight.dAttenuation
            if codLight.CosHalfFovOuter == 0.0 and codLight.CosHalfFovInner == 0.0:
                light_data.spot_blend = 1.0
            else:
                outer = acos(max(-1.0, min(1.0, codLight.CosHalfFovOuter))) * 2
                inner = acos(max(-1.0, min(1.0, codLight.CosHalfFovInner))) * 2
                light_data.spot_size = max(0.001, min(pi, outer))
                #light_data.spot_blend = 1.0
                light_data.spot_blend = max(0.0, min(1.0, 1 - (inner / outer))) if outer > 0 else 0.0
            light_data.energy = codLight.Color[3] * 500
        elif codLight.Type == "POINT":
            light_data.energy = codLight.Color[3] * 500
            light_data.shadow_soft_size = codLight.Radius * 0.0254
        # Attach to object
        light_object = bpy.data.objects.new(name=codLight.Type, object_data=light_data)
        # Change location
        light_object.location = (inch2meter(codLight.Origin[0]), inch2meter(codLight.Origin[1]), inch2meter(codLight.Origin[2]))
        # Calculate direction
        # Apply direction
        light_object.rotation_euler = dir2euler(codLight.Origin, codLight.Direction)

        if settings.material_type == 'Octane Universal':
            from .materials.octane_lights import configure_light
            configure_light(light_object, codLight, getattr(settings, 'octane_light_power', 1.0))

        return light_object
    def createWorld(name, path_images, image_file=None):
        world = bpy.data.worlds.new(name)
        world.use_nodes = True
        nodes = world.node_tree.nodes
        links = world.node_tree.links

        nodes.clear()

        node_envTexture = nodes.new(type="ShaderNodeTexEnvironment")
        imagePath = image_file or os.path.join(path_images, name + ".tga")
        node_envTexture.image = bpy.data.images.load(filepath=imagePath)
        # The exported LDR sky is a color image. Decode it as sRGB without
        # altering the user's world, display transform, or export settings.
        node_envTexture.image.colorspace_settings.name = "sRGB"
        node_background = nodes.new(type="ShaderNodeBackground")

        node_background.location = 200, 0
        node_background.inputs["Strength"].default_value = 1.0

        node_output = nodes.new(type="ShaderNodeOutputWorld")
        node_output.location = 400, 0
        
        links.new(node_envTexture.outputs[0], node_background.inputs[0])
        links.new(node_background.outputs[0], node_output.inputs[0])

        return world
    def dir2euler(loc_source, direction):
        loc_target = Vector((loc_source[0] - direction[0],
                            loc_source[1] - direction[1],
                            loc_source[2] - direction[2]))

        direction = loc_target - Vector(loc_source)
        # point the cameras '-Z' and use its 'Y' as up
        rot_quat = direction.to_track_quat('-Z', 'Y')
        # assume we're using euler rotation
        return rot_quat.to_euler()
    def inch2meter(value):
        return value * 0.0254


    use_octane = settings.material_type == "Octane Universal"
    if not use_octane and (c2m_map.Version == "modern_warfare" or c2m_map.Version == "modern_warfare_2" or
        c2m_map.Version == "modern_warfare_3" or c2m_map.Version == "ghosts"):
            from .materials.cod4 import createRevealMix, createNodeGroup, createMaterial
            createRevealMix()
    elif not use_octane and (c2m_map.Version == "black_ops_3" or c2m_map.Version == "black_ops_4" or
          c2m_map.Version == "black_ops_5"):
            from .materials.bo3 import createRevealMix, createNodeGroup, createEmissiveMaterial, createMaterial, createSpriteSheetGroup
            createRevealMix()
            createSpriteSheetGroup()
    elif not use_octane and (c2m_map.Version == "modern_warfare_rm" or c2m_map.Version == "advanced_warfare"):
        from .materials.mwr import createRevealMix, createNodeGroup, createEmissiveMaterial, createMaterial, createMixGroup, createMixMultiplyGroup
        createRevealMix()
        createMixGroup()
        createMixMultiplyGroup()
    elif not use_octane and (c2m_map.Version == "infinite_warfare"):
        from .materials.iw import createRevealMix, createNodeGroup, createEmissiveMaterial, createMaterial, createMixGroup
        createRevealMix()
        createMixGroup()
    elif not use_octane and (c2m_map.Version == "world_war_2"):
        from .materials.ww2 import createRevealMix, createNodeGroup, createEmissiveMaterial, createMaterial, createMixGroup
        createRevealMix()
        createMixGroup()
    elif not use_octane and (c2m_map.Version == "modern_warfare_2_rm"):
        from .materials.mw2cr import createRevealMix, createNodeGroup, createEmissiveMaterial, createMaterial, createMixGroup
        createRevealMix()
        createMixGroup()
    elif not use_octane and (c2m_map.Version == "modern_warfare_4"):
        from .materials.mw19 import createRevealMix, createNodeGroup, createEmissiveMaterial, createMaterial, createMixGroup
        createRevealMix()
        createMixGroup()
    elif not use_octane and (c2m_map.Version == "black_ops_2" or c2m_map.Version == "black_ops"):
        from .materials.bo2 import createMixGroup, createNodeGroup, createMaterial, createRevealMix, createMixMultiplyGroup
        createRevealMix()
        createMixGroup()
        createMixMultiplyGroup()

    # Create node group that converts DX Normal Map
    if not use_octane:
        NormalFlipYNodeGroup()
    scene = bpy.context.scene
    world_mode=getattr(settings,'world_mode','KEEP')
    if world_mode=='REPLACE' or (world_mode=='IF_EMPTY' and scene.world is None):
        if c2m_map.Skybox:
            sky_path=material_options['resolver'].resolve(c2m_map.Skybox)
            if not sky_path:
                diagnostics.record('missing_skybox','Skybox image missing; existing world preserved',severity='ERROR',texture=c2m_map.Skybox,folder=image_path)
            elif use_octane:
                world=bpy.data.worlds.new(c2m_map.Skybox);world.use_nodes=True
                world.node_tree.nodes.clear()
                env=world.node_tree.nodes.new('OctaneTextureEnvironment')
                sky=world.node_tree.nodes.new('OctaneRGBImage');sky.image=bpy.data.images.load(sky_path,check_existing=True);sky.a_filename=sky_path;sky.a_reload=True;sky.a_initial_color_space_selected=True
                sky.inputs['Color space'].ocio_color_space_name=' sRGB'
                output=world.node_tree.nodes.new('OctaneEditorWorldOutputNode')
                world.node_tree.links.new(sky.outputs[0],env.inputs['Texture'])
                world.node_tree.links.new(env.outputs[0],output.inputs['Environment'])
                scene.world=world
            else:scene.world=createWorld(c2m_map.Skybox,image_path,sky_path)
        else:diagnostics.record('no_skybox','Source map contains no skybox; existing world preserved')
    # Get main collection
    main_collection = bpy.context.scene.collection
    
    # Create empties
    mapCollection = bpy.data.collections.new(c2m_map.Name)
    mapCollection['c2m_source_path']=getattr(settings,'source_path','')
    
    lightsCollection = bpy.data.collections.new("Lights")
    # Link objects to scene
    main_collection.children.link(mapCollection)
    mapCollection.children.link(lightsCollection)
    # Dictionary for blender objects
    blender_objects = {}
    blender_materials = {}
    # Create materials
    if settings.import_materials == True:
        print("Creating materials")
        for matName, material in c2m_map.Materials.items():
            if matName not in blender_materials.keys():
                if settings.material_type == "Octane Universal":
                    # Materials are built per surface below so layered surfaces
                    # can use their own CoD blend weights.
                    continue
                elif settings.material_type == "simple (Wavefront OBJ)":
                    createBasicMaterial(standard_map[standard_names[matName]],image_path,settings.normal_y,diagnostics,diagnostics,material_options)
                else:
                    if standard_names[matName] not in bpy.data.node_groups:
                        if c2m_map.Version in ('black_ops_2','black_ops'):
                            blender_materials[matName]=createNodeGroup(standard_map[standard_names[matName]],image_path,settings.normal_y,diagnostics,diagnostics)
                        else:blender_materials[matName]=createNodeGroup(standard_map[standard_names[matName]],image_path)
    diagnostics.timings.setdefault('texture_lookup',0.0)
    # Create map Geo
    print("Creating map geometry")
    createMesh(c2m_map.Objects[0], mapCollection, c2m_map.Materials, c2m_map.Version)
    print("Creating unique xmodels")
    if settings.import_props == True:
        # Create props
        xmodels_collection = bpy.data.collections.new("XModels [DO NOT DELETE]")
        xmodels_collection.hide_viewport = True
        xmodels_collection.hide_render = True
        mapCollection.children.link(xmodels_collection)
        instancesCollection = bpy.data.collections.new("Model Instances")
        mapCollection.children.link(instancesCollection)
        instance_collections={}
        if getattr(c2m_map,'FileVersion',1)==2:
            for kind in ('STATIC','DYNAMIC'):
                group=bpy.data.collections.new(kind.title()+' Instances')
                instancesCollection.children.link(group)
                instance_collections[kind]=group
        for index, map_object in enumerate(c2m_map.Objects[1:]):
            if hasattr(settings,'progress'):settings.progress(5+55*index/max(1,len(c2m_map.Objects)))
            # Create Blender object
            blender_obj = createMesh(map_object, xmodels_collection, c2m_map.Materials, c2m_map.Version,index+1)
            # Store it to make instance later
            blender_objects[map_object.Name] = blender_obj 
        
        # Create model instances
        print("Creating model instances")
        import time
        instance_start=time.perf_counter()
        for index, instance in enumerate(c2m_map.ModelInstances):
            if index%100==0 and hasattr(settings,'progress'):settings.progress(60+35*index/max(1,len(c2m_map.ModelInstances)))
            # Get model object
            blender_obj = None
            if instance.Name in blender_objects.keys():
                blender_obj = blender_objects[instance.Name]
            if blender_obj is not None and not any(o.type=='MESH' for o in blender_obj.all_objects):
                blender_obj=None
            if blender_obj is None:
                diagnostics.record('missing_source_geometry','Instance source has no geometry; visible proxy retained',severity='ERROR',instance=index,model=instance.Name,position=list(instance.Position))
            # Create instance
            instance_obj = createInstance(instance, index, blender_obj, instance_collections.get(getattr(instance,'InstanceKind',''),instancesCollection))
            if blender_obj is None:
                instance_obj.name='Missing source model [%s] %d' % (instance.Name or 'unnamed',index)
                instance_obj['c2m_missing_source_geometry']=True
                instance_obj.empty_display_size=0.25
            diagnostics.counts['instances_created']=diagnostics.counts.get('instances_created',0)+1
    
        diagnostics.timings['instances']=time.perf_counter()-instance_start
    if settings.import_lights == True:
        # Create lights
        print("Creating lights")
        for light in c2m_map.Lights:
            blender_light = createLight(light)
            lightsCollection.objects.link(blender_light)


    if use_octane:
        from .materials.bo2_water import configure_scene
        water_uv=configure_scene(scene,mapCollection)
        if water_uv:diagnostics.record('source_ocean_normals','Original Cargo ocean world-XY UVs and moving source normal bands configured.',severity='INFO',objects=water_uv)
        scene.frame_set(scene.frame_current)
    diagnostics.counts.update(source_meshes=len(c2m_map.Objects),source_surfaces=sum(len(o.Surfaces) for o in c2m_map.Objects),source_triangles=sum(len(s.Faces) for o in c2m_map.Objects for s in o.Surfaces),source_instances=len(c2m_map.ModelInstances),lights_created=len(c2m_map.Lights) if settings.import_lights else 0)
    settings.report_name=diagnostics.publish(scene)
    print('C2M report:',settings.report_name,diagnostics.report()['status'])
    return mapCollection
    

