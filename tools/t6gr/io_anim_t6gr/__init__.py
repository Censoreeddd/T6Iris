import bpy
import time
from bpy.props import StringProperty, EnumProperty, FloatProperty, IntProperty, BoolProperty
from bpy_extras.io_utils import ImportHelper
from . import importer, camera_compat
from .rig_display import T6GR_OT_edit_rig, edit_rig_menu

bl_info = {
    'name':'T6GR Importer', 'author':'Airyz; Blender 5 compatibility update',
    'version':(1, 8, 4), 'blender':(5, 2, 0), 'category':'Import-Export',
    'location':'File > Import', 'description':'BO2 recorded scenes using SEModel Support 0.2.0+',
}

class T6GRImporter(bpy.types.Operator, ImportHelper):
    bl_idname = 't6gr.importer'
    bl_label = 'Import T6GR'
    bl_options = {'UNDO'}
    filename_ext = '.t6gr'
    filter_glob: StringProperty(default='*.t6gr', options={'HIDDEN'})
    assetPath: StringProperty(name='XModels folder', subtype='DIR_PATH')
    contents: EnumProperty(name='Contents', items=[
        ('SCENE', 'Camera and models', 'Import the camera and selected model categories'),
        ('CAMERA', 'Camera only', 'Import the recorded camera and lens without external models'),
        ('INSPECT', 'Inspect take', 'Create a model list in the Text Editor before importing scene objects'),
    ], default='SCENE')
    obj_snapshot_path: StringProperty(name='Iris OBJ props', subtype='FILE_PATH', default='',
        description='Choose an Iris placed OBJ snapshot or exported prop motion for this take',
        options={'SKIP_SAVE'})
    cue_sheet_path: StringProperty(name='Iris actor cue sheet', subtype='FILE_PATH', default='',
        description='Optional. Choose the actor cue JSON for this take. Requires an Iris 0x101 recording',
        options={'SKIP_SAVE'})
    pov_reference_path: StringProperty(name='Sync to POV take', subtype='FILE_PATH', default='',
        description='Optional. Choose the reference T6GR take from the same demo. Both takes need matching capture clocks',
        options={'SKIP_SAVE'})
    list_format: EnumProperty(name='Model list', items=[
        ('DETAILS', 'Detailed JSON', 'Model names, categories, counts and matching files'),
        ('NAMES', 'Names only', 'One name per line for copying into an asset tool'),
    ], default='DETAILS')
    model_categories: EnumProperty(name='Model tracks', options={'ENUM_FLAG'}, items=[
        ('player', 'Players', 'Includes Iris actors recorded as players', 1),
        ('corpse', 'Corpses', '', 2), ('killstreak', 'Killstreaks', 'Includes Iris actors recorded as killstreaks', 4),
        ('viewmodel', 'First-person viewmodel', '', 8), ('zombie', 'Zombies', '', 16),
        ('projectile', 'Projectiles', '', 32),
    ], default={'player', 'corpse', 'killstreak', 'viewmodel', 'zombie', 'projectile'})
    # Keep old scripted/preset arguments compatible without exposing extra UI.
    show_advanced: BoolProperty(name='Advanced', default=False, options={'HIDDEN','SKIP_SAVE'})
    extra_asset_path: StringProperty(name='Additional model folder', subtype='DIR_PATH', options={'HIDDEN','SKIP_SAVE'})
    texture_folder: StringProperty(name='Texture folder', subtype='DIR_PATH', options={'HIDDEN','SKIP_SAVE'})
    preset: EnumProperty(name='Scale preset', items=[('BO2_C2M','BO2 / Match C2M','Game positions in inches, Greyhound models in centimetres'),('CUSTOM','Custom units','Choose source conversions explicitly')], default='BO2_C2M', options={'HIDDEN','SKIP_SAVE'})
    world_scale: FloatProperty(name='Metres per game unit', default=0.0254, min=0.000001, options={'HIDDEN','SKIP_SAVE'})
    model_units: EnumProperty(name='SEModel units', items=[('CM','Centimetres',''),('INCH','Inches',''),('M','Metres',''),('RAW','Raw','')], default='CM', options={'HIDDEN','SKIP_SAVE'})
    material_type: EnumProperty(name='Materials', items=[('OCTANE','Octane','Native Octane materials',1),('BLENDER','COD Shader','Automatically textured materials for Cycles and EEVEE',2)], default='BLENDER')
    bo2_camo: EnumProperty(name='BO2 weapon camo', items=[('NONE', 'Original materials', 'Keep the recorded models original materials'), ('AFTERLIFE', 'Afterlife — Ballista', 'Legacy argument; T6GR imports now keep original materials')], default='NONE', options={'HIDDEN','SKIP_SAVE'})
    frame_offset: IntProperty(name='Start frame', default=0, min=0, options={'HIDDEN','SKIP_SAVE'})
    timing: EnumProperty(name='Timing', items=[('AUTO','Automatic','Keep existing animation or a higher render FPS; otherwise use recording FPS. Movement stays the same speed'),('SOURCE','Recording FPS','Set scene to source FPS'),('SCENE','Scene FPS','Keep Blender FPS and preserve movement speed')], default='SCENE', options={'HIDDEN','SKIP_SAVE'})
    camera_active: BoolProperty(name='Use recorded camera and resolution', default=True, options={'HIDDEN','SKIP_SAVE'})
    # Fresh imports use strips. Keep the explicit editable argument for existing scripts.
    motion_storage: EnumProperty(name='Animation', items=[
        ('SAMPLED', 'Compact NLA strips', ''),
        ('EDITABLE', 'Editable keyframes', ''),
    ], default='SAMPLED', options={'HIDDEN', 'SKIP_SAVE'})

    def invoke(self, context, event):
        self.show_advanced = False
        self.bo2_camo = 'NONE'
        if not self.properties.is_property_set('material_type'):
            self.material_type = 'OCTANE' if context.scene.render.engine == 'octane' else 'BLENDER'
        return ImportHelper.invoke(self, context, event)

    def draw(self, context):
        self.layout.prop(self, 'contents')
        if self.contents != 'CAMERA':
            self.layout.prop(self, 'assetPath', text='XModels folder')
        if self.contents != 'INSPECT':
            self.layout.prop(self, 'cue_sheet_path')
            self.layout.prop(self, 'obj_snapshot_path')
        if self.contents == 'SCENE':
            self.layout.prop(self, 'material_type')
            header, body = self.layout.panel('t6gr_model_tracks', default_closed=True)
            header.label(text='Model tracks')
            if body:
                body.column().prop(self, 'model_categories', expand=True)
        elif self.contents == 'INSPECT':
            self.layout.prop(self, 'list_format')
            self.layout.label(text='Find the model list in the Text Editor after inspection.')
        if self.contents != 'INSPECT':
            header, body = self.layout.panel('t6gr_pov_sync', default_closed=True)
            header.label(text='POV synchronization')
            if body:
                body.prop(self, 'pov_reference_path')

    def import_options(self):
        options = {name:getattr(self,name) for name in ('preset','world_scale','model_units','material_type','texture_folder','frame_offset','timing','motion_storage','camera_active')}
        # Camo belongs to the separate material tool. Ignore legacy presets and
        # remembered operator values, including direct EXEC_DEFAULT calls.
        options['bo2_camo'] = 'NONE'
        options['obj_snapshot_path'] = bpy.path.abspath(self.obj_snapshot_path) if self.obj_snapshot_path else ''
        options['cue_sheet_path'] = bpy.path.abspath(self.cue_sheet_path) if self.cue_sheet_path else ''
        if self.pov_reference_path:
            options['pov_reference_path'] = bpy.path.abspath(self.pov_reference_path)
            options['camera_active'] = False
        options['categories'] = set() if self.contents == 'CAMERA' else set(self.model_categories)
        options['scene_effects'] = self.contents != 'CAMERA'
        return options

    def finished(self, result):
        r = result['report']
        summary = '%d frames, %d model tracks' % (r['frames'], r['tracks'])
        warning = bool(r['issues'])
        if props := r.get('external_props'):
            summary += ', %d OBJ placements' % props['instances']
        if cues := r.get('iris_cue_sheet'):
            summary += ', %d cue markers added' % cues['added']
            if cues['outside_capture']:
                warning |= not (cues['added'] or cues['embedded_duplicates'])
                summary += ', %d cues outside take' % cues['outside_capture']
        self.report({'WARNING' if warning else 'INFO'}, summary + '. See ' + result['master']['t6gr_report'])
        return {'FINISHED'}

    def execute(self, context):
        wm = context.window_manager
        roots = [bpy.path.abspath(p) for p in (self.assetPath, self.extra_asset_path) if p]
        wm.progress_begin(0, 100)
        if self.contents == 'INSPECT':
            try:
                text, take = importer.inspect_take(self.filepath, roots, self.list_format == 'NAMES')
                counts = take['models_by_status']
                problems = counts.get('missing', 0) + counts.get('ambiguous', 0)
                self.report({'WARNING' if problems else 'INFO'},
                            '%d tracks, %d required models. Text Editor: %s' %
                            (take['source_tracks'], take['required_model_ids'], text.name))
                return {'FINISHED'}
            except Exception as exc:
                self.report({'ERROR'}, str(exc))
                return {'CANCELLED'}
            finally:
                wm.progress_end()
        if not bpy.app.background:
            self._steps = importer.import_steps(context, self.filepath, roots, **self.import_options())
            self._timer = wm.event_timer_add(0.01, window=context.window)
            wm.modal_handler_add(self)
            context.workspace.status_text_set('Importing T6GR — Esc cancels and restores the scene')
            return {'RUNNING_MODAL'}
        try:
            result = importer.import_recording(context, self.filepath, roots, **self.import_options(),
                progress=lambda value:wm.progress_update(100*value))
            return self.finished(result)
        except Exception as exc:
            self.report({'ERROR'}, str(exc))
            return {'CANCELLED'}
        finally:
            wm.progress_end()

    def cleanup(self, context):
        context.window_manager.event_timer_remove(self._timer)
        context.window_manager.progress_end()
        context.workspace.status_text_set(None)

    def modal(self, context, event):
        if event.type == 'ESC':
            try:
                self._steps.close()
            finally:
                self.cleanup(context)
            self.report({'INFO'}, 'T6GR import cancelled; previous scene restored')
            return {'CANCELLED'}
        # Blender 5.2 Event does not expose the originating Timer object.
        if event.type != 'TIMER':
            return {'RUNNING_MODAL'}
        try:
            # Drain cheap work within one UI tick while still yielding to Esc
            # and redraws between batches of recorded poses.
            deadline = time.perf_counter() + 0.025
            progress = next(self._steps)
            while time.perf_counter() < deadline:
                progress = next(self._steps)
            context.window_manager.progress_update(100 * progress)
        except StopIteration as done:
            self.cleanup(context)
            return self.finished(done.value)
        except Exception as exc:
            self.cleanup(context)
            self.report({'ERROR'}, str(exc))
            return {'CANCELLED'}
        return {'RUNNING_MODAL'}

def menu_import(self, context):
    self.layout.operator(T6GRImporter.bl_idname, text='T6GR recording (.t6gr)')

def register():
    from . import clip_browser, extend_actor, game_clip, motion_edit
    game_clip.register()
    bpy.utils.register_class(extend_actor.T6GR_OT_extend_actor)
    bpy.utils.register_class(motion_edit.T6GR_OT_prepare_keys)
    bpy.utils.register_class(motion_edit.T6GR_OT_show_tracks)
    bpy.utils.register_class(motion_edit.T6GR_PT_animation)
    clip_browser.register()
    bpy.utils.register_class(T6GR_OT_edit_rig)
    bpy.types.VIEW3D_MT_object_context_menu.append(edit_rig_menu)
    bpy.utils.register_class(T6GRImporter)
    bpy.types.TOPBAR_MT_file_import.append(menu_import)
    camera_compat.register()

def unregister():
    bpy.types.VIEW3D_MT_object_context_menu.remove(edit_rig_menu)
    from . import clip_browser, extend_actor, game_clip, motion_edit
    clip_browser.unregister()
    bpy.utils.unregister_class(motion_edit.T6GR_PT_animation)
    bpy.utils.unregister_class(motion_edit.T6GR_OT_show_tracks)
    bpy.utils.unregister_class(motion_edit.T6GR_OT_prepare_keys)
    bpy.utils.unregister_class(extend_actor.T6GR_OT_extend_actor)
    game_clip.unregister()
    bpy.utils.unregister_class(T6GR_OT_edit_rig)
    camera_compat.unregister()
    bpy.types.TOPBAR_MT_file_import.remove(menu_import)
    bpy.utils.unregister_class(T6GRImporter)

