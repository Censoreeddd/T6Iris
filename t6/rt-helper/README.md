# Ray tracing helper (experimental)

`rthelper.exe` is a 64-bit program that does the ray tracing of T6iris's ray traced lighting on the graphics card
(DXR 1.1 inline ray queries). The game is 32-bit and a 32-bit program can't use DXR, so the plugin sends the camera, the map
and the moving things to this program through shared memory and reads the lit picture back from shared textures.

Without it the plugin traces with its own pixel shader (slower and noisier, the map only).

## Files

| File | What it is |
| --- | --- |
| `helper.cpp` | The program: the DXR device, the acceleration structures, the shared memory and textures |
| `helper.hlsl` | The compute shaders of the lighting (`main`, `probeUpdate`, `fogScatter`, `fogIntegrate`) |
| `pathtrace.hlsl` | The path traced picture's passes (`ptTrace`, `ptTemporal`, `ptFilter` compiled four ways, `ptExpose`, `ptFinal`). **Not used yet**: the helper leaves the path tracer out (`kPathTracing` in `helper.cpp`) because `ptTrace` reads a grid of lights per cell that nothing builds; it is still compiled so the file stays in step |
| `lightgrid.h`, `glassnormals.h` | Helpers for `helper.cpp` |

## Building

`BUILD-T6IRIS-RT.bat` (in the build folder) builds the plugin with the ray tracing compiled in (it sets `IrisRT=1`, which
defines `IRIS_RT`, and `IrisBuildScratch`, so the objects go to their own `rt-obj` folder and `BUILD-T6IRIS.bat`'s are left
alone; `build-t6.ps1` is the same one) and then runs `build-rthelper.ps1`, which compiles the twelve shaders with `dxc` (from
the Windows SDK) and `helper.cpp` with the x64 `cl`, into the game's `Plugins\T6iris\rt` (its log is `build-rthelper.log`).
`BUILD-RTHELPER.bat` runs only that part.

## Using it

1. Build with `BUILD-T6IRIS-RT.bat`.
2. Start the game, load a film, open the Look tab and its last panel, Ray Tracing (experimental), and tick Enable ray tracing.
3. The first time, the picture's shaders compile (about 3 minutes, a bar shows it; they are cached afterwards). Then the plugin exports the map to
   `Plugins\T6iris\rt\soup-nightclub`, starts `rthelper.exe` there (hidden; its log is `helper.out.txt` beside it) and shows the traced picture.
4. Hold to compare shows the game's own picture at the same camera.

`IWXMVM.log` has the lines to look at: `RT helper:`, `RT soup`, `Custom shadow geometry`, `RT map lights`, `Actor capture`.

If the helper quits (it can not find the graphics card, a shader is refused, ...) the panel says so, in red, with the last lines of
`helper.out.txt`, and offers "Start the helper again"; the slower in-game tracer draws meanwhile. The same text is in `IWXMVM.log`
(`RT helper: it quit`). A helper that runs but is still not connected a minute after it started is logged once
(`RT helper: not connected a minute after it started`).

The helper traces at most 30 pictures a second (since v711; with no limit it traced for every frame the game draws, as fast as the graphics card
allowed, took most of the card, made the game's frames uneven and the players' light shimmer), so it shares the card with the game.
Performance, "DXR helper" shows what a trace costs and how many a second there are (the game's log repeats it every 30 s:
`RT helper: ... traces a second, ... ms of the GPU for each`). "Most helper traces a second" (`rt_helper_rate` in `rt-look.json`) limits them:
the plugin writes the number into the shared memory (`fxPad[2]`) and the helper leaves frames out until the time is up (0: every frame). It is not
used while the frame lock or the path tracer is on.
"Most of the video card the helper may use" (`rt_helper_share`, 25 % unless changed; v712) limits what a trace may cost the game: after a trace that kept
the card busy for B ms, the next one starts B x (100 / share - 1) ms later (the plugin writes the percent into `sceneLightPad[2]`; 0: no limit). In a
light scene this changes nothing (the 30 a second bind first); in a big one (the nightclub with 17 players and civilians: a trace of 25 ms and more) the
helper traces 8-12 times a second instead of 18 and the game's frames keep their pace. The game's log says every 30 s how even its frames were and how old
the helper's light was when they used it (`RT helper: the game's frames took ...`), and the helper's own line (repeated in that log) counts how often a copy
of the players was torn by the plugin's next write and made again, and how often the helper took the camera of the frame the players belong to
(the plugin stamps the players with that frame's number, bit 31 set, in `ActorShared::frame`). With the helper running, the plugin lets go of its own memory copy of the map's BVH (105 MB on the nightclub; the video card
keeps one): the LED screens' sound is then not blocked by walls.

The helper's picture of the players is swapped for its next trace a few times a second (8 in a big scene), and the light on a player used to change in a
step each time. The light the helper finds on a player also depends a little on the camera it traced from: until v713 the bounce light on a player was
looked up a little way towards that camera, so a soldier looked dimmer and cooler while the camera moved and lit up some frames after it stopped. Since
v714 the helper looks the bounce up along the player's own normal instead (`probeBias` in `main`, helper.hlsl; the map's surfaces are unchanged), and
the plugin smooths what is left. It keeps a smoothed copy of what the players' look-up reads (two RGBA16F textures, w x 2h, the light with its hit
distance and the marker band; the log says `RT helper: smoothed light of the players`). Each frame one full-screen pass (`actorSmoothPS`, compiled at run
time, `RtActorSmoothPass` in RtHelper.inl, run inside `RunRtDenoise`) mixes a share of the helper's newest trace into the copy the frame before left:
1 - exp(-dt / tau) of it, with dt the time since the last frame and tau "Smoothing time" (`rt_actor_smooth`, 0.25 s by default, 0 = off). A new trace has
its own camera, so the smoothed light is carried over to it by world position (the hit distance in the alpha; a texel that was not a player there, or
lies at another depth, keeps nothing and takes the trace as it is). The final pass then reads the smoothed copy instead of the helper's texture
(`hFade.z` in the shared constant buffer). "Smooth the players' light over time" (`rt_actor_blend`) turns it off; it is not used while the frame lock or
the path tracer is on. If the pass does not compile or there is no room for the textures, the players are lit from the helper's newest texture alone.
The log repeats every 30 s how often it ran (`RT helper: the players' light was smoothed over time on N of M frames ...`).

The two shared textures have no lock, and the plugin's frames wait a while in the game's GPU queue before they run, so the helper must not
write a texture while a queued frame still has to read it (that frame would light the map from a newer trace than the camera it reprojects
with). `sceneLightPad[slot]` in the shared memory holds, for each texture, the number of frames the plugin has read it in (low 16 bits) and the
number its GPU has got past (high 16 bits; an event query closes every lab frame). Before the helper copies a trace into a texture it waits
until the two halves are equal, 45 ms at most; its 2-second line in `helper.out.txt` ends with how often it had to wait (`reads waited N times
(X ms each), gave up M`), and the game's log (`RT helper: the GPU finished a frame's reads ...`) says how long the GPU took to get through them.
