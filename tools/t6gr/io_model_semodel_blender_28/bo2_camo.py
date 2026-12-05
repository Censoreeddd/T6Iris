"""Source-driven Ballista Afterlife node builder. Explicit override, never automatic.

Uses verified local game profiles; does not touch installed add-ons or existing
materials. Target-Blender construction/render validation belongs to integration.
Physical BSDF/gloss conversion and Octane emission units are not BO2's raster BRDF.
"""
from pathlib import Path
import json,math,re


def game_flicker(seconds,seed=3.0,minimum=.45,maximum=1.0):
    # Transcription of vs-mystic.asm's 10 Hz vertex-uniform random flicker.
    f=lambda x:x-math.floor(x)
    seed=math.floor(seconds*10)*.1+seed
    v=[seed]*4
    weights=(81.239487,17.348024,37.349838,59.394840)
    for component in (0,1,2,3,0,1,2,0):
        v[component]=f(sum(a*b for a,b in zip(v,weights)))
    return minimum+(maximum-minimum)*v[0]


def build_material(original,profile,asset_folder,*,weapon_specular_path=None,
                   frame_start=1,frame_end=1000,fps=24,time_origin=0.0,
                   emission_unit_scale=0.25):
    import bpy
    root=Path(asset_folder)
    if profile['source_normal_included']:
        raise NotImplementedError('Combined weapon/detail normal requires a separate cache')
    if profile['weapon_specular_alpha_blend'] and not weapon_specular_path:
        raise ValueError('Original weapon specular alpha texture is required by this game camo profile')
    mat=original.copy();mat.name=original.name+' | BO2 Afterlife'
    mat.use_nodes=True;nt=mat.node_tree
    # A copied node tree can retain the old shared Action. Start a fresh
    # animation owner before inserting corrected UV/flicker keys; never edit the
    # original material's action or leave obsolete UV keys/drivers attached.
    mat.animation_data_clear();nt.animation_data_clear()
    nt.nodes.clear();nodes=nt.nodes;links=nt.links
    def node(kind,label):
        n=nodes.new(kind);n.label=label;n.name=label;return n
    def const(v,label):
        n=node('OctaneGreyscaleColor' if isinstance(v,(int,float)) else 'OctaneRGBColor',label)
        n.a_value=v;return n.outputs[0]
    def connect(value,socket):
        if hasattr(value,'is_output'):links.new(value,socket)
        else:links.new(const(value,'Constant '+str(value)),socket)
    def binary(op,a,b,label):
        n=node('OctaneBinaryMathOperation',label)
        try:n.inputs['Operation'].default_value=op
        except (ValueError,TypeError):n.inputs['Operation'].default_value='Functions|'+op
        connect(a,n.inputs['Argument A']);connect(b,n.inputs['Argument B']);return n.outputs[0]
    def mul(a,b,label):return binary('Multiply',a,b,label)
    def mix(a,b,weight,label):
        n=node('OctaneMixTexture',label);connect(a,n.inputs['First texture']);connect(b,n.inputs['Second texture']);connect(weight,n.inputs['Amount']);return n.outputs[0]
    uv=node('OctaneMeshUVProjection','BO2 weapon TEXCOORD0');uv.inputs['UV set'].default_value=profile.get('weapon_uv_set',1)
    def transform(scale,label,direction=None):
        # Native probe proves this node computes (UV-offset)/tiling.
        # SEModel importer uses Blender V=1-gameV. Reproduce game k*UV+d:
        # native tiling=1/k, offsetU=-dU/k, offsetV=1-1/k+dV/k.
        n=node('OctaneUVTilingAndOffset',label)
        reciprocal=tuple(1.0/x for x in scale)
        n.inputs['UV tiling'].default_value=reciprocal
        n.inputs['UV offset'].default_value=(0.0,1.0-reciprocal[1])
        if direction:
            for frame in (frame_start,frame_end):
                seconds=time_origin+(frame-frame_start)/fps
                n.inputs['UV offset'].default_value=(-seconds*direction[0],1.0-reciprocal[1]+seconds*direction[1])
                n.inputs['UV offset'].keyframe_insert(data_path='default_value',frame=frame)
        return n
    tiled=transform(profile['camo_tiling'],'BO2 camo UV tiling')
    def image(path,label,data=False,alpha=False,tfm=tiled):
        n=node('OctaneAlphaImage' if alpha else 'OctaneRGBImage',label)
        path=Path(path);path=path if path.is_absolute() else root/(str(path) if path.suffix.lower() in ('.png','.tga','.exr') else str(path)+'.png')
        if not path.is_file():raise FileNotFoundError(str(path))
        n.image=bpy.data.images.load(str(path),check_existing=True);n.a_filename=str(path);n.a_reload=False
        if alpha:n.image.alpha_mode='CHANNEL_PACKED'
        cs=n.inputs.get('Color space')
        if cs and hasattr(cs,'ocio_color_space_name'):cs.ocio_color_space_name=' Non-Color data' if data else ' sRGB'
        if hasattr(n,'a_initial_color_space_selected'):n.a_initial_color_space_selected=True
        links.new(uv.outputs[0],n.inputs['Projection'])
        if tfm:links.new(tfm.outputs[0],n.inputs['UV transform'])
        return n.outputs[0]
    tex=profile['textures'];constants=profile['constants']
    shader=node('OctaneUniversalMaterial','Afterlife physical surface')
    shader.inputs['BSDF model'].default_value='GGX (energy preserving)'
    raw_albedo=image(tex['colorMap'],'Original BO2 base color (raw)',data=True)
    albedo=mul(raw_albedo,raw_albedo,'Source base-color square to linear')
    links.new(albedo,shader.inputs['Albedo'])
    raw_spec=image(tex['SpecularAndGloss'],'Original BO2 specular RGB (raw)',data=True)
    spec=mul(raw_spec,raw_spec,'Source specular square to linear')
    links.new(spec,shader.inputs['Specular'])
    gloss=image(tex['SpecularAndGloss'],'Original BO2 gloss alpha',data=True,alpha=True)
    blend=profile['weapon_specular_alpha_blend']
    if blend:
        wg=image(weapon_specular_path,'Original weapon gloss alpha',data=True,alpha=True,tfm=None)
        gloss=mix(gloss,wg,blend,'Source camo/weapon gloss mixture')
    exponent=binary('Exponential [a^b]',2.0,mul(gloss,13.0,'BO2 gloss exponent scale'),'BO2 Blinn exponent')
    rough2=binary('Divide',2.0,binary('Add',exponent,2.0,'Blinn normalization'),'GGX equivalent roughness squared')
    rough=binary('Exponential [a^b]',rough2,.5,'GGX roughness from source gloss')
    links.new(rough,shader.inputs['Roughness'])
    normal=image(profile['normal_cache'],'Source detail normal with BO2 decoding/strength',data=True,tfm=tiled if profile.get('normal_native_uv',False) else None)
    links.new(normal,shader.inputs['Normal'])
    result=shader.outputs[0]
    if profile['animated']:
        ember_t=transform((constants['Ember_Scale'][0],)*2,'Ember UV animation',constants['Ember_Direction'][:2])
        heat_t=transform((constants['Heat_Scale'][0],)*2,'Heat UV animation',constants['Heat_Direction'][:2])
        ember=image(tex['Ember'],'Original animated ember (raw source arithmetic)',data=True,tfm=ember_t)
        heat=image(tex['Heat_Map'],'Original animated heat',data=True,tfm=heat_t)
        reveal=image(tex['RevealMap'],'Original crack/reveal mask',data=True)
        reveal_red=node('OctaneChannelPicker','Source RevealMap red channel')
        reveal_red.inputs['Conversion'].default_value='No conversion'
        reveal_red.inputs['Channel'].default_value='1'
        links.new(reveal,reveal_red.inputs['Input'])
        reveal=reveal_red.outputs[0]
        flicker=node('OctaneGreyscaleColor','BO2 seeded 10 Hz flicker')
        for frame in range(frame_start,frame_end+1):
            seconds=time_origin+(frame-frame_start)/fps
            flicker.a_value=game_flicker(seconds,constants['Seed_Value'][0],constants['Flicker_Min'][0],constants['Flicker_Max'][0])
            flicker.keyframe_insert(data_path='a_value',frame=frame)
        source_glow=mul(mul(ember,heat,'Ember multiplied by heat'),flicker.outputs[0],'Source animated flicker')
        glow=node('OctaneDiffuseMaterial','Source animated glow surface');glow.inputs['Diffuse'].default_value=(0,0,0)
        em=node('OctaneTextureEmission','Source glow intensity')
        links.new(source_glow,em.inputs['Texture'])
        em.inputs['Power'].default_value=constants['Ember_Intensity'][0]*constants['Heat_Intensity'][0]*emission_unit_scale
        em.inputs['Surface brightness'].default_value=True
        # BO2 does not ray trace light emitted by the camo into the map.
        em.inputs['Visible on diffuse'].default_value=False
        em.inputs['Visible on scattering volumes'].default_value=False
        links.new(em.outputs[0],glow.inputs['Emission'])
        out=node('OctaneMixMaterial','Source lit/glow replacement through RevealMap')
        # Octane Mix Material has opposite polarity from Mix Texture: amount1 selects FIRST.
        links.new(glow.outputs[0],out.inputs['First material']);links.new(shader.outputs[0],out.inputs['Second material']);links.new(reveal,out.inputs['Amount']);result=out.outputs[0]
    output=node('ShaderNodeOutputMaterial','Material Output');links.new(result,output.inputs['Surface'])
    # Preserve exact interpolation: offsets linear, flicker held per captured frame.
    ad=nt.animation_data
    if ad and ad.action:
        for layer in ad.action.layers:
            for strip in layer.strips:
                for bag in strip.channelbags:
                    for curve in bag.fcurves:
                        kind='CONSTANT' if 'BO2 seeded 10 Hz flicker' in curve.data_path else 'LINEAR'
                        for point in curve.keyframe_points:point.interpolation=kind
    mat['bo2_camo_profile']=json.dumps(profile)
    mat['bo2_camo_source_verified']=True
    mat['bo2_camo_uv_native_probe_verified']=True
    mat['bo2_camo_render_validated']=False
    mat['bo2_camo_fixture_validated']=True
    mat['bo2_camo_emission_unit_scale']=emission_unit_scale
    mat['bo2_camo_implementation_note']='Original source textures/mapping/masks/animation with measured native UV transform semantics. GGX, known ALT source-F0-derived IOR and source intensity scale0.25 were compared in isolated native weapon fixtures against the supplied in-game reference. Full-scene lighting, motion and final-output comparison remain separate validation.'
    from .bo2_surface_reference import apply as apply_source_surface
    apply_source_surface(mat,derive_alt_f0=True)
    return mat


def resolve_profile(material_name,manifest):
    name=re.sub(r' \[Octane\](?:\.\d+)?$','',material_name)
    return next((p for p in manifest['profiles']if p['base_material']==name),None)




# Optional integration shared by the SEModel operator and versioned Python API.
from functools import lru_cache
import hashlib

CAMO_OPTIONS = ('NONE', 'AFTERLIFE')


def validate_option(camo, material_type):
    if camo not in CAMO_OPTIONS:
        raise ValueError('Unknown BO2 camo override: ' + str(camo))
    if camo != 'NONE' and material_type != 'OCTANE':
        raise ValueError('The BO2 Afterlife override requires Octane materials')


@lru_cache(maxsize=1)
def bundled_manifest():
    asset_root = Path(__file__).resolve().parent / 'assets' / 'bo2_afterlife_ballista'
    data = json.loads((asset_root / 'manifest.json').read_text(encoding='utf-8'))
    # Fail visibly if a personal installation was copied incompletely.
    for filename, expected in data['bundled_asset_sha256'].items():
        path = asset_root / filename
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            raise ValueError('Incomplete or modified BO2 Afterlife asset: ' + filename)
    return asset_root, data


def override_material(context, material, source, resolver, options, report):
    """Return original or a new explicitly requested camo; never change scene setup."""
    camo = options.get('bo2_camo', 'NONE')
    validate_option(camo, options['material_type'])
    if camo == 'NONE':
        return material
    # Cheap exclusion before loading assets: other weapons, optics and decals remain original.
    source_name = source.name.rsplit('/', 1)[-1]
    allowed = {'mtl_t6_wpn_sniper_ballista_camo1', 'mtl_t6_wpn_sniper_ballista_camo2',
               'mtl_t6_wpn_sniper_ballista_camo3', 'mtl_t6_wpn_sniper_ballista_scope_camo1',
               'mtl_t6_wpn_sniper_ballista_scope_camo2'}
    if source_name not in allowed:
        return material
    asset_root, manifest = bundled_manifest()
    profile = next(p for p in manifest['profiles'] if p['base_material'] == source_name)
    specular_path = None
    if profile['weapon_specular_alpha_blend']:
        reference = getattr(getattr(source, 'inputData', None), 'specularMap', '')
        resolved = resolver.resolve(reference, source.name, 'specular') if reference else None
        if not resolved or not resolved.get('path'):
            raise ValueError('Afterlife requires the original weapon specular/gloss texture: ' + source.name)
        specular_path = resolved['path']
    scene = context.scene
    fps = scene.render.fps / scene.render.fps_base
    result = build_material(material, profile, asset_root,
                            weapon_specular_path=specular_path,
                            frame_start=scene.frame_start, frame_end=scene.frame_end, fps=fps)
    # A copied base cache key must not make the original builder mistake this override for its base.
    if 'semodel_cache_key' in result:
        del result['semodel_cache_key']
    result['bo2_camo_selected'] = camo
    result['bo2_camo_source_material'] = profile['camo_material']
    result['bo2_camo_animation_fps'] = fps
    result['bo2_camo_asset_source'] = 'assets/bo2_afterlife_ballista/manifest.json'
    result['bo2_camo_texture_paths'] = json.dumps({name: str(asset_root / (value + '.png'))
        for name, value in profile['textures'].items() if 'code_' not in value})
    from .node_layout import organize_nodes
    organize_nodes(result.node_tree)
    report.counts['bo2_camo_materials'] += 1
    report.issue('source_camo_override', material=source.name, camo=camo,
                 source_material=profile['camo_material'], animated=profile['animated'],
                 feature='Original BO2 texture/mapping/animation recipe; Octane physical BSDF and emission-unit calibration require rendered reference comparison')
    return result
