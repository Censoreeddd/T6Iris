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
