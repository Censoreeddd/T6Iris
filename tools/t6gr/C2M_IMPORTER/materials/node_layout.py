"""Arrange shader graphs without changing links, values, images or shader types."""

def organize_nodes(tree):
    nodes = [n for n in tree.nodes if n.bl_idname != 'NodeFrame']
    if not nodes:
        return 0
    # Preserve all user frames, while replacing frames owned by this arranger.
    for frame in list(tree.nodes):
        if frame.bl_idname == 'NodeFrame' and frame.get('cod_layout_frame'):
            for node in nodes:
                if node.parent == frame: node.parent = None
            tree.nodes.remove(frame)
    free = [n for n in nodes if n.parent is None]
    free_set = set(free)
    parents = {n:set() for n in free}
    for link in tree.links:
        if link.from_node in free_set and link.to_node in free_set:
            parents[link.to_node].add(link.from_node)
    depth = {}
    pending = set(free)
    while pending:
        ready = [n for n in pending if all(p in depth for p in parents[n])]
        if not ready: # Leave unusual cyclic groups in a separate, readable column.
            for n in pending:depth[n] = max(depth.values(),default=0)+1
            break
        for n in ready:
            depth[n] = max((depth[p]+1 for p in parents[n]),default=0)
            pending.remove(n)
    palette = ((.15,.25,.34),(.17,.29,.22),(.31,.24,.14),(.29,.17,.22))
    for col in sorted(set(depth.values())):
        members = [n for n in free if depth[n]==col]
        members.sort(key=lambda n:(n.label or n.name).casefold())
        all_types=' '.join(n.bl_idname for n in members)
        if 'Output' in all_types:label='Output'
        elif 'Material' in all_types or 'Bsdf' in all_types or 'ShaderNodeGroup' in all_types:label='Surface shader'
        elif 'Image' in all_types:label='Source textures'
        elif col==0:label='Coordinates and inputs'
        else:label='Channel processing'
        frame=tree.nodes.new('NodeFrame');frame.label='%02d  %s'%(col+1,label)
        frame['cod_layout_frame']=True;frame.use_custom_color=True;frame.color=palette[min(col,len(palette)-1)]
        frame.label_size=24;frame.location=(col*430,0)
        y=0
        for node in members:
            if node.bl_idname=='OctaneUniversalMaterial':
                useful={'Albedo','Metallic','Roughness','Specular','Opacity','Normal','Bump',
                        'Transmission','Transmission type','Dielectric IOR','BRDF model',
                        'Coating','Coating roughness','Anisotropy','Emission','Medium'}
                for socket in node.inputs:socket.hide=not socket.is_linked and socket.name not in useful
            node.parent=frame;node.location=(25,y);node.width=285
            node.hide=False
            visible=sum(not s.hide for s in node.inputs)+sum(not s.hide for s in node.outputs)
            height=max(130,70+25*visible)
            if 'Image' in node.bl_idname:height+=180
            if node.bl_idname in ('ShaderNodeGroup','NodeGroupInput'):height+=90
            # Reorganizing an already drawn graph can use its actual UI height.
            # First-time imports still have zero dimensions and use the estimate.
            try:
                import bpy
                height=max(height,node.dimensions.y/max(bpy.context.preferences.system.ui_scale,.1))
            except (AttributeError,RuntimeError):
                pass
            y-=height+100
    tree['cod_layout_version']=2
    return len(free)
