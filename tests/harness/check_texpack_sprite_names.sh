#!/usr/bin/env bash
# check_texpack_sprite_names.sh - one sprite-form texture-pack file replaces
# a sprite in every level whose upload holds its texels at its box, and only
# there.
#
# A block-form pack file names one upload by its hash; a sprite-form file,
# <label>-s<chash>-<box>-<phash>-<bpp>bpp.png, names the texels of its box,
# so the same sprite in two levels' uploads is one file. The dump writes the
# sprite form and an index.tsv row per file giving its block-form name. The
# packs are flat-colour PNGs named from this build's own dump; nothing is
# committed.
#
# Runs, per game, headless --skip-to-level boots to feed key KEY:
#   dump-1, dump-2  levels L1 and L2 with the dump on.
#   sprite-1/2      L1 and L2 with a pack of every sprite file L1's dump
#                   wrote, and the served census on.
#   block-1         L1 with a pack of the block-form names of L1's rows.
#   window-1        L1 as sprite-1, windowed on a private Xvfb display
#                   (--input-lock --vibration 0), so the present thread
#                   composes.
#   nc              Spyro 3 only: Molten Crater with the dump and a pack of
#                   one sprite file (below), census on.
# Checks (each FAIL names the case; zero engagement is a VACUOUS FAIL):
#   (a) one sprite file, SHARED below, serves draws in L1 and in L2 under
#       two different upload hashes (the served census lines).
#   (b) the sprite-only pack serves: served > 0 and every served draw is a
#       sprite draw. A build that reads the sprite form as a symbolic name
#       serves 0.
#   (c) the block-only pack serves block draws: hash > 0, sprite = 0.
#   (d) the windowed run serves sprite draws on the present thread.
#   (e) Spyro 3, negative control: Molten Crater draws `world`
#       736x32+32x32 (8 bpp, palette f502bdcb) from two uploads holding
#       different texels there. The pack holds the sprite file of the first
#       upload's row only: it serves under that upload's hash and under no
#       other, and the nc run's dump shows the second upload drawn at the
#       box (its row is present).
#
# --pre-fix-bin BIN runs only dump-1, sprite-1 and pre-1, which is sprite-1
# on BIN, a build that predates the sprite form:
#   (b0) BIN loads every file of the sprite-only pack (its active line
#        counts them) and serves 0 draws, while this build serves more than
#        0 from the same pack; so (b) separates the two builds.
#
# --skip-to-level binds the ui_atlas annotation to the level's 512,256
# block, so no pack here holds a ui_atlas.png.
#
# Usage: tests/harness/check_texpack_sprite_names.sh [--game SLUG] [--pre-fix-bin BIN]
# KEEP_OUT=1 keeps the run directory and prints its path.
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or xvfb-run), 75 build lock.
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

pg_only "--game: --game= --pre-fix-bin= --pre-fix-bin:" "$@" || exit 2
GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"
PRE_BIN=""
while [ $# -gt 0 ]; do
    case "$1" in
        --pre-fix-bin) PRE_BIN="${2:-}"; shift ;;
        --pre-fix-bin=*) PRE_BIN="${1#--pre-fix-bin=}" ;;
    esac
    shift
done
if [ -n "$PRE_BIN" ] && [ ! -x "$PRE_BIN" ]; then echo "SKIP: no binary at $PRE_BIN"; exit 64; fi
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
op_build_read_lock "$PG_BIN" texpack-sprite-names || exit 75
if [ ! -x "$PG_BIN" ]; then echo "SKIP: no binary at $PG_BIN"; exit 64; fi
if [ ! -f "$PG_DISC" ]; then echo "SKIP: no disc at $PG_DISC"; exit 64; fi
# shellcheck source=scripts/lib/xvfb.sh
source scripts/lib/xvfb.sh
op_xvfb_prefix texpack-sprite-names 1280x960

# SHARED: label, box, palette hash and depth of a sprite both levels draw
# from two uploads (measured on these boots: the same texels at that box).
NC="" NC_SUFFIX=""
case "$GAME" in
    spyro-1) L1=stone_hill L2=dark_hollow KEY=2100
             SHARED="player 1888x32+32x32 26573ce4ab370196 4" ;;
    spyro-2) L1=summer_forest L2=glimmer KEY=1700
             SHARED="player 1920x64+32x32 e315faf55f3f9b62 4" ;;
    spyro-3) L1=sunny_villa L2=seashell_shore KEY=1700
             SHARED="hud 192x117+32x20 66bfd4d7e67f00fb 4"
             NC=molten_crater NC_SUFFIX="-736x32+32x32-f502bdcb3d34de44-8bpp.png" ;;
    *) echo "SKIP: no levels for $GAME"; exit 64 ;;
esac
read -r SH_LABEL SH_BOX SH_PHASH SH_BPP <<<"$SHARED"
SH_SUFFIX="-$SH_BOX-$SH_PHASH-${SH_BPP}bpp.png"

OUT="$(mktemp -d "${TMPDIR:-/tmp}/openpete-texpack-sprite.XXXXXX")"
trap '{ [ -n "${KEEP_OUT:-}" ] && echo "kept: $OUT"; } || rm -rf "${OUT:?}"; op_sandbox_cleanup' EXIT
PG_CAPTURE_TIMEOUT=900

fail=0
bad() { echo "$*"; fail=1; }

# boot TAG LEVEL PACK OUTS [ENV=VALUE...]: one headless --skip-to-level run
# to KEY, with --texpack-dir PACK unless PACK is "-". OUTS (comma-separated,
# may be empty) are removed before the run and must exist after it, as must
# the native shot at KEY.
boot() {
    local tag="$1" level="$2" pack="$3" outs="$4"; shift 4
    local -a packarg=()
    [ "$pack" != - ] && packarg=(--texpack-dir "$pack")
    PG_CAPTURE_ENV=("$@")
    pg_capture "$OUT/$tag.log" "$OUT/${tag}__$KEY-vk.png${outs:+,$outs}" -- \
        --renderer vk --no-card --mute 1 --skip-to-level "$level" "${packarg[@]}" \
        --screenshot-on-frame "$KEY" --screenshot-output "$OUT/${tag}__{n}.png" \
        --frame-limit $((KEY + 10)) || bad "$tag: run exited nonzero FAIL (see $OUT/$tag.log)"
}

# window TAG LEVEL PACK OUT [ENV=VALUE...]: the same run windowed on the
# private Xvfb display, so the present thread composes; OUT is removed before
# the run and must exist after it.
window() {
    local tag="$1" level="$2" pack="$3" out="$4"; shift 4
    local run_root
    rm -f "${OUT:?}/$tag.log" "${out:?}"
    run_root="$(op_sandbox_run_root)" || { bad "$tag: no sandbox root FAIL"; return; }
    op_sandbox_xdg "$run_root" || { bad "$tag: no sandbox XDG FAIL"; return; }
    op_own_run env "OPENPETE_SANDBOX=$run_root" "OPENPETE_CARD_DIR=$run_root/cards" \
        "${OP_SANDBOX_XDG_ENV[@]}" OPENPETE_VIBRATION=0 "$@" \
        "${OP_XVFB[@]}" timeout -k "$OP_OWN_GRACE" "$PG_CAPTURE_TIMEOUT" "$PG_BIN" \
        --no-config --disc "$PG_DISC" --disc-cache 0 "${PG_RUN_ARGS[@]}" \
        --no-card --mute 1 --vibration 0 --input-lock --background 1 \
        --renderer vk --window 1280x960 --skip-to-level "$level" --texpack-dir "$pack" \
        --frame-limit $((KEY + 10)) </dev/null >"$OUT/$tag.log" 2>&1 ||
        bad "$tag: run exited nonzero FAIL (see $OUT/$tag.log)"
    rm -rf "${run_root:?}"
    [ -f "$out" ] || bad "$tag: $out not written FAIL"
}

# served LOG FIELD: a count from the shutdown line
# "[texpack] served=N draws (symbolic=N hash=N sprite=N)".
served() { sed -n "s/^\[texpack\] served=.*[( ]$2=\([0-9]*\).*/\1/p" "$1" | tail -1; }
served_total() { sed -n 's/^\[texpack\] served=\([0-9]*\) .*/\1/p' "$1" | tail -1; }
# census_draws CENSUS FILE THASH [THREAD]: the draws a census credits to a
# file under an upload hash (on one thread, else summed), 0 when none.
census_draws() {
    awk -F'\t' -v f="$2" -v h="$3" -v t="${4:-}" \
        '$1 == f && $2 == h && (t == "" || $3 == t) { n += $4 } END { print n + 0 }' "$1" 2>/dev/null || echo 0
}

mkdir -p "$OUT/dump-1" "$OUT/dump-2" "$OUT/dump-nc" "$OUT/dump-nc2"
boot dump-1 "$L1" - "$OUT/dump-1/index.tsv" "OPENPETE_TEXPACK_DUMP_DIR=$OUT/dump-1"
if [ -z "$PRE_BIN" ]; then
    boot dump-2 "$L2" - "$OUT/dump-2/index.tsv" "OPENPETE_TEXPACK_DUMP_DIR=$OUT/dump-2"
    [ -n "$NC" ] && boot dump-nc "$NC" - "$OUT/dump-nc/index.tsv" "OPENPETE_TEXPACK_DUMP_DIR=$OUT/dump-nc"
fi

# The packs and the targets, from the dumps' index.tsv rows.
python3 - "$OUT" "$SH_LABEL" "$SH_SUFFIX" "$NC_SUFFIX" <<'EOF' || { echo "packs FAILED"; exit 1; }
import os, re, struct, sys, zlib
out, sh_label, sh_suffix, nc_suffix = sys.argv[1:5]
row = b"\x00" + bytes((0, 255, 0, 255)) * 8
def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 8, 8, 8, 6, 0, 0, 0)) +
       chunk(b"IDAT", zlib.compress(row * 8)) + chunk(b"IEND", b""))
def rows(d):
    path = f"{out}/{d}/index.tsv"
    if not os.path.exists(path): return []
    got = []
    for line in open(path):
        sprite, _, block = line.rstrip("\n").partition("\t")
        m = re.match(r"^[a-z0-9]+-([0-9a-f]{16})-", block)
        if m and re.match(r"^[a-z0-9]+-s[0-9a-f]{16}-", sprite) and os.path.exists(f"{out}/{d}/{sprite}"):
            got.append((sprite, block, m.group(1)))
    return got
def pack(name, files):
    os.makedirs(f"{out}/{name}", exist_ok=True)
    for f in files: open(f"{out}/{name}/{f}", "wb").write(png)
    return len(files)
r1, r2 = rows("dump-1"), rows("dump-2")
ns = pack("pack-sprite", {s for s, _, _ in r1})
nb = pack("pack-block", {b for _, b, _ in r1})
t1 = [(s, h) for s, _, h in r1 if s.startswith(sh_label + "-") and s.endswith(sh_suffix)]
t2 = {(s, h) for s, _, h in r2 if s.startswith(sh_label + "-") and s.endswith(sh_suffix)}
shared = [(s, h1, h2) for s, h1 in t1 for s2, h2 in t2 if s2 == s and h2 != h1]
with open(f"{out}/targets.txt", "w") as f:
    f.write("shared %s %s %s\n" % shared[0] if shared else "shared - - -\n")
    nc = [(s, h) for s, _, h in rows("dump-nc") if s.startswith("world-") and s.endswith(nc_suffix)] if nc_suffix else []
    if len(nc) == 2 and nc[0][1] != nc[1][1] and nc[0][0] != nc[1][0]:
        pack("pack-nc", [nc[0][0]])
        f.write("nc %s %s %s\n" % (nc[0][0], nc[0][1], nc[1][1]))
    else:
        f.write("nc - - - %d\n" % len(nc))
print(f"rows: L1 {len(r1)}, L2 {len(r2)}; packs: sprite {ns}, block {nb}; shared targets {len(shared)}")
EOF
NSPRITE="$(find "$OUT/pack-sprite" -name '*.png' | wc -l)"
boot sprite-1 "$L1" "$OUT/pack-sprite" "$OUT/sprite-1.census" "OPENPETE_TEXPACK_SERVED_CENSUS=$OUT/sprite-1.census"

# (b) the sprite-only pack serves sprite draws only.
tot="$(served_total "$OUT/sprite-1.log")" spr="$(served "$OUT/sprite-1.log" sprite)"
line="(b) sprite-only pack ($NSPRITE files): served=${tot:-?} sprite=${spr:-?}"
if [ "${tot:-0}" -gt 0 ] && [ "${spr:-0}" -eq "${tot:-0}" ]; then echo "$line PASS"
elif [ "$NSPRITE" -eq 0 ]; then bad "$line VACUOUS FAIL"; else bad "$line FAIL"; fi

# (b0) the same pack on a build that predates the sprite form serves 0.
if [ -n "$PRE_BIN" ]; then
    FIX_BIN="$PG_BIN" PG_BIN="$PRE_BIN"
    boot pre-1 "$L1" "$OUT/pack-sprite" ""
    PG_BIN="$FIX_BIN"
    ptot="$(served_total "$OUT/pre-1.log")"
    pact="$(sed -n 's/^\[texpack\] replacement pack active: \([0-9]*\) entries.*/\1/p' "$OUT/pre-1.log" | tail -1)"
    line="(b0) $PRE_BIN: pack entries=${pact:-?} of $NSPRITE files, served=${ptot:-?}; this build served=${tot:-?}"
    if [ "${pact:-0}" -eq "$NSPRITE" ] && [ "${ptot:-1}" -eq 0 ] && [ "${tot:-0}" -gt 0 ]; then echo "$line PASS"
    elif [ "${pact:-0}" -ne "$NSPRITE" ] || [ "${tot:-0}" -eq 0 ]; then bad "$line VACUOUS FAIL"
    else bad "$line FAIL"; fi
    [ $fail = 0 ] && echo "check_texpack_sprite_names ($GAME, --pre-fix-bin): ALL PASS" ||
        echo "check_texpack_sprite_names ($GAME, --pre-fix-bin): FAIL"
    exit $fail
fi

read -r _ SH_FILE SH_T1 SH_T2 < <(grep '^shared ' "$OUT/targets.txt")
[ "$SH_FILE" != - ] || bad "(a) no sprite name ending $SH_SUFFIX in both levels' index.tsv under two upload hashes VACUOUS FAIL"

boot sprite-2 "$L2" "$OUT/pack-sprite" "$OUT/sprite-2.census" "OPENPETE_TEXPACK_SERVED_CENSUS=$OUT/sprite-2.census"
boot block-1 "$L1" "$OUT/pack-block" ""
window window-1 "$L1" "$OUT/pack-sprite" "$OUT/window-1.census" "OPENPETE_TEXPACK_SERVED_CENSUS=$OUT/window-1.census"

# (a) one file, two levels, two upload hashes.
if [ "$SH_FILE" != - ]; then
    d1="$(census_draws "$OUT/sprite-1.census" "$SH_FILE" "$SH_T1")"
    d2="$(census_draws "$OUT/sprite-2.census" "$SH_FILE" "$SH_T2")"
    line="(a) $SH_FILE: $L1 upload $SH_T1 draws=$d1, $L2 upload $SH_T2 draws=$d2"
    if [ "$d1" -gt 0 ] && [ "$d2" -gt 0 ]; then echo "$line PASS"; else bad "$line FAIL"; fi
fi

# (c) the block-only pack serves block draws only.
hash="$(served "$OUT/block-1.log" hash)" spr="$(served "$OUT/block-1.log" sprite)"
line="(c) block-only pack ($(find "$OUT/pack-block" -name '*.png' | wc -l) files): hash=${hash:-?} sprite=${spr:-?}"
if [ "${hash:-0}" -gt 0 ] && [ "${spr:-1}" -eq 0 ]; then echo "$line PASS"
elif [ "${hash:-0}" -eq 0 ]; then bad "$line VACUOUS FAIL"; else bad "$line FAIL"; fi

# (d) present-thread sprite draws in the windowed run.
pres="$(awk -F'\t' '$3 == "present" && $1 ~ /^[a-z0-9]+-s[0-9a-f]+-/ { n += $4 } END { print n + 0 }' "$OUT/window-1.census" 2>/dev/null || echo 0)"
simd="$(awk -F'\t' '$3 == "sim" { n += $4 } END { print n + 0 }' "$OUT/window-1.census" 2>/dev/null || echo 0)"
line="(d) windowed: present-thread sprite draws=$pres, guest-thread draws=$simd"
if [ "$pres" -gt 0 ]; then echo "$line PASS"; else bad "$line FAIL"; fi

# (e) the negative control.
if [ -n "$NC" ]; then
    read -r _ NC_FILE NC_TA NC_TB _ < <(grep '^nc ' "$OUT/targets.txt")
    if [ "$NC_FILE" = - ]; then
        bad "(e) $NC: index.tsv holds no two rows ending $NC_SUFFIX with different uploads and texels VACUOUS FAIL"
    else
        boot nc "$NC" "$OUT/pack-nc" "$OUT/nc.census,$OUT/dump-nc2/index.tsv" \
            "OPENPETE_TEXPACK_SERVED_CENSUS=$OUT/nc.census" \
            "OPENPETE_TEXPACK_DUMP_DIR=$OUT/dump-nc2"
        da="$(census_draws "$OUT/nc.census" "$NC_FILE" "$NC_TA")"
        db="$(awk -F'\t' -v h="$NC_TB" '$2 == h { n += $4 } END { print n + 0 }' "$OUT/nc.census" 2>/dev/null || echo 0)"
        drawn_b="$(awk -F'\t' -v h="$NC_TB" -v s="$NC_SUFFIX" \
            'index($2, "-" h "-") && substr($2, length($2) - length(s) + 1) == s { n++ } END { print n + 0 }' \
            "$OUT/dump-nc2/index.tsv" 2>/dev/null || echo 0)"
        line="(e) $NC $NC_FILE: upload $NC_TA draws=$da, upload $NC_TB (other texels, drawn rows $drawn_b) draws=$db"
        if [ "$da" -gt 0 ] && [ "$drawn_b" -gt 0 ] && [ "$db" -eq 0 ]; then echo "$line PASS"
        elif [ "$da" -eq 0 ] || [ "$drawn_b" -eq 0 ]; then bad "$line VACUOUS FAIL"
        else bad "$line FAIL"; fi
    fi
fi

[ $fail = 0 ] && echo "check_texpack_sprite_names ($GAME): ALL PASS" ||
    echo "check_texpack_sprite_names ($GAME): FAIL"
exit $fail
