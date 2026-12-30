#!/usr/bin/env bash

# tests/harness/check_psx_oracle.sh - run openpete --psxtrace-verify against a
# trace of the reference emulator (SCPH-1001 BIOS). The trace's per-tick
# oracle hashes (one per gameplay-state region) are value-equality
# compared against openpete's live hashes; first mismatch = first leak.
#
# Rows flagged cd_load_transient in the manifest (the moby pools and the
# main-image state the level load fills or advances while sectors arrive)
# legitimately diverge for a load's duration (openpete lands a read
# instantly; the reference lands it over the load's VBLs) and re-converge;
# the verifier tolerates a divergence there that heals within the window
# when it opens inside a load span (a CdRead the reference issued at the
# record, or a load burst still open); one opening outside is a gameplay
# burst, held to the row's ratchet table like GTE and VBL events.
# Rows flagged gameplay_neutral or host_precision are hashed and logged and
# never stop the verifier. Any other row differing, or a transient that never
# re-converges, does. The verdict holds every one of these divergences to the
# golden's list of tolerated differences, and a golden without one to none.
#
# Usage:
#   tests/harness/check_psx_oracle.sh [--game SLUG [--recipe PATH]] [--truncate VBLS] [--tolerated FILE] [trace-path] [-- <extra openpete flags>]
#
# --game SLUG (default spyro-1) sources games/SLUG/oracle.conf: the golden's
# path, the disc, the openpete binary and the flags the run needs. The
# golden is derived from the disc and the reference build and is
# not committed: when it is missing the script exits 64 and names the command
# that captures it (scripts/capture_golden.sh, about 20 min for 20k records), or
# 2 when another recorder's set lies where this checkout's belongs.
# A recipe names the emulator its golden comes from (REFERENCE, a row of
# tests/harness/references.tsv; without one, `earlier`): the golden and every
# sidecar must carry that reference's id, a reference the table marks `never`
# is not captured again, and a golden scripts/capture_golden.sh made must
# match its manifest (tools/reference/golden_manifest.py). REFERENCE_CLOCK=1
# in a recipe makes its row the clock row (OPENPETE_ORACLE_CLOCK below), and
# LOAD_WINDOWS=1 beside it lets a region differ inside the golden's load windows.
# --recipe PATH sources another recipe of the game in place of its
# oracle.conf (games/spyro-3/oracle-card.conf: with a card),
# and the capture it names uses the same recipe. A recipe that sets
# CARD1_FIXTURE (the slot 1 card image its capture exported) runs openpete
# with a scratch copy of that image as --card1, so the fixture itself is
# never written; a missing fixture beside a present golden exits 64, unless
# the recipe defines `card1_fixture_make DST`, which writes it first. A
# recipe that also sets CARD1_END (the slot 1 card the capture exported
# after its last record) fails the run unless the card openpete left is
# byte-identical to it; OPENPETE_ORACLE_CARD_OUT=PATH keeps openpete's card.
# A recipe whose reference imports CARD1_IMPORT, the card another recipe's
# capture left (CARD1_SOURCE_RECIPE, e.g. games/spyro-3/oracle-card-save.conf),
# needs that recipe's golden first when the card is missing.
#
# Anything after `--` is forwarded verbatim to the openpete binary, so the
# same golden can be used to prove a feature with a game-side producer is
# gameplay-neutral - run openpete WITH the feature flag against the same
# golden; a PASS means the flag changed no gameplay-state region:
#   tests/harness/check_psx_oracle.sh -- --no-lod
#   tests/harness/check_psx_oracle.sh -- --renderer psycross
#   tests/harness/check_psx_oracle.sh custom.bin -- --no-lod
# Every run feeds the native renderer: OPENPETE_HEADLESS_NATIVE=1 brings it
# up surfaceless, so the game-side scene feeders and the per-VBL headless
# device services run every tick as under a window, and a native-path flag
# (--aspect, --fov, --lod, --ssaa) reaches the feed it configures. Nothing is
# composed. The run must print a `native-feed:` exit row with fed > 0, else
# the verdict is VACUOUS (exit 3); a forwarded `--renderer psycross` runs no
# native renderer and is exempt. With OPENPETE_TERRAIN_CACHE_FORCE set to a
# value other than 0 the run must also print a `tercache:` exit row with
# bakes > 0, else VACUOUS (exit 3): the forced leg never baked a sector into
# the terrain cache (llvmpipe refuses the cache without FORCE). A Windows exe
# renders on the machine's GPU, where the cache is on by itself, and owes the
# row without FORCE; `--terrain-cache 0` turns the cache off. A forwarded `--sector-visibility filled`
# or `auto` on Spyro 2 or 3 owes a `sector-filled:` exit row with an engaged
# load window, else VACUOUS (exit 3). A forwarded `--runahead N` owes the
# armed line, no disarm and at least one speculation, else VACUOUS (exit 3);
# the reference's schedule refuses every rollback, so that leg checks
# speculative execution against the reference. The sub-tick re-extract and
# the live compose run only under a window: the windowed row covers them.
# (Flags with values need the `--` separator so the value isn't mistaken
#  for the trace path.)
#
# Defaults (from games/SLUG/oracle.conf):
#   trace-path: the recipe's GOLDEN, the 20,000 ticks of the attract demo (four
#               level loads and more, and gameplay) as this checkout's recorder
#               has them, tests/golden/SLUG/ares/<id>/psxtrace-demo-20k.bin
#   binary:     build/linux-release/openpete
#   disc:       env $OPENPETE_DISC or the recipe's
#
# Windows exe: OPENPETE_BIN=build/windows-mingw/openpete.exe runs the same
# gate on the Windows build from WSL. Every OPENPETE_* variable set when the
# exe starts (the ones this script exports and the caller's) crosses through
# scripts/lib/wslenv.sh, a value that names an existing path translated
# to its Windows spelling; the disc, trace and card
# arguments are passed as Windows paths. Flags forwarded after `--` are
# passed verbatim. The exe's CRLF line ends are stripped from the log. The
# windowed row (OPENPETE_ORACLE_WINDOWED) needs the Linux binary.
#
#
# Env knobs:
#   OPENPETE_BIN, OPENPETE_DISC
#   OPENPETE_ORACLE_WINDOWED=1 windowed row: native renderer in a real window
#                         under llvmpipe, eager present thread; FAIL unless the
#                         present thread presented, at least one sub-tick
#                         re-extract was made and one intermediate scene
#                         presented, the present-thread write refusal armed,
#                         and the scene-ring and present-thread exit counts
#                         reconcile (published = rendered + render refusals +
#                         superseded; rendered = presented + swapchain
#                         refusals + discarded + queue drops); with
#                         OPENPETE_SUBTICK_RAM_GUARD=1 also FAIL on a `GUEST
#                         RAM WRITTEN` line, a guard hit or zero armed
#                         presents (needs a display and the lvp
#                         ICD, else SKIP); pair with --truncate since
#                         the run paces to the display, and with
#                         `-- --render-fps N` above the tick rate so
#                         intermediate presents are planned at all
#   OPENPETE_ORACLE_REEXTRACT=1 re-extract row: headless, with
#                         OPENPETE_HEADLESS_REEXTRACT=1 (every non-drawing VBL
#                         re-extracts the scene through the sub-tick view, then
#                         makes the mods' present flush) and
#                         OPENPETE_SUBTICK_RAM_GUARD=1 (guest RAM read-only in
#                         the view and the flush); FAIL on a `GUEST RAM
#                         WRITTEN` line or a guard hit, VACUOUS at zero
#                         re-extracts, view opens, view restores, staged
#                         spans, armed presents or armed windows; not with
#                         OPENPETE_ORACLE_WINDOWED
#   OPENPETE_FRAME_LIMIT  refused: a short run is asked for with --truncate
#   OPENPETE_ORACLE_REQUIRE=1 an absent golden, binary, disc or display fails
#                         the row instead of skipping it
#   OPENPETE_ORACLE_RESULT=PATH writes the verdict there as JSON
#   OPENPETE_ORACLE_RECORDS (default 20000) - the record count the golden
#                         must carry and the run must consume for a PASS
#   PSXTRACE_KEEP_GOING=1   compare every record, don't stop at the first
#                         difference no list holds
#   OPENPETE_PSXTRACE_*, OPENPETE_GTE_* and the rest scripts/lib/oracle_inputs.sh
#                         lists are refused: they change the verdict.
#                         OPENPETE_ORACLE_ALLOW_KNOBS=<reason> admits them, and
#                         the verdict is then ALTERED (exit 5) at best. Any
#                         other variable or forwarded flag is named after
#                         `with:` in the verdict line
#   OPENPETE_ORACLE_CLOCK=1 the clock row, as REFERENCE_CLOCK=1 in a recipe: sets OPENPETE_PSXTRACE_CLOCK_REPLAY=1,
#                         so openpete delivers the reference's in-work
#                         VBLANKs (<trace>.vblpos) at their recorded function
#                         entries and charges the SPU envelope to the
#                         reference's exact clock (<trace>.spuq) and its SPU
#                         register accesses (<trace>.spureg); needs
#                         the three sidecars; zero VBLANKs delivered, zero
#                         libspu calls or zero register accesses charged is
#                         VACUOUS (exit 3)
#
# --truncate VBLS stops the run after VBLS emulated VBLANKs. Such a run
# compares the golden's first records only, exactly as many as the golden's
# VBLANK stamps give (the recipe's VBL_OFFSET), and its best verdict is
# TRUNCATED.
#
# This script prepares and launches; tools/oracle_verdict.py decides, from
# what the row owes and the run's log. The last line of the output is
# `[psx-oracle] verdict: ...`; only a full green row's begins with
# `verdict: PASS`.
#
# Exit codes:
#   0   PASS: every record compared, every owed check ran, nothing found
#   2   FAIL: a difference, a fault, a run that ended early, or an input that
#       is there and is not what the row needs (a golden or sidecar of another
#       reference, a wrong BIOS or disc, a missing sidecar, a refused knob)
#   3   VACUOUS: something the row owes never engaged
#   4   TRUNCATED: a run asked to be short found nothing in what it compared
#   5   ALTERED: a run under a declared escape found nothing
#   64  SKIP: the golden, the reference build, the binary, the disc or the
#       display is absent; ctest counts it with the passes
#   75  the build directory is held by a build
set -euo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/oracle_inputs.sh
source scripts/lib/oracle_inputs.sh

# Unattended launcher: silence controller vibration for every run this script
# starts. Vibration ships on by default, which is right for a player and wrong
# for a scripted run - no player uses the pad, and the buzzing shows
# up in no log, so it would never surface on its own. Set here rather than at
# each invocation because this script builds its argument list in more than one
# place, and a flag appended to the wrong one is a silent miss.
# (scripts/fences/rumble_guard.py enforces this.)
export OPENPETE_VIBRATION=0
# OpenAL's own null device, which every machine can open: a sound device that
# does not open is then an error of the run like any other.
export ALSOFT_DRIVERS=null
# A failed thread-role check (openpete_thread_roles.h) aborts the run, so a
# role or seal violation on a gated path fails the gate instead of a log line.
export OPENPETE_THREAD_ROLE_FATAL=1
# A store into guest RAM through a pointer the present thread resolved
# aborts the run (core/psx/cpu.c); only a windowed row starts that thread.
# Negative control: OPENPETE_PRESENT_FAULT_STORE=1 makes every present-thread
# render rewrite one guest word (core/runtime/present_thread.c); the windowed
# run must abort.
export OPENPETE_PRESENT_RAM_ASSERT=1

# The player's memory cards are never opened: runs boot on scratch cards.
source scripts/lib/scratch_cards.sh
# A signal to this script stops the game process it started (op_own_run).
source scripts/lib/own_children.sh
# PsyCross's GL and the native renderer's Vulkan run on the CPU rasterizers.
# shellcheck source=scripts/lib/swrender.sh
source scripts/lib/swrender.sh
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
sw_render_env

# The native feed rides every run (see the header); the exit row is checked
# below.
export OPENPETE_HEADLESS_NATIVE=1

# Split args at `--`: an optional [trace-path] before, openpete pass-through
# flags after. Lets `check_psx_oracle.sh -- --no-lod` test a feature flag
# against the default golden without naming the trace.
PASSTHRU=()
TRACE=""
GAME="spyro-1"
_sep=0
_game_next=0
RECIPE=""
_recipe_next=0
TRUNCATE=0
_truncate_next=0
TOLERATED=""
_tolerated_next=0
for _a in "$@"; do
    if   (( _game_next ));      then GAME="$_a"; _game_next=0
    elif (( _recipe_next ));    then RECIPE="$_a"; _recipe_next=0
    elif (( _sep ));            then PASSTHRU+=("$_a")
    elif [[ "$_a" == "--" ]];   then _sep=1
    elif [[ "$_a" == "--game" ]]; then _game_next=1
    elif (( _truncate_next ));  then TRUNCATE="$_a"; _truncate_next=0
    elif [[ "$_a" == "--recipe" ]]; then _recipe_next=1
    elif [[ "$_a" == "--truncate" ]]; then _truncate_next=1
    elif (( _tolerated_next )); then TOLERATED="$_a"; _tolerated_next=0
    elif [[ "$_a" == "--tolerated" ]]; then _tolerated_next=1
    elif [[ -z "$TRACE" ]];     then TRACE="$_a"
    else                             PASSTHRU+=("$_a")
    fi
done
# absent TEXT: something the row needs is not there. A skip, which ctest counts
# with the passes; OPENPETE_ORACLE_REQUIRE=1 makes it a failure.
# wrong TEXT: something is there and is not what the row needs, or the call is
# malformed. Always a failure.
absent() {
    printf '[psx-oracle] %s\n' "$1" >&2
    if [[ "${OPENPETE_ORACLE_REQUIRE:-0}" != 0 ]]; then
        echo "[psx-oracle] verdict: FAIL (not run, and OPENPETE_ORACLE_REQUIRE is set)" >&2
        exit 2
    fi
    echo "[psx-oracle] verdict: SKIP (nothing was compared)" >&2
    exit 64
}
wrong() {
    printf '[psx-oracle] %s\n' "$1" >&2
    echo "[psx-oracle] verdict: FAIL (not run)" >&2
    exit 2
}
# An older verdict never survives a run that stops before it has one; a path
# that holds anything else is not the caller's to write.
if [[ -n "${OPENPETE_ORACLE_RESULT:-}" && -e "$OPENPETE_ORACLE_RESULT" ]]; then
    python3 -c 'import json, sys; sys.exit("verdict" not in json.load(open(sys.argv[1])))' "$OPENPETE_ORACLE_RESULT" 2>/dev/null \
        || [[ ! -s "$OPENPETE_ORACLE_RESULT" ]] || wrong "OPENPETE_ORACLE_RESULT=$OPENPETE_ORACLE_RESULT exists and is no verdict"
    rm -f "${OPENPETE_ORACLE_RESULT:?}"
fi
for _a in "$@"; do
    [[ "$_a" != *[[:cntrl:]]* ]] || wrong "an argument holds a control character"
done
[[ "$TRUNCATE" =~ ^(0|[1-9][0-9]{0,8})$ && ( "$TRUNCATE" != 0 || " $* " != *" --truncate "* ) ]] && (( ! _truncate_next && ! _game_next && ! _recipe_next && ! _tolerated_next )) \
    || wrong "--truncate, --game, --recipe and --tolerated each need a value, --truncate a count of VBLs"
op_oracle_flags "${PASSTHRU[@]}"
op_oracle_environment
CONF="${RECIPE:-games/$GAME/oracle.conf}"
[[ -f "$CONF" ]] || wrong "no recipe: $CONF"
CAPTURE_RECIPE=()
[[ -n "$RECIPE" ]] && CAPTURE_RECIPE=(--recipe "$RECIPE")
GOLDEN=""; REPLAY=""; ENDS_THERE=""; VBL_OFFSET=""; MOVIE=""; FRAMES=""; DISC=""; RUN_ARGS=(); CAPTURE_ARGS=(); MODE_RT_CLEARED_MIN=""; READS_RT_CLEAR_MAX=""; CARD1_FIXTURE=""; CARD1_END=""; CARD1_IMPORT=""; CARD1_SOURCE_RECIPE=""; CONSTANT_REGIONS_REASON=""; EXIT_LIMIT=120; REFERENCE=earlier; REFERENCE_CLOCK=0; LOAD_WINDOWS=0
declare -A CONSTANT_REGION_REASON=()
# shellcheck disable=SC1090
source "$CONF"
TRACE="${TRACE:-$GOLDEN}"
# shellcheck source=scripts/lib/reference.sh
source scripts/lib/reference.sh
op_reference "$REFERENCE" || wrong "$CONF names the reference '$REFERENCE'"
# archive_holds: whether the archive has this recipe's set, whole and of the id
# asked for. ARCHIVE_SAYS is what it has otherwise. A set of the same id but of
# another recipe, record count or address list is not this recipe's.
ARCHIVE="${XDG_DATA_HOME:-$HOME/.local/share}/openpete/golden-archive/$REFERENCE-${REF_ID:0:8}/$GAME"
ARCHIVE_SAYS=""
archive_holds() {
    local said
    ARCHIVE_SAYS="no set of $REFERENCE ${REF_ID:0:8} at $ARCHIVE"
    [[ -f "$ARCHIVE/$(basename "$GOLDEN")" ]] || return 1
    said="$(op_golden_accepted "$GAME" "$ARCHIVE/$(basename "$GOLDEN")" 2>&1)" && return 0
    ARCHIVE_SAYS="the set at $ARCHIVE is not whole or not this recipe's ($(grep -m1 '^\[' <<< "$said" || true))"
    return 1
}
# advice: what to do about a golden that is gone, not whole or of another id.
# It names the folder a set belongs in, never the path the caller gave, and
# neither a deletion nor a copy over a file: one recorded by a reference no
# script can run is the only record of it.
advice() {
    if [[ "$REF_CAPTURE" != yes ]]; then
        echo "restore its own files from a copy and delete none: reference '$REFERENCE' cannot be captured again"
    elif archive_holds; then
        echo "this recipe's set lies in $ARCHIVE. It belongs in $(realpath -m "$(dirname "$GOLDEN")"): move what is there into a folder of its own first, then copy the set; copy over no file and delete none"
    else
        echo "$ARCHIVE_SAYS: capture one into a new folder, scripts/capture_golden.sh --game $GAME --recipe $CONF --out NEW_FOLDER/$(basename "$GOLDEN"), and delete none"
    fi
}
if [[ "$REFERENCE_CLOCK" != 0 ]]; then
    export OPENPETE_ORACLE_CLOCK=1
elif [[ "$LOAD_WINDOWS" != 0 ]]; then
    wrong "$CONF sets LOAD_WINDOWS without REFERENCE_CLOCK: the windows are those of the replayed reads"
fi
BIN="${OPENPETE_BIN:-build/linux-release/openpete}"
# Spyro 3: arm the store watch over the code ranges the anti-piracy scans
# hash (games/spyro-3/scan_watch.h). A store there logs `antipiracy: FAIL
# watch:`, which fails the run below; the run must print the watch's exit
# row, so a watch that never armed fails too.
SCAN_WATCH=0
if [[ "$GAME" == "spyro-3" ]]; then
    export OPENPETE_S3_SCAN_WATCH=1
    SCAN_WATCH=1
fi
DISC="${OPENPETE_DISC:-$DISC}"

# A recipe whose card fixture is derived (it defines `card1_fixture_make DST`,
# a deterministic writer) writes the fixture when it is missing, before a
# capture imports it or a run copies it.
if [[ -n "$CARD1_FIXTURE" && ! -f "$CARD1_FIXTURE" ]] && declare -F card1_fixture_make >/dev/null; then
    mkdir -p "$(dirname "$CARD1_FIXTURE")"
    card1_fixture_make "$CARD1_FIXTURE" || {
        wrong "card fixture $CARD1_FIXTURE: the recipe's card1_fixture_make failed"
    }
    echo "[psx-oracle] card fixture $CARD1_FIXTURE written by the recipe's card1_fixture_make"
fi

# The golden is generated, not committed, and never here: a capture takes the
# machine for an hour and is made when it is asked for. Where the recipe names
# a folder by the recorder's id and another recorder's set lies beside it, the
# checkout's goldens are out of date, which is a failure and not an absence.
if [[ ! -f "$TRACE" ]]; then
    if [[ "$TRACE" != "$GOLDEN" ]]; then
        wrong "trace not found: $TRACE"
    fi
    if [[ "$REF_CAPTURE" != yes ]]; then
        absent "golden $TRACE missing, and its reference ('$REFERENCE') cannot be captured any more"
    fi
    _why="golden $TRACE missing; $(advice)"
    if [[ "$(basename "$(dirname "$TRACE")")" == "${REF_ID:0:8}" ]]; then
        _others=()
        for _f in "$(dirname "$(dirname "$TRACE")")"/{,*/}"$(basename "$TRACE")"; do
            [[ ! -f "$_f" ]] || _others+=("$_f")
        done
        (( ! ${#_others[@]} )) || wrong "$_why. Beside it lies a set of another recorder, which this checkout does not replay: ${_others[*]}"
    fi
    absent "$_why"
fi
if [[ ! -x "$BIN" ]]; then
    absent "binary missing: $BIN - run cmake --build --preset linux-release"
fi
# Hold the build directory against a build for the whole run (build_lock.sh).
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
op_build_read_lock "$BIN" psx-oracle || exit 75
if [[ ! -f "$DISC" ]]; then
    absent "disc not found: $DISC (override with OPENPETE_DISC=)"
fi
# A Windows exe reads only the environment WSLENV names and Windows paths.
WIN_EXE=0
if [[ "$BIN" == *.exe ]]; then
    WIN_EXE=1
    if ! command -v wslpath >/dev/null; then
        absent "$BIN is a Windows exe and wslpath is missing (not WSL)"
    fi
    if [[ "${OPENPETE_ORACLE_WINDOWED:-0}" != 0 ]]; then
        wrong "OPENPETE_ORACLE_WINDOWED needs the Linux binary (llvmpipe under Xvfb)"
    fi
    # shellcheck source=scripts/lib/wslenv.sh
    source scripts/lib/wslenv.sh
fi
# bin_path PATH: PATH as the binary reads it (the Windows spelling for an exe).
bin_path() { op_program_path "$BIN" "$1"; }

# The golden and its sidecars name the reference that captured them; one of
# another id is evidence no capture reproduces.
_foreign=()
_build="$(python3 -m tools.psxtrace_format info "$TRACE" | sed -n 's/^scm_hash=//p')"
GOLDEN_BUILD="${_build:--}"
[[ "$_build" == "$REF_ID" ]] || _foreign+=("$TRACE (${_build:-no id})")
for _f in "$TRACE".*; do
    _build="$(head -c 400 "$_f" | head -1 | tr -d '\0' | grep -aoE '\bbuild=[0-9a-f]{40}' | cut -d= -f2 || true)"
    [[ -z "$_build" || "$_build" == "$REF_ID" ]] || _foreign+=("$_f ($_build)")
done
if (( ${#_foreign[@]} )); then
    if [[ "$REF_CAPTURE" == yes && "$GOLDEN_BUILD" == "$(tr -d ' \n' < tests/harness/reference-head.txt)" ]]; then
        echo "[psx-oracle] the path is wrong: $TRACE is a recording of the earlier reference, which nothing can capture again. Change none of its files; this recipe's golden is $GOLDEN" >&2
    else
        echo "[psx-oracle] $(advice)" >&2
    fi
    wrong "not captured by reference '$REFERENCE' $REF_ID: ${_foreign[*]}"
fi
op_golden_accepted "$GAME" "$TRACE" \
    || { echo "[psx-oracle] $(advice)" >&2; wrong "golden $TRACE is not the one that was captured, or not with this checkout, BIOS and disc"; }
if [[ ! -f "$TRACE.gte" ]]; then
    wrong "golden $TRACE has no .gte sidecar: the GTE hash row could not run"
fi

# The golden must be the full run: its header record count equals the
# expected count, and the verdict below is a PASS only when the run consumed
# every record. A truncated capture is self-consistent (the capture module
# patches the header to the records written) and would otherwise pass.
RECORDS="${OPENPETE_ORACLE_RECORDS:-${FRAMES:-20000}}"
[[ "$RECORDS" == "${FRAMES:-20000}" ]] || ALLOWED+=("OPENPETE_ORACLE_RECORDS=$RECORDS, the recipe says ${FRAMES:-20000}")
TRACE_RECORDS="$(python3 -m tools.psxtrace_format info "$TRACE" | sed -n 's/^version=.* frames=\([0-9]*\) .*/\1/p')"
if [[ "$TRACE_RECORDS" != "$RECORDS" ]]; then
    wrong "golden $TRACE holds ${TRACE_RECORDS:-?} records, expected $RECORDS (OPENPETE_ORACLE_RECORDS)"
fi

# The clock row: the reference's recorded clock positions replayed, gated
# on the strict GTE hash row.
CLOCK="${OPENPETE_ORACLE_CLOCK:-0}"
if [[ "$CLOCK" != "0" ]]; then
    for _sc in vblpos spuq spureg; do
        if [[ ! -f "$TRACE.$_sc" ]]; then
            wrong "OPENPETE_ORACLE_CLOCK=1: no $TRACE.$_sc; $(advice)"
        fi
    done
    export OPENPETE_PSXTRACE_CLOCK_REPLAY=1
    # With load windows a region may differ, but only while a recorded load
    # runs (core/diag/psxtrace_loads.c).
    if [[ "$LOAD_WINDOWS" != 0 ]]; then export OPENPETE_PSXTRACE_LOAD_WINDOWS=1; fi
    echo "[psx-oracle] clock replay: $TRACE.vblpos $TRACE.spuq $TRACE.spureg"
fi

EXTRA=()
[[ "${PSXTRACE_KEEP_GOING:-0}" != "0" ]] && EXTRA+=(--psxtrace-keep-going)

# Every sidecar the recipe's capture flags record must sit beside the
# golden: a golden copied without one replays without that part of the
# reference's schedule and diverges in a way that reads as an engine defect.
_missing="$(python3 tools/reference/sidecar_check.py --missing "$TRACE" -- "${CAPTURE_ARGS[@]}")" || wrong "tools/reference/sidecar_check.py failed"
if [[ -n "$_missing" ]]; then
    echo "[psx-oracle] $(advice)" >&2
    wrong "golden $TRACE: sidecars its recipe $CONF records are missing: ${_missing//$'\n'/ }"
fi
# The reference's schedule: openpete consumes these beside the golden and
# runs under the reference's VBL, read and seed timing (psxtrace_schedule.c).
for _sc in vsync loads srand cdctl cdirq padcmd cdsync spuxfer sio0 card watch; do
    [[ -f "$TRACE.$_sc" ]] && echo "[psx-oracle] schedule: $TRACE.$_sc"
done
# The GTE hash row: from the golden's <trace>.gte sidecar the
# run folds every gte_execute call per record interval and the verifier
# compares it with the reference's row (core/diag/psxtrace_verify.c).
export OPENPETE_GTE_HASH=1
echo "[psx-oracle] gte hash: $TRACE.gte"

# The tolerated differences: the row's own list when it has one, else none.
# The verifier stops the run at a row the list does not hold, and the verdict
# compares the whole run with it (tools/oracle_tolerated.py). The list's name
# is the golden's, with its reference before it for one this checkout builds
# and `-clock` after it for a clock row of the earlier reference.
if [[ -z "$TOLERATED" ]]; then
    _row="$(basename "$TRACE" .bin)"
    if [[ "$REFERENCE" != earlier ]]; then _row="$REFERENCE-$_row"; elif [[ "$CLOCK" != "0" ]]; then _row+=-clock; fi
    TOLERATED="games/$GAME/manifest/tolerated/$_row.toml"
    [[ -f "$TOLERATED" ]] || TOLERATED=strict
elif [[ "$TOLERATED" != strict && ! -f "$TOLERATED" ]]; then
    wrong "no list of tolerated differences: $TOLERATED"
fi
export OPENPETE_PSXTRACE_RATCHET="$TOLERATED"
echo "[psx-oracle] tolerated differences: $TOLERATED"

# A card-present recipe: openpete runs on a scratch copy of the card the
# reference booted with, so a write the game makes never reaches the fixture
# and every run starts from the captured image.
CARD_DIR=""
if [[ -n "$CARD1_FIXTURE" ]]; then
    # -L: a worktree links its fixtures; the size is the target's.
    if [[ "$(stat -L -c %s "$CARD1_FIXTURE" 2>/dev/null || echo 0)" != 131072 ]]; then
        wrong "card fixture $CARD1_FIXTURE is missing or not 131072 bytes; $(advice)"
    fi
    CARD_DIR="$(mktemp -d "${TMPDIR:-/tmp}/psx-oracle-card.XXXXXX")"
    cp "$CARD1_FIXTURE" "$CARD_DIR/card1.mcr"
    chmod u+w "$CARD_DIR/card1.mcr"   # the game saves on it, also where the recording is kept read-only
    RUN_ARGS+=(--card1 "$(bin_path "$CARD_DIR/card1.mcr")")
    echo "[psx-oracle] card fixture: $CARD1_FIXTURE (slot 1, scratch copy) sha256 $(sha256sum < "$CARD_DIR/card1.mcr" | cut -c1-64)"
fi

# The recipe's flags first: a caller's pass-through flag overrides them (the
# options parser takes the last occurrence).
PASSTHRU=("${RUN_ARGS[@]}" "${PASSTHRU[@]}")
[[ "${PSXTRACE_KEEP_GOING:-0}" == 0 ]] || WITH+=("PSXTRACE_KEEP_GOING=$PSXTRACE_KEEP_GOING")
[[ ${#PASSTHRU[@]} -gt 0 ]] && \
    echo "[psx-oracle] openpete flags: ${PASSTHRU[*]}"

# Without --truncate only a belt: the run ends at the golden's last record,
# which the 20k-tick demo reaches at about 37k VBLs.
LIMIT=200000
if (( TRUNCATE )); then
    LIMIT="$TRUNCATE"
    [[ "$VBL_OFFSET" =~ ^[0-9]+$ ]] || wrong "$CONF gives no VBL_OFFSET: how far a short run gets is not known for its golden"
    echo "[psx-oracle] short run: --truncate $TRUNCATE; its verdict is at best TRUNCATED (exit 4)"
fi
# The card a run boots with, its end state and the rest of what the row reads
# are never where an output goes.
op_oracle_outputs "$TRACE" "$TRACE".* "$CARD1_FIXTURE" "$CARD1_END" "$CARD1_IMPORT" "$MOVIE" "${MOVIE:+$MOVIE.args}" "$CONF" "$DISC" "$BIN" "$TOLERATED" "${REPLAY:-games/$GAME/manifest/replay.txt}"
# The evidence of this run alone: its console log, its expectation and its
# verdict lie in a directory no other run knows. What the caller asked for by
# path (OPENPETE_ORACLE_LOG, _RESULT, _CARD_OUT) is copied there at the end,
# after the verdict.
VERDICT_DIR="$(mktemp -d "${TMPDIR:-/tmp}/psx-oracle-run.XXXXXX")"
LOG="$VERDICT_DIR/run.log"
# The temporary log and the card scratch copy go with the run.
_oracle_cleanup() {
    [[ -z "${OPENPETE_ORACLE_LOG:-}" || ! -f "$LOG" ]] || cp "$LOG" "$OPENPETE_ORACLE_LOG" || echo "[psx-oracle] the log could not be copied to $OPENPETE_ORACLE_LOG" >&2
    [[ -z "$CARD_DIR" ]] || rm -rf "${CARD_DIR:?}"
    [[ -z "$VERDICT_DIR" ]] || rm -rf "${VERDICT_DIR:?}"
    op_scratch_cards_cleanup
}
trap _oracle_cleanup EXIT
[[ -z "${OPENPETE_ORACLE_LOG:-}" ]] || rm -f "${OPENPETE_ORACLE_LOG:?}"

# OPENPETE_ORACLE_WINDOWED=1: the windowed row. Headless never starts the
# present thread, native extraction's live path or eager production, so a
# write that path could make into a hashed row is unreachable by the
# headless gate. The windowed run draws with the native renderer under
# software Vulkan (llvmpipe) in a real window at the display's cadence,
# and its verdict counts only when the present thread presented.
MODE=(--headless)
OP_XVFB=()
WINDOWED="${OPENPETE_ORACLE_WINDOWED:-0}"
if [[ "$WINDOWED" != "0" ]]; then
    # The window is on a private Xvfb display (scripts/lib/xvfb.sh).
    op_xvfb_set 1280x960 || absent "windowed row: $OP_XVFB_WHY"
    echo "[psx-oracle] display: $OP_XVFB_DESC"
    if [[ "${VK_ICD_FILENAMES:-}" != *lvp_icd* ]]; then
        absent "windowed row needs the llvmpipe Vulkan driver (lvp_icd.x86_64.json)"
    fi
    MODE=(--renderer vk --window 640x480)
    echo "[psx-oracle] windowed: native renderer under llvmpipe, present thread active"
fi

# OPENPETE_ORACLE_REEXTRACT=1: the re-extract row. Headless never runs the
# re-extract body (the guest render code the sub-tick view brackets) or the
# mods' sub-tick present flush; this row runs both at every non-drawing VBL
# with the RAM guard armed, at headless speed.
REEXTRACT="${OPENPETE_ORACLE_REEXTRACT:-0}"
if [[ "$REEXTRACT" != "0" ]]; then
    if [[ "$WINDOWED" != "0" ]]; then
        wrong "OPENPETE_ORACLE_REEXTRACT is a headless row; unset OPENPETE_ORACLE_WINDOWED"
    fi
    export OPENPETE_HEADLESS_REEXTRACT=1
    export OPENPETE_SUBTICK_RAM_GUARD=1
    echo "[psx-oracle] re-extract: every non-drawing VBL re-extracts through the sub-tick view, RAM guard armed"
fi

set +e
# --mute 1 sits before PASSTHRU so a forwarded `-- --mute 0` still wins
# (the options parser takes the last occurrence).
# --no-config: the gate's verdict must not depend on whatever openpete.toml
# happens to sit next to the exe or in the runner's home directory.
# --mods "": no mod runs, so no custom-level song can reach the music route
# and the run's XA path is the stock one the golden was captured against.
# A forwarded --mods-dir is a mod run by intent (the modtest harness and
# check_mods.sh gate mods against the oracle): the fixture's enabled.txt
# then selects the mods, as it does outside the gate.
MODS_OFF=(--mods "") MODS_GIVEN=0
for _a in "${PASSTHRU[@]}"; do
    [[ $_a == --mods-dir || $_a == --mods-dir=* ]] && MODS_OFF=() MODS_GIVEN=1
done
# A Windows exe gets every OPENPETE_* variable now set, as the Linux child
# inherits them: the sandbox, card directory and thread-role report through
# the helper's own translated entries, any other value naming an existing
# path (a `/` in it) as its Windows path, the rest verbatim. The Mesa selection
# (sw_render_env) stays behind: the exe renders on the Windows GPU.
LAUNCH_ENV=()
if (( WIN_EXE )); then
    _fwd=(); _names=()
    while IFS= read -r _k; do
        case "$_k" in
            OPENPETE_SANDBOX|OPENPETE_CARD_DIR|OPENPETE_THREAD_ROLE_REPORT|OPENPETE_THREAD_ROLE_FATAL|OPENPETE_CARD_GUARD)
                _names+=("$_k"); continue ;;
        esac
        _v="${!_k}"
        [[ "$_v" == */* && -e "$_v" ]] && _v="$(bin_path "$_v")"
        _fwd+=("$_k=$_v"); _names+=("$_k")
    done < <(compgen -e | grep '^OPENPETE_' | sort)
    wslenv_forward "${_fwd[@]}"
    LAUNCH_ENV=(env "${WSLENV_ARGS[@]}")
    # Engagement: a Windows process started with the same environment must
    # read every name; one that does not cross makes the run VACUOUS. A
    # cmd.exe that prints nothing at all has not answered: it is asked up to
    # three times, what it said instead is printed, and the verdict line names
    # the try that succeeded.
    for _try in 1 2 3; do
        _seen="$(cd /mnt/c 2>/dev/null; "${LAUNCH_ENV[@]}" cmd.exe /d /c set OPENPETE_ 2>"$VERDICT_DIR/cmd.err" | tr -d '\r' || true)"
        [[ -z "$_seen" ]] || break
        echo "[psx-oracle] windows exe: cmd.exe gave no answer (try $_try of 3): $(tr -d '\r' < "$VERDICT_DIR/cmd.err" | tr '\n' ' ')" >&2
    done
    if [[ -z "$_seen" ]]; then
        echo "[psx-oracle] verdict: VACUOUS (not run)" >&2
        exit 3
    fi
    (( _try == 1 )) || WITH+=("cmd.exe answered on try $_try")
    _lost=()
    for _k in "${_names[@]}"; do
        grep -q "^$_k=" <<<"$_seen" || _lost+=("$_k")
    done
    if (( ${#_lost[@]} )); then
        echo "[psx-oracle] windows exe: did not cross WSLENV: ${_lost[*]}" >&2
        echo "[psx-oracle] verdict: VACUOUS (not run)" >&2
        exit 3
    fi
    mapfile -t _recv < <(grep -E "^($(IFS='|'; echo "${_names[*]}"))=" <<<"$_seen")
    echo "[psx-oracle] windows exe: received ${_recv[*]}"
fi
set -e

# What the row owes, then the verdict (tools/oracle_verdict.py). The forwarded
# flags decide some of it: the renderer the run selected (vk by default) owes
# a fed scene, a runahead depth a speculation. The
# last occurrence of a flag counts, as in the options parser.
flag_value() {
    local name="$1" value="$2" i
    for (( i = 0; i < ${#PASSTHRU[@]}; i++ )); do
        case "${PASSTHRU[$i]}" in
            "$name")   value="${PASSTHRU[$((i + 1))]:-}" ;;
            "$name"=*) value="${PASSTHRU[$i]#"$name"=}" ;;
        esac
    done
    printf '%s\n' "$value"
}
# is VALUE...: 1 when every value is set and not 0, else 0.
is() { local v; for v in "$@"; do [[ -n "$v" && "$v" != 0 ]] || { echo 0; return; }; done; echo 1; }
json_lines() { python3 -c 'import json, sys; print(json.dumps([l for l in sys.stdin.read().split("\n") if l]))'; }

_native=1; [[ "$(flag_value --renderer vk)" == psycross ]] && _native=0
# Filled sector visibility is the default on the games with a position-keyed
# PVS; a call that names it owes a sector it drew, a default run its walks.
_filled=-
if [[ "$GAME" != spyro-1 && "$_native" == 1 ]]; then
    case "$(flag_value --sector-visibility "${OPENPETE_SECTOR_VISIBILITY:-default}")" in
        filled) _filled=engaged ;;
        default|auto) _filled=walked ;;
    esac
fi
# The terrain cache is owed when it is forced, and by a Windows exe, whose GPU
# takes it without, unless the call turns it off.
_cache="$(is "$_native" "${OPENPETE_TERRAIN_CACHE_FORCE:-0}")"
if (( WIN_EXE )); then _cache="$(is "$_native" "$(flag_value --terrain-cache "${OPENPETE_TERRAIN_CACHE:-1}")")"; fi
_runahead="$(flag_value --runahead 0)"
_schedule=0; [[ -f "$TRACE.vsync" ]] && _schedule=1
_boot_waits=0; [[ ! -f "$TRACE.vsync" ]] || _boot_waits="$(awk '$1 ~ /^[0-9]+$/ && $2 == 0 && $3 >= 0 { n++ } END { print n + 0 }' "$TRACE.vsync")"
# Owed by the recording, not by what the run says it loaded.
_memory=0; [[ -f "$TRACE.mem" ]] && _memory=1
_card_left=- _card_reference=-
[[ -n "$CARD_DIR" ]] && _card_left="$CARD_DIR/card1.mcr" _card_reference="${CARD1_END:--}"
# How the golden is replayed is stored for it, by golden and timing: by its
# reference and name for one this checkout builds, wherever the file lies, so
# that a control's copy is held to the same numbers.
if [[ "$REFERENCE" != earlier ]]; then
    _replay="$REFERENCE/$(basename "$TRACE" .bin)"
else
    _replay="$(python3 tools/oracle_goldens.py name "$GAME" "$TRACE")"
fi
_replay="${REPLAY:-games/$GAME/manifest/replay.txt}:${_replay#"$GAME"/} $( [[ "$CLOCK" == 0 ]] && echo stock || echo clock)"
# Runahead settles several VBLANKs in one turn of the host loop, so what is
# counted once a turn has other numbers at each depth.
[[ "$_runahead" == 0 ]] || _replay+=" runahead $_runahead"
_replay+="${ENDS_THERE:+ $TRUNCATE}"
# The records a short run consumes: openpete's VBLANK count and the golden's
# stamps differ by one number over the whole golden, the recipe's VBL_OFFSET.
_reach=0
(( TRUNCATE == 0 )) || _reach="$(python3 -m tools.psxtrace_format reach "$TRACE" "$((TRUNCATE + VBL_OFFSET))")"
if [[ -n "${DEMO_VBLS:-}" ]]; then
    _end="$((DEMO_VBLS + VBL_OFFSET))"
    [[ "$(python3 -m tools.psxtrace_format reach "$TRACE" "$_end")" == "$FRAMES" && "$(python3 -m tools.psxtrace_format reach "$TRACE" "$((_end - 1))")" != "$FRAMES" ]] \
        || wrong "the recipe's DEMO_VBLS=$DEMO_VBLS is not the VBLANK of the recording's last record"
fi
_disc="$(python3 tools/oracle_goldens.py disc "$DISC")"
_constants="$(for _r in "${!CONSTANT_REGION_REASON[@]}"; do printf '%s\t%s\n' "$_r" "${CONSTANT_REGION_REASON[$_r]}"; done |
    python3 -c 'import json, sys; print(json.dumps(dict(l.rstrip("\n").split("\t", 1) for l in sys.stdin)))')"
RESULT="$VERDICT_DIR/verdict.json"
# judge CODE LOG: what the run owes, then the verdict on LOG, of a run that
# ended with CODE, as this function's status.
judge() {
    rm -f "${RESULT:?}" "${VERDICT_DIR:?}/expect.json"
    op_module_digests "$BIN" "$2"
    python3 tools/oracle_verdict.py expect "$VERDICT_DIR/expect.json" \
        game="$GAME" golden="$TRACE" opened="$(bin_path "$TRACE")" golden_build="$GOLDEN_BUILD" reference="$REFERENCE" reference_id="$REF_ID" \
        records="$RECORDS" truncate="$TRUNCATE" reach="$_reach" exit_code="$1" binary="$(sha256sum < "$BIN" | cut -c1-64)" module="$MODULE" module_ran="$MODULE_RAN" disc="$_disc" \
        gte=1 tolerated="$TOLERATED" \
        clock="$(is "$CLOCK")" replay="$_replay" load_windows="$(is "${OPENPETE_PSXTRACE_LOAD_WINDOWS:-0}")" schedule="$_schedule" boot_waits="$_boot_waits" memory="$_memory" \
        windowed="$(is "$WINDOWED")" mods="$(is "$MODS_GIVEN")" reextract="$(is "$REEXTRACT")" ram_guard="$(is "${OPENPETE_SUBTICK_RAM_GUARD:-0}")" \
        native_feed="$_native" terrain_cache="$_cache" sector_filled="$_filled" \
        runahead="$_runahead" scan_watch="$SCAN_WATCH" ident_audit="$(is "${OPENPETE_IDENT_AUDIT:-}")" \
        card_left="$_card_left" card_reference="$_card_reference" \
        music_rt_cleared_min="${MODE_RT_CLEARED_MIN:--1}" music_rt_clear_max="${READS_RT_CLEAR_MAX:--1}" \
        constant_regions="$_constants" constant_reason="${CONSTANT_REGIONS_REASON:--}" allowed="$(printf '%s\n' "${ALLOWED[@]}" | json_lines)" with="$(printf '%s\n' "${WITH[@]}" | json_lines)" \
        || echo "[psx-oracle] no expectation was written; the verdict below fails" >&2
    python3 tools/oracle_verdict.py judge "$VERDICT_DIR/expect.json" "$2" --out "$RESULT"
}

set +e
# The run and its tee are one background job the script waits on, so a
# TERM, INT or HUP to the script stops them (scripts/lib/own_children.sh);
# its status is the binary's. The CR of a Windows exe's CRLF line ends is
# dropped, so every log match below reads the same text. A run that says its
# end and is still there EXIT_LIMIT seconds later is stopped; when nothing else
# is wrong with it, it is made once more, on the card it began with. The verdict
# says so, and a second one is a FAIL.
# --input-lock 1 sits before PASSTHRU: a connected pad never reaches the
# guest pad buffer, and a forwarded `-- --input-lock 0` still wins.
[[ -z "$CARD_DIR" ]] || cp "$CARD_DIR/card1.mcr" "$VERDICT_DIR/card1.before"
for _try in 1 2; do
op_own_run python3 tools/run_to_its_end.py "$LOG" "$EXIT_LIMIT" \
    "${OP_XVFB[@]}" "${LAUNCH_ENV[@]}" "$BIN" "${MODE[@]}" \
    --no-config \
    "${MODS_OFF[@]}" \
    --disc "$(bin_path "$DISC")" --disc-cache 0 \
    --mute 1 --input-lock 1 \
    --psxtrace-verify "$(bin_path "$TRACE")" \
    --frame-limit "$LIMIT" \
    "${EXTRA[@]}" \
    "${PASSTHRU[@]}"
rc=$?
(( _try == 1 )) && grep -aq '^\[psx-oracle\] stopped: ' "$LOG" || break
# Judged as if it had ended there: whatever else is wrong with it is the
# verdict, and no second run takes its place.
grep -av '^\[psx-oracle\] stopped: ' "$LOG" > "$VERDICT_DIR/hung.log"
judge 0 "$VERDICT_DIR/hung.log" > "$VERDICT_DIR/hung.txt" 2>&1
case $? in 0|4|5) ;; *) echo "[psx-oracle] the run hung at its exit, and more than that is wrong with it"; break ;; esac
echo "[psx-oracle] the run hung at its exit; it is made once more"
WITH+=("a second try, the first hung at its exit")
[[ -z "$CARD_DIR" ]] || cp "$VERDICT_DIR/card1.before" "$CARD_DIR/card1.mcr"
done
set -e

verdict=0
judge "$rc" "$LOG" || verdict=$?
# Any other code is a judge that died; green needs its result file.
case "$verdict" in 0|3|4|5) [[ -s "$RESULT" ]] || verdict=2 ;; *) verdict=2 ;; esac
[[ -z "${OPENPETE_ORACLE_RESULT:-}" || ! -f "$RESULT" ]] || cp "$RESULT" "$OPENPETE_ORACLE_RESULT"
[[ -z "${OPENPETE_ORACLE_CARD_OUT:-}" || -z "$CARD_DIR" ]] || cp "$CARD_DIR/card1.mcr" "$OPENPETE_ORACLE_CARD_OUT"
exit "$verdict"
