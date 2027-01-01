# Texture filters

A texture is a grid of small coloured squares, its texels. Seen close, one
texel covers many pixels, and the game shows hard squares. A
[texture filter](glossary.md#texture-filter) decides what a pixel shows
instead, from the texels round it.

Your mod can bring filters of its own and say which kind of surface takes
which. The player then chooses your mod in the **TEX FILTER** row of the
graphics menu. One choice is active at a time: the engine's own filter for
everything, or one mod's.

## Try it

A filter needs no C code. Make a folder `mods/soft-ground/` with two files.

`mod.toml`, the [manifest](manifest.md):

```toml
[mod]
id      = "soft-ground"
name    = "Soft Ground"
version = "0.1.0"
api     = 14
game    = ["spyro-1", "spyro-2", "spyro-3"]

[[filter]]
name      = "soft"
shader    = "shaders/soft.glsl"
footprint = "2x2"
picks     = 4
sees      = "nothing"

[texture_filter]
label = "SOFT GROUND"

[texture_filter.channels]
terrain = "soft"
```

`shaders/soft.glsl`, in GLSL, the language of [shaders](shaders.md). It fills
in four texels and their weights, the nearer the more:

```glsl
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    at[0] = ivec2(0, 0);  w[0] = (1.0 - f.x) * (1.0 - f.y);
    at[1] = ivec2(1, 0);  w[1] = f.x * (1.0 - f.y);
    at[2] = ivec2(0, 1);  w[2] = (1.0 - f.x) * f.y;
    at[3] = ivec2(1, 1);  w[3] = f.x * f.y;
}
```

[Start the game](testing-and-iteration.md) with `--mods soft-ground` and
choose **SOFT GROUND** in the **TEX FILTER** row. The first time, the graphics
driver compiles, which can take a minute; until then the picture stays as it
was and the row says **COMPILING**. Then the ground is soft and everything
else shows hard squares. A character that wears a
[material](shaders.md#materials) of another mod changes by itself, a little
after the rest. When the game starts with your mod chosen, it begins with hard
squares and changes once.

If **SOFT GROUND** is not in the row, the manifest has a mistake, and the
[log](testing-and-iteration.md) names it in one line. After a change, start
the game again. What the row says about a mod that is chosen, and the dev
overlay under the mod's name in its list:

| the row | what it means |
|---|---|
| **COMPILING** | your filter is being compiled; the picture before stands meanwhile. A filter that is compiled already changes the picture without this word |
| **SHADER ERROR** | a filter of the mod did not compile, or the graphics driver refused it. One that fails takes the whole choice down, and everything shows hard squares. The message stands in the log, and for a mistake in your file also in `mods/soft-ground/.build/shaders/` |
| **NOT ENOUGH MEMORY** | the same, for want of memory; choosing again tries again |
| **STOPPED THE GAME** | the game ended before the filter had been drawn 120 times and for 60 ticks of the game, about two seconds, so it is not drawn at the next start. The button that the row names tries it again |
| **STOPPED THE GAME WITH** and a mod's name | the same for the filter on that mod's material alone; everything else is filtered. Where several mods share a surface, the first is named |

A filter can also compile by itself and fail together with one material of
another mod: then the surfaces of that material alone stay in hard squares,
and the log names both mods.

Four examples come with the mod SDK, each a manifest and one short file:

- `filter-example`: the plain mix of four texels, the same picture as the
  engine's own `bilinear`. Copy it to begin a filter of your own.
- `n64-three-point`: three texels instead of four, as on the Nintendo 64.
- `sharp-bilinear`: flat squares with edges one pixel wide, by `px`; the same as
  the engine's own `sharp-bilinear`.
- `filter-options`: three looks to choose from, ground and characters apart,
  and a slider; see [Give your filter options](#give-your-filter-options).

## Which surfaces

A channel is a kind of surface. `[texture_filter.channels]` gives each channel
one of your filters by its `name`.

| channel | what it covers |
|---|---|
| `terrain` | the ground and the buildings of a level, also seen through a portal |
| `player` | Spyro, his reflection and his part under water |
| `moby` | every other [moby](glossary.md#moby), the game's word for a character or an object: enemies, gems, Sparx, the other characters one plays in Spyro 3, the 3D pictures of the status display, and models that a skin adds |
| `flame`, `particle`, `shadow`, `tracer` | the small effects of those names |
| `any` | every channel you do not name |

A channel that neither its name nor `any` reaches is drawn in hard squares,
whatever the player had chosen before. With `any` set, `"none"` does that for
one channel:

```toml
[texture_filter.channels]
any    = "soft"
player = "none"
```

Some surfaces take no filter: 2D pictures and texts; surfaces without a
texture, such as the sky and the picture that fills a portal from afar;
everything drawn from an [HD texture pack](textures.md) or from a full-colour
texture of a mod; and [materials](shaders.md#materials) that bring a vertex
shader of their own (except on `terrain`) or come without their source.

A mod may hold several `[[filter]]` blocks, each with a file of its own. It
has one `[texture_filter]` and so one entry in the row.

## The texels round the pixel

`footprint` says which texels your function may name. They are counted from
texel (0, 0), x along a row of the texture, y down its rows. How the surface
lies on the screen does not matter.

```text
"2x2"  round the pixel           "5x5"  round the texel under the pixel, without the corners

    x:  0   1                        x: -2  -1   0   1   2
y 0     A   .                    y -2        .   .   .
y 1     .   .                    y -1    .   .   .   .   .
                                 y 0     .   .   A   .   .
"4x4" goes from -1 to 2          y 1     .   .   .   .   .
in both directions               y 2         .   .   .

A is texel (0, 0).
```

`f` is the pixel's place, in texels, from the centre of texel (0, 0).

- `"2x2"` and `"4x4"`: (0, 0) is the upper left of the four texels round the
  pixel, so both parts of `f` run from 0 to 1.
- `"5x5"`: (0, 0) is the texel the pixel lies in, so both parts run from -0.5
  to 0.5.

`px` estimates how far the place in the texture moves from one pixel of the
picture to the next, in texels: `px.x` along a row, `px.y` down the rows,
never negative, and about the same however the surface is turned. 0.1 means
ten pixels to a texel. It can be 0, so guard a division, and it can jump where
two surfaces meet. Above 1, a pixel can step over texels, and an effect that
shows single texels flickers. Go over to the plain mix of `soft.glsl` there,
by degrees; your own weights have to sum to about 1 for this, or the change
comes too early or too late:

```glsl
float away = smoothstep(1.0, 2.0, max(px.x, px.y));      // 0 near, 1 far
w[0] = mix(w[0], plain0, away);                          // and so on for each weight
```

With `"5x5"`, the four texels round the pixel are (0, 0) and its neighbours on
the side the pixel leans to: the signs of `f` say which, and `abs(f)` stands
for `f`.

Past the edge. The ground goes on past the edge of its texture where the
ground beside it draws the same texture onward; elsewhere the edge texel
repeats. On characters and objects a texel past the piece of texture that the
surface uses counts as not drawn, unless the surface beside it goes on there.

## The function

A filter that needs only the pixel's place, like the one above, says
`sees = "nothing"`. Only with `"2x2"`:

```glsl
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]);
```

Every other one says `sees = "texels"` and gets the texels of the footprint as
`t`:

```glsl
void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS]);
```

The engine declares for you, in GLSL 4.50:

```glsl
struct OpTexel {
    uint key;                 // stands for the texture's own colour, before light and other mods
    bool on;                  // whether this texel is drawn
};
int  op_at(int x, int y);     // the place of texel (x, y) in t
vec3 op_key_rgb(uint key);    // the key's colour, red, green and blue from 0 to 1; black for a hole, a painted one too
```

Your function fills in `OP_PICKS` texels, `at[i]`, and their weights, `w[i]`.

- Every place is (0, 0) and every weight 0 when it is called.
- The weights need not sum to 1: the engine divides by their sum. They may be
  negative, except with `sees = "nothing"` and with `sum = "light"`, where the
  picture of a negative weight is not promised.
- There has to be a sum to divide by. Where it is, without its sign, at most a
  ten-thousandth of the weights' sizes added up, where those sizes add up to
  less than 1e-30, where a weight is no number or beyond a billion, or where a
  loop had to be cut short, the pixel shows the texel it lies in, or the copy
  that stands in for it (see "Texels that are not drawn").
- A place outside the footprint is moved inside, by `op_at` as well: x and y
  each to the nearest that the footprint has, and from a missing corner of
  `"5x5"` to one of the two texels that touch it: (2, 2) becomes (2, 1), (2,
  -2) becomes (1, -2).
- Two keys are equal exactly when the two texels have the same colour in the
  texture's palette. A hole that another mod paints over is `on` and has a key
  of its own, which no colour shares; what is painted there a filter does not
  see. Compare keys with `==` and read them with `op_key_rgb`; which number
  stands for which colour may change. In fog the game takes other palettes,
  step by step, and the keys are of the step nearer to the player: an edge can
  come and go with the distance.
- Neighbours in the game's textures seldom have exactly the same colour, least
  of all on the ground. `==` finds the drawn shapes: eyes, signs, outlines. To
  ask how alike two texels are, compare what `op_key_rgb` gives.
- Compare the members of an `OpTexel`, never two whole ones (`t[0] == t[1]`):
  it may get new members, and the comparison would change.

An example that looks at the texels, Scale2x: the four quarters of a texel are
coloured one by one. A quarter takes the colour of the two neighbours it
touches when those two are equal, unless texels on opposite sides are equal
too. `footprint = "5x5"`, `picks = 1`, `sees = "texels"`.

```glsl
bool same(OpTexel a, OpTexel b) { return a.on && b.on && a.key == b.key; }

void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    OpTexel l = t[op_at(-1, 0)], r = t[op_at(1, 0)], u = t[op_at(0, -1)], d = t[op_at(0, 1)];
    ivec2 side = ivec2(f.x < 0.0 ? -1 : 1, f.y < 0.0 ? -1 : 1);     // the quarter the pixel lies in

    bool open   = !same(l, r) && !same(u, d);
    bool top    = side.x < 0 ? same(l, u) : same(r, u);
    bool bottom = side.x < 0 ? same(l, d) : same(r, d);

    at[0] = open && (side.y < 0 ? top : bottom) ? ivec2(side.x, 0) : ivec2(0, 0);
    w[0]  = 1.0;
}
```

## Texels that are not drawn

`on` is false for a texel in a hole of the texture and, on characters and
objects, for one past the piece of texture that the surface uses. Some
see-through textures have solid parts too; there it is also false for a texel
of the other kind than the pixel's. A repeated edge texel of the ground is on.

- With `"texels"` such a texel is replaced by the drawn one nearest to it in
  the footprint, from centre to centre, and one of them where several are
  equally near: its `key` and the colour that is mixed. Where no texel is
  drawn, nothing is replaced and nothing is seen. Test `on` when you look for
  a shape, as Scale2x does: a copy is equal to its neighbour and would look
  like a flat piece or an edge that is not there. A filter that only asks how
  alike the colours are needs no test, since the copy is what is mixed.
- With `"nothing"` it is left out, and the engine divides by the weights that
  remain. That is why negative weights need `"texels"`, even in a filter that
  looks at none.

You do not decide the outline. On an opaque surface the pixel is there when
its nearest texel is drawn; on a see-through one the engine draws a soft edge
from the four texels round the pixel.

## Rules

- Your file holds `op_filter` and helpers of your own: functions, constants,
  macros. No `#version`, no `#include`, no `main`. You may add a form of your
  own to one of GLSL's functions, such as a `max` of three numbers. Names that
  begin with `op_` or `OP_`, or with `Op` and a second capital, as `OpTexel`,
  are the engine's; `OP_PICKS` and `OP_TEXELS` come from your manifest.
- It is arithmetic and nothing else. It may use:
    - `float`, `int`, `uint`, `bool`, their vectors, the matrices of `float`,
      and arrays and structs of these;
    - `if`, `switch`, `? :` and loops. The engine sees the end of a loop that
      counts whole numbers from one to another. Any other loop, such as one
      that goes on until a `float` is small enough, may take a fixed amount of
      work and is cut short after that: the log names it when the mod is
      loaded, with the number of turns it has. Where it was cut you see hard
      squares. A loop that nothing can end is refused;
    - GLSL's functions for angles, powers, numbers (`abs` to `fma`,
      `floatBitsToInt` and its kin), lengths and directions, matrices,
      comparisons of vectors, and bits;
    - what this page names of the engine.

  Everything else is refused when the filter is loaded: texture reads,
  `discard`, `gl_` names, `dFdx`, `fwidth` and their like (`px` is there for
  that), `double`, `layout`, inputs and buffers, `#extension`. Build no
  `OpTexel` of your own. Very large files and arrays, very long loops and
  macros that write out to very much text are refused too; the log names the
  limit.
- It may be called more than once for a pixel, with other texels each time,
  and keeps nothing between. A filter that writes to a global variable is
  refused, and so is one that compares two whole `OpTexel`.
- Advice, not checked: read `t` only at places fixed in the file,
  `t[op_at(1, 0)]` or a loop from a number to a number. A place worked out
  from `f` makes the shader slow. A place past the end of an array is moved to
  its last element, where the engine cannot see the mistake and refuse it. To
  choose between texels, read both and choose between the values, as Scale2x
  does. What you write into `at` may be worked out freely.

## The manifest

| key of `[[filter]]` | | |
|---|---|---|
| `name` | required | how the channels and your C code call it; not `none`, `nearest` or `bilinear` |
| `shader` | required | the file, from the mod's folder |
| `footprint` | required | `"2x2"`, `"4x4"` or `"5x5"` |
| `picks` | required | how many texels your function fills in, 1 to 16, the same for every pixel |
| `sees` | required | `"nothing"` or `"texels"` |
| `sum` | `"plain"` | `"plain"` mixes the numbers of the colours; `"light"` mixes them as light (to the power 2.2 and back), which keeps thin bright lines bright. Not for negative weights |
| `hold` | `0` | 0 to 1, see "Ringing"; not with `"nothing"` |
| `turned` | `false` | see "One corner instead of four"; only with `"5x5"` |
| `params` | none | numbers from the mod's settings, see [A slider](#a-slider) |

`label` in `[texture_filter]` is what the menu shows: at most 12 letters,
digits, spaces and hyphens. Without it, the mod's name, cut.

A key this page does not name, a value of the wrong kind, an unknown channel
or an undeclared filter keeps the mod's entry out of the row, with one line in
the log. The rest of the mod loads.

## Give your filter options

The player finds a mod's settings in the dev overlay's Mods tab. There are two
kinds for a filter, and the example mod `filter-options` has both:

| what the player sets | how | when it acts |
|---|---|---|
| a number or a switch inside one filter | `params`, no C code | while it is dragged |
| which filter is drawn, and on which surfaces | C code | on **Apply** |

### A slider

Declare a setting with a [`[[config]]`](manifest.md#config) row and give it a
name for the shader in `params`:

```toml
[[config]]
key     = "look.softness"
type    = "float"
default = 0.5
min     = 0.0
max     = 1.0
label   = "Softness"

[[filter]]
name      = "soft"
shader    = "shaders/soft.glsl"
footprint = "2x2"
picks     = 4
sees      = "nothing"
params    = { softness = "look.softness" }
```

The shader reads the name like a constant of its own, without declaring it.
The filter of "Try it", from hard squares to fully soft:

```glsl
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    vec2 g = mix(step(0.5, f), f, softness);
    at[0] = ivec2(0, 0);  w[0] = (1.0 - g.x) * (1.0 - g.y);
    at[1] = ivec2(1, 0);  w[1] = g.x * (1.0 - g.y);
    at[2] = ivec2(0, 1);  w[2] = (1.0 - g.x) * g.y;
    at[3] = ivec2(1, 1);  w[3] = g.x * g.y;
}
```

The picture follows the slider while it is dragged, also in a paused game, and
nothing is compiled. Letting go writes the value into `config.toml`.

- The row's `type` is the type in the shader: `float`, `int` or `bool`. A
  `string` is refused: a choice in words is one between filters, below.
- `float` and `int` need `min` and `max`, and the shader never sees a value
  outside them.
- A filter reads at most 8 numbers. Several filters may read one setting. Two
  `[[filter]]` blocks with the same `shader` and other settings in `params`
  are two filters, for two channels with a slider each.
- The value is not known when the shader is compiled. It cannot be the size of
  an array, stand in a `case`, in a line that begins with `#`, or in a `const`
  outside a function. It cannot be written to.
- `footprint`, `picks` and the other keys of `[[filter]]` hold for every value.
  A slider cannot change them.
- A loop that runs up to a number of yours is one whose end the engine does not
  see (see "Rules"), and is cut short like any such loop.
- In a filter with a loop, of whatever kind, every new value counts like a new
  filter: if the game ends before it was drawn 120 times and for 60 ticks, the
  next start shows STOPPED THE GAME and leaves the filter out. A filter without
  a loop is not checked again. Bound your loops and the setting's `max` so that
  the dearest value still runs well.
- A setting that [`[prepare]`](manifest.md#prepare) lists cannot stand in
  `params`.
- C code that reads the same setting with `config_*` sees the new value when
  the mod is loaded next.

### A choice of looks and surfaces

Filters that differ in more than numbers, such as in `picks`, are `[[filter]]`
blocks of their own. The setting is a list of their names:

```toml
[[config]]
key     = "look.style"
type    = "string"
default = "soft"
items   = ["soft", "sharp", "n64"]
label   = "Look"
```

Each **Apply** loads the mod again, so the entry point reads the settings and
hands the filters out with `texture_filter_set`:

```c
#include <openpete_mod_api.h>

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    char look[16];
    api->config_str(self, "look.style", "soft", look, sizeof look);
    api->texture_filter_set(self, OP_CHAN_TERRAIN,
                            api->config_bool(self, "where.ground", 1) ? look : "none");
    api->texture_filter_set(self, -1, look);
    return 0;
}
```

The second argument is a surface of "Which surfaces" as `OP_CHAN_TERRAIN`,
`OP_CHAN_PLAYER`, `OP_CHAN_MOBY` and so on, or -1 for every one that neither
your code nor the manifest names. A mod with this call declares
`runahead = "host-fx"` in its `[mod]`. `"none"` is hard squares. What C sets goes
before `any` of the manifest, and a name that is none of your filters is refused
with a line in the log. All filters of the mod may read the same slider.

## What it costs

Try your filter on the slowest machine you can find, for some minutes: the one
below holds its full speed for half a minute only. Two filters on a handheld
with Intel graphics, 1080p, on mains with the power profile at power saver,
the whole picture in the fifth minute, at the dearest of five places in the
games. 60 pictures a second leave 16.7 ms.

The two and `sharp-bilinear` below are built in by now. They were measured as
mods, and a built-in filter takes the same time as its text in a mod: within
0.4% for each of the three on that handheld.

| filter | alone | with another mod's material on the ground |
|---|---|---|
| xBR: `"5x5"`, 3 picks | 12.0 ms | 14.1 ms |
| JINC2: `"4x4"`, 16 picks, `hold`, negative weights | 12.1 ms | 24.2 ms |

With the power profile at balanced, the dearest of the four takes 20.1 ms,
still over.

A filter with `sees = "nothing"` costs far less: the engine draws with its own
bilinear and takes only the weights from you. The same machine at balanced, in
the first minutes, at a dear place in Spyro 1 and at the start of a level in
Spyro 3, the graphics chip at a third of its highest clock:

| filter | Spyro 1 | Spyro 3 |
|---|---|---|
| built-in bilinear | 9.1 ms | 8.0 ms |
| `filter-example`, the same picture | 9.5 ms | 8.3 ms |
| `n64-three-point` | 9.5 ms | 8.3 ms |
| `sharp-bilinear` | 9.9 ms | 8.8 ms |

That holds with `sum = "plain"`, and where no mod's material covers the surface.

On a character a material counts less, since it covers less of the picture.
One of the heaviest skins there is, at balanced: about 10 ms in play with
either filter; with its face filling the picture 10.9 ms with xBR and 17.7
with JINC2, just over.

- Alone, your own arithmetic is what costs; the number of picks matters
  little.
- A filter that reads `params` takes 3 to 5 % longer for a picture than the
  same text with the numbers written in: 0.3 ms in Spyro 1 and 0.4 ms in
  Spyro 3, measured like the table above. With eight numbers it was as much as
  with one. Make a slider of what a player should turn, and write the rest in.
- Where another mod's material covers the surface, that material runs once for
  every pick, and with `"nothing"` for each of the four texels round the
  pixel, however few you pick. Few picks then count most.
- Negative weights cost extra there: the engine works out the brightest spots
  a second time.
- A material that changes which texels are drawn makes every filter dearer,
  since the engine has to ask it about the whole footprint.

A filter finds edges in the game's own texture, not in what a skin paints over
it: `key` stands for the texture underneath. What the filter mixes is the
painted colour.

Such paint is asked for at the centres of the texels you pick. A skin that
paints finer than a texel, such as the rim of an eye, comes out softer with a
filter that mixes four, and frayed with one that picks whole texels, as xBR
does. The author of the skin can keep a detail as it is by painting it at
`op_uv_exact()`.

A large table of numbers in your file may compile slowly on some graphics
cards. Work the numbers out where you can.

## Ringing

A filter with negative weights is sharper than the plain mix, and draws pale
and dark rims beside hard edges. `hold = 1` keeps red, green and blue each
between the least and the greatest of the four texels round the pixel; 0.8
goes eight tenths of the way there.

Of those four, the ones named in `at` count, even with the weight 0, and a
pick you leave alone names (0, 0). So a filter with `hold` has at least four
picks and writes all four: with `"4x4"`, and with `turned`, they are always
(0, 0), (1, 0), (0, 1) and (1, 1); with `"5x5"` the signs of `f` say which.
The four change where the pixel crosses the centre of a texel; beside a hard
edge a strong filter can show a fine line there, fainter with a smaller
`hold`.

## One corner instead of four

A filter that rounds corners can set `turned = true`. The texels then come
turned by quarter turns, `f` and `px` with them, so that the pixel always lies
towards corner (1, 1): both parts of `f` are 0 or more. You write the rule for
one corner and fill in `at` as if nothing were turned; the engine turns the
places back. The texels are turned, not mirrored: a rule that is not the same
when x and y change places draws pinwheels.

This one cuts a texel's corner where the two neighbours beside it have one
colour and the texel has another. `footprint = "5x5"`, `picks = 2`,
`sees = "texels"`, `turned = true`, with `same` from Scale2x:

```glsl
void op_filter(OpTexel t[OP_TEXELS], vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    OpTexel here = t[op_at(0, 0)], right = t[op_at(1, 0)], down = t[op_at(0, 1)];
    float soft = max(0.5 * (px.x + px.y), 0.0001);                  // an edge one pixel wide
    float cut  = smoothstep(-soft, soft, f.x + f.y - 0.6);          // f.x + f.y is 1 in the corner

    w[0] = 1.0;                                                     // the texel itself
    if (same(right, down) && !same(here, right)) { at[1] = ivec2(1, 0);  w[1] = cut;  w[0] = 1.0 - cut; }
}
```

## What stays

For a mod with this `api`, these stay: the two forms of `op_filter`, the
texels of each footprint and which one is (0, 0), `f` and `px`, what each
manifest key and value means, how keys compare, the division by the sum and
what happens without one, and that a copy of the nearest drawn texel stands in
for one that is not drawn.

Everything else may change, such as: which surfaces a channel holds and how
many channels there are, what lies past an edge, which of several equally near
texels is copied, the outline and the soft edge, how often your function and
other mods' shaders run and whether they run where it cannot matter, and the
last digits of a colour from version to version and from one graphics card to
the next. When a channel is split, the new part takes the filter of the old
one until you name it. New manifest keys, new members of `OpTexel`, new `op_`
functions and higher limits may be added.
