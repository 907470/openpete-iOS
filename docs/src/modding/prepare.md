# Prepare step

A mod that needs models, sounds or textures from a game disc ships the code
that converts them, never the result
([Publishing](publishing.md#ship-no-game-bytes)). The prepare step is the
place for that code: a function of the mod that reads the player's disc and
writes files. openpete calls it when the mod has no files for its present
inputs, keeps what it wrote, and calls `openpete_mod_entry` when the files are
complete.

The mod therefore needs no converter thread, no cache folder, no test whether
its files are current, and no hash of the disc. It needs `api = 14`.

## A whole example

This mod copies `SYSTEM.CNF`, a small text on each game's disc, into a file of
its own and logs the first line when it starts. It works on all three games.

`mods/boot-note/mod.toml`:

``` toml
[mod]
id       = "boot-note"
name     = "Boot Note"
version  = "0.1.0"
api      = 14
state    = "none"
runahead = "host-fx"
sim_mutative = false

[prepare]
```

An empty `[prepare]` block is enough. The step may then read every file under
the mod's `src/` and the running game's disc.

`mods/boot-note/src/prepare.c`, the step:

``` c
#include <openpete_mod_prepare.h>
#include <stdlib.h>
#include <string.h>

static uint32_t le32(const uint8_t* p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Read `size` bytes of a file that starts at sector `lba`. Each raw sector
 * holds 2048 of them, behind 24 bytes of header. */
static int read_data(const openpete_mod_prepare_api_t* api, openpete_mod_t* self,
                     uint32_t lba, uint8_t* out, uint32_t size) {
    uint8_t raw[2352];
    for (uint32_t at = 0; at < size; at += 2048, lba++) {
        if (api->cancelled(self)) return -1;
        if (api->read_sector(self, api->game_id(self), lba, raw) != 0) return -1;
        memcpy(out + at, raw + 24, size - at < 2048 ? size - at : 2048);
        api->progress(self, at, size, "reading the disc");
    }
    return 0;
}

/* Find a file in the disc's top folder, whose place sector 16 holds.
 * Returns 1 when it is there, 0 when not, -1 when a read failed. */
static int find_file(const openpete_mod_prepare_api_t* api, openpete_mod_t* self,
                     const char* name, uint32_t* lba, uint32_t* size) {
    uint8_t sec[2048];
    if (read_data(api, self, 16, sec, sizeof sec) != 0) return -1;
    const uint32_t dir = le32(sec + 156 + 2), sectors = le32(sec + 156 + 10) / 2048;
    for (uint32_t s = 0; s < sectors; s++) {
        if (read_data(api, self, dir + s, sec, sizeof sec) != 0) return -1;
        for (uint32_t at = 0; at + 33 < sizeof sec && sec[at]; at += sec[at]) {
            const uint8_t* e = sec + at;                 /* one directory entry */
            if (e[32] != strlen(name) || memcmp(e + 33, name, e[32]) != 0) continue;
            *lba = le32(e + 2);
            *size = le32(e + 10);
            return 1;
        }
    }
    return 0;
}

int openpete_mod_prepare(const openpete_mod_prepare_api_t* api, openpete_mod_t* self) {
    uint32_t lba, size;
    const int found = find_file(api, self, "SYSTEM.CNF;1", &lba, &size);
    if (found < 0) return OPENPETE_MOD_PREPARE_RETRY;
    if (!found) {
        api->fail(self, "this disc has no SYSTEM.CNF");
        return OPENPETE_MOD_PREPARE_FAILED;
    }
    uint8_t* text = malloc(size);
    if (!text) return OPENPETE_MOD_PREPARE_RETRY;
    int rc = read_data(api, self, lba, text, size);
    if (rc == 0) rc = api->output_write(self, "boot.txt", text, size);
    free(text);
    return rc == 0 ? OPENPETE_MOD_PREPARE_DONE : OPENPETE_MOD_PREPARE_RETRY;
}
```

`mods/boot-note/src/main.c`, which uses the file:

``` c
#include <openpete_mod_api.h>
#include <stdio.h>

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    char path[1024], line[128];
    snprintf(path, sizeof path, "%s/boot.txt", api->prepared_dir(self));
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    if (fgets(line, sizeof line, f)) api->log(self, OP_MOD_LOG_INFO, "the disc boots %s", line);
    fclose(f);
    return 0;
}
```

Every `.c` file directly in `src/` is compiled into the mod's one object, so
the two functions can stand in one source or in two. The first start runs the
step, and the log has these lines among others:

```
mod:boot-note: prepare: run started (key 5e87b44c65be8f08)
mods: boot-note: prepared files: .../cache/prepared/boot-note/spyro-1/5e87b44c65be8f08-1/files
mod:boot-note: the disc boots BOOT = cdrom:\SCUS_942.28;1
```

Later starts have the last two alone: the files are there.

## What the step can call

`openpete_mod_prepare` receives a table of its own. The header
`sdk/openpete_mod_prepare.h` declares it, with the full contract of each entry.

| Call | Use |
|---|---|
| `read_sector`, `read_sectors` | raw sectors of 2352 bytes of a disc in `discs`: one, or several in a row |
| `file_read` | a file of the mod that `files` matches; with a NULL buffer it returns the length |
| `config_bool`, `config_int`, `config_float`, `config_str` | a setting named in `config` |
| `game_id`, `game_installed` | the running game; whether the player has a game in `discs` |
| `disc_info` | the number of sectors and the SHA-256 of a disc image, without reading the image |
| `output_write` | write one whole file of the result |
| `progress`, `cancelled`, `fail` | report how far the step is; ask whether to stop; give the reason of a failure |
| `log`, `mod_dir` | a line in the log; the mod's folder, to load a library from |

An entry that `openpete_mod_api_t` has too has the same name and type in both
tables, so `api->read_sector(self, game, lba, buf)` is written the same with
either. The two table types differ, so a helper that the step and the entry
share cannot take the table; it can take the one function it calls, such as
`read_sectors`, as a pointer. Hooks,
drawing and [guest RAM](glossary.md#guest-ram) are not in the prepare table;
the [API reference](reference/api.md) says at each entry whether a step has it.

Read sectors that follow one another with one `read_sectors` call.

Every call may be made from threads that the step starts. Join them before the
step returns.

The step runs in a copy of the mod's object that is loaded for it alone. A
global variable it sets is not set in `openpete_mod_entry`: files are the only
way to pass something on.

### Write files

`output_write(self, "models/gem.bin", data, size)` writes the file in one call
and creates the folders in its path. A second write to a path replaces the
first. Refused are an absolute path, a backslash, `..`, a name that Windows
does not allow, and a name that differs from another output's in case alone.

### Read other discs

`discs` names the games whose discs the step reads. A game other than the
running one also stands in `requires_games` or `optional_games`
([Manifest](manifest.md#prepare)). This Spyro 1 mod reads Spyro 3's disc alone:

``` toml
[mod]
# ...
game = "spyro-1"
requires_games = ["spyro-3"]

[prepare]
discs = ["spyro-3"]
```

The list replaces the default: a step that reads the running game's disc too
writes `discs = ["spyro-1", "spyro-3"]`.

| The other game stands in | When the player does not have it |
|---|---|
| `requires_games` | the mod does not load, and the step does not run |
| `optional_games` | the step runs; `game_installed` returns 0 and a read returns -1, and neither fails the step |

Use `requires_games` when the mod is nothing without that disc. When the player
adds the disc of a game in `optional_games`, the files are made again.

The player's disc can be any release of a game. A step that is written for one
release tests what it finds and calls `fail` for another. When it accepts one
exact image alone, it compares the hash that `disc_info` reports.

## Use the files

`api->prepared_dir(self)` returns the folder with the files, without a slash at
the end. It is the same from the entry until the mod is reloaded. The path is
UTF-8, and `fopen` takes it as it is, on Windows too. The mod reads the files
and changes none.

Files under `assets/` and `shaders/` are found as if they lay in the mod's own
folder:

| Path given to `output_write` | Used as |
|---|---|
| `assets/textures/<name>.png` | a [texture](textures.md) |
| `assets/sfx/<name>.wav` | a [sound replacement](sounds.md) |
| `assets/sfx/own/<name>.wav` | the sound that `api->sfx_play(self, "<name>", gain)` plays |
| `assets/music/track_NN.wav` | a [music track](music.md) |
| `shaders/<name>.frag` | the [shader](shaders.md) that `api->shader_register(self, "shaders/<name>.frag")`, a `[[material]]` row or a `[[filter]]` row names |

A file at the same path in the mod's folder is used in place of the made one,
and the log names both. The files of a `[[level]]` row are read from the mod's
folder alone.

Files that the player edits do not belong in the result, which is replaced as a
whole. They stay in `api->data_dir(self)`, which is the folder `data` of the
mod: the step reads the same file as `file_read(self, "data/<name>", ...)` when
`files` names it. A made file that the player deletes is made again, so give the
player a setting to go without it.

## When the files are made again

openpete computes a key from the step's inputs and runs the step when it has no
files for that key. The key holds:

- the mod's id and the running game: a mod for several games runs its step once
  for each game, also when the files are the same, and a path such as
  `assets/sfx/<name>.wav` needs no folder for the game;
- `version` in `[prepare]`;
- the path and content of each file that `files` matches, by default every file
  under `src/`;
- the value of each setting in `config`, or that `config.toml` does not set it;
- the SHA-256 of the image of each disc in `discs`, or that the player does not
  have the game.

The `version` in `[mod]`, the compiler and openpete's version are not in the
key, so an update of openpete does not make the files again. For a mod without
`src/`, the content of its prebuilt object is in the key.

A call that asks for a file, a setting or a game that `[prepare]` does not name
is refused and fails the step, and the log names the key of the manifest to
extend. A file that the step opens with `fopen` is not in the key: when it
changes, the old files stay. Read data with `file_read`.

`files` can name a file that may be missing, such as one the player can add:

``` toml
[prepare]
files = ["src/**", "data/collect.wav"]
```

``` c
int64_t len = api->file_read(self, "data/collect.wav", NULL, 0);
if (len == OPENPETE_MOD_PREPARE_ABSENT) {
    /* no such file, which is no failure */
}
```

The list replaces the default, so it names `"src/**"` too. The files are made
again when the file appears, changes or goes.

Raise `version` in `[prepare]` when the files have to be made again although
none of the other inputs changed.

openpete takes the hash of a disc from its library. An image without a recorded
hash, such as one given with `--disc` that is not in the library, is read once in
full, which takes a few seconds at the first start; the progress screen then shows
**Checking the disc for** and the mod's name. Later starts do not read it.

### Where the files are

The files stand outside the mod's folder, in
`cache/prepared/<mod id>/<game>/`; `openpete --config-report` prints the path
up to `prepared` ([File locations](../user/help/file-locations.md)). The player
may delete `cache/` at any time while no game runs, and the step then runs
again. An update of the mod does not touch them, and a bug report does not
contain them. openpete keeps the results of the three keys used last for each
mod and game, so a setting that the player sets back needs no new run.

## Settings that take part

Name each setting that changes the files in `config`:

``` toml
[prepare]
config = ["gems.style"]

[[config]]
key     = "gems.style"
type    = "string"
default = "classic"
items   = ["classic", "new"]
```

``` c
char style[16];
api->config_str(self, "gems.style", "classic", style, sizeof style);
```

When the player changes such a setting in the Mods tab, the step runs beside
the game, and the mod goes on with its old files and its old setting. When the
new files are there, the setting is saved and the mod is reloaded with both.
When the step fails, the setting is not saved, and a notice on the screen says
so.

A setting that is not in `config` is saved at once and reloads the mod with the
files it has. List only what the step itself reads. A mod whose step makes every
variant and whose entry picks one lists nothing, and a change of the setting then
needs no run.

## Progress and cancel

`progress(self, done, total, label)` sets the bar that the player sees. `done`
and `total` are in any unit; with a total of 0 the bar shows no end. `label` is
a short text such as `"reading the models"`, or NULL.

Before the game starts, the progress screen shows **Preparing**, the mod's name
and the label. In a running game the bar is at the right end of the mod's row in
the Mods tab, with the label in its tooltip, and the settings menu has the row **MOD FILES**. The player can stop the step in each of
these places.

`cancelled` then returns 1, and the step has 2 seconds to return. Ask at least
once a second, on every thread:

``` c
if (api->cancelled(self)) return OPENPETE_MOD_PREPARE_RETRY;
```

openpete deletes what a cancelled step wrote and ignores its return value. A
step that does not return in time is given up: its next call other than
`cancelled` never returns, and the game goes on beside its thread. Steps of
different mods run one at a time, so no other step runs until that thread ends.

To try it, start the game with the mod switched off, switch it on in the Mods tab
and press **Cancel** there. A step that is over too soon gets a wait in a copy of the
mod.

## When the step fails

| The step returns | Meaning | It runs again |
|---|---|---|
| `OPENPETE_MOD_PREPARE_DONE` | every file is written | when an input changes |
| `OPENPETE_MOD_PREPARE_FAILED` | it cannot be done with these inputs, such as a disc of another release | when an input or openpete's version changes |
| `OPENPETE_MOD_PREPARE_RETRY` | it could not be done now, such as for lack of memory | at the next start |

**Rebuild** in the Mods tab, or switching the mod on there, runs a failed step
again at any time.

Give the reason before you return, in words for the player:

``` c
api->fail(self, "this mod needs the American release of Spyro 3");
return OPENPETE_MOD_PREPARE_FAILED;
```

The mod's row in the Mods tab shows the text. The first `fail` of a run counts.

A call that fails makes the run fail, whatever the step returns: a refused one,
a read past the end of the disc, a write that the disk does not take. The player
then sees the reason of that call in place of the text given to `fail`. The log
has a line for the first failed call of each entry and one with the number of
its failures.

A step that crashes or calls `exit` ends the game. At the next start the mod is
off and its row says why. The step runs again when an input changes or the
player switches the mod on.

### A mod that can do without the files

A mod whose step failed does not run, and neither does a mod that depends on it.
With `required = false` the mod runs all the same, and `prepared_dir` returns
NULL:

``` toml
[prepare]
required = false
```

``` c
const char* dir = api->prepared_dir(self);
if (!dir) {
    api->log(self, OP_MOD_LOG_WARN, "no models: the gems look as in the game");
    return 0;
}
```

While the mod runs without files, a setting in `config` is saved even when the
step fails.

### Damaged files

openpete tests at each start that every file of the result is there with its
full size. With `verify = true` it also compares the content with the hash it
stored, which reads every file once; a file that differs brings a new run.

## Work on a step

Edit a source and start the game: the source is an input, so the step runs. With
[`--mod-hot-reload`](testing-and-iteration.md#hot-reload) the step runs beside
the game after an edit, and the mod is reloaded with the new files.

**Open folder** at the mod in the Mods tab shows the files, and the log has
their path at every start.

To try another texture, sound or shader without a run, put it in the mod's own
folder under the same path, and delete it afterwards. A file that the mod opens
through `prepared_dir` has no such override.

**Rebuild** runs the step again with no input changed. So does
`OPENPETE_MODS_PREPARE_REBUILD`, a list of mod ids with commas between them, for
the start it is set for. This runs a step without a window:

=== "Linux"

    ```
    OPENPETE_MODS_PREPARE_REBUILD=boot-note openpete --headless \
      --game spyro-1 --mods boot-note --frame-limit 12
    ```

=== "Windows"

    ```
    $env:OPENPETE_MODS_PREPARE_REBUILD = 'boot-note'
    openpete.exe --headless `
      --game spyro-1 --mods boot-note --frame-limit 12
    Remove-Item Env:OPENPETE_MODS_PREPARE_REBUILD
    ```

### Keep the files while you edit the rest

With the default `files`, an edit to any source of the mod makes the files
again. For a slow step, name the files it is built from:

``` toml
[prepare]
files = ["src/prepare.c", "src/convert.h"]
```

A file that the step uses and the list leaves out no longer makes the files
again when it changes. The log warns at each start and names the compiled
sources that no pattern matches. Before you publish, put `"src/**"` back, or
raise `version` with each change to the step.

### `modtest.py prepare`

openpete's source tree has a command that runs a step without a window, apart
from the player's files, and says what came of it. Run it at the top of a built
tree:

```
$ tools/modtest.py prepare mods/boot-note
[modtest] boot-note: made 1 file(s), 68 bytes, for spyro-1 in 0.04 s
  The step may read, by [prepare] in mod.toml:
    files:    src/**
    settings: none
    discs:    spyro-1
  Files, deleted when this command ends (--store DIR keeps them):
            68  boot.txt
```

| Option | Effect |
|---|---|
| `--game spyro-3` | runs it for another game; the default is `spyro-1` |
| `--store DIR` | keeps the files in DIR and uses them again the next time |
| `--rebuild` | makes the files again although DIR has them |
| `--twice` | makes them twice and names each file that came out different |
| `--manifest FILE` | writes the path, size and SHA-256 of each file to FILE, to compare two computers |
| `-v` | also prints the game's whole log |

The exit status is 0 when the files are there and, with `--twice`, came out the
same both times.

Use `--twice` before you publish. A time stamp, memory that was never set, or
the order in which threads end can make the output differ from run to run. The
same inputs then give two players different files, and a
[savestate](glossary.md#savestate-rewind-runahead) of a mod that
[writes guest RAM](manifest.md#modtoml) loads only with files that are the same.

## Move an existing converter over

1. Set `api = 14` and add `[prepare]`. Name the discs in `discs` and the
   settings that shape the files in `config`.
2. Move the conversion into `openpete_mod_prepare`. Read the disc with
   `read_sectors` and the mod's own files with `file_read`, and write with
   `output_write`.
3. Delete the thread that ran the converter. Threads that share the work inside
   the step can stay.
4. Delete the cache folder, its key, the test for complete files and the
   renaming of a temporary folder. The entry never sees an incomplete result.
5. Delete the hash of the disc image. The key has it, and `disc_info` reports
   it.
6. Report with `progress` and `fail` in place of `notify` and `ui_status`, and
   return when `cancelled` says 1.
7. Read from `prepared_dir` in `openpete_mod_entry`, and delete the code for
   files that are not ready yet, such as a hook that waits for them. Without
   `required = false` the path is never NULL there. Load from a file what the converter left in
   global variables.
8. Write textures, sounds and shaders under `assets/` and `shaders/`, and delete
   the code that copied them into the mod's folder.
9. Remove the files an older version of the mod left, as below.
10. Run the step for each game the mod supports, cancel it once in the middle,
    and change each setting in `config` once.

### Files of an older version

Files that an older version wrote into the mod's `assets/` or `shaders/` are
used in place of the made ones. The log names each for which the step made a
file of the same path; one that the step no longer makes is used without a line.
The step can delete them: the first start with the new version runs it, before
openpete looks for the mod's assets.

``` c
char old[1024];
snprintf(old, sizeof old, "%s/assets/sfx/own/gem.wav", api->mod_dir(self));
remove(old);
```

A player can have put a file of the same name there. Delete a file only when it
is known to be the older version's: its content equals the file the step made, or
a file that only the older version wrote, such as its cache folder, is still in the
mod's folder. Do not delete a file that `files` matches: its removal changes
the key during the run, and the step starts over.

Files under `data/` stand in for nothing, but they take space and are copied
into bug reports. `openpete_mod_entry` can delete them by name through
`data_dir`.

For a mod installed as a `.zip`, a new zip replaces the whole folder except
`data/` and the player's `config.toml`, so only files under `data/` are left.
