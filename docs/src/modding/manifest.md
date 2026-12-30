# Manifest

## mod.toml

`id` and `version` are required. Every other key is optional.

``` toml
[mod]
id      = "my-mod"        # the directory or zip name; enabled.txt and --mods use that name
name    = "My Mod"        # shown in the Mods tab; defaults to id
game    = "spyro-1"       # or ["spyro-1", "spyro-3"]; omitted: see below
version = "0.1.0"
api     = 13              # minimum OPENPETE_MOD_API_VERSION; also selects the overlay-address rules and material composition
deps    = ["other-mod"]   # hard dependencies: their entry points run first
requires_games = ["spyro-2"]  # other games' discs the mod needs; see below
optional_games = ["spyro-3"]  # other games' discs the mod reads when present
sim_mutative = false      # see below
state    = "none"         # "none" | "rebuildable": permits rewind with this mod loaded
runahead = "pure"         # "pure" | "host-fx": permits runahead with this mod loaded
```

**`game`.** Which game the mod is for: one id (`"spyro-1"`, `"spyro-2"`,
`"spyro-3"`) or an array of them. `mods/` is shared across the
openpete ports, so a mod that only makes sense under one of them names it
here and the others never see it: a mod naming no game this exe runs is dropped
during discovery, before it is compiled, listed in the Mods tab, or
counted by `enabled.txt`. Ids are matched exactly against the running
game's id, so a misspelling matches nothing and the mod loads nowhere.
Without the key, the `api` pin decides: at `api = 13` or later the mod
targets every game; below 13, or with no `api` key, it targets Spyro 1
only, since every such mod was written against the Spyro 1 SDK. A mod
with `src/` compiles once per game it names, against that game's SDK
(see [Code mods](code.md#one-mod-for-several-games)).

**`requires_games`, `optional_games`.** Other games whose discs the mod
reads with `read_sector` and `game_disc_path` (see
[Code mods](code.md#other-games-discs)). Each is one id or an array of
ids, the same ids as `game`. The running game is implied and need not be
listed. A game is installed when the player's library holds a disc of
it; any release of the game counts, and the disc booted with `--disc`
counts for the running game only.

- `requires_games`: while a listed game is not installed the mod does
  not load. The log names the mod and the game, and the Mods tab lists
  the mod as not loaded with the same reason. The launcher's game page shows
  no message; adding that game's disc there meets the requirement for the next
  game started. A mod that depends on a refused mod is
  disabled as for a failed dependency. An id that names no game this
  build knows is warned about and, in `requires_games`, refuses the mod.
- `optional_games`: the mod loads either way. While a listed game is not
  installed, `read_sector` returns -1 and `game_disc_path` NULL for it;
  `game_installed` tells the mod which case it is in, so it can drop the
  feature that game supplies.

A game in both lists is required. A disc call naming a game in neither
list is refused (see [Code mods](code.md#other-games-discs)).

**`api`.** The lowest engine API version the mod needs (see
[Publishing](publishing.md#pin-the-api-as-a-minimum)). The pin also
selects the [overlay](glossary.md#overlay)-address behaviour and material composition, and the
boundary for both is api 13, the version that adds `override_ovl` and
composition:

| pin | `override_addr` inside the overlay window, `override_name` on a raw `func_XXXXXXXX` name found in more than one overlay | `game` key absent | `[[material]]` rows and `material_register` |
|---|---|---|---|
| 13 or later | refused on every game: the call returns -1 and logs every overlay the address or name occurs in, with that overlay's names for it | every game | compose with the materials ranked below them, on every channel, terrain included; `exclusive = true` makes a row terminal |
| below 13, or no `api` key | Spyro 1: binds in every overlay with a function at that address, and logs a deprecation once per mod; Spyro 2 and 3: refused | Spyro 1 only | terminal: shade alone over the materials ranked below them; `exclusive` is ignored |

Raising a pin to the boundary for any other api entry therefore turns
the mod's window `override_addr` and ambiguous raw `override_name` calls
into refusals and makes its materials compose with the materials ranked
below them ([Shaders](shaders.md#compose-materials)); `exclusive = true`
on a row keeps that row's output as below the boundary. A game-less
manifest below the boundary loads on Spyro 1 only. Bind an overlay function with `override_ovl` or the
`OP_OVLID_<name>` wrappers (see the game's
[functions page](reference/spyro-1/functions.md)).

**Per-game support of the other keys.** `[[binding]]`, `[[config]]`,
`deps`, `requires_games`, `optional_games`, `sim_mutative`, `state`, `runahead` and `assets/` work on every
game. `assets/<game>/` (for example `assets/spyro-2/`), when present, is
used in place of `assets/` on that game. `[[material]]` rows take their
own `game` key; every game serves every render channel
([Shaders](shaders.md#declare-a-material-in-the-manifest)). `[[level]]`
rows load on Spyro 1 only; on Spyro 2 and 3 they are refused with one
log line and the rest of the mod loads ([Custom levels](levels.md)).

**`deps`.** Dependencies are topologically sorted ahead of enabled-list
order, so a library's entry point runs before its clients' regardless of
where each sits in `enabled.txt`. A cycle or a missing dependency is
logged and disables the dependent.

**`sim_mutative`.** Whether the mod writes guest RAM. The engine records
the mutative mods loaded at each save (per save, in the card's
`.modsave` file) and logs
a line when a save is loaded under a different set; progress is never
blocked, and `--adopt-saves` re-tags. Per-save data a mod keeps belongs
in [save records](save-records.md), not in the save's spare bytes. A mod with no `src/` and no
`[[level]]` is derived non-mutative. A mod with `src/` is assumed mutative
unless it sets `sim_mutative = false`. On Spyro 1 a mod with level data files
(`assets/wad/level<ID>.data.bin` or `.ovl.bin`) is mutative whatever it declares,
since the game reads them; the load logs a line when the manifest says otherwise. A savestate records the mutative
mods and the order they entered and hooked functions in: the `enabled.txt`
order at launch, each mod enabled from the Mods tab or hot-reloaded during
the session, and each override registered after the mod's entry point
returned. It loads only under the same mods, versions and order: the log
says `MODSET MISMATCH (mods)` or `MODSET MISMATCH (order)` and prints both
tags, such as `v2:a@1.0+b@2.0#5f1c09a2e43b7d80` (the mods, then a hash of
the order). `~` and 16 more digits stand behind the order when a mutative mod
runs with files its [`[prepare]`](#prepare) step made; a state saved with other
files, or while a level data file of the mod's folder stood in place of a made
one, is refused with `MODSET MISMATCH (generated files differ)`. A savestate written before the order was recorded carries a
tag without the `v2:` prefix and loads under the same mods in any order. A
savestate that does not name a mod which is mutative for its level data files
alone still loads with the mod on, since v0.5.1 and older versions did not
record such a mod; a log line names it. One made with the mod is refused
without it. Asset replacements other than level data, shaders, `draw_text`,
`ui_status`, and `notify` never write guest RAM. The obsolete key
`sim_neutral` has the opposite sense; it is still read when `sim_mutative`
is absent, and the load logs a warning naming the `sim_mutative` line to
write instead.

**`state`, `runahead`.** Both default to undeclared. An enabled code mod
with `runahead` undeclared holds runahead off while it is enabled, the
player's setting unchanged; with `state` undeclared it
refuses rewind and timeline jumps, with a one-shot warning. `runahead =
"host-fx"` declares [tick](glossary.md#tick)-hook side effects outside guest RAM (sounds,
files), which the engine suppresses during speculative ticks. `state =
"rebuildable"` declares that every host-side value derived from guest
history can be re-derived from guest RAM after a jump.

### `[[binding]]`

``` toml
[[binding]]
name    = "warp"          # read with api->binding_down(self, "warp")
key     = "F6"            # default source(s), keymap spelling
purpose = "warp home"     # shown to the player
```

`key` takes the keymap's spelling: a keyboard name, a gamepad source
(`pad:north`, `pad:-lefty`), a mouse button (`mouse:right`), or a
comma-separated list (`"F6,pad:north"`). Wheel
notches and mouse motion are not bindable (the read is a level); a key
that fails to parse is logged at load and reads 0. Conflicts across the
enabled set are reported at load. Players rebind under `[keys.mod.<id>]`
in `openpete.toml` with the same spellings, or `none`. The read is inert
while the [dev overlay](glossary.md#dev-overlay) owns the keyboard, like every host action.

### `[[config]]`

Rows declare the mod's settings. The engine renders them in the M
overlay's Mods tab as checkboxes, sliders, inputs, and combo boxes,
grouped and tooltipped. Apply writes the edit into `config.toml` with
comments preserved and reloads the mod at the next tick boundary, so the
entry point re-reads the values through `api->config_*`. A mod shipped as
a prebuilt object without `src/` is reloaded the same way.

``` toml
[[config]]
key     = "gems.sfx"      # config.toml path this row edits
type    = "bool"          # bool | int | float | string
default = true            # shown when config.toml has no value
label   = "S3 collect chime"
group   = "Gems"          # section header within the mod's block
help    = "tooltip text"

[[config]]
key     = "spawn.scale"
type    = "float"
default = 1.0
min     = 0.25            # min < max renders a slider; omit for an input box
max     = 4.0

[[config]]
key     = "render.mode"
type    = "string"
default = "fast"
items   = ["fast", "fancy"]   # string + items renders a combo

[[config]]
key     = "service.token"
type    = "string"
default = ""
secret  = true            # a bug report names the key and never its value
```

A bug report ships each enabled mod's `config.toml` as the declared rows'
effective values. A row with `secret = true` and every key `config.toml`
holds that no row declares are listed by key only.

A mod whose UI is settings plus `api->ui_status` lines needs no widget
code. Custom panels use `openpete_mod_ui.h`, which is versioned
separately and carries no stability promise.

### `[[level]]` and `[[material]]`

See [Custom levels](levels.md) and
[Shaders](shaders.md#declare-a-material-in-the-manifest).

### `[[filter]]` and `[texture_filter]`

The texture filters a mod brings and the kinds of surface that take them:
[Texture filters](texture-filters.md#the-manifest).

### `[prepare]`

A mod whose sources export `openpete_mod_prepare` (`openpete_mod_prepare.h`)
turns the player's disc into files once, when the game starts or the mod is
switched on, and reads
them through [`api->prepared_dir`](reference/api.md#api-prepared_dir) at
entry. The block names what that step reads; a call for anything it does
not name is refused and fails the step. The files are made again when one
of the named inputs changes. In a running game the step works beside it: a mod
that is switched on enters when its files are there, and a `config` key changed
in the Mods tab is saved and takes effect when the files for its new value are.
Until then, and when the step fails, the running mod keeps its settings and its
files; a notice on the screen says when a setting was not saved. A block without the export, the export
without the block, a key that is not in the example below, or a block in a
manifest whose `api` is below 14 disables the mod.

``` toml
[prepare]
version  = 1                           # raise it to make the files again; default 1
files    = ["src/**", "data/tune.wav"] # files of the mod; default: every file under src/
config   = ["gems.style"]              # config.toml keys; default none
discs    = ["spyro-1", "spyro-3"]      # default: the running game's
required = true                        # false: the mod also enters when the step failed
verify   = false                       # true: check the files' contents at every start
```

A name in `discs` is the running game or stands in `requires_games` or
`optional_games`. The list replaces the default, so a step that also reads the
running game's disc names that game too. Only `.c` files directly in `src/` are
compiled.

`files` replaces the default too: with `files = ["data/*.png"]` an edit to a
source no longer makes the files again. Keep `"src/**"` in the list; the log
warns when a compiled source matches no pattern. `*` and `?` stand for part of
one name, `**` for any number of folders.

No pattern matches a name that starts with a dot or ends in `~`, which editors
use for files of their own (a name that ends in `.c` is matched all the same),
or a file more than 16 folders deep. `api->file_read` refuses such a path, and a
pattern that spells one fails the step. `files = ["**"]` takes in `config.toml` and
`mod.toml`, so that a change of any setting makes the files again.

A mod whose step failed stays off for the session, with every mod that
depends on it, and its row in the Mods tab says why. When the step runs next
depends on how it ended:

| The step | It runs again |
| --- | --- |
| returned `OPENPETE_MOD_PREPARE_FAILED`, or made a call the manifest does not allow | once an input or the openpete version changes |
| returned `OPENPETE_MOD_PREPARE_RETRY`, or could not read or write a file | at the next start, or when the mod is switched on |
| was skipped by the player, or the game was closed or Windows shut down while it ran | at the next start, or when the mod is switched on |
| ended the game: it crashed, or the game was ended by force while it ran | once an input or the openpete version changes |

A mod that stays off can also be switched on in the Mods tab, which runs the
step again whatever the reason was.

With `required = false` the mod enters without files whatever kept the step
from making them, and `prepared_dir` returns NULL. Its row in the Mods tab says
why. Switching it off and on there runs the step again. A setting whose step
fails is not saved while the mod has its files. A mod that runs without files takes every setting.

What the step writes under `assets/` and `shaders/` is found as if it lay in the
mod's folder: textures, sounds, tracks, level data, the shaders of
`shader_register`, `[[material]]` and `[[filter]]`, and what those include.
`[[level]]` files are not. A file of the same path in the mod's folder is used in
place of a made one, for an asset in `assets/<game>/` first and then in
`assets/`, and the load logs a line that names both. With the block, both
of those directories are searched; without it, `assets/` is searched only when there is no
`assets/<game>/`. A file under any other path the mod opens itself, below
`prepared_dir`.

The step has 2 seconds to return once `api->cancelled` says 1, which happens
when the player skips it or quits. It returns `OPENPETE_MOD_PREPARE_RETRY` then;
the engine ignores the value. A step that takes longer is given up: its
next call does not return.

## config.toml

Optional, beside `mod.toml`. The engine parses it once, immediately before
the entry point runs. Keys are dotted paths: `"gems.models"` is key
`models` in table `[gems]`; a bare `"verbose"` is a root key.

``` toml
[gems]
models = true
sfx    = true

[chests]
collision = true
```

``` c
int     on    = api->config_bool (self, "gems.models", 1);
int64_t count = api->config_int  (self, "spawn.count", 4);
double  scale = api->config_float(self, "spawn.scale", 1.0);
char who[64];   api->config_str  (self, "greet.name", "world", who, sizeof who);
```

A missing file, a missing key, or a type mismatch returns the default
passed in. A parse error is logged and every getter returns its default;
the mod stays enabled. Bools read as 0/1 through `config_int` and
`config_float`; ints read through `config_float`; floats truncate through
`config_int`; strings never coerce.

Read the config in the entry point. An edit to `config.toml` in a text editor
takes effect on the next launch, or while the game runs under
[`--mod-hot-reload`](testing-and-iteration.md#hot-reload); Apply in the Mods
tab reloads the mod.

## enabled.txt and --mods

See [Enabling mods](getting-started.md#enabling-mods).
