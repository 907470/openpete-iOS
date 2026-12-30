# Provenance

Where openpete's code comes from, under which terms, and what the
repository holds of the reference emulator the oracle gate captures from.

## Licences

openpete's own files are under the MIT License (`LICENSE`). `NOTICE.md`
states the scope of that licence and lists every third-party component the
repository holds or a package carries, with its licence and upstream.
`packaging/licences/manifest.tsv` maps each component to its licence text;
`scripts/dist_compliance.py licences` copies the texts into every package's
`licences/` directory and refuses a package when a component has no text, a
licence file under `third_party/` belongs to no row, a `third_party/`
directory is covered by no row, or a row names a path that does not exist.
`scripts/dist_compliance.py scan` refuses a package whose binaries carry a
marker of a copyleft library that must not ship (a statically linked FFmpeg
or x264). `scripts/dist_compliance.py docs` refuses a package whose
documentation site holds `assets/javascripts/lunr/` (the search language
files, which packaging deletes), whose search index names a language other
than English, or where a path a `NOTICE.md` documentation-site row names is
missing.

The decomp submodules `games/<game>/<game>/` are separate repositories,
each under CC0 1.0.

## The recompiler

`third_party/psxrecomp` is PSXRecomp, licensed under the PolyForm
Noncommercial License 1.0.0 and used with its author's permission. The
packages carry its recompiler as a separate program under `recomp/tools/`,
which recompiles the player's disc at first boot, with its licence as
`licences/PSXRecomp.txt`. The `openpete` executable compiles no PSXRecomp
source or header: the recompiled C is compiled against openpete's own
headers (`core/include/psxrt/`). PSXRecomp's runner
(`third_party/psxrecomp/runner/`) is compiled into no build.

## The oracle reference

The oracle gate (`tests/harness/check_psx_oracle.sh`) compares openpete with
a trace captured from a reference emulator running the retail SCPH-1001 BIOS
([PSX oracle](psx-oracle.md)). The reference emulator is not part of this
repository, and no package contains it or any part of it.

Data the reference produced (the trace goldens under `tests/golden/`, which
are generated and not committed, and the measured tables below) records the
reference's output, not its source.

## Code rebuilt from measurements

These parts of openpete and its PsyCross fork reproduce the reference's
observable behaviour and were written without sight of its source or of the
earlier code that followed it:

| code | measurement | instrument |
| ---- | ----------- | ---------- |
| controller motor response (the input offset, output scale and small-motor rule; the cubic is Pokopom's, below), `core/input/rumble_response.c` | `tests/unit/data/rumble-response/reference.tsv` | `tools/rumble_response_measure.py`, `tools/rumble_probe/` |
| line rasterizer of the unit tests, `tests/unit/psx_gpu_line.c` | `tests/unit/data/gpu-line/line.pixels` | `tools/gpu_blackbox/measure_lines.py` |
| UI sprite texel stepping, `games/common/renderer/psx_uv.c` | `tests/unit/data/gpu-uv/uv.texels` | `tools/gpu_blackbox/measure_uv.py` |
| SPU voice envelope, `third_party/PsyCross/src/audio/PsyX_SPUEnvelope.cpp` | `tests/unit/data/spu-envelope/reference.env` | `tools/spu_envelope_measure.py`, `tools/spu_envelope_probe/` |
| analog stick response, `core/input/stick_response.c` | `tests/unit/data/stick-response/console.runs` | `tools/stick_response_measure.py` |

Each table's header states the method and the reference's applied head; a unit
test checks the code against the table. The measurements were taken on the
earlier reference, which is not run any more. An instrument named above that is
not in the tree stands in this repository's commit `d849cd38f`.

Method. The work is split between two parties.

1. The measurer may read the reference's source. It builds the instrument (a
   PS-EXE probe booted in the reference's test binary, or a recorder in the
   recorders), runs it over the whole input domain or a stated sample,
   and hands over the measured table, the interface (signatures, types,
   units, domain), stub files and the test. The hand-over carries no
   formula, constant, identifier or comment from the reference or from the
   earlier code.
2. The writer has read neither the reference nor the earlier code. It reads
   only the hand-over and the public hardware documents (psx-spx) and writes
   the code from them; the required form is a directory outside the
   repository that holds only the hand-over, the writer opening nothing
   outside it. Review feedback to it is limited to failing table rows and
   interface defects.
3. The record of every file the writer opened is checked against the list
   of files it was allowed to read; a forbidden read voids the code and the
   writer's stage is run again.

The code's expression is independent of the reference's; its function is
not, since it is fitted to a measurement of the reference. One hand-over
departs from item 1: the texel stepping hand-over named the earlier code's
function names, state type and line range, with no body or arithmetic.

The large-motor curve in `core/input/rumble_response.c` is the cubic of
Pokopom (https://github.com/KrossX/Pokopom, copyright 2012 KrossX, MIT),
evaluated at an input offset and output scale fitted to the measured table;
the source comment and `NOTICE.md` credit it, and its licence ships as
`licences/Pokopom.txt`.

The start of an SPU voice in `third_party/PsyCross/src/audio/PsyX_SPUAL.cpp`
follows measurements of consoles published with PCSX-Redux's hardware tests
(https://github.com/grumpycoders/pcsx-redux, `src/mips/tests/spu`), none of
whose files is in this repository:

- `konlatch/spu-konlatch.c` states the timeline, measured on SCPH-1001,
  SCPH-5501 and SCPH-7001: a key-on is serviced on every other sample, 1.9 to
  3.0 samples after the write, the first block's header is read on three
  samples, and the envelope takes its first step four samples after the
  service. `tests/unit/spual_keyon_test.cpp` holds the port to it.
- `spu/sine_pitch_*.test.pcm` and `spu/sine7_pitch_1300.test.pcm` are
  recordings of a voice's first output; the files do not name the console.
  `tools/spu_keyon_fit.py <checkout>` fits the head's start to them: source
  sample 3, one output before the envelope, gives all 655 recorded outputs
  at six pitches within one unit.

The code was written from a specification of the behaviour, its evidence and
its unknowns, by a writer that opened no emulator's source and none of the
files above. The author of the specification had read the implementations of
the same behaviour in PCSX-Redux and ares; the specification holds no code,
name or structure of either. `tests/unit/spual_voice_start_test.cpp` is the
writer's, `spual_keyon_test.cpp` the specification author's.

Not measured: the phase of the two-sample grid from power-on, which sound a
key-off beside a waiting key-on reaches, and by how many samples ENVX leads
or trails the output it belongs to; no measurement bounds that offset, and
the capture buffer's own offset suggests up to about 3 samples.

The rest of PsyCross's SPU (reverb, interpolation, noise, ADPCM) and its XA
decoder follow psx-spx.
