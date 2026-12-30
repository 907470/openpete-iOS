# Texture packs

A texture pack is a folder of PNG files, each replacing one of the game's
textures: world and character textures, HUD sprites and the title logo. A
replacement can have any resolution, so a larger image is a high-definition
texture. Replacements change only what is drawn; the game itself runs
unchanged.

Replacements show in the default renderer (`--renderer vk`). The PsyCross
reference renderer (`--renderer psycross`) always draws the original
textures.

## Installing a pack

Copy the pack's PNG files into `assets/textures/<game>/` in your data
directory, where `<game>` is `spyro-1`, `spyro-2` or `spyro-3`:

=== "Windows"

    `<install folder>\assets\textures\<game>\`

=== "Linux"

    `~/.local/share/openpete/assets/textures/<game>/`
    (`$XDG_DATA_HOME/openpete/assets/textures/<game>/` when `XDG_DATA_HOME`
    is set)

Each game reads its own folder only: a file name can stand for a different
texture in another game. Spyro 1 also reads the files directly in
`assets/textures/`, where packs made before the per-game folders were
placed; a file in `assets/textures/spyro-1/` wins over one of the same name
there.

A pack published as a mod installs as a mod instead
([Mods](mods.md)). A pack covers what it covers: a texture without a
replacement draws the original. The folder is read when the renderer
starts, so a pack added while the game runs appears on the next start.

### Which file wins

Lowest first:

1. `assets/textures/<game>/` next to the program (what a release ships).
2. `assets/textures/<game>/` in your data directory.
3. Each enabled mod's `assets/textures/`, later mods in load order over
   earlier ones.

`--texpack-dir DIR`<!-- id: flag:--texpack-dir --> (config key
`texpack_dir`, variable `OPENPETE_TEXPACK_DIR`) replaces the first two
with one folder, read as given on every game; mods still apply on top of
it.

The log line `[texpack] replacement pack active: N entries (block=B
sprite=S symbolic=Y; ...)` reports how many replacements were found, by
name form.

Where two files of different folders cover the same texture, the file of
the later folder above wins, unless one covers a smaller part of the
texture. In one folder, a per-level name (below) wins over a sprite name
at the same place.

## Making a pack

Replacements are matched by file name, and the name is computed from the
original texture, so the way to start is to dump the originals:

1. Set the variable `OPENPETE_TEXPACK_DUMP_DIR`<!-- id: knob:texpack_dump_dir -->
   (default unset: nothing is dumped) to an empty folder, launch, and play
   through the areas to cover. Every texture drawn is written there once,
   under its name, and `index.tsv` in the folder lists each file.
2. Edit or upscale the PNGs at any resolution. Keep each file name. A file
   you changed in the dump folder stays as you left it when you dump into
   the folder again; delete it to get the original back.
3. Copy the edited files into `assets/textures/<game>/`. Leave `index.tsv`
   out; it is not a texture.

The variable can be set in [`openpete.toml`](config-file.md) on any
platform; remove the line when the dump is done:

```toml
[env]
OPENPETE_TEXPACK_DUMP_DIR = "C:/Games/texture-dump"
```

A dumped name identifies the texture by its own pixels and its place in
the block the game loaded it in, not by where the block sits in video
memory. One file therefore replaces a sprite in every level that loads it
unchanged at the same place, such as the HUD sprites Spyro 2 and 3 load
with each level's textures. Where a level holds different pixels there,
or the same art at another place, the dump writes another file: the
Spyro 3 gem counter sits at three places over four levels and takes three
files.

### Packs made by earlier versions

Versions up to v0.5.1 name every texture by the whole block it was loaded
in (a per-level name), so a HUD sprite took one file per level. Those
files keep working: each still replaces its texture in its own level.
Versions up to v0.5.1 do not read the names this version dumps and
replace nothing for them, without a log line; a pack that must also work
on those versions ships both names.

`index.tsv` holds one line per dumped file: the file's name, a tab, and
its per-level name. To move an old per-level file to the new name:

1. Dump one level that uses it into an empty folder with this version.
2. Find the old file's name in the second column of `index.tsv`. For a HUD
   sprite the line may show the same name one pixel narrower and one
   shorter (`193x21` in the old name, `192x20` in the new): this version
   leaves out the column and row of pixels the original console never
   draws.
3. Copy the old PNG under the line's first-column name. Where the size
   differs, crop the PNG's last column and row first, at the PNG's own
   scale (a PNG twice the original size loses two columns and two rows).
4. Delete another level's old copy once a dump of that level lists the
   same new name; until then that copy is what serves its level.

The new name holds a value computed from the original pixels, so it is
taken from a dump, never typed. A file under a new name replaces the
texture only where the original pixels at its place are exactly the
dumped ones.

Two HUD sprites that an earlier dump wrote as one file can be written as
two files now, where the old file's box was the two sprites' boxes plus
the shared column or row the console never draws. On Spyro 3 three files
split this way: at `72x48` in Sunny Villa (into `72x48+24x16` and
`72x64+24x16`), and at `0x174` (into `0x174+48x30` and `0x204+24x12`) and
`224x153` (into `224x153+31x20` and `255x153+1x20`) in Molten Crater. An
old file for one of them still serves the sprites inside its box; a
replacement made from the new dump takes one file per part.

HUD images that reach the bottom edge of their block were neither dumped
nor replaced by earlier versions: on Spyro 2 the three 16-bit `128x120`
tiles at `0x0`, `128x0` and `256x0`, on Spyro 3 the four 16-bit `128x216`
tiles at `0x0`, `128x0`, `256x0` and `384x0`. This version dumps them,
and a file for them replaces them.

A savestate records which textures the game had loaded, so replacements
and the dump apply to a level reached by loading a state. A state saved by
v0.5.1 or earlier does not hold that record: after loading one, the
textures already in video memory draw the originals and are not dumped
until the game loads them again (the next level load).

The name forms, the fog blend and textures for new models are documented
on the Modding site:
[Textures](../../modding/textures.md).
