#!/usr/bin/env bash
# check_prepare_table.sh - the compile-time checks of core/mods/mod_prepare_table.c.
#
# Each case edits a copy of the table or of one of the two api headers and
# compiles the table: the copy as it stands must compile, and each broken one
# must fail with an error that names the entry at fault. A sample mod with a
# prepare step is then linked under the loader's flags and must export it.
# Every compiler found runs every case: gcc, clang and the mingw cross
# compiler of scripts/lib/mingw.sh; gcc is required.
#
# Usage: tests/harness/check_prepare_table.sh
# Exit 0 when every case holds, 1 otherwise.
set -uo pipefail
cd "$(dirname "$0")/../.." || exit 1
REPO="$PWD"
source scripts/lib/mingw.sh
WORK="$(mktemp -d)" || exit 1
trap 'rm -rf "${WORK:?}"' EXIT

fail=0
ok()  { echo "PASS: $CC_NAME: $1"; }
bad() { echo "FAIL: $CC_NAME: $1"; fail=1; }

API=openpete_mod_api.h PREP=openpete_mod_prepare.h TABLE=mod_prepare_table.c

# compile: the scratch copies, the compiler's output in $WORK/log.
compile() {
    "$CC" -std=gnu99 -DOPENPETE_ENGINE_BUILD -Wall -Wextra -I"$WORK/t" \
        -c "$WORK/t/$TABLE" -o "$WORK/t.o" > "$WORK/log" 2>&1
}
# fresh: the scratch copies as they stand in the tree.
fresh() {
    rm -rf "${WORK:?}/t"; mkdir "$WORK/t"
    cp "core/include/$API" "core/include/$PREP" "core/mods/$TABLE" "$WORK/t/"
}
# breaks <case> <entry> <file> <sed script> [<sed script for the prepare
# header>]: the edit must take, the compile fail, and an error line name the
# entry.
breaks() {
    fresh
    sed -i "$4" "$WORK/t/$3"
    [ $# -lt 5 ] || sed -i "$5" "$WORK/t/$PREP"
    if cmp -s "$WORK/t/$3" "core/include/$3" || cmp -s "$WORK/t/$3" "core/mods/$3"; then
        bad "$1: the edit changed nothing"; return
    fi
    if compile; then bad "$1: it compiles"; return; fi
    # Whole reads: a reader that stops at its match ends the writer with SIGPIPE, which pipefail takes for no match.
    grep -E 'error:' "$WORK/log" | grep -w -E "([a-z_]*_)?$2" > "$WORK/named" || true
    if [ -s "$WORK/named" ]; then
        ok "$1: $(sed -n '1s/.*error: //p' "$WORK/named")"
    else bad "$1: no error names $2"; head -5 "$WORK/log"; fi
}

run_cases() {
    fresh
    if compile && [ ! -s "$WORK/log" ]; then ok "the table as it stands"
    else bad "the table as it stands"; head -5 "$WORK/log"; fi

    breaks "a new entry with no row" new_entry "$API" \
        's/^} openpete_mod_api_t;/    int (*new_entry)(openpete_mod_t* self);\n&/'
    breaks "the last entry's row removed" texture_filter_set "$TABLE" \
        '/^    NO(register_host_hook,/s/ \\$//; /^    NO(texture_filter_set,/d'
    breaks "a row removed further up" config_int "$TABLE" '/^    YES(config_bool)/d'
    breaks "a row with no entry" no_such_entry "$TABLE" \
        's/^    YES(log) \\/&\n    NO(no_such_entry, "x") \\/'
    breaks "a second row" game_id "$TABLE" 's/^    YES(game_id) \\/&\n&/'
    breaks "a misspelled row" data_dri "$TABLE" 's/NO(data_dir,/NO(data_dri,/'
    breaks "YES for an entry prepare lacks" data_dir "$TABLE" 's/NO(data_dir, "[^"]*")/YES(data_dir)/'
    breaks "NO for an entry prepare has" read_sector "$TABLE" 's/^    YES(read_sector)/    NO(read_sector, "x")/'
    breaks "an empty reason" notify "$TABLE" 's/NO(notify, "[^"]*")/NO(notify, "")/'
    breaks "a YES row of another type" config_int "$PREP" \
        's/int64_t (\*config_int)(openpete_mod_t\* self, const char\* key, int64_t def)/int64_t (*config_int)(openpete_mod_t* self, const char* key, int def)/'
    breaks "a new prepare entry with no row" new_entry "$PREP" \
        's/^} openpete_mod_prepare_api_t;/    int (*new_entry)(openpete_mod_t* self);\n&/'
    breaks "OWN for an entry the api has" read_level_data "$TABLE" \
        's/OWN(read_sectors)/OWN(read_level_data)/' 's/(\*read_sectors)/(*read_level_data)/'

    cat > "$WORK/mod.c" <<'CEOF'
#include "openpete_mod_prepare.h"
int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    (void)api; (void)self;
    return 0;
}
int openpete_mod_prepare(const openpete_mod_prepare_api_t* api, openpete_mod_t* self) {
    static uint8_t raw[16 * 2352];
    openpete_mod_disc_info_t disc = { .struct_size = sizeof disc };
    if (api->cancelled(self)) return 1;
    if (api->disc_info(self, OPENPETE_MOD_GAME_SPYRO3, &disc) != 0 || disc.sector_count < 16 ||
        api->read_sectors(self, OPENPETE_MOD_GAME_SPYRO3, 0, 16, raw) != 0) {
        api->fail(self, "cannot read the disc of %s", OPENPETE_MOD_GAME_SPYRO3);
        return 1;
    }
    api->progress(self, 1, 1, "models");
    return api->output_write(self, "assets/models/a.bin", raw, sizeof raw);
}
CEOF
    local flags=(-shared) nm=nm out="$WORK/mod.so"
    if [ "$CC_NAME" = mingw ]; then flags+=(-Wl,--export-all-symbols); out="$WORK/mod.dll"
    else flags+=(-fPIC -D_GNU_SOURCE); nm="nm -D"; fi
    if "$CC" "${flags[@]}" -O2 -g -fno-strict-aliasing -Wall -Wundef -Werror -Icore/include \
            "$WORK/mod.c" core/mods/sdk/openpete_mod_abi.c -o "$out" > "$WORK/log" 2>&1 &&
       $nm "$out" 2>&1 | grep -q " T openpete_mod_prepare$"; then ok "a mod exports its prepare step"
    else bad "a mod exports its prepare step"; head -5 "$WORK/log"; fi
    printf '#include "openpete_mod_prepare.h"\nint x = (int)sizeof(openpete_mod_prepare_api_t);\n' > "$WORK/cxx.cpp"
    if "$CC" -x c++ -Wall -Wextra -Werror -Icore/include -c "$WORK/cxx.cpp" -o "$WORK/t.o" > "$WORK/log" 2>&1
    then ok "the header in C++"; else bad "the header in C++"; head -5 "$WORK/log"; fi
}

for CC_NAME in gcc clang mingw; do
    if [ "$CC_NAME" = mingw ]; then CC="$(mingw_find_cc "$(mingw_spyro_root "$REPO")" || true)"
    else CC="$(command -v "$CC_NAME" || true)"; fi
    if [ -z "$CC" ]; then
        if [ "$CC_NAME" = gcc ]; then bad "not installed"; else echo "SKIP: $CC_NAME: not installed"; fi
        continue
    fi
    echo "== $CC_NAME: $CC"
    run_cases
done
exit "$fail"
