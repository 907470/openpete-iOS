# mods_sdk_rungs.sh - the per-game mod SDK and object identity rungs of
# tests/harness/check_mods.sh. SOURCED by it, after its helpers (say, ok,
# bad, fixture-free run_game, WORK, BIN, API_VER, PG_GAME); runs for every
# game, where the rest of check_mods.sh is Spyro 1's corpus.
#
# Rungs:
#   sdk tree       the staged <exe>/sdk/ and the build's mod-sdk-test/sdk/
#                  hold the game-neutral root and games/<game>/ with
#                  openpete_game.h; a source mod compiles against them,
#                  reads its game's macros and records its game.
#   dispatchers    a Spyro 1 mod built with `-I sdk` alone has the symbols
#                  of the `-I sdk/games/spyro-1 -I sdk` build; no
#                  game-selected line opens a root dispatcher; a one-game
#                  SDK refuses a line naming another game with #error.
#   game types     a mod of its own per struct and union typedef of the
#                  decompilation's include/ compiles against the staged SDK
#                  and names the type; a type no header has does not.
#   object damage  an emptied and a cut-short object beside its valid stamp,
#                  and a one-line stamp, each compile once and load; a sound
#                  object compiles nothing; a rebuild that cannot be written
#                  keeps a one-line stamped object loading; with no SDK to
#                  compile against, a prebuilt loads and a damaged one is
#                  refused by name.
#   own headers    a mod's header, .inc and source of a subdirectory, and a
#                  header of another mod, each edited alone, rebuild the mod
#                  once; a touch and a second boot build nothing; a mod whose
#                  missing or broken header is mended builds again; an object
#                  with no dependency list is built once more. With cc and,
#                  where installed, the packaged clang.
#   header edit    an edit to a per-game header rebuilds a mod that
#                  includes it at the next boot and during hot reload; so
#                  does one to the mod's own header during hot reload.
#   --compile-mods OPENPETE_MOD_SDK_DIR points --compile-mods at the test
#                  SDK directory; each staged game gets its own pass.
#   wrappers       (spyro-1) the overlay-qualified and raw wrapper aliases
#                  of TitlescreenDraw compile and register at 0x8007CEE4.
#   identity       hand-built objects in every lookup path: an object built
#                  for another game, a "*" object, a legacy object, and the
#                  `#error` of a "*" compile that reads a per-game header.
#   two games      a mod naming two games compiles one object per game,
#                  each under its own .build/<game>/ and log label.
#   windows        the same fixtures cross-built as DLLs export
#                  openpete_mod_entry, openpete_mod_abi and, where built
#                  with a game, openpete_mod_game (skips with no mingw).
#   override_ovl   each argument refusal (id not in the overlay table, id 0
#                  with a window address, an overlay id with an EXE
#                  address, a window address that is no entry of the
#                  overlay) returns -1, logs mod, id, address and game and
#                  binds nothing; a valid call in the same fixture binds.
#   api pin        overlay-window override_addr and override_name by the
#                  [mod] api pin: refused at the boundary pin (every game)
#                  and below it on Spyro 2 and 3; an unscoped link with a
#                  once-per-mod deprecation on Spyro 1 below it; a
#                  game-less api 12 manifest loads on Spyro 1 only; an
#                  unknown override name is refused naming the game.

# The other game a rung pairs with the running one.
sdk_other_game() { [ "$PG_GAME" = "spyro-1" ] && echo spyro-3 || echo spyro-1; }

# run_bin <bin> <mods_dir> <frames> [flags...]: run_game with another binary.
run_bin() {
    local b="$1"; shift
    ( PG_BIN="$b"; run_game "$@" )
}

# Binary of another game, resolved the way the harness resolves its own.
# OPENPETE_BIN and OPENPETE_DISC name the running game's binary and disc
# (ctest sets them), so they are dropped for the other game.
other_bin() {
    ( unset OPENPETE_BIN OPENPETE_DISC; pg_resolve "$1" >/dev/null 2>&1
      echo "$PG_BIN" )
}

# run_other <game> <mods_dir> <frames> [flags...]: a headless run of another
# game with that game's disc and boot flags.
run_other() {
    local g="$1"; shift
    ( unset OPENPETE_BIN OPENPETE_DISC; pg_resolve "$g"; run_game "$@" )
}

# mod_toml <dir> <id> [game-line] [api]: a manifest pinned at the current
# api, or at [api].
mod_toml() {
    mkdir -p "$1"
    printf '[mod]\nid = "%s"\nversion = "0.0.1"\napi = %s\n%s' \
        "$2" "${4:-$API_VER}" "${3:+$3$'\n'}" > "$1/mod.toml"
}

SDK_ROOT="$(dirname "$BIN")/sdk"
SDK_GAME_DIR="$SDK_ROOT/games/$PG_GAME"
TEST_SDK="${PG_BUILD_DIR:-build/linux-release}/mod-sdk-test/sdk"
CC_MOD="${OPENPETE_MOD_CC:-cc}"

# ── S1. per-game SDK tree: staged layout, compile, game macros ───────────
say "sdk tree: <exe>/sdk/ and mod-sdk-test/sdk/ carry games/$PG_GAME/"
n_tree=0
for f in "$SDK_ROOT/openpete_mod_api.h" "$SDK_ROOT/openpete_mod_abi.c" \
         "$SDK_GAME_DIR/openpete_game.h" "$SDK_GAME_DIR/openpete_sdk_symbols.h" \
         "$SDK_GAME_DIR/openpete_sdk_wrappers.h" \
         "$TEST_SDK/openpete_mod_api.h" "$TEST_SDK/games/$PG_GAME/openpete_game.h"; do
    if [ -f "$f" ]; then n_tree=$((n_tree + 1)); else bad "missing $f"; fi
done
[ -f "$SDK_ROOT/openpete_game.h" ] && bad "openpete_game.h staged at the sdk root"
[ "$n_tree" -eq 7 ] && ok "7/7 staged files present, no root openpete_game.h"

# The probe reads its game's macros through the api header alone and the
# typed structs when the game has them; its log line is the engagement.
mkdir -p "$WORK/sdkprobe-src/sdk-probe/src"
mod_toml "$WORK/sdkprobe-src/sdk-probe" sdk-probe "game = \"$PG_GAME\""
cat > "$WORK/sdkprobe-src/sdk-probe/src/probe.c" <<'CEOF'
#include <openpete_mod_api.h>
#include <openpete_sdk_symbols.h>
#if __has_include("openpete_game_structs.h")
#include "openpete_game_structs.h"
#endif
#if OPENPETE_GAME_SPYRO1
#define PROBE_ARM "spyro1"
#elif OPENPETE_GAME_SPYRO2
#define PROBE_ARM "spyro2"
#elif OPENPETE_GAME_SPYRO3
#define PROBE_ARM "spyro3"
#else
#error "no arm for this game"
#endif
/* PROBE-REV 1 */
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    api->log(self, OP_MOD_LOG_INFO, "sdk-probe: game=%s arm=%s",
             OPENPETE_GAME_ID, PROBE_ARM);
    return 0;
}
CEOF
mkdir -p "$WORK/sdkprobe"
ln -sfn "$WORK/sdkprobe-src/sdk-probe" "$WORK/sdkprobe/sdk-probe"
echo sdk-probe > "$WORK/sdkprobe/enabled.txt"
out="$(run_game "$WORK/sdkprobe" $((300 + KEY0)))"
arm="${PG_GAME//-/}"
if printf '%s\n' "$out" | grep -q "sdk-probe: game=$PG_GAME arm=$arm" &&
   [ -f "$WORK/sdkprobe-src/sdk-probe/.build/$PG_GAME/sdk-probe.so" ] &&
   printf '%s\n' "$out" | grep -q "sdk-probe \[$PG_GAME\]: compiling"; then
    ok "compiled under .build/$PG_GAME/, game=$PG_GAME arm=$arm"
else
    bad "sdk-probe did not compile and report $PG_GAME"
    printf '%s\n' "$out" | grep -E 'sdk-probe|error' | head -5
fi

# ── S1c. a damaged object beside a valid stamp ───────────────────────────
# Each leg edits the object S1 built or its stamp and boots once. The
# compile count is of "compiling" lines, so a boot that trusts a damaged
# object shows as 0 compiles and no entry line.
say "object damage: a bad object is compiled again, a good one is not"
DMG_DIR="$WORK/sdkprobe-src/sdk-probe/.build/$PG_GAME"
DMG_SO="$DMG_DIR/sdk-probe.so"; DMG_STAMP="$DMG_DIR/sdk-probe.hash"
# dmg_leg <name> <want compiles> <want entered 0|1> [VAR=value...]: one boot.
dmg_leg() {
    local name="$1" want_c="$2" want_e="$3"; shift 3
    out="$( PG_CAPTURE_ENV=("$@"); run_game "$WORK/sdkprobe" $((120 + KEY0)) )"
    local rc=$? c e
    c="$(printf '%s\n' "$out" | grep -c "sdk-probe \[$PG_GAME\]: compiling")"
    e="$(printf '%s\n' "$out" | grep -c "sdk-probe: game=$PG_GAME")"
    if [ "$rc" -eq 0 ] && [ "$c" -eq "$want_c" ] && [ "$e" -eq "$want_e" ]; then
        ok "$name: $c compile(s), entry ran $e time(s)"
    else
        bad "$name: rc $rc, $c compile(s), entry ran $e time(s) (want 0, $want_c, $want_e)"
        printf '%s\n' "$out" | grep -E 'sdk-probe' | head -6
    fi
}
# dmg_log <name> <text>: the last leg's log holds a line with the text.
dmg_log() {
    if printf '%s\n' "$out" | grep -qF -- "$2"; then ok "$1: logs \"$2\""
    else bad "$1: no log line with \"$2\""; fi
}
ulimit -c 0
dmg_leg "sound object" 0 1
dmg_size="$(stat -c %s "$DMG_SO")"
cp "$DMG_SO" "$WORK/dmg-good.so"; cp "$DMG_STAMP" "$WORK/dmg-good.hash"
: > "$DMG_SO"
dmg_leg "emptied object" 1 1
dmg_leg "boot after it" 0 1
truncate -s $((dmg_size / 3)) "$DMG_SO"
dmg_leg "cut object" 1 1
dmg_leg "boot after it" 0 1
rm -f "${DMG_SO:?}"
dmg_leg "missing object" 1 1
# The one-line stamp: the build key alone.
sed -i 1q "$DMG_STAMP"
dmg_leg "one-line stamp, sound object" 1 1
dmg_leg "boot after it" 0 1
sed -i 1q "$DMG_STAMP"; : > "$DMG_SO"
dmg_leg "one-line stamp, emptied object" 1 1
sed -i 1q "$DMG_STAMP"
# The prepare pass compiles, and init tries once more after a failure that is
# no verdict of the compiler, then loads the object in place.
dmg_leg "one-line stamp, rebuild cannot be written" 2 1 OPENPETE_WRITE_FAIL=sdk-probe.so
dmg_leg "boot after it" 1 1
if [ -z "$(find "$DMG_DIR" -name '*.new-*' -o -name '*.tmp-*')" ]; then
    ok "no temporary object is left in .build/$PG_GAME/"
else
    bad "temporaries left: $(ls "$DMG_DIR")"
fi
# A link of the binary in a directory with no sdk/ has nothing to compile
# against and takes the prebuilt path on every platform.
DMG_BOOT="$WORK/dmgbin"; mkdir -p "$DMG_BOOT"
ln "$(realpath "$BIN")" "$DMG_BOOT/" 2>/dev/null || cp "$(realpath "$BIN")" "$DMG_BOOT/"
[ -d "$(dirname "$BIN")/assets" ] && ln -sfn "$(realpath "$(dirname "$BIN")/assets")" "$DMG_BOOT/assets"
for mod in "$(dirname "$BIN")"/*-recomp.so; do
    [ -f "$mod" ] && ln -sfn "$(realpath "$mod")" "$DMG_BOOT/$(basename "$mod")"
done
DMG_KEEP="$PG_BIN"; PG_BIN="$DMG_BOOT/$(basename "$BIN")"
cp "$WORK/dmg-good.so" "$DMG_SO"; rm -f "${DMG_STAMP:?}"
dmg_leg "prebuilt, nothing to compile with, no stamp" 0 1
printf '%064d\n' 0 > "$DMG_STAMP"
dmg_leg "prebuilt, nothing to compile with, foreign stamp" 0 1
truncate -s $((dmg_size / 3)) "$DMG_SO"
dmg_leg "cut prebuilt, nothing to compile with" 0 0
dmg_log "cut prebuilt" "sdk-probe: $WORK/sdkprobe/sdk-probe/.build/$PG_GAME/sdk-probe.so is damaged"
: > "$DMG_SO"
dmg_leg "empty prebuilt, nothing to compile with" 0 0
dmg_log "empty prebuilt" "the file is empty"
PG_BIN="$DMG_KEEP"
cp "$WORK/dmg-good.so" "$DMG_SO"; cp "$WORK/dmg-good.hash" "$DMG_STAMP"

# ── S1d. the mod's own headers ───────────────────────────────────────────
# deps-probe logs one number out of each file it includes, so a boot shows
# both whether the mod was compiled and which content is running.
DEP_SRC="$WORK/deps-src"; DEP_MOD="$DEP_SRC/deps-probe"; DEP_LIB="$DEP_SRC/deps-lib"
DEP_BUILD="$DEP_MOD/.build/$PG_GAME"
# dep_leg <name> <want compiles> <want numbers> [VAR=value...]: one boot.
dep_leg() {
    local name="$1" want_c="$2" want_v="$3" c v; shift 3
    out="$( PG_CAPTURE_ENV=("OPENPETE_MOD_CC=$DEP_CC" "$@"); run_game "$WORK/deps" $((120 + KEY0)) )"
    c="$(printf '%s\n' "$out" | grep -c "deps-probe \[$PG_GAME\]: compiling")"
    v="$(printf '%s\n' "$out" | sed -n 's/.*deps-probe: values \([0-9 ]*\).*/\1/p' | head -1)"
    if [ "$c" = "$want_c" ] && [ "$v" = "$want_v" ]; then ok "$name: $c compile(s), running '$v'"
    else
        bad "$name: $c compile(s), running '$v' (want $want_c, '$want_v')"
        printf '%s\n' "$out" | grep -E 'deps-probe' | head -5
    fi
}
# dep_put <file> <macro> <number>: a header defining one macro.
dep_put() { printf '#define %s %s\n' "$2" "$3" > "$1"; }
# scripts/setup_linux_clang.sh installs it in the main checkout.
DEP_CLANG="$(dirname "$(git rev-parse --path-format=absolute --git-common-dir)")/.tools/clang/bin/clang"
for DEP_CC in "$CC_MOD" "$DEP_CLANG"; do
    if [ "$DEP_CC" = "$DEP_CLANG" ] && [ ! -x "$DEP_CC" ]; then
        say "own headers: SKIP the packaged clang - none at $DEP_CC"; continue
    fi
    say "own headers: an edit to a file a mod includes rebuilds it, compiler $DEP_CC"
    rm -rf "${DEP_SRC:?}"; mkdir -p "$DEP_MOD/src/parts" "$DEP_LIB/include" "$WORK/deps"
    mod_toml "$DEP_MOD" deps-probe "game = \"$PG_GAME\""
    dep_put "$DEP_MOD/src/own.h" OWN 1
    dep_put "$DEP_MOD/src/table one.inc" TABLE 1
    dep_put "$DEP_LIB/include/lib.h" LIB 1
    echo 'int part(void) { return 1; }' > "$DEP_MOD/src/parts/part.c"
    printf '#include "own.h"\nint second(void) { return OWN; }\n' > "$DEP_MOD/src/b.c"
    cat > "$DEP_MOD/src/a.c" <<'CEOF'
#include <openpete_mod_api.h>
#include "own.h"
#include "table one.inc"
#include "parts/part.c"
#include "../../deps-lib/include/lib.h"
#if __has_include("opt.h")
#include "opt.h"
#else
#define OPT 0
#endif
int second(void);
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    api->log(self, OP_MOD_LOG_INFO, "deps-probe: values %d %d %d %d", OWN + second(), TABLE, part(), LIB + OPT);
    return 0;
}
CEOF
    ln -sfn "$DEP_MOD" "$WORK/deps/deps-probe"; ln -sfn "$DEP_LIB" "$WORK/deps/deps-lib"
    echo deps-probe > "$WORK/deps/enabled.txt"
    dep_leg "first boot" 1 "2 1 1 1"
    dep_leg "second boot" 0 "2 1 1 1"
    find "$DEP_SRC" -name '*.h' -o -name '*.inc' -o -name '*.c' | while IFS= read -r f; do touch "$f"; done
    dep_leg "every file touched" 0 "2 1 1 1"
    dep_put "$DEP_MOD/src/own.h" OWN 2
    dep_leg "src/own.h edited" 1 "4 1 1 1"
    dep_leg "boot after it" 0 "4 1 1 1"
    dep_put "$DEP_MOD/src/table one.inc" TABLE 3
    dep_leg "src/table one.inc edited" 1 "4 3 1 1"
    echo 'int part(void) { return 4; }' > "$DEP_MOD/src/parts/part.c"
    dep_leg "src/parts/part.c edited" 1 "4 3 4 1"
    dep_put "$DEP_LIB/include/lib.h" LIB 5
    dep_leg "another mod's header edited" 1 "4 3 4 5"
    dep_leg "boot after them" 0 "4 3 4 5"
    # The compiler does not report a header that only __has_include asks for.
    dep_put "$DEP_MOD/src/opt.h" OPT 2
    dep_leg "src/opt.h, optional, added" 1 "4 3 4 7"
    rm -f "${DEP_MOD:?}/src/opt.h"
    dep_leg "src/opt.h removed" 1 "4 3 4 5"
    echo swap > "$DEP_MOD/src/.a.c.swp"
    dep_leg "an editor's swap file" 0 "4 3 4 5"
    # A header the compiler rejects is not compiled again until it changes,
    # and one that is missing until it appears.
    echo '#error broken' > "$DEP_MOD/src/own.h"
    dep_leg "src/own.h broken" 1 ""
    dep_leg "boot after it" 0 ""
    rm -f "${DEP_MOD:?}/src/own.h"
    dep_leg "src/own.h removed" 1 ""
    dep_leg "boot after it" 0 ""
    dep_put "$DEP_MOD/src/own.h" OWN 6
    dep_leg "src/own.h back" 1 "12 3 4 5"
    # An object with a sound stamp and no list, as an earlier engine left it.
    rm -f "${DEP_BUILD:?}/deps-probe.deps"
    dep_leg "no dependency list" 1 "12 3 4 5"
    dep_leg "boot after it" 0 "12 3 4 5"
    if [ -s "$DEP_BUILD/deps-probe.deps" ] && [ ! -e "$DEP_BUILD/deps-probe.scan" ]; then
        ok "the list holds $(sed -n 's/^files //p' "$DEP_BUILD/deps-probe.deps") names; no scan output is left"
    else bad "list or scan output: $(ls "$DEP_BUILD")"; fi
done

# ── S1b. root dispatchers: -I sdk alone, game-selected lines, one-game SDK ──
# The root openpete_sdk_symbols.h, openpete_sdk_wrappers.h and
# openpete_game_structs.h dispatch to games/<game>/ on the game macros,
# Spyro 1 when OPENPETE_GAME_ID is undefined.
say "root dispatchers: -I sdk alone is Spyro 1; a game-selected line never opens one; a one-game SDK refuses another game"
DISP_HDRS=(openpete_sdk_symbols.h openpete_sdk_wrappers.h openpete_game_structs.h)
mkdir -p "$WORK/disp"
cat > "$WORK/disp/all.c" <<'CEOF'
#include <openpete_mod_api.h>
#include <openpete_sdk_symbols.h>
#include <openpete_sdk_wrappers.h>
#include <openpete_game_structs.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    (void)api; (void)self;
    return 0;
}
CEOF
cat > "$WORK/disp/s1.c" <<'CEOF'
#include <openpete_mod_api.h>
#include <openpete_sdk_symbols.h>
#include <openpete_sdk_wrappers.h>
#include <openpete_game_structs.h>
unsigned disp_camera_addr = OP_FNADDR_CameraUpdate;
unsigned disp_color_size = sizeof(Color);
OP_OVERRIDE_IMPL_func_8007CEE4(disp_hook) { op_base_func_8007CEE4(cpu); }
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    return OP_REGISTER_OVERRIDE_func_8007CEE4(api, self, disp_hook);
}
CEOF
# game_defs <game>: the -D spelling of games/<game>/openpete_game.h.
game_defs() {
    local n="${1#spyro-}"
    printf '%s\n' "-DOPENPETE_GAME_ID=\"$1\""
    for i in 1 2 3; do
        printf '%s\n' "-DOPENPETE_GAME_SPYRO$i=$([ "$i" = "$n" ] && echo 1 || echo 0)"
    done
}
DISP_CC=("$CC_MOD" -O2 -fPIC -fno-strict-aliasing -Wall -Wundef -Werror=undef)
n_disp=0; want_disp=0
disp_ok() { want_disp=$((want_disp + 1)); n_disp=$((n_disp + 1)); ok "$1"; }
disp_bad() { want_disp=$((want_disp + 1)); bad "$1"; }

# (a) a Spyro 1 mod with -I sdk alone: the same symbols as the
# game-selected line.
if [ -d "$SDK_ROOT/games/spyro-1" ]; then
    rm -f "${WORK:?}/disp/s1-root.o" "${WORK:?}/disp/s1-game.o"
    "${DISP_CC[@]}" -c -I"$SDK_ROOT" -o "$WORK/disp/s1-root.o" \
        "$WORK/disp/s1.c" > "$WORK/disp/s1-root.log" 2>&1
    "${DISP_CC[@]}" -c -I"$SDK_ROOT/games/spyro-1" -I"$SDK_ROOT" \
        -o "$WORK/disp/s1-game.o" "$WORK/disp/s1.c" > "$WORK/disp/s1-game.log" 2>&1
    if [ -f "$WORK/disp/s1-root.o" ] && [ -f "$WORK/disp/s1-game.o" ]; then
        nm -S "$WORK/disp/s1-root.o" > "$WORK/disp/s1-root.nm"
        nm -S "$WORK/disp/s1-game.o" > "$WORK/disp/s1-game.nm"
        n_sym="$(wc -l < "$WORK/disp/s1-game.nm")"
        if [ "$n_sym" -gt 0 ] && cmp -s "$WORK/disp/s1-root.nm" "$WORK/disp/s1-game.nm"; then
            disp_ok "(a) -I sdk alone and -I sdk/games/spyro-1 -I sdk: $n_sym symbols, nm -S identical$(cmp -s "$WORK/disp/s1-root.o" "$WORK/disp/s1-game.o" && echo ', objects byte-identical')"
        else
            disp_bad "(a) nm -S differs or is empty ($n_sym lines): $WORK/disp/s1-root.nm vs s1-game.nm"
        fi
    else
        disp_bad "(a) Spyro 1 mod did not compile (see $WORK/disp/s1-root.log, s1-game.log)"
        head -5 "$WORK/disp/s1-root.log" "$WORK/disp/s1-game.log"
    fi
else
    say "root dispatchers (a): SKIP - $SDK_ROOT has no games/spyro-1/"
fi

# (b) game-selected lines never open a root dispatcher: a copy of the SDK
# whose root dispatchers each start with a planted #error. A line with
# -I sdk alone stops on it (the plant engages); a line per staged game
# with -I sdk/games/<game> first compiles.
PLANT="$WORK/disp/sdk-planted"
rm -rf "${PLANT:?}"; cp -r "$SDK_ROOT" "$PLANT"
for h in "${DISP_HDRS[@]}"; do
    { echo "#error \"planted: root $h opened\""; cat "$SDK_ROOT/$h"; } > "$PLANT/$h"
done
if ! "${DISP_CC[@]}" -fsyntax-only -I"$PLANT" "$WORK/disp/all.c" \
        > "$WORK/disp/planted-root.log" 2>&1 &&
   grep -q 'planted: root openpete_sdk_symbols.h opened' "$WORK/disp/planted-root.log"; then
    disp_ok "(b) control: -I sdk alone stops at the planted #error"
else
    disp_bad "(b) control: -I sdk alone did not reach the planted #error"
fi
n_sel=0; n_games=0
for gdir in "$PLANT"/games/*/; do
    g="$(basename "$gdir")"; n_games=$((n_games + 1))
    if "${DISP_CC[@]}" -fsyntax-only -I"$PLANT/games/$g" -I"$PLANT" \
            "$WORK/disp/all.c" > "$WORK/disp/planted-$g.log" 2>&1 &&
       ! grep -q planted "$WORK/disp/planted-$g.log"; then
        n_sel=$((n_sel + 1))
    else
        bad "(b) $g: a game-selected line opened a root dispatcher (see $WORK/disp/planted-$g.log)"
    fi
done
if [ "$n_games" -gt 0 ] && [ "$n_sel" -eq "$n_games" ]; then
    disp_ok "(b) $n_sel/$n_games game-selected lines compile with every root dispatcher planted"
else
    disp_bad "(b) $n_sel/$n_games game-selected lines clean"
fi

# (c) a one-game SDK, pruned as scripts/package-dist.sh prunes it: its own
# game compiles through the dispatcher; a line naming another game stops
# at the dispatcher's #error naming that game.
ONE="$WORK/disp/sdk-$PG_GAME"
rm -rf "${ONE:?}"; cp -r "$SDK_ROOT" "$ONE"
for gdir in "$ONE"/games/*/; do
    [ "$(basename "$gdir")" = "$PG_GAME" ] || rm -rf "${gdir:?}"
done
mapfile -t own_defs < <(game_defs "$PG_GAME")
if "${DISP_CC[@]}" -fsyntax-only "${own_defs[@]}" -I"$ONE" "$WORK/disp/all.c" \
        > "$WORK/disp/one-own.log" 2>&1; then
    disp_ok "(c) one-game SDK: a line naming $PG_GAME with -I sdk alone compiles through the dispatcher"
else
    disp_bad "(c) one-game SDK: a line naming $PG_GAME failed (see $WORK/disp/one-own.log)"
fi
for o in spyro-1 spyro-2 spyro-3; do
    [ "$o" = "$PG_GAME" ] && continue
    mapfile -t o_defs < <(game_defs "$o")
    want="has no Spyro ${o#spyro-} headers (sdk/games/$o/ is absent)"
    if ! "${DISP_CC[@]}" -fsyntax-only "${o_defs[@]}" -I"$ONE" "$WORK/disp/all.c" \
            > "$WORK/disp/one-$o.log" 2>&1 &&
       grep -qF "$want" "$WORK/disp/one-$o.log" &&
       ! grep -q "No such file" "$WORK/disp/one-$o.log"; then
        disp_ok "(c) one-game $PG_GAME SDK, line naming $o: #error \"...$want...\""
    else
        disp_bad "(c) one-game $PG_GAME SDK, line naming $o: no #error naming $o (see $WORK/disp/one-$o.log)"
    fi
done
if [ "$PG_GAME" != "spyro-1" ]; then
    if ! "${DISP_CC[@]}" -fsyntax-only -I"$ONE" "$WORK/disp/all.c" \
            > "$WORK/disp/one-bare.log" 2>&1 &&
       grep -qF "has no Spyro 1 headers" "$WORK/disp/one-bare.log"; then
        disp_ok "(c) one-game $PG_GAME SDK, -I sdk alone (Spyro 1 by default): #error naming Spyro 1"
    else
        disp_bad "(c) one-game $PG_GAME SDK, -I sdk alone: no #error naming Spyro 1"
    fi
fi
[ "$n_disp" -eq "$want_disp" ] && ok "root dispatchers: $n_disp/$want_disp"

# ── S1e. every struct and union typedef of the decompilation compiles ────
# The names are read from the decompilation's headers here, not from the
# generator or its layout table, so a header the generator skips shows. A name
# the SDK leaves to mods ("unpublished" in tools/game_struct_config.py) has to be
# free: a mod that defines it for itself compiles.
say "game types: one mod per struct or union typedef of $PG_GAME's include/"
TYPE_INC="games/$PG_GAME/$PG_GAME/include"
mkdir -p "$WORK/types"
# type_mod <type>: compile a mod that names it, against the staged SDK.
type_mod() {
    cat > "$WORK/types/$1.c" <<CEOF
#include <openpete_mod_api.h>
#include <openpete_sdk_symbols.h>
#include <openpete_sdk_wrappers.h>
#include <openpete_game_structs.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    const $1* view = (const $1*)api->guest(0x80010000u);
    $1 copy = *view;
    api->log(self, OP_MOD_LOG_INFO, "%u %p", (unsigned)sizeof copy, (const void*)&copy);
    return 0;
}
CEOF
    "${DISP_CC[@]}" -fsyntax-only -I"$SDK_GAME_DIR" -I"$SDK_ROOT" \
        "$WORK/types/$1.c" > "$WORK/types/$1.log" 2>&1
}
mapfile -t TYPE_NAMES < <(find "$TYPE_INC" -name '*.h' -exec awk '
    FNR == 1 { open = 0 }
    /^typedef[ \t]+(struct|union)/ { open = 1 }
    /^typedef[ \t]+enum/ { open = 0 }
    open && /^}[ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*;/ {
        gsub(/^}[ \t]*|[ \t]*;.*$/, ""); print; open = 0 }' {} + | sort -u)
# own_type <type>: compile a mod that defines the name for itself.
own_type() {
    cat > "$WORK/types/own_$1.c" <<CEOF
#include <openpete_mod_api.h>
#include <openpete_sdk_wrappers.h>
#include <openpete_game_structs.h>
typedef struct { float left, top, right, bottom; } $1;
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    const $1 mine = {0};
    api->log(self, OP_MOD_LOG_INFO, "%f", (double)mine.left);
    return 0;
}
CEOF
    "${DISP_CC[@]}" -fsyntax-only -I"$SDK_GAME_DIR" -I"$SDK_ROOT" \
        "$WORK/types/own_$1.c" > "$WORK/types/own_$1.log" 2>&1
}
FREE_NAMES=$(python3 -c 'import sys; sys.path.insert(0, "tools"); import game_struct_config as c
print(" ".join(c.config(sys.argv[1]).get("unpublished", {})))' "$PG_GAME") || bad "game types: no list of free names"
n_type=0; type_miss=()
for t in "${TYPE_NAMES[@]}"; do
    if [[ " $FREE_NAMES " == *" $t "* ]]; then
        if own_type "$t"; then n_type=$((n_type + 1)); else type_miss+=("$t(own)"); fi
    elif type_mod "$t"; then n_type=$((n_type + 1)); else type_miss+=("$t"); fi
done
if type_mod NoSuchGameType; then
    bad "game types: control: a type no header has compiled"
elif [ "$n_type" -gt 0 ] && [ "${#type_miss[@]}" -eq 0 ]; then
    ok "game types: $n_type/${#TYPE_NAMES[@]} compile, an unknown name does not"
else
    bad "game types: $n_type/${#TYPE_NAMES[@]} compile; missing: ${type_miss[*]} (logs in $WORK/types)"
fi

# ── S2. per-game header edit: rebuild at the next boot ───────────────────
# A sandbox binary directory: a hard link of the binary beside a copy of
# its sdk/, so the edit never touches the build tree's staged SDK, and a
# link to the recomp module a shared-linkage binary loads from its own
# directory.
say "header edit: games/$PG_GAME/ header change rebuilds at the next boot"
BOOT="$WORK/bootbin"
mkdir -p "$BOOT"
ln "$(realpath "$BIN")" "$BOOT/" 2>/dev/null || cp "$(realpath "$BIN")" "$BOOT/"
[ -d "$(dirname "$BIN")/assets" ] && ln -sfn "$(realpath "$(dirname "$BIN")/assets")" "$BOOT/assets"
for mod in "$(dirname "$BIN")"/*-recomp.so "$(dirname "$BIN")"/*-recomp.dll; do
    [ -f "$mod" ] && ln -sfn "$(realpath "$mod")" "$BOOT/$(basename "$mod")"
done
cp -r "$SDK_ROOT" "$BOOT/sdk"
BOOT_BIN="$BOOT/$(basename "$BIN")"
EDIT_HDR="$BOOT/sdk/games/$PG_GAME/openpete_sdk_symbols.h"
compiles() { printf '%s\n' "$1" | grep -c "sdk-probe \[$PG_GAME\]: compiling" || true; }
# The sandbox SDK has the staged content, so the first boot hits the
# object S1 compiled (c1 0); c1 is reported, not asserted.
c1="$(compiles "$(run_bin "$BOOT_BIN" "$WORK/sdkprobe" 120)")"
c2="$(compiles "$(run_bin "$BOOT_BIN" "$WORK/sdkprobe" 120)")"
printf '\n/* header edit %s */\n' "$$" >> "$EDIT_HDR"
c3="$(compiles "$(run_bin "$BOOT_BIN" "$WORK/sdkprobe" 120)")"
if [ "$c2" -eq 0 ] && [ "$c3" -eq 1 ]; then
    ok "compiles per boot: $c1 (sandbox key), $c2 (unchanged), $c3 (after the edit)"
else
    bad "compiles per boot: $c1, $c2, $c3 (want x, 0, 1)"
fi

# ── S3. per-game header edit: rebuild during hot reload ──────────────────
say "header edit: games/$PG_GAME/ header change hot-reloads a running mod"
# pg_capture writes the log as the run goes, so the edit waits for the load, as
# long as the run lasts: its start may wait for a timing window.
( PG_BIN="$BOOT_BIN"; PG_CAPTURE_ENV=(OPENPETE_MOD_HOT_RELOAD=1)
  PG_CAPTURE_TIMEOUT=300
  pg_capture "$WORK/sdk-hot.log" "" -- --frame-limit $((4000 + KEY0)) \
      --mods-dir "$WORK/sdkprobe" ) &
hotpid=$!
while kill -0 "$hotpid" 2>/dev/null; do
    grep -q "loaded sdk-probe" "$WORK/sdk-hot.log" 2>/dev/null && break
    sleep 0.1
done
sleep 1
printf '\n/* hot edit %s */\n' "$$" >> "$EDIT_HDR"
wait "$hotpid"
if grep -q "hot reload: sdk-probe (source change)" "$WORK/sdk-hot.log" &&
   grep -q "hot reload: sdk-probe live" "$WORK/sdk-hot.log" &&
   [ "$(grep -c "sdk-probe: game=$PG_GAME" "$WORK/sdk-hot.log")" -ge 2 ]; then
    ok "reload fired on the header edit; entry ran $(grep -c "sdk-probe: game=$PG_GAME" "$WORK/sdk-hot.log") times"
else
    bad "no hot reload on the header edit (see $WORK/sdk-hot.log)"
    grep -E "hot reload|sdk-probe" "$WORK/sdk-hot.log" | head -5
fi

# The mod's own header, the same way: deps-probe from S1d.
say "own header: an edit to src/own.h hot-reloads a running mod"
dep_put "$DEP_MOD/src/own.h" OWN 7
( PG_CAPTURE_ENV=(OPENPETE_MOD_HOT_RELOAD=1)
  PG_CAPTURE_TIMEOUT=300
  pg_capture "$WORK/deps-hot.log" "" -- --frame-limit $((4000 + KEY0)) \
      --mods-dir "$WORK/deps" ) &
hotpid=$!
while kill -0 "$hotpid" 2>/dev/null; do
    grep -q "loaded deps-probe" "$WORK/deps-hot.log" 2>/dev/null && break
    sleep 0.1
done
sleep 1
dep_put "$DEP_MOD/src/own.h" OWN 8
wait "$hotpid"
if grep -q "deps-probe: values 14 " "$WORK/deps-hot.log" &&
   grep -q "deps-probe: values 16 " "$WORK/deps-hot.log" &&
   [ "$(grep -c "hot reload: deps-probe (source change)" "$WORK/deps-hot.log")" -eq 1 ]; then
    ok "one reload on the edit; the entry logged 14, then 16"
else
    bad "no reload, or more than one, on the header edit (see $WORK/deps-hot.log)"
    grep -E "hot reload|deps-probe" "$WORK/deps-hot.log" | head -8
fi

# ── S4. --compile-mods against the test SDK directory ───────────────────
# The test SDK stages every game; --compile-mods makes one pass per staged
# game, and sdk-probe (game = this game) compiles in this game's pass only.
say "--compile-mods: OPENPETE_MOD_SDK_DIR selects mod-sdk-test/sdk/, one pass per staged game"
rm -rf "${WORK:?}/sdkprobe-src/sdk-probe/.build"
out="$( PG_CAPTURE_ENV=(OPENPETE_MOD_SDK_DIR="$(realpath "$TEST_SDK")")
        run_game "$WORK/sdkprobe" 1 --compile-mods )"
n_staged=0
for g in spyro-1 spyro-2 spyro-3; do
    printf '%s\n' "$out" | grep -q -- "--compile-mods: staged $g " && n_staged=$((n_staged + 1))
done
n_objs="$(find "$WORK/sdkprobe-src/sdk-probe/.build" -name 'sdk-probe.so' | wc -l)"
if printf '%s\n' "$out" | grep -q "SDK $(realpath "$TEST_SDK") (OPENPETE_MOD_SDK_DIR)" &&
   [ "$n_staged" -eq 3 ] &&
   printf '%s\n' "$out" | grep -q -- "--compile-mods \[$PG_GAME\]: 1 compiled" &&
   [ "$n_objs" -eq 1 ] &&
   [ -f "$WORK/sdkprobe-src/sdk-probe/.build/$PG_GAME/sdk-probe.so" ]; then
    ok "3 games staged; 1 compiled against the test SDK, into .build/$PG_GAME/ only"
else
    bad "--compile-mods: staged $n_staged of 3, objects $n_objs (want 1 under .build/$PG_GAME/)"
    printf '%s\n' "$out" | grep -E 'compile-mods|SDK' | head -8
fi

# ── S5. (spyro-1) overlay and raw wrapper aliases register ───────────────
if [ "$PG_GAME" = "spyro-1" ]; then
    say "wrappers: func_titlescreen_8007CEE4 and func_8007CEE4 register at 0x8007CEE4"
    for alias in func_titlescreen_8007CEE4 func_8007CEE4; do
        d="$WORK/wrapsrc/wrap-$alias"
        mkdir -p "$d/src"
        mod_toml "$d" "wrap-$alias" 'game = "spyro-1"'
        cat > "$d/src/wrap.c" <<CEOF
#include <openpete_mod_api.h>
#include <openpete_sdk_wrappers.h>
OP_OVERRIDE_IMPL_$alias(draw_hook) { op_base_$alias(cpu); }
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    return OP_REGISTER_OVERRIDE_$alias(api, self, draw_hook);
}
CEOF
        mkdir -p "$WORK/wrap"
        ln -sfn "$d" "$WORK/wrap/wrap-$alias"
        echo "wrap-$alias" >> "$WORK/wrap/enabled.txt"
    done
    out="$(run_game "$WORK/wrap" $((300 + KEY0)))"
    n_reg="$(printf '%s\n' "$out" | grep -c 'mod:wrap-func_.*override registered at 0x8007CEE4' || true)"
    if [ "$n_reg" -eq 2 ]; then
        ok "2/2 wrapper fixtures registered at 0x8007CEE4"
    else
        bad "$n_reg/2 wrapper fixtures registered"
        printf '%s\n' "$out" | grep -E 'wrap-func' | head -6
    fi
fi

# ── S6. object identity: every lookup path, both directions ──────────────
OTHER="$(sdk_other_game)"
OTHER_SDK="$(dirname "$(other_bin "$OTHER")")/sdk"
say "identity: objects for $PG_GAME, $OTHER, every game and no game"
mkdir -p "$WORK/idsrc"
cat > "$WORK/idsrc/body.c" <<'CEOF'
#include <openpete_mod_api.h>
static const openpete_mod_api_t* g_api;
static void pass_through(CPUState* cpu) { g_api->base(cpu); }
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api;
#ifdef ID_TARGETS
    /* GamestateUpdate's Spyro 1 address and raw alias; the override only
     * calls base(). */
    (void)api->override_addr(self, 0x8003385Cu, pass_through);
    (void)api->override_name(self, "func_8003385C", pass_through);
#else
    (void)pass_through;
#endif
    api->log(self, OP_MOD_LOG_INFO, "ID PROBE ENTRY RAN");
    return 0;
}
#ifdef ID_DLLEXPORT
/* One explicit export, which turns the MinGW linker's export of every
 * other global off unless the line passes --export-all-symbols. */
__declspec(dllexport) int id_marked_export(void) { return 1; }
#endif
CEOF
# id_obj <id> <subdir or ""> <cc flags...>: a binary-only mod whose object
# sits at .build/<subdir><id>.so
id_obj() {
    local id="$1" sub="$2"; shift 2
    local d="$WORK/id/$id"
    mod_toml "$d" "$id"
    mkdir -p "$d/.build/$sub"
    "$CC_MOD" -shared -fPIC -O2 -fno-strict-aliasing -Wall -Wundef "$@" \
        -o "$d/.build/$sub$id.so" "$WORK/idsrc/body.c" \
        > "$WORK/id-$id.cc.log" 2>&1 || bad "identity fixture $id did not compile"
    echo "$id" >> "$WORK/id/enabled.txt"
}
mkdir -p "$WORK/id"; : > "$WORK/id/enabled.txt"
G_OWN=(-I"$SDK_GAME_DIR" -I"$SDK_ROOT" "$SDK_ROOT/openpete_mod_abi.c")
G_OTHER=(-I"$OTHER_SDK/games/$OTHER" -I"$OTHER_SDK" "$OTHER_SDK/openpete_mod_abi.c")
G_ANY=(-DOPENPETE_MOD_ANY_GAME -DID_TARGETS -I"$SDK_ROOT" "$SDK_ROOT/openpete_mod_abi.c")
G_NONE=(-I"$SDK_ROOT" "$SDK_ROOT/openpete_mod_abi.c")
id_obj id-own          "$PG_GAME/" "${G_OWN[@]}"
id_obj id-other        "$PG_GAME/" "${G_OTHER[@]}"
id_obj id-other-legacy ""          "${G_OTHER[@]}"
id_obj id-any          "any/"      "${G_ANY[@]}"
id_obj id-any-ingame   "$PG_GAME/" "${G_ANY[@]}"
id_obj id-own-inany    "any/"      "${G_OWN[@]}"
id_obj id-own-legacy   ""          "${G_OWN[@]}"
id_obj id-legacy       ""          "${G_NONE[@]}"
out="$(run_game "$WORK/id" $((600 + KEY0)))"
printf '%s\n' "$out" > "$WORK/id.log"
# expect <id> load|refuse [pattern]
id_expect() {
    local id="$1" want="$2" pat="${3:-}"
    local loaded=0 refused=0
    grep -q "loaded $id v" "$WORK/id.log" && loaded=1
    grep -q "mods: $id: .*- disabled" "$WORK/id.log" && refused=1
    if [ "$want" = load ] && [ $loaded -eq 1 ] && [ $refused -eq 0 ]; then
        ok "$id loads"; n_id=$((n_id + 1))
    elif [ "$want" = refuse ] && [ $loaded -eq 0 ] && [ $refused -eq 1 ] &&
         { [ -z "$pat" ] || grep -q "mods: $id: .*$pat" "$WORK/id.log"; }; then
        ok "$id refused: $(grep -m1 "mods: $id: .*- disabled" "$WORK/id.log" | sed 's/.*mods: //')"
        n_id=$((n_id + 1))
    else
        bad "$id: want $want, loaded=$loaded refused=$refused"
        grep -E "$id" "$WORK/id.log" | head -3
    fi
}
n_id=0
id_expect id-own          load
id_expect id-other        refuse "records game $OTHER, not the running $PG_GAME"
id_expect id-other-legacy refuse "records game $OTHER, not the running $PG_GAME"
id_expect id-any          load
id_expect id-any-ingame   refuse "records game \\*, not the running $PG_GAME"
id_expect id-own-inany    refuse "records game $PG_GAME, but .build/any/ holds"
id_expect id-own-legacy   load
if [ "$PG_GAME" = "spyro-1" ]; then
    id_expect id-legacy load
else
    id_expect id-legacy refuse "built before per-game SDKs"
fi
n_entries="$(grep -c 'ID PROBE ENTRY RAN' "$WORK/id.log" || true)"
n_any_warn="$(grep -c "mod:id-any.*from a mod built for every game.*on $PG_GAME" "$WORK/id.log" || true)"
# id-own, id-any, id-own-legacy, and on spyro-1 id-legacy.
want_entries=3; [ "$PG_GAME" = "spyro-1" ] && want_entries=4
if [ "$n_id" -eq 8 ] && [ "$n_entries" -eq "$want_entries" ] && [ "$n_any_warn" -eq 2 ]; then
    ok "8/8 rows as the lookup table says; $n_entries entries ran; \"*\" warnings: $n_any_warn (override_addr, override_name func_)"
else
    bad "rows $n_id/8, entries ran $n_entries (want $want_entries), \"*\" warnings $n_any_warn (want 2)"
fi

# A "*" compile that reads a per-game header stops at its #error: through
# the per-game include path (openpete_mod_api.h finds openpete_game.h), and
# on spyro-1 through the root dispatcher of openpete_game_structs.h.
n_err=0
if ! "$CC_MOD" -fsyntax-only -DOPENPETE_MOD_ANY_GAME -I"$SDK_GAME_DIR" -I"$SDK_ROOT" \
        "$WORK/idsrc/body.c" > "$WORK/any-pergame.log" 2>&1 &&
   grep -q '#error "openpete_game.h is per-game' "$WORK/any-pergame.log"; then
    n_err=$((n_err + 1))
else
    bad "\"*\" compile with games/$PG_GAME/ on the path did not stop at #error"
fi
want_err=1
if [ "$PG_GAME" = "spyro-1" ]; then
    want_err=2
    printf '#include <openpete_mod_api.h>\n#include "openpete_game_structs.h"\n' \
        > "$WORK/idsrc/structs.c"
    if ! "$CC_MOD" -fsyntax-only -DOPENPETE_MOD_ANY_GAME -I"$SDK_ROOT" \
            "$WORK/idsrc/structs.c" > "$WORK/any-root.log" 2>&1 &&
       grep -q '#error "openpete_game_structs.h is per-game' "$WORK/any-root.log"; then
        n_err=$((n_err + 1))
    else
        bad "\"*\" compile including the root openpete_game_structs.h did not stop at #error"
    fi
fi
[ "$n_err" -eq "$want_err" ] && ok "\"*\" with a per-game header: $n_err/$want_err compiles stopped at #error"

# ── S7. a two-game mod: one object per game, labelled per game ───────────
OTHER_BIN="$(other_bin "$OTHER")"
if [ -x "$OTHER_BIN" ]; then
    say "two games: game = [\"$PG_GAME\", \"$OTHER\"] builds one object per game"
    d="$WORK/twosrc/two-game"
    mkdir -p "$d/src"
    mod_toml "$d" two-game "game = [\"$PG_GAME\", \"$OTHER\"]"
    cat > "$d/src/two.c" <<'CEOF'
#include <openpete_mod_api.h>
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    api->log(self, OP_MOD_LOG_INFO, "two-game: built for %s", OPENPETE_GAME_ID);
    return 0;
}
CEOF
    mkdir -p "$WORK/two"
    ln -sfn "$d" "$WORK/two/two-game"
    echo two-game > "$WORK/two/enabled.txt"
    out_a="$(run_game "$WORK/two" $((120 + KEY0)))"
    out_b="$(run_other "$OTHER" "$WORK/two" 120)"
    if printf '%s\n' "$out_a" | grep -q "two-game \[$PG_GAME\]: compiling" &&
       printf '%s\n' "$out_b" | grep -q "two-game \[$OTHER\]: compiling" &&
       printf '%s\n' "$out_a" | grep -q "two-game: built for $PG_GAME" &&
       printf '%s\n' "$out_b" | grep -q "two-game: built for $OTHER" &&
       [ -f "$d/.build/$PG_GAME/two-game.so" ] && [ -f "$d/.build/$OTHER/two-game.so" ]; then
        ok "2 objects: .build/$PG_GAME/ and .build/$OTHER/, labels [$PG_GAME] and [$OTHER]"
    else
        bad "two-game mod did not build one object per game"
        printf '%s\n%s\n' "$out_a" "$out_b" | grep -E 'two-game' | head -6
    fi
else
    say "two games: SKIP - no $OTHER binary at $OTHER_BIN"
fi

# ── S8. windows: the fixture DLLs export what the loader resolves ────────
say "windows: fixture DLLs export entry, abi and the recorded game"
# The engine's Windows line (mod_compile) passes -Wl,--export-all-symbols.
# shellcheck source=scripts/lib/mingw.sh
source scripts/lib/mingw.sh
WCC="$(mingw_find_cc "$(mingw_spyro_root "$PWD")" 2>/dev/null || true)"
WOBJDUMP=""
for t in "$(dirname "${WCC:-/x}")/llvm-objdump" "$(dirname "${WCC:-/x}")/x86_64-w64-mingw32-objdump" \
         "$(command -v x86_64-w64-mingw32-objdump || true)"; do
    [ -x "$t" ] && { WOBJDUMP="$t"; break; }
done
if [ -z "$WCC" ] || [ -z "$WOBJDUMP" ]; then
    say "windows: SKIP - no mingw cross compiler or objdump"
else
    n_dll=0
    # wdll <name> <want game export 0|1> <flags...>
    wdll() {
        local name="$1" want="$2"; shift 2
        local dll="$WORK/win-$name.dll"
        rm -f "$dll"
        if ! "$WCC" -shared -Wl,--export-all-symbols -O2 -fno-strict-aliasing \
                -Wall -Wundef -static-libgcc "$@" \
                -o "$dll" "$WORK/idsrc/body.c" > "$WORK/win-$name.log" 2>&1; then
            bad "windows fixture $name did not compile"; return
        fi
        local ex; ex="$("$WOBJDUMP" -p "$dll" | awk '/Export Table:|Name Pointer\] Table/{f=1; next} f && /^[[:space:]]*$/{f=0} f')"
        local has_entry=0 has_abi=0 has_game=0
        printf '%s\n' "$ex" | grep -qw openpete_mod_entry && has_entry=1
        printf '%s\n' "$ex" | grep -qw openpete_mod_abi && has_abi=1
        printf '%s\n' "$ex" | grep -qw openpete_mod_game && has_game=1
        if [ $has_entry -eq 1 ] && [ $has_abi -eq 1 ] && [ $has_game -eq "$want" ]; then
            ok "$name.dll exports entry, abi$([ "$want" -eq 1 ] && echo ', game')"
            n_dll=$((n_dll + 1))
        else
            bad "$name.dll exports entry=$has_entry abi=$has_abi game=$has_game (want game=$want)"
        fi
    }
    wdll own    1 "${G_OWN[@]}"
    wdll other  1 "${G_OTHER[@]}"
    wdll any    1 "${G_ANY[@]}"
    wdll legacy 0 "${G_NONE[@]}"
    wdll own-marked 1 -DID_DLLEXPORT "${G_OWN[@]}"
    if ! "$WCC" -fsyntax-only -DOPENPETE_MOD_ANY_GAME -I"$SDK_GAME_DIR" -I"$SDK_ROOT" \
            "$WORK/idsrc/body.c" > "$WORK/win-any-pergame.log" 2>&1 &&
       grep -q 'openpete_game.h is per-game' "$WORK/win-any-pergame.log"; then
        n_dll=$((n_dll + 1)); ok "\"*\" cross-compile with games/$PG_GAME/ stops at #error"
    else
        bad "\"*\" cross-compile with games/$PG_GAME/ did not stop at #error"
    fi
    [ "$n_dll" -eq 6 ] && ok "windows: 6/6 export and #error checks ($(basename "$WCC"))"
fi

# ── S9. override_ovl argument refusals ──────────────────────────────────
# Per game: an address that is an entry of two overlays the demo visits
# (A and B), and an EXE address.
case "$PG_GAME" in
    spyro-1) OVL_A=26 OVL_ADDR=0x800897A4 EXE_ADDR=0x8003385C ;;
    spyro-2) OVL_A=10 OVL_ADDR=0x80081B90 EXE_ADDR=0x80020000 ;;
    spyro-3) OVL_A=23 OVL_ADDR=0x800983C0 EXE_ADDR=0x80020000 ;;
esac
say "override_ovl: four refusals and one binding on $PG_GAME (overlay $OVL_A, $OVL_ADDR)"
d="$WORK/ovlsrc/ovl-args"
mkdir -p "$d/src"
mod_toml "$d" ovl-args "game = \"$PG_GAME\""
cat > "$d/src/ovl.c" <<CEOF
#include <openpete_mod_api.h>
static const openpete_mod_api_t* g_api;
static void pass(CPUState* cpu) { g_api->base(cpu); }
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api;
    int r1 = api->override_ovl(self, 9999u, ${OVL_ADDR}u, pass);
    int r2 = api->override_ovl(self, 0u, ${OVL_ADDR}u, pass);
    int r3 = api->override_ovl(self, ${OVL_A}u, ${EXE_ADDR}u, pass);
    int r4 = api->override_ovl(self, ${OVL_A}u, ${OVL_ADDR}u + 2u, pass);
    int r5 = api->override_ovl(self, ${OVL_A}u, ${OVL_ADDR}u, pass);
    api->log(self, OP_MOD_LOG_INFO, "ovl-args rc %d %d %d %d %d",
             r1, r2, r3, r4, r5);
    return 0;
}
CEOF
mkdir -p "$WORK/ovlargs"
ln -sfn "$d" "$WORK/ovlargs/ovl-args"
echo ovl-args > "$WORK/ovlargs/enabled.txt"
out="$(run_game "$WORK/ovlargs" $((300 + KEY0)))"
printf '%s\n' "$out" > "$WORK/ovl-args.log"
n_ref="$(grep -c "mod:ovl-args.*override_ovl(.*) refused on $PG_GAME" "$WORK/ovl-args.log" || true)"
if grep -q "ovl-args rc -1 -1 -1 -1 0" "$WORK/ovl-args.log" &&
   [ "$n_ref" -eq 4 ] &&
   grep -q "override_ovl(9999, $OVL_ADDR) refused on $PG_GAME: the id is not in" "$WORK/ovl-args.log" &&
   [ "$(grep -c "mod:ovl-args.*override registered" "$WORK/ovl-args.log")" -eq 1 ] &&
   grep -q "mod:ovl-args.*override registered at $OVL_ADDR in overlay .* (id $OVL_A)" "$WORK/ovl-args.log"; then
    ok "4 refusals (rc -1, mod/id/address/game logged), 1 binding in overlay $OVL_A"
else
    bad "override_ovl: refusal lines $n_ref/4 (see $WORK/ovl-args.log)"
    grep -E "ovl-args" "$WORK/ovl-args.log" | head -8
fi

# ── S10. the [mod] api pin and overlay-window overrides ─────────────────
# pin_mod <id> <api> <game-line or ""> <body>: a fixture whose entry
# returns the last override's rc, so a refusal leaves it unloaded.
pin_mod() {
    local id="$1" api="$2" gl="$3" body="$4"
    local md="$WORK/pinsrc/$id"
    mkdir -p "$md/src"
    mod_toml "$md" "$id" "$gl" "$api"
    cat > "$md/src/pin.c" <<CEOF
#include <openpete_mod_api.h>
static const openpete_mod_api_t* g_api;
static void pass(CPUState* cpu) { g_api->base(cpu); }
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    int rc = 0;
    g_api = api;
    $body
    return rc;
}
CEOF
    ln -sfn "$md" "$WORK/pin/$id"
    echo "$id" >> "$WORK/pin/enabled.txt"
}
say "api pin: overlay-window overrides by [mod] api on $PG_GAME"
mkdir -p "$WORK/pin"; : > "$WORK/pin/enabled.txt"
G_LINE="game = \"$PG_GAME\""
pin_mod pin-new-addr "$API_VER" "$G_LINE" "rc = api->override_addr(self, ${OVL_ADDR}u, pass);"
pin_mod pin-old-addr 12 "$G_LINE" "rc = api->override_addr(self, ${OVL_ADDR}u, pass); rc |= api->override_addr(self, ${OVL_ADDR}u, pass);"
pin_mod pin-gameless 12 "" "rc = api->override_addr(self, ${OVL_ADDR}u, pass);"
pin_mod pin-nosuch "$API_VER" "$G_LINE" "rc = api->override_name(self, \"NoSuchFn\", pass);"
if [ "$PG_GAME" = "spyro-1" ]; then
    pin_mod pin-new-name "$API_VER" "$G_LINE" "rc = api->override_name(self, \"func_8007AE08\", pass);"
    pin_mod pin-old-name 12 "$G_LINE" "rc = api->override_name(self, \"func_8007AE08\", pass);"
    pin_mod pin-scoped-name "$API_VER" "$G_LINE" "rc = api->override_name(self, \"func_level_15_8007AE08\", pass);"
fi
out="$( PG_CAPTURE_ENV=(OPENPETE_MOD_LINK_CALLS=1)
        run_game "$WORK/pin" $((600 + KEY0)) )"
printf '%s\n' "$out" > "$WORK/pin.log"
# loaded <id>: 1 when the loader reports the mod loaded.
loaded() { grep -q "loaded $1 v" "$WORK/pin.log" && echo 1 || echo 0; }
n_pin=0; want_pin=0
pin_ok() { want_pin=$((want_pin + 1)); if eval "$2"; then ok "$1"; n_pin=$((n_pin + 1)); else bad "$1"; fi; }
pin_ok "boundary pin, window override_addr: refused and not loaded" \
    '[ "$(loaded pin-new-addr)" = 0 ] && grep -q "mod:pin-new-addr.*override_addr(${OVL_ADDR}) refused on $PG_GAME: .*occurs in .*override_ovl" "$WORK/pin.log"'
pin_ok "override_name(\"NoSuchFn\"): refused naming the game, not loaded" \
    '[ "$(loaded pin-nosuch)" = 0 ] && grep -q "mod:pin-nosuch.*\"NoSuchFn\" not in the $PG_GAME SDK symbol table" "$WORK/pin.log"'
if [ "$PG_GAME" = "spyro-1" ]; then
    pin_ok "api 12, window override_addr: unscoped link, deprecation once" \
        '[ "$(loaded pin-old-addr)" = 1 ] && [ "$(grep -c "mod:pin-old-addr.*binds every overlay with a function there" "$WORK/pin.log")" = 1 ]'
    pin_ok "game-less api 12: loads on spyro-1" '[ "$(loaded pin-gameless)" = 1 ]'
    pin_ok "boundary pin, ambiguous func_8007AE08: refused listing its overlays, stable name first" \
        '[ "$(loaded pin-new-name)" = 0 ] && grep -q "mod:pin-new-name.*override_name(func_8007AE08) refused on spyro-1: .*level_15 (Flight1_level_15, func_level_15_8007AE08" "$WORK/pin.log"'
    pin_ok "api 12, ambiguous func_8007AE08: unscoped link, deprecation and legacy warning" \
        '[ "$(loaded pin-old-name)" = 1 ] && grep -q "mod:pin-old-name.*binds every overlay" "$WORK/pin.log" && grep -q "mod:pin-old-name.*legacy raw alias" "$WORK/pin.log"'
    pin_ok "boundary pin, func_level_15_8007AE08: binds its overlay" \
        '[ "$(loaded pin-scoped-name)" = 1 ] && ! grep -q "mod:pin-scoped-name.*binds every overlay" "$WORK/pin.log"'
else
    pin_ok "api 12 with game = $PG_GAME, window override_addr: refused, not loaded" \
        '[ "$(loaded pin-old-addr)" = 0 ] && grep -q "mod:pin-old-addr.*refused on $PG_GAME: .*$PG_GAME binds overlay-window overrides to one overlay" "$WORK/pin.log"'
    pin_ok "game-less api 12: neither compiled nor listed on $PG_GAME" \
        '[ "$(loaded pin-gameless)" = 0 ] && grep -q "pin-gameless targets game \"spyro-1\" (no \[mod\] game key, api pin below 13 or absent) - skipped" "$WORK/pin.log" && ! grep -q "pin-gameless \[$PG_GAME\]: compiling" "$WORK/pin.log"'
fi
[ "$n_pin" -eq "$want_pin" ] && ok "api pin: $n_pin/$want_pin"

# ── S11. a hello-anchor port: a named override on the per-tick camera ────
# function, engaged (its link's call counter above 0).
case "$PG_GAME" in
    spyro-1) CAM_FN=CameraUpdate ;;
    spyro-2) CAM_FN=func_8001D87C ;;
    spyro-3) CAM_FN=func_8001204C ;;
esac
say "hello-anchor port: override_name(\"$CAM_FN\") engages on $PG_GAME"
d="$WORK/anchorsrc/anchor-port"
mkdir -p "$d/src"
mod_toml "$d" anchor-port "game = \"$PG_GAME\""
cat > "$d/src/anchor.c" <<CEOF
#include <openpete_mod_api.h>
static const openpete_mod_api_t* g_api;
static openpete_mod_t* g_self;
static unsigned g_calls;
static void on_camera(CPUState* cpu) {
    if (g_calls++ == 0)
        g_api->log(g_self, OP_MOD_LOG_INFO, "anchor-port: first call");
    g_api->base(cpu);
}
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api; g_self = self;
    return api->override_name(self, "$CAM_FN", on_camera);
}
CEOF
mkdir -p "$WORK/anchor"
ln -sfn "$d" "$WORK/anchor/anchor-port"
echo anchor-port > "$WORK/anchor/enabled.txt"
out="$( PG_CAPTURE_ENV=(OPENPETE_MOD_LINK_CALLS=1)
        run_game "$WORK/anchor" $((6000 + KEY0)) )"
calls="$(printf '%s\n' "$out" | sed -n 's/.*link-calls owner=anchor-port addr=\(0x[0-9A-F]*\) overlay=0 resident=- calls=\([0-9]*\).*/\2/p' | head -1)"
if printf '%s\n' "$out" | grep -q "anchor-port: first call" && [ "${calls:-0}" -gt 0 ]; then
    ok "override on $CAM_FN engaged: $calls calls in 6000 VBLs"
else
    bad "override on $CAM_FN not engaged (calls ${calls:-none})"
    printf '%s\n' "$out" | grep -E 'anchor-port|link-calls' | head -5
fi
