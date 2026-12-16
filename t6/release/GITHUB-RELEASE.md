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

The Ray Tracing addon itself is unchanged (it is still 1.0.0), so an install of it from 1.5.0 keeps working; these are changes of the plugin.

- **The editor's Sun and Global Lighting light the ray traced picture.** The Look tab's *Sun* section (*Color*, *Temperature*, *Strength*, *Elevation*, *Rotation*, *Night* and *Day*) and *Global Lighting* changed only the game's own picture, so the ray traced players, guns and buildings did not answer to them. The traced sun is the editor's sun now, and Global Lighting's stops are stops of the traced picture's exposure (+1 doubles the light, -1 halves it). With an HDRI loaded, the HDRI is the sky and the editor's sun is the sun (before, the HDRI's own sun was the only one, and an HDRI's own sun can be very faint). *Follow the editor's Sun and Global Lighting* in the Ray Tracing panel (on by default) turns this off, which leaves the panel's own sun, the map's or the HDRI's. A sun that moves (keyed in the Sun section, or *Night* and *Day*) shortens the bounce light's memory the way a time of day does.
- **HDRI rotation X, Y and Z.** An HDRI could only be turned round the up axis. *HDRI rotation* now has X, Y and Z (-180 to 180) and a *Reset HDRI rotation* button, and the sky light, the sky itself and the reflections turn with the picture. With *Follow the editor's Sun and Global Lighting* on, a line under it gives where the HDRI's own sun is (Elevation and Rotation, as the Sun section gives them) beside where the editor's sun is, so the two can be lined up.
- **An HDRI lights the far skyline.** The maps draw their skyline and hills as flat cards far away, and ray tracing left those in the game's own daylight, so a dark HDRI sat over a bright skyline. With an HDRI or a time of day on, they are lit like a wall facing you, by the sky behind the camera.
- **Filmtweaks work over the ray traced picture.** The ray tracer grades its own picture and puts the game's grade (where the Filmtweaks are) aside, so the Filmtweaks' sliders did nothing with it on. They are applied to the traced picture now, in a pass of their own that runs only while the game's grade is put aside, so they are never applied twice.
- **The Ray Tracing panel is remembered.** Its exposure and grade, the HDRI (its file, rotation and exposure), the sun and sky sliders, the reflections, the map's lights and the quality choices are saved to `iris\rt-look.json` when they change and come back at the next start; most of the panel started over in every session before. A file written by 1.5.0 has *Sun azimuth*, *Sun elevation* and *Sun strength* and the fog's *Sun light* and *Sun shafts in fog* put back to their starting values once, since they had been pushed to make up for a sun that did nothing.
- **The sun and sky sliders work with an HDRI and with the map's sun.** *Sun azimuth*, *Sun elevation*, *Sun strength* and *Sun colour* adjust whichever sun lights the picture (the panel's own, the map's, the editor's or an HDRI's), measured from where they start, so the starting values change nothing. *Sky colour* and *Sky intensity* tint and scale an HDRI, the learned sky or a *Sky Replace* image: the light it gives, the sky itself and what it reflects. An HDRI with no sun in it can be given one with *Add a sun to this HDRI*. *Sun shafts in fog* adds to the fog's *Sun light* in the ray traced picture; it only fed the old fog before.
- **Reflections start stronger.** *Reflection strength* starts at 2.00 and *Surface detail* at 3.00 (*Matte surface sheen* at 0.25), where both started at 1.00; values you have saved are kept.
- **Shine on players and weapons starts at 2.00 every time.** It is no longer saved, so an older saved 1.00 cannot hold it down.
- **The panel says why a control does nothing.** A control the picture isn't reading at that moment is greyed out with a line that says why: the helper's trace limits and the smoothing of the players' light while *Lock ray tracing to each frame* is on, the in-game tracer's *Light rays per pixel* and *Map shadow rays per light* while the helper lights the picture, and *Learn lighting from the map sky* while an HDRI is the sky. *Shadow darkness* shows only in the two sun debug views that read it.

## New in 1.5.0

- **Addons tab.** A new tab after Record for features that are not part of the plugin: you install the ones you want, and each has an *On* switch, a *Remove* button and its own controls while it runs. *Download* gets an addon from this project's GitHub releases only after you click and say yes (it shows where it comes from, how big it is and that it holds a program); *Install from file...* takes a package you already have. A package is checked before anything of it is used (its manifest, and the size and SHA-256 of every file), and what is installed again at each start of the game: a file that changed marks the addon *Damaged* instead of running it. An addon's files are in `Plugins\T6iris\addons`. Nothing goes over the network until you click, and then only to github.com and its file hosts.
- **Ray Tracing, the first addon (experimental).** The film's picture lit by ray tracing on the graphics card: the map's lights, sun and lamps and its LED screens as sources of light, bounced light, shadows, reflections, volumetric fog and the light of explosions, muzzle flashes and fire, with the players and their guns lit as part of it. The game is 32 bit, so a small program of the addon (`rthelper.exe`) does the tracing; it needs a graphics card with DXR 1.1 ray tracing (an NVIDIA RTX card, for one) and traces at most 30 pictures a second by default. Install it in the Addons tab, load a film, open the *Ray Tracing* entry and tick *Enable ray tracing*. The first time, its shaders compile (about 3 minutes, a bar shows it; they are kept after that). *Hold to compare* shows the game's own picture at the same camera. If the program quits, the panel says why and offers to start it again.
- **Your lights, HDRIs and camos with ray tracing.** The lights you place light the picture and glow in its air. The traced fog is set in the Ray Tracing panel's *Volumetric fog* and in the fog sliders of the *Legacy Lighting Lab*, which change it too when ray tracing draws the picture; both have *Glow of your lights* (0 to 2) and a finer density slider, and the Legacy Lighting Lab's has a *Reset fog* button. *Load file...* in the HDRI browser opens any `.hdr` or `.exr` wherever it is (the browser also lists `iris\HDRIs`, a folder you pick, `Documents\HDRIS` where there is one, and the files loaded lately). Weapon camos show, the Camera tab's lens flare and lens dirt draw over the picture (*Keep the game's own sun flare* leaves the game's own on), and *Shine on players and weapons* sets how glossy their materials look.
- **Lens types, tilt shift, split diopter and bokeh from a picture.** The Camera tab's *Lens Type* starts from a kind of lens (fisheye, ultra wide, wide angle, standard, portrait, telephoto, macro, two vintage lenses, anamorphic, cinema prime or tilt shift) and sets the lens and the depth of field's bokeh together, as one undo step; *Focal Length* and *Distortion* set the rest, so the two rows of focal length buttons are gone. *Depth of Field* gets a *Tilt Shift* (a band kept sharp, the picture blurring away from it), a *Split Diopter* (a second sharp distance on one side of a line) and a *Bokeh Shape* of *Image*: a picture of your own (a light shape on black, or one cut out of a transparent picture) that every out of focus light is blurred into, in the lens blur and in the cinematic discs. All of them can be keyed like the other rows.
- **Chromatic aberration, and a fisheye that fills the picture.** *Color Fringing* is now *Chromatic Aberration*, the lateral kind: red is read farther out and blue nearer, with the colours between spread over the way as a spectrum, so a strong one smears into a rainbow rather than three copies. The *Vignette* is gone (a project that has one ignores it). A fisheye wider than the game's flat picture can fill ran out of picture at the corners, which went black, and its middle was blown up from a screen-sized picture. The *Field of View* slider now stops where the picture can be filled (138 degrees across at 16:9, 145 circular, 126 at 4:3), the game is told to draw just that much, and the lens reads it with a sharper curve and no longer fades the edges to black. *Lens Flare* and *Lens Dirt* get a *Reset* beside their header, as *Depth of Field* has.
- **Auto focus picks the person in frame.** A player or an actor in the look area is the subject before the nearest sizeable thing (*Prefer People* turns that off; the readout and the marker say "person"). A subject that moves is followed within about a tenth of a second, whatever *Smoothing* is; another thing becomes the subject only after it has stood about 0.15 s, so what passes in front doesn't pull the focus about, and *Smoothing* is now how long the move to a new subject takes, a gentle one that doesn't overshoot.
- **Depth of Field, Lens Flare and Lens Dirt are sections of the Camera tab.** They sit below the *Lens* section, no longer bands inside it, and a lens key picked on the timeline no longer opens the *Lens* section. In the Record tab, a *3D* section holds the *T6GR export* and an *Extras* section holds *Saved ranges*, *Actor cues* and *Re-record a stream*, each still a band that stays open or closed as you left it.
- **Global Lighting.** The Sun section's *Global Lighting* is how much light the world has, in stops from the map's (+1 doubles it, -1 halves it), and can be keyed. It works through the game's own exposure, so the baked light moves too (the sun and sky dvars don't reach it), nothing is clipped as a grade on the finished picture clips it, and each area keeps its own exposure; at 0 it does exactly what the game does. *Night* now lowers it by a stop and a half instead of darkening the picture with the Filmtweaks' *Exposure* (*Day* puts it back).
- **A name for your recordings.** The Record tab's *Output* section has a *Name*. A video that was always `Pass 0.mov` is `<name>.mov`; with several passes each file has its pass after the name (`<name> - Pass 2 - Green screen.mov`), and an image sequence's frames are `<name>_000001.png` in the take's folder. Nothing typed leaves the names as they were. A video already there is still never written over ((1), (2)... is added), and the recipe, camera recording and T6GR files beside it follow the video's name. The box takes only characters that Windows and ffmpeg can take, and a preview under it shows the first file's name.
- **Loadouts for the film's players.** The Scene tab has the *Players* page in Black Ops II now, with a *Loadout* section: change the guns of the film's players, in hand and on the back, with their attachments and camo, including the gun in the hands of the player the camera follows, and it shows at once while the film waits. A change is made *When holding* a gun, *Any primary* or *Any secondary*; where two changes cover the same gun, the one made last is used (editing a change moves it to the top, arrows move one up, and a grey note says when a change above covers it). Pistols, launchers and the hatchet can be changed and chosen too, and the camos show as pictures in their swatches.
- **Camos from the game's own table.** Every camo takes its number from the game's own camo table, so the camos made of materials (gold, carbon fiber, diamond, zombies, ghosts, bacon, paladin, dia de muertos, cyborg, pack-a-punch, dragon, weaponized 115, afterlife) show as well as the pictures; *3layer* is left out of the lists.
- **The campaign's civilians.** 141 people of the missions' crowds (Panama's and Pakistan's villagers, Nicaragua's coke workers and Josefina, the women and the guests of Karma's club and its staff, the hotel's workers and pilots, Monsoon's scientists, the Red Cross's doctors and nurse), each with the head and clothes the game gives them and a face that moves (`T6iris-civilian-models.bin` and `T6iris-civilian-models-2.bin`), listed together under "Civilians" in the Actors tab and in the character browser. Their textures take roughly 150 MB of video memory. *Preferences: Civilian characters* turns them off. The two packs are in `Plugins\T6iris\packs` with the others, so copying the `Plugins` folder is still the whole install.
- **More weather.** The Look tab's *Weather* section gets *Clouds* and *Cloud Darkness*: a drifting layer of cloud over the sky, lit from within by lightning, with the mist's haze lowering to the horizon where the far ground fades to the same colour. Lightning is a forked bolt with a bright core and a glow, and its flash lights what faces the strike and the clouds near it, no longer the whole picture. Dust's thickness varies as the wind carries it (*Billows*) and it hangs low; embers live a few seconds, born white-hot and cooling to red, with a flicker and a glow. Wet ground and puddles mirror what the picture shows above them (a *Reflections* row in *The ground*, on for Rain and Storm), and *Rain on the Lens* (in *The lens*, with *Drop Size* and *Run Speed*, on for Rain and Storm) draws drops on the glass, each a little lens that shows the picture upside down, with big ones running down and leaving small drops behind. It is a pass of its own after the depth of field and before the lens dirt, and it is the same each time you scrub or capture.
- **A choice of looks for the editor.** *Preferences* has a picker of eight looks: *Classic* (the editor as it has been, in your *Colors and Style*) and *Studio*, *Cockpit*, *Motion*, *Glass*, *Workbench*, *Composite* and *Paper*. Each is a whole look of its own: its palette and corners, where the tabs and the side panel sit (left, right or along the top, flat or as floating cards), how the tabs, section headers, sliders, buttons and fields are drawn, and how the timeline and its playhead look. You can change the colours of each look in *Preferences* (with a *Reset*). *Classic* is as it was, and going back to it loses nothing.
- **Tools over the view, a scene list and readouts.** In the new looks, a strip of tool buttons runs down the picture's left edge: *Add*, the scene list, the camera switch and, while a gizmo is up, its *Move* and *Turn* modes. The scene list lists everything in the scene (actors, effects, props, lights, particles) in folding groups: a click selects, a double-click goes to it, the eye hides it, and the right-click menu has *Go to it*, *Duplicate*, *Delete* and *Hide*. The recording clock, the output's size and rate and the film's time are readouts at the bottom of the picture. The camera switch goes between the free camera and the dolly camera, as Blender's camera icon does, and its key is now **C** (it was Num 0).
- **Refined gizmos, paths and rings.** The view's gizmos are drawn with smooth strokes: move handles are arrows with heads that glow under the mouse, with a dashed guide and a readout ("X +24.5") while you drag; turn handles are rings that fade on their far side, with a wedge and a readout of the angle turned (campath nodes too). Paths glow, with arrows for the way they go and named points ("Start", "Point 3"), and the ring under an actor has a notch where it faces. *View > Refined gizmos and paths* is on by default; switched off, the old drawing is back.
- **Styles of animation, and Preferences in tabs.** A page comes in, a section's contents arrive, the mark that shows the chosen tab travels, a button swells under the mouse and a toast arrives as the style says: *Off*, *Quick*, *Smooth* (what the editor has always done), *Springy*, *Liquid* or *Pulse*, picked in *Preferences: Animation* or following the look. The Preferences window is in tabs now (*Look*, *Animation*, *Picture*, *People* for Black Ops II and *General*), of a fixed size whose page scrolls, and solid, so nothing behind it shows through its text.
- **More dvars.** 17 more of the movie-config dvars have a row in the Dvars section's *Basic* list: the colour control set (`cg_useColorControl`, `cg_colorHue`, `cg_colorSaturation`, `cg_colorScale`, `cg_colorTemp`), `cg_fov_default`, `phys_gravity_dir`, `ragdoll_enable` and `ragdoll_max_life`, `r_dofHDR` and `r_dof_viewModelEnd`, `r_zfar`, the four `r_ssao` tweaks (scale, radius, bias, intensity) and `bg_weaponBobMax`. *Set movie values* gives `cg_fov_default` 80, `ragdoll_enable` 1, `r_dofHDR` 2 and `bg_weaponBobMax` 4, and leaves the others to taste.

Fixed:

- A spot light of the editor's could end the film with an error or freeze the game ("not responding") when the film reached it or the camera came near it, mostly with ray tracing off: the multiplayer game can't draw the game's own spot light. The editor's spot lights now reach the game as point lights along their beam, and the game's spot light is never used. The beam in the air and the ray traced cone are as before.
- The weather's shaders are compiled on a thread of their own: the first rain stood the game still for about 17 seconds while its shader and the rain on the lens compiled.

## New in 1.4.3

- **The Zombies maps' zombies.** The regular zombies of the Zombies maps (a body with its head and its hat, their eyes glowing), 50 models (`T6iris-zombie-models.bin`), listed together under "Zombies" in the Actors tab, each named for its map. *Preferences: Zombie characters* turns them off.
- **The Zombies' animations.** The regular zombies' walks, runs, sprints, attacks, crawls, climbs and deaths, and the turned player's, 814 clips (`T6iris-zombie-animations.bin`), under their own *BO2 Zombies* tab in the animation browser.
- **Two more packs in the Plugins folder.** `T6iris-zombie-models.bin` and `T6iris-zombie-animations.bin` are in `Plugins\T6iris\packs` with the others, so copying the `Plugins` folder is still the whole install.
- **The character browser.** The Character row of the Actors and Players tabs is a button that opens a window of the characters, like the animation browser's: the categories on its left (*All*, *Favorites*, *This map*, *Killstreaks*, *Zombies*, *Campaign* and *Multiplayer*, each with how many a search finds), a search, an *Anywhere* list to show one map or mission alone, and what the one under the mouse is made of at its right. With *Show it on the actor* ticked, the selected actor shows the character under the mouse while the window is open (only the ones already loaded show; the others load when chosen); *Cancel* puts the actor back, and *Apply* or a double-click makes it that character, as one change to undo. The campaign's people are under one *Campaign* heading, each named for its mission (*Woods (Angola)*), and the multiplayer maps' under one *Multiplayer* heading in the *All* and *Favorites* views, each named for its map (the *Multiplayer* category has a section for each map).
- **The game's sun flare hides behind things.** The flare, glare and whiteout the game draws for the map's sun showed through walls and props in the editor's cameras, as its own check of what hides the sun didn't work there. They fade out now while the sun is behind something, in a stopped time too: the depth buffer round the sun tells, or the map's walls where the sun is off the picture. *Preferences: Hide the game's sun flare behind things* turns it off. The Camera tab's lens flare has its own *Hide behind things*, which now says under it how much of its light is in the open, or that the game's depth can't be read where it is.
- **The animation packs take far less of the game's memory.** They were read into it within seconds of a film's start (about 530 MB, 11,000 clips, with the campaign's, the Zombies' and the three you build yourself), which a 32 bit game can't spare. A clip's data is read from its pack's file now when something plays it (a preview, a measurement, an actor's clip) and let go when nothing does. When the game is nearly out of memory, the editor shows a note to save your work and restart.
- **ffmpeg's messages go to a file.** They are in `iris\ffmpeg-<n>.log` now (one for each stream of a recording; the next recording's replaces it). They went to the game's own output, which nothing reads: when that was a pipe and it filled, ffmpeg waited on it and the game stood still. When a stream doesn't close cleanly, the log's last lines are in `IWXMVM.log`.

Fixed:

- A capture at a high framerate (1000 fps) ended before it wrote a frame, with "Theater missed the capture start": the Theater's seek lands a few milliseconds either side of the start, and the capture took only a frame within a millisecond of it. It starts from the frame the seek lands on now (up to 100 ms after the start; a film up to 100 ms before it plays on to it with nothing written), the start of a multi-pass capture is judged once and not on each of a frame's passes, and a film further off than that ends the capture as before.
- In the *Lens (Bokeh)* and *Cinematic Bokeh* blurs, a head in focus against a blurred sky had a dark smear round it that ended in a hard cut (its hair's soft fringe and its outline's antialiasing were blurred as the sky), and a dark far thing touching it (a horizon, an arch, a cable) left ragged fragments along its edge. The blur grows outward from the edge of what is sharp and takes a head's fringe by its own rim now, so the smear is gone and the fragments are far fewer. A big dark far object touching the subject can come out a little sharper close to it.

## New in 1.4.2

- **Export to Blender (T6GR).** The Record tab's *T6GR export* section records a stretch of the film as scene data (no footage) and builds an editable Blender scene from it: the map and its props, the players and actors with their guns, effects, lights, the camera and every movement, for Cycles or Octane. The tools come in the zip (`Plugins\T6iris\t6gr`, with the Unlinker that reads your own game's zones), so nothing is downloaded: you choose your own Blender (5.2 or newer) once under *Blender setup*. *Players in camera frame only* and *Drawn FX sprites* are among its options, and each take gets a folder of its own (`scene.blend` is inside). The scene looks like the game: skin on the characters, the pictures of the guns, props and maps (the DLC maps' and the winter, desert and wet soldiers' too), the first-person gun held to the view, muzzle flashes, bullet tracers, blood, smoke, glowing lamps, and a sky and a sun. The map is built the way the game draws it: the decals on its walls and floors, the normal and specular maps, vertex colours and the game's own normals, cut-out leaves and fences, glass and glowing screens. A map's props come as far fewer objects (a big map went from about 13,000 to about 5,000), so the scene is lighter to move around in, and the characters show no bone shapes: the bones are sticks in a hidden *T6GR bones* collection (*Edit T6GR Rig* shows them). Exported maps are kept in `iris\t6gr-cache`, and copies an update has made unreadable are cleared out by themselves.
- **More characters.** The other factions' 68 multiplayer characters (`T6iris-mp-characters.bin`) are in the actor picker, listed under the multiplayer maps they belong to (*This map* first, the game's own models marked *original*), with the look the map uses (sand, snow, wet). *Preferences: More multiplayer characters* turns them off.
- **The campaign's people.** Woods, Hudson, Menendez, Savimbi, Harper, Salazar, Briggs, Mason and the rest of the mission zones' people, 26 outfits (`T6iris-campaign-models.bin`), listed under their missions in the Actors tab. Their faces move: the game's own face clips are in the Face rows. *Preferences: Campaign characters* and *Moving faces* turn them off.
- **The packs come in the Plugins folder.** The campaign's animations and the two packs of characters are in `Plugins\T6iris\packs`, so copying the `Plugins` folder is the whole install: no `.bin` files to place next to `t6mp.exe`. The three of an earlier version that are there can be deleted.
- **Numbered cameras.** Up to 8 campaths, each with its own nodes and a name you can give it: switch with **Alt+1** to **Alt+8**, and cut between them on the timeline.
- **Save and load a campath.** *File* menu, or *Save* and *Load* in the Camera tab's Campath section: the path goes to a file of its own and loads on any other map or film, starting where the camera is. The whole path, or the nodes you select, can be moved and turned as one piece.
- **Take recipes and saved ranges.** Every recording keeps an `.iris-take.json` with it; the Record tab opens one (*Open take...*, *Last take*), compares its settings with the tab's, checks whether the scene was edited since and *re-records one stream* of it. *Saved ranges* keeps a range of the film under a name, and *Actor cues* saves the actors' authored events in a range for sound and effects work.
- **Tilt anything up and down.** In the view, the Rotate gizmo's green ring tilts a person, a dog, a killstreak or an effect up and down and its red ring leans it over, as it already did a prop; the Actors tab's Advanced settings have a *Tilt* row for them too.
- **ReShade's depth with anti-aliasing.** The game's anti-aliasing (MSAA) leaves ReShade no depth to read, so effects that use it (MXAO, depth of field, fog) see none. Their depth texture is now the game's depth with its samples resolved to one, the one the lens blur reads (*Preferences: ReShade depth with anti-aliasing*, on by default; with anti-aliasing off it does nothing).
- **Cinematic bokeh and Auto focus.** *Cinematic Bokeh* is a third blur beside *Depth of Field* and *Lens (Bokeh)*: every bright far light becomes a crisp disc of its own, with *Disc Brightness*, *Disc Edge* and a *Chromatic Aberration* that fringes the discs the way a lens does (all can be keyed). *Bokeh Presets* keeps a lens's bokeh under a name to set again. The focus can be set to **Auto**: it finds the subject in the middle of the picture by itself, leaving out sloped ground and things beside it, and moves the focus there (*Smoothing* sets how fast, *Look Area* how much of the picture it looks at, *Subject Size* how big a thing must be). While you drag one of those, the view shows what it looks at and found.
- **Kills and deaths on the timeline.** The timeline's *Markers* row marks the film's kills and deaths, read from the film's own file: the kills of the player you follow in green (gold for a multi-kill or a collateral), their deaths in red and everyone else's in grey, each in a lane of its own, so the frags can be found without going back to the game's screen. The *Kills* tab lists them and jumps between them. Films saved in an online match hold no list of kills and show none (private and bot matches do).
- **Update check.** At the start of the game T6Iris asks whether it may look on GitHub for a newer release. *Check now* makes one request to github.com and tells you if a newer version is out, with a link to its page; nothing is downloaded or installed, and the question is only asked once if you tick *Remember my answer*. *Preferences: Check for updates at start* changes the answer later (*Ask me*, *Check without asking*, *Never*), and *Check for updates now* looks whenever you want.
- **Also new.** Actors: an animation overlay on the upper or lower body (with a bone mask, and the animation browser to pick its animation from), a partner's clip lined up with another's, a held prop handed over to another actor, and external OBJ props and `.semodel` characters. The dolly camera's *Aim at target*. *Saved layouts* for the editor's windows. A sturdier film load (a pre-roll when seeking back, a longer wait for the Theater to load). A campath node added where one already is replaces it, instead of being refused.
- **Crash reports.** What ends the game (the error, where it was, the game's memory) is written to `IWXMVM.log`, and a game that dies while a film plays now closes instead of hanging. Shader compiles, image loads, drawing and the editor's own windows are guarded, and big lens dirt pictures are loaded at a size the game has room for.
- **Recording at 2K and 4K.** A *Render at* size that ReShade can't be made again at (it makes all its effects again at the new size, and the game's memory can't hold that) is held back with the reason and the way out (ReShade's *Settings > General > Load only enabled effects*), where it crashed the game before. Pressing the button again goes ahead anyway.

Fixed:

- An actor's left hand went through its gun; it goes to the grip, as the game puts a player's.
- Values you set in ReShade's menu and don't save (*Auto Save* off) went back to the preset file's at a recording's *Render at* size (the 2K picture's tweaks at the 4K recording); they stay now.
- After going back on the timeline, a faction emblem (the SEALs' logo) could show over a soldier's head: the names, ranks and icons over players follow *2D Elements* now.
- The Blender export: the first-person gun no longer lurches against the view or shows see-through patches; models the game's zones hold twice no longer blink out; a gun a client or server mod adds is left out and listed, not a failure of the whole scene; smoke is no longer black and blood is red; "draw nothing" materials are clear; props and pictures a zone only refers to are found (the drone, riot shields, scopes, the frag grenade); the importer's white bone shape no longer shows.

## New in 1.4.1

- **Logo animation.** A short logo animation plays once as the game starts (*Preferences: Logo animation at start* turns it off).
- **Optical Flares colours.** A loaded preset can be recoloured: *Preset colors* in the Lens Flare section shifts its hue, tints it, or draws every part in one colour.

Fixed:

- Lens dirt, sky, wallpaper, picture and particle images chosen from a folder with letters outside the system's language (an accent, a symbol) didn't load; the file picker now keeps them. A path saved before with a `?` in it is picked again.
- Filmtweaks did nothing, or turned the picture black, on a map with no colour grade of its own whose grade was only partly filled in; each missing part is now neutral. It also turns the game's `r_filmUseTweaks` off if something turns it on.
- Modern Warfare 3's animations could crash the animation tool on some PCs. The tool never reads past the end of a zone's memory now, and a zone it still can't read is left out while the rest are read.

## New in 1.4.0

- **Weather.** A *Weather* section in the Look tab: rain, snow, a blizzard, a sandstorm, ash, embers and mist, drawn as a pass that knows the depth of the scene (it falls behind walls and in front of the sky), with lightning for rain and storm, and ground effects: rain rings and splashes, wet ground, puddles, and snow, ash or sand lying on what faces up. Characters and the view gun are left clean.
- **Particles.** Emitters of your own in the Actors tab (sparks, embers, smoke, dust, fog, trails and glints) that bounce off the floor, can use pictures of your own or sprites you draw, and have every slider (and the end colour and wind) keyable. The *Effects* and *Effects matte* streams, and the *Green screen* and *Matte* streams, can keep them.
- **Ambient occlusion and volumetric light.** *Occlusion and Rays* in the Look tab: horizon-based ambient occlusion that holds still as the view moves, volumetric light and fog lit by the sun, your lights and glowing things, and a glow that keeps the colour of what shines.
- **Sky.** A far speck or splatter beside the sky (the game's blood marks on a map's far walls) is the sky, so blood no longer shows the old sky through a replaced one (*Far Is Sky*). A big HDRI is read at most 4096 across as it loads and, if one can't be drawn, says why.
- **Hit and Effect events** have *Strength* (plays the effect more than once at the same moment: blood is thin) and *Size*.
- **Recording.** EXR sequences (16 bit half or 32 bit float, with an alpha channel), a *Matte* stream with soft edges, Depth and Normals as real floats with a Z channel, and an **HLAE take** (a folder of its own, a `camera.cam` file the After Effects tools read, a folder a stream).
- **Lens.** A second point kept sharp in the *Lens (Bokeh)* blur (a tracked player or a spot of the map). Lens flares can load an Optical Flares preset (`.ofp`) and draw each of its objects on its own.
- **Modern Warfare 3 animations.** On actors, built from your own copy of the game like Call of Duty 4's and Modern Warfare 2's (an actor's Animation section, *CoD4, MW2 and MW3 animations...*; search `mw3` in the animation browser). The animation browser has a tab for each of those games' animations that are loaded. Each pack takes tens of megabytes of the game's memory (Modern Warfare 3's is about 250 MB on disk), so turn on one or two at a time.
- **Film seeking** restarts the film (the *Preparing* screen) less often.

Fixed:

- In the ReShade tab, an effect listed twice had its box taken by the last one (clicking the first turned the second off); each now has its own.
- Image sequences recorded at 250 frames a second or more could repeat or drop frames; every frame is now written.
- A lens flare with a *Max Distance* of 1 unit was hidden.

## New in 1.3.13

- **Sun: Shine.** The Look tab's Sun has Shine and Shine Gloss: the sun's highlights added to every surface in view, as if all of them were a little glossy, worked out of the depth buffer so a surface with no shine of its own gets it too (shadows stay dark). Shine Gloss sets how tight they are, from a broad sheen to a small glint.
- **Clip to nearest ground.** An actor's Clip to nearest ground (and its path's points') puts it on the map's ground nearest it, a floor it has sunk into as well as one below it, keeping its facing.
- **Wireframe streams show only what you pick.** A Wireframe stream has Map, Players, Actors, Props and Guns ticks, the rest left out (lines on black), to combine with the Full frame or another stream in your editor. A Wireframe can be added more than once, and a stream that shows only some is named for them, files too.
- **Low Poly.** Simple Models now takes the guns down to simpler versions too (a gun held up to the camera never got far enough away before), and blood, smoke and sparks are soft shapes of a low resolution picture, no longer squares.
- **ReShade tab.** Values you set in ReShade's menu and don't save survive the reload a Render at size change causes (4K capture), the section's header can be closed and opened again, and a row you drag no longer flickers back to its old value.
- **Anti-aliasing.** With the game's anti-aliasing on, the Depth and Normals streams, Shine and the rest that read the depth buffer work (it is a multisampled texture).
- **Call of Duty 4 animations.** Moving an actor that one of them carries along no longer takes seconds a frame.
- **The animation packer.** The plugin no longer carries the animation packer (iwxanimpack.exe) inside itself and writes it out as it runs, which security software mistook for a dropper's pattern: the release ships it as a file, and the plugin has a version resource saying what it is.

Fixed:

- A Laser Sight's beam colour had its red and blue swapped (a yellow one came out blue).
- A clip whose animation isn't loaded now says why in IWXMVM.log.

## New in 1.3.12

- **Pictures in the scene.** *Add > Add Image...* (or *Image...* beside *Light* while the scene is empty) puts a picture of your own (PNG, JPG, BMP, TIFF or DDS) where the camera looks. Set its *Width* and *Height* (*Lock scale* keeps its shape), *Opacity* and *Brightness*. *Face camera* turns it to the camera wherever it is seen from; *On surface* prints it on what is there, a wall's shape or a flag's folds as it waves, in the sun's and the lights' light (*Scene light*). Put it on a prop, or a part of one, and it moves and turns with it.
- **Drag and drop.** Drag a prop or an effect from its browser onto the picture and it is added where you let go.
- **Pictures in the prop browser.** Each model is shown as a picture, as the effect browser does (or as a list).
- **Depth of field.** The *Lens (Bokeh)* blur turns small lights into bright round discs, is smoother, and no longer spreads a halo of what is in focus into the blur round it. *Bokeh X Scale* and *Bokeh Y Scale* squeeze the discs into ovals, tall like an anamorphic lens's or wide; both can be keyed.
- **Wireframe stream.** A new stream in the Record tab draws the game's triangles as lines, in any colour on any other (black on white for a drawing's look).
- **Low Poly.** A new section in the Record tab gives the scene small blocky textures (one size at any distance) and simpler models, in the view and in what you record.
- **ReShade tab.** With ReShade in the game, a tab of its own shows whether it is loaded (and how long it has been loading), turns all its effects on or off, and lists each effect's values, which can be keyed. *Green screen* and *World only* streams have a *ReShade* box, to record them with or without its effects.
- **Fog.** The fog's *Color* and *Sun Color* each have a *Brightness* (the game's fogs are far brighter than white: a day's haze is about 10), *Presets* keeps a fog you set under a name to set again, and a button gives a fog by chance.
- **Green screen.** The screen can be any colour. Without *World*, the map's loose things (crates, barrels, monitors, chairs, signs and doors) and its effects go too, and with *Guns* off the players' guns go as well.
- **Laser Reach.** How far an actor's Laser Sight beam goes, set under its colour.
- **The view in the shape you record.** With a *Render at* size of another shape than your window (21:9, upright), the view shows that shape while you edit.
- **The timeline** can be dragged to any height, whatever the picture's shape.
- **Killstreaks.** The Lightning Strike's, the UAV's and the Counter-UAV's exhaust flames and glow stay on their nozzles as they fly, and a killstreak's effects come back when the film plays again from its start or you jump in it.
- **Guns on the back** sit where they do on a player, no longer through the body.
- **Lasers in deaths.** An actor's Laser Sight stays on its gun through a death, in the dead hand or falling with the dropped gun.
- The *No gun* stream is no longer offered (one you already have stays).

Fixed:

- The bokeh's discs had hard bright rims whatever *Ring* was set to; *Ring* sets them now, from none to soft ones. *Highlights* are gentler too.
- A film could close the editor with an error as it loaded, when the game couldn't read how one of its animations moves.

## New in 1.3.11

- **Deaths drop the gun.** A death lets go of its gun as it begins: it falls as a solid thing, tips and tumbles where a corner of it meets the ground, slides and lies where it comes to rest. A death clip's *Gun* row chooses *Drop*, *Holdgun* (it stays in the dead hand) or *Animation* (as the animation has it, the old way). Before, the gun hung by the body and twitched, most of all in Call of Duty 4's and Modern Warfare 2's deaths.
- **Gold, Diamond, Dia de Muertos and the rest.** The camos that are a surface of their own are in the Camo row now, after the others: Gold, Diamond, Carbon Fiber, Dia de Muertos, Dragon, Bacon, Ghosts, Cyborg, Paladin, Pack-A-Punch, Weaponized 115, Afterlife. The camos go by their names in the game's menus.
- **Actors on stairs and slopes.** An actor that keeps to the ground goes up and down stairs smoothly at any timescale, turns at a path's point on them without shaking, and stands on them without a leg in a step. One that an animation carries along with no path (Root motion: Moves) keeps to the ground it crosses too.
- **Then... adds at the playhead.** Adding a clip after one that loops on to the film's end (an idle) starts it at the playhead, the loop cut short there, where before it went to the end of the film.

Fixed:

- Picking the Day of the Dead camo froze the game.
- A Laser Sight of another colour than red was a thick bar; it is the thin line the red one is.
- Going to the last moment of a film (where the match is over) left the camera locked; the film stops a second before its end now.
- The editor could stop with an error as a gun's camo swatches first showed.
- Animations made for a seat on a vehicle or to lie over another pose, which held the body lying in the air, are left out of the browser.

## New in 1.3.10

- **Fog.** A new *Fog* section in the Look tab sets the map's fog: where it starts, how thick it is, its height, colour and opacity, and a second colour towards the fog's own sun. It starts from a fog you can see, keeps your values while it is off, and *Reset* gives the map's back.
- **Dvars.** A new *Dvars* section in the Look tab: type part of any dvar's name, pick it from the game's own list, and it gets a control of its own (a switch, a number to drag, a list or a colour). What you set is kept and set again each time; right-click a value for the game's own. A *Basic* group has the ones a movie config usually sets, with one button for a movie config's values.
- **Game .cfg files that take.** A config run from the Look tab now writes its dvars straight into the game, so the ones the console refuses (the sky's, the ambient light's and most of the renderer's) change too.
- **Composition guides.** The timeline's new *Guides* button (and View > Composition guide) draws the rule of thirds, the golden ratio, the golden spiral or the diagonals over the view. Only the editor shows them, not the recording.
- **Laser Sight in any colour.** A coloured beam has the same dusty look as the game's red one.
- **HUD switches that work.** *Player HUD* hides the game's HUD as a hardcore match does, and *Icons and Text* hides the medals and score lines, the names over players and the objective icons. The switches Black Ops II has nothing for are gone.
- **Camera rolls right round.** A campath node's angles are used as you set them: set a roll of 180 and then 360 on the next node and the camera turns all the way over. Before, it turned back the short way.
- **Exposure for shadows, midtones and highlights.** Filmtweaks has an *Exposure* row with a value for each range, in stops, so the dark parts can be lifted or the bright parts pulled down without moving the rest. It can be keyframed.
- **Night and Day.** Two buttons in the Look tab's *Sun* section. *Night* turns the sun to dim moonlight, darkens the sky and the ambient light and grades the picture cool; *Day* gives the map's own back.
- **Actors follow the ground.** An actor on a path with *Snap to ground* on walks up and down what is under its path: stairs, ramps and kerbs, where before it went straight from point to point. Its ring stays under it.

## New in 1.3.9

- **Grenades.** A new *Grenade* event on an actor puts a grenade in its right or left hand. Tick *Throws it* and it leaves the hand with the swing of whatever throw animation plays (or after a time you set), flies, bounces, rolls to a stop and goes off when its fuse is out. Frag, Semtex, flashbang, concussion, smoke and EMP; turn *Explodes* off for one that just lies there and disappears.
- **C4 and claymores.** C4 is thrown and sticks flat to what it hits; a claymore is put down on the ground in front of the actor.
- **See through any player.** In First person and Third person the Camera panel has a *Player* row: pick any player or bot of the match by name, or step to the one before or after.

## New in 1.3.8

- **Laser Sight beam.** An actor's gun with the Laser Sight draws its beam, in a colour you pick (the *Laser* swatch under Camo).
- **Move and turn the gun in the hand.** *Gun position* and *Gun rotation* in an actor's Look, so the gun doesn't go through the body in a pose.
- **Guns no longer turn to boxes.** Some guns (the SCAR-H, for one) were drawn at their lowest detail on actors, with the camo smeared over them. Models are drawn at their best detail while a demo plays (Preferences: *Best model detail in demos*).
- **Closer close-ups.** The camera can get much nearer to a face before cutting into it (Preferences: *Camera near clip*).
- **Paths that are walked.** Switching an actor to Path adds a walk for it when none of its clips walks; before, it stood at the start whatever speed you picked.
- **Air killstreaks.** The Stealth Chopper's and Escort Drone's rotors spin, the Lightning Strike drops bombs that explode on a Fire event, the supply drone drops its care package, and exhaust and lights show even with the demo slowed far down.
- **Bokeh:** Swirl and Ring no longer ghost or outline something blurred in front of the focus.
- **Call of Duty 4 and Modern Warfare 2 animations** are set up from an actor's Animation section (*CoD4 and MW2 animations...*) and have their own sources in the animation browser.

## New in 1.3.7

- **Swirly bokeh.** The Lens (Bokeh) depth of field has two new sliders: **Swirl** squeezes the blur's discs into cat's eyes towards the edges of the picture, so the background turns round its middle like an old portrait lens; **Ring** gives the discs brighter rims, like soap bubbles. Both can be keyed.
- **Soft edges on blurred foreground.** Something out of focus close to the camera no longer has a dark hard rim round it: its blur fades into what's behind.
- **Depth of field with ReShade's MXAO.** Preferences has *Blur and lens effects after ReShade's effects*: tick it when a ReShade effect that reads the depth, like MXAO, draws sharp shadows over the blurred picture.
- **A timeline marker you can see.** It has a colour of its own now (red at first), which you can change or turn off in Preferences.

## New in 1.3.6

- **Call of Duty 4 and Modern Warfare 2 animations on actors**, if you own the game. In an actor's Animation section, under *CoD4 and MW2 animations...*, pick the folder the game is installed in (Call of Duty 4: Modern Warfare from 2007, Modern Warfare 2 from 2009; not the 2019 game or the remasters). T6Iris reads its campaign for a minute or two; open a demo again and search `cod4` or `mw2` in the animation browser. Nothing of those games comes with T6Iris: the animations are built from your own copy.
- **An effect browser with pictures:** each effect is a tile of what it draws, and it plays in the game as you hover it.
- **A demo carries its scene and campath inside its own file:** share the `.demo` and anyone with T6Iris sees your actors, animations, campath, keys and effects. The demo still plays as before for everyone, and its original is kept in `iris\film-backups`.
- **Rendering bigger than your screen waits for ReShade** to load its effects at the new size before it starts, so the first frames have them. The first render at a size can take minutes with many effect files (ReShade's *Load only enabled effects* makes it much shorter); later ones a few seconds.
- **With any ReShade**, also one that can't take T6Iris as an add-on, the editor is drawn over its effects, not under them.
- **Reloads for every gun:** the hand takes the old magazine out and throws it, and a launcher's rocket leaves its tube as it's fired.
- From 1.3.5: other people's films load (no more *Weapon index mismatch*, no freeze on busy matches), rendering at any size and shape, tracers and hit effects from actors' shots, footstep dust, lights that follow a bone, and editable paths.

## New in 1.3.4

- **Recording works when your Black Ops II folder has spaces in its name** (for example `E:\games\bo2 t6`). Before, ffmpeg couldn't start there, so a capture finished but no video was saved. If you're on 1.3.3 and your recordings never appear, update to this.
- **No more crash as the game starts on fast PCs** (Redacted's *Unhandled exception caught*): T6Iris now waits for the game's window before it hooks anything. A crash in the first minutes is written to `IWXMVM.log`, with any plugins involved.
- **With ReShade:** the lens flare on the picture, the sky's replacement, the depth pass and the lens blur work even when ReShade can't take T6Iris as an add-on, and the editor tells you how to keep ReShade's effects off it.
- **Install:** Redacted only loads T6Iris with `AllowUnofficial = 1` under `[Plugins]` in `Redacted.ini` (step 4 under *Download*). Without it the game starts but the editor never opens.

## New in 1.3.3

- Two or more lights now all show: the game lights one spot light at a time, so any spot after the first is drawn as a point light along its beam.
- The editor's top bar shows just the version.

## New in 1.3.2

- Green screen works in Black Ops II: the map is taken away, so only what you keep stays over the green.
- Green screen ticks for each part: Players, Actors, Props, Guns (what they hold, and the first person gun) and World.

## New in 1.3.1

- A new look on a first start: black glass, white text, round corners and the Alte Haas Grotesk font.
- Getting started is a short tour of each tab.
- The dolly camera starts where your free camera was.

## New in 1.3

- Killstreaks as actors, with moving parts, effects and guns that fire.
- Shoots at: an actor aims at another; its shots flash toward it and hit it.
- The new editor look, smoother animations and more compact controls.
- The view keeps the game's shape in a film, so the picture fills it.
- Simpler multi-pass recording, and running a game `.cfg`.

## Reporting a problem

Send `IWXMVM.log` from your Black Ops II folder (and `IWXMVM.1.log` if there is one), with what you did just before it went wrong. If the game froze or crashed, send it before starting the game again.

## Credits

- **[IWXMVM](https://github.com/reallyluckyy/IWXMVM)**, the editing mod T6Iris is built on, by [reallyluckyy](https://github.com/reallyluckyy) and its contributors: [Caball009](https://github.com/Caball009), [kruumy](https://github.com/kruumy), [lxkast](https://github.com/lxkast), [mallgrab](https://github.com/mallgrab), [imgemmy](https://github.com/imgemmy) and [mrks2](https://github.com/mrks2).
- **[Iris Studio](https://github.com/yerbisonline/IrisStudio)**, the fork of IWXMVM that T6Iris continues.
- **[Plutonium](https://plutonium.pw)**, whose game files Black Ops II runs with.

## Source and licences

T6Iris is under the GPL-3.0, as IWXMVM and Iris Studio are. Its source code is this repository; the libraries and fonts it uses and their licences are listed in `THIRD-PARTY.txt` in the zip.
