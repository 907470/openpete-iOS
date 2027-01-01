#!/usr/bin/env bash
# check_mods.sh - the PoC-ladder CI gate (modtest orchestration).
#
# Single-mod rungs declare their own tests in mod.toml [test] blocks and
# run through tools/modtest.py (the identical harness third-party modders
# use). This script adds the CROSS-mod matrix cases that no single
# manifest can express:
#   - chain-duo under both orderings (order IS priority; nesting flips)
#   - observer-neutrality with 4 mods stacked vs the PSX oracle
#   - deps topo-sort / missing-dep UX / dependency-cycle rejection
#   - crash attribution naming the offending mod
#   - decomp promotion: legacy raw alias resolves + warns (churn test)
# plus the tools/modtest.py run over every [test]-block rung.
#
# Usage: tests/harness/check_mods.sh [--game SLUG] [--section NAME]
#        (repo root; ctest mod_ladder_games, mod_ladder_matrix,
#        mod_ladder_timeline, mod_ladder_frames, mod_ladder_bus and
#        mod_ladder_services run one section each)
# Env:   OPENPETE_BIN / OPENPETE_DISC - forwarded to runs + oracle.
#
# Sections (--section; none runs every one in this order):
#   games     runs on every game: the mod SDK and object identity rungs
#             (tests/harness/mods_sdk_rungs.sh), the rungs of the in-tree
#             mods that load on every game (tests/harness/mods_multigame_rungs.sh:
#             lib-and-client, arena-probe, the shutdown hook, the postfx
#             mods, per-game asset roots, [[material]] and [[level]] rows
#             by game), the
#             other-games rungs (tests/harness/mods_games_rungs.sh:
#             requires_games, optional_games and the disc calls against a
#             scratch library), the declarative materials and the table
#             census, each with per-game fixture values; and on Spyro 1 the
#             mod shader rungs.
#   debugflags  the debug-flags row check of the games section alone
#             (ctest mod_ladder_debugflags_<game>); a full run reaches it
#             through games.
#   matrix    Spyro 1 only: the chain-duo matrix, observer-neutrality, crash
#             attribution, decomp promotion, prebuilt objects, the asset and
#             wad overlays, and the [test]-block runner.
#   timeline  Spyro 1 only: the arena canary, rewind keyframes, stream
#             handles, save safety, zip mods, the bug-report bundle's mod
#             walk, live toggle, process handoff and hot reload.
#   frames    Spyro 1 only: the override frame stack across a parked fiber
#             (tests/harness/mods_frame_rungs.sh): base() after a reload of
#             a passed link, base() and crash attribution from a toggle
#             hook, and reload deferral through both reload callers.
#   bus       Spyro 1 only: named buses between mods
#             (tests/harness/mods_bus_rungs.sh): walk order, results,
#             depth, the saved register set, refusals, crash attribution,
#             mod keys, reload identity, runahead and savestate order.
#   services  Spyro 1 only: service tables between mods
#             (tests/harness/mods_svc_rungs.sh): lookup and provider order,
#             replace in place, the entry-only export, keyless refusals, a
#             hot reload, a failed reload and a toggle.
#   prepare   Spyro 1 only: the off-thread prepare of a live enable: a
#             boot-disabled declarative material mod with an empty .build
#             compiles on the prepare worker and enters with no glslang run
#             on the sim thread; a broken shader is skipped with today's
#             log line; a disable in the same tick cancels the pending
#             enable.
#   filters   runs on every game: a mod's texture filters
#             (tests/harness/mods_filter_rungs.sh) over boot, first enable,
#             reload and a mod without C, and the choice while its mod is
#             off, missing, of another game or has a mistake.
#   memory    runs on every game: a picture drawn from mobys and models that
#             a mod keeps in its own memory (tests/harness/mods_memory_rungs.sh).
#   prepare_step  a mod's prepare step at boot
#             (tests/harness/mods_prepare_rungs.sh): cold and warm boots,
#             each input of the key, a killed run and two cold processes on
#             every game; refused calls, disc identities, repair, failures,
#             tools/modtest.py prepare and the launcher's skip and quit on Spyro 1.
#   prepare_session  the same step beside a running game
#             (tests/harness/mods_prepare_session_rungs.sh): scheduled enables and
#             Applies on every game; the player's enable, Cancel, Apply and
#             Rebuild, edits, and a step that does not stop on Spyro 1.
# The last two take one part alone as NAME.PART: prepare_step.boot, .store, .files,
# .tool, .launcher; prepare_session.enable, .apply, .waits, .files, .edits, .optional, .menu,
# .kept. The legs of the other games are in boot and enable.
# No section reads a $WORK file another section writes. matrix and
# timeline use Spyro 1's corpus (its fixtures, level names and golden),
# so under another --game they run nothing.

set -u

# Unattended launcher: silence controller vibration for every run this script
# starts. Vibration ships on by default, which is right for a player and wrong
# for a scripted run - no player uses the pad, and the buzzing shows
# up in no log, so it would never surface on its own. Set here rather than at
# each invocation because this script builds its argument list in more than one
# place, and a flag appended to the wrong one is a silent miss.
# (scripts/fences/rumble_guard.py enforces this.)
export OPENPETE_VIBRATION=0


cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

GAME="$(pg_parse_game "$@")" || exit 64
pg_resolve "$GAME"
SECTION=""
_next=0
for _a in "$@"; do
    if [ "$_next" -eq 1 ]; then SECTION="$_a"; _next=0
    elif [ "$_a" = "--section" ]; then _next=1
    elif [[ "$_a" == --section=* ]]; then SECTION="${_a#--section=}"
    fi
done
case "$SECTION" in
    ""|games|debugflags|matrix|timeline|frames|bus|services|hostctl|prepare|filters|memory) ;;
    prepare_step|prepare_step.boot|prepare_step.store|prepare_step.files|prepare_step.tool|prepare_step.launcher) ;;
    prepare_session|prepare_session.enable|prepare_session.apply|prepare_session.waits|prepare_session.files|prepare_session.edits|prepare_session.optional|prepare_session.menu|prepare_session.kept) ;;
    *) echo "unknown --section '$SECTION' (expected games, debugflags, matrix, timeline, frames, bus, services, hostctl, prepare, filters, memory," \
            "prepare_step[.boot|.store|.files|.tool|.launcher] or prepare_session[.enable|.apply|.waits|.files|.edits|.optional|.menu|.kept])" >&2
       exit 64 ;;
esac
# section_on <name>: true when the run includes that section, or a part of it.
section_on() { [ -z "$SECTION" ] || [ "${SECTION%%.*}" = "$1" ]; }
# part_on <part>: true when the run includes that part of the section it is asked in: a section named alone has them all.
part_on() { [[ "$SECTION" != *.* ]] || [ "${SECTION#*.}" = "$1" ]; }
# Every frame number the rungs pass is the feed key's (--frame-limit,
# --screenshot-on-frame, --state-*-on-frame, OPENPETE_S3_SCAN_POKE). Spyro 1 keys
# on openpete_frame; Spyro 2 and 3 key on openpete_vbl, which counts the boot's
# 573 fast-boot VBLs before the first yield, so a moment written as a Spyro 1
# yield count N is N + KEY0 there.
KEY0=0
case "$PG_GAME" in spyro-2|spyro-3) KEY0=573;; esac

MODS_SRC="$PWD/mods"
WORK="$(mktemp -d /tmp/openpete-modtest.XXXXXX)"
trap 'rm -rf "$WORK"' EXIT

BIN="$PG_BIN"
# Hold the build directory against a build for the whole run (build_lock.sh).
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
op_build_read_lock "$BIN" check-mods || exit 75
DISC="$PG_DISC"
SMOKE_FRAMES="${OPENPETE_MODTEST_FRAMES:-8000}"

# Fixture manifests pin the CURRENT api version (derived from the SDK
# header so an api bump can never silently disable the fixtures).
API_VER="$(sed -n 's/#define OPENPETE_MOD_API_VERSION \([0-9]*\)u/\1/p' \
           core/include/openpete_mod_api.h)"
[ -n "$API_VER" ] || { echo "cannot derive OPENPETE_MOD_API_VERSION" >&2; exit 1; }

fail=0
say()  { printf '\n[modtest] %s\n' "$*"; }
ok()   { printf '[modtest]   PASS: %s\n' "$*"; }
bad()  { printf '[modtest]   FAIL: %s\n' "$*"; fail=1; }

# Compose a fixture mods dir: symlink the named mods, write enabled.txt
# in the given order.
fixture() { # fixture <dir> <mod>...
    local dir="$1"; shift
    mkdir -p "$dir"
    : > "$dir/enabled.txt"
    local m
    for m in "$@"; do
        ln -sfn "$MODS_SRC/$m" "$dir/$m"
        echo "$m" >> "$dir/enabled.txt"
    done
}

# One headless run through pg_capture, which deletes the log and every named
# output before the run and asserts them after, so no leg can read the
# previous leg's capture.
#
# RUN_OUTS (comma-separated) names the files a leg consumes; RUN_TIMEOUT
# overrides the wall-clock ceiling for a leg that loads a level.
run_game() { # run_game <mods_dir> <frames> [extra flags...] -> stdout+stderr
    # NB: --frame-limit is the engine flag; OPENPETE_FRAME_LIMIT is a
    # check_psx_oracle.sh convention, NOT read by the engine itself.
    local dir="$1" frames="$2"
    shift 2
    local log; log="$(mktemp "$WORK/run.XXXXXX.log")"
    local PG_CAPTURE_TIMEOUT="${RUN_TIMEOUT:-300}"
    pg_capture "$log" "${RUN_OUTS:-}" -- \
        --frame-limit "$frames" --mods-dir "$dir" "$@"
    local rc=$?
    cat "$log"
    return $rc
}

# finish: the verdict line and exit status.
finish() {
    echo
    if [ "$fail" -eq 0 ]; then
        echo "[modtest] ALL GREEN"
    else
        echo "[modtest] FAILURES - see above"
    fi
    exit $fail
}

# ══ section games (part 1): per-game fixture set ══════════════════════
if section_on games; then
# shellcheck source=tests/harness/mods_sdk_rungs.sh
source tests/harness/mods_sdk_rungs.sh
# shellcheck source=tests/harness/mods_multigame_rungs.sh
source tests/harness/mods_multigame_rungs.sh
# shellcheck source=tests/harness/mods_games_rungs.sh
source tests/harness/mods_games_rungs.sh
fi

# ── debug-flags: each row of the running game writes once and reads back ──
# The config.toml key `test.apply_tick` queues every row of the running
# game at that tick. The tick hook writes a queued row and clears its bit on
# the first tick that reads the target value back, so a row whose write
# lands logs exactly one write line; a second line for a row means the
# value did not read back. The expected count is the number of rows the
# source table carries for the game less its routine rows (address and
# width 0u), so a new row enters the rung with no edit here; the mod's own
# row count at entry must agree with every row of the game. A routine row
# waits for its level, which the title screen never reaches, and logs no
# write here.
if section_on games || [ "$SECTION" = debugflags ]; then
say "debug-flags: each $PG_GAME row writes once and reads back"
rm -rf "${WORK:?}/dbg"; mkdir -p "$WORK/dbg"
cp -r "$MODS_SRC/debug-flags" "$WORK/dbg/debug-flags"
rm -rf "${WORK:?}/dbg/debug-flags/.build"
echo debug-flags > "$WORK/dbg/enabled.txt"
printf '[test]\napply_tick = 200\n' > "$WORK/dbg/debug-flags/config.toml"
dbg_rows_want="$(grep -cE "^ *\{ \"[^\"]*\", \"$PG_GAME\"," \
    "$MODS_SRC/debug-flags/src/debug_flags.c" || true)"
dbg_routines="$(grep -cE "^ *\{ \"[^\"]*\", \"$PG_GAME\", 0u, 0u," \
    "$MODS_SRC/debug-flags/src/debug_flags.c" || true)"
dbg_want=$((dbg_rows_want - dbg_routines))
out="$(run_game "$WORK/dbg" $((1200 + KEY0)))"
dbg_rows="$(printf '%s\n' "$out" |
    sed -n "s/.*debug-flags: \([0-9]*\) action(s) for $PG_GAME.*/\1/p" | head -1)"
dbg_at="$(printf '%s\n' "$out" |
    grep -cE "mod:debug-flags: .* = [0-9]+ \(was [0-9]+\), tick 200$" || true)"
dbg_all="$(printf '%s\n' "$out" |
    grep -cE "mod:debug-flags: .* = [0-9]+ \(was [0-9]+\), tick [0-9]+$" || true)"
if [ "${dbg_rows:-x}" != "$dbg_rows_want" ]; then
    bad "debug-flags: the mod reports ${dbg_rows:-no} row(s) for $PG_GAME, the table holds $dbg_rows_want"
elif [ "$dbg_at" -ne "$dbg_want" ] || [ "$dbg_all" -ne "$dbg_want" ]; then
    bad "debug-flags: $dbg_at write(s) at tick 200 and $dbg_all in all for $dbg_want row(s)"
elif [ "$dbg_want" -eq 0 ]; then
    ok "debug-flags: the table holds no $PG_GAME row and the mod wrote nothing"
else
    ok "debug-flags: $dbg_want row(s) written at tick 200, each read back on the next tick"
fi
fi

# ══ section matrix: Spyro 1's cross-mod matrix and [test]-block runner ═
if [ "$PG_GAME" = "spyro-1" ] && section_on matrix; then

# ── 1+2. chain-duo matrix (order A,B then B,A) - also observer-neutral ──
say "chain-duo matrix: order [a,b] (b outermost)"
fixture "$WORK/duo1" chain-duo-a chain-duo-b
out="$(run_game "$WORK/duo1" 5000)"
# Later in enabled.txt = higher priority: expect B> A> ... <A <B
seq1="$(printf '%s\n' "$out" | grep -oE 'chain (enter|exit)  ?[<>AB]+' | tr -d ' ' | paste -sd, -)"
if [ "$seq1" = "chainenterB>,chainenterA>,chainexit<A,chainexit<B" ]; then
    ok "nesting B{A{original}} ($seq1)"
else
    bad "unexpected nesting: $seq1"
fi

say "chain-duo matrix: order [b,a] (a outermost)"
fixture "$WORK/duo2" chain-duo-b chain-duo-a
out="$(run_game "$WORK/duo2" 5000)"
seq2="$(printf '%s\n' "$out" | grep -oE 'chain (enter|exit)  ?[<>AB]+' | tr -d ' ' | paste -sd, -)"
if [ "$seq2" = "chainenterA>,chainenterB>,chainexit<B,chainexit<A" ]; then
    ok "nesting A{B{original}} ($seq2)"
else
    bad "unexpected nesting: $seq2"
fi

# ── 2b. --mods overrides enabled.txt (same order-IS-priority rule) ──────
say "--mods override: file says [a,b], flag says [b,a] - flag wins"
fixture "$WORK/duo3" chain-duo-a chain-duo-b
out="$(run_game "$WORK/duo3" 5000 --mods chain-duo-b,chain-duo-a)"
seq3="$(printf '%s\n' "$out" | grep -oE 'chain (enter|exit)  ?[<>AB]+' | tr -d ' ' | paste -sd, -)"
if [ "$seq3" = "chainenterA>,chainenterB>,chainexit<B,chainexit<A" ]; then
    ok "--mods order replaced enabled.txt order ($seq3)"
else
    bad "--mods did not override enabled.txt: $seq3"
fi

# ── 2c. a final line with no trailing newline is still an id ───────────
# Editors that don't append a newline are common, and fgets reports that
# line the same way it reports one that outran the buffer - so the last
# mod the user added used to be dropped with a bogus "exceeds 63
# characters" warning.
say "enabled.txt: last line without a trailing newline still loads"
fixture "$WORK/duo4" chain-duo-a chain-duo-b
printf 'chain-duo-a\nchain-duo-b' > "$WORK/duo4/enabled.txt"
out="$(run_game "$WORK/duo4" 5000)"
seq4="$(printf '%s\n' "$out" | grep -oE 'chain (enter|exit)  ?[<>AB]+' | tr -d ' ' | paste -sd, -)"
if [ "$seq4" = "chainenterB>,chainenterA>,chainexit<A,chainexit<B" ] &&
   ! printf '%s\n' "$out" | grep -q "exceeds 63 characters"; then
    ok "newline-less final id loaded ($seq4)"
else
    bad "newline-less final id dropped or warned: $seq4"
fi

say "--mods \"\": empty list disables every mod"
out="$(run_game "$WORK/duo3" 600 --mods "")"
if printf '%s\n' "$out" | grep -q "none enabled" &&
   ! printf '%s\n' "$out" | grep -q "chain enter"; then
    ok "empty --mods left the run modless"
else
    bad "empty --mods still loaded mods"
fi

# ── 1. observer-neutrality oracle: all log-only mods stacked ────────────
say "observer-neutrality: hello-anchor + raw-probe + chain-duo vs oracle"
fixture "$WORK/observers" hello-anchor raw-probe chain-duo-a chain-duo-b
out="$(scripts/lib/oracle_call.sh "$SMOKE_FRAMES" -- \
        --mods-dir "$WORK/observers" 2>&1)" && oracle=0 || oracle=$?
if (( oracle == 0 )); then
    ok "oracle finds no difference with 4 observer mods enabled"
else
    bad "oracle exit $oracle with observers enabled"
    printf '%s\n' "$out" | scripts/lib/oracle_call.sh --findings
fi
if printf '%s\n' "$out" | grep -q "raw probe #"; then
    ok "raw-probe fired (cpu-context args read)"
else
    bad "raw-probe never fired"
fi
if printf '%s\n' "$out" | grep -q "uses raw-tier addresses"; then
    ok "raw-tier warning printed"
else
    bad "raw-tier warning missing"
fi

# ── 5. crash-dummy: attribution names the offending mod ─────────────────
say "crash-dummy: deliberate segfault must be attributed to the mod"
fixture "$WORK/crash" crash-dummy
out="$(run_game "$WORK/crash" 5000)"; rc=$?
if [ "$rc" -ne 0 ] && [ "$rc" -ne 124 ]; then
    ok "process died from the mod crash (rc=$rc)"
else
    bad "process did not crash (rc=$rc)"
fi
if printf '%s\n' "$out" | grep -q "MOD ATTRIBUTION: .* mod 'crash-dummy'"; then
    ok "crash report names crash-dummy"
else
    bad "attribution line missing"
    printf '%s\n' "$out" | grep -A3 "openpete crash" | head -6
fi

# ── 7. decomp promotion: legacy raw alias resolves + warns (churn test) ─
say "promotion contract: override via legacy raw name of a renamed fn"
mkdir -p "$WORK/aliassrc/alias-probe/src"
printf '[mod]\nid = "alias-probe"\nversion = "0.0.1"\napi = '"$API_VER"'\n' \
    > "$WORK/aliassrc/alias-probe/mod.toml"
cat > "$WORK/aliassrc/alias-probe/src/m.c" <<'EOF'
#include <openpete_mod_api.h>
static const openpete_mod_api_t* A; static openpete_mod_t* S; static int n;
static void fn(CPUState* cpu) {
    if (!n++) A->log(S, OP_MOD_LOG_INFO, "alias override fired");
    A->base(cpu);
}
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    A = api; S = self;
    /* func_8003B9D4 is CollectItem's historical raw name - the alias
     * table must resolve it forever (with a migrate warning). */
    return api->override_name(self, "func_8003B9D4", fn);
}
EOF
mkdir -p "$WORK/alias"
ln -sfn "$WORK/aliassrc/alias-probe" "$WORK/alias/alias-probe"
printf 'alias-probe\n' > "$WORK/alias/enabled.txt"
out="$(run_game "$WORK/alias" 8000)"
if printf '%s\n' "$out" | grep -q "is a legacy raw alias"; then
    ok "legacy-alias warning printed"
else
    bad "legacy-alias warning missing"
fi
if printf '%s\n' "$out" | grep -q "alias override fired"; then
    ok "chain attached through the historical name (promotion-safe)"
else
    bad "alias override never fired"
fi

# ── 7b. prebuilt objects: the ABI descriptor decides what may run ──────
# A binary-only mod (no src/, a prebuilt .build/<game>/<id>.so) is the one path
# compile-on-load cannot rebuild, so it is the path a stale vtable shape
# reaches the engine through. Three objects, compiled by hand against the
# staged SDK: no descriptor at all, a descriptor claiming a newer api, a
# descriptor from before the layout freeze (its calls would land on
# shifted slots), and the SDK's own stub - only the last may run.
say "prebuilt objects: ABI descriptor refuses stale and future objects"
SDK="$(dirname "$BIN")/sdk"
CC_MOD="${OPENPETE_MOD_CC:-cc}"
mkdir -p "$WORK/abisrc"
cat > "$WORK/abisrc/body.c" <<'EOF'
#include <openpete_mod_api.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    api->log(self, OP_MOD_LOG_INFO, "ABI PROBE ENTRY RAN");
    return 0;
}
EOF
cat > "$WORK/abisrc/future.c" <<'EOF'
#include <openpete_mod_api.h>
const openpete_mod_abi_t openpete_mod_abi = {
    OPENPETE_MOD_ABI_MAGIC, OPENPETE_MOD_API_VERSION + 1u,
    (uint32_t)sizeof(openpete_mod_api_t) + 8u };
EOF
cat > "$WORK/abisrc/prefreeze.c" <<'EOF'
#include <openpete_mod_api.h>
const openpete_mod_abi_t openpete_mod_abi = {
    OPENPETE_MOD_ABI_MAGIC, 10u, (uint32_t)sizeof(openpete_mod_api_t) };
EOF
abi_fixture() { # abi_fixture <id> <extra .c or ""> - a binary-only mod dir
    local id="$1" extra="$2"
    local d="$WORK/abi/$id"
    mkdir -p "$d/.build/$PG_GAME"
    printf '[mod]\nid = "%s"\nversion = "0.0.1"\napi = %s\n' "$id" "$API_VER" \
        > "$d/mod.toml"
    # shellcheck disable=SC2086
    "$CC_MOD" -shared -fPIC -O2 -fno-strict-aliasing \
        -I"$SDK/games/$PG_GAME" -I"$SDK" \
        -o "$d/.build/$PG_GAME/$id.so" "$WORK/abisrc/body.c" $extra \
        > "$WORK/abi-$id.cc.log" 2>&1 || bad "abi fixture $id did not compile"
}
abi_fixture abi-none   ""
abi_fixture abi-future "$WORK/abisrc/future.c"
abi_fixture abi-prefreeze "$WORK/abisrc/prefreeze.c"
abi_fixture abi-ok     "$SDK/openpete_mod_abi.c"
printf 'abi-none\nabi-future\nabi-prefreeze\nabi-ok\n' > "$WORK/abi/enabled.txt"
out="$(run_game "$WORK/abi" 600)"
if printf '%s\n' "$out" | grep -q "abi-none: .*carries no ABI descriptor"; then
    ok "no-descriptor object refused"
else
    bad "no-descriptor object was not refused"
fi
if printf '%s\n' "$out" | grep -q "abi-future: .*built for api $((API_VER + 1))"; then
    ok "future-api object refused (names both versions)"
else
    bad "future-api object was not refused"
fi
if printf '%s\n' "$out" | grep -q "abi-prefreeze: .*built for api 10, but the api struct layout changed at api 11"; then
    ok "pre-freeze object refused (layout floor)"
else
    bad "pre-freeze (api 10) object was not refused"
fi
if [ "$(printf '%s\n' "$out" | grep -c "ABI PROBE ENTRY RAN")" = 1 ] &&
   printf '%s\n' "$out" | grep -q "loaded abi-ok"; then
    ok "descriptored object ran, and only it"
else
    bad "entry ran $(printf '%s\n' "$out" | grep -c 'ABI PROBE ENTRY RAN') times (want 1)"
    printf '%s\n' "$out" | grep "mods:" | head -6
fi

# ── 7c. a failed entry leaves nothing registered ───────────────────────
# An entry that installs an override and THEN returns nonzero is disabled
# - and its override must go with it, or a mod the loader reports as
# disabled keeps running code on every tick.
say "failed entry: registrations made before the failure are swept"
mkdir -p "$WORK/failsrc/entry-fails/src"
printf '[mod]\nid = "entry-fails"\nversion = "0.0.1"\napi = %s\n' "$API_VER" \
    > "$WORK/failsrc/entry-fails/mod.toml"
cat > "$WORK/failsrc/entry-fails/src/m.c" <<'EOF'
#include <openpete_mod_api.h>
static const openpete_mod_api_t* A; static openpete_mod_t* S;
static void fn(CPUState* cpu) {
    A->log(S, OP_MOD_LOG_INFO, "ORPHAN OVERRIDE FIRED");
    A->base(cpu);
}
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    A = api; S = self;
    api->override_name(self, "CollectItem", fn);
    return -1; /* registered, then failed */
}
EOF
mkdir -p "$WORK/fail"
ln -sfn "$WORK/failsrc/entry-fails" "$WORK/fail/entry-fails"
printf 'entry-fails\n' > "$WORK/fail/enabled.txt"
out="$(run_game "$WORK/fail" 8000)"
if printf '%s\n' "$out" | grep -q "entry-fails: openpete_mod_entry returned -1"; then
    ok "failed entry reported"
else
    bad "failed entry not reported"
fi
if ! printf '%s\n' "$out" | grep -q "ORPHAN OVERRIDE FIRED"; then
    ok "override registered before the failure never fired"
else
    bad "override from a failed entry is still live"
fi

# ── 8. asset overlay: texture namespace scan + overlay-duel ─────────────
say "asset overlay: mod texture joins the pack (namespace scan)"
fixture "$WORK/tex" hd-single-texture
out="$(run_game "$WORK/tex" 300 \
        --screenshot-on-frame 200 \
        --screenshot-output "$WORK/tex-{n}.png")"
if printf '%s\n' "$out" | grep -q "\[texpack\] + mod hd-single-texture: 1 entry"; then
    ok "mod texture scanned into the replacement pack"
else
    bad "mod texture scan line missing"
    printf '%s\n' "$out" | grep -i texpack | head -3
fi

say "asset overlay: symbolic name binds to content, not to the VRAM rect"
# The title UI atlas and every level's texture page upload to the same
# 512x256 block at VRAM (512,256). The annotation must bind title_ui to
# the atlas content so a level page landing on the rect stays unnamed.
out="$(OPENPETE_TEXPACK_DUMP_REGISTRY=1 RUN_TIMEOUT=600 \
        run_game "$WORK/tex" 3000 --skip-to-level artisans \
        --screenshot-on-frame 2900 \
        --screenshot-output "$WORK/tex7d-{n}.png")"
bound="$(printf '%s\n' "$out" | sed -n 's/.*annotate title_ui: bound to thash=\([0-9a-f]*\).*/\1/p' | head -1)"
if [ -n "$bound" ]; then
    ok "title_ui annotation bound to content $bound"
else
    bad "title_ui annotation never bound (engagement missing)"
    printf '%s\n' "$out" | grep -i "annotate" | head -3
fi
named="$(printf '%s\n' "$out" | grep -c 'asset=title_ui' || true)"
stray="$(printf '%s\n' "$out" | grep 'asset=title_ui' | grep -vc "thash=$bound" || true)"
rect="$(printf '%s\n' "$out" | grep -c '\[texpack\] entry 512,256 512x256' || true)"
if [ "$rect" -ge 1 ] && [ "$stray" -eq 0 ]; then
    ok "after the Artisans load the rect holds $rect entry, $named named title_ui, none with another hash"
else
    bad "title_ui over-claims: rect entries=$rect named=$named other-hash-named=$stray"
    printf '%s\n' "$out" | grep '\[texpack\] entry 512,256' | head -3
fi

say "asset overlay: two mods collide on one asset - last in order wins"
for m in duel-a duel-b; do
    mkdir -p "$WORK/duelsrc/$m/assets/textures"
    printf '[mod]\nid = "%s"\nversion = "0.0.1"\napi = '"$API_VER"'\n' "$m" \
        > "$WORK/duelsrc/$m/mod.toml"
    python3 - "$WORK/duelsrc/$m/assets/textures/title_ui.png" <<'PY'
import sys, zlib, struct
w = h = 8
raw = b''.join(b'\x00' + b'\xff\x00\x00\xff' * w for _ in range(h))
def chunk(t, d):
    return struct.pack('>I', len(d)) + t + d + \
           struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
png = b'\x89PNG\r\n\x1a\n' + \
      chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + \
      chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')
open(sys.argv[1], 'wb').write(png)
PY
done
mkdir -p "$WORK/duel"
ln -sfn "$WORK/duelsrc/duel-a" "$WORK/duel/duel-a"
ln -sfn "$WORK/duelsrc/duel-b" "$WORK/duel/duel-b"
run_duel() { # run_duel -> stdout+stderr (short native-init headless run)
    run_game "$WORK/duel" 300 \
        --screenshot-on-frame 200 \
        --screenshot-output "$WORK/duel-{n}.png"
}
printf 'duel-a\nduel-b\n' > "$WORK/duel/enabled.txt"
out="$(run_duel)"
if printf '%s\n' "$out" | grep -q 'mod duel-b overrides "title_ui" (was mod duel-a)'; then
    ok "later-enabled mod wins the asset (b over a)"
else
    bad "duel resolution wrong for order [a,b]"
    printf '%s\n' "$out" | grep -i texpack | head -3
fi
printf 'duel-b\nduel-a\n' > "$WORK/duel/enabled.txt"
out="$(run_duel)"
if printf '%s\n' "$out" | grep -q 'mod duel-a overrides "title_ui" (was mod duel-b)'; then
    ok "flipping the order flips the winner (a over b)"
else
    bad "duel resolution wrong for order [b,a]"
fi

# ── 8b. asset overlay: sound namespace (assets/sfx/) ─────────────────
# Two declarative mods each ship a symbolic spyroCharge.wav (synthesized
# tones - Spyro charges constantly in the attract demo, gems are never
# collected there). Asserts: a file replaces a keyed voice; last in order
# wins with the same log line the texture namespace prints; flipping the
# order flips the winner. Then the round-trip instrument: a fresh census
# of the disc loaded unmodified must verify bit-identical at every key-on.
say "asset overlay: sound namespace - symbolic replacement + last-wins"
for m in sfxduel-a sfxduel-b; do
    mkdir -p "$WORK/sfxsrc/$m/assets/sfx"
    printf '[mod]\nid = "%s"\nversion = "0.0.1"\napi = '"$API_VER"'\n' "$m" \
        > "$WORK/sfxsrc/$m/mod.toml"
    python3 - "$WORK/sfxsrc/$m/assets/sfx/spyroCharge.wav" "$m" <<'PY'
import math, struct, sys, wave
f = 440.0 if sys.argv[2].endswith('a') else 660.0
rate = 22050; n = int(rate * 0.25)
pcm = b''.join(struct.pack('<h', int(8000 * math.sin(2 * math.pi * f * i / rate))) for i in range(n))
w = wave.open(sys.argv[1], 'wb'); w.setnchannels(1); w.setsampwidth(2); w.setframerate(rate)
w.writeframes(pcm); w.close()
PY
done
mkdir -p "$WORK/sfxduel"
ln -sfn "$WORK/sfxsrc/sfxduel-a" "$WORK/sfxduel/sfxduel-a"
ln -sfn "$WORK/sfxsrc/sfxduel-b" "$WORK/sfxduel/sfxduel-b"
printf 'sfxduel-a\nsfxduel-b\n' > "$WORK/sfxduel/enabled.txt"
out="$(run_game "$WORK/sfxduel" 6000)"
if printf '%s\n' "$out" | grep -q 'mod sfxduel-b overrides "spyroCharge.wav" (was mod sfxduel-a)'; then
    ok "later-enabled mod wins the sound (b over a)"
else
    bad "sound duel resolution wrong for order [a,b]"
    printf '%s\n' "$out" | grep -i sfxpack | head -3
fi
replaced="$(printf '%s\n' "$out" | grep -o '\[sfxpack\].*replaced=[0-9]*' | grep -o 'replaced=[0-9]*' | cut -d= -f2)"
if [ "${replaced:-0}" -ge 1 ]; then
    ok "symbolic spyroCharge.wav replaced a keyed voice (replaced=$replaced)"
else
    bad "no voice was replaced by the sound mod"
    printf '%s\n' "$out" | grep "sfxpack" | head -3
fi
printf 'sfxduel-b\nsfxduel-a\n' > "$WORK/sfxduel/enabled.txt"
out="$(run_game "$WORK/sfxduel" 6000)"
if printf '%s\n' "$out" | grep -q 'mod sfxduel-a overrides "spyroCharge.wav" (was mod sfxduel-b)'; then
    ok "flipping the order flips the sound winner (a over b)"
else
    bad "sound duel resolution wrong for order [b,a]"
fi

# A sound mod enabled mid-level serves in that level. Only a windowed run
# loads a boot-disabled mod (mods_discover), so each leg runs on a private
# Xvfb display, on the flame movie in Artisans: sfxlate boots disabled and
# OPENPETE_MODS_TOGGLE enables it at tick SFXLATE_TICK, after the level's
# sound bank is written and before the level keys birdChirp1, the one sound it
# replaces. The first leg has no other sound file, so the sound table is empty
# at the enable; the control leg boots with a second sound mod, whose
# waterfall.wav nothing in the movie keys, and starts from a non-empty table.
# OPENPETE_SFX_END_LOG names each keyed voice and each SPU write: a leg is
# vacuous unless birdChirp1 was keyed after the enable with no sound bank
# (SFXLATE_BANK_LEN bytes) written between the enable and the exit, since a
# bank write rescans the sound folders by itself. --mute 0, since a muted SPU
# asks for no replacement; OpenAL's null driver keeps the run silent.
SFXLATE_TICK=50
SFXLATE_BANK_LEN=0x7eff0
sfxlate_mod() { # sfxlate_mod <id> <sound name>
    mkdir -p "$WORK/sfxsrc/$1/assets/sfx"
    printf '[mod]\nid = "%s"\nversion = "0.0.1"\napi = '"$API_VER"'\n' "$1" \
        > "$WORK/sfxsrc/$1/mod.toml"
    cp "$WORK/sfxsrc/sfxduel-a/assets/sfx/spyroCharge.wav" "$WORK/sfxsrc/$1/assets/sfx/$2.wav"
}
sfxlate_run() { # sfxlate_run <mods dir> <log>
    local root
    rm -f "$2"
    root="$(op_sandbox_run_root)" && op_sandbox_xdg "$root" || return 1
    op_own_run env OPENPETE_VIBRATION=0 OPENPETE_SANDBOX="$root" OPENPETE_CARD_DIR="$root/cards" \
        "${OP_SANDBOX_XDG_ENV[@]}" ALSOFT_DRIVERS=null OPENPETE_SFX_END_LOG=1 \
        OPENPETE_MODS_TOGGLE="$SFXLATE_TICK:sfxlate:1" \
        timeout -k 10 300 "${OP_XVFB[@]}" \
        "$BIN" --game "$PG_GAME" --no-config --disc "$DISC" --disc-cache 0 --no-card --mute 0 \
            --input-lock --vibration 0 --renderer vk --aspect 4:3 --lod original \
            --bk2 games/spyro-1/bk2/flame.bk2 --skip-to-level artisans --frame-limit 2500 \
            --mods-dir "$1" > "$2" 2>&1
}
sfxlate_leg() { # sfxlate_leg <label> <sound files at exit> [mod enabled at boot]
    local label="$1" want_files="$2" other="${3:-}" dir log after keyed banks line files replaced
    dir="$WORK/sfxlate-leg${other:+-ctl}"; log="$dir.log"
    mkdir -p "$dir"
    : > "$dir/enabled.txt"
    ln -sfn "$WORK/sfxsrc/sfxlate" "$dir/sfxlate"
    if [ -n "$other" ]; then
        ln -sfn "$WORK/sfxsrc/$other" "$dir/$other"
        echo "$other" > "$dir/enabled.txt"
    fi
    sfxlate_run "$dir" "$log"
    after="$(sed -n "/live toggle: sfxlate ENABLED (tick $SFXLATE_TICK)/,\$p" "$log")"
    keyed="$(printf '%s\n' "$after" | grep -c '^\[sfx-attr .* name=birdChirp1\]')"
    banks="$(printf '%s\n' "$after" | grep -c "^\[spu-write .* len=$SFXLATE_BANK_LEN ")"
    line="$(printf '%s\n' "$after" | grep '^\[sfxpack\] files=')"
    files="$(printf '%s' "$line" | grep -o 'files=[0-9]*' | cut -d= -f2)"
    replaced="$(printf '%s' "$line" | grep -o 'replaced=[0-9]*' | cut -d= -f2)"
    local seen="birdChirp1 keyed $keyed time(s) and $banks sound bank(s) written after the enable, replaced=${replaced:-none} files=${files:-none}"
    if [ "$keyed" -lt 1 ] || [ "$banks" -ne 0 ] || [ -z "$line" ]; then
        bad "$label: VACUOUS ($seen)"
    elif [ "$replaced" -ge 1 ] && [ "$files" -eq "$want_files" ]; then
        ok "$label: served before any level load ($seen)"
    else
        bad "$label: not served in the level it was enabled in ($seen)"
    fi
}
say "sound mod enabled mid-level: its sound serves before the next level load"
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
if op_xvfb_set 1024x768; then
    sfxlate_mod sfxlate birdChirp1
    sfxlate_mod sfxlate-other waterfall
    sfxlate_leg "no other sound file loaded" 1
    sfxlate_leg "control, another sound mod loaded" 2 sfxlate-other
else
    echo "[modtest]   SKIP: sound mod enabled mid-level ($OP_XVFB_WHY)"
fi

say "sfx pack round-trip: a fresh census loaded unmodified verifies bit-identical"
if op_own_run timeout -k 10 300 "$BIN" --disc "$DISC" --disc-cache 0 --dump-sfx-pack "$WORK/sfxdump" > "$WORK/sfxdump.log" 2>&1 &&
   grep -q "no_end=0 failed=0" "$WORK/sfxdump.log"; then
    ok "census: $(grep -o 'entries=[0-9]* sources=[0-9]* dumped=[0-9]*' "$WORK/sfxdump.log")"
    mkdir -p "$WORK/nomods"; : > "$WORK/nomods/enabled.txt"
    out="$(OPENPETE_SFXPACK_VERIFY=1 run_game "$WORK/nomods" 6000 --sfxpack-dir "$WORK/sfxdump")"
    line="$(printf '%s\n' "$out" | grep '^\[sfxpack\]')"
    keyed="$(printf '%s' "$line" | grep -o 'keyed=[0-9]*' | cut -d= -f2)"
    vok="$(printf '%s' "$line" | grep -o 'verify_ok=[0-9]*' | cut -d= -f2)"
    vbad="$(printf '%s' "$line" | grep -o 'verify_bad=[0-9]*' | cut -d= -f2)"
    if [ "${keyed:-0}" -ge 1 ] && [ "${vok:-0}" = "${keyed:-1}" ] && [ "${vbad:-1}" = 0 ]; then
        ok "every key-on replaced and verified ($line)"
    else
        bad "round-trip not bit-identical: $line"
    fi
else
    bad "census dump failed"; tail -3 "$WORK/sfxdump.log"
fi

# ── 9. level-segment overlay: CdRead chokepoint ─────────────────────────
say "wad overlay: byte-identical blob - chokepoint provably transparent"
mkdir -p "$WORK/wadsrc/wad-identity/assets/wad"
printf '[mod]\nid = "wad-identity"\nversion = "0.0.1"\napi = '"$API_VER"'\n' \
    > "$WORK/wadsrc/wad-identity/mod.toml"
if python3 tools/extract_wad_entry.py --disc "$DISC" --level 11 \
        --out "$WORK/wadsrc/wad-identity/assets/wad/level11.data.bin" \
        >/dev/null 2>&1; then
    mkdir -p "$WORK/wadid"
    ln -sfn "$WORK/wadsrc/wad-identity" "$WORK/wadid/wad-identity"
    printf 'wad-identity\n' > "$WORK/wadid/enabled.txt"
    out="$(scripts/lib/oracle_call.sh "$SMOKE_FRAMES" -- \
            --mods-dir "$WORK/wadid" 2>&1)" && oracle=0 || oracle=$?
    if printf '%s\n' "$out" | grep -q "wad overlay: level 11 data served from wad-identity"; then
        ok "level-11 (demo 1) data served through the CdRead chokepoint"
    else
        bad "wad overlay never served"
        printf '%s\n' "$out" | grep -i wadmod | head -3
    fi
    if (( oracle == 0 )); then
        ok "byte-identical override is oracle-exact (transparent chokepoint)"
    else
        bad "oracle exit $oracle with the identity blob"
        printf '%s\n' "$out" | scripts/lib/oracle_call.sh --findings
    fi
else
    bad "extract_wad_entry.py failed against $DISC"
fi

say "wad overlay: recoloured blob loads clean (bg-colour patch)"
mkdir -p "$WORK/wadsrc/wad-recolor/assets/wad"
printf '[mod]\nid = "wad-recolor"\nversion = "0.0.1"\napi = '"$API_VER"'\n' \
    > "$WORK/wadsrc/wad-recolor/mod.toml"
if python3 tools/extract_wad_entry.py --disc "$DISC" --level 10 \
        --recolor-bg 255,0,255 \
        --out "$WORK/wadsrc/wad-recolor/assets/wad/level10.data.bin" \
        >/dev/null 2>&1; then
    mkdir -p "$WORK/wadrc"
    ln -sfn "$WORK/wadsrc/wad-recolor" "$WORK/wadrc/wad-recolor"
    printf 'wad-recolor\n' > "$WORK/wadrc/enabled.txt"
    out="$(run_game "$WORK/wadrc" 2600 --skip-to-level 10)"
    if printf '%s\n' "$out" | grep -q "wad overlay: level 10 data served from wad-recolor"; then
        ok "recoloured blob served"
    else
        bad "recoloured blob not served"
    fi
    if printf '%s\n' "$out" | grep -q "openpete-exit: reason=frame-limit"; then
        ok "level loaded and ran clean with the edited blob"
    else
        bad "run did not reach the frame limit with the edited blob"
    fi
else
    bad "extract_wad_entry.py --recolor-bg failed"
fi

# ── 12. [test]-block rungs through the real modtest runner ──────────────
say "[test] blocks via tools/modtest.py (the harness modders run)"
# Every mod that declares a modtest.toml runs, so adding one to a mod is
# all it takes to enter the gate. Sorted under LC_ALL=C so the run order
# is the same on every machine. A mod whose
# assets are derived locally and never committed declares `requires` and
# the runner skips it by name; the runner exits non-zero if the whole
# list executed nothing. MODTEST_JOBS (default 2) is the runner's --jobs:
# rungs run that many at once, each one game process.
modtest_mods=()
while IFS= read -r manifest; do
    modtest_mods+=("$(dirname "$manifest")")
done < <(find mods -mindepth 2 -maxdepth 2 -name modtest.toml | LC_ALL=C sort)
if [ "${#modtest_mods[@]}" -eq 0 ]; then
    bad "no mods/*/modtest.toml found"
elif python3 tools/modtest.py --game "$PG_GAME" --jobs "${MODTEST_JOBS:-2}" \
        "${modtest_mods[@]}"; then
    ok "modtest runner: ${#modtest_mods[@]} [test] blocks green"
else
    bad "modtest runner reported failures"
fi

fi # section matrix

# ══ section timeline: Spyro 1's timeline, save and session rungs ════════
if [ "$PG_GAME" = "spyro-1" ] && section_on timeline; then

# ── 13. arena timeline canary: guest_alloc memory IS timeline state ───
# arena-canary mirrors g_GameTick in a MUTABLE arena block and logs
# DESYNC whenever guest RAM moves back in time without the arena; it also
# holds blocks in the lower DMA-reachable segment and the general pool,
# whose copies of the mirror log DESYNC when a range moves without the
# others. The file load restores all three ranges (64 B mirror plus a
# 4 MiB filler upper, 5 MiB lower, 64 KiB general: 9502784 B). Every
# timeline feature must restore both together: the stress-rewind
# harness, runahead rollback (with the prediction oracle hashing the
# arena), a file save/load, and the reload cases - an Apply that keeps
# the allocation shape replays the row and a pre-Apply file restores;
# an Apply that changes the shape supersedes the row and the pre-Apply
# file is REFUSED. A modset mismatch refuses too.
say "arena canary: mutable arena memory rides rewind / runahead / savestates"
fixture "$WORK/canary" arena-canary
out="$(run_game "$WORK/canary" 7000 --state-stress-rewind 25)"
if printf '%s\n' "$out" | grep -q "arena-canary: armed" && \
   printf '%s\n' "$out" | grep -q "stress-rewind: 1 rollbacks"; then
    ok "canary armed and the harness rolled the timeline back (engaged)"
else
    bad "canary never armed or the stress harness never rolled back"
fi
if printf '%s\n' "$out" | grep -q "arena-canary: pools placed"; then
    ok "canary holds blocks in the upper and lower segments and the general pool"
else
    bad "canary pool blocks missing or placed outside their ranges"
fi
if printf '%s\n' "$out" | grep -q "arena-canary: DESYNC"; then
    bad "stress-rewind: DESYNC - the arena did not roll back with guest RAM"
else
    ok "stress-rewind: arena rolled back with guest RAM (no DESYNC)"
fi
# The window is a loaded level, not the boot/attract window the other
# canary runs use: runahead only speculates while gameplay is live
# (g_Gamestate == GS_Playing and a non-zero level id), and a prediction
# is retired only when the committed timeline reaches the frame it was
# recorded for. Booting to the attract demo reaches gameplay so late
# that the run ends before any prediction retires, so the oracle
# retires zero and the leg proves nothing.
out="$(OPENPETE_RA_PREDICT_CHECK=1 RUN_TIMEOUT=900 \
    run_game "$WORK/canary" 3000 --runahead 1 --skip-to-level 10)"
ra_sum="$(printf '%s\n' "$out" |
          grep -oE '\[ra-predict\] checked=[0-9]+ mismatch=[0-9]+' | tail -1)"
ra_checked="${ra_sum#*checked=}"; ra_checked="${ra_checked%% *}"
ra_mismatch="${ra_sum##*mismatch=}"
# Each arm names the condition that failed: one combined pattern cannot
# distinguish "never speculated" from "predicted wrong", and a window
# that retires no prediction must read as VACUOUS, not as a pass.
if ! printf '%s\n' "$out" | grep -q "runahead: armed"; then
    bad "runahead over the canary: runahead never armed"
elif ! printf '%s\n' "$out" | grep -q "arena-canary: armed"; then
    bad "runahead over the canary: the canary never armed (no gameplay tick)"
elif [ -z "$ra_sum" ]; then
    bad "runahead over the canary: VACUOUS - no [ra-predict] summary; the" \
        "prediction oracle was not armed in this binary"
elif [ "${ra_checked:-0}" -eq 0 ]; then
    bad "runahead over the canary: VACUOUS - the prediction oracle retired" \
        "0 predictions in this window; nothing was compared"
elif [ "${ra_mismatch:-1}" -ne 0 ]; then
    bad "runahead over the canary: prediction oracle mismatch ($ra_sum)"
elif printf '%s\n' "$out" | grep -q "arena-canary: DESYNC"; then
    bad "runahead over the canary: DESYNC - the arena did not roll back" \
        "with guest RAM"
else
    ok "runahead armed over mutable arena memory; prediction oracle exact" \
       "($ra_checked prediction(s) retired, 0 mismatch); no DESYNC"
fi
# The file legs below run in one loaded level's gameplay. A load applies
# only while the game fiber is parked at the psyq_VSync call site its
# state was saved at, and each game state draws through its own VSync
# call, so a save and a load in different game states (the attract
# demo's level changes, the title screen at boot) never meet: the load
# waits 1800 final yields and is refused for the site, before the modset
# and ledger verdicts run. --skip-to-level 10 reaches gameplay near
# --state-save-on-frame 1200 and Spyro then stands idle at one site, so
# every save and load here, with the config Apply at tick 1400 between
# them, shares it.
# A state records the card file each slot holds, and a load is refused
# when no slot of the loading run holds that file; pg_capture gives every
# run a card directory of its own. Every leg that saves or loads a state
# file across runs therefore names one shared directory, CANARY_CARDS.
CANARY_CARDS="$WORK/canary-cards"
mkdir -p "$CANARY_CARDS"
rm -f "$WORK/canary.state"
out="$(run_game "$WORK/canary" 2600 --skip-to-level 10 --card-dir "$CANARY_CARDS" \
        --state-save-on-frame 2000 --state-save-output "$WORK/canary.state")"
if printf '%s\n' "$out" | grep -q "savestate: saved" && [ -e "$WORK/canary.state" ]; then
    ok "file save with mutable arena memory: written"
else
    bad "file save with mutable arena memory failed"
fi
out="$(run_game "$WORK/canary" 3000 --skip-to-level 10 --card-dir "$CANARY_CARDS" \
        --state-load-on-frame 2400 --state-load-input "$WORK/canary.state")"
if printf '%s\n' "$out" | grep -q "arena ledger applied: .* 9502784 B restored" && \
   printf '%s\n' "$out" | grep -q "savestate: loaded" && \
   ! printf '%s\n' "$out" | grep -q "arena-canary: DESYNC"; then
    ok "file load restored the arena with guest RAM (no DESYNC)"
else
    bad "file load: arena not restored, or DESYNC after the load"
fi
fixture "$WORK/canary-ms" double-gems
out="$(run_game "$WORK/canary-ms" 2700 --skip-to-level 10 --card-dir "$CANARY_CARDS" \
        --state-load-on-frame 2200 --state-load-input "$WORK/canary.state")"
if printf '%s\n' "$out" | grep -q "MODSET MISMATCH.*load refused"; then
    ok "modset mismatch: load refused, running state untouched"
else
    bad "modset mismatch was not refused"
fi
# Reload cases need a writable copy: Apply rewrites config.toml.
for v in same diff; do
    rm -rf "$WORK/canary-$v"; mkdir -p "$WORK/canary-$v"
    cp -r "$MODS_SRC/arena-canary" "$WORK/canary-$v/arena-canary"
    rm -rf "$WORK/canary-$v/arena-canary/.build"
    echo arena-canary > "$WORK/canary-$v/enabled.txt"
done
rm -f "$WORK/same.state" "$WORK/diff.state"
out="$(OPENPETE_MODS_CFG_APPLY=1400:arena-canary:slots=4 \
       run_game "$WORK/canary-same" 3300 --skip-to-level 10 --card-dir "$CANARY_CARDS" \
        --state-save-on-frame 2000 --state-save-output "$WORK/same.state" \
        --state-load-on-frame 2800 --state-load-input "$WORK/same.state")"
if printf '%s\n' "$out" | grep -q "arena-canary call #0 replayed" && \
   printf '%s\n' "$out" | grep -q "savestate: loaded" && \
   ! printf '%s\n' "$out" | grep -q "arena-canary: DESYNC"; then
    ok "Apply (same shape): allocation replayed, pre-Apply file restored faithfully"
else
    bad "Apply (same shape): no replay, load refused, or DESYNC"
fi
out="$(OPENPETE_MODS_CFG_APPLY=1400:arena-canary:slots=8 \
       run_game "$WORK/canary-diff" 3300 --skip-to-level 10 --card-dir "$CANARY_CARDS" \
        --state-save-on-frame 2000 --state-save-output "$WORK/diff.state" \
        --state-load-on-frame 2800 --state-load-input "$WORK/diff.state")"
if printf '%s\n' "$out" | grep -q "row #0 superseded" && \
   printf '%s\n' "$out" | grep -q 'entry #0 .* was superseded by a reload .* REFUSING the load'; then
    ok "Apply (changed shape): row superseded, pre-Apply file REFUSED naming the mod and entry"
else
    bad "Apply (changed shape): file written against a superseded row was not refused"
fi
# A file the running mods can never load is refused before the park-site
# wait. Loaded at frame 1000 of the attract run, where the fiber is not
# parked at the files' in-level site, a modset mismatch (canary.state
# under double-gems) and a ledger prefix mismatch (diff.state, saved with
# slots=4, under the slots=8 config the Apply above wrote) are each
# refused at the first final yield: the census counts no park-site
# deferral and 0 final yields waited. A refusal held behind the site wait
# instead logs no verdict within the run and counts the yields it waited.
early_refusal() { # early_refusal <label> <mods_dir> <state> <verdict regex>
    local o
    o="$(run_game "$2" 1500 --card-dir "$CANARY_CARDS" \
        --state-load-on-frame 1000 --state-load-input "$3")"
    local census; census="$(printf '%s\n' "$o" | grep -o 'park site: loads=[0-9]* ([0-9]* final yield(s) waited)')"
    if printf '%s\n' "$o" | grep -q "$4" && \
       [ "$census" = "park site: loads=0 (0 final yield(s) waited)" ] && \
       ! printf '%s\n' "$o" | grep -q "savestate: loaded"; then
        ok "$1 at another park site: refused at once ($census)"
    else
        bad "$1 at another park site: not refused before the site wait (${census:-no census})"
    fi
}
early_refusal "modset mismatch" "$WORK/canary-ms" "$WORK/canary.state" \
    "MODSET MISMATCH.*load refused"
early_refusal "ledger prefix mismatch" "$WORK/canary-diff" "$WORK/diff.state" \
    "arena ledger: row #0 diverges.*REFUSING"

# ── 13b2. the modset tag fixes the mod order ───────────────────────────
# A state records the ordered modset tag ("v2:", the set, "#" and a hash of
# the mods' entry and late-link sequence), since that order decides which
# mod's code runs first. The
# same file loads under the same order, is refused under the same two mods
# reversed with the order named, and, rewritten to the order-free tag a
# file from before the ordered form carries, loads under either order.
state_tag() { # state_tag <state> [<new tag> <out>]: print, or rewrite, the modset tag
    # scripts/lib/state_file.py walks the writer's sections and refuses a
    # state version it does not know, naming the writer.
    python3 - "$@" <<'PY'
import sys
sys.path.insert(0, "scripts/lib")
import state_file
b = open(sys.argv[1], "rb").read()
if len(sys.argv) == 2:
    print(state_file.section(b, "modset-tag").decode())
else:
    out = state_file.replace_section(b, "modset-tag", sys.argv[2].encode())
    open(sys.argv[3], "wb").write(out)
PY
}
say "modset order: a state loads under its own mod order only"
fixture "$WORK/ord-ab" chain-duo-a chain-duo-b
fixture "$WORK/ord-ba" chain-duo-b chain-duo-a
rm -f "$WORK/ord.state" "$WORK/ord-old.state"
out="$(run_game "$WORK/ord-ab" 2600 --skip-to-level 10 --card-dir "$CANARY_CARDS" \
        --state-save-on-frame 2000 --state-save-output "$WORK/ord.state" \
        --state-load-on-frame 2400 --state-load-input "$WORK/ord.state")"
ord_tag="$([ -e "$WORK/ord.state" ] && state_tag "$WORK/ord.state")"
if [[ "$ord_tag" =~ ^v2:chain-duo-a@0\.1\.0\+chain-duo-b@0\.1\.0#[0-9a-f]{16}$ ]] && \
   printf '%s\n' "$out" | grep -q "savestate: loaded"; then
    ok "modset order: saved under [$ord_tag], loaded under the same order"
else
    bad "modset order: tag [${ord_tag:-no file}] or the same-order load failed"
fi
out="$(run_game "$WORK/ord-ba" 2600 --skip-to-level 10 --card-dir "$CANARY_CARDS" \
        --state-load-on-frame 2200 --state-load-input "$WORK/ord.state")"
if printf '%s\n' "$out" | grep -q "MODSET MISMATCH (order).*load refused" && \
   ! printf '%s\n' "$out" | grep -q "savestate: loaded"; then
    ok "modset order: reversed order refused, naming the order"
else
    bad "modset order: reversed order was not refused as an order mismatch"
fi
[ -e "$WORK/ord.state" ] && \
    state_tag "$WORK/ord.state" "chain-duo-a@0.1.0+chain-duo-b@0.1.0" "$WORK/ord-old.state"
out="$(run_game "$WORK/ord-ba" 2600 --skip-to-level 10 --card-dir "$CANARY_CARDS" \
        --state-load-on-frame 2200 --state-load-input "$WORK/ord-old.state")"
if printf '%s\n' "$out" | grep -q "records no order; compared as a set" && \
   printf '%s\n' "$out" | grep -q "savestate: loaded"; then
    ok "modset order: an order-free tag loads as a set under another order"
else
    bad "modset order: the order-free tag was not admitted as a set"
fi
# Without a level data file the tag would be empty: v0.5.0 and v0.5.1, which
# did not count such a mod, wrote the empty tag into a state of header version
# 7. The state made here is given that tag, once as the version this build
# writes, which names such a mod, and once as version 7.
say "modset tag: a mod that counts for its level data alone"
mkdir -p "$WORK/ss-wad/wad-only/assets/wad" "$WORK/ss-wad-off"
printf '[mod]\nid = "wad-only"\nversion = "0.0.1"\ngame = "spyro-1"\napi = %s\nsim_mutative = false\n' \
    "$API_VER" > "$WORK/ss-wad/wad-only/mod.toml"
echo x > "$WORK/ss-wad/wad-only/assets/wad/level10.data.bin"
echo wad-only > "$WORK/ss-wad/enabled.txt"
rm -f "$WORK/wad.state" "$WORK/wad-none.state" "$WORK/wad-old.state"
out="$(run_game "$WORK/ss-wad" 2600 --skip-to-level 10 --card-dir "$CANARY_CARDS" \
        --state-save-on-frame 2000 --state-save-output "$WORK/wad.state" \
        --state-load-on-frame 2400 --state-load-input "$WORK/wad.state")"
wad_tag="$([ -e "$WORK/wad.state" ] && state_tag "$WORK/wad.state")"
if [[ "$wad_tag" =~ ^v2:wad-only@0\.0\.1#[0-9a-f]{16}$ ]] && \
   printf '%s\n' "$out" | grep -q "savestate: loaded" && \
   ! printf '%s\n' "$out" | grep -q "does not name"; then
    ok "level data mod: saved under [$wad_tag], loaded with the mod"
else
    bad "level data mod: tag [${wad_tag:-no file}] or the load with the mod failed"
fi
early_refusal "a state made with a level data mod, without it," "$WORK/ss-wad-off" "$WORK/wad.state" \
    "MODSET MISMATCH (mods).*load refused"
if [ -e "$WORK/wad.state" ]; then
    state_tag "$WORK/wad.state" "" "$WORK/wad-none.state"
    python3 - "$WORK/wad-none.state" "$WORK/wad-old.state" <<'PY'
import sys
sys.path.insert(0, "scripts/lib")
import state_file
b = open(sys.argv[1], "rb").read()
at = state_file.sections(b)["texture-registry"][0]
old = b[:4] + (7).to_bytes(4, "little") + b[8:state_file.header_bytes(7)] + b[state_file.header_bytes(8):at]
state_file.sections(old)
open(sys.argv[2], "wb").write(old)
PY
fi
early_refusal "a state made without a level data mod, with it," "$WORK/ss-wad" "$WORK/wad-none.state" \
    "MODSET MISMATCH (mods).*load refused"
out="$(run_game "$WORK/ss-wad" 2600 --skip-to-level 10 --card-dir "$CANARY_CARDS" \
        --state-load-on-frame 2200 --state-load-input "$WORK/wad-old.state")"
if [ "$(printf '%s\n' "$out" | grep -c "modset tag \[\] does not name wad-only")" = 1 ] && \
   printf '%s\n' "$out" | grep -q "savestate: loaded"; then
    ok "level data mod: an old state whose tag lacks it loads, and one line names the mod"
else
    bad "level data mod: an old state whose tag lacks it was refused, or the line is missing"
fi

# ── 13c. rewind keyframes share arena pages ─────────────────────────────
# A rewind keyframe stores the arena as reference-counted 4 KiB pages: a
# full copy at the keyframe, then a compare against the newest other valid
# keyframe, sliced over the ticks before the next one, that shares equal
# pages. Rung 13's --state-stress-rewind never enters the keyframe ring,
# so these legs drive --rewind with a held key over arena-canary (9.5 MB
# used, mostly static) and read the ring's exit counters (`rewind: arena
# pages:`). OPENPETE_REWIND_HOLD_PHASE starts the hold at a fixed VBL
# after a keyframe: 0 is the keyframe's own iteration, whose seek restores
# fully compared keyframes only; 10 restores the newest keyframe while its
# compare is still running, then discards that compare when the seek moves
# behind it. Every leg also requires no canary DESYNC.
say "rewind keyframes: arena pages shared, restores exact"
rw_field() { # rw_field <log text> <counter name> -> value (empty when absent)
    printf '%s\n' "$1" | grep -o "rewind: arena pages: .*" | tail -1 |
        grep -oE "(^| )$2=[0-9]+" | tail -1 | sed 's/.*=//'
}
rw_hold_leg() { # rw_hold_leg <label> <phase> <pending-restore check: zero|nonzero>
    local o sh rs pr dc
    o="$(OPENPETE_REWIND_HOLD_PHASE=$2 RUN_TIMEOUT=900 run_game "$WORK/canary" 3400 \
        --skip-to-level 10 --rewind 30 --rewind-hold 2200:40)"
    sh="$(rw_field "$o" shared)"; rs="$(rw_field "$o" restores)"
    pr="$(rw_field "$o" pending-restores)"; dc="$(rw_field "$o" discarded)"
    if ! printf '%s\n' "$o" | grep -q "hold phase met" || \
       ! printf '%s\n' "$o" | grep -q "hold 40/40"; then
        bad "$1: VACUOUS - the hold never started at its phase or never finished"
    elif [ "${sh:-0}" -eq 0 ] || [ "${rs:-0}" -eq 0 ]; then
        bad "$1: VACUOUS - shared=${sh:-none} restores=${rs:-none}"
    elif printf '%s\n' "$o" | grep -q "arena-canary: DESYNC"; then
        bad "$1: DESYNC after a keyframe restore"
    elif [ "$3" = zero ] && [ "${pr:-1}" -ne 0 ]; then
        bad "$1: the hold restored a partly compared keyframe (pending-restores=$pr)"
    elif [ "$3" = nonzero ] && { [ "${pr:-0}" -eq 0 ] || [ "${dc:-0}" -eq 0 ]; }; then
        bad "$1: VACUOUS - pending-restores=${pr:-none} discarded=${dc:-none}"
    else
        ok "$1: shared=$sh restores=$rs pending-restores=$pr discarded=$dc, no DESYNC"
    fi
}
rw_hold_leg "hold on a keyframe iteration" 0 zero
rw_hold_leg "hold 10 VBLs after a keyframe" 10 nonzero
# --rewind 1 holds two keyframes, so each new keyframe overwrites the
# other slot's predecessor; the hold runs back past the oldest. A compare
# target is never pending, invalid, or newer than the new keyframe.
o="$(OPENPETE_REWIND_HOLD_PHASE=10 RUN_TIMEOUT=900 run_game "$WORK/canary" 3400 \
    --skip-to-level 10 --rewind 1 --rewind-hold 2200:120)"
cb="$(rw_field "$o" compares)"; pt="$(rw_field "$o" pending-target)"
bt="$(rw_field "$o" bad-target)"; nt="$(rw_field "$o" no-target)"
if [ "${cb:-0}" -eq 0 ] || [ -z "$pt" ] || [ -z "$bt" ]; then
    bad "--rewind 1: VACUOUS - compares=${cb:-none}"
elif [ "$pt" -ne 0 ] || [ "$bt" -ne 0 ]; then
    bad "--rewind 1: compared against a pending ($pt) or dropped/overwritten ($bt) slot"
elif printf '%s\n' "$o" | grep -q "arena-canary: DESYNC"; then
    bad "--rewind 1: DESYNC after a keyframe restore"
else
    ok "--rewind 1 + hold past the oldest: compares=$cb no-target=$nt pending-target=0 bad-target=0"
fi
# Turning rewind off through the live knob releases the page store.
o="$(OPENPETE_REWIND_OFF_AT=3000 RUN_TIMEOUT=900 run_game "$WORK/canary" 3400 \
    --skip-to-level 10 --rewind 30)"
rel="$(printf '%s\n' "$o" | grep -oE 'page store [0-9]+ slab\(s\) \([0-9]+ MiB\) unmapped; RSS [0-9]+ -> [0-9]+' | tail -1)"
if [ -z "$rel" ]; then
    bad "rewind off: no page-store release line"
else
    slabs="$(printf '%s' "$rel" | sed -E 's/page store ([0-9]+) .*/\1/')"
    rss0="$(printf '%s' "$rel" | sed -E 's/.*RSS ([0-9]+) -> .*/\1/')"
    rss1="$(printf '%s' "$rel" | sed -E 's/.*-> ([0-9]+)$/\1/')"
    if [ "$slabs" -gt 0 ] && [ $((rss0 - rss1)) -ge $((slabs * 2048 * 9 / 10)) ]; then
        ok "rewind off: $slabs slab(s) unmapped, RSS $rss0 -> $rss1 KiB"
    else
        bad "rewind off: RSS did not fall by the store ($rel)"
    fi
fi
# A file load replaces the timeline and clears the ring; the keyframes
# taken after it compare and restore the loaded arena bytes.
o="$(OPENPETE_REWIND_HOLD_PHASE=10 RUN_TIMEOUT=900 run_game "$WORK/canary" 3600 \
    --skip-to-level 10 --rewind 30 --card-dir "$CANARY_CARDS" \
    --state-load-on-frame 2400 --state-load-input "$WORK/canary.state" \
    --rewind-hold 3000:40)"
sh="$(rw_field "$o" shared)"; rs="$(rw_field "$o" restores)"
if ! printf '%s\n' "$o" | grep -q "savestate: loaded" || [ "${rs:-0}" -eq 0 ] || \
   [ "${sh:-0}" -eq 0 ]; then
    bad "rewind across a file load: VACUOUS - load, restores=${rs:-none} or shared=${sh:-none} missing"
elif printf '%s\n' "$o" | grep -q "arena-canary: DESYNC"; then
    bad "rewind across a file load: DESYNC after a keyframe restore"
else
    ok "rewind across a file load: restores=$rs shared=$sh, no DESYNC"
fi

# ── 13b. stream handles: every 21-bit field reader resolves handles ───
# vstream-rehandle rewrites EVERY animated model's frame words in the level
# to stream handles - mode 1 bound to the streams in place, mode 2 bound to
# arena copies (the total-conversion shape). The rendered frame must equal
# stock byte-for-byte: the readers are the 22 substituted sites plus the
# native walks, so a pixel difference is a reader that resolved a handle
# differently from an address. Engagement: the census line must show
# handle resolutions and no unresolved field.
say "stream handles: rehandled level renders pixel-identical to stock"
SHOT_FRAME=2800
for v in stock mode1 mode2; do
    rm -rf "$WORK/vh-$v"; mkdir -p "$WORK/vh-$v"
    : > "$WORK/vh-$v/enabled.txt"
done
cp -r "$MODS_SRC/vstream-rehandle" "$WORK/vh-mode1/vstream-rehandle"
cp -r "$MODS_SRC/vstream-rehandle" "$WORK/vh-mode2/vstream-rehandle"
rm -rf "$WORK"/vh-mode*/vstream-rehandle/.build
echo vstream-rehandle > "$WORK/vh-mode1/enabled.txt"
echo vstream-rehandle > "$WORK/vh-mode2/enabled.txt"
printf 'mode = 2\n' > "$WORK/vh-mode2/vstream-rehandle/config.toml"
vh_run() { # vh_run <variant> -> log on stdout; the native capture lands
           # at $WORK/vh-<variant>-vk.png (the renderer suffixes its variant)
    rm -f "$WORK/vh-$1-vk.png"
    run_game "$WORK/vh-$1" 3000 --skip-to-level stone_hill \
        --screenshot-on-frame $SHOT_FRAME --screenshot-native-only \
        --screenshot-output "$WORK/vh-$1.png"
}
out_stock="$(vh_run stock)"
out_m1="$(vh_run mode1)"
out_m2="$(vh_run mode2)"
if [ -s "$WORK/vh-stock-vk.png" ] && [ -s "$WORK/vh-mode1-vk.png" ] && [ -s "$WORK/vh-mode2-vk.png" ]; then
    ok "three captures written"
else
    bad "a capture is missing (stock/mode1/mode2)"
fi
for v in m1 m2; do
    eval "o=\$out_$v"
    if printf '%s\n' "$o" | grep -q "vstream-rehandle: level rehandled" && \
       printf '%s\n' "$o" | grep -qE "\[vstream\] stock=[0-9]+ handle=[1-9][0-9]* unresolved=0 "; then
        ok "$v: level rehandled; handle resolutions counted, none unresolved"
    else
        bad "$v: fixture never engaged, or a field resolved to nothing"
    fi
done
if [ ! -s "$WORK/vh-stock-vk.png" ] || [ ! -s "$WORK/vh-mode1-vk.png" ]; then
    bad "mode 1 (handles in place): not compared (a capture is missing)"
elif cmp -s "$WORK/vh-stock-vk.png" "$WORK/vh-mode1-vk.png"; then
    ok "mode 1 (handles in place): pixel-identical to stock"
else
    bad "mode 1 (handles in place): DIFFERS from stock"
fi
if [ ! -s "$WORK/vh-stock-vk.png" ] || [ ! -s "$WORK/vh-mode2-vk.png" ]; then
    bad "mode 2 (streams in the arena): not compared (a capture is missing)"
elif cmp -s "$WORK/vh-stock-vk.png" "$WORK/vh-mode2-vk.png"; then
    ok "mode 2 (streams in the arena): pixel-identical to stock"
else
    bad "mode 2 (streams in the arena): DIFFERS from stock"
fi

# Spyro's per-tick update (func_80048D10) reads the vertex stream his
# current frame word names to place the flame origin, a gameplay-read
# vector that no capture shows. flame-origin-probe logs that origin on
# every flame tick of flame.bk2; with every frame word rehandled in place
# (vstream-rehandle mode 1) each logged origin must equal the stock run's.
# A reader that takes a handle for an address reads the kernel area and
# moves the origin; the vstream census cannot see such a read, since it
# never reaches the resolver.
say "stream handles: the flame origin read through a rehandled Spyro frame"
for v in stock rh; do
    rm -rf "${WORK:?}/fo-$v"; mkdir -p "$WORK/fo-$v"
    cp -r "$MODS_SRC/flame-origin-probe" "$WORK/fo-$v/flame-origin-probe"
    rm -rf "${WORK:?}/fo-$v/flame-origin-probe/.build"
done
cp -r "$MODS_SRC/vstream-rehandle" "$WORK/fo-rh/vstream-rehandle"
rm -rf "${WORK:?}/fo-rh/vstream-rehandle/.build"
echo flame-origin-probe > "$WORK/fo-stock/enabled.txt"
printf 'vstream-rehandle\nflame-origin-probe\n' > "$WORK/fo-rh/enabled.txt"
fo_origins() { # fo_origins <log text> -> one "call=N origin=(x, y, z)" line per flame tick
    printf '%s\n' "$1" | grep -o "flame-origin-probe: call=[0-9]* origin=([-0-9, ]*)"
}
out_fs="$(run_game "$WORK/fo-stock" 3000 --bk2 games/spyro-1/bk2/flame.bk2 \
    $(cat games/spyro-1/bk2/flame.bk2.args))"
out_fr="$(run_game "$WORK/fo-rh" 3000 --bk2 games/spyro-1/bk2/flame.bk2 \
    $(cat games/spyro-1/bk2/flame.bk2.args))"
fo_s="$(fo_origins "$out_fs")"; fo_r="$(fo_origins "$out_fr")"
fo_n="$(printf '%s\n' "$fo_s" | grep -c "origin=")"
if [ "${fo_n:-0}" -eq 0 ] || \
   ! printf '%s\n' "$out_fr" | grep -q "vstream-rehandle: level rehandled" || \
   ! printf '%s\n' "$out_fr" | grep -qE "\[vstream\] stock=[0-9]+ handle=[1-9][0-9]* unresolved=0 "; then
    bad "flame origin: VACUOUS - ${fo_n:-0} flame ticks, or the rehandle never engaged"
elif [ "$fo_s" = "$fo_r" ]; then
    ok "flame origin: $fo_n flame ticks, rehandled origins equal stock"
else
    bad "flame origin: rehandled origins DIFFER from stock (first: $(diff <(printf '%s\n' "$fo_s") <(printf '%s\n' "$fo_r") | grep -m1 '^>'))"
fi

# ── 13d. texture_register from a mod-started thread ────────────────────
# texture-thread-probe registers a 256x256 magenta image as mod texture
# 0x7E01 from a thread it starts at entry, and its install-pass post-hook
# points every textured face of the wooden chest (class 194) at that id.
# The control leg (register = false) leaves the faces selecting an id
# nobody registered, which the renderer draws as nothing. The pose frames
# the stone_hill wooden chest at (125952, 118374). Engagement is the
# engine's own "first drawn" line; the native capture must hold magenta
# chest pixels with the registration and none without (stone_hill has
# no magenta of its own: the control counts 0).
say "texture_register: a thread-registered texture draws on the faces selecting it"
for v in on off; do
    rm -rf "${WORK:?}/tr-$v"; mkdir -p "$WORK/tr-$v"
    cp -r "$MODS_SRC/texture-thread-probe" "$WORK/tr-$v/texture-thread-probe"
    rm -rf "${WORK:?}/tr-$v/texture-thread-probe/.build"
    echo texture-thread-probe > "$WORK/tr-$v/enabled.txt"
done
printf 'register = false\n' > "$WORK/tr-off/texture-thread-probe/config.toml"
tr_run() { # tr_run <variant> -> log on stdout; capture at $WORK/tr-<variant>-vk.png
    rm -f "${WORK:?}/tr-$1-vk.png"
    run_game "$WORK/tr-$1" 2300 --skip-to-level stone_hill \
        --freecam-pose "pos=(124900, 118374, 21500) yaw=0 pitch=150" \
        --screenshot-on-frame 2200 --screenshot-native-only \
        --screenshot-output "$WORK/tr-$1.png"
}
magenta_px() { # magenta_px <png> -> count of strongly magenta pixels
    python3 - "$1" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB")
print(sum(1 for r, g, b in im.getdata() if r >= 96 and b >= 96 and 3 * g < min(r, b)))
PY
}
out_on="$(tr_run on)"
out_off="$(tr_run off)"
if printf '%s\n' "$out_on" | grep -q "texture-thread-probe: registered from the mod's thread" && \
   printf '%s\n' "$out_on" | grep -q "texture: id 0x7e01 first drawn (owner texture-thread-probe)" && \
   printf '%s\n' "$out_on" | grep -qE "texture-thread-probe: [1-9][0-9]* chest faces select 0x7e01"; then
    ok "registered from the thread; chest faces retargeted; renderer resolved the id"
else
    bad "thread registration, face retarget or the renderer's resolve never engaged"
fi
if printf '%s\n' "$out_off" | grep -q "texture: id 0x7e01 first drawn"; then
    bad "control leg resolved an id nobody registered"
fi
if [ -s "$WORK/tr-on-vk.png" ] && [ -s "$WORK/tr-off-vk.png" ]; then
    n_on="$(magenta_px "$WORK/tr-on-vk.png")"
    n_off="$(magenta_px "$WORK/tr-off-vk.png")"
    if [ "${n_on:-0}" -gt 0 ] && [ "${n_off:-1}" -eq 0 ]; then
        ok "magenta chest pixels: $n_on registered, $n_off control"
    else
        bad "magenta chest pixels: ${n_on:-?} registered, ${n_off:-?} control (want >0 and 0)"
    fi
else
    bad "a texture_register capture is missing"
fi

# supercharge-anywhere injects a captured Spyro animation whose frame words
# are halved-encoding fields: capture on a ramp level, then inject on a
# level without one - every frame word must carry a handle.
say "stream handles: supercharge injection carries halved-encoding handles"
rm -rf "$WORK/sc"; mkdir -p "$WORK/sc"
cp -r "$MODS_SRC/supercharge-anywhere" "$WORK/sc/supercharge-anywhere"
rm -rf "$WORK/sc/supercharge-anywhere/.build" "$WORK/sc/supercharge-anywhere/data"
echo supercharge-anywhere > "$WORK/sc/enabled.txt"
# The user's config.toml may ship the force switched off; the injection
# only runs while it is on.
printf 'start_enabled = true\n' > "$WORK/sc/supercharge-anywhere/config.toml"
out="$(run_game "$WORK/sc" 3000 --skip-to-level tree_tops)"
if printf '%s\n' "$out" | grep -q "captured authentic anim-45"; then
    ok "ramp level: authentic animation captured"
else
    bad "ramp level: no capture"
fi
out="$(OPENPETE_VSTREAM_FATAL=1 run_game "$WORK/sc" 3500 --skip-to-level stone_hill)"
if printf '%s\n' "$out" | grep -qE "[0-9]+ frame words carry stream handles" && \
   printf '%s\n' "$out" | grep -q "openpete-exit: reason=frame-limit"; then
    ok "injected animation: frame words carry handles; run clean with unresolved fatal"
else
    bad "injected animation did not carry handles, or the run aborted"
fi

# ── 14. per-save modset tags: the save-record file replaces .modset ────
# Spyro 1 has a game save descriptor, so each save's snapshot in
# The card's .modsave carries the modset tag ("id@ver+...", non-mutative mods
# excluded) and the card-level <card>.modset is neither read nor written.
# A session that never saves writes no sidecar. --adopt-saves gives the
# newest snapshot of every non-empty save the running tag at the first
# card access (the load recording's title menu); its log line names the
# tag, which the derivation checks read. The adopt runs use the load recording's card (one save, record 0)
# and a sidecar tagged "other-mod@9.9" (modsave_card.py make-modsave).
say "save safety: per-save modset tags in the save-record file"
CARDS="$WORK/cards"; mkdir -p "$CARDS"
CARD_PY="$PWD/tests/harness/modsave_card.py"
SAVE_CARD="$PWD/games/spyro-1/bk2/load-title.bk2.mcr"
fixture "$WORK/ss-gems" double-gems
fixture "$WORK/ss-observer" hello-anchor
mc_run() { # mc_run [extra flags...] -> stdout+stderr
    local log; log="$(mktemp "$WORK/mc.XXXXXX.log")"
    local -a PG_CAPTURE_ENV=(OPENPETE_CARD_DIR="$CARDS")
    local PG_CAPTURE_TIMEOUT=120
    pg_capture "$log" "" -- --frame-limit "${MC_FRAMES:-300}" "$@"
    cat "$log"
}
# The title reads the card only once the menu opens: the load recording
# reaches that read by VBL 900. Its .args name the committed card, so the
# scratch card is passed after the splice.
mc_card_run() { MC_FRAMES=900 mc_run --bk2 "$PWD/games/spyro-1/bk2/load-title.bk2" --card1 "$CARDS/card1.mcr" "$@"; }
mc_adopt_card() { # fresh card with one save and a sidecar tagged other-mod@9.9
    rm -f "${CARDS:?}/card1.mcr" "${CARDS:?}/card1.mcr.modset" "${CARDS:?}/card1.modsave"
    cp "$SAVE_CARD" "$CARDS/card1.mcr"
    python3 "$CARD_PY" make-modsave "$CARDS/card1.mcr" "$CARDS/card1.modsave" "other-mod@9.9" >/dev/null
}
out="$(mc_run)"
if [ ! -e "$CARDS/card1.mcr.modset" ] && [ ! -e "$CARDS/card1.modsave" ] && \
   ! printf '%s\n' "$out" | grep -q "memcard.*modset"; then
    ok "vanilla + fresh dir: silent, no sidecar"
else
    bad "vanilla fresh-dir run warned or created a sidecar"
fi
cp "$SAVE_CARD" "$CARDS/card1.mcr"
echo "other-mod@9.9" > "$CARDS/card1.mcr.modset"
out="$(mc_card_run --mods-dir "$WORK/ss-gems")"
if ! printf '%s\n' "$out" | grep -q "modset MISMATCH\|holds VANILLA\|written under a modset" && \
   [ "$(cat "$CARDS/card1.mcr.modset")" = "other-mod@9.9" ] && \
   printf '%s\n' "$out" | grep -q "loaded card 0"; then
    ok "card-level .modset neither checked nor rewritten (card accessed)"
else
    bad "the card-level .modset path still runs on a game with save records, or the card was never accessed"
fi
if [ ! -e "$CARDS/card1.modsave" ]; then
    ok "a session that never saves writes no save-record file"
else
    bad "a save-record file was written without a save"
fi
mc_adopt_card
out="$(mc_card_run --mods-dir "$WORK/ss-gems" --adopt-saves)"
if printf '%s\n' "$out" | grep -q 'saves adopted under modset "double-gems@' && \
   python3 "$CARD_PY" modsave "$CARDS/card1.modsave" | grep -q 'tag "double-gems@'; then
    ok "--adopt-saves: the save's snapshot re-tagged + sidecar rewritten"
else
    bad "adopt flow failed (log or sidecar content)"
fi
mc_adopt_card
out="$(mc_card_run --mods-dir "$WORK/ss-observer" --adopt-saves)"
if printf '%s\n' "$out" | grep -q 'saves adopted under modset "vanilla"'; then
    ok "observer-only modset adopts as vanilla (non-mutative excluded from tag)"
else
    bad "observer-only adopt did not tag vanilla (non-mutative exclusion broken?)"
fi

# Whether a mod joins the tag is DERIVED when the manifest is silent: a
# mod that loads no code object still changes gameplay if it claims a
# level slot. Contrast two mods of the identical shape (declarative, no
# .so, no sim_mutative key) whose only difference is [[level]] - the
# level mod must be tagged and the asset mod must not.
mkdir -p "$WORK/ss-level/level-only"
printf '[mod]\nid = "level-only"\nversion = "0.0.1"\ngame = "spyro-1"\napi = %s\n\n[[level]]\nname = "Level Only"\nfiles = "level_only"\ndonor = "dark_hollow"\n' \
    "$API_VER" > "$WORK/ss-level/level-only/mod.toml"
echo level-only > "$WORK/ss-level/enabled.txt"
fixture "$WORK/ss-assets" music-swap
mc_adopt_card
out="$(mc_card_run --mods-dir "$WORK/ss-level" --adopt-saves)"
if printf '%s\n' "$out" | grep -q 'saves adopted under modset "level-only@'; then
    ok "custom-level mod joins the tag (derived mutative without code)"
else
    bad "level mod absent from the tag - the [[level]] derivation broke"
fi
mc_adopt_card
out="$(mc_card_run --mods-dir "$WORK/ss-assets" --adopt-saves)"
if printf '%s\n' "$out" | grep -q 'saves adopted under modset "vanilla"'; then
    ok "asset-only mod stays out of the tag (derived non-mutative)"
else
    bad "asset-only mod joined the tag"
fi
# A level data file reaches guest RAM without code: its mod is tagged also
# when the manifest declares sim_mutative = false. Rung 13b2 made the mod.
mc_adopt_card
out="$(mc_card_run --mods-dir "$WORK/ss-wad" --adopt-saves)"
if printf '%s\n' "$out" | grep -q 'saves adopted under modset "wad-only@' &&
   [ "$(printf '%s\n' "$out" | grep -c 'wad-only: sim_mutative = false does not hold')" = 1 ]; then
    ok "a mod with level data joins the tag against its declaration, with one line"
else
    bad "a mod with level data is not in the tag, or the line about its declaration is missing"
fi
rm -f "${CARDS:?}/card1.mcr" "${CARDS:?}/card1.mcr.modset" "${CARDS:?}/card1.modsave"

# ── 15. zip mods: folder or zip, identical (build + load) ───────────────
# hello-anchor zipped, dropped as <id>.zip, loads end-to-end (unpack ->
# content-hash-cached compile -> dlopen); a second boot reuses both
# caches (no re-extract, no recompile).
say "zip mods: <id>.zip unpack + content-hash caches"
mkdir -p "$WORK/zipmods"
python3 - "$WORK/zipmods/hello-anchor.zip" <<'PYEOF'
import sys, zipfile, os
with zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED) as z:
    z.write('mods/hello-anchor/mod.toml', 'mod.toml')
    for root, dirs, files in os.walk('mods/hello-anchor/src'):
        for f in files:
            p = os.path.join(root, f)
            z.write(p, os.path.relpath(p, 'mods/hello-anchor'))
PYEOF
echo hello-anchor > "$WORK/zipmods/enabled.txt"
out="$(run_game "$WORK/zipmods" 100)"
if printf '%s\n' "$out" | grep -q "unpacked 2 files from hello-anchor.zip" &&
   printf '%s\n' "$out" | grep -q "loaded hello-anchor"; then
    ok "zip mod unpacked + loaded"
else
    bad "zip mod failed to unpack/load"
fi
out="$(run_game "$WORK/zipmods" 100)"
if ! printf '%s\n' "$out" | grep -qE "unpacked [0-9]+ file|: compiling " &&
   printf '%s\n' "$out" | grep -q "loaded hello-anchor"; then
    ok "second boot: both caches hit (no re-extract, no recompile)"
else
    bad "zip/build caches missed on the second boot"
fi

# ── 15a. copies of one mod ───────────────────────────────────────────────
# Boot 1, without enabled.txt: a folder beside its own zip (the folder loads,
# once); three copies under different names with one manifest id (the highest
# version loads, which is neither the first nor the last); two mods below api 13
# and one above that share an id (the two load side by side, the third is
# refused); a copy whose manifest has no version, listed later than one whose
# version is empty (the manifest is refused, and the other loads). Boot 2: enabled.txt names one mod twice, and its last place counts.
say "copies of one mod"
copy_of() { # copy_of <folder> <id> <version> <api>
    mkdir -p "$WORK/copies/$1/src"
    printf '[mod]\nid = "%s"\nversion = "%s"\napi = %s\n' "$2" "$3" "$4" > "$WORK/copies/$1/mod.toml"
    printf '#include <openpete_mod_api.h>\nint openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {\n    api->log(self, OP_MOD_LOG_INFO, "entered %s %s");\n    return 0;\n}\n' \
        "$2" "$3" > "$WORK/copies/$1/src/entry.c"
}
copies_expect() { # copies_expect <label> <entries, in load order>
    local got
    got="$(run_game "$WORK/copies" 100 | grep -oE 'entered [a-z]+ [0-9.]+' | paste -sd, -)"
    if [ "$got" = "$2" ]; then ok "$1"; else bad "$1: \"$got\""; fi
}
copy_of a-zipped zipped 2.0 12
python3 - "$WORK/copies" <<'PYEOF'
import sys, zipfile
root = sys.argv[1]
with zipfile.ZipFile(root + '/a-zipped.zip', 'w') as z:
    for name in ('mod.toml', 'src/entry.c'):
        z.write(f'{root}/a-zipped/{name}', name)
PYEOF
copy_of a-zipped zipped 1.0 12
copy_of named-1.1 named 1.1 "$API_VER"
copy_of named-1.10 named 1.10 "$API_VER"
copy_of named-1.9 named 1.9 "$API_VER"
copy_of old-1 old 1 12
copy_of old-2 old 3 12
copy_of old-3 old 2 "$API_VER"
copy_of part-1 part 1 "$API_VER"
sed -i 's/^version.*/version = ""/' "$WORK/copies/part-1/mod.toml"
copy_of part-2 part 2 "$API_VER"
sed -i '/^version/d' "$WORK/copies/part-2/mod.toml"
copies_expect "folder over zip, highest version, older mods as they were, a refused copy out of the choice" \
    "entered zipped 1.0,entered named 1.10,entered old 1,entered old 3,entered part 1"
printf 'named-1.10\nold-1\nnamed-1.10\n' > "$WORK/copies/enabled.txt"
copies_expect "a name listed twice: its last place" "entered old 1,entered named 1.10"

# ── 15b. zip mods: a changed zip keeps the player's data/ and config.toml ──
# A zip mod counts its boots in <data_dir>/count.txt and reads the config
# key `level` (its zip ships config.toml with level = 1). Boot 1 runs v1.
# Boot 2 runs v2 (a new file, a new comment in the shipped config.toml)
# with config.toml untouched: the count goes on and config.toml is v2's
# shipped copy. Then the player's config.toml sets level = 7 (the file the
# Mods tab's Apply writes, openpete_mods_config_write over
# <mod dir>/config.toml) and boot 3 runs v3: the count goes on, level = 7
# is kept, and data_dir keeps its path throughout.
say "zip mods: a changed zip keeps the player's data/ and config.toml"
mkdir -p "$WORK/zipkeepsrc/src" "$WORK/zipkeep"
printf '[mod]\nid = "zip-keeper"\nversion = "0.0.1"\napi = '"$API_VER"'\n\n[[config]]\nkey = "level"\ntype = "int"\ndefault = 1\n' \
    > "$WORK/zipkeepsrc/mod.toml"
printf '# zip-keeper settings\nlevel = 1\n' > "$WORK/zipkeepsrc/config.toml"
cat > "$WORK/zipkeepsrc/src/keeper.c" <<'CEOF'
#include <openpete_mod_api.h>
#include <stdio.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    char path[1024];
    int count = 0;
    snprintf(path, sizeof path, "%s/count.txt", api->data_dir(self));
    FILE* f = fopen(path, "r");
    if (f) { if (fscanf(f, "%d", &count) != 1) count = 0; fclose(f); }
    count++;
    f = fopen(path, "w");
    if (f) { fprintf(f, "%d\n", count); fclose(f); }
    api->log(self, OP_MOD_LOG_INFO, "zip-keeper: boot %d level %d data %s", count,
             (int)api->config_int(self, "level", 1), api->data_dir(self));
    return 0;
}
CEOF
zipkeep() { # zipkeep <extra file content> - (re)write zip-keeper.zip
    python3 - "$WORK/zipkeepsrc" "$WORK/zipkeep/zip-keeper.zip" "$1" <<'PYEOF'
import os, sys, zipfile
src, out, extra = sys.argv[1], sys.argv[2], sys.argv[3]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
    for f in ("mod.toml", "config.toml", "src/keeper.c"):
        z.write(os.path.join(src, f), f)
    if extra:
        z.writestr("NOTES.txt", extra)
        z.writestr("config.toml", open(os.path.join(src, "config.toml")).read() + "# " + extra + "\n")
PYEOF
}
zipkeep ""
echo zip-keeper > "$WORK/zipkeep/enabled.txt"
run_game "$WORK/zipkeep" 100 > "$WORK/zipkeep1.log" 2>&1
zipkeep "version 2"
run_game "$WORK/zipkeep" 100 > "$WORK/zipkeep2.log" 2>&1
v2cfg="$(cat "$WORK/zipkeep/.unpacked/zip-keeper/config.toml" 2>/dev/null)"
printf '# zip-keeper settings\nlevel = 7\n' > "$WORK/zipkeep/.unpacked/zip-keeper/config.toml"
# Links planted in the v2 tree (top level and src/) to a sentinel directory
# outside it: the replace removes the old tree, each link as an entry, and
# the sentinel's file survives.
mkdir -p "$WORK/zipkeepsentinel/inner"
echo keep > "$WORK/zipkeepsentinel/inner/keep.txt"
ln -sfn "$WORK/zipkeepsentinel" "$WORK/zipkeep/.unpacked/zip-keeper/planted"
ln -sfn "$WORK/zipkeepsentinel" "$WORK/zipkeep/.unpacked/zip-keeper/src/planted"
zipkeep "version 3"
run_game "$WORK/zipkeep" 100 > "$WORK/zipkeep3.log" 2>&1
d1="$(sed -n 's/.*zip-keeper: boot 1 level 1 data //p' "$WORK/zipkeep1.log" | head -1)"
d3="$(sed -n 's/.*zip-keeper: boot [0-9]* level [0-9]* data //p' "$WORK/zipkeep3.log" | head -1)"
if [ -n "$d1" ] && grep -q "unpacked [0-9]* files* from zip-keeper.zip" "$WORK/zipkeep2.log" &&
   grep -q "unpacked [0-9]* files* from zip-keeper.zip" "$WORK/zipkeep3.log"; then
    ok "boot 1 counted 1; each changed zip was re-extracted"
else
    bad "zip-keeper did not boot or re-extract (see $WORK/zipkeep[123].log)"
fi
if grep -q "zip-keeper: boot 2 level 1 data " "$WORK/zipkeep2.log" &&
   printf '%s\n' "$v2cfg" | grep -q "# version 2"; then
    ok "untouched config.toml takes the new zip's copy; data kept"
else
    bad "boot 2 lost the data or kept a stale config: $(grep -o 'zip-keeper: boot.*' "$WORK/zipkeep2.log")"
fi
if grep -q "zip-keeper: boot 3 level 7 data " "$WORK/zipkeep3.log" && [ "$d1" = "$d3" ] &&
   [ -f "$WORK/zipkeep/.unpacked/zip-keeper/NOTES.txt" ]; then
    ok "player's data and edited config.toml kept across the replace, data_dir unchanged ($d3)"
else
    bad "player's data or config lost across the zip replace: $(grep -o 'zip-keeper: boot.*' "$WORK/zipkeep3.log")"
fi
if [ -f "$WORK/zipkeepsentinel/inner/keep.txt" ] &&
   [ ! -L "$WORK/zipkeep/.unpacked/zip-keeper/planted" ] &&
   [ ! -L "$WORK/zipkeep/.unpacked/zip-keeper/src/planted" ]; then
    ok "links in the replaced tree were removed without following them; the sentinel's file survives"
else
    bad "the zip replace followed a link out of the tree or kept it (sentinel: $(ls -R "$WORK/zipkeepsentinel" 2>&1 | tr '\n' ' '))"
fi

# ── 15c. a bug-report bundle does not follow a link in a mod's tree ──────
# A directory mod holds planted -> a sentinel directory outside the mod
# (sentinel/inner/keep.txt). A bundle recorded at feed key 200
# (OPENPETE_BUGREPORT_AT) copies the enabled mod whole and lists its files
# in mods.txt: mod.toml is there (control), nothing under planted/ is.
say "bug-report bundle: a link in a mod's tree is not followed"
mkdir -p "$WORK/linkwalk/link-walk/src" "$WORK/linkwalksentinel/inner"
echo keep > "$WORK/linkwalksentinel/inner/keep.txt"
printf '[mod]\nid = "link-walk"\nversion = "0.0.1"\napi = '"$API_VER"'\n' > "$WORK/linkwalk/link-walk/mod.toml"
cat > "$WORK/linkwalk/link-walk/src/walk.c" <<'CEOF'
#include <openpete_mod_api.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    (void)api;
    (void)self;
    return 0;
}
CEOF
ln -sfn "$WORK/linkwalksentinel" "$WORK/linkwalk/link-walk/planted"
echo link-walk > "$WORK/linkwalk/enabled.txt"
LW_ROOT="$(op_sandbox_run_root)"
PG_CAPTURE_ENV=("OPENPETE_SANDBOX=$LW_ROOT" "OPENPETE_CARD_DIR=$LW_ROOT/cards" OPENPETE_BUGREPORT_AT=200
                OPENPETE_BUGREPORT_NOTE=0)
run_game "$WORK/linkwalk" 230 > "$WORK/linkwalk.log" 2>&1
unset PG_CAPTURE_ENV
lw_bundle="$(compgen -G "$LW_ROOT/data/openpete/bugreports/bug-*.zip" | head -n 1)"
lw_check="$(python3 - "$lw_bundle" <<'PYEOF' 2>&1
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
names = z.namelist()
listed = z.read("mods.txt").decode()
assert "mods/link-walk/mod.toml" in names and " mod.toml\n" in listed, "the mod's own files are missing"
assert not any(n.startswith("mods/link-walk/planted") for n in names), "a member under planted/"
assert "planted" not in listed, "mods.txt lists a file under planted/"
print("ok")
PYEOF
)"
if [ -n "$lw_bundle" ] && [ "$lw_check" = ok ] && [ -f "$WORK/linkwalksentinel/inner/keep.txt" ]; then
    ok "the bundle copies and lists the mod's files and nothing under its link"
else
    bad "bundle ${lw_bundle:-missing}: ${lw_check:-no check} (see $WORK/linkwalk.log)"
fi

# ── 15d. a bug-report bundle names a mod toggled off before the press ────
# hello-anchor boots enabled and is live-toggled off at tick 100; the
# bundle at feed key 200 lists it enabled=0 (not running at the press)
# with boot=1 entered=1 toggles=1 last_toggle_tick=100, so a reader can
# tell a mod that ran earlier in the session from one that never ran.
say "bug-report bundle: a mod toggled off before the press is listed as entered"
fixture "$WORK/togglebundle" hello-anchor
TB_ROOT="$(op_sandbox_run_root)"
PG_CAPTURE_ENV=("OPENPETE_SANDBOX=$TB_ROOT" "OPENPETE_CARD_DIR=$TB_ROOT/cards" OPENPETE_BUGREPORT_AT=200
                OPENPETE_BUGREPORT_NOTE=0 OPENPETE_MODS_TOGGLE=100:hello-anchor:0)
run_game "$WORK/togglebundle" 230 > "$WORK/togglebundle.log" 2>&1
unset PG_CAPTURE_ENV
tb_bundle="$(compgen -G "$TB_ROOT/data/openpete/bugreports/bug-*.zip" | head -n 1)"
tb_line="$(python3 - "$tb_bundle" <<'PYEOF' 2>&1
import sys, zipfile
for line in zipfile.ZipFile(sys.argv[1]).read("mods.txt").decode().splitlines():
    if line.startswith("hello-anchor "):
        print(line)
PYEOF
)"
if [ -n "$tb_bundle" ] &&
   grep -q "live toggle: hello-anchor DISABLED (tick 100)" "$WORK/togglebundle.log" &&
   printf '%s\n' "$tb_line" | grep -q " enabled=0 " &&
   printf '%s\n' "$tb_line" | grep -qE " boot=1 entered=1 toggles=1 last_toggle_tick=100$"; then
    ok "mods.txt: $tb_line"
else
    bad "bundle ${tb_bundle:-missing}: mods.txt row '${tb_line:-none}' (see $WORK/togglebundle.log)"
fi

# ── 15e. a bundle's replay loads the mods in their recorded order ───────
# chain-duo-b is listed before chain-duo-a, against the alphabet, and both
# hook one function, so the order decides which runs outermost. The bundle's
# manifest records b,a and the replay of it loads b, then a.
say "bug-report replay: mods load in the recorded order"
fixture "$WORK/orderbundle" chain-duo-b chain-duo-a
# load_order <log>: the ids of the loaded chain-duo mods, in load order.
load_order() { grep -oE 'loaded chain-duo-[ab] ' "$1" | awk '{print $2}' | paste -sd, -; }
RO_ROOT="$(op_sandbox_run_root)"
PG_CAPTURE_ENV=("OPENPETE_SANDBOX=$RO_ROOT" "OPENPETE_CARD_DIR=$RO_ROOT/cards" OPENPETE_BUGREPORT_AT=200
                OPENPETE_BUGREPORT_NOTE=0)
run_game "$WORK/orderbundle" 230 > "$WORK/orderbundle.log" 2>&1
unset PG_CAPTURE_ENV
ro_bundle="$(compgen -G "$RO_ROOT/data/openpete/bugreports/bug-*.zip" | head -n 1)"
ro_rec="$(python3 - "$ro_bundle" <<'PYEOF' 2>&1
import json, sys, zipfile
print(",".join(m["id"] for m in json.loads(zipfile.ZipFile(sys.argv[1]).read("manifest.json"))["mods"]))
PYEOF
)"
if [ -n "$ro_bundle" ]; then
    PG_CAPTURE_ENV=("OPENPETE_SANDBOX=$(op_sandbox_run_root)")
    PG_CAPTURE_TIMEOUT=300 pg_capture "$WORK/orderreplay.log" "" -- --bug-report-replay "$ro_bundle" || true
    unset PG_CAPTURE_ENV
fi
if [ "$ro_rec" = chain-duo-b,chain-duo-a ] &&
   [ "$(load_order "$WORK/orderbundle.log")" = "$ro_rec" ] &&
   [ "$(load_order "$WORK/orderreplay.log")" = "$ro_rec" ]; then
    ok "recorded and replayed as $ro_rec"
else
    bad "bundle ${ro_bundle:-missing} records '$ro_rec', the replay loads '$(load_order "$WORK/orderreplay.log")' (see $WORK/orderreplay.log)"
fi

# ── 15f. a request made from a toggle hook applies in the same drain ─────
# toggle-first's hook asks for toggle-second's disable through the engine's
# exported entry; both flips must carry one tick.
say "live toggle: a request from a toggle hook applies at the same tick"
for m in toggle-first toggle-second; do
    mkdir -p "$WORK/chaintoggle/$m/src"
    printf '[mod]\nid = "%s"\nversion = "0.0.1"\napi = %s\n' "$m" "$API_VER" > "$WORK/chaintoggle/$m/mod.toml"
    echo "$m" >> "$WORK/chaintoggle/enabled.txt"
done
cat > "$WORK/chaintoggle/toggle-first/src/first.c" <<'CEOF'
#include <openpete_mod_api.h>
extern int openpete_mods_set_mod_enabled(const char* id, int on);
static void on_toggle(CPUState* cpu, int on) {
    (void)cpu;
    openpete_mods_set_mod_enabled("toggle-second", on);
}
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    return api->register_toggle_hook(self, on_toggle);
}
CEOF
cat > "$WORK/chaintoggle/toggle-second/src/second.c" <<'CEOF'
#include <openpete_mod_api.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) { (void)api; (void)self; return 0; }
CEOF
got="$(OPENPETE_MODS_TOGGLE='20:toggle-first:0' run_game "$WORK/chaintoggle" 400 |
       grep -oE 'toggle-(first|second) DISABLED \(tick [0-9]+\)' | paste -sd, -)"
if [ "$got" = "toggle-first DISABLED (tick 20),toggle-second DISABLED (tick 20)" ]; then
    ok "$got"
else
    bad "flips: $got"
fi

# ── 16. live modset toggle: tick-boundary disable/enable ────────────────
# hello-anchor's CameraUpdate hook is scheduled off at canonical tick
# 2200 and back on at 3300 (OPENPETE_MODS_TOGGLE); the per-mod timer
# windows prove the hook actually stopped (a 0-call window) and came
# back (a >0-call window strictly after the ENABLED line).
say "live toggle: disable/enable at tick boundaries (timer-window proof)"
fixture "$WORK/toggle" hello-anchor
out="$(OPENPETE_MOD_TIMERS=1 \
       OPENPETE_MODS_TOGGLE='2200:hello-anchor:0,3300:hello-anchor:1' \
       run_game "$WORK/toggle" 8600)"
if printf '%s\n' "$out" | grep -q "live toggle: hello-anchor DISABLED (tick 2200)" &&
   printf '%s\n' "$out" | grep -q "live toggle: hello-anchor ENABLED (tick 3300)"; then
    ok "toggles applied at the scheduled tick boundaries"
else
    bad "toggle schedule did not apply"
fi
if printf '%s\n' "$out" | \
   awk '/live toggle: hello-anchor DISABLED/{d=1}
        d && /timer hello-anchor: .*\(0 calls\)/{found=1}
        END{exit !found}'; then
    ok "hook silent while disabled (0-call timer window)"
else
    bad "no 0-call window after disable"
fi
if printf '%s\n' "$out" | \
   awk '/live toggle: hello-anchor ENABLED/{e=1}
        e && /timer hello-anchor: .*\([1-9][0-9]* calls\)/{found=1}
        END{exit !found}'; then
    ok "hook live again after re-enable (>0-call timer window)"
else
    bad "no active window after re-enable"
fi

# ── 16a. a mod switched off stops the motors it drives ───────────────────
# The Apply reloads the mod while it is off, and its entry drives them again.
say "live toggle: a disable stops the mod's rumble"
mkdir -p "$WORK/rumble/rumbler/src"
printf '[mod]\nid = "rumbler"\nversion = "0.0.1"\napi = %s\n[[config]]\nkey = "n"\ntype = "int"\ndefault = 0\n' "$API_VER" > "$WORK/rumble/rumbler/mod.toml"
cat > "$WORK/rumble/rumbler/src/rumbler.c" <<'CEOF'
#include <openpete_mod_api.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    api->log(self, OP_MOD_LOG_INFO, "rumbler entered");
    return api->pad_rumble(self, 1, 0, 200) == 0 ? 0 : 1;
}
CEOF
echo rumbler > "$WORK/rumble/enabled.txt"
got="$(OPENPETE_RUMBLE_LOG=1 OPENPETE_MODS_TOGGLE='20:rumbler:0' OPENPETE_MODS_CFG_APPLY='40:rumbler:n=1' run_game "$WORK/rumble" 400 |
       grep -oE 'rumbler entered|hot reload: rumbler|slot 1 pair: bytes \{0, 200\}|rumbler DISABLED|slot 1 pair cleared' | paste -sd, -)"
if [ "$got" = "rumbler entered,slot 1 pair: bytes {0, 200},rumbler DISABLED,slot 1 pair cleared,hot reload: rumbler,rumbler entered,hot reload: rumbler" ]; then
    ok "the pair is cleared at the disable, and a reload of the disabled mod drives nothing"
else
    bad "events: $got"
fi

# ── 17. process handoff: checkpoint -> exec -> restore ────────────────────
# OPENPETE_HANDOFF_AT=2000 checkpoints the session and execs the same
# image mid-run; the fresh process resumes the state and runs to the
# frame limit. Asserts exactly ONE exec (the resume consumes the
# trigger), the resume landing on the checkpoint frame, mod hooks live
# after the exec, and a normal frame-limit exit.
say "process handoff: exec mid-run, session continuity"
fixture "$WORK/handoff" hello-anchor
out="$(OPENPETE_HANDOFF_AT=2000 run_game "$WORK/handoff" 6000)"
execs=$(printf '%s\n' "$out" | grep -c "handoff: exec at frame")
if [ "$execs" = "1" ] &&
   printf '%s\n' "$out" | grep -q "handoff: session resumed at frame 2000"; then
    ok "one exec + resume at the checkpoint frame"
else
    bad "handoff exec/resume broken (execs=$execs)"
fi
if printf '%s\n' "$out" | \
   awk '/handoff: session resumed/{r=1}
        r && /hello from the override chain/{found=1}
        END{exit !found}'; then
    ok "mod hooks live in the resumed process"
else
    bad "mod hook never fired after resume"
fi
if printf '%s\n' "$out" | grep -q "reason=frame-limit frames=6000"; then
    ok "resumed session ran to the frame limit"
else
    bad "resumed session did not complete"
fi

# ── 18. dev hot reload: edit a mod's source mid-run, new code goes live ──
# A purpose-built mod logs "v1 alive"; its source is edited to v2 while
# the game runs with OPENPETE_MOD_HOT_RELOAD=1. The watcher (content
# build key, every 64 canonical ticks) rebuilds, dlopens a fresh object,
# re-runs entry - "v2 alive" must appear in the SAME session.
say "hot reload: mid-run source edit goes live in-session"
mkdir -p "$WORK/hotsrc/hot-greeter/src"
printf '[mod]\nid = "hot-greeter"\nversion = "0.0.1"\napi = '"$API_VER"'\n' \
    > "$WORK/hotsrc/hot-greeter/mod.toml"
cat > "$WORK/hotsrc/hot-greeter/src/greet.c" <<'CEOF'
#include <openpete_mod_api.h>
static const openpete_mod_api_t* g_api; static openpete_mod_t* g_self;
static int g_greeted;
static void on_update(CPUState* cpu) {
    g_api->base(cpu);
    if (!g_greeted) { g_greeted = 1;
        g_api->log(g_self, OP_MOD_LOG_INFO, "hot-greeter: v1 alive"); }
}
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api; g_self = self;
    return api->override_name(self, "GamestateUpdate", on_update);
}
CEOF
mkdir -p "$WORK/hot"
ln -sfn "$WORK/hotsrc/hot-greeter" "$WORK/hot/hot-greeter"
echo hot-greeter > "$WORK/hot/enabled.txt"
# Claimed before the start, so that the edit below counts from the launch.
op_mem_claim "$(cj_leg_mib "$PG_GAME" original)" "a game" || exit $?
OPENPETE_MOD_HOT_RELOAD=1 run_game "$WORK/hot" 9000 > "$WORK/hot.log" 2>&1 &
hotpid=$!
op_mem_release
sleep 6
sed -i 's/v1 alive/v2 alive/' "$WORK/hotsrc/hot-greeter/src/greet.c"
wait "$hotpid"
if grep -q "hot-greeter: v1 alive" "$WORK/hot.log" &&
   grep -q "hot reload: hot-greeter live" "$WORK/hot.log" &&
   grep -q "hot-greeter: v2 alive" "$WORK/hot.log"; then
    ok "v1 ran, reload fired, v2 ran - same session"
else
    bad "hot reload sequence incomplete (see $WORK/hot.log)"
    grep -E "hot" "$WORK/hot.log" | head -5
fi

# ── 18a. a reload that failed is taken up again with the new code ────────
# The mod's first code, reloaded by an Apply, puts new sources in its own src/
# and another id in its manifest. The watcher builds the sources and refuses
# the id. The first code's host hook puts the id right; the next Apply runs the
# new code, whose entry fails until `ok` is set, and rewind history goes; the
# Apply after it runs the new code once more.
say "hot reload: after a failed reload an Apply runs the new code"
hf="$WORK/hotfail/hot-fail"
mkdir -p "$hf/src"
printf '[mod]\nid = "hot-fail"\nversion = "0.0.1"\napi = %s\n[[config]]\nkey = "gen"\ntype = "int"\ndefault = 0\n[[config]]\nkey = "ok"\ntype = "int"\ndefault = 0\n' "$API_VER" > "$hf/mod.toml"
sed 's/^id = .*/id = "another"/' "$hf/mod.toml" > "$hf/other.toml"
printf 'gen = 0\nok = 0\n' > "$hf/config.toml"
cat > "$hf/src/code.c" <<CEOF
#include <openpete_mod_api.h>
#include <stdio.h>
static int s_left;
static void on_host(openpete_mod_t* self) {
    (void)self;
    if (s_left && --s_left == 0) rename("$hf/right.toml", "$hf/mod.toml");
}
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    api->log(self, OP_MOD_LOG_INFO, "first code, ok %d", (int)api->config_int(self, "ok", 0));
    if (api->config_int(self, "gen", 0) == 1) {
        rename("$hf/next.c", "$hf/src/code.c");
        rename("$hf/mod.toml", "$hf/right.toml");
        rename("$hf/other.toml", "$hf/mod.toml");
        s_left = 200;
    }
    return api->register_host_hook(self, on_host);
}
CEOF
cat > "$hf/next.c" <<'CEOF'
#include <openpete_mod_api.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    api->log(self, OP_MOD_LOG_INFO, "second code, ok %d", (int)api->config_int(self, "ok", 0));
    return api->config_int(self, "ok", 0) ? 0 : 1;
}
CEOF
echo hot-fail > "$WORK/hotfail/enabled.txt"
got="$(OPENPETE_MOD_HOT_RELOAD=1 OPENPETE_MODS_CFG_APPLY='100:hot-fail:gen=1,500:hot-fail:gen=2,700:hot-fail:ok=1' \
       run_game "$WORK/hotfail" 1800 --rewind 5 |
       grep -oE '(first|second) code, ok [01]|manifest id changed|history cleared' | paste -sd, -)"
want='first code, ok 0,first code, ok 0,history cleared,manifest id changed,second code, ok 0,history cleared,second code, ok 1,history cleared'
if [ "$got" = "$want" ]; then
    ok "$got"
else
    bad "events: $got"
fi

fi # section timeline

# ══ section frames: the override frame stack across a park ═════════════
if [ "$PG_GAME" = "spyro-1" ] && section_on frames; then
# shellcheck source=tests/harness/mods_frame_rungs.sh
source tests/harness/mods_frame_rungs.sh
fi # section frames

# ══ section bus: named buses between mods ══════════════════════════════
if [ "$PG_GAME" = "spyro-1" ] && section_on bus; then
# shellcheck source=tests/harness/mods_bus_rungs.sh
source tests/harness/mods_bus_rungs.sh
fi # section bus

# ══ section services: service tables between mods ═════════════════════
if [ "$PG_GAME" = "spyro-1" ] && section_on services; then
# shellcheck source=tests/harness/mods_svc_rungs.sh
source tests/harness/mods_svc_rungs.sh
fi # section services

# ══ section hostctl: the api 13 host-control entries ═══════════════════
if [ "$PG_GAME" = "spyro-1" ] && section_on hostctl; then
# shellcheck source=tests/harness/mods_hostctl_rungs.sh
source tests/harness/mods_hostctl_rungs.sh
fi # section hostctl

# ══ section games (part 2): shaders (Spyro 1), materials, table census ═
# The shader rungs sample Spyro 1 frames (a title-screen VBL, level 10's
# scene and HUD); materials and the census carry per-game values.
if [ "$PG_GAME" = "spyro-1" ] && section_on games; then

# ── mod shaders: engine-compiled GLSL postfx visibly present in the
# headless dump. The headless
# screenshot path composes native_rtt, which BYPASSES off_image - a
# chain wired only into the live path passes a boots-and-screenshots
# gate vacuously, so this rung asserts CONTENT: the crt scanlines make
# the adjacent-row luma delta exceed the skip-row delta (alternating
# rows); natural content is smoother row-to-row (measured: ratio ~2.5
# with the filter, ~0.6 without).
say "mod shaders: crt-filter postfx visible AND upright in the headless dump"
fixture "$WORK/crt" crt-filter
run_game "$WORK/crt" 400 --screenshot-on-frame 350 \
    --screenshot-output "$WORK/crt/shot.png" > "$WORK/crt.log" 2>&1 || true
mkdir -p "$WORK/crtoff"; : > "$WORK/crtoff/enabled.txt"
run_game "$WORK/crtoff" 400 --screenshot-on-frame 350 \
    --screenshot-output "$WORK/crtoff/shot.png" > "$WORK/crtoff.log" 2>&1 || true
# "crt filter armed" = shader_register succeeded (fresh compile OR
# cache hit - a hit logs no compile line) AND postfx_register/enable
# went through. Grepping for the compile line alone false-fails on
# every cache-hit run.
if grep -q "crt filter armed" "$WORK/crt.log"; then
    ok "crt.frag registered + postfx armed (compile or cache hit)"
else
    bad "crt filter did not arm (see $WORK/crt.log)"
fi
if [ -f "$WORK/crt/shot-vk.png" ] && [ -f "$WORK/crtoff/shot-vk.png" ] &&
   python3 -c "import PIL" 2>/dev/null; then
    # Two assertions from one image pair:
    #  1. presence - crt scanlines alternate rows, so the adjacent-row
    #     luma delta exceeds the skip-row delta (~2.5x with the filter,
    #     ~0.6x without);
    #  2. orientation - the filtered dump's row-luma profile must
    #     correlate better with the unfiltered dump's profile than with
    #     its vertical REVERSAL (the first crt shot shipped upside down:
    #     the fullscreen triangle ignored the engine's Y-flipped
    #     viewport; a row-delta metric is orientation-blind by itself).
    verdict=$(python3 - "$WORK/crt/shot-vk.png" "$WORK/crtoff/shot-vk.png" <<'PYEOF'
import sys, statistics
from PIL import Image
def rows_of(p):
    im = Image.open(p).convert("L")
    w, h = im.size
    px = im.load()
    return [sum(px[x, y] for x in range(0, w, 4)) for y in range(h)]
on, off = rows_of(sys.argv[1]), rows_of(sys.argv[2])
h = min(len(on), len(off))
on, off = on[:h], off[:h]
d1 = statistics.mean(abs(on[y] - on[y + 1]) for y in range(h - 2))
d2 = statistics.mean(abs(on[y] - on[y + 2]) for y in range(h - 2))
ratio = d1 / (d2 + 1e-9)
def corr(a, b):
    ma, mb = statistics.mean(a), statistics.mean(b)
    num = sum((x - ma) * (y - mb) for x, y in zip(a, b))
    da = sum((x - ma) ** 2 for x in a) ** 0.5
    db = sum((y - mb) ** 2 for y in b) ** 0.5
    return num / (da * db + 1e-9)
straight, flipped = corr(on, off), corr(on, off[::-1])
print(f"{ratio:.2f} {straight:.3f} {flipped:.3f} "
      f"{'OK' if ratio > 1.5 and straight > flipped else 'BAD'}")
PYEOF
)
    if [ "${verdict##* }" = "OK" ]; then
        ok "postfx present + upright (ratio/corr: $verdict)"
    else
        bad "postfx content check failed (ratio corr corr-flipped verdict: $verdict)"
    fi
else
    if [ ! -f "$WORK/crt/shot-vk.png" ]; then
        bad "no shot-vk.png from the crt rung (see $WORK/crt.log)"
    else
        ok "PIL unavailable - content assertion skipped (compile assert only)"
    fi
fi

# ── mod shaders: the SCENE injection point processes the 3D scene
# UNDER the HUD. scene-sepia sepia-tones the scene at the SCENE point,
# then draws a cyan HUD text marker AFTER. The decisive proof is that
# the marker stays CYAN, a colour a sepia tone cannot produce: if the
# SCENE split were broken (effect ran over everything, or the
# load-rebegin lost the scene), the marker would be sepia'd or the scene
# black. Assert cyan glyph pixels exist in the marker's region
# (under-HUD) AND a scene sample is sepia (SCENE ran). Windowed + a
# real level (--skip-to-level 10) so the frame has 3D content.
# NB --skip-to-level fast-forwards presents until the level is playable
# (~f1700 for the induced Artisans demo), so the recording only spans
# the in-level tail - size the frame limit past the load and sample
# near the END of the video, never at a fixed offset from its start.
say "mod shaders: SCENE point processes the scene under the HUD"
if command -v ffmpeg >/dev/null 2>&1 && python3 -c "import PIL" 2>/dev/null; then
    fixture "$WORK/sepia" scene-sepia
    op_own_run timeout -k 10 300 "$BIN" --disc "$DISC" --disc-cache 0 \
        --skip-to-level 10 --frame-limit 2600 --mods-dir "$WORK/sepia" \
        --record "$WORK/sepia/probe.mkv" > "$WORK/sepia.log" 2>&1 || true
    if [ -s "$WORK/sepia/probe.mkv" ] &&
       ffmpeg -y -loglevel error -sseof -2 -i "$WORK/sepia/probe.mkv" \
              -frames:v 1 "$WORK/sepia/frame.png" 2>/dev/null &&
       [ -s "$WORK/sepia/frame.png" ]; then
        sepia_v=$(python3 - "$WORK/sepia/frame.png" <<'PYEOF'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB")
w, h = im.size; px = im.load()
# The mod's "SCENE" marker: cyan glyphs at overlay (0.04, 0.04), cap 0.05.
# Glyph strokes are thin, so scan the region and count cyan pixels
# (R low, G and B high); sepia output always has R >= G >= B.
cyan = 0
for yy in range(int(h*0.02), int(h*0.12)):
    for xx in range(int(h*0.02), int(h*0.45)):
        r, g, b = px[xx, yy]
        if r < 80 and g > 120 and b > 120:
            cyan += 1
sc  = px[int(w*0.5),  int(h*0.6)]            # 3D scene
scene_sepia = sc[0] >= sc[1] >= sc[2] and (sc[0] - sc[2]) > 15 and sc[0] > 40
print("OK" if cyan >= 20 and scene_sepia else f"BAD cyan_px={cyan} scene={sc}")
PYEOF
)
        if [ "$sepia_v" = "OK" ]; then
            ok "HUD marker crisp cyan over a sepia scene - SCENE runs under the HUD"
        else
            bad "SCENE under-HUD not confirmed ($sepia_v - see $WORK/sepia.log)"
        fi
    elif grep -qiE "no vulkan|no display|surface|failed to (create|open)" "$WORK/sepia.log"; then
        ok "no display for the windowed SCENE record - assertion skipped"
    else
        bad "recording failed for the SCENE rung (see $WORK/sepia.log)"
    fi
else
    ok "ffmpeg/PIL unavailable - SCENE recording assertion skipped"
fi

fi # section games: shaders

# ══ section prepare: a live enable's shader compile runs off the sim thread ══
# mat-chain-dt-b (declarative, sim_mutative = false) and two renamed copies
# load boot-disabled beside hello-anchor, each with no .build: the
# deferred-entry load-all path, which a headless run skips, so the run is
# windowed on a private Xvfb display (scripts/lib/xvfb.sh) on the flame
# movie. At tick 150 prep-ok is enabled and prep-cancel is enabled and
# disabled in the same drain; at 250 prep-bad (its scale.frag broken) is
# enabled. Pass: the applying line; prep-ok waits on the prepare worker,
# enters with 0 glslang runs on the sim thread, installs the shader the
# worker built and parked, and ENABLEs at or after its request tick; prep-bad's broken rows are skipped with the
# registration-time error and the mod still ENABLEs (a failed [[material]]
# row never disables a mod); prep-cancel's pending enable is cancelled and
# it never ENABLEs; the session's count of glslang runs after the first
# tick is 0 on the sim thread and nonzero on the prepare worker
# (engagement).
if [ "$PG_GAME" = "spyro-1" ] && section_on prepare; then
say "live enable: shader compile on the prepare worker, entry on cache hits"
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
if ! op_xvfb_set 1024x768; then
    echo "[modtest] prepare: SKIP ($OP_XVFB_WHY)"
    exit 64
fi
pd="$WORK/prepare"
mkdir -p "$pd"
ln -sfn "$MODS_SRC/hello-anchor" "$pd/hello-anchor"
echo hello-anchor > "$pd/enabled.txt"
for pm in prep-ok prep-bad prep-cancel; do
    cp -r "$MODS_SRC/mat-chain-dt-b" "$pd/$pm"
    rm -rf "${pd:?}/$pm/.build"
    sed -i "s/^id *= *\"mat-chain-dt-b\"/id      = \"$pm\"/" "$pd/$pm/mod.toml"
done
printf 'this is not glsl\n' > "$pd/prep-bad/shaders/scale.frag"
rm -f "${WORK:?}/prepare.log"
prep_root="$(op_sandbox_run_root)" && op_sandbox_xdg "$prep_root" &&
op_mem_run env OPENPETE_VIBRATION=0 OPENPETE_SANDBOX="$prep_root" OPENPETE_CARD_DIR="$prep_root/cards" \
    "${OP_SANDBOX_XDG_ENV[@]}" OPENPETE_PRECOMPILE_FORCE=1 \
    OPENPETE_MODS_TOGGLE='150:prep-ok:1,150:prep-cancel:1,150:prep-cancel:0,250:prep-bad:1' \
    timeout -k 10 300 "${OP_XVFB[@]}" \
    "$BIN" --game "$PG_GAME" --no-config --disc "$DISC" --disc-cache 0 --no-card --mute 1 \
        --input-lock --vibration 0 --renderer vk --aspect 4:3 --lod original \
        --bk2 games/spyro-1/bk2/flame.bk2 --skip-to-level artisans --frame-limit 2500 \
        --mods-dir "$pd" > "$WORK/prepare.log" 2>&1
[ -s "$WORK/prepare.log" ] || bad "prepare: the run wrote no log"
if grep -q "live toggle: applying prep-ok enable (tick 150)" "$WORK/prepare.log"; then
    ok "the drain logged the applying line at the request tick"
else
    bad "no applying line for prep-ok (see $WORK/prepare.log)"
fi
if grep -q 'live toggle: "prep-ok" waits for its shader compile on the prepare worker' "$WORK/prepare.log" &&
   grep -q "live toggle: prep-ok entered after its off-thread prepare (0 glslang run(s) on the sim thread during entry)" "$WORK/prepare.log"; then
    ok "prep-ok waited on the prepare worker and entered on cache hits"
else
    bad "prep-ok did not enter through the prepare worker with 0 sim-thread compiles (see $WORK/prepare.log)"
fi
if grep -q "prep-ok: shader shaders/scale.frag: installed as prepared" "$WORK/prepare.log"; then
    ok "prep-ok installed the shader the prepare worker built (no cache reload at entry)"
else
    bad "prep-ok did not install its prepared shader (see $WORK/prepare.log)"
fi
pt=$(sed -n 's/.*live toggle: prep-ok ENABLED (tick \([0-9]*\)).*/\1/p' "$WORK/prepare.log" | head -1)
if [ -n "$pt" ] && [ "$pt" -ge 150 ]; then ok "prep-ok ENABLED at tick $pt (requested 150)"
else bad "prep-ok never ENABLED (see $WORK/prepare.log)"; fi
if grep -q 'prep-bad: \[\[material\]\] frag "shaders/scale.frag" failed to build - row skipped' "$WORK/prepare.log" &&
   grep -q "live toggle: prep-bad entered after its off-thread prepare (0 glslang run(s) on the sim thread during entry)" "$WORK/prepare.log" &&
   grep -q "live toggle: prep-bad ENABLED" "$WORK/prepare.log"; then
    ok "prep-bad: the broken row is skipped with the registration error, no sim-thread recompile, the mod enables"
else
    bad "prep-bad: failure path differs (see $WORK/prepare.log)"
fi
if grep -q 'live toggle: "prep-cancel" pending enable cancelled by a disable' "$WORK/prepare.log" &&
   ! grep -q "live toggle: prep-cancel ENABLED" "$WORK/prepare.log"; then
    ok "prep-cancel: a disable in the same drain cancelled the pending enable"
else
    bad "prep-cancel: the pending enable was not cancelled (see $WORK/prepare.log)"
fi
pc=$(sed -n 's/.*glslang runs after the first tick: \([0-9]*\) on the sim thread, \([0-9]*\) on the prepare worker.*/\1 \2/p' "$WORK/prepare.log" | tail -1)
read -r pc_sim pc_prep <<< "${pc:-x x}"
if [ "$pc_sim" = 0 ] && [ "${pc_prep:-0}" != x ] && [ "${pc_prep:-0}" -gt 0 ]; then
    ok "glslang after the first tick: 0 runs on the sim thread, $pc_prep on the prepare worker"
else
    bad "glslang after the first tick: sim=${pc_sim:-?} worker=${pc_prep:-?} (want 0 and >0; see $WORK/prepare.log)"
fi
# The windowed present decides the entered mods' pending composition members
# on the compile pool from copies of their shader records (a link job); each
# copy's verdict and .link compile lines name the shader's owner.
link_re=': shader shaders/scale(_decal)?\.frag(\.([a-z]+\.)?link compiled| \[[a-z]+\]: composition )'
ln_all=$(grep -cE "$link_re" "$WORK/prepare.log")
ln_bad=$(grep -E "$link_re" "$WORK/prepare.log" | grep -cvE '\] mods: prep-(ok|bad): shader ')
if [ "$ln_all" -gt 0 ] && [ "$ln_bad" = 0 ]; then
    ok "the link resolve named its owner on all $ln_all composition and .link lines"
else
    bad "link resolve owner: $ln_bad of $ln_all composition and .link lines name another owner (want 0 of >0; see $WORK/prepare.log)"
fi
fi # section prepare

if section_on prepare_step; then
# shellcheck source=tests/harness/mods_prepare_rungs.sh
source tests/harness/mods_prepare_rungs.sh
fi # section prepare_step

if section_on prepare_session; then
# shellcheck source=tests/harness/mods_prepare_session_rungs.sh
source tests/harness/mods_prepare_session_rungs.sh
fi # section prepare_session

# ══ section filters: a mod's texture filters ══════════════════════════
if section_on filters; then
# shellcheck source=tests/harness/mods_filter_rungs.sh
source tests/harness/mods_filter_rungs.sh
fi # section filters

# ══ section memory: mobys and models in mod memory ═══════════════════
if section_on memory; then
# shellcheck source=tests/harness/mods_memory_rungs.sh
source tests/harness/mods_memory_rungs.sh
fi # section memory

if section_on games; then

# ── declarative materials: a shader mod with NO C at all ───────────────
# The zero-C tier's whole claim is that a manifest plus a .frag is a
# complete mod, so the rung asserts exactly that: the mod loads down the
# declarative path (never compiled), its [[material]] rows arm, and the
# geometry they select actually changes on screen. The pixel leg is a
# controlled A/B (same frame and seed, mod present vs absent) rather than
# a colour classifier - "some pixels moved" is the structural claim; which
# colour they moved to is the mod's business, not the gate's.
say "declarative materials: manifest-only mod arms rows without compiling"
fixture "$WORK/decl" declarative-reshade
out="$(run_game "$WORK/decl" $((400 + KEY0)) --renderer vk 2>&1)"
if printf '%s\n' "$out" | grep -q "declarative-reshade: 3 declarative material row(s)"; then
    ok "manifest [[material]] rows parsed"
else
    bad "declarative rows not parsed"
    printf '%s\n' "$out" | grep -i "declarative-reshade" | head -3
fi
if printf '%s\n' "$out" | grep -q "loaded declarative-reshade .*declarative"; then
    ok "loaded down the declarative path - nothing was compiled"
else
    bad "declarative mod did not take the declarative path"
fi
if [ "$(printf '%s\n' "$out" | grep -c "declarative-reshade: material selector armed")" = "3" ]; then
    ok "all three selectors armed (incl. the enabled=false row)"
else
    bad "wrong number of armed selectors"
fi

# A bad channel name must be REFUSED, never defaulted to "any": silently
# widening a typo'd selector would repaint geometry the author never asked
# for, which is the one failure mode the selector contract exists to stop.
# The manifest names the running game: a manifest with no game key and an
# api pin below 13 targets Spyro 1, so another game would skip the mod
# before parsing its rows. Both verdicts therefore need the refusal line
# and the mod's load line; without them the row was never parsed.
say "declarative materials: an unknown channel is refused, not widened"
mkdir -p "$WORK/declbad/typo/shaders"
cp mods/declarative-reshade/shaders/tint.frag "$WORK/declbad/typo/shaders/"
cat > "$WORK/declbad/typo/mod.toml" <<TOML
[mod]
id = "typo"
version = "0.0.1"
game = "$PG_GAME"
api = 3
[[material]]
frag = "shaders/tint.frag"
channel = "terrian"
TOML
mkdir -p "$WORK/decl2"
ln -sfn "$WORK/declbad/typo" "$WORK/decl2/typo"
echo "typo" > "$WORK/decl2/enabled.txt"
out="$(run_game "$WORK/decl2" $((300 + KEY0)) 2>&1)"
if ! printf '%s\n' "$out" | grep -q "unknown channel \"terrian\""; then
    bad "typo'd channel was not rejected (no refusal line)"
    printf '%s\n' "$out" | grep -E "typo|terrian" | head -3
elif ! printf '%s\n' "$out" | grep -q "loaded typo v0.0.1"; then
    bad "typo'd channel: refusal logged but the mod did not load"
elif printf '%s\n' "$out" | grep -q "typo: material selector armed"; then
    bad "the refused row armed anyway - it would match every channel"
else
    ok "typo'd channel rejected by name; mod loaded, no selector armed"
fi

# A mod with [[material]] rows and an entry point arms its rows at every
# entry: once at boot, once at the reload an Apply queues. The entry reads
# `gen`, so its log line proves that it ran again with the applied value.
# Two copies: one with src/, one shipped without it, its object at the
# legacy .build/<id> place, so no directory of the running game holds it.
say "declarative materials: rows survive an Apply, with src/ and without"
mkdir -p "$WORK/matreload/mat-reload/src" "$WORK/matreload/mat-reload/shaders"
cp mods/declarative-reshade/shaders/tint.frag "$WORK/matreload/mat-reload/shaders/"
cat > "$WORK/matreload/mat-reload/mod.toml" <<TOML
[mod]
id = "mat-reload"
version = "0.0.1"
game = "$PG_GAME"
api = $API_VER
[[config]]
key = "gen"
type = "int"
default = 0
[[material]]
frag = "shaders/tint.frag"
channel = "moby"
[[material]]
frag = "shaders/tint.frag"
channel = "player"
TOML
echo 'gen = 0' > "$WORK/matreload/mat-reload/config.toml"
cat > "$WORK/matreload/mat-reload/src/mat_reload.c" <<'CEOF'
#include <openpete_mod_api.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    api->log(self, OP_MOD_LOG_INFO, "entry gen=%d", (int)api->config_int(self, "gen", -1));
    return 0;
}
CEOF
echo mat-reload > "$WORK/matreload/enabled.txt"
# mat_reload_leg <mods dir> <what>: Apply gen=1 at tick 60 and check that the
# entry ran twice and the two rows armed before and after the reload.
mat_reload_leg() {
    local log="$1.log" boot after
    OPENPETE_MODS_CFG_APPLY=60:mat-reload:gen=1 \
        run_game "$1" $((300 + KEY0)) --renderer vk > "$log" 2>&1
    boot="$(sed '/hot reload: mat-reload (/,$d' "$log" | grep -c 'mat-reload: material selector armed')"
    after="$(sed -n '/hot reload: mat-reload (/,$p' "$log" | grep -c 'mat-reload: material selector armed')"
    if [ "$boot" = 2 ] && [ "$after" = 2 ] && grep -q 'entry gen=0' "$log" && grep -q 'entry gen=1' "$log" &&
       grep -q 'hot reload: mat-reload live' "$log"; then
        ok "$2: 2 rows at boot, 2 after Apply; the entry read the applied value"
    else
        bad "$2: rows boot=$boot after=$after, entries: $(grep -o 'entry gen=[-0-9]*' "$log" | paste -sd' ' -)"
    fi
}
mat_reload_leg "$WORK/matreload" "with src/"
mkdir -p "$WORK/matprebuilt"
cp -r "$WORK/matreload/mat-reload" "$WORK/matprebuilt/"
rm -rf "$WORK/matprebuilt/mat-reload/src" "$WORK/matprebuilt/mat-reload/.build"
mkdir -p "$WORK/matprebuilt/mat-reload/.build"
cp "$WORK/matreload/mat-reload/.build/$PG_GAME/mat-reload.so" "$WORK/matprebuilt/mat-reload/.build/mat-reload.so"
echo 'gen = 0' > "$WORK/matprebuilt/mat-reload/config.toml"
echo mat-reload > "$WORK/matprebuilt/enabled.txt"
mat_reload_leg "$WORK/matprebuilt" "without src/"

# One flame breath per game, sampled at a feed-key VBL inside the breath:
# the player and flame rows both have geometry on screen. The Spyro 2 and
# 3 VBLs are the flame peaks their presentation corpus pins.
say "declarative materials: the rows actually repaint their geometry"
case "$PG_GAME" in
    spyro-1) DECL_BK2=games/spyro-1/bk2/flame.bk2               DECL_VBL=1800 ;;
    spyro-2) DECL_BK2=games/spyro-2/bk2/shady-oasis-flame.bk2     DECL_VBL=1419 ;;
    spyro-3) DECL_BK2=games/spyro-3/bk2/crystal-islands-flame.bk2 DECL_VBL=1651 ;;
esac
if python3 -c "import PIL" 2>/dev/null; then
    mkdir -p "$WORK/declnone"; : > "$WORK/declnone/enabled.txt"
    for leg in none decl; do
        d="$WORK/decl"; [ "$leg" = none ] && d="$WORK/declnone"
        RUN_OUTS="$WORK/decl-$leg-$DECL_VBL-vk.png" \
        run_game "$d" $((DECL_VBL + 2)) --renderer vk --mute 1 \
            --bk2 "$DECL_BK2" --screenshot-native-only \
            --screenshot-on-frame "$DECL_VBL" \
            --screenshot-output "$WORK/decl-$leg-{n}.png" \
            --max-runtime-seconds 280 \
            > "$WORK/decl-$leg.log" 2>&1 || true
    done
    if [ -s "$WORK/decl-none-$DECL_VBL-vk.png" ] && [ -s "$WORK/decl-decl-$DECL_VBL-vk.png" ]; then
        n_changed=$(python3 - "$WORK/decl-none-$DECL_VBL-vk.png" "$WORK/decl-decl-$DECL_VBL-vk.png" <<'PYEOF'
import sys
from PIL import Image, ImageChops
a = Image.open(sys.argv[1]).convert("RGB")
b = Image.open(sys.argv[2]).convert("RGB")
print(sum(1 for p in ImageChops.difference(a, b).getdata() if p != (0, 0, 0)))
PYEOF
)
        # The player + flame rows cover a few percent of this frame; a
        # threshold well under that catches "armed but never drew" without
        # pinning the gate to an exact pixel count.
        if [ "${n_changed:-0}" -gt 2000 ]; then
            ok "manifest rows repainted $n_changed px vs no mods"
        else
            bad "declarative rows armed but changed only ${n_changed:-0} px"
        fi
    else
        ok "no headless vk capture available - pixel assertion skipped"
    fi
else
    ok "PIL unavailable - declarative pixel assertion skipped"
fi

# ── table census: every converted table grows past its former cap ──────
#
# One fixture, one run, one row per table. The assertion is peak > was,
# not count > was: a table drained at the tick boundary (the toggle
# queues, the draw-text staging) reads count=0 at exit, so the
# high-water is what proves the run crossed the old fixed capacity.
#
# The fixture is generated, never committed: 65 small mods for the
# process-global tables, one mod carrying every per-mod row kind, one
# with more sources than the old compile line held, and one registering
# more shaders and post-process passes than the old tables did.
say "table census: every converted table grows past its former cap"

# Per-game fixture values. CEN_LEVEL is the level the run skips to (level
# 10, each game's first homeworld) and CEN_DONOR the [[level]] rows'
# donor; only Spyro 1's descriptor serves level ops, so on Spyro 2 and 3
# the rows parse (mod_levels) and are refused at registration
# (custom_levels stays empty). CEN_ANCHOR is a named EXE function that
# the update units call: Spyro 1 CameraUpdate, Spyro 2 func_8001D87C and
# Spyro 3 func_8001204C, each in its game's camera unit. The 65 raw
# override_addr targets 0x80010000 + 4i lie in every
# game's EXE text (each PSX.EXE loads at 0x80010000) below its overlay
# window, so one base serves all three.
case "$PG_GAME" in
    spyro-1) CEN_LEVEL=artisans       CEN_DONOR=dark_hollow    CEN_ANCHOR=CameraUpdate ;;
    spyro-2) CEN_LEVEL=summer_forest  CEN_DONOR=summer_forest  CEN_ANCHOR=func_8001D87C ;;
    spyro-3) CEN_LEVEL=sunrise_spring CEN_DONOR=sunrise_spring CEN_ANCHOR=func_8001204C ;;
esac

CEN="$WORK/census"
mkdir -p "$CEN"
: > "$CEN/enabled.txt"

cen_mod() { # cen_mod <id> -- manifest header + enabled.txt row
    local id="$1"
    mkdir -p "$CEN/$id"
    printf '[mod]\nid = "%s"\nname = "%s"\nversion = "0.1.0"\n' "$id" "$id" \
        > "$CEN/$id/mod.toml"
    printf 'game = "%s"\napi = %s\nstate = "none"\nrunahead = "pure"\n' \
        "$PG_GAME" "$API_VER" >> "$CEN/$id/mod.toml"
    echo "$id" >> "$CEN/enabled.txt"
}

# 65 mods: a present hook each, a link each on one shared chain, a chain
# each of their own, a config row and a declarative level. cen00 also
# fills the guest arena ledger past its former 8192 rows.
for i in $(seq 0 64); do
    id="$(printf 'cen%02d' "$i")"
    cen_mod "$id"
    printf '\n[[config]]\nkey = "on"\ntype = "bool"\ndefault = true\n' \
        >> "$CEN/$id/mod.toml"
    printf '\n[[level]]\nname = "Cen %d"\nfiles = "cen%02d"\ndonor = "%s"\n' \
        "$i" "$i" "$CEN_DONOR" >> "$CEN/$id/mod.toml"
    mkdir -p "$CEN/$id/src"
    {
        echo '#include <openpete_mod_api.h>'
        echo 'static const openpete_mod_api_t* g_api;'
        echo 'static void present(const openpete_present_ctx_t* c) { (void)c; }'
        echo 'static void shared(CPUState* cpu) { g_api->base(cpu); }'
        echo 'static void mine(CPUState* cpu) { g_api->base(cpu); }'
        echo 'int openpete_mod_entry(const openpete_mod_api_t* api,'
        echo '                       openpete_mod_t* self) {'
        echo '    g_api = api;'
        echo '    api->register_present_hook(self, present);'
        echo "    api->override_name(self, \"$CEN_ANCHOR\", shared);"
        printf '    api->override_addr(self, 0x%08Xu, mine);\n' \
            "$((0x80010000 + i * 4))"
        # One allocation each: the arena's owner ledger carries a row per
        # allocating mod, so passing its former 64 needs 65 owners, not
        # 65 allocations from one owner.
        echo '    (void)api->guest_alloc(self, 16, 0, 0, 0);'
        if [ "$i" -eq 0 ]; then
            echo '    for (int k = 0; k < 8300; k++)'
            echo '        if (!api->guest_alloc(self, 16, 0, 0, 0)) break;'
        fi
        echo '    return 0;'
        echo '}'
    } > "$CEN/$id/src/probe.c"
done

# Every per-mod row kind at once: 9 deps, 9 bindings, 33 config rows of
# 9 items, 17 material rows, 5 level blocks.
cen_mod cenrows
{
    printf 'deps = ['
    for i in $(seq 0 8); do
        printf '"cen%02d"' "$i"; [ "$i" -lt 8 ] && printf ', '
    done
    printf ']\n'
    for i in $(seq 1 9); do
        printf '\n[[binding]]\nname = "act%d"\nkey = "F%d"\npurpose = "row %d"\n' \
            "$i" "$i" "$i"
    done
    for r in $(seq 1 33); do
        printf '\n[[config]]\nkey = "opt%02d"\ntype = "string"\ndefault = "c1"\nitems = [' "$r"
        for k in $(seq 1 9); do
            printf '"c%d"' "$k"; [ "$k" -lt 9 ] && printf ', '
        done
        printf ']\n'
    done
    for m in $(seq 1 17); do
        printf '\n[[material]]\nfrag = "shaders/tint.frag"\nchannel = "player"\nparams = [1.0, 0.5, 0.2, 0.01]\nexclusive = true\n'
    done
    for l in $(seq 1 5); do
        printf '\n[[level]]\nname = "Rows %d"\nfiles = "rows%d"\ndonor = "%s"\n' "$l" "$l" "$CEN_DONOR"
    done
} >> "$CEN/cenrows/mod.toml"
mkdir -p "$CEN/cenrows/shaders"
cp "$MODS_SRC/declarative-reshade/shaders/tint.frag" "$CEN/cenrows/shaders/"

# 16 more material rows, so the engine-wide material table passes 32. The
# census rows are exclusive (terminal at api 13), so they never compose.
cen_mod cenmats
for m in $(seq 1 16); do
    printf '\n[[material]]\nfrag = "shaders/tint.frag"\nchannel = "moby"\nparams = [0.2, 0.9, 0.4, 0.01]\nexclusive = true\n' \
        >> "$CEN/cenmats/mod.toml"
done
mkdir -p "$CEN/cenmats/shaders"
cp "$MODS_SRC/declarative-reshade/shaders/tint.frag" "$CEN/cenmats/shaders/"

# More translation units than the old compile line could carry.
cen_mod censrcs
mkdir -p "$CEN/censrcs/src"
for i in $(seq 1 70); do
    printf 'int unit_%02d(void) { return %d; }\n' "$i" "$i" \
        > "$CEN/censrcs/src/u$(printf '%02d' "$i").c"
done
{
    echo '#include <openpete_mod_api.h>'
    echo 'int unit_70(void);'
    echo 'int openpete_mod_entry(const openpete_mod_api_t* api,'
    echo '                       openpete_mod_t* self) {'
    echo '    /* Links only if the 70th unit reached the compiler. */'
    echo '    api->log(self, 2, "censrcs: unit_70 = %d", unit_70());'
    echo '    return 0;'
    echo '}'
} > "$CEN/censrcs/src/entry.c"

# More shaders and post-process passes than the old tables held.
cen_mod cenfx
mkdir -p "$CEN/cenfx/shaders" "$CEN/cenfx/src"
{
    echo '#version 450'
    echo '#extension GL_GOOGLE_include_directive : require'
    echo '#define OP_POSTFX_STAGE_FRAGMENT 1'
    echo '#include "openpete_shader_api.glsl"'
    echo 'void main() { op_color = texture(op_prev_pass, op_uv); }'
} > "$CEN/cenfx/shaders/p.frag"
{
    echo '#include <openpete_mod_api.h>'
    echo 'int openpete_mod_entry(const openpete_mod_api_t* api,'
    echo '                       openpete_mod_t* self) {'
    echo '    int frag = -1;'
    echo '    for (int i = 0; i < 300; i++) {'
    echo '        int h = api->shader_register(self, "shaders/p.frag");'
    echo '        if (h >= 0 && frag < 0) frag = h;'
    echo '    }'
    echo '    if (frag < 0) return 0;'
    echo '    for (int i = 0; i < 70; i++) {'
    echo '        int fx = api->postfx_register(self, frag,'
    echo '                                      OP_POSTFX_COMPOSITE, i);'
    echo '        if (fx >= 0) api->postfx_enable(self, fx, 1);'
    echo '    }'
    echo '    return 0;'
    echo '}'
} > "$CEN/cenfx/src/fx.c"

# 33 owner toggles at one tick: the chain owner-state table records an
# entry per owner ever toggled, and the queues carry them in one batch.
cen_toggles=""
for i in $(seq 0 32); do
    cen_toggles="${cen_toggles}200:cen$(printf '%02d' "$i"):0,"
done
cen_toggles="${cen_toggles%,}"

# The boot compiles 69 mods before the run starts. That measured 9 s here
# (the 300 shader registrations name one file, so it compiles once and the
# content-key cache serves the rest), well inside the helper's default
# ceiling; the ceiling is still named rather than inherited, because this
# leg loads a level and a cold machine has neither the disc cache nor the
# compile cache. CEN_SECS reports the run's own wall clock.
# The census is written to a file, not read out of the run's output:
# stderr is dup2'd onto a pipe that the log pump drains, so a burst of
# lines at exit races the pump and loses its tail. A file is not on that
# pipe, so the report arrives whole.
#
# The texel filter and OPENPETE_BOUND_CENSUS make the renderer fill the two
# tables that live in the state it clears at shutdown, before the report. A
# table cleared without a free prints as LOST.
#
# The run is limited to a core of 1 byte: under a core_pattern that pipes to
# a handler (WSL) the kernel ignores a limit of 0 and skips the dump at 1,
# and a crash at exit would else leave a dump of about 2 GB per run.
CEN_TXT="$WORK/census.txt"
rm -f "$CEN_TXT"
cen_core="$(prlimit --pid $$ --core --raw --noheadings --output SOFT 2>/dev/null || true)"
[ -n "$cen_core" ] && prlimit --pid $$ --core=1:
cen_t0=$SECONDS
OPENPETE_MOD_TABLE_CENSUS="$CEN_TXT" OPENPETE_MODS_TOGGLE="$cen_toggles" OPENPETE_BOUND_CENSUS=1 \
    OPENPETE_TERRAIN_CACHE_FORCE=1 RUN_TIMEOUT=300 \
    run_game "$CEN" $((900 + KEY0)) --skip-to-level "$CEN_LEVEL" --texture-filter bilinear \
    --screenshot-on-frame $((880 + KEY0)) \
    --screenshot-output "$WORK/census-{n}.png" > "$WORK/census.log" 2>&1
cen_rc=$?
[ -n "$cen_core" ] && prlimit --pid $$ --core="$cen_core":
CEN_SECS=$((SECONDS - cen_t0))
cen_out="$(cat "$CEN_TXT" 2>/dev/null || true)"
if [ "$cen_rc" -eq 0 ]; then
    ok "census run exited 0"
else
    bad "census run exited $cen_rc"
fi
if grep -q '^bound-words: presents=[1-9]' "$WORK/census.log" && grep -q '^\[bound-census\] ' "$WORK/census.log"; then
    ok "the run filled the renderer's own tables (bound words, bound census)"
else
    bad "the run filled no bound words or took no bound census"
fi
cen_lost="$(printf '%s\n' "$cen_out" | grep '^mod-table: .* LOST' || true)"
if [ -n "$cen_lost" ]; then
    bad "$cen_lost"
elif [ -n "$cen_out" ]; then
    ok "no table was cleared without a free"
fi

# A short report reads as a table that was never measured rather than as
# a failure, so the row count is asserted against the header the report
# prints for exactly that purpose.
cen_tables="$(printf '%s\n' "$cen_out" | sed -n 's/.*mod-table: tables=\([0-9]*\).*/\1/p' | head -1)"
cen_rows="$(printf '%s\n' "$cen_out" | grep -c 'mod-table: [^ =]* count=' || true)"
if [ -n "$cen_tables" ] && [ "$cen_rows" -eq "$cen_tables" ]; then
    ok "census complete: $cen_rows rows, header says $cen_tables (${CEN_SECS}s)"
else
    bad "census truncated: $cen_rows rows printed, header says ${cen_tables:-none}"
fi

# name:former-capacity. Each row must show a high-water above the cap the
# table used to carry. custom_levels fills only on a game that serves
# level ops (Spyro 1).
cen_level_row=custom_levels:64
[ "$PG_GAME" = "spyro-1" ] || cen_level_row=""
for row in \
    mods:64 cfg_slots:64 mod_time:24 present_hooks:16 chains:64 \
    chain_owner_state:32 toggle_queue:16 toggle_sched:16 \
    $cen_level_row arena_rows:8192 arena_owners:64 materials:32 \
    shaders:256 postfx:64 mod_deps:8 mod_bindings:8 mod_cfg_rows:32 \
    mod_cfg_items:8 mod_material_rows:16 mod_levels:4 mod_srcs:64
do
    name="${row%%:*}"; was="${row##*:}"
    line="$(printf '%s\n' "$cen_out" | grep -m1 "mod-table: $name count=")"
    if [ -z "$line" ]; then
        bad "census row $name missing (former cap $was)"
        continue
    fi
    peak="$(printf '%s\n' "$line" | sed -n 's/.*peak=\([0-9]*\).*/\1/p')"
    if [ "${peak:-0}" -gt "$was" ]; then
        ok "$name peak=$peak > was=$was"
    else
        bad "$name peak=${peak:-0} did not pass its former cap $was"
    fi
done

# The sound cache is the one converted table this run cannot reach: it
# fills only when a WAV decodes, and a headless run has no audio device
# to open. Covered by the mod_vec unit test on the same container.
ok "snd_cache CARVE-OUT: no audio device headless, covered by mod_vec_test"
# On a game without level ops the 66 mods carrying [[level]] rows (cen00
# to cen64 and cenrows) each log one refusal; the count proves the rows
# reached registration.
if [ "$PG_GAME" != "spyro-1" ]; then
    n_lref="$(grep -c "\[\[level\]\] row(s) refused - $PG_GAME serves no level ops" \
        "$WORK/census.log" || true)"
    if [ "$n_lref" -eq 66 ]; then
        ok "custom_levels CARVE-OUT: $PG_GAME serves no level ops ($n_lref/66 mods refused their rows)"
    else
        bad "custom_levels: $n_lref/66 level-row refusals on $PG_GAME"
    fi
fi

fi # section games: materials and census

finish
