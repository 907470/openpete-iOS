# Troubleshooting

Most problems leave a line in `openpete.log`, in the `logs` folder
([File locations](file-locations.md)). Read the last lines before the
problem first.

## By symptom

### Windows shows "Windows protected your PC"

The download is not signed, so SmartScreen warns. Click **More info**, then
**Run anyway**. To check the download first, compare it with the published
`.sha256` checksum.

### First run fails on Windows with a path error

The [first run](glossary.md#first-run-compile) builds the game code inside the install folder, and a deep
folder can exceed the Windows path-length limit. The message reads
"cannot create the module build directory"
([OP-E-MODULE-DIR](#op-e-module-dir)). Move the install to a short
path, such as `C:\Games\OpenPete`.

### The AppImage exits with a FUSE error

The distribution does not install libfuse. Install it, or run the image
without it:

```
./OpenPete-*.AppImage --appimage-extract-and-run
```

### OpenPete finds no graphics device

The message is [OP-E-VULKAN](#op-e-vulkan). The log lists every Vulkan
device found at start; an empty list means the driver offers none.

- Install the current driver from the graphics card's maker. A system with
  only a software renderer runs, without the
  [retained terrain cache](../graphics/performance.md#engine-settings).
- On a Windows laptop with AMD integrated graphics and an NVIDIA card, an
  outdated AMD driver layer can hide every device. OpenPete switches that
  layer off by setting `DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1=1` for
  itself, and chooses the graphics card on its own. A value of the
  variable set in the system environment, or in `[env]` of `openpete.toml`,
  is used instead; `0` keeps the layer on.
- With several devices, `--gpu` picks one by index or name
  ([Display](../graphics/display.md#graphics-device)).

### The tar.xz reports "no compiler for the first-boot module build"

A `.tar.xz` without a bundled compiler uses the system `cc`. Install one
(`sudo apt install gcc` or your distribution's equivalent), or name one in
the variable `OPENPETE_CC` ([OP-E-NO-COMPILER](#op-e-no-compiler)).

### A setting in `openpete.toml` has no effect

An unknown key, a value of the wrong type or a value outside a key's list
prints a warning at launch and the setting keeps its default. The warning
names the file, the section and the key, and suggests the nearest key name
for a typo. Correct the line, or launch with
{{ flag("flag:--no-config") }}<!-- id: flag:--no-config --> to confirm the file is the
cause ([Config file](../customizing/config-file.md)).

### Escape does not open the settings menu, or quits the game

{{ key("key:host.menu") }}<!-- id: key:host.menu --> opens the
[settings menu](glossary.md#settings-menu) and no key quits
<!-- id: key:host.quit -->, unless a config file rebinds `menu` or `quit`.
{{ flag("flag:--keys-report") }}<!-- id: flag:--keys-report --> shows where each binding
came from ([Key bindings](../customizing/key-bindings.md)).

### Settings chosen in the menu are lost on the next start

- A flag or environment variable given at launch wins over saved settings.
  The [dev overlay](glossary.md#dev-overlay) marks such a row **pinned**.
- In the portable layout the menus save into the `openpete.toml` next to the
  program. If the per-user `openpete.toml` also has a `[saved]` block, that
  block wins, and the log warns about it at startup. Delete the block from
  the per-user file.
- On Windows, extracting a new release over the install folder replaces the
  `openpete.toml` holding the saved settings.

`--config-report` shows which file is the save target and which layer won
each setting.

### Memory card saves or savestates are missing

Switching between the portable and per-user layouts changes where the
`cards` and `states` folders are read; nothing is copied. When a portable
install has no `cards` or `states` folder yet and the per-user one holds
files, the log names the per-user location. Copy the files across, or
switch back
([File locations](file-locations.md)).

### A controller is not recognised, or its buttons are in the wrong places

Add a mapping line for it ([Controllers](../customizing/controllers.md)).
`openpete.log` names, for each connected controller, the mapping used and
its source. Under Steam, Steam's own mappings outrank every file.

### Keys or the mouse do nothing

- {{ flag("flag:--input-lock") }}<!-- id: flag:--input-lock --> ignores every keyboard,
  mouse and controller; `--mouse 0`<!-- id: flag:--mouse --> ignores the
  mouse. Check `--config-report` for either.
- A key your file binds to another action no longer does its default job.
  `--keys-report` lists every binding.

### There is no sound

Check, in `--config-report`, for `mute`, and for `sfx` or `music` set to
`0` ([Audio](../customizing/audio.md)). The game is silent while paused
(++f7++). The game's own sliders are stored in its save.

### A texture pack does not show

- Replacements draw only in the default renderer; `--renderer psycross`
  shows the originals.
- The folder is read when the game starts: restart after adding files.
- Each game reads `assets/textures/<game>/`; only Spyro 1 also reads the
  files directly in `assets/textures/`.
- The log line `[texpack] replacement pack active` counts the files found;
  if it is absent, the files are in another folder than the one in use
  ([Texture packs](../customizing/texture-packs.md)).

### Replacement music does not play

A WAV in an unsupported format is skipped with a warning in the log, and
the track plays from the disc. The file must be 16-bit PCM, mono or stereo,
at one of the listed rates
([Music and sound packs](../customizing/music-and-sound-packs.md)).

### A mod does not load

- A mod not listed in `mods/enabled.txt` does not load at startup when that
  file exists.
- A [code mod](glossary.md#code-mod) that failed to compile is switched off; its compiler output is
  in `mods/<id>/.build/<game>/compile.log`.
- A package without the mod SDK compiles no code mods; the log line starts
  with "no mod SDK for".

See [Mods](../customizing/mods.md).

### Loading a save warns about mods

The save was made with a different set of mods; the game loads it as usual. See
[Saves](../playing/saves.md#mods-and-memory-cards).

### The library warns about an unsupported disc, or the game crashes soon after starting

The disc is not the build OpenPete runs. See
[Unsupported discs](../getting-started/dumping-your-disc.md#unsupported-discs).

### The game hangs and exits

See [Reporting a bug](reporting-a-bug.md): send the `-hang` bug report zip
it wrote, or else `openpete.log` and the `hang-trace.bin` written beside it
in the `logs` folder.

## By error id

Each error message ends with its id (`OP-E-...`) and the address of its
row in this table, for example
`[OP-E-CONFIG: https://openpete.com/docs/user/help/troubleshooting.html#op-e-config]`.
On Windows the message box shows the same id and address. The message
column gives the start of the text, or a box's text.

| Id | Message | Cause | Fix |
| --- | --- | --- | --- |
| <a id="op-e-config"></a>`OP-E-CONFIG` | A setting in openpete.toml (or an OPENPETE_ environment variable) was not accepted. | An unknown key, a value of the wrong type or a value outside a key's list, in `openpete.toml` or in an environment variable whose name starts with `OPENPETE_`. The line before it names the file, section and key. | Correct the line ([a setting in `openpete.toml` has no effect](#a-setting-in-openpetetoml-has-no-effect)). |
| <a id="op-e-library"></a>`OP-E-LIBRARY` | The game library could not be read. | The `library` folder could not be read or written, or a second OpenPete is preparing a game. The line before it names the folder or the reason. | Close the other OpenPete, free disk space, and check that the folder is writable ([File locations](file-locations.md)). |
| <a id="op-e-ingest"></a>`OP-E-INGEST` | The disc image could not be added to the game library. | The image added on the [game page](glossary.md#game-page) could not be copied into the [library](glossary.md#library), with the causes of OP-E-LIBRARY; or the library already holds a disc of the same game, the same image included, and the image was not copied. | When the library holds the game, choose its box or name it with `--game`<!-- id: flag:--game -->. Otherwise as for [OP-E-LIBRARY](#op-e-library), then add the image again. The library keeps one disc per game ([First run](../getting-started/first-run.md#adding-a-disc)). |
| <a id="op-e-wrong-disc"></a>`OP-E-WRONG-DISC` | The disc does not match the game chosen to run. | The disc image is another game than the one this program runs, or a game this package does not include; or the game named on the command line differs from the disc's. | Open the right disc image, or start without naming a game. |
| <a id="op-e-no-disc"></a>`OP-E-NO-DISC` | No game disc image was found. | The [library](glossary.md#library) holds no disc and none was named. | Start OpenPete without arguments and drop the disc image on its window, or choose the game's box ([First run](../getting-started/first-run.md#adding-a-disc)). |
| <a id="op-e-disc-read"></a>`OP-E-DISC-READ` | The game's program could not be read from the disc image. | The disc image is missing, truncated, larger than 2 GiB, or not a raw image (a 2048-byte-sector `.iso` is refused), or a `.cue` names no `.bin`. The log line names every file it tried. | Make a new image of the disc as `.bin` and `.cue`, and open the `.cue`. |
| <a id="op-e-module"></a>`OP-E-MODULE` | The game code built from the disc could not be loaded or built. | The [first-run compile](glossary.md#first-run-compile) failed, or the compiled game code in the library could not be loaded. A `command failed` line names the failing step. A disc with the right serial that is another revision than the one the game's page names fails here. On Windows, a renamed `openpete.exe` fails here: the game code loads only into a program file named `openpete.exe`, and the message names the file's current name. The message also carries the system's own reason when the game code file could not be loaded. | On Windows, rename the program file back to `openpete.exe` when the message names another name. Check the lines before it for OP-E-NO-COMPILER, OP-E-MODULE-DIR or OP-E-PACKAGE. Otherwise try another copy of the disc ([Dumping your disc](../getting-started/dumping-your-disc.md)), or free disk space and start again; if it fails again, [report a bug](reporting-a-bug.md). |
| <a id="op-e-no-compiler"></a>`OP-E-NO-COMPILER` | no compiler for the first-boot module build | The package has no bundled compiler and the system has no `cc`. | Install one (`sudo apt install gcc` or your distribution's equivalent), or name one in the variable `OPENPETE_CC`. |
| <a id="op-e-module-dir"></a>`OP-E-MODULE-DIR` | cannot create the module build directory | The library folder is not writable, or on Windows the install path is too deep for the path-length limit. | Move the install to a short path, such as `C:\\Games\\OpenPete`, and check that the folder is writable. |
| <a id="op-e-package"></a>`OP-E-PACKAGE` | recomp inputs not staged next to the exe, PSXRecomp not found, or cannot parse the manifest | Files of the `recomp` folder next to the program are missing or damaged. | Extract the release again into an empty folder. |
| <a id="op-e-display"></a>`OP-E-DISPLAY` | No display could be opened. | No window system is reachable: no desktop session, or a remote shell without its display variables. | Start OpenPete from the desktop session. |
| <a id="op-e-vulkan"></a>`OP-E-VULKAN` | OpenPete could not start Vulkan graphics. | No graphics device with the required Vulkan support was found, or its driver failed to create one. | Install the latest driver for your graphics card. To run without Vulkan, set `renderer = "psycross"` in `openpete.toml` ([Renderer](../graphics/display.md#renderer)). |
| <a id="op-e-gpu-lost"></a>`OP-E-GPU-LOST` | the graphics device stopped responding; closing | The graphics driver reset the device: a driver fault, an overheating or overclocked card, a mistake in OpenPete's drawing, or a mod shader that ran too long. The lines before it that start with `[rhi/vk] loss:` say what the graphics card was drawing when it stopped and which memory it had read. They are written to `openpete.log` on your computer and sent nowhere; the variable `OPENPETE_GPU_MARKS=0` turns them off. | Install the latest driver and remove overclocks. If the lines name a mod, disable that mod ([Mods](../customizing/mods.md)). Otherwise start OpenPete again and [report a bug](reporting-a-bug.md): the zip holds the end of the previous run's log. |
| <a id="op-e-hang"></a>`OP-E-HANG` | The game stopped responding and was closed. | The game's code made no progress for several seconds. | [Report a bug](reporting-a-bug.md) with `openpete.log` and the `hang-trace.bin` the message names. |
| <a id="op-e-crash"></a>`OP-E-CRASH` | === openpete crash: ... === | The program crashed. The log holds the crash report. A line in it that starts with `in progress on this thread: compiling mod` names a mod and its shader or texture filter: that file crashed the shader compiler. | If the log names a mod's file, disable that mod ([Mods](../customizing/mods.md)). Otherwise [report a bug](reporting-a-bug.md) with `openpete.log`; on Windows also attach `openpete-crash.dmp` from the same folder. |
| <a id="op-e-card-open"></a>`OP-E-CARD-OPEN` | card N: ... cannot be opened, could not be read, or no card directory resolves; saves are refused | The memory card file or its folder cannot be read: missing permissions, or another program holds the file. `... is a folder, not a card file`: `--card1` or `--card2` names a folder. | Close other programs using the file and check the `cards` folder's permissions ([File locations](file-locations.md)). When the line says `this save is refused`, save again once the file can be read; otherwise restart, since the game runs and nothing it saves is kept. For a folder, name a card file in it, or use `--card-dir`. |
| <a id="op-e-card-bad"></a>`OP-E-CARD-BAD` | card N: ... is not a 128 KiB card image | The card file has the wrong size or an unknown header. It was renamed to `<name>.bad-N` and a new card made in its place. When the line says `any more`, another program changed the file while the game ran: it was left as it is, and saves are refused. | To use the old saves, convert the renamed file to a raw 128 KiB `.mcr` and put it back under the card's name ([Saves](../playing/saves.md)). For a file changed during the game, move it away and save again: the card is made anew with everything it held. On Linux, version 0.5.1 and older renamed a folder named by `--card1` in the same way; to undo it, move the card file that took its name away and rename the folder back. |
| <a id="op-e-card-readonly"></a>`OP-E-CARD-READONLY` | card N: ... is a ... image; loaded read-only | The card file is a DexDrive `.gme`, VGS `.mem` or PSP/PS3 `.vmp` image. It loads, and saves to it are refused. | Convert it to a raw 128 KiB `.mcr` with a memory card tool. |
| <a id="op-e-card-write"></a>`OP-E-CARD-WRITE` | card N: writing ... failed | Writing the card file failed: the disk is full, the folder is read-only, or another program holds the file. | Free disk space or close the other program, then save again from the game's menu; no restart is needed. The card keeps its contents from before the failed save. The notification **CARD 1: SAVE LOST. SAVE AGAIN** means that the game had already reported the save as written when the write failed: save again before you quit. |
| <a id="op-e-card-backup"></a>`OP-E-CARD-BACKUP` | card N: no backup could be written to ... | Loading a [savestate](glossary.md#savestate), or saving after another program changed the card, copies the memory card to the `backups` folder beside it ([Card backups](../playing/saves.md#card-backups)), and the copy could not be written: the disk is full, or the folder cannot be read or written. The game's next save tries again and is refused while the copy fails. | Free disk space or make the folder readable and writable, then save again from the game's menu; no restart is needed. |
| <a id="op-e-disc-build"></a>`OP-E-DISC-BUILD` | This disc is ... OpenPete supports only ... | The disc is not the build OpenPete runs: a PAL or NTSC-J release, another game, a disc that is not a PlayStation game, another version of a supported release (such as Spyro: Year of the Dragon revision 1.1), or a modified image ([Unsupported discs](../getting-started/dumping-your-disc.md#unsupported-discs)). A disc of another region or game is not added to the library and does not start; another version or a modified image is added with a warning, starts, and is expected to crash. | Make an image of the NTSC-U disc the game's page names, and check its hash ([Dumping your disc](../getting-started/dumping-your-disc.md#checking-the-dump)). |
