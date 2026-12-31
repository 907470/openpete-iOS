#!/usr/bin/env bash
# check_texpack_state_restore.sh - a texture pack replaces and the dump
# writes the textures of a level reached by loading a savestate.
#
# The texture-pack registry names each VRAM upload by its rect and the hash
# of its source; a state restore replaces VRAM without an upload, so the
# state carries the registry beside VRAM (the texture-registry section) and
# the load puts back the identities of the textures it puts back. Without
# the section a process that never ran the level's uploads resolves none of
# its textures: no replacement serves and the dump writes none of them.
#
# Legs, per game, every run headless with a native capture so the renderer
# resolves textures:
#   save      --skip-to-level LEVEL with the dump on; saves a state at feed
#             key SAVE. The level's upload hashes are the entries of the
#             state's texture-registry section; the pack is one flat 8x8
#             PNG per dumped sprite file whose index.tsv row's block name
#             carries one of them (a sprite name carries no upload hash).
#   full      boots to the title (Spyro 1: into Artisans), loads the state
#             at key LOAD (the level's uploads never ran in this process),
#             runs to END with the
#             pack and the dump on: the restore verifies more than 0
#             entries live, the pack serves more than 0 draws, and the dump
#             writes more than 0 files whose index.tsv rows carry the
#             level's upload hashes.
#   stripped  the same with the state rewritten as a version 7 file, which
#             has no texture-registry section (the files written before the
#             section existed): 0 served and 0 level files dumped. The leg
#             shows the row separates a build without the section from one
#             with it; a nonzero count is a VACUOUS failure (the level's
#             uploads ran before the load).
# The pack is generated from this run's own dump; nothing is committed.
#
# Usage: tests/harness/check_texpack_state_restore.sh [--game SLUG]
# KEEP_OUT=1 keeps the run directory and prints its path.
# Exit: 0 pass, 1 failures, 64 skip (no binary or disc).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

pg_only "--game: --game=" "$@" || exit 2
GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
op_build_read_lock "$PG_BIN" texpack-state-restore || exit 75
if [ ! -x "$PG_BIN" ]; then echo "SKIP: no binary at $PG_BIN"; exit 64; fi
if [ ! -f "$PG_DISC" ]; then echo "SKIP: no disc at $PG_DISC"; exit 64; fi

# LOAD_ARGS: where the restoring process is when it loads. Spyro 2 and 3
# load from the title; Spyro 1's title parks at another VSync call than a
# level does, so its state loads only from inside a level, here another one.
# Spyro 1's skip-to-level reaches the level at VBL 1636 and hands control
# over at 2021, so its keys sit later.
SAVE=1600 LOAD=300 END=1900 LOAD_ARGS=()
case "$GAME" in
    spyro-1) LEVEL=stone_hill SAVE=2400 LOAD=2200 END=2700
             LOAD_ARGS=(--skip-to-level artisans) ;;
    spyro-2) LEVEL=scorch ;;
    spyro-3) LEVEL=sunrise_spring ;;
    *) echo "SKIP: no level for $GAME"; exit 64 ;;
esac

OUT="$(mktemp -d "${TMPDIR:-/tmp}/openpete-texpack-restore.XXXXXX")"
trap '{ [ -n "${KEEP_OUT:-}" ] && echo "kept: $OUT"; } || rm -rf "${OUT:?}"; op_sandbox_cleanup' EXIT
PG_CAPTURE_TIMEOUT=900

fail=0
bad() { echo "$*"; fail=1; }

# save: the level's dump and the state.
mkdir -p "$OUT/dump-save"
PG_CAPTURE_ENV=("OPENPETE_TEXPACK_DUMP_DIR=$OUT/dump-save")
pg_capture "$OUT/save.log" "$OUT/save.state" -- \
    --renderer vk --no-card --skip-to-level "$LEVEL" \
    --state-save-on-frame "$SAVE" --state-save-output "$OUT/save.state" \
    --screenshot-on-frame $((SAVE + 100)) --screenshot-output "$OUT/save__{n}.png" \
    --frame-limit $((SAVE + 110)) || { echo "save run FAILED (see $OUT/save.log)"; exit 1; }

# The level's upload hashes, the pack, and the stripped copy of the state.
python3 - "$OUT" <<'EOF' || { echo "pack and stripped state FAILED"; exit 1; }
import os, re, struct, sys, zlib
sys.path.insert(0, "scripts/lib")
import state_file
out = sys.argv[1]
b = open(f"{out}/save.state", "rb").read()
sec = state_file.section(b, "texture-registry")
texreg = len(sec)
assert texreg >= 8, f"no texture-registry section ({texreg} bytes)"
tmagic, count = struct.unpack_from("<II", sec, 0)
assert tmagic == 0x31525054 and texreg == 8 + 16 * count, (hex(tmagic), count, texreg)
hashes = {"%016x" % struct.unpack_from("<Q", sec, 8 + 16 * i + 8)[0] for i in range(count)}
open(f"{out}/level-hashes.txt", "w").write("".join(h + "\n" for h in sorted(hashes)))

# One flat magenta 8x8 RGBA PNG per dumped sprite file of a level upload:
# index.tsv rows are <sprite name> TAB <block name>, and the block name
# carries the upload hash after its label.
row = b"\x00" + bytes((255, 0, 255, 255)) * 8
def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 6, 0, 0, 0)) +
       chunk(b"IDAT", zlib.compress(row * 8)) + chunk(b"IEND", b""))
os.makedirs(f"{out}/pack", exist_ok=True)
files = set()
for line in open(f"{out}/dump-save/index.tsv"):
    sprite, _, block = line.rstrip("\n").partition("\t")
    m = re.match(r"^[a-z0-9]+-([0-9a-f]{16})-", block)
    if m and m.group(1) in hashes and os.path.exists(f"{out}/dump-save/{sprite}"):
        files.add(sprite)
for f in files:
    open(f"{out}/pack/{f}", "wb").write(png)
print(f"level uploads: {count} live entries; pack: {len(files)} files")

# The version 7 layout: the v7 header and no texture-registry section.
hdr_end = state_file.sections(b)["header"][1]
v7 = bytearray(b[:state_file.header_bytes(7)] + b[hdr_end:len(b) - texreg])
struct.pack_into("<I", v7, 4, 7)
state_file.sections(v7)
open(f"{out}/stripped.state", "wb").write(v7)
EOF
npack=$(find "$OUT/pack" -name '*.png' | wc -l)
[ "$npack" -gt 0 ] || { echo "save: the dump wrote no file of the level's uploads VACUOUS FAIL"; exit 1; }

# Count the dumped files whose index.tsv row carries one of the level's
# upload hashes in its block name.
level_dumps() {
    local d="$1" n=0 sprite block h
    [ -f "$d/index.tsv" ] || { echo 0; return; }
    while IFS=$'\t' read -r sprite block; do
        [ -e "$d/$sprite" ] || continue
        h="$(printf '%s\n' "$block" | sed -n 's/^[a-z0-9]*-\([0-9a-f]\{16\}\)-.*/\1/p')"
        [ -n "$h" ] && grep -qx "$h" "$OUT/level-hashes.txt" && n=$((n + 1))
    done < "$d/index.tsv"
    echo "$n"
}

for leg in full stripped; do
    st="$OUT/save.state"
    [ "$leg" = stripped ] && st="$OUT/stripped.state"
    mkdir -p "$OUT/dump-$leg"
    PG_CAPTURE_ENV=("OPENPETE_TEXPACK_DUMP_DIR=$OUT/dump-$leg")
    pg_capture "$OUT/$leg.log" "" -- \
        --renderer vk --no-card --texpack-dir "$OUT/pack" "${LOAD_ARGS[@]}" \
        --state-load-on-frame "$LOAD" --state-load-input "$st" \
        --screenshot-on-frame "$END" --screenshot-output "$OUT/${leg}__{n}.png" \
        --frame-limit $((END + 10)) || bad "$leg: run exited nonzero FAIL (see $OUT/$leg.log)"
    if ! grep -q "loaded $st" "$OUT/$leg.log"; then
        bad "$leg: the state did not load VACUOUS FAIL"
        continue
    fi
    live="$(sed -n 's/^\[texpack\] guest restore: \([0-9]*\) entries verified live.*/\1/p' "$OUT/$leg.log" | tail -1)"
    served="$(sed -n 's/^\[texpack\] served=\([0-9]*\) .*/\1/p' "$OUT/$leg.log" | tail -1)"
    dumped="$(level_dumps "$OUT/dump-$leg")"
    line="$leg: verified live=${live:-?} served=${served:-?} level files dumped=$dumped (pack $npack)"
    if [ "$leg" = full ]; then
        if [ "${live:-0}" -gt 0 ] && [ "${served:-0}" -gt 0 ] && [ "$dumped" -gt 0 ]; then
            echo "$line PASS"
        else
            bad "$line FAIL"
        fi
    elif [ "${served:-1}" -eq 0 ] && [ "$dumped" -eq 0 ]; then
        echo "$line PASS"
    else
        bad "$line VACUOUS FAIL"
    fi
done
[ $fail = 0 ] && echo "check_texpack_state_restore ($GAME): ALL PASS" ||
    echo "check_texpack_state_restore ($GAME): FAIL"
exit $fail
