# Terrain heights

The ground relief's height atlases (`src/features/terrain_parallax`), made from the game's terrain normal atlases.

## The loop

1. Tune a material in `materials.json`: the defaults, or one tile of one map (`"afgh": {"3": {"deepest_metres": 0.08}}`).
2. Make the atlases straight into the game's folder; a dev build reloads them within a second:

   ```
   uv run --with numpy --with pillow python tools/terrain_height/make_height_atlas.py --unpacked <game files> --out <game>/PhantomFX/assets/height-maps/terrains --preview <folder>
   ```

   It prints each material's relief and how well its heights hold the game's normals: under about 15 degrees and a positive slope
   agreement is a faithful tile; a negative agreement is upside down. The preview sheet shows each material's albedo, heights,
   its normals lit, and the normals rebuilt from the heights lit the same: the last two should look alike.
3. Look in the game. In a dev build, Ground relief's **View** shows the heights (white the tops), the offset (red and green its
   direction, full at a centimetre) or a repeat's size; the shaders reload as they are saved.
4. Capture the views of `views.json` through the automation, named `<map>-<view>-<setting>` (the `image` line's .dds, or a .png), and put them side by side:

   ```
   uv run --with numpy --with pillow python tools/terrain_height/contact_sheet.py <captures folder> <sheet.jpg>
   ```

## Settings (`materials.json`)

| Key | What |
|---|---|
| `repeat_metres` | A repeat's size on the ground, for the reliefs in metres; the Repeat view shows the game's |
| `longest_repeats` | The longest swell kept, in repeats; longer ones only slide the texture into a blur |
| `albedo` | How much of the colour's detail is added as height; off, as it costs most materials their shape |
| `gamma` | Above 1 narrows the tops, below 1 widens them |
| `plateau` | Pushes the heights toward flat tops and flat ground (0 to 1): a smooth dome magnifies its texture into a blur |
| `scale` | Multiplies the relief the normals measure, up to `deepest_metres`: afgh's dune ripples (1, 9) measure 2.5 cm and read flat |
| `deepest_metres` | The deepest a material's relief goes |
| `invert` | Turns a material's heights upside down |
