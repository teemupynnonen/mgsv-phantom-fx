# Model heights

The building relief's height maps (`src/features/model_parallax`): one a normal map, made from that normal map, for the walls,
roads and other models the game draws with `fox3ddf_blin_ps`, and the ground decals it draws with `NewTerrain_Decal_ps`. A
surface without a height map is drawn by the game, flat.

A height map is `PhantomFX/assets/height-maps/decals/<path hash>.dds` beside the add-on, named by the path hash of the normal map it was made from.
The files are not in the repository: they are made from the game's textures, so they are made on the machine that runs the game.

## What it needs

- A dev build (`cmake --preset dev`) in the game: its DevKit has `save_texture` and the probe that names a mesh's textures, and
  it reloads a height file within a second of it being written.
- POM on (`pom=1`); it covers the walls and the ground decals alike.
- For the probe, ray-traced shadows or path tracing on, and the game's graphics at Extra High: below it the ray tracing stops,
  and the probe answers nothing.

Drive the game with the automation tools (`.agents/skills/mgsv-automation`), the copy or the player's game alike.

## The loop

1. **Find the normal map's path hash.**
   - A ground decal: a dev build logs each decal normal map it meets without heights, once:
     `Building relief: a ground decal's normal map 156b4a1fd1b5044f has no heights.` The newest lines are the ones in view.
   - A wall, a road or any other model: walls are too many to log. Probe the surface's pixel, at the render resolution:
     `probe <x> <y>`, then `probe_text`. The line `the game's models whose bounds the ray crosses` lists each mesh's textures:
     `(textures: base ... normal 156b67e04df05380 srm ...)`. A model may have a mesh for each part of one surface (both halves
     of a road): probe across all of it. `release` takes the probe's overlay off the picture again.
2. **Save the normal map**: `save_texture <path hash> <name>` writes `DevKit/<name>.dds`, the texture decoded to RGBA8, its first
   mip. The texture has to be loaded, so save it while it is in view.
3. **Make the heights**, into the game's folder, with a preview to check them:

   ```
   uv run --with numpy --with pillow python tools/model_height/make_model_height.py <path hash>=<game>/DevKit/<name>.dds --out <game>/PhantomFX/assets/height-maps/decals --preview <folder>
   ```

   Several `<path hash>=<file>` pairs make several maps with the same options. Make into another folder first to compare.
4. **Read what it prints**: `156b4f30bde95787: relief 1.85% of a repeat, normals off by 4.5 deg, slopes agree +0.88`.
   - Under about 10 degrees and an agreement over +0.85 is a faithful map; 20 degrees is a weak one, its relief lumpy.
   - The relief is in repeats of the texture's width, capped at 5%: a texture that covers metres reaches it sooner.
5. **Look at the preview**: the heights (white the tops), the normals lit, and the normals rebuilt from the heights lit the same;
   the last two should look alike. Cracks, ruts and joints should be dark: dents. If they are white, the map is upside down
   (`--invert`).
6. **Look in the game.** The log says `Building relief: loaded the heights of <path hash>.` Compare the surface with building
   relief off and on (`setting pom 0` / `1`) from a low angle, where the relief
   shows most; from above it barely does.
7. **Keep the file**: copy it into the player's `PhantomFX/assets/height-maps/decals` too, and record it in the table below.

## Options

| Option | What |
|---|---|
| `--invert` | Turns the heights upside down: the normals' bumps become dents. For a map whose ruts or cracks came out raised |
| `--longest <repeats>` | The longest swell kept, in repeats (1). Lower it when the heights tilt from one edge to the other or bulge, as the half of a road whose other half is flat does: 0.2 keeps the cracks and drops the tilt |
| `--scale <times>` | The relief times this, still capped at 5% of a repeat: deeper or shallower relief |
| `--mirror` | For a texture that does not repeat across its width (a road): integrated beside its mirror image, so its two sides do not meet as one seam and the heights do not ramp down to each edge |
| `--level` | Takes out the profile across the width that runs the whole length (a road's edge bevel), which the parallax would make a trench; what changes along the surface, such as a crack, stays |
| `--despike <texels>` | Eases down peaks that stand over the ground within this many texels, and leaves the dents: a rivet or pebble in the normal map otherwise becomes a spike the parallax stretches into a needle. 12 suits a 1024 map |
| `--plateau <0 to 1>` | Pushes the heights toward flat tops and flat ground with steep edges: a smooth dome magnifies its texture into a blur |
| `--sunk` | The relief wholly below the surface instead of half standing out of it: for a floor that things lie on. A carpet laid a little above a floor otherwise has the floor's stones come up through it. Written as a second float in the trailer (`height_map.hpp`) |
| `--preview <folder>` | Writes `<path hash>_preview.png` for each map |

A normal map that is not square (512 x 1024) is integrated at its own size and its heights stretched to a square, as the add-on's
height files are square; the shader samples them by the surface's UV, so they still land on its texels.

## Made so far

Where each decal is in the world, with a camera to go back to it: `docs/DECALS.md`.

| Path hash | What | Options |
|---|---|---|
| `156b4a1fd1b5044f` | Africa, dirt road decal | `--scale 0.56` |
| `156819af3758cac0` | Africa, mud pool on the dirt road, orthogonal ground decal | `--scale 0.5` |
| `156a6a7d4b4f0be7` | Africa, dirt road decal, 512 x 1024 | `--invert` |
| `156b40c1e19a2ce4` | Africa, ground decal | |
| `156805b5f8dc3015` | Africa, tyre tracks decal | |
| `156a082305b00246` | Africa, ground decal (normals off by 20 degrees) | |
| `1569f5e3a68f185a` | Africa, ground decal | |
| `156b67e04df05380` | Africa, asphalt road, model `84a21bcfb7e67901` mesh 0 | |
| `156b4f30bde95787` | Africa, asphalt road, model `84a21bcfb7e67901` mesh 1 | `--longest 0.2 --scale 2 --despike 12` |
| `156b94d5156adaa2` | Africa, ground decal (normals off by 22 degrees) | `--scale 0.36` |
| `156b4b544d7f639b` | Africa and Afghanistan, gravel dirt road with tyre ruts, ground decal (normals off by 17 degrees) | `--longest 0.3 --despike 12 --scale 0.8` |
| `156a731d552da13d` | Afghanistan, gravel ground decal (normals off by 11 degrees) | |
| `156a83ea37fbb51a` | Afghanistan, rocky ground of large flat stones, ground decal | |
| `1568d7e044aab2a5` | Afghanistan, ground decal blended under `156a83ea37fbb51a` | |
| `156b52d11c90122e` | Afghanistan, pebbles and gravel, ground decal | |
| `156b45949bd73a5f` | Afghanistan, ground decal blended with `156b52d11c90122e` | |
| `156b731dc2be1263` | Afghanistan, rocky ground decal | `--scale 0.5` |
| `1569d4fb7295a0e1` | Afghanistan, wooden surface, model `84a1a9ef9949b027` mesh 4 | `--scale 2` |
| `156ba4875745c18d` | Afghanistan, stone floor of rooms, models `84a1bb91c90e15dc` mesh 7 and `84a27d9172ded730` mesh 0; carpets lie on it | `--scale 0.35 --sunk` |
| `15693d79ac249840` | Afghanistan, pile of nuts under sandbags, model `84a3414dd7456849` mesh 1 (normals off by 19 degrees) | `--scale 0.3` |
| `156b58e559bf8ad9` | Afghanistan, ground decal, no spot found yet | |
| `156bb05d59ab64f4` | Afghanistan, ground decal, 512 x 1024, no spot found yet (normals off by 21 degrees) | |
