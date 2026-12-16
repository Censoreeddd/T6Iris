## New in 1.5.1

- **The editor's Sun and Global Lighting light the ray traced picture.** The Look tab's *Sun* section (its colour, strength, elevation and rotation, *Night* and *Day*) and *Global Lighting* now change the ray traced players, guns and buildings, not only the game's own picture. Global Lighting counts in stops of exposure (+1 doubles the light, -1 halves it). With an HDRI loaded, the HDRI is the sky and the editor's sun is the sun. Untick *Follow the editor's Sun and Global Lighting* (Ray Tracing panel, on by default) to use the panel's own sun, or the HDRI's, instead.

- **HDRI rotation X, Y and Z.** *HDRI rotation* now turns the HDRI on all three axes (-180 to 180), with a *Reset HDRI rotation* button, and the sky light and reflections turn with it. A line under it shows where the HDRI's own sun is beside the editor's sun, so you can line them up.

- **An HDRI lights the far skyline.** The far hills and skyline are lit by the HDRI (or the time of day) now, so a dark HDRI no longer sits over a bright skyline.

- **Filmtweaks work over the ray traced picture.** The Filmtweaks sliders did nothing while ray tracing was on. They change the ray traced picture now.

- **The Ray Tracing panel is remembered.** Its settings (exposure, grade, HDRI, sun and sky, reflections, map lights, quality) are saved to `iris\rt-look.json` and come back at the next start; most started over every session before. The first time 1.5.1 reads a file from 1.5.0, *Sun azimuth*, *Sun elevation* and *Sun strength* and the fog's *Sun light* and *Sun shafts in fog* go back to their starting values, in case you had turned them up because the sun wasn't working.

- **The sun and sky sliders work with an HDRI and with the map's sun.** *Sun azimuth*, *Sun elevation*, *Sun strength* and *Sun colour* adjust whichever sun lights the picture, and *Sky colour* and *Sky intensity* tint and scale the HDRI or sky. An HDRI with no sun can be given one with *Add a sun to this HDRI*. *Sun shafts in fog* now works in the ray traced fog.

- **Reflections start stronger.** *Reflection strength* now starts at 2.00 and *Surface detail* at 3.00 (both were 1.00). Values you saved are kept.

- **Shine on players and weapons always starts at 2.00.** It is no longer saved, so an old saved 1.00 can't hold it down.

- **The panel says why a control does nothing.** A control the picture isn't using at that moment is greyed out with a line saying why (for example the helper's trace limits while *Lock ray tracing to each frame* is on). *Shadow darkness* only shows in the two debug views that use it.

- **Addons tab.** A new tab after Record for features that are not part of the plugin. Install the ones you want; each has an *On* switch, a *Remove* button and its own controls. *Download* gets an addon from this project's GitHub releases, only after you click and say yes; *Install from file...* takes a package you already have. A package is checked before it is used and at every start (a changed file marks the addon *Damaged* instead of running it), and nothing goes over the network until you click.

- **Ray Tracing, the first addon (experimental).** The film's picture lit by ray tracing on the graphics card: the map's lights, sun, lamps and LED screens, bounced light, shadows, reflections, fog and the light of explosions, muzzle flashes and fire, with the players and their guns lit too. It needs a graphics card with DXR 1.1 ray tracing (an NVIDIA RTX card, for one). Install it in the Addons tab, load a film, open the Ray Tracing entry and tick *Enable ray tracing*. The first time, its shaders compile (about 3 minutes, a bar shows it). *Hold to compare* shows the game's own picture at the same camera.

- **Your lights, HDRIs and camos with ray tracing.** The lights you place light the picture and glow in its fog: *Glow of your lights* (0 to 2) is in the Ray Tracing panel's *Volumetric fog* and in the Legacy Lighting Lab's fog sliders, which change the traced fog too. *Load file...* in the HDRI browser opens any .hdr or .exr file, wherever it is. Weapon camos show, the Camera tab's lens flare and lens dirt draw over the picture, and *Shine on players and weapons* sets how glossy they look.

- **Lens types, tilt shift, split diopter and bokeh from a picture.** The Camera tab's *Lens Type* starts from a kind of lens (fisheye, ultra wide, wide angle, standard, portrait, telephoto, macro, two vintage lenses, anamorphic, cinema prime or tilt shift) and sets the lens and the depth of field's bokeh together; *Focal Length* and *Distortion* set the rest. *Depth of Field* gets *Tilt Shift*, *Split Diopter* and *Bokeh Shape of Image* (a picture of your own that every out of focus light is blurred into). All of them can be keyed.

- **Chromatic aberration, and a fisheye that fills the picture.** *Color Fringing* is now *Chromatic Aberration* (red is read farther out and blue nearer, so a strong one smears into a rainbow), and the *Vignette* is gone. The *Field of View* slider now stops where the picture can be filled (138 degrees across at 16:9, 145 circular, 126 at 4:3), so a wide fisheye no longer goes black at the corners. *Lens Flare* and *Lens Dirt* get a *Reset* button.

- **Auto focus picks the person in frame.** A player or an actor in the look area is the subject before the nearest sizeable thing (*Prefer People* turns that off). A moving subject is followed closely, and the focus only moves to something else once it has stood there a moment, so what passes in front doesn't pull it about.

- **Depth of Field, Lens Flare and Lens Dirt are sections of the Camera tab.** They sit below the *Lens* section. In the Record tab, a *3D* section holds the *T6GR export* and an *Extras* section holds *Saved ranges*, *Actor cues* and *Re-record a stream*.

- **Global Lighting.** The Sun section's *Global Lighting* is how much light the world has, in stops from the map's (+1 doubles it, -1 halves it), and it can be keyed. It works through the game's own exposure, so the baked light moves too, and nothing is clipped. *Night* now lowers it by a stop and a half instead of darkening the picture (*Day* puts it back).

- **A name for your recordings.** The Record tab's *Output* section has a *Name*. A video that was always `Pass 0.mov` is `<name>.mov` now; with several passes each file has its pass after the name (`<name> - Pass 2 - Green screen.mov`), and the frames of an image sequence are `<name>_000001.png`. A video that is already there is never written over.

- **Loadouts for the film's players.** The Scene tab's *Players* page has a *Loadout* section: change the film's players' guns, in hand and on the back, with their attachments and camo (including the gun of the player the camera follows), and it shows at once while the film waits. A change applies *When holding* a gun, to *Any primary* or to *Any secondary*; if two changes cover the same gun, the last one made is used. Pistols, launchers and the hatchet can be changed too.

- **Camos from the game's own table.** The camos made of materials (gold, carbon fiber, diamond, zombies, ghosts, bacon, paladin, dia de muertos, cyborg, pack-a-punch, dragon, weaponized 115, afterlife) show as well as the ones made of pictures.

- **The campaign's civilians.** 141 people from the missions' crowds (villagers, coke workers, club guests and staff, hotel workers, scientists, doctors and more), each with the head and clothes the game gives them and a face that moves, listed under "Civilians" in the Actors tab and in the character browser. Their textures take roughly 150 MB of video memory; *Preferences: Civilian characters* turns them off. Their two packs are in `Plugins\T6iris\packs`, so copying the `Plugins` folder is still the whole install.

- **More weather.** The Look tab's *Weather* section gets *Clouds* and *Cloud Darkness*: a drifting layer of cloud, lit from within by lightning. Lightning is a forked bolt whose flash lights what faces the strike and the clouds near it. Dust drifts in billows and hangs low, and embers cool from white-hot to red. Wet ground and puddles mirror what is above them (*Reflections* in *The ground*, on for Rain and Storm), and *Rain on the Lens* (in *The lens*, with *Drop Size* and *Run Speed*; on for Rain and Storm) draws drops on the glass, with big ones running down.

- **A choice of looks for the editor.** *Preferences* has a picker of eight looks: *Classic* (the editor as it has been, in your *Colors and Style*), *Studio*, *Cockpit*, *Motion*, *Glass*, *Workbench*, *Composite* and *Paper*. Each changes the palette and corners, where the tabs and the side panel sit, and how the controls and the timeline are drawn, and its colours can be changed (with a *Reset*). Going back to Classic loses nothing.

- **Tools over the view, a scene list and readouts.** In the new looks, a strip of tool buttons runs down the picture's left edge: *Add*, the scene list, the camera switch and, while a gizmo is up, its *Move* and *Turn* modes. The scene list shows everything in the scene (actors, effects, props, lights, particles) in folding groups: click selects, double-click goes to it, the eye hides it, and the right-click menu has *Go to it*, *Duplicate*, *Delete* and *Hide*. The recording clock, the output's size and rate and the film's time are readouts at the bottom of the picture. The camera switch (free camera and dolly camera) now has the key C instead of Num 0.

- **Refined gizmos, paths and rings.** The view's gizmos are drawn with smooth strokes: move handles are arrows that glow under the mouse, with a readout ("X +24.5") while you drag; turn handles are rings with a readout of the angle turned. Paths glow, with arrows for the way they go and named points ("Start", "Point 3"), and the ring under an actor has a notch where it faces. *View > Refined gizmos and paths* is on by default; switch it off for the old drawing.

- **Styles of animation, and Preferences in tabs.** How pages, sections, the chosen-tab mark, buttons and toasts move is set by a style: *Off*, *Quick*, *Smooth* (what the editor has always done), *Springy*, *Liquid* or *Pulse*, picked in *Preferences: Animation* or following the look. The Preferences window is in tabs now (*Look*, *Animation*, *Picture*, *People* for Black Ops II and *General*), of a fixed size and solid, so nothing behind it shows through its text.

- **More dvars.** 17 more movie-config dvars have a row in the Dvars section's *Basic* list, among them the colour controls (`cg_useColorControl`, `cg_colorHue`, `cg_colorSaturation`, `cg_colorScale`, `cg_colorTemp`), `cg_fov_default`, `r_zfar`, `r_dofHDR`, the four `r_ssao` tweaks and the ragdoll settings. *Set movie values* gives `cg_fov_default` 80, `ragdoll_enable` 1, `r_dofHDR` 2 and `bg_weaponBobMax` 4.

Fixed:

- A spot light of the editor's could end the film with an error or freeze the game when the film reached it or the camera came near it. The editor's spot lights now reach the game as point lights along their beam.

- The weather's shaders are compiled on a thread of their own, so the first rain no longer stands the game still for about 17 seconds.
