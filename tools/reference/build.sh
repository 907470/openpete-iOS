#!/usr/bin/env bash
# tools/reference/build.sh - compile the reference recorder: ares's
# PlayStation core, without its desktop program, linked to host.cpp.
#
# Runs in the developer image (scripts/setup_reference.sh starts it there),
# reads third_party/reference/ares (the pinned, patched checkout) and writes
# third_party/reference/build. The output, reference-capture, carries the id
# tools/reference/reference_id.sh prints. The id names the commit and the
# patch, not the files compiled, so a checkout that is anything else is
# refused, before the first compile and after the last. One build runs at a
# time; another waits.
# Knob: OPENPETE_REFERENCE_JOBS, compiler processes (default nproc).
set -euo pipefail
cd "$(dirname "$0")/../.."
TREE="$PWD"
SRC="$TREE/third_party/reference/ares"
OUT="$TREE/third_party/reference/build"
JOBS="${OPENPETE_REFERENCE_JOBS:-$(nproc)}"
ID="$(tools/reference/reference_id.sh)"
[[ -d "$SRC/.git" ]] || { echo "[reference-build] no checkout at $SRC; run scripts/setup_reference.sh" >&2; exit 64; }

exec 8> "$TREE/third_party/reference/build.lock"
flock -n 8 || { echo "[reference-build] waiting for another build"; flock 8; }

# The working tree against COMMIT plus ares.patch, held in an index of its
# own: prints each changed, missing or additional file, ignored ones included.
# Every step returns on failure itself: errexit is off where the caller tests
# the result, and an index without the patch would accept a bare checkout.
checkout_changes() {
    local git=(git -c "safe.directory=*" "--git-dir=$SRC/.git" "--work-tree=$SRC")
    export GIT_INDEX_FILE="$OUT/expected.index"
    cd "$SRC" || return 1
    "${git[@]}" read-tree "$(tr -d ' \n' < "$TREE/tools/reference/ares/COMMIT")" || return 1
    "${git[@]}" apply --cached --whitespace=nowarn "$TREE/tools/reference/ares/ares.patch" || return 1
    "${git[@]}" update-index -q --refresh > /dev/null   # fails when a file differs, which the next line reports
    "${git[@]}" diff-files --name-only || return 1
    "${git[@]}" ls-files --others || return 1
}
check_checkout() {
    local changes
    changes="$(checkout_changes)" || { echo "[reference-build] $SRC does not hold the pinned commit, or the patch does not apply to it" >&2; exit 1; }
    [[ -z "$changes" ]] && return
    echo "[reference-build] $SRC is not the pinned commit with ares.patch:" >&2
    sed 's/^/[reference-build]   /' <<<"$changes" >&2
    echo "[reference-build] save what you need of it, delete third_party/reference and run scripts/setup_reference.sh" >&2
    exit 1
}

rm -rf "${OUT:?}"
mkdir -p "$OUT/gen/ares/resource"
check_checkout
FLAGS=(-O2 -march=x86-64-v2 -w "-ffile-prefix-map=$TREE=."
       "-I$OUT/gen" "-I$SRC" "-I$SRC/nall" "-I$SRC/ares" "-I$SRC/thirdparty"
       -DBUILD_RELEASE -DPROFILE_PERFORMANCE -DSLJIT_HAVE_CONFIG_PRE=1 -DSLJIT_HAVE_CONFIG_POST=1)
CXX=(clang++-19 -std=c++20 "${FLAGS[@]}")
CC=(clang-19 "${FLAGS[@]}")

# compile SOURCE NAME [FLAG...]: queue NAME.o; a failed compile fails the build.
pids=()
compile() {
    local source="$1" name="$2"; shift 2
    local tool=("${CXX[@]}")
    [[ "$source" == *.c ]] && tool=("${CC[@]}")
    while (( $(jobs -rp | wc -l) >= JOBS )); do wait -n || exit 1; done
    "${tool[@]}" "$@" -c "$source" -o "$OUT/$name.o" &
    pids+=($!)
}
finish() { local p; for p in "${pids[@]}"; do wait "$p" || { echo "[reference-build] a compile failed" >&2; exit 1; }; done; pids=(); }

compile "$SRC/libco/libco.c" libco
compile "$SRC/thirdparty/sljit/sljit_src/sljitLir.c" sljit
compile "$SRC/nall/nall/nall.cpp" nall
compile "$SRC/nall/nall/sljitAllocator.cpp" sljitAllocator
compile "$SRC/nall/nall/main.cpp" nall-main
compile "$SRC/tools/sourcery/sourcery.cpp" sourcery
finish
# ares embeds its resources as C++ its own tool writes.
"${CXX[@]}" "$OUT"/{sourcery,nall,nall-main,sljitAllocator,sljit}.o -o "$OUT/sourcery" -ldl -lpthread
cp -r "$SRC/ares/ares/resource/." "$OUT/gen/ares/resource/"
(cd "$OUT/gen/ares/resource" && "$OUT/sourcery" resource.bml resource.cpp resource.hpp)
sed -e 's/@[A-Z_]*@/ares/g' "$SRC/ares/ares/ares.cpp.in" > "$OUT/gen/ares-main.cpp"

compile "$OUT/gen/ares-main.cpp" ares-main
compile "$SRC/ares/ares/memory/fixed-allocator.cpp" fixed-allocator
for c in processor/m68hc05/m68hc05 eeprom/parallel-flash/parallel-flash eeprom/m93lcx6/m93lcx6 \
         scsi/scsi scsi/ncr53cf96/ncr53cf96 scsi/cdrom/cdrom io/upd4701/upd4701 \
         flash/lh28f400/lh28f400 flash/mbm29f016a/mbm29f016a; do
    compile "$SRC/ares/component/$c.cpp" "component-${c##*/}"
done
for m in memory system expansion disc cpu gpu spu mdec interrupt peripheral dma timer; do
    compile "$SRC/ares/ps1/$m/$m.cpp" "ps1-$m"
done
compile "$TREE/tools/reference/ares/host.cpp" host "-DORACLE_REFERENCE_ID=\"$ID\""
finish
"${CXX[@]}" "$OUT"/{host,ares-main,fixed-allocator,nall,sljitAllocator,sljit,libco}.o "$OUT"/component-*.o "$OUT"/ps1-*.o \
    -o "$OUT/reference-capture" -ldl -lpthread -lrt
check_checkout
[[ "$("$OUT/reference-capture" --id)" == "$ID" ]] || { echo "[reference-build] the built id is not $ID" >&2; exit 1; }
echo "[reference-build] $OUT/reference-capture id=$ID"
