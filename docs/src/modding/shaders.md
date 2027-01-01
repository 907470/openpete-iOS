# Shaders

Mods ship GLSL source. The engine compiles it at load with in-process
glslang in the `vulkan1.0` dialect, caches the SPIR-V by content hash
under `<mod>/.build/shaders/`, and writes compile errors to
`.build/shaders/<name>.log`. A broken shader yields an unavailable effect
and a log line; the mod still loads.

Shaders run on the GPU and cannot touch guest RAM. C code may read game
state to feed uniforms; nothing flows back.

| Kind | API | Effect |
|---|---|---|
| Post-process | `shader_register`, `postfx_register`, `postfx_enable`, `postfx_set_uniforms` | Fullscreen fragment passes over the composed frame: CRT simulation, grading, scanlines |
| Material | `[[material]]` rows, or `material_register` | Replaces the fragment shading of a subset of the engine's own draws: a [moby](glossary.md#moby) class, a terrain tier, the flame plume. The manifest form needs no C |

A mod shades what the engine draws; it cannot add draws of its own.

## Glossary

| Term | Meaning |
|---|---|
| selector | The set of keys deciding which of the engine's draws a material repaints. Every key is optional and an omitted key matches everything, so a selector widens as keys are left out. |
| channel | The family of draws a selector names: `moby`, `terrain`, `player`, `flame`, `particle`, `sky`, `shadow`, `tracer`, `portal`, or `any`. |
| ident | An identity within one channel, since a channel covers several kinds of draw: a flame's ribbon against its caps, a particle kind and class, a portal preview kind, Spyro against his reflection, a tracer ribbon against Zoe's zap. |
| tier | Which terrain detail level a face belongs to, `hp` or `lp`. Omit the key to take both. |
| pass | One fullscreen post-process draw a mod registers. Passes run every [present](glossary.md#present). |
| point | Where in the frame a pass runs: `OP_POSTFX_SCENE` before the HUD, `OP_POSTFX_COMPOSITE` after it. |
| refine callback | A callback run during [extraction](glossary.md#extraction), once per matched instance, returning that instance's uniform block or declining the match. |

## Registering a shader

```c
int frag = api->shader_register(self, "shaders/crt.frag");
```

The path is relative to the mod and the extension selects the stage. The
call returns `-1` for a missing file, a compile error, or a module that
uses 64-bit floats (`double`, `dvec*`, `dmat*`: the SPIR-V `Float64`
capability). The engine creates its device without 64-bit float support,
so such a shader is refused at compile and at load, prebuilt `.spv`
included, with a log line naming the mod and the file.

Every shader includes the binding contract:

```glsl
#version 450
#extension GL_GOOGLE_include_directive : require
#define OP_POSTFX_STAGE_FRAGMENT 1     /* post-process fragments only: defines op_uv, op_color */
#include "openpete_shader_api.glsl"
```

The include resolves to `<exe>/sdk/shaders/openpete_shader_api.glsl`.
The cache stamp beside each compiled module records every file the
compile included, in the SDK or beside the shader, with its hash, so an
edit to any of them recompiles the modules that read it. The cache keeps
the modules of a shader's present text; an update of the game recompiles
only when it changes the compiler or a file the shader includes. Material
shaders include `openpete_psx_material.glsl` or
`openpete_psx_decal.glsl` instead; never both, since each claims the same
descriptor set.

A shader may declare specialization constants of its own; each keeps the
default its declaration gives. The `constant_id`s 0 to 31 belong to the
engine, which sets some of them; a mod's own start at 100. An older shader
that uses an id below 100 keeps its default too, unless its contract file
declares that id. In a vertex stage the engine sets 0, 1 and 6.

To ship without source, place `<path>.spv` where no source sits beside
it (a source that the mod's [prepare step](prepare.md) makes does not
count), with a `<path>.spv.ihash` sidecar holding the interface hash of the
SDK it was built against. The module is the one the engine built from the
source: for `shaders/crt.frag` the file
`.build/shaders/shaders_crt.frag.<16 digits>.spv`, with nothing else
between the shader's name and the digits. There is one such file for each
shader, or the newest counts; copy it and call the copy `<path>.spv`. The
digits change with the source, so a script finds it by the pattern
`shaders_crt.frag.????????????????.spv`. A missing or different sidecar
refuses the shader, and the log line names
the running SDK's hash for it, to be copied into the sidecar of a module
built with that SDK.

Ship a material for terrain with its source. Without it the ground keeps the
game's own look unless the player runs with `--terrain-cache 0`: the engine
compiles a module of its own from the source for the ground it retains
([Declare a material in the manifest](#declare-a-material-in-the-manifest)
names the two ways terrain is drawn). The log warns of such a material when it
loads.

Ship a material for mobys with its source too. A prebuilt module leaves the
textured see-through faces of a moby as the game draws them. It colours the
untextured ones, such as the faces of a gem, but a gem that is sunk into the
ground then ends where the ground begins. A module built with v0.5.0 or
v0.5.1 also draws an untextured (B+F)/2 face, such as the glass of Spyro 2's
orbs, and a model's see-through face under an HD texture pack, opaque; build it
again to keep them see-through.

A module is held to the contract file it was built against and to every
file that one includes: `openpete_shader_api.glsl`,
`openpete_psx_material.glsl` or `openpete_psx_decal.glsl`, each with its
own hash. Comments and layout do not count, nor does the mod API version.

A sidecar written for v0.5.0 or a later release stays accepted as long as
the current interface still serves that release's modules. Such a module
draws what it drew under its release, faults of the contract file
included, and a rebuild cures those: a terrain material built with v0.5.0
or v0.5.1 takes a wrong palette on some ground of Spyro 2 and 3.

The other files under `<exe>/sdk/shaders/` belong to the engine: a shader
that includes one directly compiles, but the hash does not guard its
prebuilt form against a change of that file.

A material may read the engine block `op_engine` too: it declares the
block itself, at set 3 binding 0 with the members of
`openpete_shader_api.glsl` in their order. Its declaration there is part
of what a material's hash covers.

## Post-process passes

```c
int fx = api->postfx_register(self, frag, OP_POSTFX_COMPOSITE, /*order*/ 0);
api->postfx_set_uniforms(self, fx, &params, sizeof params);   /* copied; any context */
api->postfx_enable(self, fx, 1);
```

Injection points:

- `OP_POSTFX_COMPOSITE`: after the scene and the HUD are composed, before
  the present blit. Sees the whole frame including the HUD.
- `OP_POSTFX_SCENE`: after the 3D scene, before the HUD, so grading and
  fog tint the world while the HUD stays untouched. Receives scene depth
  at `op_scene_depth`.
- `OP_POSTFX_PRESENT`: reserved; registration is refused.

Passes run on every present, lowest priority first. A mod later in the
enabled list ranks higher, so its pass runs later and sees every earlier
pass's output; `order` breaks ties within one mod, lower first. The
renderer runs at most 15 passes per injection point, its own included;
over that, the lowest-priority passes are dropped and one warning is
logged.

A picture the game takes of its own screen (the frozen world behind a
pause, the copy Spyro 2 and 3 shrink or show again behind a menu) holds
the scene without any pass and without a mod's `draw_text`. The present
that shows the picture runs the passes over it once, with everything
else, and draws the text on top.

Inputs: `op_prev_pass` (set 0), `op_scene_depth` (set 1; the opaque
terrain pre-pass depth, meaningful at the `SCENE` point, no mobys),
`op_prev_frame` (set 2, for temporal effects). The engine block
`op_engine` at set 3 binding 0 carries `op_time` (host seconds since the
program started; a level load, a savestate load or a mod reload does not
reset it), the [tick](glossary.md#tick), the interpolation
alpha (the value present hooks see), the resolutions, and the aspect
ratio. The mod's own block is set 3 binding 1: declare it
[`std140`](glossary.md#std140) and
mirror the layout in the C struct by hand. `postfx_set_uniforms` copies
the bytes verbatim, at most 1024.

Example: `crt-beans` (a three-pass CRT model, shipped under
`sdk/examples/`).

## Materials

A material replaces the fragment shading of a subset of the geometry the
engine draws. A *selector* names the subset; the engine decides per draw
whether the shader runs. The shader never receives game structs and never
decides whether it applies.

A material inherits its draw group's blend mode, depth policy, and draw
order and changes colour math only. It cannot move, reorder, hide, or
re-composite geometry. On an additive draw the output is still added.
It reaches the faces of every blend mode: opaque, (B+F)/2, B+F, B-F and
B+F/4, where B is the picture behind the face and F the face's colour. On a
B+F/4 face, such as the glass of Spyro 3's butterfly bottles, a quarter of
the output is added, so white brightens the picture by at most a quarter.
Versions up to v0.5.1 draw a model's B+F/4 faces, and its untextured B-F
faces, without the material.

### Declare a material in the manifest

```toml
[[material]]
frag    = "shaders/tint.frag"
channel = "player"
params  = [1.0, 0.55, 0.15, 0.45]    # the shader's std140 block
```

Every selector key is optional; an omitted key matches everything:

| Key | Meaning |
|---|---|
| `frag`, `vert` | Shader paths relative to the mod. A material with a `vert` stays unfiltered under a [texture filter](glossary.md#texture-filter), except on terrain, which always takes the engine's vertex stage; the log names it when the mod loads |
| `channel` | `any`, `moby`, `terrain`, `player`, `flame`, `particle`, `sky`, `shadow`, `tracer`, `portal` |
| `ident` | Channel-local identity: flame ribbon (0) or caps (1); particle `(kind << 8) \| sel` with kinds 0 quads, 1 lines, 2 glow rings, 3 sparkle flares, 4 sparkle lines, 5 dragon star (`OP_PART_*`; `sel` is the particle class of a quad or line on Spyro 1 and 0 for the other kinds; on Spyro 2 and 3 `sel` is reserved: a nonzero `sel` matches no draw and logs a warning at registration, and their quads and lines are reached by ident -1; the dragon star is Spyro 1 only); shadow caster kind; portal preview kind (Spyro 2 and 3 draw the background quad and the picture, no fogged dome); player kind, 0 Spyro, 1 his mirrored reflection on a reflective floor, 2 the part of him below the water surface while he swims (`OP_PLAYER_*`; 1 and 2 are Spyro 2 and 3 only); tracer producer, 0 ribbons, 1 meshes, 2 Zoe's zap (`OP_TRACER_*`; Spyro 1 draws ribbons only); on `moby`, the moby class |
| `class` | Moby class. Without `channel` the row matches mobys only; an `ident` without `channel` matches every channel but terrain, whose faces have none |
| `texture` | Terrain texture-record ID, 0 to 127 |
| `level` | Level ID. Texture IDs are per level, so a `texture` row usually needs this |
| `tier` | `"hp"` or `"lp"`; omit for both. Terrain only: a row with it never matches a moby |
| `textured` | `true` or `false`; omit for both. On `moby`, `true` matches every moby triangle and `false` none |
| `env_anim` | `true` selects only the terrain faces the game animates: a face whose texture record a texture swap or UV scroll rewrites, or whose vertex or vertex colour a geometry or colour animation rewrites, textured or not. `false` selects only the terrain faces the game does not animate (from `api = 13`; below it `false` narrows nothing). Omit for both. Terrain only: a row with it never matches a moby |
| `params` | Floats handed to the shader as its uniform block |
| `exclusive` | `true` makes the material terminal: no material ranked below it composes beneath it ([Compose materials](#compose-materials)). From `api = 13`; below 13 every material is terminal and the key is ignored |
| `enabled` | `false` ships the row switched off |
| `game` | One game id or an array of them; the row registers on those games only. Omit for every game the mod loads on |

A far surface the game draws from its static low-detail mesh is not an
animated face, so at classic LOD an `env_anim = true` row can select
a lava pool near the camera and not far from it, and an
`env_anim = false` row the far one.

An unknown key is ignored, so a mistyped selector matches more than you
meant. The log warns once for each such key, with the mod's id, the first
row that has it (counted from 0) and the known key nearest to it:

```text
my-mod: [[material]] row 0: unknown key "txture" (did you mean "texture"?) - ignored
```

An unknown value of `channel` or `tier` is an error, and the row is skipped.
A row whose channel the running game does not serve, or
with channel `any` on a game that serves none, is logged and skipped,
and `material_register` refuses the same channel with one log line and
-1; today every game serves every channel.
`declarative-example` is a complete example: one manifest,
asset files and one `.frag`.

Terrain is drawn two ways: retained in GPU buffers, near and changing
geometry included, or, with `--terrain-cache 0` and on a software renderer,
walked per present. The engine compiles a material's `.frag` once per path
and gates both with the same occlusion verdicts, so one shader covers both,
and a terrain material does not reduce the retained set.

### Register a material from C

```c
openpete_mod_material_selector_t sel = openpete_mod_material_sel_any();
sel.channel    = OP_CHAN_MOBY;
sel.moby_class = 42;
int mat = api->material_register(self, &sel, frag);
api->material_set_params(self, mat, &block, sizeof block);   /* std140, at most 256 bytes */
api->material_enable(self, mat, 1);
```

Build the selector with `openpete_mod_material_sel_any()` and assign
fields; never zero-initialise it. The struct carries its own size and
flag mask, and the engine refuses a selector it cannot honour exactly.

Where two materials claim one draw, the mod later in the enabled list
ranks higher, on every channel and on terrain alike, refine or
declarative. Inside one mod the registration order decides, selected by
the mod's `api` pin: from `api = 13` the later registration ranks
higher, and below 13 the first one does. Manifest rows arm before the
entry point runs, so from `api = 13` a C registration ranks above a
manifest row on the same selector, and below 13 the row does. Whether
the higher material alone shades the draw or composes over the lower
ones is the pin's other effect ([Compose materials](#compose-materials)).

On the moby channel a refine callback's `-1` means "not mine": the moby
passes to the next material in this order that matches it. A declarative
material takes it; a refine material is asked in turn. The moby keeps
stock shading only when every matching material declines, and a refine
ranked below the material that takes a moby is not asked. A material
matches a moby when its channel is `moby` or any, its class and `ident`
are the moby's class or unset, its `level` is the current level or
unset, its shader is not a decal shader, and it has no terrain key
(`texture`, `tier`, `env_anim`, `textured = false`).

A mod first enabled during a session (from the Mods tab) ranks above
every mod in the enabled list, and such mods rank among themselves by id;
its function overrides take the chain tail in the order the mods were
enabled. A restart applies `enabled.txt` order. A dependency ranks below
the mods that depend on it. In a windowed run, on the present that
enables such a mod, mobys keep the material outcome computed before it
entered, and its materials draw stock on the presents that follow until
their pipelines finish compiling. On the other channels, and on a
terrain face or moby the extraction left to the draw, the draws keep the
outcome they had before the mod entered until its composition module is
installed; a moby or terrain chain stamped with one of its materials
draws stock on the present that enables it.

### Compose materials

The `api` pin selects composition on every channel, terrain included. A
material of a mod pinned at `api = 13` or later composes. A material of a
mod pinned below 13 or with no `api` key, and a row with `exclusive =
true` (`OP_SEL_EXCLUSIVE` in a C selector's `flags`, refused below 13),
is terminal.

The engine walks the materials that match a draw from the highest rank
down. A composable material that takes the draw continues the walk; a
terminal one ends it. The draw runs every material the walk took, lowest
rank first: each `op_material` receives the previous one's output, alpha
included and unclamped, and the lowest receives `base`. A material that
returns without reading `base` replaces the ones below it. A material on
channel `any` composes on every channel it matches. A refine material
composes on the moby and terrain channels, and a refine ranked below a
composable material that takes the draw is asked as well, unless it
cannot be linked.

- The highest material that takes the draw shades it alone, and the walk
  stops there, when it is terminal, has a vertex stage, or cannot be
  linked.
- Below a composable material, a material that cannot be linked is
  skipped, a material with a vertex stage joins only as the lowest (the
  draw uses its vertex stage), and a material whose `op_material`
  returns its parameter unchanged is left out.
- At most 8 materials compose on one draw. Over 8, the walk keeps the 8
  highest-ranked and drops the rest, the lowest-ranked first.
- Linking recompiles each member from its source into one module per
  shading contract, every member's identifiers renamed, so a mod's
  shader needs no change to compose. A prebuilt `.spv` shipped without
  its source cannot be linked and draws alone. From `api = 13` a shader
  whose `op_material` reaches a `discard` is refused; below 13 it cannot
  be linked.
- Moby drop-shadows (channel `shadow`, `ident = 0`) compose among decal
  shaders (`openpete_psx_decal.glsl`). Spyro's own shadow (`ident = 1`)
  has no material stage: a material selecting it draws nothing.

A material pinned below 13 takes no material beneath it, so it shades
as it did before composition unless a composable material ranked above
it composes over it. `exclusive = true` gives a material pinned at 13 or
later the same behaviour.

`material_register` is refused inside a present, and a UI section runs
inside one. A material that follows a value the player is changing
retargets with `material_set_selector` instead:

```c
sel.moby_class = picked;
api->material_set_selector(self, mat, &sel);
```

The handle, shader, refine callback, and enabled state survive. From a
present hook or UI section the change applies at the next tick, since
selection is constant across a present; the material keeps its old key
until then.

`api->moby_classes(self, buf, cap)` returns the moby classes the current
level's load placed in the game's model table, ascending, from an
engine-side snapshot refreshed once per tick, so it is safe from a UI
section and gives a class picker no dead entries. On Spyro 3, whose
model table keeps the rows of earlier levels, the set is the classes of
the load's own model lists, not every filled row. Spyro 2's model table
also keeps earlier levels' rows and its loads keep no list, so there the
set is the classes of the level's moby array that have a model row:
every class the level placed, plus any spawned since. Class ids run to
767 on Spyro 2 and 3; the call copies at most `cap` entries, so a buffer of any
size is safe, and `moby_classes(self, NULL, 0)` returns the count.

### Write a material shader

```glsl
#version 450
#extension GL_GOOGLE_include_directive : require
#include "openpete_psx_material.glsl"

layout(set = 3, binding = 1, std140) uniform op_instance { vec4 tint; };

vec4 op_material(vec4 base)          // base = the engine's own result
{
    return vec4(mix(base.rgb, tint.rgb, tint.a), base.a);
}
```

`base` is the face as the engine would draw it: [CLUT](glossary.md#clut) decode, perspective
divide, PSX modulation, and any installed HD texture replacement applied.
For untextured draws it is the interpolated vertex colour. `base.a` is 0
at a transparent texel, about 0.5 where a (B+F)/2 face lets the picture behind
it through, textured or not, and 1 on an untextured face of any other blend
mode. Return it unchanged unless the material means to change transparency:
after the call the engine draws nothing where the returned alpha is 0, and any
other alpha paints over the hole. Only a (B+F)/2 face reads the alpha beyond
that: 1 makes it opaque, and half of `base.a` lets three quarters of the picture
behind it through. On a see-through face that shows an image of an HD texture
pack, `base.a` is the image's own alpha. Up to v0.5.1 it was 1 on that face
of a model, and on an untextured (B+F)/2 face.

The engine owns `main()`. The stock fragment stage also runs the
per-pixel surface verdicts that decide which surface exists at a pixel; a
shader that owned `main()` would replace those verdicts and break
whenever the engine changed them.

### Reserved names

The SDK headers put the engine's own names in your shader's global scope,
and a new release can add more. These prefixes belong to the engine:

- `op_`, `Op` and `OP_`
- `v` followed by a capital letter, such as `vUV`

Do not declare a function, variable, type, block or macro with one of
them, except the names these pages tell you to declare: `op_material`,
`op_instance` and `OP_POSTFX_STAGE_FRAGMENT`. The input locations of a
material shader belong to the engine too, so do not declare an `in`
variable: read the face through `base` and the `op_*` functions. A shader
that breaks either rule can stop compiling when the SDK changes.

Descriptor bindings these pages do not name are the engine's as well. A
material's own block is `op_instance`, at set 3 binding 1. A block at one
of the engine's bindings, such as set 4 binding 2, compiles without an
error and reads the engine's data instead of yours.

### Texture filter

Under a [texture filter](glossary.md#texture-filter) your material is
filtered without a change; how a mod brings a filter of its own is on the page
[Texture filters](texture-filters.md). Everything it does runs once for each texel the
filter reads, on that texel, as with the filter off; the engine blends the
results.

- `op_uv()` is the position of the texel this run is for, never below 0, and
  `op_psx_texel(ivec2(op_uv()))` reads it. `base`, `op_psx_shade()` and
  `op_pack_shade()` are the colour of that one texel, not filtered. Beside a
  highlight they can be a little brighter or darker than with the filter off.
- `op_uv_exact()` is the pixel's own position, the same in every run. Use it
  for a curve or a pattern you draw yourself. With the filter off it equals
  `op_uv()`.

The SDK that has `op_uv_exact()` defines `OP_HAS_UV_EXACT`, whether a filter is
on or not. Where the macro is missing, use `op_uv()`.

Draw a curve from the pixel's own position. From `op_uv()` it would get the
texture's resolution and a soft edge:

```glsl
layout(set = 3, binding = 1, std140) uniform op_instance { vec4 tint, ring; };

vec4 op_material(vec4 base)
{
    if (base.a == 0.0) return base;                          // a hole stays a hole
    float d = distance(op_uv_exact(), ring.xy);              // texels from the centre
    float on = step(ring.z, d) * step(d, ring.z + 0.75);     // a line 0.75 texels wide
    return vec4(mix(base.rgb, tint.rgb, on), base.a);
}
```

A run's `op_uv()` is the middle of its texel, so `fwidth(op_uv())` is 0 inside a
texel and a whole texel or more across its border. For the size of a pixel in
texels, as a line of constant width needs, take `fwidth(op_uv_exact())`, which is
the same in every run. Take it before any `return`.

On a textured face of a moby or of Spyro, read a texel that must keep its hard
edges, such as a letter or a pixel pattern, at the pixel's own position:

```glsl
vec4 op_material(vec4 base)
{
    vec4 t = op_psx_texel(ivec2(op_uv_exact()));             // the same texel in every run
    return vec4(op_psx_modulate(t.rgb, op_color().rgb), t.a);
}
```

Terrain has no hard texel under the filter. `op_psx_texel()` reads the texture
of the run's texel, which past the edge of a ground tile is the neighbouring
tile's, so along those edges the same line mixes in a texel of the wrong tile.

!!! warning
    Decide one thing with one coordinate. When a curve tested with
    `op_uv_exact()` and a texel chosen with `op_uv()` decide the same thing,
    such as which side of an edge is painted, they disagree along that edge
    and it shows a seam.

The runs do not see each other: give a global variable its value at the
start of `op_material`. A value a global gets where it is declared is set once
a pixel, before the runs, so `vec2 at = op_uv();` there holds the pixel's own
position. To draw nothing, return alpha 0. A `discard` ends the drawing of its
own run but does not leave a loop, so leave the loop yourself.

A see-through face (water, glass, a waterfall) fades out towards its
transparent texels when you return `base.a`, because the runs on them draw
nothing. A material that returns an alpha of its own there is as solid as
with the filter off. Do not scale a colour by coverage yourself.

A face that shows an image of an HD texture pack runs the material once.
The player picks the filter, `--texture-filter`; one from a mod can differ from
channel to channel ([Which surfaces](texture-filters.md#which-surfaces)). A material shipped as a prebuilt
`.spv` alone is not filtered; the log names it.

The filtered form of your shader is compiled when it is first needed. A
material that enters while the filter is on draws as with the filter off
until that is done, and changes over by itself.

### Distance fade

On a heavy-fog level under extended LOD the engine fades each world moby
into the fog: toward the level's fog colour, or toward black on an
additive or subtractive draw, by a weight that grows with view depth. The
engine applies that fade to the colour `op_material` returns, after it
returns. A material does nothing about fog: `op_color()` and `base`
arrive without the fade, and a material that returns `base` draws exactly
what the engine draws with no material. Terrain, and every draw the engine does
not fade, sees no change.

Moby drop-shadows are drawn on their own path (flat fans, depth test off,
per-pixel occlusion decided in the fragment stage). A material on that
path includes `openpete_psx_decal.glsl` instead; the function and body
are unchanged and the engine picks the include from the draw path. The
occlusion verdict is applied before `op_material` runs. Shadows blend
subtractively, so a brighter tint darkens the ground more.

With `--shadow-quality high` the shadow is a smooth circle instead of the
game's sprite. `base` is then the circle's colour, with alpha 0 outside it, so
a material that tints or scales `base` follows the circle with no change.
Three kinds of material keep the sprite: one that reads it itself, a prebuilt
shader from an SDK older than the setting, until it is built again, and one
that computes its own shape from `op_uv()`. The circle has no texels, so a
texture filter leaves it alone. A mod that replaces the sprite's picture in
VRAM shows with `classic` only.

`mods/channel-gallery` registers one highlight shader once per channel
with a different selector each time, toggled live; it shows what each
selector claims. It loads on all three games from one source; each row's
label and tooltip name what the row lights on the running game, and a
row that lights nothing there is labelled a known gap with the reason.

### Refine callbacks

A selector prunes cheaply; a refine callback decides per instance. It
runs during [extraction](glossary.md#extraction) on the sim thread, not in
tick context (a host-control call from it may change only presentation and
pace rows, [Host controls](host-controls.md)), and returns the instance's uniform
block, or `-1` for "not mine": a moby passes to the next matching
material (see the ordering above), and so does a terrain face (the next
refine keyed to its texture or band, then the highest-priority
declarative material matching the face); with none left it keeps stock
shading:

```c
static int refine(const openpete_mod_material_key_t* key, void* out, uint32_t cap) {
    const Moby* m = (const Moby*)api->guest(key->u.moby.vaddr);
    if (!m || m->m_State != BURNING) return -1;
    float* v = out; v[0] = 1.0f; v[1] = 0.4f; v[2] = 0.0f; v[3] = 1.0f;
    return 16;
}
...
api->material_register_refine(self, &sel, frag, refine);
```

The sample is written against Spyro 1. The typed `Moby` view names the
state byte (offset `0x48`) `m_State` on Spyro 1 and `state` on Spyro 2 and
3 (`mods/channel-gallery` selects the field per game).

Available on the moby channel (keyed per instance) and on terrain (keyed
per texture ID or the untextured band). Registration and
`material_set_selector` refuse, with one log line and -1, a refine that
cannot take effect: one on another channel, one with a decal shader, and
a terrain refine with neither a `texture` key nor `OP_SEL_UNTEXTURED`. A
refine on channel any takes effect on mobys and, when keyed, on terrain.
Scope the selector as tightly as possible first; the callback is the
expensive half.

The callback is asked once per tick per key; the presents between ticks
reuse its answer. The call count is not part of the contract, so the
callback must be a pure function of its key and tick-stable guest state. Instances whose blocks are byte-identical share
one slot and one batch, so cost follows the number of distinct outcomes,
not the number of matches; one distinct block per instance is the
worst case. `channel-gallery` (shipped under `sdk/examples/`) registers
materials from C over every selectable surface.
