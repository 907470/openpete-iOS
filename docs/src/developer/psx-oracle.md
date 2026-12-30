# The openpete PSX oracle

The oracle is the gate that decides whether a change lands: a capture of
Spyro 1 in a reference emulator running a real Sony SCPH1001 BIOS is the
project's proxy for hardware, and openpete must reproduce its
gameplay-state hashes tick for tick. This document covers both halves - the
capture side (the reference emulator with the psxtrace recorders) and the verify side
(`tests/harness/check_psx_oracle.sh`).

## The references

A golden comes from one emulator, its reference. A recipe names it
(`REFERENCE`), and `tests/harness/references.tsv` lists the names:

| name | goldens | capture |
| --- | --- | --- |
| `ares` | recipes under `games/<game>/reference-ares/` | built and run by this checkout |
| `earlier` | every recipe without a `REFERENCE` line | none: the emulator is not part of this repository; its goldens stay usable, and a missing one is not replaced |

Each game has one recipe on `ares`, its attract demo as a clock row. It compares
every record, those inside a load too, and beside the regions the level's memory
(`--memory`, below).

What the reference tells the game, the row does not test. The end of a read, the
drive's status, position and responses, whether a CdSync or an SPU transfer is
done, and the VBLANK of each are taken from the recording: openpete's own drive,
load and transfer timing can be wrong in play and the row passes. The two rows of
Spyro 1 on the earlier reference hold no drive answers. There openpete's own
model of the drive's position answers the game, and both rows fail at record 1941
when that model answers a constant; no row of Spyro 2 and 3 tests it. Before the
ares row of Spyro 1 replayed the drive's answers it failed on that fault too, and
passed on a music start 7,500 sectors off, on a CdlSetloc too many before every
read and on a texture read one sector off (measured with the recording and the
replay options that row had, in a run compared with one without the fault, not
through the gate).

What the rows let pass in a load:

- The bytes of a read that are gone when the record is hashed, or lie outside the
  hashed memory, textures on their way to VRAM among them. By the
  recorded destinations and data interrupts 2,264 of the 12,699 sectors of
  Spyro 1's demo are not hashed whole, 8,670 of 21,649 of Spyro 2's and 3,883 of
  26,874 of Spyro 3's; what the game itself writes over is not counted. A
  read at a wrong position still leaves a recorded CdlSetloc unmade and changes
  the count at the end of the run; the right position with wrong bytes does not.
- A drive command or a poll of openpete's that the reference never made. The
  model answers it, and nothing counts it.

What these rows do not compare at all: VRAM, SPU RAM, the scratchpad and the CPU's
registers; the drawing buffers and the stack; the kernel's and the libraries'
RAM outside the regions; and a value that is wrong between two anchors and
right again at the next. Between two anchors the GTE row compares the commands,
and 11 intervals of Spyro 2's demo and 12 of Spyro 3's have none (Spyro 1's:
0), so there it compares only that openpete makes none either.

### ares

`scripts/setup_reference.sh` fetches ares at the commit in
`tools/reference/ares/COMMIT`, applies `tools/reference/ares/ares.patch` and
builds its PlayStation core with a headless host inside the developer image
(`scripts/container.sh reference`). ares is under the ISC licence
(`tools/reference/ares/LICENSE`); nothing of it is part of openpete.

| file under `tools/reference/` | what it does |
| --- | --- |
| `recorder.hpp` | writes the golden and its sidecars from hooks; names no emulator |
| `movie.hpp` | places a movie's rows as openpete's `--bk2` does (`reference_movie_test` compares the two) |
| `ares/host.cpp` | boots the console, connects the hooks, parses a recipe's `CAPTURE_ARGS` |
| `ares/ares.patch` | adds the hooks and the changes below |
| `reference_id.sh` | prints the reference id |
| `golden_manifest.py` | writes and verifies `<golden>.json` |

What in a recording is not ares's own is this list, each change with where it
comes from and what it does to a recording. `ares.patch` holds them with their
figures.

| change | source | effect |
| --- | --- | --- |
| the DualShock starts in analog mode, not digital, and returns to it when its watchdog resets it | openpete's pad does; no console measurement | which pad bytes the game reads from its first poll on |
| a stick at rest reads `80h`, not `7Fh` | openpete's pad does; no console measurement | the stick bytes of a pad nobody touches |
| power-on RAM is zero, not noise, and so are the scratchpad, video memory, sound memory and the instruction cache | openpete's are; no console measurement | with noise 3 of the 20,000 tick lengths of Spyro 1's demo change; openpete passes on that recording too |
| the devices are synchronised every 4 CPU cycles, not 4096 | ares's own setting, chosen where tick lengths stop changing: 16, 4 and 1 agree over Spyro 1's demo | a few dozen records in load timing and sound ends differ among the three; openpete passes on each |
| RTPS and RTPT multiply the quotient by IR1 in integers for screen X, not through a 32-bit float | psx-spx, and two other emulators on all 33 inputs that tell the two apart; no console | screen X is one pixel off without it on some products above 2^24. `core/psx/gte.c` computes the same product, so this reference cannot find an error in that choice. The sum before the clamp is the integer one too, and with it MAC0 and its overflow flag |
| a voice's key-on is serviced on every other sample, and its head starts at source sample 3, one output before the envelope | measured on consoles | when a voice ends. openpete's SPU follows the same measurements; `spual_keyon_test` and `tools/spu_keyon_fit.py` check it against them, not against this reference |
| a memory card's FLAG byte is `08h` at power-on, not `18h`, and `00h` after the first write, not `10h` | psx-spx, "FLAG Byte": `08h` on Sony cards | one bit of the kernel's card driver in every record with a card, nothing else in 1,520 records of Spyro 2 |

The console boots fast (the BIOS shell is skipped), with a pad in port 1
and nothing in port 2. What a recipe can add in `CAPTURE_ARGS`:

| option | what it does |
| --- | --- |
| `--card-import FILE` | a memory card in slot 1 holding this 128 KB image; `--no-card` without one. Slot 2 stays empty |
| `--card-export-end` | writes the card as the capture leaves it, `<golden>.card1-end.mcd` |
| `--card-active ADDR` | `.card`: when each transfer of the kernel's card driver starts and serves each byte |
| `--card-window` | `.cardwin`: each sector the card is asked to read or write |
| `--bk2 FILE --bk2-consume-pc PC` | plays a consume-keyed movie into port 1; the pad answers with the movie's bytes, past ares's stick response and its refusal of opposite directions. The game's pad library hands over at a VBLANK what the poll before it received, so a poll is answered one VBLANK ahead and a movie takes two or more passes (below) |
| `--rcnt2-pc PC` | `.rcnt2`: what the load of root counter 2 at this address returned |
| `--watch-word ADDR` | `.watch`: each store to this word. `0x80007568`, the status bytes of the two card slots: the VBLANK on which the kernel's driver gives a transfer up |
| `--spuq spuwrite:PC` | in `.spuq`, each transfer to sound memory with the place of every voice that sounds |
| `--spu-dump` | `<golden>.wav`, the sound from power-on |
| `--ram-dump RECORD:FILE` | the 2 MB of RAM that record hashes, to find what differs; no part of a golden |

Whether the game's consumer runs before the next VBLANK, and with it which row
of a movie comes next, is not known when the pad is polled. The first pass over
a capture counts the VBLANKs between the consumer's entries, and each further one
answers by the counts of the pass before. At every VBLANK the recorder compares the
last answer with the row that belongs there. `scripts/capture_golden.sh`
accepts the first pass in which no answer was another row's. A movie that has
none after eight passes, because its own input keeps moving the counts, is
refused: the script ends with exit 1 and leaves no golden. So is one that never
reached the game, though no answer of it was wrong: no row, no entry of the
consumer, no poll answered, a pad polled in digital mode, or two polls before one
VBLANK, of which the recorder checks the last alone. `<golden>.movie` holds the
VBLANKs of each entry and, in its last line, how many polls were answered and how
many VBLANKs saw none, as while a card holds the port. What the game's own buffer
received is not recorded.

The card and the movie are copied before the first pass; the passes read the
copies and the manifest holds their digests.

openpete takes its VBLANKs from the golden, so a pass says nothing about how
long the reference's ticks are. 30 of the 20,000 ticks of Spyro 1's demo take
3 VBLANKs. That count rests on ares's cost of a texture cache refill, 13
cycles fitted to one console log: at 4 cycles it is 14.

The reference id is a hash over the commit, the patch, the host, the
recorder, the movie player, the build script and the developer image's recipe. A change to
any of them, a package added to the image included, obliges a recapture of
every golden of this reference (15 to 20 minutes for 20,000 records). The build
compiles it into the program, which writes it into every file of a golden.
The gate computes it again from the checkout and refuses a golden or a
sidecar with another id. `<golden>.json` holds what the id does not cover:
the anchor, the capture's options, the machine's configuration and the
SHA-256 of every file, the BIOS, the disc's data, an imported card, a movie
and, for `--vblpos`, the two address lists of `tools/psxtrace_selfentry.py`. The gate refuses a golden
that differs from it.

`tools/reference/build.sh` refuses a checkout that is not exactly the pinned
commit with the patch, before the first compile and after the last. The
recorder refuses a capture in which an event it was armed for never happened:
a VSync, CdRead or srand call, a GTE command, a VBLANK interrupt, a card's
transfer or command, a store to the watched word, a read of root counter 2, or any
single `--spuq` or `--spureg` address; and a `--spureg` instruction that
accesses another register than its kind names.

### earlier

The sections below that describe `-psxtrace-*` options, movie playback, card
import and export, pad scripts and `--spuq` argument lists describe the
capture module of the earlier reference. `tests/harness/reference-head.txt`
names the commit that captured its goldens.

openpete text states a behaviour of the reference as a measurement with its
instrument. `scripts/fences/provenance_census.py` refuses a staged line
(pre-commit) or tracked line (the `openpete_provenance_census` build target)
carrying a listed internal name of another emulator, or an emulator's name
beside an upstream source form, outside its allow-list rows.

### Capture mechanism

The capture module sets an execute breakpoint at the anchor PC. Each hit
reads main RAM for every region - including the indirect-pointer
dereference and per-element masking that openpete's
`gameplay_hash_compute_ex()` (`core/runtime/state_hash.c`) performs - hashes
it with FNV-1a-64, and appends one `FRMR` record to the v2
`.psxtrace` file. There is no scripting layer. While a breakpoint is armed
the CPU runs on the interpreter for the whole capture, which the GTE hash
and VBLANK position recorders rely on; the capture script refuses a run in
which either recorded nothing.

The format constants in the capture module mirror
`tools/psxtrace_format.py`, and the hash mirrors
`core/include/openpete_fnv1a64.h`; a drift in either produces a golden
openpete can never match.

### Region table

The module carries no region table. `-psxtrace-regions PATH` names a
line-per-region text file that `tools/gen_state_regions.py --out-flat`
writes from the game's manifest (kind, start, length, aux, element size,
per-element flag, mask offsets, name; header line
`psxtrace-regions <version> <fields>`), and the module refuses an
unreadable, empty or malformed file, another format version or field
count, a name over 63 bytes, or more than 128 rows. The same generator
run writes the C header openpete compiles, so both sides hash one
reduction of the manifest. The capture script generates the file into
scratch immediately before each capture.

Two hashes travel in the trace header (flag bits 2 and 3, each a block
after the names blob): the FNV-1a-64 of the regions file, which the
generator also emits as `OPENPETE_STATE_REGIONS_TABLE_HASH`, and the git
hash of the capturing reference build. `openpete_psxtrace_open` refuses
a golden with no table hash, one whose table hash differs from the
registered table ("manifest differs from capture": an edited
start/length/mask under a stable name would otherwise fail at record 0
in that row, indistinguishable from a game divergence), and one whose
region names or order differ from the registered table.

The `cd_load_transient` and `gameplay_neutral` flags are openpete-side gate
policy, not inputs to the hash; they are not in the file.

### VSync and srand recorders

`-psxtrace-vsync-pc HEX` (libetc `VSync`, `psyq.toml`) writes
`<trace>.vsync`: one row per waited call (`mode >= 0`) with the VBLANK
count at entry and return and the CPU ticks, followed by the first query
after it with the counter value it returned; queries a game spins on are
not logged. `-psxtrace-srand-pc HEX` writes `<trace>.srand`: every seed
passed to `srand` with its record and VBLANK. Both are stamped with the
record index (records written when the call was made).
`-psxtrace-vsync-query-skip LO:HI` leaves out the queries returning into
`[LO, HI)`: a library's own timeout polls (libcd's `CD_sync`..`CD_flush`
spin on the counter thousands of times per record), which openpete's
thunks never make; the trailer counts them as `query_skipped`.

### Controller, drive and kernel recorders

`-psxtrace-pad-cmds` writes `<trace>.padcmd`: every command byte the
controllers accept, with record,
VBLANK and port; libpad's command sequences (actuator alignment
`43 4D 43 43`, main-mode change `43 44 4D 43 43`) and the vsyncs they
span are read off it. `-psxtrace-cdsync-pc HEX` (libcd `CdSync`) writes
`<trace>.cdsync`: every call with mode, return value, call site and clock,
runs of equal calls as one row with a count. `-psxtrace-cd-irq` writes
`<trace>.cdirq` (controller commands, interrupts with their record, and
the game's own register reads above `-psxtrace-cd-read-pc-min`).
`-psxtrace-sio0-word HEX` writes `<trace>.sio0`: the vblanks the kernel's
SIO0 (controller and memory card) handler served, from a write breakpoint
on its port-flip word (`0x80007264` on the SCPH-1001 kernel), run-length
encoded; a vblank whose interrupt an earlier handler took, and the card
driver's abort vblanks, are absent. `-psxtrace-card-active HEX` writes
`<trace>.card` (`psxtrace-card 1`, columns `idx rec vbl off`): one row
per card transfer start, a write breakpoint on the card driver's
transfer-active byte (`0x8000755A` on the SCPH-1001 kernel) catching the
nonzero store the read, write and info handlers make as the select byte
goes out, with its CPU-tick offset from the VBLANK. Every record's `pad1`
holds the anchor hit's CPU-tick offset from the VBLANK its `pad2` counts
(header flag bit 5); a trace without the flag keeps `0xFFFFFFFF` there,
which no reader uses. `-psxtrace-watch-word HEX` rows
(`psxtrace-watch 2`) end with the clock, so a store's place among the
other recorded events of its record is readable.

`--spuxfer-pc HEX` (libspu `SpuIsTransferCompleted`, on `ares` alone) writes
`<trace>.spuxfer` in the columns of `.cdsync`: how often a game asked whether an
SPU transfer was done, what it was told and on which VBLANK. openpete's
transfers take no time and it says "done" at once. The reference takes 15
VBLANKs for the 520,176 bytes of a Spyro 1 level, another emulator's capture
had 8, and the rate psx-spx gives and doubts makes about 1; what a console takes
is not known. The replay therefore gives the reference's answers, the VBLs to
each one's VBLANK passing first, and models no duration. A wait that outlasts
the reference's rows fails the schedule with its record and call site. A golden
without the sidecar replays with openpete's own answer.

On `ares` the same sidecars are asked for with `--pad-cmds`, `--cdsync-pc`,
`--cd-irq` (`--cd-read-pc-min` adds the register reads) and `--sio0-word`, in
the same formats. `--event-table` writes `<trace>.evcb`: every word of the
kernel's event table at the game's first instruction. An entry no event uses
holds what the BIOS boot left there, which differs between references and
between games (values such as a saved status register or a ROM address), and
the region `kernel_evcb_e044` hashes it. Under `--psxtrace-verify` openpete
takes the reference's words of the entries both tables mark free
(`core/diag/psxtrace_events.c`) and logs how many; a word that differs in an
entry in use refuses the golden, so the sidecar also checks
`core/psx/psx_bios_kernel_seed.c` against this reference. In the first 300
records of Spyro 2 and 3 only the kernel's own code loads from the table, and
none of the words taken.

`--memory LOW:HIGH` (at most twelve of them) writes `<trace>.mem`: per record one
64-bit FNV-1a hash over the 32-bit words of the pieces of RAM named, taken with
the region hashes at the anchor. The recipes name RAM that no
region of the manifest holds: the level's data and what the game keeps beside
it, without the drawing buffers and the stack. openpete hashes the same pieces
(`core/diag/psxtrace_memory.c`); a record that differs is a divergence like a
region's, printed as `memory`. Where the golden has the sidecar the gate requires
a hash for each of its records to be loaded and every record of a run, a short one
too, to be compared and equal, whatever the log says. The `schedule: memory:` line
counts the records compared. The hash does not say where a difference lies:
`OPENPETE_PSXTRACE_RAM_DUMP` writes openpete's RAM at a record. The ends of the
pieces fit the levels of the attract demo; each recipe gives the reason for
them. `tests/harness/test_level_memory.py` (ctest `psx_oracle_level_memory`)
spoils one hash and one byte of every piece and requires both rows to go red.

### Exact tick, VBLANK positions and libspu calls

Every tick column (`.vsync` `entry_tick` and `ret_tick`, `.loads`
`issue_tick` and `done_tick`, `.cdsync` and `.spuxfer` `tick`, `.watch` `tick`,
`.vblpos` and `.spuq` `tick`) is the CPU tick of the instruction the
recorder stopped at. A counter that advances only at the emulator's
scheduled events gives every call between two events one value (Spyro 1 `.vsync` rows 795898-795901: a wait's
return and three later queries at 2315778078); the recorders add the
ticks the CPU has run since, and the same rows read 2315787079, 2315787088,
2315787208 and 2315789070. A tick divided by 768 is an SPU sample.

`--vblpos` (capture script; the reference's `-psxtrace-vblpos SPANS
-psxtrace-vblpos-skip LIST`) writes `<trace>.vblpos`: one row per VBLANK
interrupt the CPU takes while no waited VSync call (mode >= 0) is pending
on the VSync recorder's stack, so it needs `--vsync-pc`. Columns:

| column | meaning |
| --- | --- |
| `idx` | row number |
| `rec` | record being accumulated (records written so far, the `.vsync` convention) |
| `vbl` | VBLANK count |
| `via` | `irq`: the exception dispatch found VBLANK pending; `nested`: VBLANK was raised while another interrupt's handler ran and that handler served it before its `rfe` |
| `epc` | EPC of the interrupt (the branch when it hit a delay slot); for `nested`, the enclosing interrupt's |
| `entry` | entry address of the innermost active call at the EPC (a shadow call stack: push at each `jal`/`jalr` target, pop when the return address executes) |
| `insns` | instructions executed outside exception handlers from that entry to the EPC, callees included |
| `t` | the first call target entered after the handler's `rfe` whose address and call site are game code and which the self-entry list does not name |
| `t_rec` | record being accumulated when `t` was entered |
| `k` | `t`'s ordinal in `t_rec`: executions at pc == `t` since that record's anchor, outside exception handlers, each preceded by a game-code instruction |
| `tick` | exact tick of the dispatch (for `nested`, of the enclosing dispatch) |
| `rt` | the main-RAM word (KSEG0, word-aligned) of the first game-code load or store, between the `rfe` and `t` and in `t_rec`, of a word the row's VSync callback stored (below); `-` when none. Version 2 sidecars name loads alone, version 1 has neither this column nor `rk` |
| `rk` | `rt`'s ordinal: game-code accesses of that kind to the word outside exception handlers since `t_rec`'s anchor, this one included |
| `access` | version 3: `load` or `store`, which of the two `rt` and `rk` count; `-` without an `rt` |

Game code is RAM at or above `0x10000` outside the library spans:
`tools/psxtrace_selfentry.py library GAME` lists, from
`manifest/psyq.toml` and the linker map, each thunked PsyQ symbol's span
up to the next map symbol, so a translated library function (the libgte
closure, and on Spyro 2 and 3 every symbol `--thunked-only` left out)
counts as game code, as its generated body carries the per-entry gate.
`tools/psxtrace_selfentry.py scan GAME` lists the generated functions
whose body contains `goto block_<self>;` (Spyro 1 14, Spyro 2 13, Spyro 3
60, `<overlay> 0x<addr>` per line): the reference counts that loop-back at
pc == `t` and openpete's gate does not, so such a function is never `t`;
the recorder skips a listed address whichever overlay is loaded. The
anchor breakpoint restarts the counts before the anchor instruction
executes, so the anchor's own entry counts in the new record. Rows of
interrupts taken before one `t` is reached share it; a row whose `t` is
never reached prints `-` for `t`, `t_rec` and `k`. A row carries `rt`
when, before its call target, game code outside exception handlers loads or stores
a main-RAM word whose last store was made by game code inside the
outermost exception that opened the row or a later row-opening one (the
game's VSync callback: its VBL counters): the interrupt's work is
observable at that load, and at that store it is lost, as where Spyro 3
sets the timer of a disc read to 0 after waiting for the drive. The row is due
at `rt`'s `rk`-th access or `t`'s `k`-th entry, whichever a host reaches first;
`t` is the fallback for a host whose path skips the access. Openpete gates
its stores only for a recording that names one. Any other store (outside exception handlers, by kernel or library
code, or inside an exception that opened no row) clears the word's mark;
library and kernel state is left out because openpete's thunks keep it
their own way. The trailer
`# rows= resolved= unresolved= vbl_irqs= nested= in_wait=
self_entry_skipped= shadow_dropped= records= read_resolved=` (rows with
an `rt`; `store_resolved=` counts those at a store) accounts for every VBLANK
after arming (`vbl_irqs = rows + in_wait`, and equals the VBLANK span of
the capture); the capture refuses `vbl_irqs=0`. On `ares` the `entry` and
`insns` columns are not computed (`-` and `0`), the trailer has no
`shadow_dropped=`, and a last column `t_tick` holds the clock at the entry of
`t` the row names. With that column openpete also prints how many of the
rows it delivered late, at a wait or an anchor, had a target the reference
entered before it (`clock: late rows whose target the reference had entered
before the wait: N of M`): such a row is one openpete should have reached. The
number is one of the replay's. The recorder runs on the
interpreter through two hooks the series adds to the CPU core: one called
before each instruction and one called when an exception is raised, with
CAUSE and EPC.

Reading a row: the interrupt took effect for the game's code at the k-th
entry of `t` in record `t_rec`; a host without a cycle clock that counts
its own entries of `t` at the per-entry gate delivers the VBLANK there.
Spyro 1, record 1555: `83 1555 4092 nested 0x8005DCF8 0x8005DBC4 21
0x80058CC0 1555 1 ...` (VBL 4092 raised during a DMA interrupt taken
inside a `VSync(-1)` query; delivered at the first entry of
`0x80058CC0`).

`--spuq KIND:HEX` (repeatable; the reference's `-psxtrace-spuq`) writes
`<trace>.spuq`: one row per libspu call that reads or moves voice
envelope state, at the entry KIND names (`setkey` SpuSetKey,
`keystatus` SpuGetKeyStatus, `allkeys` SpuGetAllKeysStatus, `voiceattr`
SpuSetVoiceAttr; addresses from `psyq.toml`). A `voiceattr` call is
recorded only when its mask has a pitch field (PITCH, NOTE, SAMPLE_NOTE)
or an ADSR field (AMODE..SL, ADSR1, ADSR2), and the trailer counts the
rest as `voiceattr_skipped`. Columns: `idx rec vbl kind pc ra tick`, then
per kind `on voices` (setkey), `voice` (keystatus), `buf` (allkeys), or
`voice mask pitch note sample_note a_mode s_mode r_mode ar dr sr rr sl
adsr1 adsr2` (voiceattr; a field outside the mask is whatever the
caller's struct held; `ares` writes `voice mask` alone, the two openpete
matches a call by). Rows are written from boot: a call before the
anchor's first hit carries `rec` 0, as a `.loads` row does, so a voice the
game keys on before the first record is charged to the reference's clock.
The capture refuses a run with zero rows, on `ares` zero rows at any one
address.

KIND `spuwrite` (SpuWrite, a main-RAM to SPU-RAM transfer) adds `src size
n` and then `n` voice heads `v:start:cur:counter`, one per voice whose
envelope is not off, read after the SPU has generated every sample due at
the call's tick: the voice index, its start address register and the
address of the ADPCM block it decodes (both in bytes), and its 4.12
position counter (bits 12-16 the sample in the block's 28, bits 4-11 the
interpolation fraction). A streaming ring refill is placed against the
head of the voice that plays the ring. The header and the trailer name
the kind only when it is armed.

`--spureg KIND:HEX` (repeatable; the reference's `-psxtrace-spureg`) writes
`<trace>.spureg`: one row per execution of the libspu instruction at HEX
that accesses an SPU register, `kon` a store to the key-on register
(0x1F801D88 or 0x1F801D8A), `pitch` a store to a voice's sample rate
(voice base + 4), `envx` a load of a voice's envelope level (voice base +
0xC); the addresses are read off each game's libspu code and listed in
its `oracle.conf`. Columns: `idx rec vbl spuq kind pc addr value tick`,
where `spuq` is the `idx` of the last `.spuq` row written (the call the
access belongs to), `addr` the effective address from the instruction's
base register and offset, `value` the stored halfword (`-` for a load)
and `tick` the exact tick before the instruction executes. The capture
refuses a run in which a named kind recorded no access. Rows are written
from boot, `rec` 0 before the anchor's first hit.

Two captures of one recipe from builds that differ only in these
recorders compare with `python3 -m tools.psxtrace_format compare A B`
(first differing record and region; the build hash and flags are listed,
not compared) and `python3 -m tools.psxtrace_format sidecar-compare A B`
(every common sidecar equal line for line outside the header's `build=`
and the tick columns; each tick in B at least A's, and B's ticks never
decrease from one row to the next where A's did not; exit 0 only when
every sidecar passes).

## The reference's schedule

A golden verified with `.vsync`, `.loads` and `.srand` siblings beside it
runs openpete under the reference's timing (`core/diag/psxtrace_schedule.c`,
consumed by the VSync, CdRead and srand thunks). The schedule tracks the
reference VBLANK count openpete has reached (`pos`); each event charges
`target - pos` VBLs as calls of the VBL body (counter, SPU envelope, yield,
VSync callback, pad pump, deferred read completion), one per VBL, as the
interrupt fired on the reference:

- A waited `VSync` charges to its row's return VBLANK. A wait the
  reference returned from at once charges nothing. A call with no row
  left in the current record (the reference's frame ran long enough that
  its wait loop never waited) charges to the record's anchor stamp and
  consumes no row.
- A `CdRead` with a completion in `.loads` completed before the next
  anchor hit charges to the completion VBLANK inside the read; one that
  completed later defers its completion by the difference; one with no
  completion callback (Spyro 1) charges to the reference's next event
  (the next read's issue, the next wait's entry or the next anchor stamp).
- `VSync(-1)` returns the reference's counter: the position minus the
  offset each waited row's following query re-derives.
- `srand` receives the reference's seed in order.
- An interrupt of the reference (a drive response, a data sector, a
  read's completion) recorded in record R at VBLANK N happened between
  anchor hits R and R+1, so it is delivered once the current record is
  past R, or is R and the position has reached N; at the anchor hook of
  hit H (the hash of record H-1) only records before H count. A data
  read's sectors land one by one at their data-ready interrupts, the
  destination keeping its previous bytes until then. A read's completion
  callback also carries its clock: it is delivered before the first
  waited VSync or CdSync row of its record whose clock is not lower, and,
  when the game's witness site (`psyq_game_cd_done_witness_ra`, a poll
  it makes only after seeing the callback) has a row in that record at or
  after the callback's clock, right after the call preceding it.
- `CdSync` polls answer as the reference's poll at the same site and mode
  did, the VBLs to that poll's VBLANK passing first; the kernel's card
  driver steps on the vblanks `.sio0` marks served and libpad's command
  sequence on the vblanks `.padcmd` holds a command for.
- The card driver gives a transfer up that no card answered, on an empty slot,
  the next time it runs. It polls no pad then, so `.sio0` lacks that vblank like
  one it never saw. A `.watch` of the slots' status bytes says which it was;
  without one the last vblank before a poll is taken for it. The driver misses
  vblanks while the drive streams: five sectors at double speed take two vblanks
  less 3,254 cycles, so for a stretch every other vblank falls into the handling
  of a sector. In the two demos on ares the missed ones lie two apart, their
  groups come back after some 70 or 140, and 1,720 of 1,805 have a sector
  interrupt in them or in the one before, against 18 in 100 of the others. That
  the handler of that interrupt takes the vblank along is inferred from these
  counts and not traced. openpete does not model where in a vblank a sector
  arrives: in play its driver runs on every one, so an empty slot's answer can
  come a few vblanks sooner than on the reference while music streams.
- A present card's transfer steps byte by byte (`psx_bios.c`, the
  mcHandler states and the fast track) at the SIO0 cadence measured on
  the reference. Free-running, every step runs in the VBL body. When the
  `.card` start of the step's VBLANK and the next record's `pad1` put
  that record's anchor inside the transfer, the steps run to the anchor
  tick before the record is compared and the rest, with the completion's
  events, after it.
- A VBL the reference spent inside a tick's work (a long frame) is charged
  by the next wait, so openpete reaches that record one VBL behind and the
  next one ahead; the verifier's exact VBL policy admits a deficit that
  opens and closes within two records and fails one that grows negative
  or persists. The summary counts the long frames.

A row whose shape differs from what openpete issues (mode, a read's
sectors or destination), rows exhausted before the trace's last record,
openpete ahead of a stamp, or a `.loads` read count short of the sidecar's
is a schedule failure: `hard fail: schedule` with the record. The gate
script refuses a run whose consumption summary is missing or failed.
`OPENPETE_SCHED_LOG=path` writes every consumed row with openpete's hit.

`--psxtrace-verify` refuses a VBL-stamped golden (every reference
capture) when `.vsync`, `.loads` or `.srand` does not load beside it,
naming the golden and each missing sidecar; unscheduled, the replay
diverges at the first load. `OPENPETE_PSXTRACE_UNSCHEDULED=1` verifies
such a golden unscheduled on purpose. `check_psx_oracle.sh` fails when
any sidecar its recipe's capture flags record is absent, and
`check_dist_first_boot.sh` exits 64 when one of the three is absent.

Controls: a waited row's return VBLANK moved by 5 fails at that record
(`vbl-delta`); a row deleted is absorbed (the stamps carry the record's
total), so a missing row is not a detectable fault and the record count
check is the engagement. Two captures are `cmp`-identical including every
sidecar.

What the schedule does not reproduce: the reference's time-sliced level
loader (Spyro 1 decompresses until two VBLs have passed, so its
intermediate state per tick is CPU time), which the `cd_load_transient`
rows of the main image carry; and where inside a tick's work a long
frame's interrupt landed, which leaves the VBL-derived counters one VBL
behind on those records.

### Clock replay

`OPENPETE_PSXTRACE_CLOCK_REPLAY=1` (set by the gate under
`OPENPETE_ORACLE_CLOCK=1`, refused from
the caller's environment) replays the two clock positions the shipped
engine does not model, from `.vblpos`, `.spuq` and `.spureg`:

- In-work VBLANKs. The per-entry gate (`psx_override_dispatch`) counts the
  entries of each `t` the current record's rows name since the record's
  anchor; at the `k`-th entry the row's VBL runs through the VBL body
  before the entered function's body. Hits inside a host-initiated guest
  call (interrupt callbacks, BIOS event handlers, the hang watchdog's spin
  tick, host features that call a guest body) are not counted, and a hook's
  re-dispatch of the body the guest called is not counted again. A row
  whose VBL a query or poll already charged counts as covered; a row whose
  entry openpete does not reach is charged at the next wait that covers
  its VBL, or before the next anchor's hash, and counts as late. When
  rows carry `rt`, the guest's load functions (`read_word`, `read_half`,
  `read_byte`, `lwl`, `lwr`) are wrapped at the first counted gate hit:
  each load of a word an `rt` names, outside a host-initiated call and
  outside a VBL delivery, is counted since the record's anchor, and at the
  `rk`-th the row's VBL runs before the load reads memory, every register
  preserved; a row whose load is not reached stays due at its entry.
  Without `rt` rows, and off the clock row, the load functions are not
  wrapped.
- The SPU clock. The envelope is charged to the reference's exact clock
  divided by 768 at every waited row's return, answered query, answered
  CdSync poll and libspu call matched to a `.spuq` row (same record, kind,
  call site and arguments), instead of 735 samples per waited VBL. The
  clock seeds at the first such event and again after every load-window
  skip; inside a load window each VBL charges the reference's period
  (527722650/715909 samples). Inside a matched call the clock moves on to
  the reference's register access before the state it touches changes: a
  key-on to the KON store of each half, a pitch to the voice's sample-rate
  store, a key-status read to the voice's ENVX load. SpuGetKeyStatus and
  SpuGetAllKeysStatus answer libspu's own expression over the software key
  flag and the envelope level (ENVX): keyed `ENVX == 0 ? 3 : 1`, else
  `ENVX != 0 ? 2 : 0`.

The summary line `clock: vblpos delivered= covered= late= ...; spuq
charged= unmatched= unmade= ...; spureg charged= of ...; vblpos read
rows= loads counted= delivered=` is the engagement (the last three: rows
at a load, loads of their words counted, rows delivered at one; `clock: vblpos
store` says the same of stores, for a recording that names one). `clock:
digest of the deliveries` folds, for entries, loads and stores apart, each
delivery's VBLANK, address, ordinal and the return address the game held there;
it is a stored number like the others, for a recording of `.vblpos` version 3 alone. The gate reports a run with no VBL delivered, no libspu call
or no register access charged as VACUOUS (exit 3).
`scripts/check_psx_oracle_all.sh` runs a `clock` row beside each game's
`stock` row and one for every `oracle-*-clock.conf` and
`oracle-cutscene-*.conf` recipe; the stock row's GTE events, VBL events and gameplay bursts
([Tolerated differences](#tolerated-differences)) measure the in-tick timing the
shipped engine leaves unreplayed. The clock row has none of them against
`ares`, and against `earlier` the ones its list explains. Under
`OPENPETE_SCHED_LOG` each delivery (`vblpos`, `vblpos-late`) and each
libspu match (`spuq`, `spuq-unmatched`) and register access (`spureg`) is
logged.

### GTE instruction log

`-psxtrace-gte-log PATH -psxtrace-gte-vbl LO:HI` (with `-cpu Interpreter`;
the log records only under the interpreter) writes one CSV row per
GTE instruction the reference executes while its VBLANK count is in
`[LO, HI)`, in the layout openpete's `OPENPETE_GTE_TRACE` writes (engine
`ds`, last column the guest PC). openpete's trace for the same tick
(`OPENPETE_GTE_TRACE_LO/HI` in `openpete_frame`, which is the VBL count
minus the fast-boot anchor the log names) diffs row for row against it;
a record's `pad2` stamp gives the reference window for a hit. A
difference in an instruction's inputs at the same PC is upstream of the
GTE; a difference in its outputs on equal inputs is a GTE defect.

### GTE hash row

Every capture writes `<trace>.gte` (`-psxtrace-gte`, passed by
`capture_reference_trace.sh` unconditionally): row k folds the GTE
instructions executed after record k's anchor hit up to record k+1's, so
the row aligns on the record, not on a VBL count (openpete reaches some
records one VBL behind the reference). Per instruction the fold takes
the instruction word and the 64 registers' read view after it, FNV-1a-64
over 32-bit words. The read view is the value `mfc2`/`cfc2` returns,
computed from the stored words by the same function on both sides
(`gte_read_view` in `core/diag/psxtrace_verify.c`, and its counterpart in
the recorder), because the two engines store register words differently:
openpete's register arrays hold a game's raw `mtc2`/`ctc2` word until the
next command rewrites them (`core/psx/gte.c`). The read view, after
psx-spx "GTE Registers": data 1, 3, 5, 8-11 and control 4, 12, 20, 26, 27, 29, 30 sign-extended; data 7, 16-19
zero-extended; data 15 reads data 14; data 28/29 read ORGB from IR1-3;
data 31 the leading-bit count of data 30; FLAG bits 30-12 with bit 31
recomputed; data 23 (RES1) the stored word. A register enters the fold
as 0 until the game has changed its read view (observed at instruction
boundaries, BIOS-ROM instructions excluded), so reset residue never
reaches the hash; each row carries that written bitmap and a hash of the
unwritten registers. Columns: `rec ops hash written residue vbl`; the
trailer `# rows= ops= rom_ops= records=` (`ares` writes no `rom_ops=`). The capture refuses a run that
hashed zero instructions.

The gate exports `OPENPETE_GTE_HASH=1` whenever the golden has the
sidecar; openpete then folds every `gte_execute` call by the same rule
and the verifier compares row k when it consumes record k+1, skipping an
interval a load window or a re-alignment cut. The summary line
`gte: records= mismatches= ops_hashed= ref_ops= skipped=
mism_ops= mism_hash= mism_written= first_mismatch=` follows the schedule
summary; the gate exits 3 (VACUOUS) when it is missing or `ops_hashed` is
0. Each mismatching record is logged as a `gte row:` with both sides' count,
hash and written mask, and fails the run (`hard fail: ratchet-gte`) unless
the golden's list holds exactly that row ([Tolerated
differences](#tolerated-differences)). The recorder folds every written
register's read view after each instruction, so an interval that ran a
different instruction count leaves different LZCS/LZCR words behind, and the
next interval, with equal counts and masks, has another hash: two rows of one
cause.
openpete knobs: `OPENPETE_GTE_HASH_OUT=PATH` writes openpete's own rows
in the sidecar's format (two runs compare with `python3 -m
tools.psxtrace_format gte A B`); `OPENPETE_GTE_HASH_POKE=REC:REG:XOR`
corrupts one register of the first instruction of interval REC in the
fold only, the negative control, which must fail at REC.

Diagnosis of a mismatching record: `capture_reference_trace.sh --out
<scratch> --frames <rec+2> --gte-dump REC-REC` writes the reference's
instructions of that record to `<out>.gtedump`, and
`OPENPETE_GTE_HASH_DUMP=REC-REC:PATH` writes openpete's in the same
532-byte rows (`{rec, pc, instr, written, pre[64], post[64]}`, read
view); `python3 -m tools.psxtrace_format gtedump-diff REF OP` prints the
first differing instruction register by register.

## Setup

```sh
scripts/setup_reference.sh        # fetch, patch and build ares
```

It needs podman or docker, and network access for the fetch and the first
build of the developer image. The BIOS is the SCPH-1001 image at
`.tools/pcsx-redux/scph1001.bin`, or the file `OPENPETE_BIOS` names.

## Capturing a golden

A golden is not committed. It is a function of the disc, the reference
head, the region manifest and the recipe, and two captures from the
same inputs are byte-identical (trace and every sidecar), so a checkout
generates its own: `tests/golden/*/psxtrace-*` is ignored by git, and the
gate, which never starts a capture, names the command that makes a missing one
(exit 64). Each game's
recipe is `games/<game>/oracle.conf` (sourced as shell: golden path,
record count, disc, manifest, anchor, the recorder options, and the
openpete flags the gate run adds):

```sh
scripts/capture_golden.sh --game spyro-1 --recipe games/spyro-1/reference-ares/oracle.conf
tests/harness/check_psx_oracle.sh --recipe games/spyro-1/reference-ares/oracle.conf
```

`capture_golden.sh` writes into a scratch directory and moves the golden into
place when it is complete, one capture into a folder at a time. It never replaces one: `--out` names a file in a new
folder for another capture. A recording does not depend on the machine:
two sessions recorded on two machines with other processors and systems were equal in all 40 files. No manifest is written, and the golden is not kept, over a console image
other than SCPH-1001's (its SHA-256 stands in `golden_manifest.py`; `OPENPETE_BIOS_SHA256` names another), a
sidecar of another build, a recipe that names one of the recorder's own options (`--disc`, `--bios`), or a movie
the game did not read once for every record; one read more is taken after the last record alone. A card a recipe can make (`card1_fixture_make`) is made when it is
missing. The gate accepts the sets of one recorder id, the
checkout's, and the recipe looks for it in a folder of that id,
`tests/golden/<game>/ares/<first 8 digits of the id>/`, so that checkouts with
different recorders share one `tests/golden/`: each finds its own set, and
another's stays until no checkout asks for it. Refusing one of another id, it names the set to use instead,
`golden-archive/<reference>-<first 8 digits of the id>/<game>/` in
`${XDG_DATA_HOME:-~/.local/share}/openpete`, where that set has been put by hand,
or else the command that captures it. Where the set of the checkout's id is missing
and another's lies beside it, the gate fails (exit 2): the checkout's goldens are
out of date. A cue may name its track by the name it was
dumped under; the reference then gets a link of that name to the `.bin` beside
the cue. The rest of this section describes the
recipes of the `earlier` reference.

Options on the command line override the recipe's; `--recipe PATH` (with
`--game`) sources another recipe of the game in place of `oracle.conf`.
Spyro 2 and 3 anchor
at the first call of each main-loop iteration, record every sidecar
(Spyro 2 without the raw-register floor: its own code never touches the
controller's registers), skip libcd's own `VSync(-1)` polls, and boot
with `--no-card` on both sides; every PC comes from the game's `psyq.toml`.
`games/<game>/oracle-card.conf` is the card-present recipe of Spyro 2 and
3: the same recorders with the fork's formatted card in slot 1 and slot 2
empty, the card exported to `tests/golden/<game>/card-v6-blank.mcd`;
`tests/harness/check_psx_oracle.sh --game <game> --recipe
games/<game>/oracle-card.conf` runs openpete on a scratch copy of it. A
recipe whose fixture is derived defines `card1_fixture_make DST`
(`games/spyro-2/oracle-card-full-save-clock.conf`:
`tests/harness/make_full_card.py` over the blank card), and the gate
writes a missing fixture with it before a capture or a run. Without
`--game`, `--out`, `--disc` and `--manifest` (or `OPENPETE_DISC`,
`OPENPETE_REGIONS_MANIFEST`) name the inputs directly.

`--frames` is the number of records (anchor hits) to capture. The reference's
own `-frames` counts presentation frames, so the script passes
`1000 + 4 × --frames` as the runtime cap: the pre-title splash logos run
four VBLs per tick, while the attract demo itself is 1:1.
`--anchor-pc` and `--hit` override the anchor; `--max-runtime-frames`
overrides the cap.

The script checks build provenance, generates the region file, runs the
capture with GL on llvmpipe (`scripts/lib/swrender.sh`:
`LIBGL_ALWAYS_SOFTWARE=1`, `GALLIUM_DRIVER=llvmpipe`), asserts the trace exists and
carries the build hash, deletes a RAM-carrying trace under `tests/golden/`,
and prints `tools.psxtrace_format info` on it.

### Driven captures

A reference that must reach a state past the menus (a cutscene after
starting a new game) cannot replay a per-VBL input log recorded under
openpete's load timing: under the drive's load times the presses land in
another state. `--pad-script PATH` (the reference's `-pad-script`) drives the
port 1 controller from steps that wait on guest RAM, advanced once per
VBL (the reference's frame counter, the `vbl` column of every sidecar)
before the VBL's emulation:

| step | effect |
| --- | --- |
| `wait N` | release every button for N VBLs |
| `tap BUTTONS HOLD` | hold BUTTONS for HOLD VBLs |
| `mash BUTTONS HOLD PERIOD until COND` | hold BUTTONS for the first HOLD VBLs of every PERIOD until COND holds |
| `until COND` | release every button until COND holds |
| `quit` | shut the system down |

BUTTONS is a `+`-joined list of `cross circle square triangle start
select up down left right l1 r1 l2 r2`; COND is `W:HEX OP VALUE`, a byte
(`b`), halfword (`h`) or word (`w`) read of the guest address HEX
compared `eq` or `ne` to VALUE. Each completed step is logged with its
VBL; the script keeps the log, filtered of the per-breakpoint lines, as
`<out>.log` and refuses a run that ended before the script's last step.
`--spu-dump` writes the SPU final mix (post voice volume, reverb and main
volume; 44100 Hz stereo s16) to `<out>.wav` through `OPENPETE_SPU_DUMP`
and refuses an empty dump.

`games/spyro-2/oracle-cutscene-intro.conf` captures the Spyro 2 intro
cutscene into `tests/golden/spyro-2/psxtrace-cutscene-intro.bin`: the
attract recipe's recorders, the consume-keyed movie
`games/spyro-2/bk2/s2-cutscene-intro.bk2` on both sides (three Cross
presses that start a new game, the reference one VBL early), the watched
word 0x80068C50 (the speech ring's chunk index: -1 at the stream read
issue, the chunk at the ring refill), `.spuq` `spuwrite` rows and the
final-mix dump, over 1247 records (14 past the start of the load that
follows the cutscene). The stock run diverges at record 215 in
`main_bss_80068328`, after the load into the cutscene takes 272 VBLANKs
inside work; the clock row
(`OPENPETE_ORACLE_CLOCK=1`) matches every
region over every record. Four regions hold one value over the 1247
records, each with its reason in the recipe's `CONSTANT_REGION_REASON`
(see [Checking the gate is not vacuous](#checking-the-gate-is-not-vacuous)),
measured by a write census (`OPENPETE_WRITE_CENSUS`) on this run and on the
attract demo: `main_data_8006012c` changes on the demo only at
`D_80061AAC` (set by level 41's `func_level_41_8007E998`, reset by
`func_8001AAA4` on the return to the title), `main_sdata_80066d38` only
at `D_80066D40` (the attract-demo index), and `overlay_image_0` and
`overlay_image_5` lie inside the `titlescreen_and_loading` image, which
only the CdRead of a level's code to 0x8006D264 replaces, after the
capture's last record. Every store the cutscene run makes into the four
writes the bytes already there. The table runs the recipe as the
`cutscene-intro-clock` row only; its stock row is OUT (`STOCK_ROW_OUT`):
the record-215 divergence is a hard failure in a strict region, which no
list of [tolerated differences](#tolerated-differences) expresses:

```sh
scripts/capture_reference_trace.sh --game spyro-2 --recipe games/spyro-2/oracle-cutscene-intro.conf
OPENPETE_ORACLE_CLOCK=1 \
  tests/harness/check_psx_oracle.sh --game spyro-2 --recipe games/spyro-2/oracle-cutscene-intro.conf
```

### Live controller input

`tests/harness/check_livepad.sh --game G` compares the two emulators'
live input paths. It plays the stream on the reference, knows the flags of
`earlier` alone, and exits 64 with that reason until `ares` has a recipe for
it. The input is a committed timed stream,
`tests/livepad/G.stream` (`tools/livepad.py gen G`): one
`<t> <control> <value>` event per line, t on openpete's VBL clock with a
fractional part, the control an SDL gamepad axis or button name. It holds
the menu presses that start a new game, then stick sweeps, holds at
partial deflection, diagonals, a circle, flicks set and released inside
one VBL, near-centre values, d-pad, shoulder, trigger and face buttons.
Every stick value is a multiple of 256 within ±24320 or a full deflection,
the set on which both of openpete's stick responses, `linear` and
`console`, are injective.

1. openpete runs the stream headless through its live path:
   `OPENPETE_PAD_STREAM` with `OPENPETE_INPUT_VGAMEPAD=1` drives the first
   SDL virtual pad, so each value passes the SDL gamepad state, the
   PsyCross decode and its stick mapping (`--stick-response`), the keymap,
   the latch and the pad write. An event at n - 1 + f reaches the guest at
   VBL n. The run records the bytes the guest read (`--bk2-record`,
   consume-keyed).
2. `tools/livepad.py phys` turns each recorded stick byte back into the
   stream value that produced it.
3. The reference emulator plays those rows with `--bk2-phys` (its `-bk2-phys`):
   each axis value goes through the reference's live input path
   at its default settings, keyed on the game's pad-ring consumer one VBL
   early.
   `--words HEX:3` (its `-psxtrace-words`) records Spyro's position at
   every record.
4. openpete replays the recorded bytes against that capture on the clock
   row with every divergent region logged, and writes Spyro's position at
   the same records (`OPENPETE_PSXTRACE_WORDS=HEX:N:PATH`).

The verdict is `tools/livepad.py report`: Spyro's position error per
record is the headline; a region that diverges at any record fails the
run unless `games/G/livepad-exclusions.txt` lists it with a record range
and its reason (every listed exclusion is printed on each run; one no
divergence matched is reported stale); a GTE hash mismatch fails it. Zero
stream events delivered, zero delivered inside a VBL, zero recorded rows
with the left stick off centre, zero rows the reference emulator applied off centre
or zero records compared is VACUOUS (exit 3). The reference side reads
the rows openpete's guest consumed, so the harness tests what each
emulator makes of the same stick and button state, not the VBL at which a
live sample is latched. `--mapping` selects openpete's `--stick-response`:
`console` (openpete's default, and the harness's) is the response
measured from the reference's live input path, `linear` the negative
control, which diverges. The
rows are `ctest -L livepad` (labelled `slow`); each skips (64) on a build
without `--stick-response` or a reference binary without `-bk2-phys`.
`OPENPETE_REFERENCE_DIR` points the harness and `scripts/capture_reference_trace.sh`
at the checkout that has the earlier reference's test binary; no script
here builds it, and the rows skip without it.

The console response is specified by a measurement,
`tests/unit/data/stick-response/console.runs`: for every SDL axis
value, the byte the game reads when the reference delivers it
through `-bk2-phys` at its default settings. `tools/stick_response_measure.py
WORKDIR` regenerates it (about 15 minutes): Spyro 1 boots under sweep movies
that hold each axis value for two VBLs and carry the value's position in
the sweep as a button code, and `--words` reads the port 1 pad buffer at the
pad library's buffer copy store, so each poll names the value it holds.
Four sweeps (ascending, the axes paired with the mirrored value,
descending, each value followed by the centre) must each cover all 65536
values on all four axes with one table, and the table must be monotonic.
The header records the applied head and the centre byte an axis reads from
power-on. The name `console` states the intended feel; the response is
the reference's at its default settings with a modern controller, and no
DualShock has been measured against it.

A golden of another reference id, manifest or recipe is captured into a new
folder (`scripts/capture_golden.sh --out`), compared with the one in use, and
takes its place only after the diff was reviewed; the old set moves to a folder
of its own. None is deleted, and none is written over to make a red gate green.
The recordings of the earlier reference cannot be captured again at all.

## The gate

```sh
tests/harness/check_psx_oracle.sh [--game SLUG] [trace-path] [-- <extra openpete flags>]
```

```sh
tests/harness/check_psx_oracle.sh --game spyro-3
```

`--game` (default `spyro-1`) sources `games/SLUG/oracle.conf` for the
golden path, the disc (`OPENPETE_DISC` overrides), the binary
(`build/linux-release/openpete`,
`OPENPETE_BIN` overrides) and the flags the run adds before the caller's
(Spyro 3: `--no-card`). With no golden at the recipe's path the
script exits 64 and names the set in the archive or the command that captures one
(about 20 minutes for 20,000 records); it exits 2 where another recorder's set
lies beside that path, or where a path named on the command line is not there.
`OPENPETE_ORACLE_WINDOWED=1` is the windowed row (ctest
`psx_oracle_windowed`, Spyro 1): the same golden verified with the native
renderer drawing into a real window under llvmpipe (`VK_ICD_FILENAMES`
set to the lvp ICD), the eager present thread active. Headless never
starts the present thread, native extraction's live path or eager
production, so a write that path could make into a hashed row is
reachable only here. The run paces to the display, so the row runs
with `--truncate 6000` (about 3000 records, the first level load
included, ~95 s); it fails as VACUOUS unless the log carries
`present-thread: started`, a nonzero `scene(s) presented` and at least 5 scenes
between ticks for 100 ticks, and SKIPs
without a display or the lvp ICD. Beside others that hold all cores llvmpipe draws
too slowly for the last of these, and openpete leaves the scenes between ticks out.
The finding then begins with `too-few-cores:`, else with `few-scenes:`. A row that says
`too-few-cores` has decided nothing and is to be run again alone, in a timing window;
if it says so there too, openpete's own threads crowd one another, and it never gets a
PASS. The log's last line, `[psx-oracle] cores:`, by `tools/run_to_its_end.py`, gives the
figure: 0.1 s waited in each second run on a quiet machine, 0.5 s bound to three cores, 1.7
to 5.9 s where others held all of them, the limit being 1.0. It was drawn from one run a
load and game on one machine of 16 cores; every windowed run prints its own. The launcher
looks once a second at the threads of its command's session, so what lives shorter, the
last second and a process that leaves the session are not in the figure. Its controls: `OPENPETE_EAGER=0` trips
the vacuity check; `OPENPETE_PSXTRACE_POKE` fails at the poked record.

`tests/harness/check_subtick_ram_guard.sh` is the sub-tick RAM-write row
(ctest `psx_oracle_subtick_ram_guard`, labels `slow;oracle;subtick`): the
windowed row over the full golden on a private Xvfb display with
`--render-fps 60`, and `OPENPETE_SUBTICK_RAM_GUARD=1` mapping guest RAM
read-only for every present the sub-tick view brackets. The guard logs
`GUEST RAM WRITTEN` and lets the store through, so a store that writes the
canonical value back passes the oracle; the row fails on any such line, and
is VACUOUS (exit 3) without a nonzero `sub-tick: N re-extract(s) presented`
count and a `RAM guard: armed_presents=N` exit row with N above zero. It
runs for a diff that touches the sub-tick path (`ctest -L subtick`). Its
negative control is `OPENPETE_SUBTICK_FAULT_STORE=1`: every bracketed
present rewrites one guest word (default RAM offset `0x10000`, or the address the
value names) with the value already there; the oracle passes and the row
fails.

`scripts/check_psx_oracle_all.sh [-- flags]` runs every oracle recipe of
every game, at most `OPENPETE_ORACLE_JOBS` (default 3) gates at once, and
prints one table (game, row, verdict, records consumed, `gte` GTE
events/mismatching records, `vbl` VBL events/VBL-delta mismatches, `gp_b`
gameplay bursts, clock engagement, first divergence outside the neutral
rows). The rows come from the recipe file names: `oracle.conf` gives
`stock` and `clock`; `oracle-*-clock.conf` one clock row named by the
recipe (`card-load-clock`); `oracle-cutscene-*.conf` a stock row and a
clock row (`cutscene-intro`, `cutscene-intro-clock`);
`oracle-card-with-save.conf` the stock row `card+save`; any other
`oracle-*.conf` one stock row named by the recipe (`card-load`,
`card-save`, `card-format`); `reference-NAME/oracle.conf` one clock row
`NAME`, on the golden of that reference (`ares`), and
`reference-NAME/oracle-ROW.conf` one clock row `NAME-ROW` (`ares-card-save`). A recipe setting `STOCK_ROW_OUT` to a reason
has its stock row printed `OUT` with that reason and not run. The flags
after `--` reach the stock rows only. Exit 0 when every row ran and
passed, 2 when any row fails, is VACUOUS, short or errors, or its golden,
binary or disc is absent (under `OPENPETE_ORACLE_REQUIRE=0` an absence skips
the row and the exit is 64, with the reasons repeated on stderr); OUT rows
do not count. Below the table the script names the checks on the same goldens
that it does not run, the soak sessions among them, with their commands. The rows, with each row's openpete run time on a
linux-release build:

| Game | Rows | Records | Seconds per row |
|---|---|---|---|
| Spyro 1 | stock, clock, ares | 20000 | 165 |
| Spyro 2 | stock, clock, card, card+save | 20000 | 195 |
| Spyro 2 | cutscene-intro-clock | 1247 | 11 |
| Spyro 2 | card-load, card-save | 320, 420 | 3, 5 |
| Spyro 2 | card-load-clock, card-full-save-clock | 1300, 520 | 12, 6 |
| Spyro 2 | card-save-clock, card-format, card-format-clock | 600, 500, 800 | SKIP until their goldens are captured |
| Spyro 2 | cutscene-intro | - | OUT: diverges at record 215 (above) |
| Spyro 2 | ares-card, ares-card-with-save | 20000 | 300 on a loaded machine |
| Spyro 2 | ares-autumn-plains-random, ares-card-format, ares-card-full-save, ares-card-load, ares-card-save, ares-cutscene-intro | 1598, 800, 520, 1300, 600, 1247 | 8 to 25 on a loaded machine |
| Spyro 3 | stock, clock, card, card+save | 20000 | 173 |
| Spyro 3 | card-load, card-save | 1200, 1490 | 12, 13 |
| Spyro 3 | ares-card, ares-card-with-save | 20000 | 240 on a loaded machine |
| Spyro 3 | ares-card-load, ares-card-load-country-speedway, ares-card-load-molten-crater, ares-card-save | 1200, 2300, 2300, 1490 | 20 to 30 on a loaded machine |

The whole table took 957 s with `OPENPETE_ORACLE_JOBS=2`. The music-routing bounds (`MODE_RT_CLEARED_MIN`,
`READS_RT_CLEAR_MAX`) come from the recipe and apply to a run that reached
the trace's end; a recipe lacking them fails with the measured values.
Each golden holds 20000 records over the manifest's rows (Spyro 1: 54),
covering four-plus level loads and gameplay, and replays in roughly two
and a half minutes.

The golden must hold `OPENPETE_ORACLE_RECORDS` records (default 20000)
and a PASS requires the run to have consumed every one; a capture cut
short by `-frames` is self-consistent (the module patches the header to
the records written) and is refused.

The script runs openpete `--headless --no-config
--mute 1 --psxtrace-verify <trace> --frame-limit <N>`. `--no-config` keeps
the verdict independent of any `openpete.toml` beside the exe or in the
runner's home directory. `--mute 1` sits before the pass-through flags so a
forwarded `-- --mute 0` still wins. `OPENPETE_VIBRATION=0` is exported for
the run (fenced by `scripts/fences/rumble_guard.py`). A recipe without a
card fixture boots on two freshly formatted cards in a scratch directory
(`scripts/lib/scratch_cards.sh` sources `scripts/lib/sandbox.sh`, which
exports `OPENPETE_SANDBOX` and `OPENPETE_CARD_DIR` under a scratch root),
never the per-user cards, so a save left there cannot change the verdict.

Anything after `--` is forwarded verbatim to openpete. This is how a
feature with a game-side producer is proven gameplay-neutral: run openpete
with the feature flag against the stock golden, and a PASS means the flag
perturbed no gameplay-state region relative to hardware.

```sh
tests/harness/check_psx_oracle.sh -- --no-lod
tests/harness/check_psx_oracle.sh -- --renderer psycross
tests/harness/check_psx_oracle.sh custom.bin -- --no-lod
```

A native-renderer display flag (`--aspect`, `--fov`, `--ssaa`) has no
game-side producer: the headless run hashes the stock gameplay stream
whatever its value and proves nothing about the flag. That class belongs
to the windowed oracle row.

A flag that takes a value needs the `--` separator, otherwise its value is
read as the trace path.

### The verdict

The script prepares and launches; `tools/oracle_verdict.py` decides. The
script writes what the row owes to an expectation file (`expect`: the
record count, a short run's limit, the engagement each mode and forwarded
flag owes) and hands it with the run's log to `judge`, whose exit code is
the script's. Each owed check returns findings and the worst one is the
verdict, so no check lifts another's result. An expectation that is
missing, cut or holds an unknown field, a log without the verifier's end
line (`verifier end: clean`), and a check that does not run are each a FAIL;
the verdict line states how many checks ran and how many were owed. A line
that a check reads must be in the log once.

An error or a warning in the run's log is a FAIL, named once a kind with its
count. Two warnings are excused, each in one kind of run. In the windowed row:
`pacer: sim slip: host stalled ...`, by which the pacer says that the loop came
late for the wall clock. It does not say who held it up. Ten times and a second at
most are let pass: on a quiet machine it was once, at the start, 339 ms at most. More is
a FAIL, or, where the run's threads waited for a core at least a second for each second
they ran, VACUOUS with `too-few-cores:`; want of cores never lets a run pass. In a run that was given mods
(a forwarded `--mods-dir`): advice to a mod's author about a mod that runs as it asked, seven
sentences held whole (`MOD_ADVICE`), such as `mods: ID uses raw-tier addresses: ...` of one that
overrides by a fixed address; the judge notes which and how often. That a mod was skipped, or
not loaded as it asked, is a warning about mods too, and a FAIL. PsyCross's warnings and errors are lines of the same log.
openpete says at its end how many of each it wrote (`log: said`), and the log
must show as many errors and as many warnings, so a line lost, torn or doubled
is seen. A line outside the log that speaks of a failure, or such text before a
line of the log, is a complaint that openpete did not count, and a FAIL too: a
producer writes through `openpete_log.h`. The gate gives OpenAL its null device
(`ALSOFT_DRIVERS=null`), which opens on every machine, also to a Windows
executable. Under the input lock a joystick without a mapping is information.

A run that stops at a divergence says so as one event: one `DIVERGED` line, one
`hard fail:` in the verifier's end with the same reason, record and region, at
the last record consumed, and the schedule's failure, when there is one, in one
error line of the same text. These lines belong to the stop; any other complaint
is a finding, and so is a `DIVERGED` line in a run that did not stop at it. The
text of the stop is one of the replay's numbers (`ended stop`).

A log is whole when it ends with the line the program registers as its last
(`exit: last openpete_frame=`), has its closing lines in their order and says its
end once, and says of itself what its lines say: the exit code, the records and
mismatches at the trace's end, the verifier's sums of region mismatches,
transients, bursts and VBLANK deltas, the starts of music streams, and the
ratchet's counts. No row of a region reaches past the last record.

A run that has said its end (`exit: reason=`) and is still there two minutes
later is stopped (`tools/run_to_its_end.py`), and what it did up to there is
judged like any run. Only when nothing but the hang is wrong with it is it made
once more, on the card it began with; any other finding of the first run stands.
The verdict line says `a second try, the first hung at its exit`, and a second
hang is a FAIL.

The pad the game reads is checked against the input record of each tick
(`input-log: slot-0 staging`); a run with a mismatch, or without the line, fails. On a VBLANK whose controller exchange brought no
pad data the game is shown the pad of the last one that did, as libpad does;
such a tick is counted as held. Any other difference is an error.

What the row owes and what openpete did are compared both ways: a part that
is owed and never engaged is VACUOUS, one that engaged and is not owed is a
FAIL. `tests/harness/oracle_rows.tsv` writes down, for each kind of row,
exactly the checks it owes and what openpete is given for it, arguments and
variables, and a test walks each kind through the gate with a program that
writes down what it was given.

A run's evidence is its own: its log, its expectation and its verdict lie in a
directory made for it, and the paths a caller names (`OPENPETE_ORACLE_LOG`,
`OPENPETE_ORACLE_RESULT`, `OPENPETE_ORACLE_CARD_OUT`) receive copies after the
verdict; one that names a file the row reads is refused. The result names the
program, the recompiled module it attached and the disc by digest, and the
module must be the one beside the program; a digest that could not be read
matches nothing.

A golden is checked before openpete starts. One of `ares` is held to its
manifest; one of `earlier`, which no script can capture again, to its line in
`baselines/oracle/earlier-goldens.sha256`, a digest over all of its files, the card it
boots with, its movie and the movie's flags; for a soak session, over its whole
folder, the recipe among them (`tools/oracle_goldens.py`).
A golden is accepted once: `tools/reference/sidecar_check.py` refuses a
manifest or a pin over a trace or a sidecar that is empty, cut, doubled or out
of order, has a tick of 0 or none, a row not of its kind's columns, a gap in
its numbers, a run of no calls or of more than openpete's loader takes, a row
that loader would drop or read in part (a card row with fewer steps than it says,
a VBLANK past the set, a read that is pending and completed), or other rows than
its last line counts.

The recorded play sessions of Spyro 2 and 3 are rows of
`games/<game>/bk2/soak/sessions.txt`, each with its movie beside the list: the
level its save stands in, the seed of its input, its records, what else is on
its card, and where a comparison ends whose recording stops inside a disc read.
`scripts/soak_session.py card GAME NAME OUT` makes a session's card,
`recipe GAME NAME OUT` writes its recipe, with which
`scripts/capture_golden.sh` records it, and `again GAME NAME` records it anew
in a scratch folder and compares every file with the recording.

A soak session passes with at least 1,000 records in its level. Those records
are openpete's own reading, one row for each record in order. The verdict names
the log it judged by digest, and that log names the rows by count and digest
(`soak-level-rows: wrote`), so neither can be another run's. A verdict file
edited by hand is not guarded against.

| Code | Verdict | Meaning |
| --- | --- | --- |
| 0 | PASS | every record compared, every owed check ran, nothing found |
| 2 | FAIL | a difference, a fault, a run that ended early, or an input that is there and is wrong: a golden or sidecar of another capture, another BIOS or disc, a missing sidecar, a refused knob |
| 3 | VACUOUS | something the row owes never engaged |
| 4 | TRUNCATED | a run asked to be short found nothing in the records it reached |
| 5 | ALTERED | a run under a declared escape found nothing |
| 64 | SKIP | the golden, the reference build, the binary, the disc or the display is absent; ctest `SKIP_RETURN_CODE` |

ctest counts a skipped row with the passes. `OPENPETE_ORACLE_REQUIRE=1`
turns an absence into a FAIL; `scripts/check_psx_oracle_all.sh` sets it.
`OPENPETE_ORACLE_RESULT=PATH` writes the verdict, its findings and the
checks that ran as JSON.

`--truncate VBLS` asks for a short run: `--truncate 8000` is a roughly
20-second smoke run of about 4000 ticks, which reaches no level load. Its
best verdict is TRUNCATED, so it never stands for a full row. It must consume
exactly the records the golden's VBLANK stamps give for the limit: the golden
counts from power-on, openpete from its own start, and the two counts differ by
one number over the whole golden, the recipe's `VBL_OFFSET`. A caller for
which a short run is the point goes through `scripts/lib/oracle_call.sh
VBLS ...`, which passes on exit 4 alone: the windowed rows and the mod
checks. A harness whose run is red shows `oracle_call.sh --findings` of the gate's
output: every finding, or why nothing ran, and the verdict.

`scripts/lib/oracle_inputs.sh` holds what a row may be given. A variable that
changes what is compared, when the reference's timing applies or which code
runs (`OPENPETE_PSXTRACE_*`, `OPENPETE_GTE_*`, `OPENPETE_CONFIG`,
`OPENPETE_LOAD_DELAY`, `OPENPETE_SCHED_BOOT_OWN`, `OPENPETE_RUN_RECOMP`) is
refused; `OPENPETE_ORACLE_ALLOW_KNOBS=REASON` admits it for a trial or a
negative control, and such a run is at best ALTERED. One that changes the log
is refused always, as is a forwarded flag that names another trace, disc, game,
module, configuration, end, seed or log level. Every other flag and variable a
caller adds is named after `with:` in the verdict line and in the result file.

A package's own run (`scripts/check_dist_first_boot.sh`) is judged by
`scripts/lib/oracle_plain.sh`: the same program, golden check and refusals. It
has no GTE row and is held to no list, which its verdict line says.

A caller decides on the exit code or the result file, never on words in
the output. `tests/harness/test_oracle_callers.py` names every script that
starts the gate with the codes it takes for green, and fails for one that
is not named; it and `test_oracle_verdict.py` walk the faults of
`oracle_fake.py` through the gate without a game.
`tests/harness/oracle_mutants.py` weakens the gate in one place at a time and
requires those tests to notice: every check switched off, every part of the
expectation forgotten, and a list of weakenings by hand. Run it for a change
to the gate, the verdict program or a caller (ctest `oracle_mutants`, label
`oracle-mutants`; about an hour on two cores, no game).
`tests/harness/oracle_program_mutants.py` (ctest `oracle_program_mutants`, the
same label; a few minutes) compiles openpete without some of its own comparisons, all of
a kind, those from one record on or a single one, and requires a short run of the
game to fail, which no test of the scripts sees.

The ctest name is `psx_oracle_match`, labels `slow;oracle`, timeout 600 s
(`CMakeLists.txt`). On divergence openpete names the first divergent
record and region, and logs a per-region divergence count over all records
compared, so a stable region (persistent state difference) is
distinguishable from a flickering one.

### Environment knobs

- `OPENPETE_BIN`, `OPENPETE_DISC` - binary and disc overrides.
- `OPENPETE_FRAME_LIMIT` - refused; a short run is asked for with
  `--truncate VBLS`.
- `PSXTRACE_KEEP_GOING=1` - passes `--psxtrace-keep-going`, comparing every
  record instead of stopping at the first divergence. Used to census which
  regions diverge and for how long.
- `OPENPETE_PSXTRACE_HEAL_WINDOW` - CD-load transient tolerance in ticks;
  see below.
- `OPENPETE_PSXTRACE_POKE=ADDR:BYTE:FRAME` - negative control. The verifier
  writes one byte into guest RAM at the anchor of that frame, before the
  hashes are taken. A run under it must fail at that frame in the region
  holding the address; a PASS means the gate is not looking at that byte.
  For example `OPENPETE_PSXTRACE_POKE=0x8007582C:7:2000` with
  `--truncate 8000` fails at tick 2000 in `g_SpyroLifeCount`.
- `OPENPETE_ORACLE_LOG` - keep the run's full console log at this path
  (default: a temp file the script deletes). The verdict is read from it.
- `OPENPETE_PSXTRACE_VBL_POLICY=exact|log` - how a per-record VBL-delta
  mismatch is judged (default `log`). Every record carries the reference's
  VBLANK count at the hit (header flag bit 4, in `pad2`); openpete stamps
  its own `openpete_vbl` at the same hit, and the verifier compares the
  deltas between consecutive records (absolutes differ by the boot
  offset). `exact` hard-fails the first mismatch (reason `vbl-delta`,
  both deltas named); `log` counts them. The exit summary prints both
  sides' delta histograms (bin `>=16` collects the rest). `exact` refuses
  a trace without stamps.
- `OPENPETE_ANCHOR_VBL_LOG=PATH` - one `hit vbl` line per anchor hit,
  with or without a trace (`--psxtrace-anchor-pc HEX` arms the counter
  alone). `tools/psxtrace_loads.py vbl TRACE PATH` prints both histograms
  and the first mismatching record.


### CD read recorder

`capture_reference_trace.sh --cd-read-pc HEX --cd-read-cb-slot HEX` (the
game's `CdRead` entry from `psyq.toml`, and `recomp.conf`'s
`CD_READ_CB_ADDR`, the guest word libcd's `CdReadCallback` stores the
game's handler in) writes `<trace>.loads`: one line per read with the
record index, VBLANK count, CPU tick and scanline at issue and at
completion, the sector count, destination and mode, and the callback's
intr code. The handler is read from the slot at each issue and
breakpointed, so the handler PC need not be known up front; the header
line names the build. A read the game waits on without reaching the
anchor between issue and completion shows `issue_rec == done_rec`
(synchronous); one polled across hits does not (asynchronous). The script
refuses a capture that recorded zero reads. `--cd-control-pc HEX` logs
every `CdControl` command to `<trace>.cdctl`. openpete's side is its
console log: `CdRead ... hit=H vbl=V`, `read instant`/`load delay: ...
deferred`, `read complete (hit=H vbl=V)`.

`tools/psxtrace_loads.py table LOADS` classifies every reference read;
`align LOADS OPLOG` pairs them with openpete's by index, checks the
(sectors, destination) sequence and prints the issue-hit shift and both
sides' hit and VBL spans per read; `cdctl CDCTL` histograms the commands.

## Checking the gate is not vacuous

The verifier counts, per region, the records on which the oracle hash
differed from the previous record's, and the exit summary names every
region at zero: `zero-change regions justified (constant_ok):` for rows
whose manifest entry carries `constant_ok = true` with its reason (a
progression total the attract demo never advances), and `zero-change
regions unjustified:` for the rest. On a run that reaches EOF the gate
script fails a PASS whose unjustified list is not `none`, unless the
recipe states why: `CONSTANT_REGION_REASON[<region>]=<reason>` per region
(a bash associative array; the gate fails a constant region the array
does not name and a named region the run changed, and prints each reason),
or `CONSTANT_REGIONS_REASON` over the whole run (a capture too short to
reach the code that changes them).

Three further checks, each cheap, establish that a PASS is a comparison and not an
accident. The trace's table hash equals the registered table's (the
verifier refuses otherwise). A fresh 5-record capture at the default anchor must verify PASS,
and one captured with `-psxtrace-anchor-hit 2` must fail at record 0 (one
tick of offset changes every live region's hash). A poke run
(`OPENPETE_PSXTRACE_POKE`) must fail at the poked tick in the poked
region. The golden's first records are byte-equal to a fresh capture, and
the 2 MB dump `-dump-ram-at-anchor` writes at the armed hit hashes to the
values the same hit's record holds, so the dump and the trace describe one
instant.

## Whole-RAM diff at an anchor

`scripts/check_ram_diff.sh <game> [--anchor first|loop|HEX] [--hit N]
[--ref-hit M] [--keep DIR]` compares the reference's 2 MB RAM with
openpete's at a translated function's entry: the module runs with
`-dump-ram-at-anchor` (and `-card1 none` when the game's expectation file
says so), openpete with `--halt-at-pc`/`--halt-hit` under the game's
golden (`--psxtrace-verify` with `--psxtrace-keep-going`, when the golden
its `oracle.conf` names exists; `OPENPETE_RAM_DIFF_NO_SCHEDULE=1` runs
unscheduled), so openpete's hit N is the reference's hit N at any hit,
loads included, and
`tools/ram_diff.py` sorts every differing range into a class from
`games/<game>/manifest/ram_diff_expect.toml`, in this order: the exact
words openpete's PSYQ mirrors write (`populated`; a difference here is a
defective mirror and fails), the kernel area, the PSYQ library's own
section extents from the decomp link map (`psyq_internal`, ratcheted per
anchor against the counts recorded in the file), the BIOS's stack frames,
bytes of a read's destination that differ while the read is in flight
(`load_in_flight`: the golden's `.loads` rows issued before the hit and
completed at or after it, the reference's own timing; without a golden,
the CdRead lines in openpete's log; any such byte means the anchor sits
inside a load and the run does not pass, and under the schedule openpete
lands sectors at the reference's interrupts, so the class is empty
whenever the landing is exact), and named ranges
with a reason and an owner. Anything else is unexpected and fails; the
union of expected differing bytes is capped at 25% of RAM. The anchor must
be a dispatch-table entry whose entry block is not a loop head, since the
module counts executions of the instruction and openpete counts calls.
Each game's file names a `first` anchor, the entry of the function issuing
its first CdRead, where no read has been issued on either side; Spyro 1
also names its `loop` anchor, GamestateDraw, where hit N is the same
manifest state on both sides by the oracle and the whole-RAM residue is
what the tool reports. A range leaves the expectation file only by a fix. The `psyq_internal`
ratchet applies at the hit its row was measured at; a run at another hit
prints the measurement without it, so any hit is a diagnostic.

A savestate load is refused while the run is under the schedule: the
thunk layer's position in the schedule's rows is host state no state file
carries, and a load would replay from a RAM image the schedule has moved
past. No golden is verified through a savestate round-trip.

## CD-load transients

Rows in `games/<game>/manifest/gameplay_state_regions.toml` carrying
`cd_load_transient = true` are of two kinds. The pool rows
(`g_LevelMobys_pool`, `g_DynMobys_pool`, `g_Sparx_moby` on Spyro 1) are
CdRead destinations refreshed in place. The main-image rows (load stage
and wait counters, the SPU and model tables, CD bookkeeping, the XA
stream request, environment and cyclorama pointers, the title sequence,
`g_DeltaTime`, the `CdLastCom` mirror byte) hold the state the load code
fills or advances as sectors arrive. openpete lands a read instantly
while the reference lands it over the load's VBLs, so both kinds differ
for the duration of a level or streaming load and re-converge at its
end. The Spyro 1 manifest's head comment lists the rows. Charging the
reference's load VBLs on openpete's side would let the main-image flags
be removed.

The verifier (`core/diag/psxtrace_verify.c`) tracks each transient
region's divergence burst independently and classifies it at the record
it opens. A record lies inside a load span when the reference issued a
CdRead at it (the `.loads` sidecar's issue column) or a burst that
opened inside a span is still open; a span therefore runs from the
reference's read to the heal of the last burst the load caused. A burst
that opens inside a span is a CD-load transient: when it re-converges it
is absorbed and logged (`CD-load transient absorbed:`). A burst that
opens outside every span is a gameplay burst (`gameplay burst: region=R
(NAME) opened at record N outside a load span`, `gameplay burst
healed:`): the same heal window applies, it does not extend a span, and
the row's ratchet table must list it (`hard fail: ratchet-burst`). The
spans come from the reference's reads and the hash compare alone, so no
presentation state reaches them. On Spyro 1 the game's own load word is
no span: `g_LoadStage` holds 10 through the whole title screen (records
0-1555 of the demo golden), so it would admit every title-screen burst.
Calibration: the clock rows of all three games open every burst inside a
span (Spyro 1 absorbs 241, Spyro 2 and 3 none); the Spyro 1 stock row
absorbs the same 241 and reports 37 gameplay bursts (`g_Spu` 29 on voice
ends, `g_DeltaTime` 8 on the long title-to-demo ticks). A burst still open after `heal_window` ticks, or still
open when the trace is fully consumed (`openpete_psxtrace_finalize`), is a
hard failure. `heal_window` defaults to 600 ticks; the largest legitimate
load burst measured in the 20k demo is about 310 ticks.
`OPENPETE_PSXTRACE_HEAL_WINDOW` overrides it.

Any region without the flag is a hard failure on its first differing
record.

The Spyro 1 table is derived from the link map
(`tools/derive_state_regions.py`: the main image's sections minus the
`psyq_internal` extents and the `[[expect]]` ranges of
`ram_diff_expect.toml`, named rows carved out, the rest coalesced), and
`tools/check_regions_containment.py OLD.flat NEW.flat` proves a
replacement table hashes every byte the previous one hashed. A residual
inside a row becomes a `mask_offsets` entry with its owner in
`mask_reason`, never a dropped row.

A row flagged `cd_load_transient`, `gameplay_neutral` or `host_precision`
does not stop the verifier when it diverges, a load row as long as it heals.
The verdict then holds every record of it to the golden's list
([Tolerated differences](#tolerated-differences)). `host_precision` marks a
row holding the state of a host device model coarser than hardware (the
SPU envelope at whole-VBL granularity: Spyro 2 `spu_voice_table`, Spyro 3
`g_ActiveSounds`); it is tolerated like `gameplay_neutral` and is a named
residual, not an audited neutral. The verdict line counts the two
tolerance classes apart: `CD-load transients absorbed=` is the
`cd_load_transient` bursts that healed inside the window, `neutral
bursts=` the bursts on neutral and host-precision rows. The summary names
the first divergence in a row that is neither (`first_non_neutral_div=`)
and, on a FAIL, the row and reason (`non-transient`, `unhealed`,
`unhealed-eof`, `ratchet-gte`, `ratchet-vbl`, `ratchet-burst`,
`ratchet-stale`). The end line also carries `gameplay bursts=N
[REGION=n ...]`.

### Spyro 1's loads

Four recorded things make Spyro 1's loads exact, and only together. With one of
them taken out, this many regions of the first 4,500 records of the demo differ,
in this many records summed over them:

| left out | option | regions | records |
| --- | --- | --- | --- |
| nothing | | 0 | 0 |
| the end of each read | `--cd-read-cb-slot` | 15 | 5,784 |
| the CdSync polls | `--cdsync-pc` | 18 | 9,859 |
| the drive's commands and answers | `--cd-irq` | 4 | 238 |
| the SPU transfer polls | `--spuxfer-pc` | 5 | 336 |

Spyro 1's loader returns to the game each time round, so the game runs, and
polls CdSync, while a read is in flight. Such a read ends in the replay at its
recorded completion; a read nothing waited or polled beside is charged inside
the `CdRead` call. Charged there, the reads of this game skip the polls that tell
the music its pause is done, and the load falls behind by whole reads (first
seen at record 6691). No read of the recordings of Spyro 2 and 3 that ends in
the record it was issued in has a poll beside it.

A read issued off the reference's VBLANK can even out before the record ends, and
no region then differs. The schedule therefore fails at the read itself, on every
recording that holds read ends, unless each VBLANK openpete is behind by is one
the `.vblpos` rows deliver after the read's issue. Record 0, the boot, is left
out: it runs on openpete's own count. How often either was allowed is a line of
the replay's numbers (`reads issued off the reference's VBLANK`). The earlier
reference's recordings of Spyro 1 hold no read ends and cannot be judged so; each
of its two rows issues 31 reads off their VBLANK.

The hash of the level's memory differs in each of the four cases too.

Of the drive's commands, those libcd sends are answered from their rows, and the
replay's line `library queries` counts the rows no query met. Three are the
boot's. For Spyro 2 and 3 there is one more for each Pause libcd sends inside a
`CdRead` because the drive is still reading: openpete answers the `CdRead` as one
call. One recording has such a Pause, a soak session of Spyro 2 in which a load
begins while the music streams; it reads four.
`tests/harness/test_load_regions.py` (ctest `psx_oracle_load_regions`) flips one
bit of the golden in each of the 15 regions a load fills, at a record inside a
load, and requires the gate to fail at that record and region.

### Load windows

A recipe with `REFERENCE_CLOCK=1` runs as the clock row. With
`LOAD_WINDOWS=1` beside it the row is held to load
windows; no recipe of this repository sets it
(`OPENPETE_PSXTRACE_LOAD_WINDOWS=1`, `core/diag/psxtrace_loads.c`). Each
CdRead in the golden's `.loads` opens a window at the record it was issued
in. The read ends at its recorded completion or, where the sidecar has none
(Spyro 1), after the time its sectors take at the read's speed (150 a second
at double speed). The window lasts `OPENPETE_LOAD_SLACK_VBL` (32) longer.

- Outside every window, a region that differs fails the run
  (`outside-load-window`), whatever its class.
- Inside one, each region keeps its class's rule: only a
  `cd_load_transient`, `gameplay_neutral` or `host_precision` region may
  differ, and a load region for at most the heal window.

The windows of Spyro 1's demo cover 3,056 of its 20,000 records. Inside one,
a load region that is wrong and equal again by the window's end passes: the
rule shows that a load ends in the right state, not that its course is the
reference's. The list of the golden catches such a change: it holds the
digest of every record at which the region differs.

The log prints each window as it closes, with the number of records that
differed and whether every region was equal at the next one, and at the end
the largest use of the slack. The per-region counts of differing records are
printed as on every row; nothing is judged on them.

```
load window: records 1557..1916, 339 differed, at record 1917 every region is equal
```

The rule needs no stored count, so a golden with longer loads needs no
raised one.

## The replay's numbers

A replayed run is deterministic: which sidecars it loaded, and how many waits,
queries, reads, seeds, VBLANK positions, libspu calls, register accesses,
controller commands and GTE commands it met, answered or left over depend on
the golden, the game and openpete's timing, not on the renderer, the window or
the build. `games/<game>/manifest/replay.txt` holds every number of those
lines, one block for each golden and timing:

```
[psxtrace-demo-20k clock]
loaded schedule waited VSync rows and queries = 29409 763691 175 23
ended loop quanta delivered no row due = 0 0 0 0 0 0
```

A line is named by its first words. `loaded` lines come before the first
record, `ended` lines after the last. A row says exactly the lines of its
block; one that is missing, twice there, new or with another number fails it,
and so does a golden without a block. A run cut short says the same `loaded`
lines, and each `ended` line once with numbers of its own; a run given a limit
that reaches the golden's end anyway is held to all of them. A run cut before
its first stream may lack the line of the controller streams. A line that a
renderer change moves (scenes fed, sectors baked) does not belong in the file.

Where the replay hands the game an answer of the reference, openpete's own is
counted, so that a wrong one is not hidden by the right one that replaced it:

- `srand arguments replaced`: the calls of `srand` whose argument was not the
  reference's seed, and a digest of both values of each. The game seeds from
  root counter 2, which openpete answers with one value; a call that passes a
  constant is not among them.
- `disc reads completed`: the game's calls, the announcements and the completions
  of the reads, and a digest of them in their order, with the sectors, address
  and VBL of each call and the record and VBL of each completion; `disc reads` is
  the announcements alone.
- `music streams started` and `transients and bursts`: the same for the start of
  each music stream and for what the verifier absorbed.
- `CdSync polls answered otherwise by openpete`: the polls openpete would
  have answered otherwise, of those answered from the reference, and a digest
  of which they were and what it would have said. openpete's reads complete at
  once, so it says "complete" where the reference's drive was still busy.
- `SPU transfer polls answered otherwise by openpete`: the same for
  `SpuIsTransferCompleted`; a golden without `.spuxfer` has no such line.

openpete's own `VSync` runs beside the recorded one (`schedule: own VSync`). Each
wait's own length has to be the recorded one, its return VBLANK minus its entry
VBLANK. Every wait, every wait's return and every query the recording answered is
owed a comparison. The schedule counts the owed ones with the answers it gives, the
call that hands an answer to the game counts the compared ones, and for each of the
three the two have to be equal and not zero. One answer may be missing where a run
ends before the golden does: the host can end it while the VBLANKs up to that answer
are charged. The line then says `1 in flight at the end`; two, or one in a run that
reached the golden's end, fail. The returns owed are at least the waits that were
answered less those the `.vsync` holds in record 0; the queries owed have no number of
the recording to be held against. A `VSync(0)` recorded
over two VBLANKs that returned less than one VBLANK and 30,000 cycles after its
entry was entered just before a VBLANK and lasted one; the recorded ones took
27,346 to 28,963 cycles beyond the VBLANK. openpete's own counter has
to keep one distance to the recorded one from record 1 on; for a wait's return the
recorded one is the schedule's position, since the row stores the library's HBLANK
count. A single wait or answer
that differs fails the row, also in a short run and in one that stops; the line
is no stored number. What this does not see stands in the table of
[what a replayed run does not show](#what-a-replayed-run-does-not-show).

The clock row runs the SPU on the recorded clock, so openpete's own SPU clock, the one
that plays, is compared beside it (`schedule: own SPU clock`). The function that charges
the samples of a VBLANK in play counts them at every VBLANK of the replay too. At each
wait's return that sum is held against the recorded clock divided by 768 cycles, the
length of a sample. The VBLANK a wait returned in was taken between the wait's entry and
its return, both of which `.vsync` holds, so the distance between the sum and that VBLANK's
time lies between two numbers the wait gives. It is one constant, so all waits have to leave
room for a common value; whole numbers can miss each other by one through rounding, and less
than that fails. In 451 recordings of the three games the room is 1 to 36 samples. A VBLANK
of samples lost in the middle takes away 737; the least sharp of the recordings shows a loss
from 293 on, the attract demos from 4 to 36 on. A wait over no VBLANK says nothing and is
counted apart. The two kinds together are as many as the returns the `VSync` counter was
compared at; a run that compared no wait is VACUOUS.

The drive's position, status and responses have no such count.
`cdrom: controller streams` counts the CdlReadS whose first sector was compared
with the reference's last CdlSetloc before it; another sector fails the schedule
with the record and both, and so does a CdlReadS the reference did not send. A
recording can end between a stream's CdlSetfilter and its CdlReadS, as that of
Spyro 3's soak session `frozen_altars-s2` does. The CdlReadS that follows is
right when every recorded command is used, the last two are a CdlSetloc and a
CdlSetfilter, and it starts at that sector with that file and channel; one such
is let pass, and a line of its own says so.

`CdSync polls: ... of the reference's unmade` counts every recorded poll openpete
did not make. Spyro 1's demo leaves 6 of 2,135,907: in six reads the completion
fell inside a turn of the game's wait loop, whose poll the reference still made,
708 to 757 cycles later, while openpete completes a read between two turns. The
sessions that stop before the end of their recording leave the polls after the
stop, and Spyro 2's `ocean_speedway-s0` leaves 1.

```sh
python3 tools/oracle_replay.py show /tmp/s2.log games/spyro-2/manifest/replay.txt "psxtrace-demo-20k stock"
python3 tools/oracle_replay.py write /tmp/s2.log games/spyro-2/manifest/replay.txt "psxtrace-demo-20k stock"
```

`write` prints what changes and stores the block of a full run. A change of
openpete that moves a number is explained in the change that stores it, as a
tolerated difference is.

### What a replayed run does not show

Where the replay gives the game the reference's answer, openpete's own timing is
not what ran. These faults leave a row green, each with what would show it:

| Fault | Why it passes | What would show it |
| --- | --- | --- |
| `VSync(-1)` returns a wrong value in play | the recorded answer replaces it, and what is compared is openpete's counter, not the value it would return without a schedule | a test of the call without a schedule |
| a wait that delivers more VBLANKs in play than the length openpete worked out for it | the length is compared, and the replay charges the recorded VBLANKs | openpete's counter around a wait without a schedule |
| openpete's counter gains VBLANKs in record 0 | the first answer from record 1 on sets the distance the others keep; the line does not say how large it is | the distance beside the reference's, whose boot has another length |
| `VSync(2)` waits another number of VBLANKs | no recording holds one, though Spyro 2 (`func_80012488`) and Spyro 3 (`func_level_41_8007FDC0`) call it | a recording that reaches the call |
| a wait without a row of its own lasts another number of VBLANKs: one charged to the anchor's stamp, one inside a load window | there is no recorded length to compare | the waits inside a window recorded with it |
| a `CdSync` or `SpuIsTransferCompleted` poll the reference did not make | with no row left openpete's own answer is given, and nothing counts the call | a count of the polls answered without a row, stored at 0 where the golden has the sidecar |
| a VBLANK delivered at another point of a tick, at an access of the row's word and number by the same caller | the comparison is of RAM at the anchor, and the digest of the deliveries holds the caller and not the instruction; a recording of `.vblpos` version 2 has no digest | the clock of each delivery, compared one by one with `.vblpos` |
| a VBLANK whose place is a store, where the VBL body updates the stored word wrongly | the store erases the update, as it does on the reference: the body runs before it, not after | a test of the body's update without a schedule; the VBLANKs of the same body at other places |
| a library's own store counted for the game's | the recorder leaves out the library's stores of a counted word, and openpete those of a host call and of the VBL body alone | the count of stores, a stored number, where one is added; the digest, where the caller differs |
| a read that would complete at another time in play | a replayed read completes at the reference's VBLANK, after its recorded polls | openpete's own completion time beside it; a run without the replay is what a player has |
| a stream whose seek takes another time than the reference's | the recorded position answers replace openpete's, and `cd_head` compares how fast the head runs on and not when it arrives | [a console's seeks](#the-drives-seek) |
| which call of a run of equal polls the read completed in | a sidecar's row holds the first call's clock and the count | a recorder that starts a new row at the completion |
| a completion whose callback is missing or wrong | the line is written before the callback is called | the callback's address and result in the line; its effect on RAM is compared as far as the hashed regions go |
| the wrong last pad is held on a VBLANK without pad data | the bytes compared are the ones the port itself chose to show | the reference's pad buffer at that VBLANK |
| Spyro 1's memory card answers at once: its libmcrd calls are host functions that finish in the call, where the reference reads a sector in two VBLANKs | no golden of Spyro 1 has a card or presses a button, and the demo without either is equal throughout | a recording with a card and a movie, which differs from the title screen's look at the card on; Spyro 2 and 3 run their own card library over the modelled BIOS |
| a level a session was not in | the rows of its level are openpete's own reading | the same word read from the reference's hashed RAM |

The digest of `disc reads completed` holds the record and VBL each completion
reached the game in, so a replayed one that moves is a changed number, though it
does not say which of the two is right.

## Tolerated differences

A golden with known differences has one list per row of the gate, in
`games/<game>/manifest/tolerated/`: `<golden>.toml` for the stock row,
`<golden>-clock.toml` for its clock row, `<reference>-<golden>.toml` for a
golden of a reference this checkout builds, `soak/<level>-s<seed>.toml` for a
soak session. A row without a list tolerates nothing, a region its manifest
declares neutral or transient included.

A list holds every record that differs, with the values of both sides:

| Table | Row | What it is |
|---|---|---|
| `[gte]` | `REC ops/hash/written ops/hash/written` | a GTE interval, the reference's side first (see [GTE hash row](#gte-hash-row)) |
| `[vbl]` | `REC reference openpete` | the VBLs since the last record |
| `[bursts]` | `REGION FIRST LAST digest` | a `cd_load_transient` burst that opens outside a load span |
| `[regions]` | `REGION COUNT FIRST LAST digest` | every tolerated region that differs, load transients included |
| `[counts]` | `accesses_not_made N`, `calls_not_made N` | on a clock row, the SPU register accesses the reference made and openpete did not, and its libspu calls that openpete did not make with the same record, call site and arguments; without a row 0 |

A digest folds openpete's hash of the region at each differing record. Rows
stand under the name of their cause, and `[causes]` explains each name.
`[measured]` names the golden by its digest, its record count, and the build
by the ids of its code. Where a cause was found by changing one thing at a
time, its sentence names the combinations, so that a reader can run them:
"either one alone", "only both together".

The verifier (`OPENPETE_PSXTRACE_RATCHET`, `core/diag/psxtrace_ratchet.c`)
stops a run at the first row the list does not hold.
`tools/oracle_verdict.py` compares the whole run with the list, in both
directions: a row more, a row less, another value at a listed record, a
cause without its sentence and another golden all fail. A run cut short owes
the rows it reached. A soak recording that ends inside a disc read differs from
that record on, and every run stops there: such a run owes the rows before the
record and its unmade calls, and its list is written with `rewrite --cut RECORD`.
What it did not reach any more, register accesses among it, is held by the
numbers of its replay. The gate finds the list by the golden's name;
`--tolerated FILE` names another, `--tolerated strict` none.

A list is written by one command from a complete run's log, never by hand:

```sh
PSXTRACE_KEEP_GOING=1 OPENPETE_ORACLE_LOG=/tmp/s2.log tests/harness/check_psx_oracle.sh --game spyro-2
F=games/spyro-2/manifest/tolerated/psxtrace-demo-20k.toml
python3 tools/oracle_tolerated.py show /tmp/s2.log $F       # what differs
python3 tools/oracle_tolerated.py rewrite /tmp/s2.log $F    # print it and write the file
```

A row whose place was listed keeps its cause. A new one goes under
`unnamed`, which the gate refuses, unless `--assign REGEX=NAME` gives it a
cause; `--cause NAME=TEXT` gives a cause its sentence.

A cause that was looked for and not found is `unknown`, with a sentence that
says what is known. Such rows pass and are counted in the verdict line.
`baselines/oracle/unknown-causes.tsv` holds each list to its number of them; a
higher one takes `--more-unknown`. A row of load windows needs a list, since
the verifier lets every tolerated region differ freely inside them.

A change of openpete that is meant to alter what a listed record computes
changes that row's openpete side and fails the gate. Rewrite the list in the
same change, and check in its diff that the same records differ, that the
reference's side is unchanged, and that each changed row is explained by the
change; a new record, or a change of a row the change cannot reach, is a
defect until it is explained.

A listed difference is explained, not removed by moving openpete towards the
recording: two references that both keep the consoles' order of events place
them in different VBLANKs. Of the 25 records at which Spyro 1's stock row
differs from the golden of `earlier`, `ares` has that golden's GTE hash at 12
and another at 13, and the two differ from each other at 4,777 of 19,999. With
the timing of `ares` replayed, openpete computes every GTE command of its
golden: 0 of 19,999 records differ. A difference on a stock row is a defect of
a calculation only if it stays when the reference's timing is replayed.

Controls: `OPENPETE_GTE_HASH_POKE=5000:30:1` on Spyro 1 fails with
`ratchet-gte: record 5000`; `OPENPETE_PSXTRACE_POKE=0x800756CC:0x07:2200`
(`g_DeltaTime` in demo gameplay) fails with `ratchet-burst: record 2200
region g_DeltaTime` (both under `OPENPETE_ORACLE_ALLOW_KNOBS`). ctest
`psxtrace_ratchet_test` covers the verifier's side,
`oracle_verdict_selftest` the comparison.

Each manifest carries a `[derivation]` table (the `--named`, `--overlay`
and `min_row` arguments its direct rows were derived with);
`tools/derive_state_regions.py --check MANIFEST` re-derives against the
current `ram_diff_expect.toml` and fails on any extent difference or
dropped fragment (ctest `state_regions_derivation_<game>`, labels
`fence;oracle`), so an expect row deleted by a fix re-derives the manifest
in the same change.

`g_Particles_pool` carries `gameplay_neutral = true` instead: its
divergence is logged and never fails, on the strength of a 20k keep-going
32:9 run in which it was the sole diverging region while `psyq_rand_seed`,
`g_Spyro`, `g_Camera`, `g_Sparx`, and `g_MobyAllocPtr` stayed bit-identical
to hardware for all 20000 ticks. Those five regions stay tracked as the
tripwire for that audit.

### The drive's seek

How long the drive takes from a `CdlReadS` to the first sector of a stream is an open
finding and held by no row. openpete's time is a formula fitted to an earlier reference
(`CD_SEEK_C0` and below in `games/common/psyq/psyq_thunks.cpp`). Against the attract
demos on ares, in ms, for the starts with ten position answers or more:

| Game | Sectors from the head's place | Starts | openpete | ares |
| --- | --- | ---: | --- | --- |
| Spyro 1 | 0 to 200 | 8 | 278 | 336 to 481 |
| Spyro 1 | 80,000 to 160,000 | 8 | 551 | 781 to 787 |
| Spyro 2 | 20,000 to 80,000 | 16 | 424 to 489 | 337 to 552 |
| Spyro 2 | 80,000 to 160,000 | 7 | 529 to 601 | 579 to 634 |
| Spyro 3 | 2,000 to 20,000, another speed before | 1 | 607 | 491 |
| Spyro 3 | 20,000 to 80,000 | 7 | 397 to 440 | 272 to 382 |
| Spyro 3 | 80,000 to 160,000 | 17 | 536 to 583 | 486 to 796 |

openpete is now earlier and now later, so neither is a shifted copy of the other, and which
of them is nearer to a console is not known: no measurement of a console's seeks over these
distances was found. The game reads its music position from the head, so a stream starts and
ends by this time. What is held is the rate after the seek, 150 sectors a second at double
speed, as the distance between openpete's head and the recorded answers over each
stream, every one of them (`tests/harness/check_cd_head.sh`, ctest `cd_head`). A program on a console that
seeks over a list of distances and logs the first position answers would settle it.

## Known artefacts

- Mesa GL TLS-destructor SIGABRT on shutdown. On WSL2 with llvmpipe,
  the reference's software-renderer path aborts inside `swrast_dri.so` during
  pthread thread-local-storage cleanup, after the reference has logged
  `Exiting with success.` and the trace file has been finalised.
  `capture_reference_trace.sh` runs the capture under a wrapper `sh` that
  swallows the abort, and sets `ulimit -c 0`. It does not reproduce on
  systems with a hardware GL stack.
- Screenshots are black in the headless software path. PSX render
  output reaches VRAM, but the GL present step on llvmpipe does not capture
  it. The oracle hashes RAM, not VRAM, so this does not affect it; it would
  need fixing before the reference could drive visual regression tests.

- The NTSC line is 227.5 colour-subcarrier cycles, 3412.5 GPU ticks, the
  period `core/include/openpete_time.h` encodes (2250000/37609 Hz). The
  series sets the reference's NTSC lines to alternate 3413 and 3412 GPU
  ticks and its PAL line to 3405. The reference frame is then 897487.5
  GPU ticks on average, 566120.83 CPU ticks at a 53693175 Hz GPU clock
  (psx-spx's video clock; the 15 x colour-subcarrier clock, 53693181.8 Hz,
  gives 566120.76); the `.vsync` waited rows of a 2000-record Spyro 1
  capture read 566120.81 by least squares (566203.76 with upstream's 3413-tick lines). A
  model that converts reference CPU ticks to VBL fractions uses this one
  period against a golden and against hardware.

## Related

- `games/spyro-1/manifest/gameplay_state_regions.toml` - the region contract itself, with
  the address source and audit note for every region.
