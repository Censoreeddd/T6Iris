"""Import, repair, and export operators for the C2M Blender add-on."""
import bpy
import os
from dataclasses import dataclass
from bpy.types import Operator
from bpy.props import BoolProperty, EnumProperty, FloatProperty, StringProperty
from bpy_extras.io_utils import ImportHelper, ExportHelper
from .reader.C2MReader import CoDMap
from .c2m_import import createMap
from .version import VERSION_LABEL


class WMFileSelector(Operator, ExportHelper):
    bl_idname = "sheilan.file_selector"
    bl_label = "Choose folder"

    filename_ext = ""

    def execute(self, context):
        fdir = self.properties.filepath
        context.scene.sheilan_tools.c2m_objExport_path = os.path.dirname(fdir)
        return{'FINISHED'}

class SHEILAN_PROPERTIES(bpy.types.PropertyGroup):
    c2m_objExport_path : bpy.props.StringProperty(name="FBX output folder", subtype='DIR_PATH')

class C2MExportFBX(Operator):
    """Keep the legacy operator ID so existing saved shortcuts still work."""
    bl_idname = "c2m.export_obj"
    bl_label = "Export map to FBX"
    bl_description = "Export the loaded C2M map to FBX"
    globalFPath: bpy.props.StringProperty(
        subtype="FILE_PATH",
        name = "FBX output folder",
        description = "Folder for the exported FBX map",
    )
    @classmethod
    def poll(cls, context):
        obj = context.object

        if obj is not None:
            if obj.mode == "OBJECT":
                return True

        return False

    def execute(self, context):
        exportPath = context.scene.sheilan_tools.c2m_objExport_path
        collections = context.collection.children
        col_mapGeo = collections['mapGeometry']
        col_models = collections['Model Instances']
        for o in col_mapGeo.all_objects:
            o.select_set(True)
        for o in col_models.all_objects:
            o.select_set(True)

            
        bpy.ops.export_scene.fbx(filepath = os.path.join(exportPath, context.collection.name + ".fbx"), use_selection=True)
        
        return{"FINISHED"}

class C2M_RepairOctaneColors(Operator):
    bl_idname = 'c2m.repair_octane_colors'
    bl_label = 'Repair imported Octane textures'
    bl_description = 'Fix C2M and SEModel image color-space identifiers without reimporting the map'
    bl_options = {'REGISTER', 'UNDO'}

    def execute(self, context):
        from .materials.octane_bo2 import repair_imported_color_spaces, repair_numbered_uvs
        changed = repair_imported_color_spaces()
        changed += sum(repair_numbered_uvs(m) for m in bpy.data.materials)
        for area in context.screen.areas if context.screen else []:
            area.tag_redraw()
        self.report({'INFO'}, 'Repaired %d imported image attachments/color spaces. Restart the rendered preview.' % changed)
        return {'FINISHED'}


class C2M_RepairOctaneInstances(Operator):
    bl_idname = 'c2m.repair_octane_instances'
    bl_label = 'Repair missing Octane props'
    bl_description = 'Make existing C2M prop instances visible to Octane while preserving shared meshes, materials and placement'
    bl_options = {'REGISTER', 'UNDO'}

    def execute(self, context):
        from .instances import repair_scene_instances
        count, surfaces = repair_scene_instances(context.scene)
        context.view_layer.update()
        self.report({'INFO'}, 'Repaired %d instances / %d shared mesh surfaces; materials preserved' % (count,surfaces))
        return {'FINISHED'}


@dataclass
class ImportSettings:
    """Renderer-neutral scene-builder options, independent of the UI operator."""
    import_props: bool = True
    import_materials: bool = True
    material_type: str = 'CoD Shader'
    import_lights: bool = True
    normal_y: str = 'DIRECTX'
    set_octane_engine: bool = True
    octane_light_power: float = 1.0
    game: str = ''


# Retain the old Python entry point for existing import automation.
C2M_ImportSettings = ImportSettings
     
class C2M_ImportFile(Operator,ImportHelper):
    bl_label="Import CoD Map"
    bl_idname="c2m.import"
    bl_options = {'REGISTER', 'UNDO', 'PRESET'}

    render_target: EnumProperty(name='Renderer',items=[
        ('CYCLES','Cycles','Build native Blender shader nodes and use Cycles'),
        ('EEVEE','EEVEE','Build native Blender shader nodes and use EEVEE'),
        ('OCTANE','Octane','Build native Octane nodes; the Octane add-on and server are required')],default='CYCLES')
    set_render_engine: BoolProperty(name='Use selected renderer',default=True,
        description='Switch the render engine; existing worlds and render kernels are preserved')
    material_library: StringProperty(name='Material library',subtype='FILE_PATH',
        description='Optional .blend material templates matched by source material or techset name')
    show_material_options: BoolProperty(name='Material options',default=False)
    show_lighting_options: BoolProperty(name='Lighting options',default=False)
    show_advanced_options: BoolProperty(name='Advanced options',default=False)

    filter_glob       : StringProperty(default="*.c2m", options={'HIDDEN'},)
    import_props      : BoolProperty(name="Import Props", default=True)
    import_materials  : BoolProperty(name="Import Materials", default=True)
    material_type     : EnumProperty(
        name="Material type",
        items=[
            ("Octane Universal", "Octane Universal", "Build native Octane materials, including opacity and layered decals"),
            ("CoD Shader", "CoD Shader (Blender)", "Use the original Blender shader workflow"),
            ("simple (Wavefront OBJ)", "Simple (Wavefront OBJ)", "Use basic Blender materials"),
        ],
        default="CoD Shader", options={'HIDDEN'},
    )
    import_lights     :  BoolProperty(name="Import Lights", default=True)
    normal_y          : EnumProperty(
        name="Normal map Y",
        items=[("DIRECTX", "DirectX (BO2)", "Invert the green channel for the DirectX normal convention"),
               ("OPENGL", "OpenGL", "Use the green channel as stored")],
        default="DIRECTX",
    )
    set_octane_engine : BoolProperty(name="Set render engine to Octane", default=True)
    octane_light_power : FloatProperty(
        name="Octane light power scale", default=1.0, min=0.0, soft_max=10.0,
        description="Scale imported Octane emission power. Game intensity is not calibrated watts or lumens",
    )

    balance_daylight: BoolProperty(name='Adjust existing daylight', default=False, description='Optional: set existing Octane daylight and imager to the values below; no world or kernel is created')
    daylight_power: FloatProperty(name='Daylight power', default=0.2, min=0.0, soft_max=1.0)
    imager_exposure: FloatProperty(name='Imager exposure', default=0.3, min=0.001, soft_max=2.0)
    highlight_compression: FloatProperty(name='Highlight compression', default=0.8, min=0.0, max=1.0)

    images_directory: StringProperty(name='Map texture folder', subtype='DIR_PATH', default='', description='Optional exported texture folder. Empty uses the map export layout')
    world_mode: EnumProperty(name='World environment', items=[('KEEP','Keep current world','Preserve your current environment'),('IF_EMPTY','Import sky if no world','Only use the game sky if the scene has no world'),('REPLACE','Replace with game sky','Explicitly replace the current environment')], default='KEEP')
    glass_mode: EnumProperty(name='Glass geometry', items=[('AUTO','Auto / thin surface','Thin glass approximation; source does not identify thickness'),('THIN','Thin window surface','No volume absorption'),('SOLID','Solid glass','Use only for closed glass geometry')],default='AUTO')
    glass_ior: FloatProperty(name='Glass IOR',default=1.52,min=1.0,max=3.0)
    water_ior: FloatProperty(name='Water IOR',default=1.333,min=1.0,max=3.0)
    water_roughness: FloatProperty(name='Water roughness',default=0.03,min=0.0,max=1.0)
    cargo_floor_finish: EnumProperty(name='Cargo floor finish',items=[('SOURCE','Original finish','Preserve source reflectivity on known Cargo floor materials'),('DAMP','Damp with reflections','Optional water-like finish on known Cargo floors; original color and surface detail retained')],default='SOURCE')
    cleanup_on_error: BoolProperty(name='Remove failed import objects',default=True,description='On an unexpected fatal error, remove only data created by this import')

    def draw(self, context):
        layout = self.layout
        layout.use_property_split=True
        layout.use_property_decorate=False
        layout.label(text='C2M '+VERSION_LABEL)
        layout.prop(self,'render_target')
        layout.prop(self,'set_render_engine')
        box=layout.box()
        box.label(text='Import content')
        box.prop(self,'import_props',text='Props')
        box.prop(self,'import_materials',text='Materials')
        box.prop(self,'import_lights',text='Lights')
        box=layout.box()
        box.prop(self,'show_material_options',text='Materials and textures',icon='TRIA_DOWN' if self.show_material_options else 'TRIA_RIGHT',emboss=False)
        if self.show_material_options:
            column=box.column();column.enabled=self.import_materials
            column.prop(self,'images_directory',text='Textures')
            column.prop(self,'material_library',text='Library')
            column.prop(self,'normal_y',text='Normals')
            column.prop(self,'glass_mode',text='Glass')
            column.prop(self,'glass_ior')
            column.prop(self,'water_ior')
            column.prop(self,'water_roughness')
            column.prop(self,'cargo_floor_finish',text='Cargo floors (Octane)')
        box=layout.box()
        box.prop(self,'show_lighting_options',text='World and lighting',icon='TRIA_DOWN' if self.show_lighting_options else 'TRIA_RIGHT',emboss=False)
        if self.show_lighting_options:
            box.prop(self,'world_mode',text='World')
            if self.render_target=='OCTANE':
                box.prop(self,'octane_light_power',text='Light scale')
                box.prop(self,'balance_daylight')
                if self.balance_daylight:
                    box.prop(self,'daylight_power')
                    box.prop(self,'imager_exposure',text='Exposure')
                    box.prop(self,'highlight_compression',text='Highlights')
        box=layout.box()
        box.prop(self,'show_advanced_options',text='Advanced',icon='TRIA_DOWN' if self.show_advanced_options else 'TRIA_RIGHT',emboss=False)
        if self.show_advanced_options:
            box.prop(self,'cleanup_on_error',text='Clean up failed import')
    
    def execute(self,context):
        from pathlib import Path
        from .diagnostics import ImportDiagnostics, import_message
        file_path=bpy.path.abspath(self.filepath)
        diagnostics=ImportDiagnostics(file_path)
        previous_engine=context.scene.render.engine
        previous_world=context.scene.world
        snapshots={name:set(getattr(bpy.data,name)) for name in ('objects','collections','meshes','lights','worlds','materials','images','node_groups','texts')}
        wm=context.window_manager
        wm.progress_begin(0,100)
        try:
            if Path(file_path).suffix.lower().startswith('.blend'):
                raise ValueError('This is a Blender scene. Use File > Open for .blend files; choose a .c2m map export here.')
            if not self.properties.is_property_set('material_type') or self.properties.is_property_set('render_target'):
                self.material_type='Octane Universal' if self.render_target=='OCTANE' else 'CoD Shader'
            elif self.material_type=='Octane Universal':
                self.render_target='OCTANE'  # Compatibility for existing import scripts.
            if self.material_type=='Octane Universal':
                from .materials.octane_bo2 import is_available
                if not is_available():raise RuntimeError('Octane is not enabled. Enable it or choose CoD Shader (Blender).')
            if self.set_render_engine:
                context.scene.render.engine={'CYCLES':'CYCLES','EEVEE':'BLENDER_EEVEE_NEXT','OCTANE':'octane'}[self.render_target]
            with diagnostics.measure('parse'):
                with open(file_path,'rb') as stream:mapObject=CoDMap(stream)
            if not mapObject.Objects:raise ValueError('Map contains no mesh records')
            path=Path(file_path)
            if self.images_directory:
                images_path=bpy.path.abspath(self.images_directory)
            else:
                from .texture_paths import find_texture_directory
                images_path=find_texture_directory(file_path,mapObject.Version)
            if self.import_materials and not os.path.isdir(images_path):
                raise FileNotFoundError('Texture folder not found: %s. Choose Map texture folder in the importer.' % images_path)
            settings=ImportSettings(self.import_props,self.import_materials,self.material_type,self.import_lights,self.normal_y,self.set_render_engine,self.octane_light_power)
            settings.game=mapObject.Version
            settings.source_path=file_path
            settings.diagnostics=diagnostics
            settings.world_mode=self.world_mode
            settings.material_library=self.material_library
            settings.material_options={'glass_mode':self.glass_mode,'glass_ior':self.glass_ior,'water_ior':self.water_ior,'water_roughness':self.water_roughness,'cargo_floor_finish':self.cargo_floor_finish}
            settings.material_options['water_roughness_explicit']=self.properties.is_property_set('water_roughness')
            settings.progress=lambda value:wm.progress_update(value)
            wm.progress_update(5)
            createMap(mapObject,images_path,settings)
            if self.material_type == 'Octane Universal':
                from .native_frame_recovery import enable_for_import
                enable_for_import(context.scene)
            if self.material_type == 'Octane Universal' and self.balance_daylight:
                from .materials.octane_bo2 import balance_existing_daylight
                balance_existing_daylight(context.scene, self.daylight_power, self.imager_exposure, self.highlight_compression)
            wm.progress_update(100)
            report=diagnostics.report()
            level, message = import_message(report, settings.report_name)
            self.report(level, message)
            return {'FINISHED'}
        except Exception as exc:
            diagnostics.record('fatal_import_error',str(exc),severity='ERROR',exception=type(exc).__name__)
            context.scene.world=previous_world
            context.scene.render.engine=previous_engine
            if self.cleanup_on_error:
                for name,original in snapshots.items():
                    collection=getattr(bpy.data,name)
                    for item in list(collection):
                        if item not in original:collection.remove(item,do_unlink=True)
            report_name=diagnostics.publish(context.scene)
            self.report({'ERROR'},'%s; details in Text Editor: %s' % (exc,report_name))
            return {'CANCELLED'}
        finally:wm.progress_end()

def import_c2m_menu(self,context):
    self.layout.operator(C2M_ImportFile.bl_idname,text="CoD Map (.c2m)")
