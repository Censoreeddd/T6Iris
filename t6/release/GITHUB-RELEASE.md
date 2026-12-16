# T6Iris 1.5.1

A movie-making editor for **Black Ops II** films (theater demos), on the Redacted client.

> **Test release.** Things may break: if something goes wrong, see *Reporting a problem* below.

## Download

Get **T6iris-1.5.1.zip** from the assets below, then follow `INSTALL.txt` inside it:

1. Close the game.
2. Copy the `Plugins` folder from the zip into your Black Ops II folder (the one with the Redacted client) and let it merge. That is all the copying: the packs of the campaign's and the Zombies' animations and of the characters are in it (`Plugins\T6iris\packs`), so there are no other files to place. If `T6iris-*.bin` files from an earlier version are next to `t6mp.exe`, delete them.
3. Open `Redacted.ini` in the Black Ops II folder and, under `[Plugins]`, set `AllowUnofficial = 1` (add both lines if they aren't there).
4. Start the game with Redacted, and press **F1** to show or hide the editor.

To export a film to Blender, choose your own `blender.exe` (Blender 5.2 or newer) once in the Record tab's *3D* section, in *T6GR export*, under *Blender setup*. The export's tools are in the zip's `Plugins` folder (`Plugins\T6iris\t6gr`) and read your own copy of the game: there is nothing else to download.

If the game crashes as it starts, try it with other plugins taken out of the `Plugins` folder, and send `IWXMVM.log`.

## What's in it

- **Cameras:** free, dolly (campaths with keyframes) and bone cameras; lenses (kinds of lens, fisheye, chromatic aberration), depth of field with bokeh and tilt shift, shake, lens flares and lens dirt.
- **Look:** colour grading, sky, weather and fog (with presets of your own), **Global Lighting**, a **Low Poly** look, any of the game's dvars with a control of its own, your own game `.cfg` files, and ReShade's effects keyed in a tab of their own.
- **Scene:** actors (any multiplayer character, the campaign's named people and civilians and the Zombies maps' zombies) with animations, guns, shots and hits; **loadouts** for the film's players; killstreaks with moving parts, lights, exhaust and blasts; props and effects (dragged in from their browsers) and pictures of your own. An actor can **shoot at** another.
- **Record:** ProRes or video straight from the game, and multi-pass streams: Full frame, **Green screen**, World only, Depth, Normals and **Wireframe**.
- **Blender:** a stretch of the film built as an editable Blender scene: the map and its props, the characters with their guns, effects, lights, the camera and every movement (the *3D* section of the Record tab).
- **Addons:** extra features you install from a tab of their own, the first being **Ray Tracing** (experimental): the film's picture lit by rays.
- **The editor:** tabs as icons, a choice of eight looks in Preferences (Classic, Studio, Cockpit, Motion, Glass, Workbench, Composite and Paper), and the Alte Haas Grotesk font.

## Screenshots

![Soldiers, dogs and Warthog jets placed on a bridge at sunset, with the Look tab's Sun settings](https://raw.githubusercontent.com/Censoreeddd/T6Iris/main/docs/images/t6/scene.webp)

**Actors, killstreaks and the sun.** Soldiers and dogs placed as actors with their animations, and a Lightning Strike's Warthogs flying over, all on the film's timeline. The Look tab's **Sun** sets the light's colour, temperature, strength, elevation and rotation, here a low warm sunset; it can be aimed on the picture, taken from the camera or put behind it.

![The same soldiers lit only by coloured lights in the dark, with the Camera tab's lens, lens flare and lens dirt](https://raw.githubusercontent.com/Censoreeddd/T6Iris/main/docs/images/t6/camera.webp)

**Lens, flares and dirt.** The dolly camera through a 22 mm lens with barrel distortion, a **lens flare** streaking from the green light and **lens dirt** from an image catching the glow. The lens also offers fisheye, any focal length from 8 to 300 mm, kinds of lens to start from and chromatic aberration, and depth of field can follow it.

![Three coloured spot lights on the actors, with the Light settings: kind, colour, intensity, radius, cone, softness, placement and flicker](https://raw.githubusercontent.com/Censoreeddd/T6Iris/main/docs/images/t6/lights.webp)

**Lights.** Point and spot lights you place and key over time: colour, intensity, radius, the cone and its softness, aimed at the crosshair or moved with a gizmo, following an actor or a player, and flickering if you like. Here three spot lights (blue, purple and red) light the actors in a map darkened with a game `.cfg`.

![The Depth pass: near things light, far things dark, fading out at 240 units](https://raw.githubusercontent.com/Censoreeddd/T6Iris/main/docs/images/t6/depth.webp)

**Depth pass.** A black-and-white depth stream for depth of field and fog in your editor, with the distance it fades out at set on the stream.

![The Green screen pass: the actors and the jets over green, with the Players, Actors, Props, Guns and World ticks](https://raw.githubusercontent.com/Censoreeddd/T6Iris/main/docs/images/t6/green-screen.webp)

**Green screen.** Everything you don't keep turns green for keying. Tick what stays: **Players**, **Actors**, **Props**, **Guns** and the **World** (here kept, so only the sky is green).

![The Normals pass: surfaces coloured by which way they face, with the list of streams](https://raw.githubusercontent.com/Censoreeddd/T6Iris/main/docs/images/t6/normals.webp)

**Normals pass and the streams.** Surfaces coloured by the way they face, for relighting in compositing. Multi-pass recording captures any of these streams at once, frame for frame: **Full frame**, **Green screen**, **World only**, **Depth**, **Normals** and **Wireframe**.

## New in 1.5.1

The Ray Tracing addon is unchanged (still 1.0.0): if you installed it with 1.5.0, it keeps working.

- **The editor's Sun and Global Lighting light the ray traced picture.** The Look tab's *Sun* section (its colour, strength, elevation and rotation, *Night* and *Day*) and *Global Lighting* now change the ray traced players, guns and buildings, not only the game's own picture. Global Lighting counts in stops of exposure (+1 doubles the light, -1 halves it). With an HDRI loaded, the HDRI is the sky and the editor's sun is the sun. Untick *Follow the editor's Sun and Global Lighting* (Ray Tracing panel, on by default) to use the panel's own sun, or the HDRI's, instead.

- **HDRI rotation X, Y and Z.** *HDRI rotation* now turns the HDRI on all three axes (-180 to 180), with a *Reset HDRI rotation* button, and the sky light and reflections turn with it. A line under it shows where the HDRI's own sun is beside the editor's sun, so you can line them up.

- **An HDRI lights the far skyline.** The far hills and skyline are lit by the HDRI (or the time of day) now, so a dark HDRI no longer sits over a bright skyline.

- **Filmtweaks work over the ray traced picture.** The Filmtweaks sliders did nothing while ray tracing was on. They change the ray traced picture now.

- **The Ray Tracing panel is remembered.** Its settings (exposure, grade, HDRI, sun and sky, reflections, map lights, quality) are saved to `iris\rt-look.json` and come back at the next start; most started over every session before. The first time 1.5.1 reads a file from 1.5.0, *Sun azimuth*, *Sun elevation* and *Sun strength* and the fog's *Sun light* and *Sun shafts in fog* go back to their starting values, in case you had turned them up because the sun wasn't working.

- **The sun and sky sliders work with an HDRI and with the map's sun.** *Sun azimuth*, *Sun elevation*, *Sun strength* and *Sun colour* adjust whichever sun lights the picture, and *Sky colour* and *Sky intensity* tint and scale the HDRI or sky. An HDRI with no sun can be given one with *Add a sun to this HDRI*. *Sun shafts in fog* now works in the ray traced fog.

- **Reflections start stronger.** *Reflection strength* now starts at 2.00 and *Surface detail* at 3.00 (both were 1.00). Values you saved are kept.

- **Shine on players and weapons always starts at 2.00.** It is no longer saved, so an old saved 1.00 can't hold it down.

- **The panel says why a control does nothing.** A control the picture isn't using at that moment is greyed out with a line saying why (for example the helper's trace limits while *Lock ray tracing to each frame* is on). *Shadow darkness* only shows in the two debug views that use it.

## Reporting a problem

Send `IWXMVM.log` from your Black Ops II folder (and `IWXMVM.1.log` if there is one), with what you did just before it went wrong. If the game froze or crashed, send it before starting the game again.

## Credits

- **[IWXMVM](https://github.com/reallyluckyy/IWXMVM)**, the editing mod T6Iris is built on, by [reallyluckyy](https://github.com/reallyluckyy) and its contributors: [Caball009](https://github.com/Caball009), [kruumy](https://github.com/kruumy), [lxkast](https://github.com/lxkast), [mallgrab](https://github.com/mallgrab), [imgemmy](https://github.com/imgemmy) and [mrks2](https://github.com/mrks2).
- **[Iris Studio](https://github.com/yerbisonline/IrisStudio)**, the fork of IWXMVM that T6Iris continues.
- **[Plutonium](https://plutonium.pw)**, whose game files Black Ops II runs with.

## Source and licences

T6Iris is under the GPL-3.0, as IWXMVM and Iris Studio are. Its source code is this repository; the libraries and fonts it uses and their licences are listed in `THIRD-PARTY.txt` in the zip.
