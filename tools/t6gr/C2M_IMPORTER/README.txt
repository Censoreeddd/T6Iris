C2M Blender Importer 0.3.3
Blender 5.2.2 | BO2 C2M v1/v2 | Cycles, EEVEE, Octane

INSTALL
Preferences > Add-ons > Install from Disk: select C2M-Blender-Importer.zip.
Enable C2M Map Importer. File > Import > CoD Map (.c2m): choose the renderer
and source .c2m map. Octane needs its own compatible add-on, server and license.
This add-on does not install Octane or modify its server/licensing settings.

Keep exported_maps and exported_images together under the exporter folder:
  exported_maps/black_ops_2/map_name.c2m
  OR exported_maps/black_ops_2/map_name/map_name.c2m
  exported_images/black_ops_2/<textures>
Both layouts are detected. No user's drive is hard-coded in this add-on.

OPTIONS
Renderer: native Blender shader nodes for Cycles/EEVEE; native Octane nodes
for Octane. These are separate backends, not interchangeable shader networks.
Use selected renderer: switch engines without replacing the world or kernel.
Import content: props, materials, and lights can be independently selected.
Materials and textures: optional texture-folder override and .blend material
library; DirectX/OpenGL normals and editable glass/water approximations.
World and lighting: preserve the world by default. Game-sky replacement needs
a usable exported sky texture; cubemap reconstruction is not guaranteed.
Octane daylight/exposure adjustment is optional and disabled by default.
Advanced: clean up data created by an import if it fails unexpectedly.
C2M sidebar: retains FBX export and Octane texture/prop repair tools.
FBX does not preserve native Octane node networks.

MATERIAL CONVERSION
Source texture roles and BO2 technique metadata determine alpha use: opacity
for cutouts/blends, gloss converted to roughness for opaque x0 techniques.
Color is sRGB; normals, specular, gloss and opacity are data textures.
DirectX normals invert green once. Octane uses numbered source UV sets.
Existing vertex-weighted layers and multiply-decal paths are preserved.
Source color/specular tints are applied in both backends. Explicit unlit
materials use editable emission; game intensity is not calibrated wattage.
Static BO2 sw4_3d_unlit_1layer screens bind Layer1Map as sRGB color and
editable emission, with hdrAmount as a relative starting intensity. Dynamic
scroll/rotation, layered animation and game-specific reflection math are not
reconstructed. Validation renders exclude Blender's unrelated startup cube;
the importer itself preserves pre-existing scene objects.
Glass uses shader context, not just a name. Opaque facades remain opaque.
Names alone do not establish PBR metalness, thickness, or measured materials.
Octane props use visible linked objects sharing source meshes/materials.
Static/dynamic collections are separate; health/destroyed-model names are
metadata, not destruction animation. Entity text is retained; entity-only
placements are not automatically duplicated over explicit placements.

CUSTOM MATERIAL LIBRARIES
Select a local .blend in Materials and textures > Library. Templates can use
complex node groups. Compatible materials are copied; originals stay intact.
No script from the library is executed. Template names match one of:
  exact source material name, e.g. mtl_foliage_dandelion
  layered source names joined with ::
  techset:<exact technique>, e.g. techset:t0c0n0
Unmatched/incompatible templates fall back to generated materials.
Octane templates require connected native material nodes; Blender templates
require connected Blender BSDF/emission nodes. Libraries are not converted
between renderers.

Optional image-node custom properties:
  c2m_texture_role = colorMap, normalMap, specularMap, detailMap, etc.
  c2m_layer = 1 (one-based source layer, default 1)
colorMap also matches source colorOpacity/colorGloss. Use Octane Alpha Image
for alpha-only bindings. Tagged nodes receive source images and explicit UV
projections, including inside copied groups. Untagged nodes retain the library
author's data and links. Add properties to the node, not its image datablock.
Custom water/detail/animated shader implementations remain author-controlled.

BO2 EXPORT SETTINGS
Required: Export .C2M and Export Images. TGA/PNG are practical choices.
Enable static and dynamic models for complete placements. LODs are optional;
leave off for the main cinematic scene unless alternates are needed.
Merge By Material reduces map objects; disable for finer surface separation.
Use Partitions has no BO2 loader effect in inspected C2M 3.0.5.
Auto Export affects convenience, not shading quality.
OBJ backups and external JSON/TXT reports are optional. Binary .c2m metadata
is authoritative here. This release does NOT consume external Instances,
Materials, Lights or Techsets JSON. Enabling them adds no automatic shaders.

LIMITS / VALIDATION
This reconstructs a scene, not the complete BO2 renderer. Custom water,
animated screens, detail-normal math, effects and some constants are still
approximate/unsupported. Read C2M Import Report in Blender's Text Editor.
Old Raid v1 and new Dockside v2 were used for compatibility checks. Package
registration, full map import, renderer selection, texture lookup and library
binding are validated separately from final visual equivalence.
Native Octane nodes were tested with the installed 32.1 add-on. Final GPU
appearance validation requires a working compatible Octane server.
Other legacy game paths remain included but are not newly certified here.
Source coordinates are converted once from COD units to meters.

CREDITS / LICENSE
Original importer/game shader code: SHEILAN and original contributors.
This distribution adds compatibility and renderer-workflow modifications.
GPL-3.0-or-later; see LICENSE.txt and existing per-file notices.
The archive contains no game assets, C2M exporter, or Octane software.

AUTOMATIC LIGHTING (0.3.3)
No manual light-scale adjustment is required for the defaults. Existing world,
kernel and camera exposure are preserved. Imported SUN is retained but disabled
when a connected Octane daylight is detected, avoiding duplicate sunlight.
Mesh emitters are classified only after an unlit technique is identified.
Base relative radiance: screen 0.4, sign/LED 0.8, lamp 2, flood fixture 4,
backdrop/decal 0.15, unclassified 0.25; source variation is sqrt-compressed
and limited to 2x. Backdrops/decals/unclassified unlit do not illuminate
diffuse surfaces or volumes. These are art-directed defaults, not measured
watts or a pixel-exact recreation of the game lighting.
Spot/point lights use bounded square-root intensity mapping; SUN base 0.5.
Source positions, directions, colors and cone angles remain intact.
