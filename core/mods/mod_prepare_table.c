/* core/mods/mod_prepare_table.c - which entries of the mod api a prepare step may call.
 *
 * MOD_API_PREPARE_TABLE has one row for every entry of openpete_mod_api_t, in
 * the struct's order: YES(name) when openpete_mod_prepare_api_t has the entry
 * too, NO(name, "reason") when it has not. An entry is YES when it reads a
 * declared input or reports, and NO when it touches the running game,
 * registers what the mod's entry owns, or reads an input that the result's
 * key does not cover. MOD_PREPARE_API_TABLE has one row for every entry of
 * openpete_mod_prepare_api_t, in that struct's order: SHARED(name) for a YES
 * row's entry, OWN(name) for one that only the prepare step has.
 *
 * The file holds no code. Compiling it checks that
 *
 *   - an entry without a row is an error naming the entry, for each entry
 *     after the last row, where an append-only struct grows; one left out
 *     further up is an error naming the row after it;
 *   - a row without an entry, or a second row for one, is an error naming it;
 *   - a YES row's entry has the same type in both structs and a SHARED row;
 *   - a SHARED row's entry has a YES row, and an OWN row's entry has no NO row;
 *   - a NO row gives a reason.
 *
 * tools/gen_mod_docs.py prints the rows in the api reference, so a reason is
 * text for a mod author. tests/harness/check_prepare_table.sh breaks each
 * rule on a copy and expects the error. */

#include "openpete_mod_prepare.h"

#include <stddef.h>

#define MOD_API_PREPARE_TABLE(YES, NO) \
    NO(override_addr, "it acts on the running game") \
    NO(override_name, "it acts on the running game") \
    NO(base, "it acts on the running game") \
    NO(call, "it acts on the running game") \
    NO(guest, "it acts on the running game") \
    NO(guest_addr, "it acts on the running game") \
    NO(guest_alloc, "it acts on the running game") \
    YES(log) \
    NO(data_dir, "its files are not declared inputs; use `file_read` and `output_write`") \
    NO(register_toggle_hook, "entry registers it") \
    YES(config_bool) \
    YES(config_int) \
    YES(config_float) \
    YES(config_str) \
    NO(ui_status, "`progress` and `fail` report to the player") \
    NO(register_present_hook, "entry registers it") \
    NO(draw_text, "nothing is drawn for the mod yet") \
    NO(shader_register, "entry registers it") \
    NO(postfx_register, "entry registers it") \
    NO(postfx_enable, "the mod has registered nothing yet") \
    NO(postfx_set_uniforms, "the mod has registered nothing yet") \
    NO(sfx_replace, "entry registers it") \
    NO(sfx_play, "no sound of the mod is loaded yet") \
    NO(binding_down, "the player's input is not an input of the result") \
    NO(read_level_data, "the session's disc can still be closed; use `read_sectors`") \
    NO(texpack_fog_shift, "nothing is drawn for the mod yet") \
    NO(material_register, "entry registers it") \
    NO(material_enable, "the mod has registered nothing yet") \
    NO(material_set_params, "the mod has registered nothing yet") \
    NO(material_register_refine, "entry registers it") \
    NO(material_set_selector, "the mod has registered nothing yet") \
    NO(moby_classes, "it reads the running game") \
    NO(vstream_handle, "it acts on the running game") \
    NO(notify, "`progress` and `fail` report to the player") \
    NO(mouse_read, "the player's input is not an input of the result") \
    NO(mouse_capture, "the player's input is not an input of the result") \
    NO(pad_read, "the player's input is not an input of the result") \
    NO(pad_rumble, "the player's input is not an input of the result") \
    NO(disc_path, "a read by path is not checked against the declared inputs; use `read_sectors`") \
    YES(read_sector) \
    NO(override_ovl, "it acts on the running game") \
    YES(game_id) \
    NO(gameplay_live, "it reads the running game") \
    NO(player_pose, "it reads the running game") \
    NO(level_id, "it reads the running game") \
    NO(game_disc_path, "a read by path is not checked against the declared inputs; use `read_sectors`") \
    YES(game_installed) \
    NO(texture_register, "entry registers it") \
    NO(register_shutdown_hook, "entry registers it") \
    NO(save_register, "entry registers it") \
    NO(antipiracy_scan, "it reads the running game") \
    NO(bus_attach, "mods reach each other from entry on") \
    NO(bus_call, "mods reach each other from entry on") \
    NO(bus_call_to, "mods reach each other from entry on") \
    NO(bus_members, "mods reach each other from entry on") \
    NO(mod_key, "mods reach each other from entry on") \
    NO(mod_info, "mods reach each other from entry on") \
    NO(svc_export, "mods reach each other from entry on") \
    NO(svc_get, "mods reach each other from entry on") \
    NO(svc_list, "mods reach each other from entry on") \
    NO(host_control_count, "the engine's settings are not declared inputs") \
    NO(host_control_info_at, "the engine's settings are not declared inputs") \
    NO(host_control_find, "the engine's settings are not declared inputs") \
    NO(host_control_get_num, "the engine's settings are not declared inputs") \
    NO(host_control_get_str, "the engine's settings are not declared inputs") \
    NO(host_control_set_num, "the engine's settings are not declared inputs") \
    NO(host_control_set_str, "the engine's settings are not declared inputs") \
    NO(host_control_fire, "the engine's settings are not declared inputs") \
    NO(host_control_ready, "the engine's settings are not declared inputs") \
    NO(host_control_token, "the engine's settings are not declared inputs") \
    NO(camlock_pose_get, "it acts on the running game") \
    NO(camlock_pose_set, "it acts on the running game") \
    NO(freecam_pose_get, "it acts on the running game") \
    NO(freecam_pose_set, "it acts on the running game") \
    NO(register_host_hook, "entry registers it") \
    NO(texture_filter_set, "it acts on the running game") \
    YES(read_sectors) \
    NO(prepared_dir, "the result is not written yet; use `output_write`")

#define MOD_PREPARE_API_TABLE(SHARED, OWN) \
    SHARED(log) \
    SHARED(config_bool) \
    SHARED(config_int) \
    SHARED(config_float) \
    SHARED(config_str) \
    SHARED(game_id) \
    SHARED(game_installed) \
    SHARED(read_sector) \
    OWN(mod_dir) \
    SHARED(read_sectors) \
    OWN(file_read) \
    OWN(disc_info) \
    OWN(output_write) \
    OWN(progress) \
    OWN(cancelled) \
    OWN(fail)

/* One initializer for each row and none for a member past the last one, which
 * this warning names. */
#pragma GCC diagnostic error "-Wmissing-field-initializers"
#define ZERO(name, ...) 0,
__attribute__((unused)) static const openpete_mod_api_t api_rows_zero = { 0, MOD_API_PREPARE_TABLE(ZERO, ZERO) };
__attribute__((unused)) static const openpete_mod_prepare_api_t prepare_rows_zero = { 0, 0, MOD_PREPARE_API_TABLE(ZERO, ZERO) };

/* A row's place in its table, which its member's offset must equal. */
#define API_ROW(name, ...) api_row_##name,
#define PREPARE_ROW(name)  prepare_row_##name,
enum { MOD_API_PREPARE_TABLE(API_ROW, API_ROW) API_ROWS };
enum { MOD_PREPARE_API_TABLE(PREPARE_ROW, PREPARE_ROW) PREPARE_ROWS };
#define AT_ROW(type, name, row) \
    _Static_assert(offsetof(type, name) == (1 + (size_t)(row)) * sizeof(void*), \
                   #type ": " #name " is not in the struct's order, or the entry before it has no row");
#define API_PLACE(name, ...) AT_ROW(openpete_mod_api_t, name, api_row_##name)
#define PREPARE_PLACE(name)  AT_ROW(openpete_mod_prepare_api_t, name, prepare_row_##name)
MOD_API_PREPARE_TABLE(API_PLACE, API_PLACE)
MOD_PREPARE_API_TABLE(PREPARE_PLACE, PREPARE_PLACE)

/* api_yes_<name> is 1 for a YES row and 0 for a NO row; prepare_has_<name>
 * exists for a SHARED row alone; one_struct_<name> comes from a NO or an OWN
 * row, so an entry with both is defined twice. */
#define NOTHING(name, ...)
#define API_YES(name)      api_yes_##name = 1,
#define API_NO(name, why)  api_yes_##name = 0,
#define PREPARE_HAS(name)  prepare_has_##name = 1,
#define ONE_STRUCT(name, ...) one_struct_##name,
enum { MOD_API_PREPARE_TABLE(API_YES, API_NO) API_YES_END };
enum { MOD_PREPARE_API_TABLE(PREPARE_HAS, NOTHING) PREPARE_HAS_END };
enum { MOD_API_PREPARE_TABLE(NOTHING, ONE_STRUCT) MOD_PREPARE_API_TABLE(NOTHING, ONE_STRUCT) ONE_STRUCT_END };

#define YES_CHECK(name) \
    _Static_assert(prepare_has_##name, #name ": a YES row needs a SHARED row"); \
    _Static_assert(_Generic(((openpete_mod_prepare_api_t*)0)->name, \
                            __typeof__(((openpete_mod_api_t*)0)->name): 1, default: 0), \
                   #name ": the two structs give it different types");
#define NO_CHECK(name, why) \
    _Static_assert(sizeof(why) > 1, #name ": a NO row needs a reason");
#define SHARED_CHECK(name) \
    _Static_assert(api_yes_##name, #name ": the prepare struct has it, so its row is YES");
MOD_API_PREPARE_TABLE(YES_CHECK, NO_CHECK)
MOD_PREPARE_API_TABLE(SHARED_CHECK, NOTHING)
