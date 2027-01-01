/* mod_filter_params.h - the numbers that a mod's texture filter reads from the
 * mod's settings: `params` of a [[filter]] block.
 *
 * A table from a name in the filter's shader to the key of a [[config]] row,
 * whose type and range the number has. Reads the parsed manifest alone, no
 * value of the player's. Refusals are lines for the log, written as
 * mod_filter.c writes its own. */
#ifndef OPENPETE_MOD_FILTER_PARAMS_H
#define OPENPETE_MOD_FILTER_PARAMS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct toml_table_t;

#define OPENPETE_MOD_FILTER_PARAMS_MAX 8   /* OPENPETE_TEXTURE_FILTER_NUMBERS, RHI_FILTER_NUMBERS */

/* One number: a name in the shader and the setting behind it. */
typedef struct {
    char   name[32];
    char   key[96];    /* of the [[config]] row */
    char   type;       /* 'd' float, 'i' int, 'b' bool, as a [[config]] row has it */
    double min, max;   /* both included; 0 and 1 for a bool */
    double def;        /* the row's default, inside the range */
} openpete_mod_filter_param_t;

/** @brief Read a block's `params`.
 *
 * @param root The manifest's root table.
 * @param params The value of the key as a table, or NULL when it is none.
 * @param out Receives them in the order of the file; OPENPETE_MOD_FILTER_PARAMS_MAX of them.
 * @param why Receives the refusal, without the block's name.
 * @param cap Its size.
 * @return Their count, or -1 after a refusal. */
int openpete_mod_filter_params_read(const struct toml_table_t* root, const struct toml_table_t* params,
                                    openpete_mod_filter_param_t* out, char* why, int cap);

/* Room for openpete_mod_filter_params_text. */
#define OPENPETE_MOD_FILTER_PARAMS_TEXT (64 + OPENPETE_MOD_FILTER_PARAMS_MAX * (32 + 96 + 4))

/** @brief Write what of a filter's numbers its module and its place among the settings depend on: the mod, and each name with its type and setting; no range and no value.
 *
 * Two filters of one text have the same modules, and yet numbers of their
 * own, so this belongs to a filter's key.
 * @param owner The mod's id.
 * @param p The numbers.
 * @param n Their count.
 * @param out Receives the text, "" without numbers. */
void openpete_mod_filter_params_text(const char* owner, const openpete_mod_filter_param_t* p, int n, char out[OPENPETE_MOD_FILTER_PARAMS_TEXT]);

/** @brief Return the 32 bits that a shader reads for a value: brought into the range, and the default for one that is no number.
 *
 * @param p The number.
 * @param value The value; a bool is 0 or not 0.
 * @return The bits: a float's, an int's two's complement, or 0 and 1 for a bool. */
uint32_t openpete_mod_filter_param_word(const openpete_mod_filter_param_t* p, double value);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_PARAMS_H */
