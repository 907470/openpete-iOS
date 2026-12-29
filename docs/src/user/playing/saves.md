# Saves, savestates and rewind

OpenPete keeps two kinds of save. Memory cards hold the game's own saves,
made from the game's menus as on a PlayStation. Savestates are OpenPete's
snapshots of the whole running game, made and loaded with a key at any
moment.

## Memory cards

Two formatted memory cards are inserted at every start, as `card1.mcr` and
`card2.mcr` in the cards folder ([File locations](../help/file-locations.md)).
Every write the game makes goes to the file at once. The files are standard
128 KiB PlayStation card images.

The cards are shared by the three games, as on a console: each game's save
takes blocks on the same `card1.mcr`, and a card holds 15 blocks in all. To
use saves from another emulator, copy its raw 128 KiB card image (`.mcr`,
`.mcd` or `.srm`) into the cards folder as `card1.mcr` or `card2.mcr`
while OpenPete is closed, or name it with `--card1`. A DexDrive `.gme`, VGS
`.mem` or PSP/PS3 `.vmp` image loads read-only
([OP-E-CARD-READONLY](../help/troubleshooting.md#op-e-card-readonly)).

Two OpenPete windows can run on the same card, for example Spyro 1 and
Spyro 2 side by side. Each save first takes in what the other window saved
since, so saves to different save slots both stay on the card; a window
reads the other window's saves only after its own next save. When both
windows save to the same save slot, the later save replaces the earlier one,
and a copy of the card from before it goes to the `shared` folder
([Card backups](#card-backups)). Spyro 1 shows its save-failed message first
and replaces the save when you save again; Spyro 2 and 3 try again by
themselves. A save also fails when the other window holds the card for more
than a second, and while the card file cannot be read or written; save again
once it can, with no restart. Under [runahead](../graphics/smoothness.md#runahead)
the game can report such a save as done; the notification
**CARD 1: SAVE LOST. SAVE AGAIN** then says that it is not on the card.

| Setting | Effect |
| --- | --- |
| `--card-dir PATH` <!-- id: knob:card_dir --> | Use another folder for both cards |
| `--card1 PATH` <!-- id: flag:--card1 home -->, `--card2 PATH` <!-- id: flag:--card2 home --> | Use a specific image for port A or port B |
| {{ flag("flag:--no-card") }} <!-- id: flag:--no-card --> | Insert no card; the game cannot save |
| {{ flag("flag:--no-card1") }} <!-- id: flag:--no-card1 --> | Leave port A empty; port B keeps its card |
| {{ flag("flag:--no-card2") }} <!-- id: flag:--no-card2 --> | Leave port B empty; port A keeps its card |
| {{ flag("flag:--card-unformatted") }} <!-- id: flag:--card-unformatted --> | Provision a blank unformatted card, so the game's own format screen runs |

### Card backups

A savestate remembers where on the card the game's save was, but not what is
on the card now. After you load an older state, the game's next save can
land on a save another game has made since.

OpenPete therefore copies the card each time you load a state from a file.
The copies lie in the `backups` folder inside the cards folder, or beside
the card you named with `--card1` or `--card2`. Each copy is a folder named
after the date, the time and a count, such as
`backups/card1.mcr/2026-12-26-184512-42`. It holds the card, and
`card1.modsave` when mods keep save records for it. A higher count is a
later copy. The log names each copy. A notification appears only when the
savestate [comes from another folder](#a-savestate-from-another-folder) or
the card holds other save files than the savestate knows, as after you
create or delete one, or swap the card's file.

- A card that equals a recent copy is not copied again.
- When you load a state while the game is saving, two copies are made: the
  card from before that save, and the half-written card, with the higher
  count.
- When another program or another OpenPete window has changed the card, a
  copy is made before this window saves to the same blocks, once for each
  save. The card from before a save that fails halfway is copied as well.
  These copies lie in the `shared` folder beside the others; the newest 8
  are kept.
- Of the other copies OpenPete keeps the newest 64 of each card (8 MiB),
  and the first copy of each day for the latest 14 days that have one. It
  deletes the rest. It never deletes a copy whose folder you rename.
- When a copy cannot be written at the load, or the card cannot be read then,
  the state still loads, unless it comes from another folder, and the next
  save tries again. When that fails too, the save is refused before it
  changes the card
  ([OP-E-CARD-BACKUP](../help/troubleshooting.md#op-e-card-backup)). Spyro 1
  and Spyro 2 then say **Save Error**; Spyro 2 says that the card is full
  when it was about to create its save file. When
  another window changes the card in the middle of a save and the copy
  fails, the save stops half-written, and its save slot can be unreadable.

To put a copy back:

1. Close every OpenPete window.
2. In the cards folder, move `card1.mcr` and, when there is one,
   `card1.modsave` to another folder.
3. Copy the files from the backup's folder into the cards folder.
4. Start the game and load the save from the game's own menu.

### Mods and memory cards

A mod that changes the game can change what a save means, and a mod can
keep its own data for each save.

OpenPete keeps both in one file beside the card, `card1.modsave` for
`card1.mcr`; an image whose name does not end in `.mcr` has its whole name
and `.card.modsave`. For each save on the card, the file records which game
the save belongs to, the mods the save was made under, counting only mods
that change game state, and each mod's own data for that save. Saving in one
game leaves the data of the other two as it is. The card itself is never
changed, so it stays readable by a PlayStation or another emulator. The file
is written at the first save under mods; a session that only loads writes
nothing, unless it takes over data from an earlier version.

- A backup or copy of the card needs its `.modsave` file beside it, or the
  mods lose their data for every save on it. A copy with another name needs
  the file under the matching name.
- OpenPete 0.5.1 and earlier use `card1.mcr.modsave`. Each game takes from it
  the data of the saves that are on the card, and never changes the file.
  Keep it: an earlier version still needs it. If you go back to one, it finds
  that file as it left it, so for saves made since then its mods get older
  data or none. Saves you make there are taken over when you update again.
- A save changed outside OpenPete (played on a PlayStation or another
  emulator, or edited) is reported to its mods as changed when it is next
  loaded here, and they start from their last data for that playthrough.
- A mod that was turned off or not installed when the game saved keeps its
  data: the save carries it forward until the mod is back.

When a loaded save was made under a different set or version of mods,
OpenPete writes a line to the log and the game loads as usual.
{{ flag("flag:--save-mismatch-toast") }} <!-- id: flag:--save-mismatch-toast --> `on` also shows an on-screen
notification; the config file spelling is `save_mismatch_toast = true`
<!-- id: knob:save_mismatch_toast home --> (default `{{ default("knob:save_mismatch_toast") }}`<!-- id: knob:save_mismatch_toast -->).
{{ flag("flag:--adopt-saves") }} <!-- id: flag:--adopt-saves --> records the mods running now as the
mods of every save on the card, at the card's first use in the session.

On Spyro 2 and Spyro 3 a save takes a moment to write; a save
interrupted before it finishes (a savestate loaded during the write, or a
failed card) keeps no mod data, and the mods keep the data of the save
before it. A `card1.mcr.modset` file from an earlier version is no longer
read or written; delete it or leave it.

## Savestates

| Key | Action |
| --- | --- |
| {{ key("key:host.savestate_save") }} <!-- id: key:host.savestate_save home --> | Save to the active slot |
| {{ key("key:host.savestate_load") }} <!-- id: key:host.savestate_load home --> | Load from the active slot |
| {{ key("key:host.savestate_cycle") }} <!-- id: key:host.savestate_cycle home --> | Make the next slot active |

There are 10 slots, numbered 0 to 9; the active slot starts at 0 each run and
the slot key wraps from 9 to 0. Each slot is a file, `slot0.state` to
`slot9.state`, in the game's own folder inside the states folder
(`states/spyro-1/`, [File locations](../help/file-locations.md)). Slot
files saved before the per-game folders existed stay in `states/`; the
first run of a game on this version copies the ones it made into its own
folder ([Files from earlier versions](../help/file-locations.md#files-from-earlier-versions)).
Saving overwrites the slot.
The [dev overlay](dev-overlay.md)'s **Savestate** row does the same from the
panel: its list <!-- id: knob:state_slot --> picks the active slot (the one
the slot key moves), and its **Save** <!-- id: knob:state_save --> and
**Load** <!-- id: knob:state_load --> buttons save to and load from it;
**Load** is disabled while the slot is empty.
Each save, load and slot change raises an [on-screen notification](../graphics/display.md#on-screen-notifications)
naming the slot and the result: **STATE SAVED**, **SAVE FAILED**,
**STATE LOADED**, **LOAD REFUSED** (the reasons are below; the log names
the one that applied), **LOAD WAITS** (see the last reason below),
**LOAD: SLOT 2 EMPTY**, **LOAD DROPPED** (you saved over the slot before its
state was loaded), or, after the slot key,
**STATE SLOT: 3 EMPTY** or **STATE SLOT: 3 OCCUPIED**. One notification
carries all three keys, so pressing them in quick succession updates it in
place. The log records the same events.

The savestate keys do nothing while the settings menu is open. When you
ask for a save and a load at the same moment, with the keys or in the dev
overlay, neither is done, so the slot keeps its state; the notification says
**SAVE AND LOAD TOGETHER**.

A load is refused, and the running game left untouched, when:

- the state was made by another game; the log names both games;
- the state was made from a disc whose game code differs from this one's
  (another region, or an image whose code is patched), or by a version whose savestates
  this one does not read ([Upgrades](../getting-started/first-run.md#upgrades));
- the state was made under a different set of game-changing mods, or the
  same mods in another order (the log says **MODSET MISMATCH (mods)** or
  **MODSET MISMATCH (order)** and prints the mods the state was made with;
  enable the same mods and versions, in the same `enabled.txt` order, and
  enable or reload the same mods during the session);
- a memory card inserted when the state was saved is not inserted now. A card
  is matched by the full path of its file, or by the rule for
  [a savestate from another folder](#a-savestate-from-another-folder); naming
  another card with `--card1` has this effect. A second notification says
  what is the matter with the card, and the log names its file;
- the game does not return to the wait point where the state was saved
  within 1800 of its waits (at least 30 seconds), for example because a
  pause menu or a level transition is running; the load waits that long,
  and its notification appears when it is refused. A state saved while a
  load waits holds the moment you see; saved over the slot being loaded, it
  ends the wait and the load is dropped;
- the file is damaged: its sizes do not add up, or it holds a value the
  machine cannot have.

!!! warning
    A savestate restores the whole machine, memory card data excepted: a
    game save made after the savestate stays on the card when you load the
    state. Loading a state makes a [backup of the card](#card-backups).

### A savestate from another folder

After you move OpenPete, or unpack a new version into a new folder, the
memory cards have other paths than the savestates remember. Such a state
loads when all of these hold:

- both cards are ordinary ones: `card1.mcr` or `card2.mcr` in a folder named
  `cards`, in the same slot, with no `--card1` or `--card2` now;
- the card in the old folder is gone, or is the same as the one in the new
  folder. A load is refused while either of them is there and cannot be read,
  and when the two differ; the log names both.
  When the new one holds no saves, as after you copy `states` alone, close
  OpenPete and copy the old card over it. Otherwise keep the one you want in
  the new folder and move the other away;
- the card could be copied to the [backups folder](#card-backups).

A notification then says that the savestate comes from another folder and
that the cards were copied; the log names each copy. It adds that the card
may be another when the card's save files are not those the savestate knows.
Spyro 2 and Spyro 3 keep a list of the files on a card they have read; Spyro 1
keeps none, so its savestates from another folder always come with that
sentence.

## Rewind

Holding {{ key("key:host.rewind") }} <!-- id: key:host.rewind home --> steps the game back one
[tick](../help/glossary.md#tick) at a time. Rewind is off by default <!-- id: knob:rewind -->; turn it
on with `--rewind N` <!-- id: knob:rewind -->, where N is how many seconds
of play to keep, or with the **Rewind window** row of the
[dev overlay](dev-overlay.md) (0 to 600 seconds <!-- id: knob:rewind -->).

- Each second of window costs about 3 MiB of memory. Enabled code mods add
  the memory they hold once, plus about the amount they change each second.
- Rewind stays within the current level: loading a level clears the history.
- Changing the window clears the history.
- The rewind key drives the `rewind_hold` count
  <!-- id: knob:rewind_hold home -->, which reads 9000 while the key is held.
  A [code mod](../../modding/host-controls.md) sets it to a number of ticks
  to rewind, one tick per step as the held key does, counting down to 0. It
  starts at {{ default("knob:rewind_hold") }} <!-- id: knob:rewind_hold --> and refuses a value while rewind
  is off.
- A code mod that does not declare how it keeps its own state blocks rewind;
  the log names the mod.
- With rewind off, pressing ++backspace++ writes one line to the log saying
  how to turn it on.
