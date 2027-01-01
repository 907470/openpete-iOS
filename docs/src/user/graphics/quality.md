# Image quality

These settings change how much detail is drawn and how cleanly. None of
them changes the game.

## Supersampling

Supersampling renders the picture at N times the window's width and height
and averages each NxN block down to one pixel, which smooths jagged edges
and shimmering.

| | |
| --- | --- |
| Settings menu | **SSAA**: **OFF**, **2X**, **3X**, **4X** |
| Dev overlay | **Supersampling** |
| Flag | `--ssaa N` <!-- id: knob:ssaa home -->, 1 to 4 <!-- id: knob:ssaa --> |
| Default | 1 (off) <!-- id: knob:ssaa --> |

The cost grows with N squared: 3X renders 9 pixels per shown pixel, 4X
renders 16. Factors above 4 are reduced to 4, which keeps the render targets
inside an 8 GB card at 1080p, and the size is further capped at the GPU's
largest image. Changing the factor causes a brief pause at large factors
while the targets are rebuilt.

## Resolution

Resolution sets how many pixels the 3D scene is drawn with, separately from
the window. The scene is then stretched to the window's picture area; its
shape always follows the window and `--aspect`.

| Value | Scene size |
| --- | --- |
| `window` (default <!-- id: knob:resolution -->) | The window's own size |
| `N` (1 to 8) | N times the game's original picture: 512x224 on Spyro 1, 512x216 on Spyro 2 and 3, widened in a widescreen view so each original pixel stays N pixels wide |
| `WxH` (64 to 16384 a side) | Exactly W by H pixels; the size does not follow window resizes |

The flag is `--resolution window|N|WxH` <!-- id: knob:resolution home -->,
and the config key `resolution` takes the same values.

A smaller scene is enlarged with sharp edges, keeping each pixel square-cut
and blending only along the remainder; a larger scene is averaged down. The
game's HUD is drawn into the scene, at the scene's size; the stats, the
toasts, the settings menu and screen filters stay at the window's size.

Supersampling stacks on top: the scene is drawn at the resolution times
the supersampling factor and averaged to the resolution before it is
stretched. A size larger than the graphics card or four times the window
allows is reduced, the supersampling factor first, then N, or both sides of
a `WxH` by one factor.

Under an `N` resolution the scene is already drawn on the original pixel
grid, so pixelation (`--raster-quantize`) has no effect. Under a `WxH`
resolution pixelation is off unless you set it.

## Texture filter

The original draws each texture as sharp square dots, which show up close.
A filter draws something else between them:

| Value | What you see | Needs |
| --- | --- | --- |
| `nearest` | The square dots, as on the PSX. | nothing |
| `bilinear` | Smooth, a little blurred: the four nearest dots are blended at every pixel. | little |
| `sharp-bilinear` | Square dots with clean edges, which keep an even width and do not crawl when the camera moves. Far away the same as `bilinear`. | little |
| `jinc2` | Smooth and crisper than `bilinear`, out of sixteen dots. | more; a strong graphics card at high resolutions |
| `xbr` | Slanted edges and curves in a texture drawn as lines, and flat areas left as they are. | more; a strong graphics card at high resolutions |

| | |
| --- | --- |
| Settings menu | **TEX FILTER**: **NEAREST**, **BILINEAR**, **SHARP BILINEAR**, **JINC2**, **XBR**, and mods |
| Dev overlay | **Texture filter** |
| Flag | `--texture-filter nearest\|bilinear\|sharp-bilinear\|jinc2\|xbr\|mod:ID` <!-- id: knob:texture_filter home --> |
| Default | `nearest` (sharp) <!-- id: knob:texture_filter --> |

Every filter covers the level, Spyro and the other characters, reflections on metal,
flames, sparkles and other effects, and the `classic` [shadows](#shadows) of
the other characters. What a [mod](../customizing/mods.md) paints on them is
filtered with them. Menus, text and flat pictures stay sharp.

A mod can bring texture filters of its own. While it is on it is one more
choice, listed by its label, or as `mod:` and its id for the flag and the
config file. It alone then decides which surfaces are filtered and how; one
choice is active at a time. The choice is kept in your settings when the filter
cannot be used, the picture is drawn as with `nearest`, and the menu says why, as
does the mod's row in the [Mods tab](../playing/dev-overlay.md#files-a-mod-makes)
while the mod is on. **COMPILING**, **SHADER ERROR**, **NOT ENOUGH MEMORY** and the
two that begin with **STOPPED THE GAME** can also show for `sharp-bilinear`,
`jinc2` and `xbr`:

| The menu shows | |
| --- | --- |
| **NOT INSTALLED** | The mod is not in the mods folder. |
| **SWITCHED OFF** | The mod is there and not on. A mod switched on while playing is off again at the next start, unless your list of enabled mods names it. |
| **NOT LOADED** | The mod is on and could not be loaded, for one because a mod that it needs is missing. The log says why. |
| **NOT FOR THIS GAME** | The mod is for another Spyro game. |
| **COMPILING** | The filters are being compiled for the graphics card. The picture stays as it was meanwhile, and the game goes on. The first time this can take up to about a minute on a small machine; later the filter changes at once and the word does not appear. After the start of the game everything is drawn as with `nearest` until then. What another mod paints on a character or on the ground follows a little later than the rest. |
| **SHADER ERROR** | A filter of the mod has a mistake, or the graphics driver does not accept it. The log says which, and names the file and the line of a mistake. |
| **NOT ENOUGH MEMORY** | The graphics memory or the computer's memory ran out while the filters were prepared. Choose the filter again to try once more. |
| **NO FILTER** | The mod is on and brings no texture filter, or its description of them has a mistake, which the log names. |
| **STOPPED THE GAME** | The game or the computer stopped right after the filter, or one of the mod's, was drawn for the first time, so it is not drawn. Press {{ key("key:host.menu_select") }} <!-- id: key:host.menu_select --> or Cross on the row, or **Try it** in the dev overlay, to draw it in this session; if that goes well, it is drawn at the next start too. Other values and other mods can be chosen as always. |
| **STOPPED THE GAME WITH** and a name | The same, but it happened with one surface that the named mod paints. That surface alone is drawn as with `nearest`, everything else with the filter. The same key, button or **Try it** draws it with the filter again. |
| **SET BY** and a name | A mod changed the setting. It returns to **YOUR OWN** choice when that mod goes off, and what you choose here wins. |

What no filter changes:

- The outlines of characters, and shapes cut out of a texture such as the rim
  of a wing, keep their steps. [Supersampling](#supersampling) smooths
  outlines.
- Surfaces far away still shimmer when the camera moves.
- A [texture pack](../customizing/texture-packs.md) image whose size is a whole
  multiple of the original's stays sharp.
- Full-colour textures that a mod brings along are smoothed with either
  setting.
- In a level added by a mod, a ground tile laid out unlike the game's own stays
  sharp; the log names it.
- Right after a new scene appears, part of the ground can show fine lines for a
  moment, where one square of its texture meets the next.
- With `--terrain-cache 0` <!-- id: knob:terrain_cache --> the ground shows these
  lines throughout. So it does with a software renderer, and with some of the
  `OPENPETE_TERRAIN_` variables for debugging set. The log names the reason on
  a line that starts with `texture filter: the ground shows fine lines`.
- A mod's material that brings its own vertex shader, or that comes without the
  source of its shader, stays sharp; the log names it.

Filters cost most on integrated graphics. With `bilinear`, on a handheld with Intel graphics, each
picture took the GPU 17% to 33% longer at 1080p in seven test views, the most
where the ground fills the picture. At 2880 by 1800, with the extended level of
detail, that handheld drew 65 to 100 pictures a second in place of 82 to 120 in
the four views that slowed down. In one of them a cap at 60 pictures a second
still held. A mod that replaces Spyro's look can cost more than that when the
camera is close to him. If a small machine gets too slow, set such a cap
([Frame rate](smoothness.md#frame-rate)) or lower the
[resolution](#resolution). On an RTX 4090 at 2560 by 1440 each picture took 4%
to 13% longer in three test views.

`sharp-bilinear` took that handheld 9% to 10% longer than `bilinear` in two
test views at 1080p. With `jinc2` or `xbr` a picture took its GPU about 12 ms at
most in five test views at 1080p; 60 pictures a second leave 16.7 ms. With a mod
on that changes the ground, `jinc2` can fall below 60 pictures a second on
integrated graphics: there it took 24 ms, and `xbr` 14 ms.

A change applies while the game runs: the old picture keeps drawing until the
new pipelines are ready. The first change can take about half a minute on a
handheld; later ones are immediate. If you change it while the game is held with
++f7++ and interpolation is off, characters follow when the game goes on, and so
does the ground with `--terrain-cache 0`. In Spyro 2 the small picture of the
level in the pause screen keeps the filter it was taken with until the next
pause, and in Spyro 3 so does the picture in the middle of the options window
until the game goes on. The native renderer only.

## Shadows

The original draws the shadow under Spyro as a few flat triangles and the one
under every other character as a small picture. Close up the first shows its
corners and the second rings and steps. `high` draws both smooth: Spyro's keeps
its shape and has its corners rounded off, and the others get a circle, about as
large and as dark as the originals.

| | |
| --- | --- |
| Settings menu | **SHADOWS**: **CLASSIC**, **HIGH** |
| Dev overlay | **Shadow quality** |
| Flag | `--shadow-quality classic\|high` <!-- id: knob:shadow_quality home --> |
| Default | `classic` <!-- id: knob:shadow_quality --> |

With either value a shadow falls on the ground alone, not on other characters
or objects.

## Level of detail

The game draws distant parts of a level with simpler geometry and switches
to the detailed version as you approach. OpenPete can instead draw
everything at full detail.

| Value | Effect |
| --- | --- |
| `classic` (default <!-- id: knob:lod home -->) | The game's own detail bands |
| `extended` | Full detail at every distance, out to the edge of the view and beyond |

Settings menu **LOD** (**CLASSIC** / **EXTENDED**), dev overlay **LOD**,
`--lod classic|extended` <!-- id: knob:lod -->, and ++l++
<!-- id: key:host.lod_toggle home --> switches between the two. `extended` draws
many more triangles in wide views; see [Performance](performance.md).

### Far translucency

The game draws some objects, such as gems and the crystals on top of
poles, see-through only when the camera is close to them, and solid
further away; at the switch distance they change look from one moment to
the next. `--lod-translucent-far 1` <!-- id: knob:lod_translucent_far home -->
draws them see-through at every distance, so they do not change look as the
camera approaches. It applies with `extended` level of detail only and with
the native renderer only. The default is `0`
<!-- id: knob:lod_translucent_far --> (off: the game's own switch).

## Fog

The game fades distant terrain and objects into fog. `--fog`
<!-- id: knob:fog home --> picks how the fade is drawn:

| Value | Effect |
| --- | --- |
| `classic` | The game's own fade: each corner of a surface fades with distance, and each textured surface takes one of the game's sixteen fogged palette steps |
| `per-pixel` | The same fog curve, with the palette step picked at every pixel, so textures fade smoothly instead of in steps |
| `off` | No distance fog |

Unset, the fog follows the level of detail <!-- id: knob:fog -->: `classic`
under `classic` LOD and `per-pixel` under `extended`, and it changes when the
LOD changes. Choosing a value, by flag, in `openpete.toml`, with the
[settings menu](../playing/settings-menu.md#rows)'s **FOG** row or with the dev
overlay's **Fog** row under Display, fixes it; later LOD switches leave it
alone. The menu row's **AUTO** and the overlay row's first entry,
**follow LOD**, which names the value it currently gives, return the fog to
following the LOD. In `openpete.toml`, older
`on` and `off` values are read as follow-LOD and `off`.

Under `extended` LOD the game's fade on most levels is a blend toward the
simpler distant geometry, which `extended` does not draw, so there `classic`
and `per-pixel` fade only the levels whose distance is filled with fog, and
`off` removes that fade too.

`--fog-scale N` <!-- id: knob:fog_scale --> moves the fog N times farther
away: 1 is the game's own fog, 100 turns it off in practice. Range 0.25 to
128 <!-- id: knob:fog_scale -->. The default is 1 under both `classic` and
`extended` <!-- id: knob:fog_scale -->. Setting a fog scale, by flag or with
the dev overlay's **Fog scale** row under Display's **Advanced**, fixes it;
from then on LOD switches leave it alone.

## Sector visibility

The game skips level geometry it judges unseen from the camera's position,
for a 4:3 view. In widescreen, with the free camera, or with the camera
inside geometry, the skipped parts can show as missing terrain.

| Value | Effect |
| --- | --- |
| `auto` (default <!-- id: knob:sector_visibility -->) | `filled` on Spyro 2 and 3, `frustum` on Spyro 1. The setting is saved once and applies to every game. |
| `frustum` | Every section of the level and of the sky inside the view is drawn, hidden or not, and depth decides what shows. This departs from the original presentation. |
| `game` | The game's own visibility decision, as the original drew it |
| `filled` | Spyro 2 and 3: the game's own decision, plus the sections of the level and of the sky it leaves out at one position while drawing them from the positions around it, and every water, lava or other see-through surface inside the view. This departs from the original presentation. On Spyro 1 and on levels without the game's visibility data, the same as `frustum`. |

Dev overlay **Sector visibility**, `--sector-visibility auto|frustum|game|filled`
<!-- id: knob:sector_visibility -->. A settings file saved by an earlier
version with `terrain_visibility` has the key renamed to
`sector_visibility` the first time it loads.
