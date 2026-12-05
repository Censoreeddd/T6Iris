import bpy
from octane.utils import utility

scene=bpy.context.scene
layer=bpy.context.view_layer
passes=layer.octane
graph=utility.find_active_render_aov_node_tree(layer)
if graph is not None and 43 not in utility.get_view_layer_render_pass_ids(layer):
    raise RuntimeError('The existing AOV graph must include Denoised Beauty. Its connections were preserved.')
if graph is None:
    passes.render_pass_style='RENDER_PASSES'
    passes.use_pass_denoise_beauty=True
active,_=utility.find_active_imager_data(scene)
active.imager.denoiser=True
active.imager.denoiser_type='Octane AI denoiser'
active.imager.denoise_once=True
active.imager.min_denoise_samples=16
active.imager.denoiser_original_blend=0
settings=scene.octane
settings.use_octane_export=True
settings.octane_export_mode='SEPARATE_IMAGE_FILES'
settings.octane_export_file_type='PNG'
settings.octane_integer_bit_depth='16_BIT'
settings.octane_export_ocio_color_space_name='sRGB(default)'
settings.octane_export_force_use_tone_map=True
settings.reuse_blender_output_path=True
settings.octane_export_prefix_tag='Denoised_'
settings.octane_export_postfix_tag=''
settings.render_pass_export_settings.clear()
names=utility.get_customized_aov_output_names(layer)
for pass_id in utility.get_view_layer_render_pass_ids(layer):
    item=settings.render_pass_export_settings.add()
    item.pass_id=pass_id
    item.pass_name=utility.get_render_pass_name_by_id(pass_id,names)
    item.need_export=pass_id==43
