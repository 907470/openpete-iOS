# Texture filter instruments

Census, capture and scoring tools for the terrain texel filter
(`OPENPETE_TEXFILTER`), with result tables they produced (`results/`).
Every tool runs from any directory; paths come from arguments or from this
directory.

Defaults (`lib.sh`, `tfpaths.py`):

- `TEXFILTER_OUT`: root of captures, savestates, census dumps and scores,
  default `${TMPDIR:-/tmp}/openpete-texfilter`, outside the real data directory.
  Census dumps default to `$TEXFILTER_OUT/census/<game>/<target>/`.
- `TEXFILTER_BUILD_DIR`: build under test, default `build/linux-release` of
  this checkout.
- `TEXFILTER_BENCH`: cost legs, default
  `${XDG_DATA_HOME:-~/.local/share}/openpete/bench/texfilter/res`.
- Windows runs (`winlib.sh`): `TEXFILTER_WIN_LEG` (required: the leg runner
  script that launches the staged exe from WSL; it adds `--input-lock`,
  `--vibration 0`, `--no-card` and `--fullscreen 0` and forwards `--env`
  through WSLENV; `win_shot.sh`, `cost.sh` and `views.sh windows` exit 1
  with a message when it is unset or names no file), `TEXFILTER_WIN_ROOT`
  (staging root, default `%TEMP%\texfilter`), `TEXFILTER_WIN_BUILD`
  (default `build/windows-mingw`), `TEXFILTER_DISC_SPYRO_1`/`_2`/`_3`
  (disc cues, Windows spelling).

Shell tools that launch the game source `scripts/lib/sandbox.sh` (through
`lib.sh`), pass `--vibration 0`, delete their outputs before a run and
assert them after. Run game launches under
`scripts/bench/timing_lock.py shared` (`steps.sh` does per line). A run
takes at most 64 screenshot keys (`OPENPETE_MAX_SCREENSHOT_FRAMES`).

## Tools

Shared: `lib.sh` (shell paths, sandbox), `winlib.sh` (Windows staging
root, leg runner, disc cues), `tfpaths.py` (Python paths),
`texdecode.py` (VRAM texel decode, `Tile`), `borderwalk.py` (faces, edge map,
T-junction set and the border walk of every border tool), `bordersteps.py`
(texel-space step and slope of one border),
`seam2-windows.tsv` (seam-energy windows: game, window, savestate feed key,
sample keys every 160 feed keys).

Capture (Linux, llvmpipe, headless):

| Tool | Measures / does | Input | Output |
|---|---|---|---|
| `capture.sh` | one run, a native screenshot per feed key under an `OPENPETE_TEXFILTER` name, pin set A or B; savestate windows, tick keys, card seeding, scale, terrain-cache force, `OPENPETE_TF_DUMP` pass-through | build, game, keys | `<outdir>/<tag>-<key>-vk.png` |
| `steps.sh` | runs a step file line by line under the timing lock, resumable (`.done`), optional start budget | step file | the lines' outputs |
| `variants_batch.sh` | full-scene captures of every filter (`VARS`) at the picture keys of one game | picture keys | `$TEXFILTER_OUT/variants/pics-<game>-<pin>/` |
| `seam2.sh` | savestate chain and per-window captures of the seam-energy windows (`seam2-windows.tsv`) | windows table | input of `score2.py` |
| `views.sh` | six fixed views (Winter Tundra pose, attract keys) per filter, Linux or Windows | view name, filters | input of `diffcount.py`, `sheet.py` |
| `pose_cap.sh` | four fixed views, ten freecam poses and three near-ground poses that draw the cell records at pin sets A and B, cache forced, one process per lock, memory read before each launch; `CAP_ENV` selects the filter or census | a build directory | input of `pixdiff.py`, `tap_census.py`, `cutcount.py` |
| `pipe_keys.sh` | one cold-cache run with the boot precompile forced under `OPENPETE_PIPE_CENSUS=2` | a build directory, game, level | input of `keydiff.py` |
| `census_sweep.sh` | one census run per level, area or attract demo into a dump directory | build, targets | census dumps |

Capture (Windows exe):

| Tool | Measures / does | Input | Output |
|---|---|---|---|
| `win_shot.sh` | one headless run of the staged exe at 2560x1440, capture-extent and base screenshots per key | staged exe, disc | `<tag>-<key>-{vk,base}.png` |
| `cost.sh` | GPU time per present, 6 poses x arms (`TEXFILTER_ARMS`, default `0 1t 3`) x 3 repetitions plus one prime per arm, 57 windowed legs at the default; `--smoke`, `--dry-run` | staged exe, timing window | input of `cost_table.py` |

Border classifier (`borderclass.py`, one entry point; module `bselftest.py`
and the shared ones above):

| Command | Measures | Input | Output |
|---|---|---|---|
| `borderclass.py --selftest` | synthetic levels with known neighbours, texels and steps (translated, mirrored, rotated, VRAM-adjacent other record, scrolled, 64-row ring, T-junctions, silhouette, density, quadrants, cells, hypotenuse, complementary triangle, cross-sector, three faces) and four negative controls; exit 1 on a miss | none | stdout |
| `borderclass.py level <census>/<game> OUT [--levels a,b]` | every border segment of every level dump at tiers far, nearLQ, near2, cells, cellsA: class (covered-prototyped, covered-design, open, carve-out, unclassed) and reason, design class C1-C17, relation, cross-sector, texel-31 flag; s30 / sh / s31 and side slopes; agree share (s30 at most the larger slope); hypotenuse texels; engagement (faces, edges, segments, classed, unclassed by reason); refuses zero classed | census `terrain-*.json`, `vram-*.bin` | `OUT/borderclass-level.{txt,json}` |
| `borderclass.py edges <census>/<game>` | edge census of every level dump: edges by faces held, cross-sector, collapsed, T-junction and silhouette edges; record ids the faces name | census `terrain-*.json` | stdout |

Scoring and analysis:

| Tool | Measures | Input | Output |
|---|---|---|---|
| `seam.py` | seam energy of a filtered capture against nearest (and the untextured mask); `selftest` | PNG pairs | seam-energy metric |
| `score2.py` | seam-energy table per game and pin set (`--vars`, default `1t,3,3i,4i,4ib`), engagement and in-level filters, pairwise win counts | `seam2.sh` captures | `seam2-<game>-<pin>.tsv` (`results/seam2/`) |
| `cutcount.py` | blended and opaque terrain pixels by nearest-texel class (cut out, STP half, opaque) and the coverage edges between classes; `--control` counts marker collisions on stock captures | `OPENPETE_TERRAIN_TEXCENSUS=4` captures | stdout |
| `cover_identity.py` | blended coverage of value `3i` against the bilinear mean of what a nearest fragment of each tap leaves, computed per pixel from the coverage census, the picture behind and the texture memory: pixels over the tolerance by class (coverage in (0, 1), 1, no solid tap, transparent nearest texel, a neighbour's tap), every pixel left out by reason; `--expect-fail` for the control (`3ic` has to miss wherever the host's predictions of the two forms are apart); `--claim avg,add,sub` the blend classes to prove; refuses fewer than `--min-partial` partial pixels | captures of one present under `OPENPETE_TERRAIN_TEXCENSUS=9:0` to `9:15`, `10` and `11`, the picture, a `vram-*.bin` | stdout, exit 1 on a miss, 2 on zero pixels, 3 on a claimed class without a partial pixel |
| `cover_diff.py` | pixels that differ between two terrain pictures of one present, under blended layers and elsewhere, with the blended textured pixels engaged by class; `--expect-diff` for a control | two captures, censuses `10` and `9:0` of the present | stdout, exit 1 on a difference, 3 on zero engaged pixels |
| `clut_dups.py` | CLUTs in use whose entries share a colour word (all and used entries, group sizes); adjacent texel pairs where the index differs and the word is equal (distinct and face-weighted); fog-ladder merges on rows 1 to 15; late-VRAM changes; 16-bit direct faces; `--selftest`; refuses zero CLUTs, zero pairs or a bad index read | census dumps | counts per game for terrain and models |
| `pixdiff.py` | exact RGB difference of two capture tags; `--engaged` refuses an identical pair | `pose_cap.sh` captures | stdout |
| `nbrseam.py` | border steps at on-screen terrain borders by class (in-face quadrant borders whose art continues in VRAM or not, diagonal quadrants, two faces of one record, other faces, two faces both reading across, interior control) and the neighbour engagement census (reads by class, scrolled pixels); background dropped against the nearest capture; `selftest` | `OPENPETE_TERRAIN_TEXCENSUS=5` capture, filtered and nearest captures | stdout, `--json` |
| `tap_census.py` | tally of the census code per pixel: carrier flags, contributing taps, taps moved by the bound, taps outside the art, fallbacks, partner-bound bit; `--oob` the out-of-block detail | `OPENPETE_TERRAIN_TEXCENSUS=1` and `=3` captures | stdout |
| `keydiff.py` | pipeline keys of three `pipe_keys.sh` runs (pre-change nearest, post-change nearest, post-change `3i`) compared by stage pair and declared constants | `pipe_keys.sh` outputs | stdout, exit 1 on an unexpected or lost key and when no key declares the filter constant |
| `diffcount.py` | pixels where captures differ from a reference capture; `--engaged` refuses an identical capture | captures | stdout |
| `sheet.py` | crop grid of filters with a diff panel; refuses an identical diff pair | captures | PNG |
| `cost_table.py` | cost table from the legs' GPU p50 (median of three repetitions), per-arm means; `--modes` splits a pose whose GPU time alternates between two states | cost legs | `results/cost/` |
| `calib.py` | continuity mask against the model census for one moby class | census `models-*.json`, `tf-<key>.tsv` dumps | stdout |
| `calib_all.py` | the same over every exactly matching moby group | as `calib.py` | `results/calib/calib-all.txt` |
| `handcheck.py` | hand decode of terrain tiledef entries by the game's emit arithmetic against the census decode | census `terrain-*.json` | `results/census/out-<game>-handcheck.txt` |
| `terrain_census.py` | terrain records, spans, orientation, scroll, face and quadrant border classes | census `terrain-*.json`, `scroll-*.json` | `results/census/out-<game>-terrain.txt` |
| `model_census.py` | moby mesh-edge UV continuity, overlapping UV boxes, flat axes | census `models-*.json` | `results/census/out-<game>-models.txt` |
| `model_census.py --holes DIR GAME` | textured faces whose drawn texels hold a transparent one, by class, opaque and blended apart; the port's own count of the same face's UV box compared on every face; the rejected model-table entries by reason (`--holes-selftest` plants a hole) | census `models-*.json`, `vram-*.bin` | stdout, exit 1 on a mismatch or an empty class |
| `scene_bound.py` | the texel bound and edge mask of filtered scene faces against the model's own face data: foreign taps kept, own taps lost, continuous edges whose bit is clear, per class, for the given mask and rule, the four side bits of an engine dump, and the candidate and control forms (`--selftest` synthetic models) | a scene bound dump (`dump`), or census dumps (`models`) | stdout, exit 1 when a class fails or cannot be judged |
| `scene_taps.py` | taps outside the art of the faces a rectangle bounds (reflections, sprites, flame, tracers, drop shadows), kept by the bound word and, the control, without it | `OPENPETE_TF_DUMP` directories | stdout, exit 1 on a foreign tap, a triangle without a rectangle or a silent control |
| `scene_identity.py` | the filtered pixels of blended scene faces against the bilinear mean of what a nearest fragment of each tap leaves, computed per pixel from the drawn triangles, their bound words and the texture memory; needs the present under `3s`, `3sb` (blended faces left out) and `3su` (nearest coverage), and judges the controls `3su` and `3sf` under `--control` | an `OPENPETE_TF_DUMP` file, `vram-*.bin`, captures of one present | stdout, exit 1 on a pixel over the tolerance, 3 on a control that has nothing to miss |
| `holecount.py` | visible pixels of opaque scene faces whose four taps hold solid and transparent texels, by class, as a share of the textured scene pixels, and the pixels a verdict at one half adds and drops; `--control`, `--stock` | `OPENPETE_SCENE_HOLECENSUS` captures | stdout, exit 1 without a marked model pixel |
| `hole_kinds.py` | transparent holes in opaque model faces by width (one texel, a line, wider), and the area, gaps and breaks each keeps under the nearest verdict, one half coverage and the cut that keeps a lone texel's area (`--picture` draws models, `--selftest` planted holes) | census `models-*.json`, `vram-*.bin` | stdout, PNG, exit 1 without a hole |
| `texel_census.py` | texel-space border steps s30, s31, sh and interior per class, texel-31 outliers, scrolled-tile art extent, decode calibration | census `terrain-*.json`, `vram-*.bin`, `vramlate-*.bin`, `calib-*.bin`, `scroll-*.json` | `results/texel/` |
| `border_ramp.py` | ramps of the integer and half-integer shared-border rules per class (`--eq`: equal two-texel window) | as `texel_census.py` | `results/border_ramp/s1.txt`, `s3.txt`, `s1eq.txt` |
| `border_sense.py` | border side and tangential sense shares per class | census `terrain-*.json` | `results/border_ramp/sense-s<n>.txt` |
| `border_shift.py` | integer shared-border rule against the half-integer rule shifted half a texel, far tier | as `texel_census.py` | `results/border_ramp/shift-s1.txt` |

Typical runs (Linux):

```
tools/texfilter/steps.sh STEPS            # STEPS lines: bash tools/texfilter/seam2.sh run spyro-2 A 3 w1 w2 w3 w4
python3 tools/texfilter/score2.py spyro-2 A
python3 scripts/bench/timing_lock.py shared -- \
    tools/texfilter/census_sweep.sh spyro-1 "$TEXFILTER_OUT/census" stone_hill
VBLS=4000 tools/texfilter/census_sweep.sh spyro-3 DIR area:sunrise_spring:1
python3 tools/texfilter/texel_census.py DIR/spyro-2 OUT > out-texel-spyro-2.txt
python3 tools/texfilter/handcheck.py DIR/spyro-1 > out-spyro-1-handcheck.txt
python3 tools/texfilter/terrain_census.py DIR/spyro-1 OUT > out-spyro-1-terrain.txt
python3 tools/texfilter/model_census.py DIR/spyro-1 spyro-1 OUT > out-spyro-1-models.txt
python3 tools/texfilter/border_ramp.py spyro-1 999 --data DIR   # every level
python3 tools/texfilter/border_shift.py spyro-1 6 --data DIR
tools/texfilter/pose_cap.sh build/linux-release DEST f0
CAP_ENV="OPENPETE_TEXFILTER=3" tools/texfilter/pose_cap.sh build/linux-release DEST f3
python3 tools/texfilter/pixdiff.py DEST f0 f3 --engaged
python3 tools/texfilter/cost_table.py; python3 tools/texfilter/cost_table.py --modes ctls3
```

`texel_census.py` uses `TEXEL_JOBS` worker processes (default 6).
Spyro 3 sub-area targets are the area-0 rows of
`games/spyro-3/corpus/areawarp.manifest`.

## Engine variables the tools set

Harness variables (env vars outside the knob registry; each is read once
and an unset variable writes nothing):

- `OPENPETE_TEXFILTER` (`core/renderer/nr/nr_filter.c`
  `tex_filter_from_env`): the terrain cache's texel filter, specialization
  constant 31, the colour stages only. Names (`core/rhi/rhi.h`
  `RHI_TEX_FILTER_*`): `0` nearest; `3` bilinear, half-integer centres,
  taps clamped to the face's drawn texels; `3i` the same clamped to the
  tile's art (a scrolled tile's V wraps over its ring), blended terrain at
  filtered coverage (`terrain_cover.glsl`); `3ic` is `3i` with nearest
  coverage on blended terrain too, the coverage's control; `4i` integer
  centres, unbounded; `4ib` integer centres clamped to the art; `1t`
  half-integer centres, unbounded. The names from `3s` draw terrain as `3i`
  and filter the scene's faces as well: `3s` bounded to the triangle's texels
  or the rectangle of its art, `3sf` unbounded, `3sc`, `3sd` and `3sr`
  controls of the bound, `3su` the control of the coverage of blended faces,
  `3sb` those faces left out, `3sp` a census.
  Every form reads each texel by itself. Cost figures labelled `3st` are of
  today's `3s`; figures labelled `3s` next to a `3st` are of a form that read
  the four palette indices in one gather, drew the same picture and is gone.
  Any other value is ignored with a warning. `--texture-filter
  nearest|bilinear` is the player's setting and selects `0` or `3s`. A run
  starts with, in this order: the flag typed on the command line or in a movie's `.args` sidecar, this variable,
  `texture_filter` in the config file or its `[saved]` block, nearest. A
  live change (menu, overlay, `OPENPETE_LIVE_SWITCH` row `texture-filter`)
  replaces whatever the run started with. Set by `capture.sh`, `win_shot.sh`, `cost.sh` and through
  `CAP_ENV` by `pose_cap.sh`.
- `OPENPETE_TEXFILTER_NBR` (`core/renderer/native_terrain_cache.c`
  `tc_nbr_env`, `games/common/renderer/terrain.c` `tnbr_publish`): the
  neighbour table under a filter (set 4 binding 2), on by default under any
  filter. `0` off: no table, the art bound. `1` taps past an HQ quadrant's
  drawn texels read the sibling quadrant of the same face. `2`
  also across a face edge whose neighbour continues the same
  record in the same frame, and a flat tile's side whose neighbour
  continues the tile. Unset: also across the edge of two quads whose art
  goes on from one record, or frame, to another
  (`games/common/renderer/ground_join.h`), judged over some builds after
  the scene's first table (`ground_judge.h`). `t` the table with every resolve off (the census's
  identity at the art bound). Nothing is built or published at nearest. A
  table is published only when a word of it differs from the last one
  published, whole when its size changed, else the 1 KB parts that differ; the words of an HQ record no 2x2 quad of the scene draws are 0.
- `OPENPETE_TEXFILTER_NBR_CENSUS=1|2` (`games/common/renderer/terrain.c`
  `tnbr_census`): `1` logs a `[tcnbr] publish` line per neighbour-table
  publish (records, sectors, faces, faces with a word, slots, load,
  longest probe, dropped faces, bytes, face pass, its ns, on a whole build
  the ns of its decode, pairing, verdicts and placement, the ns of the
  source blocks and of the publish, the source groups, the ns of the joins'
  slice and the bytes handed over), a `[tcnbr] joins` line when a scene's
  joins between records are shown (its groups, those of its first table,
  the faces joined, the records closed to other tiles, and since the first
  table the builds, their ns and the longest), and a `[tcnbr]
  counts` line every 512 terrain builds, both with the ticks so far
  (`openpete_loop_anchor_ticks`), the builds that reached the table, their
  total ns, the sub-tick and unseen builds refused,
  publishes, whole builds, bytes published, and `avoided`: builds where the
  face pass or a record's words moved and the table equalled the published
  one. `2` also compares, at every build, the face state with a fresh build
  (`[tcnbr] check` where faces' keys outside poly-anim sectors, words, slots
  or used records differ; `index_moved` counts the faces of animated sectors
  that moved under a key that did not, `words_anim` the words among those
  that differ because the state keeps the verdicts of the pose it was built
  at), the published table with the state, and its source blocks, read
  through each face's slot, with blocks made again from the record words and
  the face's own record, edges and joins, and the texels of every judged record
  with those it was judged by (`[tcnbr] pubcheck` where any word differs,
  `src_wrong` counts such a block or `missed` such a record; `pub_checks` and `pub_bad` count
  them).
- `OPENPETE_TEXFILTER_NBR_EMPTY=FROM-TO` (`games/common/renderer/terrain.c`
  `tnbr_held_empty`): from `openpete_frame` FROM up to but not including TO
  the header-only table is published, as when the texture tables lie outside
  main RAM, and every lookup keeps the art bound. The frame is the one of
  the census's `frame=` fields; a screenshot key counts host loop VBLs and
  runs ahead of it.
- `OPENPETE_TEXCENSUS_DIR=<dir>` (`games/common/renderer/terrain.c`
  `terrain_texcensus`, `tcz_*`; `games/common/renderer/render_paths.c`
  `spc_*`): on each level load, 90 canonical builds after the terrain
  table signature changes, writes into `<dir>` `terrain-<level>-<sig>.json`
  (every record's LQ, quadrant, 4x4-cell and split-triangle entries through
  the renderer's decoders, raw words, the orientation table, scroll state,
  every sector's vertices and faces), `models-<level>-<sig>.json` (moby,
  simple-moby and Spyro faceblocks; `bad_models` counts model-table
  entries the game's animated-model test accepts whose leading
  animation-count word is outside 1 to 256, and `bad` lists each as class,
  pointer and that word; a face's last number is the transparent texels of
  its UV box by the renderer's decode, -1 where it has none), `vram-<level>-<sig>.bin`
  (1024x512 16-bit VRAM, little-endian), `calib-<level>-<sig>.bin` (per
  record the far and q0 entry decoded by `texrec_blit32`, a 16-byte header
  and 32x32 RGBA each); 600 builds after, `vramlate-<level>-<sig>.bin`;
  from build 90 on, one scroll sample per build and every 300 samples
  `scroll-<level>-<sig>.json` (accumulator phases seen per scrolled tile);
  and `sprites.tsv` (textured 2D primitives by path, class, span and
  screen relation; every 500 recorded ranges and at exit).
  `census_sweep.sh` sets it with `OPENPETE_HEADLESS_NATIVE=1`.
  Readers: `handcheck.py`, `terrain_census.py` (terrain, scroll),
  `borderclass.py` (terrain, vram), `model_census.py`, `calib.py`,
  `calib_all.py` (models), `texel_census.py`, `border_ramp.py`,
  `border_shift.py` (terrain, vram, vramlate, calib, scroll),
  `border_sense.py` (terrain); no tool here reads `sprites.tsv`.
- `OPENPETE_TF_DUMP=<dir>`, `OPENPETE_TF_DUMP_KEYS=<k,k,...|all>`
  (`core/renderer/native_render.c` `tf_dump`): at each listed feed key,
  `<dir>/tf-<feed key>.tsv`, one row per textured scene triangle with
  columns `t cat mid mord tpx tpy cx cy bpp blend mask flags sx0 sy0 z0 u0
  v0 sx1 sy1 z1 u1 v1 sx2 sy2 z2 u2 v2 tag cbits w0 w1 c0 c1 c2` (`mask` the
  3-bit edge continuity mask, `flags` 1 integer UVs, 2 a moby or player face;
  in hexadecimal the provenance tag, the class bits, the texel-bound words,
  0 0 without one, and the vertex colours). The rows do not depend on
  `OPENPETE_TEXFILTER` but for `w0 w1`, which are 0 unless it covers model
  faces. Read by `calib.py`, `calib_all.py`; `capture.sh`
  passes both through.
- `OPENPETE_TERRAIN_TEXCENSUS=1` to `11` (`core/renderer/native_terrain_cache.c`
  `tc_texcensus`, `tc_pipe`): the retained terrain's colour pipelines draw
  blending off with `1` the texel-filter carrier and tap census
  (`terrain_shade.glsl` `ter_tex_census`; code in R, G, B with B the check
  byte `(R*37 + G*11 + 90) & 255`), `2` its positive control, `3` the
  out-of-block detail, `4` the coverage view
  (`core/rhi/shaders/terrain_cutview.frag`: per pixel the nearest texel's
  class by the stock alpha, cut out, STP half, opaque, and the face's blend
  class), `5` the neighbour census (`terrain_shade.glsl`
  `op_nbr_census_word`: form, record or flat side bits, quadrant,
  neighbour reads by class, scrolled tile, sibling continuity, face fold),
  `6` the same with blended faces discarded (the opaque layer under them),
  `7` the neighbour coverage word (`op_nbr_why_word`: why a face has no
  neighbour form, animated-vertex stage, scrolled, slot found, read,
  blended), `8` the word of `5` with fragments that read no neighbour
  discarded (the last layer drawn that read, under any layers above it),
  `9` or `9:W` the coverage census (`terrain_cover_census.glsl`: word W, 0 to
  15, of each fragment `3i` draws: the taps' classes, weights, coverage, index
  and CLUT addresses, the fog and modulation), `10` the blended layers per
  pixel (each adds 8 to R, one that draws 8 to G; blended faces draw B+F over
  black), `11` the shipped picture with blended faces discarded; `9` to `11`
  are drawn under `OPENPETE_TEXFILTER=3i` and read by `cover_identity.py` and `cover_diff.py`. `1` and `3` are read by `tap_census.py`, `4` by `cutcount.py`,
  `5`, `6` and `8` by `nbrseam.py`. Modes `1` to `3` and `5` to `8` draw with
  the census vertex stages
  (`terrain_*_carrier.vert`, which write `vTexBlock` at nearest too; the
  shipped stages write it only under a filter); `4` reads no `vTexBlock`
  and `9` to `11` read it under a filter alone, so they draw with the shipped
  stages. A build configured with
  `OPENPETE_HARNESS_SHADERS=OFF` (the distribution presets) leaves the
  census stages out and refuses `1` to `3` and `5` to `11` with a log line;
  `OPENPETE_TERRAIN_SECDELTA` refuses `1` to `3` and `5` to `8`.
  Capture with `--render-paths terrain` (`CAP_ARGS` of `pose_cap.sh`) so
  that no other draw carries the check byte.
- `OPENPETE_SCENE_HOLECENSUS=1|2` (`core/rhi/rhi_vulkan.c`
  `rhi_scene_holecensus`): the scene pipelines that draw model faces take the
  census form of their filtered fragment twins
  (`core/rhi/shaders/psx_scene_census.glsl`), `2` its control. Which taps
  count is the filter's own answer (`psx_filter_scene.glsl` `op_sf_counts`),
  so the run needs `OPENPETE_TEXFILTER=3s` and is refused with a log line under
  a filter that covers no model face. The vertex colour carries the class and
  the blend flag instead of a colour. Blended faces and draws are left out,
  and 2D primitives, which no filtered stage draws, carry no code.
  Read by `holecount.py`. A build with `OPENPETE_HARNESS_SHADERS=OFF` holds
  no census stage and refuses it with a log line.
- `OPENPETE_SHOT_SCALE=<n>` (`core/renderer/native_render.c`
  `nr_shot_scale`): capture extent multiplier of a headless capture with no
  reference image (1: 640x448, 2: 1280x896). `capture.sh` (`SCALE`,
  default 2). `--resolution` does not replace it: the native screenshot
  stays at the reference size.
- `OPENPETE_PIPE_CENSUS=2` (`core/rhi/rhi_pipe_census.c`,
  `core/rhi/rhi_vulkan.c`): a `pipe-key:` log line per compiled pipeline
  with its key, stage names, declared constant ids and link kind.
  `pipe_keys.sh` sets it with `OPENPETE_PRECOMPILE_FORCE=1`.

Other engine variables and flags the tools pass:
`OPENPETE_TERRAIN_CACHE_FORCE` (the terrain cache on llvmpipe),
`OPENPETE_CARD_DIR`, `OPENPETE_RENDER_RES_DUMP_BASE` (`win_shot.sh` base
images), `OPENPETE_GPU_TIMERS` (`cost.sh`), `OPENPETE_HEADLESS_NATIVE`,
`--notex` (the untextured mask capture `u` of `capture.sh`).

## Results

| Path | Contents | Producer |
|---|---|---|
| `results/seam2/seam2-<game>-<pin>.tsv` | seam energy per sample and filter | `score2.py` |
| `results/census/out-<game>-{terrain,models,handcheck}.txt` | census summaries; handcheck 0 mismatches | `terrain_census.py`, `model_census.py`, `handcheck.py` |
| `results/texel/out-texel-<game>.txt`, `results/texel/<game>/texel-{borders,uvclass,t31,late,calib}.txt` | texel census tables | `texel_census.py` |
| `results/texel/texel-scroll-aggregate.txt` | per game, the scrolled-tile counts of `texel-scroll.txt`'s aggregate line | `texel_census.py` |
| `results/calib/calib-all.txt` | continuity-mask calibration (five dump sets, 2,666 shared edges, 0 disagreeing) | `calib_all.py` |
| `results/border_ramp/` | `s1.txt`, `s1eq.txt` (every level), `s3.txt` (first 12 levels), `sense-s1..3.txt` (every level), `shift-s1.txt` (first 6 levels) | `border_ramp.py`, `border_sense.py`, `border_shift.py` |
| `results/cost/cost-table.tsv`, `cost-modes-ctls3.txt` | cost table; Sunrise Spring top-down split into its two GPU-time states | `cost_table.py` |

Filter names in recorded tables. The `results/seam2/` columns `1t` and
`3` are the `OPENPETE_TEXFILTER` names above; `2t` is bilinear with integer
centres, unbounded, terrain only (the filter `4i` names); `4` (integer
centres clamped to the drawn texels) and `wrap` (a preview in which the far
tier wraps) are filters `OPENPETE_TEXFILTER` does not offer, and a rerun of
`score2.py` with its default `--vars` writes other columns. The
`results/cost/` arm `1` is bilinear with half-integer centres, unbounded,
on scene and terrain, which `OPENPETE_TEXFILTER` does not offer; arm `3` is
the name above.

`texel-scroll-aggregate.txt` keys, per ring class (`lq` a 32-row V ring,
`hq` any other ring): `entries` scrolled entries; `in-ring`,
`periodic-copy` over every observed accumulator phase, the row past the
last row read lying inside the ring or matching the ring's periodic copy
in VRAM (a third class, `foreign`, has no count in the recorded data);
`read_beyond_own_32_block` and `read_beyond_ring` the entries whose read
rows pass their own 32-row block or the ring.

The recorded `texel-t31.txt` files hold the counts only; the tool also
prints two per-tile lists (the worst 20 and the first 20 constant line-31
tiles), which are not kept. The out-texel tables' last line
(`<game> <seconds>s`) is the runner's timing, not the tool's output.

Not kept, regenerated by the tools: census dumps, the per-entry
`texel-scroll.txt`, `texel-summary.json` and `terrain-borders.json` (JSON
beside the text tables), captures, sheets.
