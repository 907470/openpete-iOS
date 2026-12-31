/* core/mods/mod_config_edits.c - a list of settings to be written (mod_config_edits.h). */
#include "mod_config_edits.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** @brief Copy a text with malloc; NULL stands for "". */
static char* text_copy(const char* s) {
    const size_t n = strlen(s ? s : "") + 1;
    char* out = (char*)malloc(n);
    if (out) memcpy(out, s ? s : "", n);
    return out;
}

/** @brief Free one row's texts. */
static void row_free(openpete_mods_cfg_edit_t* e) {
    free((void*)e->key);
    free((void*)e->sval);
}

/* A float counts by the digits the file keeps of it, since a slider's value
 * comes back from the file rounded to them. */
int openpete_mod_edit_same(const openpete_mods_cfg_edit_t* a, const openpete_mods_cfg_edit_t* b) {
    if (a->type != b->type || strcmp(a->key, b->key) != 0) return 0;
    if (a->type == 's') return strcmp(a->sval ? a->sval : "", b->sval ? b->sval : "") == 0;
    if (a->type != 'd') return a->type == 'b' ? !a->ival == !b->ival : a->ival == b->ival;
    char x[64], y[64];
    snprintf(x, sizeof x, "%g", a->fval);
    snprintf(y, sizeof y, "%g", b->fval);
    return strcmp(x, y) == 0;
}

const openpete_mods_cfg_edit_t* openpete_mod_edits_find(const openpete_mod_edits_t* list, const char* key) {
    for (int i = 0; i < list->n; i++)
        if (strcmp(list->rows[i].key, key) == 0) return &list->rows[i];
    return NULL;
}

/** @brief Return the place of a key's edit, a new empty one at the end when it has none.
 * @return The place, or NULL when out of memory. */
static openpete_mods_cfg_edit_t* place_for(openpete_mod_edits_t* list, const char* key) {
    const openpete_mods_cfg_edit_t* at = openpete_mod_edits_find(list, key);
    if (at) return &list->rows[at - list->rows];
    openpete_mods_cfg_edit_t* grown =
        (openpete_mods_cfg_edit_t*)realloc(list->rows, ((size_t)list->n + 1) * sizeof *grown);
    if (!grown) return NULL;
    list->rows = grown;
    memset(&grown[list->n], 0, sizeof *grown);
    return &grown[list->n++];
}

int openpete_mod_edits_set(openpete_mod_edits_t* list, const openpete_mods_cfg_edit_t* e) {
    const openpete_mods_cfg_edit_t* was = openpete_mod_edits_find(list, e->key);
    if (was && openpete_mod_edit_same(was, e)) return 0;
    openpete_mods_cfg_edit_t row = *e;
    row.key = text_copy(e->key);
    row.sval = text_copy(e->sval);
    openpete_mods_cfg_edit_t* at = row.key && row.sval ? place_for(list, e->key) : NULL;
    if (!at) {
        row_free(&row);
        return -1;
    }
    row_free(at);
    *at = row;
    return 1;
}

int openpete_mod_edits_drop(openpete_mod_edits_t* list, const char* key) {
    const openpete_mods_cfg_edit_t* at = openpete_mod_edits_find(list, key);
    if (!at) return 0;
    const int i = (int)(at - list->rows);
    row_free(&list->rows[i]);
    memmove(&list->rows[i], &list->rows[i + 1], (size_t)(list->n - i - 1) * sizeof *list->rows);
    list->n--;
    return 1;
}

int openpete_mod_edits_copy(openpete_mod_edits_t* out, const openpete_mod_edits_t* from) {
    memset(out, 0, sizeof *out);
    for (int i = 0; i < from->n; i++) {
        if (openpete_mod_edits_set(out, &from->rows[i]) >= 0) continue;
        openpete_mod_edits_clear(out);
        return -1;
    }
    return 0;
}

void openpete_mod_edits_clear(openpete_mod_edits_t* list) {
    for (int i = 0; i < list->n; i++) row_free(&list->rows[i]);
    free(list->rows);
    memset(list, 0, sizeof *list);
}
