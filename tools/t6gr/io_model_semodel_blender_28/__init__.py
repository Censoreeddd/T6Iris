import importlib
import os
import sys
import bpy
from bpy.props import BoolProperty, CollectionProperty, EnumProperty, FloatProperty, FloatVectorProperty, StringProperty
from bpy_extras.io_utils import ImportHelper

bl_info = {
    'name': 'SEModel Support', 'author': 'DTZxPorter', 'version': (0, 2, 3),
    'blender': (5, 2, 0), 'location': 'File > Import',
    'description': 'Import SEModel geometry, rigs and renderer-specific materials',
    'wiki_url': 'https://github.com/dtzxporter/io_model_semodel',
    'tracker_url': 'https://github.com/dtzxporter/io_model_semodel/issues',
    'category': 'Import-Export',
}

if globals().get('_registered_classes'):
    unregister()


def _module(name):
    full = __name__ + '.' + name
    return importlib.reload(sys.modules[full]) if full in sys.modules else importlib.import_module('.' + name, __name__)


semodel = _module('semodel')
node_layout = _module('node_layout')
cod_shader = _module('cod_shader')
material_builder = _module('material_builder')
import_semodel = _module('import_semodel')

ALPHA_ITEMS = [
    ('AUTO', 'Automatic (conservative)', 'Use name hints for cutouts; leave undocumented packed alpha unconnected and report it'),
    ('OPACITY', 'Opacity', 'Interpret alpha as visibility/cutout'),
    ('GLOSS', 'Gloss', 'Interpret alpha as gloss, and use one minus alpha for roughness'),
    ('IGNORE', 'Ignore', 'Preserve the source path without assigning its alpha to a shader input'),
]


class ImportSEModel(bpy.types.Operator, ImportHelper):
    bl_idname = 'import_scene.semodel'
    bl_label = 'Import SEModel'
    bl_description = 'Import selected SEModel files and create an end-of-import report'
    bl_options = {'PRESET', 'UNDO'}
    filename_ext = '.semodel'
    filter_glob: StringProperty(default='*.semodel', options={'HIDDEN'})
    files: CollectionProperty(type=bpy.types.OperatorFileListElement)
    directory: StringProperty(subtype='DIR_PATH')
    material_type: EnumProperty(name='Materials', items=[('OCTANE', 'Octane', 'Native Octane materials'), ('BLENDER', 'COD Shader — Cycles / EEVEE', 'Automatically textured COD Shader for Blender 5.2')], default='OCTANE')
    bo2_camo: EnumProperty(name='BO2 weapon camo', items=[('NONE', 'Original materials', 'Keep the imported source materials'), ('AFTERLIFE', 'Afterlife — Ballista', 'Use source BO2 DLC Afterlife mappings on Ballista camo surfaces only')], default='NONE')
    normal_y: EnumProperty(name='Normal map Y', items=[('DIRECTX', 'DirectX', 'Invert green once'), ('OPENGL', 'OpenGL', 'Use stored green channel')], default='DIRECTX')
    set_octane_engine: BoolProperty(name='Set render engine to Octane', default=True)
    texture_folder: StringProperty(name='Texture folder override', subtype='DIR_PATH', description='Optional flat texture folder searched when a source-relative path is unavailable')
    source_units: EnumProperty(name='Source units', items=[('RAW', 'Raw / legacy', 'Preserve original coordinates and unit scale'), ('INCH', 'Inches to metres', 'Scale the rig root by 0.0254'), ('CM', 'Centimetres to metres', 'Scale the rig root by 0.01'), ('M', 'Metres', 'Use metre-sized coordinates')], default='RAW')
    diffuse_alpha: EnumProperty(name='Diffuse alpha', items=ALPHA_ITEMS, default='AUTO')
    specular_alpha: EnumProperty(name='Specular alpha', items=ALPHA_ITEMS, default='AUTO')
    material_profile: EnumProperty(name='Material profile', items=[('AUTO', 'Automatic', 'Conservative name hints, reported as approximations'), ('OPAQUE', 'Opaque', 'Diffuse and specular surface'), ('CUTOUT', 'Cutout / foliage', 'Use diffuse alpha for visibility'), ('GLASS_THIN', 'Thin glass', 'Single sheet without volume absorption'), ('GLASS_SOLID', 'Solid glass', 'Requires closed geometry for volume absorption'), ('WATER_SURFACE', 'Water surface', 'Refractive surface without assumed water volume'), ('WATER_VOLUME', 'Water volume', 'Requires closed geometry for volume absorption')], default='AUTO')
    glass_ior: FloatProperty(name='Glass IOR', default=1.5, min=1.0, max=3.0)
    water_ior: FloatProperty(name='Water IOR', default=1.333, min=1.0, max=3.0)
    glass_roughness: FloatProperty(name='Glass roughness', default=0.03, min=0.0, max=1.0)
    water_roughness: FloatProperty(name='Water roughness', default=0.02, min=0.0, max=1.0)
    absorption_density: FloatProperty(name='Volume absorption density', default=0.0, min=0.0, max=10000.0, description='Zero disables absorption; requires an explicit volume/solid profile and closed geometry')
    absorption_color: FloatVectorProperty(name='Absorption coefficients', size=3, subtype='COLOR', default=(0.1, 0.1, 0.1), min=0.0, max=1.0)

    def draw(self, context):
        layout = self.layout
        layout.label(text='SEModel 0.2.0')
        layout.prop(self, 'material_type')
        if self.material_type == 'OCTANE':
            layout.prop(self, 'set_octane_engine')
            layout.prop(self, 'bo2_camo')
        layout.prop(self, 'texture_folder')
        layout.prop(self, 'source_units')
        layout.prop(self, 'normal_y')
        layout.prop(self, 'material_profile')
        layout.prop(self, 'diffuse_alpha')
        layout.prop(self, 'specular_alpha')
        if self.material_profile.startswith('GLASS'):
            layout.prop(self, 'glass_ior'); layout.prop(self, 'glass_roughness')
        if self.material_profile.startswith('WATER'):
            layout.prop(self, 'water_ior'); layout.prop(self, 'water_roughness')
        if self.material_profile in ('GLASS_SOLID', 'WATER_VOLUME'):
            layout.prop(self, 'absorption_density')
            if self.absorption_density:
                layout.prop(self, 'absorption_color')
        layout.label(text='Unknown source features are listed in the import report')

    def execute(self, context):
        if self.material_type == 'OCTANE' and not material_builder.octane_available():
            self.report({'ERROR'}, 'Enable Octane or choose COD Shader materials')
            return {'CANCELLED'}
        if self.material_type == 'OCTANE' and self.set_octane_engine:
            try:
                context.scene.render.engine = 'octane'
            except (TypeError, ValueError) as exc:
                self.report({'ERROR'}, 'Octane render engine is unavailable: ' + str(exc))
                return {'CANCELLED'}
        names = [f.name for f in self.files]
        paths = [os.path.join(self.directory or os.path.dirname(self.filepath), name) for name in names] if names else [self.filepath]
        options = {key: getattr(self, key) for key in import_semodel.DEFAULTS}
        options['absorption_color'] = tuple(self.absorption_color)
        if self.material_type != 'OCTANE':
            options['bo2_camo'] = 'NONE'
        report = import_semodel.ImportReport()
        successful = 0
        context.window_manager.progress_begin(0, len(paths))
        try:
            for index, path in enumerate(paths):
                successful += bool(import_semodel.load(self, context, filepath=path, report=report, **options))
                context.window_manager.progress_update(index + 1)
        finally:
            context.window_manager.progress_end()
        summary = report.write()
        self.report({'INFO' if summary['status'] == 'IMPORTED' else 'WARNING'},
                    'SEModel %s: %d/%d files. See %s in Text Editor.' % (summary['status'], successful, len(paths), report.text_name))
        return {'FINISHED'} if successful else {'CANCELLED'}

    @classmethod
    def poll(cls, context):
        return context.scene is not None


def menu_func_semodel_import(self, context):
    self.layout.operator(ImportSEModel.bl_idname, text='SEModel (.semodel)')


class OrganizeCODNodes(bpy.types.Operator):
    bl_idname='node.organize_cod_material'
    bl_label='Organize COD Material Nodes'
    bl_description='Space out the active material nodes; shader connections and values are preserved'
    bl_options={'REGISTER','UNDO'}

    @classmethod
    def poll(cls, context):
        return bool(context.object and context.object.active_material and context.object.active_material.node_tree)

    def execute(self, context):
        material=context.object.active_material
        count=node_layout.organize_nodes(material.node_tree)
        self.report({'INFO'}, 'Organized %d nodes in %s'%(count,material.name))
        return {'FINISHED'}


def menu_cod_nodes(self, context):
    self.layout.separator()
    self.layout.operator(OrganizeCODNodes.bl_idname)


_registered_classes = []
_menu_registered = False
_node_menu_registered = False


def register():
    global _menu_registered, _node_menu_registered
    if _registered_classes:
        unregister()
    try:
        bpy.utils.register_class(ImportSEModel)
        _registered_classes.append(ImportSEModel)
        bpy.utils.register_class(OrganizeCODNodes)
        _registered_classes.append(OrganizeCODNodes)
        bpy.types.TOPBAR_MT_file_import.append(menu_func_semodel_import)
        _menu_registered = True
        bpy.types.NODE_MT_node.append(menu_cod_nodes)
        _node_menu_registered = True
    except Exception:
        unregister()
        raise


def unregister():
    global _menu_registered, _node_menu_registered
    if _node_menu_registered:
        bpy.types.NODE_MT_node.remove(menu_cod_nodes)
        _node_menu_registered=False
    if _menu_registered:
        bpy.types.TOPBAR_MT_file_import.remove(menu_func_semodel_import)
        _menu_registered = False
    for cls in reversed(_registered_classes):
        bpy.utils.unregister_class(cls)
    _registered_classes.clear()


if __name__ == '__main__':
    register()
