/* core/ui/texture_filter_hint.c - what the menus say of the texture filter
 * in force (openpete_texture_filter_hint).
 *
 * Written in the glyph set of the game's own text: capitals, digits and a
 * full stop, no comma and no quotation mark. */

#include "openpete_knobs.h"
#include "openpete_mods.h"
#include "openpete_texture_filter.h"

#include <stdio.h>
#include <string.h>

/** @brief Copy a loaded mod's name, or the id of one that is not loaded. */
static void mod_name(const char* id, char* out, size_t cap) {
    openpete_mods_menu_info_t m;
    snprintf(out, cap, "%s", id);
    for (int i = 0; openpete_mods_menu_info(i, &m); i++)
        if (strcmp(m.id, id) == 0) snprintf(out, cap, "%s", m.name);
}

/** @brief Copy what the menus show for a value that is offered, or the value itself. */
static void label_of(const char* choice, char* out, size_t cap) {
    openpete_texture_filter_offer_t o;
    snprintf(out, cap, "%.*s", (int)cap - 1, choice);   /* a value of the row is never longer */
    for (int i = 0; openpete_texture_filter_offer(i, &o); i++)
        if (strcmp(o.choice, choice) == 0) snprintf(out, cap, "%s", o.label);
}

void openpete_texture_filter_hint(char* buf, size_t cap) {
    char label[OPENPETE_TEXTURE_FILTER_CHOICE_MAX], id[64], own[KNOB_STR_MAX];
    const knob_desc_t* k = knob_registry_find("texture_filter");
    const char* words = openpete_texture_filter_standing(label, sizeof label);
    char name[64], with[64];
    snprintf(buf, cap, "%s", words);
    if (!words[0] && openpete_texture_filter_with(with, sizeof with)) {
        mod_name(with, name, sizeof name);
        snprintf(buf, cap, "STOPPED THE GAME WITH %s", name);
        return;
    }
    if (words[0] || !k || !openpete_mods_hc_set_by(k, id, sizeof id, own, sizeof own)) return;
    char mine[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    mod_name(id, name, sizeof name);
    label_of(own, mine, sizeof mine);
    if (own[0]) snprintf(buf, cap, "SET BY %s. YOUR OWN IS %s", name, mine);
    else snprintf(buf, cap, "SET BY %s", name);
}

void openpete_texture_filter_hint_of(const char* mod_id, char* buf, size_t cap) {
    char choice[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];
    openpete_texture_filter_chosen(choice, sizeof choice);
    const char* id = openpete_texture_filter_mod_of(choice);
    buf[0] = '\0';
    if (id && strcmp(id, mod_id) == 0) openpete_texture_filter_hint(buf, cap);
}
