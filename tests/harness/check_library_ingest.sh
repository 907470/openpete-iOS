#!/usr/bin/env bash
# check_library_ingest.sh - an ingest that stops or fails before its entry is
# complete costs the player nothing but the retry (Spyro 1).
#
# An entry of the disc library is a directory holding disc.bin, disc.cue and
# meta.toml. Headless --ingest launches of the repository's disc, each in a
# sandbox root of its own:
#
#   whole     into an empty library: the entry holds the three files.
#   again     the same disc once more: refused as held, the entry unchanged.
#   stopped   the entry without its meta.toml and disc.cue, as an ingest that
#             stopped after the disc's copy left it, and holding a file of
#             another kind: the ingest completes the entry, boots, and keeps
#             that file.
#   unwritten meta.toml cannot be written (OPENPETE_WRITE_FAIL): the launch
#             fails with the reason, and the library holds no entry and no
#             ingest directory.
#
# Usage: tests/harness/check_library_ingest.sh
# Exit: 0 pass, 1 failures, 64 skip (no binary or disc), 75 build lock.
# xvfb-guard: no-launch (every run is headless)
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
pg_only "" "$@" || exit 2
pg_resolve spyro-1 || exit 64
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
op_build_read_lock "$PG_BIN" library-ingest || exit 75
if [ ! -x "$PG_BIN" ]; then echo "SKIP: no binary at $PG_BIN"; exit 64; fi
if [ ! -f "$PG_DISC" ]; then echo "SKIP: no disc at $PG_DISC"; exit 64; fi
DISC="$(cd "$(dirname "$PG_DISC")" && pwd)/$(basename "$PG_DISC")"

OUT="$(mktemp -d "${TMPDIR:-/tmp}/openpete-library-ingest.XXXXXX")"
trap '{ [ -n "${KEEP_OUT:-}" ] && echo "kept: $OUT"; } || rm -rf "${OUT:?}"; op_sandbox_cleanup' EXIT

fail=0
ROOT="$(op_sandbox_run_root)" || exit 1
LIB="$ROOT/data/openpete/library"

# ingest TAG [ENV=VALUE...]: one launch; its exit code is left in RC.
ingest() {
    local tag="$1"; shift
    op_own_run timeout -k 10 300 env OPENPETE_VIBRATION=0 "OPENPETE_SANDBOX=$ROOT" \
        "OPENPETE_CARD_DIR=$ROOT/cards" "$@" "$PG_BIN" --game spyro-1 --headless --no-config --no-card \
        --mute 1 --ingest "$DISC" --frame-limit 2 </dev/null >"$OUT/$tag.log" 2>&1
    RC=$?
}
entry() { find "$LIB" -mindepth 1 -maxdepth 1 -type d ! -name '.*' | head -n 1; }
entries() { find "$LIB" -mindepth 1 -maxdepth 1 -type d ! -name '.*' | wc -l; }
verdict() { if [ "$2" = ok ]; then echo "$1: $3 PASS"; else echo "$1: $3 FAIL (log below)"; tail -n 15 "$OUT/$1.log"; fail=1; fi; }
whole() { [ -s "$1/disc.bin" ] && [ -s "$1/disc.cue" ] && grep -q '^sha256 = "[0-9a-f]\{64\}"' "$1/meta.toml"; }

ingest whole
E="$(entry)"
[ "$RC" -eq 0 ] && [ "$(entries)" -eq 1 ] && whole "$E" && ok=ok || ok=no
verdict whole $ok "exit $RC, $(entries) entry with its three files"
[ $ok = ok ] || exit 1
cp "$E/meta.toml" "$OUT/meta.before"

ingest again
[ "$RC" -ne 0 ] && grep -q "already holds a disc" "$OUT/again.log" && whole "$E" && ok=ok || ok=no
verdict again $ok "exit $RC, refused as held"

rm -f "${E:?}/meta.toml" "${E:?}/disc.cue"
echo keep > "$E/other.txt"
ingest stopped
[ "$RC" -eq 0 ] && [ "$(entries)" -eq 1 ] && whole "$E" && [ -f "$E/other.txt" ] &&
    grep -q "held no meta.toml; completed" "$OUT/stopped.log" && ok=ok || ok=no
verdict stopped $ok "exit $RC, the entry completed"

rm -rf "${LIB:?}"
ingest unwritten OPENPETE_WRITE_FAIL=meta.toml
[ "$RC" -ne 0 ] && [ "$(entries 2>/dev/null)" -eq 0 ] && grep -q "meta.toml could not be written" "$OUT/unwritten.log" &&
    ok=ok || ok=no
verdict unwritten $ok "exit $RC, $(entries 2>/dev/null) entries left"

[ $fail = 0 ] && echo "check_library_ingest: ALL PASS" || echo "check_library_ingest: FAIL"
exit $fail
