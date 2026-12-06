# Experimental native OAT map + T6GR GLB path

This prototype is isolated from the supported T6GR importer and package scripts. It consumes the patched OAT T6
`*.gfxworld.json` index and adjacent `.vd0`, `.vd1`, `.idx` files, then builds a Blender mesh for the static-world
surfaces. It imports the T6GR POV through the existing camera-only importer and can import actor XModel `.glb`/`.gltf`
assets, validate their skin joints against T6GR bone names, and key those bones with the existing T6GR pose sampler.

## What is currently supported

- The dump schema written by `.t6gr-oat-build/t6-gfxworld-dumper.patch`: world counts, materials, surfaces,
  static-model rows, brush-model rows and raw vertex/index sidecars.
- Static surfaces in the first `staticSurfaceCount` entries. The current reader uses the patched export's 36-byte
  `vd0` vertex stride, XYZ at byte 0, and half-float UV0 at byte 20. Each surface's `o0` byte offset locates
  its vertex array, so padding between arrays is handled.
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
- GfxWorld materials retain source material and image names. With `--texture-root`, the prototype packs available
  DDS color maps and reports missing images. Octane uses its add-on's material converter. BO2 shader graphs,
  lightmaps, additional map texture channels, and alpha behavior still need scene-level verification.
- Scene properties request a renderer and resolution; this prototype does not render or verify Cycles/Octane results.

## Inputs and invocation

The `.gfxworld.json` file must sit next to the matching `.vd0`, `.vd1`, and `.idx` sidecars. Model GLBs are resolved
by exact case-insensitive basename matching to the T6GR model dictionary. Every model must resolve to one file only.

Run from Blender's Python environment after the T6GR tools are available beside this module:

```text
blender --background --python build_scene.py -- take.t6gr map.gfxworld.json scene.blend --glb-root oat-xmodels
```

This path does not call GrayWolf, does not invoke OAT, and does not modify or install into the B1 game folder. It
expects OAT dump files and GLBs to have been produced separately.

For a local test from game files, run `export_take.ps1` with the patched `Unlinker.exe`, Blender, the map fastfile,
the existing T6GR take, and a new working directory. The runner writes the extraction and Blender logs there.
Pass shared zones through `-AssetZone` if needed. Take 9 uses `common_mp.ff`, `faction_pmc_mp.ff`, and `faction_fbi_mp.ff`.
