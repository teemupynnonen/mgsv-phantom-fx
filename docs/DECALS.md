# Decal height maps: where each one is

Where to find each ground decal that has a height map, or needs one, so it can be checked again in the game. How to make a map is in
`tools/model_height/README.md`; this file says where each decal is in the world.

A decal is named by its normal map's path hash, which is also its height map's file name in `assets/height-maps/decals/`.

## What goes into the game folder

The player's `PhantomFX/assets/height-maps/decals` and `PhantomFX/assets/height-maps/terrains` should hold the repo's maps and
nothing unstated. This holds for the terrain atlases (`afgh.dds`, `mafr.dds`) as much as for the decals.

- Add or change only the map the user asked for. If finding it needs test maps (flat copies, candidates for other decals),
  take each one out again, or put its real map back, before you finish.
- Anything you do leave there that is not the repo's must be named, hash by hash, in your reply, with the question whether to add
  it to the repo (`assets/height-maps/decals/` and a row below, or `assets/height-maps/terrains/`).
- Before finishing, compare both folders with the repo by hash. Report every file that is only in the game, or differs from the
  repo's.

## Going back to a spot

With a dev build running, freeze the game and put the camera where the spot was recorded (`mgsv-automation` MCP, `run`):

```
freeze
camera <x> <y> <z> <yaw> <pitch> 21
```

The values below are the camera's as `status` reported them: position in metres, yaw and pitch in radians, 21 mm lens. Mission
30010 is Afghanistan's free roam, 30020 Africa's.

To check a map there: give it a near-flat copy (`make_model_height.py ... --scale 0.001`), then the real one, and compare captures
(`image`). Deleting a file does not unload its heights until the game restarts; overwriting it does, within a second.

- Turning the Diagnostics page's ground relief view on and off changes the frozen frame for good. Take the reference capture after it,
  never before.
- The probe (`probe 960 540`, the centre pixel at 1080p render) names the decal directly: under "the game's models whose bounds
  the ray crosses", a cut-out mesh of 2 triangles is a decal, and its `normal` is the hash to make. It needs ray-traced shadows
  or path tracing on; with them off it answers nothing. `release` takes its overlay off again.
- A model decal is logged only once a session, so one seen earlier does not show up again where you are now: the probe finds it.
- The ground relief view tells terrain from decal: the terrain shows its heights, and a decal drawn over it still shows its colour.

## Found at a spot

| Path hash | What | Map | Camera (x y z yaw pitch) | In the repo |
|---|---|---|---|---|
| `156a731d552da13d` | Afghanistan, gravel ground | no options | 30010: `1161.83 316.65 1802.11 -3.347 -0.485` | yes |
| `156b4b544d7f639b` | Gravel dirt road with tyre ruts; also in Afghanistan, beside the one above | `--longest 0.3 --despike 12 --scale 0.8` | 30010: `1151.03 315.32 1812.07 -0.983 -0.263` | yes |
| `156a83ea37fbb51a` | Afghanistan, rocky ground of large flat stones | no options | 30010: `518.08 321.51 1221.85 4.770 -1.049`, looking down | yes |
| `1568d7e044aab2a5` | Afghanistan, ground under `156a83ea37fbb51a`, blended with it | no options (relief at the 5% cap) | 30010: as above | yes |
| `156b52d11c90122e` | Afghanistan, pebbles and gravel; looks smeared only with the camera very close | no options (relief at the 5% cap) | 30010: `420.29 320.45 1156.14 2.740 -0.459` | yes |
| `156b45949bd73a5f` | Afghanistan, ground blended with `156b52d11c90122e` | no options | 30010: as above | yes |
| `156b731dc2be1263` | Afghanistan, rocky ground beside a building's corner; too crumpled at full depth | `--scale 0.5` | 30010: `439.18 320.34 1151.49 -3.200 -0.530` | yes |
| `156ba4875745c18d` | Afghanistan, stone floor of rooms; part of models `84a1bb91c90e15dc` (mesh 7, 58 triangles, opaque) and `84a27d9172ded730` (mesh 0), not a separate decal. The room is pitch black without a light: test it lit. A carpet (model `84a3a9f32e425498`) lies on the same floor at `560.49 325.82 1181.76 1.650 -0.550`: with half the relief standing out, the floor came up through it. Sunk at 0.7, the cracked ground at `558.34 325.15 1184.40 -3.266 -0.266` stretched into walls and bright patches | `--scale 0.35 --sunk` | 30010: `566.53 321.32 1213.11 -7.913 -0.781` | yes |
| `15693d79ac249840` | Afghanistan, pile of nuts under sandbags; part of model `84a3414dd7456849` (mesh 1, 134 triangles, opaque), not a separate decal. At full depth the nuts are blobs and clip over the wooden floor | `--scale 0.3` | 30010: `525.73 320.71 1150.44 -4.134 -0.126`; the probe's centre ray passes through the pile to the wood behind it, so read the models whose bounds it crosses | yes |
| `1569d4fb7295a0e1` | Afghanistan, wooden surface; part of model `84a1a9ef9949b027` (mesh 4, 14 triangles, opaque), not a separate decal. Shallow: relief 0.71% of a repeat | `--scale 2` (`--scale 3` tried, too deep) | 30010: `527.1 320.5 1149.8` is the surface the probe met; camera about 0.7 m from it, looking down | yes |

## In the repo, not found at a spot yet

Made with no options from a normal map met in Afghanistan (mission 30010), and shipped, but no spot found yet where the map makes a
difference.

| Path hash | Normal map |
|---|---|
| `156b58e559bf8ad9` | 1024 x 1024 |
| `156bb05d59ab64f4` | 512 x 1024; at the 5% cap, normals off by 21 degrees |

## Not made yet

Tested in the game, no spot found, no map in the repo. A height map can be made from the normal map.

| Path hash | Normal map |
|---|---|
| `15685ffe2b29cbd3` | 256 x 1024; normals off by 21 degrees |
| `15688cb34e65d5a3`, `15688ed3fe214cd9`, `156935928bd938f2`, `156aab08cf03583b` | 1024 x 1024 |
| `1569bcfdbc225ad3` | Pebbles; the only copy was in the game's folder before it was remade |

## In the repo without a recorded spot

These shipped before spots were recorded. `tools/model_height/README.md` names some of them. Add a row above when one is found again.

`156805b5f8dc3015` `156819af3758cac0` `15684abaaae7c7b6` `156851730e20ebe5` `156880d51f7268ba` `1568c33b2b696d60`
`1568f705a474c4c7` `156922116c53cc3f` `156937c3cb0bed84` `1569516e730819f4` `156992bc2909717e` `1569a1657a1f2752`
`1569cba495a132e9` `1569f5e3a68f185a` `156a082305b00246` `156a0840400e877b` `156a2bb0150e9d15` `156a60aaa52399c4`
`156a6a7d4b4f0be7` `156a7694fe408359` `156b0af889b24b8a` `156b1ce340573464` `156b37e1ceb219f0` `156b40c1e19a2ce4`
`156b491d89ae4054` `156b4a1fd1b5044f` `156b4f30bde95787` `156b67e04df05380` `156b80f95b6ee1f9` `156b94d5156adaa2`
`156b9bd169fb0f3c` `156bba319b282547` `156bc72adac225a6` `156bcee90a69e0d1` `156be51777adcda0` `156bf56a3a034380`
