/* mod_filter.h - a mod's texture filters as its manifest declares them:
 * the [[filter]] blocks, [texture_filter] and [texture_filter.channels].
 *
 * Reads a parsed manifest into one table, or refuses it with one line for
 * the log. A refused manifest gives the mod no entry in the TEX FILTER row;
 * the rest of the mod is none of this file's business. The files that the
 * filters name are not opened here (mod_filter_source.h). Depends on the
 * TOML reader and the word list of mod_mat_keys.c; no loader, no GPU. */
#ifndef OPENPETE_MOD_FILTER_H
#define OPENPETE_MOD_FILTER_H

#include "mod_filter_params.h"

#ifdef __cplusplus
extern "C" {
#endif

struct toml_table_t;

#define OPENPETE_MOD_FILTER_PICKS_MAX 16
#define OPENPETE_MOD_FILTER_LABEL_MAX 12   /* letters in the menu */

/* Which texels a filter may name. */
enum { OPENPETE_MOD_FILTER_2X2, OPENPETE_MOD_FILTER_4X4, OPENPETE_MOD_FILTER_5X5 };
/* What a filter looks at. */
enum { OPENPETE_MOD_FILTER_NOTHING, OPENPETE_MOD_FILTER_TEXELS };

/* One [[filter]] block. */
typedef struct {
    char* name;
    char* shader;      /* the path in the mod's folder            */
    int   footprint;   /* OPENPETE_MOD_FILTER_2X2, _4X4, _5X5     */
    int   picks;       /* 1 to OPENPETE_MOD_FILTER_PICKS_MAX      */
    int   sees;        /* OPENPETE_MOD_FILTER_NOTHING, _TEXELS    */
    int   light;       /* the colours are mixed as light          */
    int   turned;
    float hold;        /* 0 to 1                                  */
    openpete_mod_filter_param_t param[OPENPETE_MOD_FILTER_PARAMS_MAX];   /* params of them: what it reads from the mod's settings */
    int   params;
    char  owner[64];   /* with params: the mod's id, whose settings they are */
} openpete_mod_filter_t;

/* What a channel is given, besides the index of a filter. */
#define OPENPETE_MOD_FILTER_NEAREST (-1)   /* hard squares  */
#define OPENPETE_MOD_FILTER_UNSET   (-2)   /* nothing said  */
#define OPENPETE_MOD_FILTER_CHANNELS 10    /* one more than the largest OP_CHAN_* */

/* What one source (the manifest, or the mod's C code) says of the channels. */
typedef struct {
    int channel[OPENPETE_MOD_FILTER_CHANNELS];   /* by OP_CHAN_* */
    int any;
} openpete_mod_filter_choice_t;

/* A manifest's filters. */
typedef struct {
    openpete_mod_filter_t* filter;               /* n of them                              */
    int   n;
    char  label[OPENPETE_MOD_FILTER_LABEL_MAX + 1];
    openpete_mod_filter_choice_t choice;
    char  why[320];                              /* the line of a refused manifest, else "" */
} openpete_mod_filters_t;

/** @brief Read a manifest's filters.
 *
 * @param root The manifest's root table.
 * @param mod_name The mod's name, which stands in for a missing label.
 * @param mod_id The mod's id, which stands in for a name that the menu cannot draw.
 * @param out Receives the table or the refusal; free it with openpete_mod_filters_free either way.
 * @return 1 for a mod that is a choice of the TEX FILTER row, 0 for a mod
 *         without any of the three tables, -1 for a refused manifest. */
int openpete_mod_filters_read(const struct toml_table_t* root, const char* mod_name, const char* mod_id,
                              openpete_mod_filters_t* out);

/** @brief Free a table's filters.
 *
 * @param f The table; may be zeroed. */
void openpete_mod_filters_free(openpete_mod_filters_t* f);

/** @brief Return the index of the filter with a name, as [texture_filter.channels] and C code give it.
 *
 * @param f The table.
 * @param name The name; "none" is OPENPETE_MOD_FILTER_NEAREST.
 * @return The index, or OPENPETE_MOD_FILTER_UNSET for an undeclared one. */
int openpete_mod_filter_find(const openpete_mod_filters_t* f, const char* name);

/** @brief Return the channel with a name that takes a filter.
 *
 * @param name The name, such as "terrain".
 * @return OP_CHAN_*, -1 for "any", or -2 for a name that is no such channel. */
int openpete_mod_filter_channel(const char* name);

/** @brief Set every channel of a choice, and any, to OPENPETE_MOD_FILTER_UNSET.
 *
 * @param c The choice. */
void openpete_mod_filter_choice_clear(openpete_mod_filter_choice_t* c);

/** @brief Return the filter a channel is drawn with.
 *
 * The first that is set of: C's value for the channel, the manifest's for
 * it, the same two for the channel it was split off from, C's any, the
 * manifest's any. None set is hard squares.
 * @param parent For each channel the one it was split off from, 0 for none.
 * @param code What the mod's C code has set; NULL for nothing.
 * @param manifest What the manifest says.
 * @param channel OP_CHAN_*.
 * @return An index of the table's filters, or OPENPETE_MOD_FILTER_NEAREST. */
int openpete_mod_filter_resolve(const int parent[OPENPETE_MOD_FILTER_CHANNELS], const openpete_mod_filter_choice_t* code,
                                const openpete_mod_filter_choice_t* manifest, int channel);

/* For each channel the one it was split off from; the parent every caller but a test passes. */
extern const int openpete_mod_filter_parents[OPENPETE_MOD_FILTER_CHANNELS];

/** @brief Return how many texels a footprint has, OP_TEXELS.
 *
 * @param footprint OPENPETE_MOD_FILTER_2X2, _4X4 or _5X5.
 * @return 4, 16 or 21. */
int openpete_mod_filter_texels(int footprint);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_H */
