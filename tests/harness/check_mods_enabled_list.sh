#!/usr/bin/env bash
# check_mods_enabled_list.sh - what enabled.txt names is loaded or skipped
# with one true reason (Spyro 1).
#
# One headless launch over a mods directory made here. enabled.txt starts
# with a UTF-8 byte order mark and lists: a declarative mod (its line is the
# marked one: it loads), a damaged zip, a mod for Spyro 2, a folder without a
# manifest, and an id that is nowhere. The log must hold each one's reason,
# and the two sentences about a missing folder or manifest only for the two
# they are true of.
#
# Usage: tests/harness/check_mods_enabled_list.sh
# Exit: 0 pass, 1 failures, 64 skip (no binary or disc), 75 build lock.
# xvfb-guard: no-launch (headless)
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
pg_only "" "$@" || exit 2
pg_resolve spyro-1 || exit 64
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
op_build_read_lock "$PG_BIN" mods-enabled-list || exit 75
if [ ! -x "$PG_BIN" ]; then echo "SKIP: no binary at $PG_BIN"; exit 64; fi
if [ ! -f "$PG_DISC" ]; then echo "SKIP: no disc at $PG_DISC"; exit 64; fi

OUT="$(mktemp -d "${TMPDIR:-/tmp}/openpete-enabled-list.XXXXXX")"
trap '{ [ -n "${KEEP_OUT:-}" ] && echo "kept: $OUT"; } || rm -rf "${OUT:?}"; op_sandbox_cleanup' EXIT
M="$OUT/mods"
mkdir -p "$M/empty" "$M/other"
cp -r mods/declarative-example "$M/first"
sed -i 's/^id *=.*/id = "first"/' "$M/first/mod.toml"
printf '[mod]\nid = "other"\ngame = "spyro-2"\n' > "$M/other/mod.toml"
printf 'PK\003\004 cut short' > "$M/broken.zip"
printf '\357\273\277first\nbroken\nother\nempty\nnowhere\n' > "$M/enabled.txt"

pg_capture "$OUT/run.log" "" -- --no-card --mute 1 --mods-dir "$M" --frame-limit 5 ||
    { echo "the run exited nonzero FAIL"; tail -n 15 "$OUT/run.log"; exit 1; }
fail=0
want() { # NAME COUNT PATTERN
    # A start lists the mods twice (compile, then load): the lines without
    # their time stamps, each once.
    local n; n="$(sed 's/^ *[0-9.]* *//' "$OUT/run.log" | grep -- "$3" | sort -u | wc -l)"
    if [ "$n" -eq "$2" ]; then echo "$1: PASS"; else echo "$1: $n lines of '$3', expected $2 FAIL"; fail=1; fi
}
want "first is named by no line"   0 'enabled.txt names "[^"]*first"'
want "damaged zip"                 1 'broken.zip: not a readable zip'
want "damaged zip, list"           1 'enabled.txt names "broken" - skipped for the reason'
want "other game"                  1 'enabled.txt names "other" - skipped for the reason'
want "no manifest"                 1 'enabled.txt names "empty" but mods/empty/ has no mod.toml'
want "nowhere"                     1 'enabled.txt names "nowhere" but there is no mods/nowhere/'
want "no other missing sentence"   2 'enabled.txt names .*\(but there is no\|has no mod.toml\)'
[ $fail = 0 ] && echo "check_mods_enabled_list: ALL PASS" || { grep -n 'mods' "$OUT/run.log" | head -30; echo "check_mods_enabled_list: FAIL"; }
exit $fail
