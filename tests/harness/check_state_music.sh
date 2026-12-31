#!/usr/bin/env bash
# check_state_music.sh - the music of a savestate made by an earlier run.
#
# Per game two headless runs, each in a process of its own:
#   save  boots into level A and saves a state while its music plays
#   load  boots into level B, loads that state and runs on
# Both write OPENPETE_XA_LOG, the XA decoder's next LBA once per device VBL.
# The state restores the VBL count and the drive head, so from the load on
# the decoder has to stand at the LBA the saving run had at the same VBL. The
# LBA alone does not name the song: eight share an XA file, one a channel.
#
# A row passes when every one of the WINDOW VBLs after the save key's VBL
# that the saving run decoded is in the loading run's log with the same LBA,
# and the last "stream start" line of the loading run after the load has the
# LBA, channel and start VBL of the saving run's last before the save. It is
# VACUOUS (a failure) when the saving run decoded nothing there, or when the
# loading run played that very stream already before the load.
#
# Spyro 2 has one row more: a rewind held back over the start of the level's
# music. The ticks each step replays leave the host's music alone, so the start
# is in the log twice at most: as it was played, and once more as the resumed
# run plays it again. It is VACUOUS when the rewind did not get that far.
#
# Usage: tests/harness/check_state_music.sh [--game SLUG]   (default: all three)
# Exit 0 PASS, 2 FAIL, 64 SKIP (no binary or no disc). Runs from anywhere.
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh

GAMES=(spyro-1 spyro-2 spyro-3)
pg_only "--game: --game=" "$@" || exit 2
[ $# -gt 0 ] && { GAMES=("$(pg_parse_game "$@")") || exit 2; }
SAVE_KEY=3000
LOAD_KEY=3100
WINDOW=200

OUT="${TMPDIR:-/tmp}/openpete-state-music.$$"
mkdir -p "$OUT"
trap 'rm -rf "${OUT:?}"' EXIT

# judge SAVE_XA LOAD_XA STATE SAVE_LOG LOAD_LOG: compare the two decoder logs after the state's VBL.
judge() {
    python3 - "$1" "$2" "$3" "$WINDOW" "$4" "$5" <<'EOF'
import re, struct, sys
sys.path.insert(0, "scripts/lib")
import state_file
a_path, b_path, state, window = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])

def streams(path, mark):
    """The (track, LBA, channel, VBL) of the last stream started before and after the line holding mark."""
    before, _, after = open(path, errors="replace").read().partition(mark)
    pick = lambda t: (re.findall(r"stream start: track (-?\d+) LBA (\d+) chan (\d+) vbl (\d+)", t) or [None])[-1]
    return pick(before), pick(after)

song, _ = streams(sys.argv[5], "savestate: saved ")
own, heard = streams(sys.argv[6], "savestate: loaded ")

def heads(path, after_load):
    """The last LBA logged for each VBL; after a load, whose VBL counter goes back, only the rows from there on."""
    rows = [(int(l.split()[1]), int(l.split()[2])) for l in open(path) if l.startswith("h ")]
    back = [i for i in range(1, len(rows)) if rows[i][0] < rows[i - 1][0]]
    if after_load:
        rows = rows[back[-1]:] if back else []
    return dict(rows)

at = struct.unpack_from("<I", open(state, "rb").read(256), state_file.FIELD_AT["vbl_device"][0])[0]
want = {v: lba for v, lba in heads(a_path, False).items() if at + 2 <= v < at + 2 + window}
got = heads(b_path, True)
same = sum(got.get(v) == lba for v, lba in want.items())
gone = sum(v not in got for v in want)
verdict = ("VACUOUS" if len(want) < window // 2 or not song or own == song else
           "PASS" if same == len(want) and heard == song else "FAIL")
print(f"vbl {at}: song (track, LBA, channel, vbl) saved {song}, played before the load {own}, started after it "
      f"{heard}; VBLs the saving run decoded {len(want)}, at the same LBA after the load {same}, "
      f"silent {gone}: {verdict}")
sys.exit(verdict != "PASS")
EOF
}

ran=0 fail=0
for game in "${GAMES[@]}"; do
    pg_resolve "$game" || exit 64
    if [ ! -x "$PG_BIN" ] || [ ! -f "$PG_DISC" ]; then
        echo "[state-music] $game SKIP (binary or disc missing)"; continue
    fi
    op_build_read_lock "$PG_BIN" state-music || exit 75
    case "$game" in
        spyro-1) A=dark_hollow;  B=toasty ;;
        spyro-2) A=glimmer;      B=idol_springs ;;
        spyro-3) A=sunny_villa;  B=cloud_spires ;;
        *) echo "[state-music] $game SKIP (no levels named)"; continue ;;
    esac
    ran=$((ran + 1))
    d="$OUT/$game"; mkdir -p "$d"
    PG_CAPTURE_TIMEOUT=900
    PG_CAPTURE_ENV=("OPENPETE_XA_LOG=$d/save.xa")
    if ! pg_capture "$d/save.log" "$d/save.xa,$d/a.state" -- --mute 1 --mods "" --no-card \
            --skip-to-level "$A" --frame-limit $((SAVE_KEY + WINDOW + 50)) \
            --state-save-on-frame "$SAVE_KEY" --state-save-output "$d/a.state" </dev/null; then
        echo "[state-music] $game FAIL: the saving run failed"; tail -5 "$d/save.log"; fail=1; continue
    fi
    PG_CAPTURE_ENV=("OPENPETE_XA_LOG=$d/load.xa")
    if ! pg_capture "$d/load.log" "$d/load.xa" -- --mute 1 --mods "" --no-card \
            --skip-to-level "$B" --frame-limit $((SAVE_KEY + WINDOW + 400)) \
            --state-load-on-frame "$LOAD_KEY" --state-load-input "$d/a.state" </dev/null; then
        echo "[state-music] $game FAIL: the loading run failed"; tail -5 "$d/load.log"; fail=1; continue
    fi
    if ! grep -q "loaded $d/a.state" "$d/load.log"; then
        echo "[state-music] $game VACUOUS: the state did not load"; fail=1; continue
    fi
    line="$(judge "$d/save.xa" "$d/load.xa" "$d/a.state" "$d/save.log" "$d/load.log")" || fail=1
    echo "[state-music] $game $A into $B, ${line:-FAIL: no verdict}"
    [ "$game" = spyro-2 ] || continue
    PG_CAPTURE_ENV=()
    if ! pg_capture "$d/rewind.log" "" -- --mute 1 --mods "" --no-card --skip-to-level "$A" \
            --frame-limit 1500 --rewind 30 --rewind-hold 1400:50 </dev/null; then
        echo "[state-music] $game FAIL: the rewound run failed"; tail -5 "$d/rewind.log"; fail=1; continue
    fi
    line="$(python3 - "$d/rewind.log" <<'EOF'
import re, sys
text = open(sys.argv[1], errors="replace").read()
before, _, after = text.partition("rewind: hold 1/")
starts = lambda t: [int(v) for v in re.findall(r"stream start: .* vbl (\d+) \(at", t)]
moved = int((re.findall(r"seeks that moved: (\d+)", text) or ["0"])[-1])
last = (starts(before) or [0])[-1]
low = min(map(int, re.findall(r"rewind: hold \d+/\d+ at f=(\d+)", after)), default=0)
again = starts(after).count(last)
verdict = "VACUOUS" if not last or not moved or low >= last else "PASS" if again <= 1 else "FAIL"
print(f"rewound {moved} steps to frame {low}, over the start at vbl {last}: started {again} times more: {verdict}")
sys.exit(verdict != "PASS")
EOF
)" || fail=1
    echo "[state-music] $game $A ${line:-FAIL: no verdict}"
done
[ $ran -gt 0 ] || exit 64
[ $fail = 0 ] && { echo "[state-music] PASS"; exit 0; }
echo "[state-music] FAIL"
exit 2
