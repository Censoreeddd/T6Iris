# Experimental native OAT map + T6GR GLB path

This prototype is isolated from the supported T6GR importer and package scripts. It consumes the patched OAT T6
`*.gfxworld.json` index and adjacent `.vd0`, `.vd1`, `.idx` files, then builds a Blender mesh for the static-world
surfaces. It imports the T6GR POV through the existing camera-only importer and can import actor XModel `.glb`/`.gltf`
assets, validate their skin joints against T6GR bone names, and key those bones with the existing T6GR pose sampler.

## What is currently supported

- The dump schema written by `.t6gr-oat-build/t6-gfxworld-dumper.patch`: world counts, materials, surfaces,
  static-model rows, brush-model rows and raw vertex/index sidecars.
- Static surfaces in the first `staticSurfaceCount` entries, read in bulk with numpy (`world.py`; the carrier's 87,591
  vertices take about a second and a half including its 222 materials). The reader uses the patched export's 36-byte
  `vd0` vertex stride: XYZ at byte 0, the vertex colour at 16, half-float UV0 at 20, and the game's normal at 24
  (signed 10:10:10:2). The `vd1` array holds one more UV map per decal layer (UV1 to UV3). Each surface's `o0` and `o1`
  byte offsets locate its arrays, so padding between arrays is handled. A surface that shares another's vertices
  (`vc` of 0) is read from that array.
- The surfaces' materials are built from the game's own material files (`bo2_material.py`), the way C2M builds them:
  the techset says whether the colour map's alpha is a cutout, a blend or the gloss; the normal map is flipped from
  DirectX to OpenGL; the specular map's alpha becomes roughness; a decal layer is mixed in through its own UV map with
  the weight the vertex colour carries (green, blue, alpha for layers two to four); a multiply decal darkens what is
  under it. The scene builder asks the Unlinker for `--include-assets material` once per zone file
  (`materials-<hash>` in the cache) and reads `materials/<name>.json` from there. A surface made of several layers
  (`*57n_95(wpc/a:wpc/b)`) has one generated file, `materials/generated/_57n_95.json`, that names every layer's
  pictures (`colorMap`, `colorMap1`, `normalMap2`, ...) and, in its techset, how each decal goes on (`b1c1` blended,
  `m2c2` multiply, `t1c1n1s1` tested); that file is read first, so a decal whose own material no zone holds is still
  drawn. Failing that, each layer is looked up in the map's materials and then in common_mp's, and a material with no
  file falls back to the world dump's entry, which names only the first layer's colour, normal and specular maps.
- Props and actors lose the importer's bone clutter: the glTF importer's icosphere bone shapes are deleted, bones are
  drawn as sticks and put in a hidden `T6GR bones` collection (skinning and keying still work; *Edit T6GR Rig* shows
  them), and a static prop's armature is taken apart so the prop can be merged into one mesh object. Normal maps of
  props and actors are flipped from DirectX to OpenGL as the map's are.
- The map cache (`--map-cache`) is keyed by the converter's own files, the dump, and the name, size and modified time
  of every material file, picture and prop model, so reading a map back costs a stat per file, not a hash of every
  picture. A cached map is named `<generation>-<digest>.blend`, the generation being taken from the converter's own
  files; when a new one is written, the cached maps of any other generation (they can never be read again) and
  half-written files a day old are removed, so an update does not leave a copy of every map behind.
- T6GR camera import through `io_anim_t6gr.importer` with `categories=[]`.
- OAT GLB skin-joint coverage checks and a Blender armature adapter. Rigid GLBs can restore a single root bone
  when the OAT XModel metadata names the same bone as T6GR.
- Static placements can instance the exported model GLBs. The report lists models that could not be placed.
- Props stay light to move around in. `viewport.py` folds a prop's root empty and per-material mesh objects into one
  mesh object (only when they all sit at the origin and nothing animates, rigs or modifies them), and the placement
  empties are hidden in the viewport. Geometry, normals, UVs, colour attributes, materials and renders are
  unchanged; a map's props come to about a third of the objects Blender has to draw on each redraw.
- Recorded dimensions when available and a Cycles (on the GPU when Blender has one set up) or optional Octane
  scene-engine selection. The scene builder
  does not render. An optional `--map-cache` directory stores the static collection for reuse across takes.

## Not implemented or not verified

- The Rush test reopened 126,925 world triangles, 4,780 static placements, and nine T6GR animation tracks from
  seven extracted models. It kept the capture's 2,923 samples at 1,000 fps and its 1920×1080 frame size.
  This path remains separate from the T6Iris Record panel and release package.
- OAT GLB bone names can be compared to T6GR dictionary names, but actual armature rest transforms, T6GR-vs-GLB
  axis/unit alignment, weapon attachments and playback still require the real Rush GLBs and a Blender playback check.
- Inline brush-model surfaces and their entity transforms are not composed.
- GfxWorld materials retain source material and image names. With `--texture-root`, the builder packs the DDS pictures
  each material names and reports the ones it could not find. Octane uses its add-on's material converter. Lightmaps
  are not reconstructed, and the layered shader graph has been compared with C2M's on one map (mp_carrier) rather than
  on every map. Four-layer surfaces' fourth UV map (`UV3`) is read by the same rule as the others but is the least
  checked.
- Scene properties request a renderer and resolution; this prototype does not render or verify Cycles/Octane results.

## Inputs and invocation

The `.gfxworld.json` file must sit next to the matching `.vd0`, `.vd1`, and `.idx` sidecars. Model GLBs are resolved
by exact case-insensitive basename matching to the T6GR model dictionary. Every model must resolve to one file only.

Run from Blender's Python environment after the T6GR tools are available beside this module:

```text
blender --background --python build_scene.py -- take.t6gr map.gfxworld.json scene.blend --glb-root oat-xmodels \
    --texture-root map-assets --material-root map-assets --material-root common-materials
```

Each `--material-root` is a folder that holds a `materials` directory written by the Unlinker (`--include-assets
material`); the first folder that has a material wins. Without any, the map is built from the world dump's own
material entries.

This path does not call GrayWolf, does not invoke OAT, and does not modify or install into the B1 game folder. It
expects OAT dump files and GLBs to have been produced separately.

For a local test from game files, run `export_take.ps1` with the patched `Unlinker.exe`, Blender, the map fastfile,
the existing T6GR take, and a new working directory. The runner writes the extraction and Blender logs there.
Pass shared zones through `-AssetZone` if needed. Take 9 uses `common_mp.ff`, `faction_pmc_mp.ff`, and `faction_fbi_mp.ff`.
