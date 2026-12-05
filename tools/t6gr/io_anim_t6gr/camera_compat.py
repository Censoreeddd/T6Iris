"""Keep imported camera grading passive alongside optional Photographer."""
import bpy
from bpy.app.handlers import persistent

MARKER = 't6gr_preserve_scene_grading'


def preserve_grading(camera, *, mark=False):
    if mark:
        camera[MARKER] = True
    if not camera.get(MARKER, False):
        return
    if hasattr(camera, 'photographer'):
        for field in ('reset_exposure', 'reset_wb'):
            if getattr(camera.photographer, field, False):
                setattr(camera.photographer, field, False)
    elif mark:
        camera['photographer'] = {'reset_exposure': False, 'reset_wb': False}


@persistent
def restore_imported_camera_flags(_):
    for camera in bpy.data.cameras:
        preserve_grading(camera)


@persistent
def before_frame(scene, *_):
    # Octane evaluates subframes on its render thread. Prepare these flags
    # before rendering, then avoid scene mutations during that sampling.
    if bpy.app.is_job_running('RENDER'):
        return
    if scene.camera:
        preserve_grading(scene.camera.data)


@persistent
def before_render(scene, *_):
    if scene.camera:
        preserve_grading(scene.camera.data)


HOOKS = (
    (bpy.app.handlers.load_post, restore_imported_camera_flags),
    (bpy.app.handlers.frame_change_pre, before_frame),
    (bpy.app.handlers.render_init, before_render),
    (bpy.app.handlers.render_pre, before_render),
)


def register():
    for callbacks, function in HOOKS:
        if function not in callbacks:
            # Load after existing preference-copy handlers. Before each frame
            # and render, protect against a later-enabled Photographer as well.
            if callbacks is bpy.app.handlers.load_post:
                callbacks.append(function)
            else:
                callbacks.insert(0, function)


def unregister():
    for callbacks, function in HOOKS:
        if function in callbacks:
            callbacks.remove(function)
