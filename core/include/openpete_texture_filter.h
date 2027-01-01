/* openpete_texture_filter.h - the texture filter the player chose, and what
 * a mod's choice draws each kind of surface with.
 *
 * The choice is one text: a built-in's word (openpete_texture_filter_builtins),
 * or "mod:" and a mod's id. Every choice but "nearest" and "bilinear", which the
 * renderer's own stages hold, goes through a table. A mod's choice is resolved on the sim thread at the end of a tick boundary,
 * in the drain of a paused game and at launch, from the mods as they are
 * then, into one openpete_texture_filter_table_t. The renderer copies it and
 * learns no manifest, no mod and no name from anywhere else. */
#ifndef OPENPETE_TEXTURE_FILTER_H
#define OPENPETE_TEXTURE_FILTER_H

#include "openpete.h"
#include "openpete_mod_id.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a mod's choice begins with. No mod id holds a colon. */
#define OPENPETE_TEXTURE_FILTER_MOD "mod:"
/* The longest choice: the prefix, a mod's id and the NUL. */
#define OPENPETE_TEXTURE_FILTER_CHOICE_MAX 68

/* Which texels a filter may name, the wider the greater. */
enum { OPENPETE_FILTER_2X2, OPENPETE_FILTER_4X4, OPENPETE_FILTER_5X5 };
/* What a filter looks at. */
enum { OPENPETE_FILTER_NOTHING, OPENPETE_FILTER_TEXELS };

/* One filter of a mod or of the engine (core/mods/mod_filter_builtin.h), checked
 * and ready for a module. It is never changed
 * and never freed, so a pointer to it stays good for the session, over a
 * reload of its mod too. Two filters of equal content are one object. */
typedef struct openpete_filter {
    const char* text;      /* GLSL: op_filter and its helpers, every other name with a prefix of its own */
    size_t      len;       /* bytes of it, the NUL not counted                                           */
    const char* spent;     /* GLSL, NULL for most filters: after a call of op_filter, whether it was cut
                            * short in a loop. What it left in w then means nothing, and the pixel is
                            * drawn as for weights without a sum                                         */
    const char* builtin;   /* NULL for a mod's. Else the engine's own word for it: its stages with
                            * the filter in them are embedded shaders, flt-<word>-<stage>               */
    int         footprint; /* OPENPETE_FILTER_2X2, _4X4, _5X5                                            */
    int         picks;     /* OP_PICKS                                                                   */
    int         sees;      /* OPENPETE_FILTER_NOTHING, _TEXELS                                           */
    int         light;     /* the colours are mixed as light                                             */
    int         turned;    /* the texels come turned towards the pixel's corner                          */
    float       hold;      /* 0 to 1                                                                     */
    int         params;    /* the numbers it reads from its mod's settings (RHI_FILTER_NUMBERS at the most) */
    char        key[65];   /* SHA-256 of all of the above, in hex                                        */
} openpete_filter_t;

/** @brief Return how many texels a footprint has, OP_TEXELS.
 *
 * @param footprint OPENPETE_FILTER_2X2, _4X4 or _5X5, which has no corners.
 * @return 4, 16 or 21. */
static inline int openpete_filter_texels(int footprint) {
    return footprint == OPENPETE_FILTER_2X2 ? 4 : footprint == OPENPETE_FILTER_4X4 ? 16 : 21;
}

/** @brief Return the number that stands for a filter wherever its modules and pipelines are kept: the first 16 digits of its key, never 0, which is the engine's own.
 *
 * The lowest bit says that the filter reads numbers (RHI_OWN_NUMBERS).
 * @param f The filter, or NULL for the engine's.
 * @return The number. */
static inline uint64_t openpete_filter_own(const openpete_filter_t* f) {
    uint64_t own = 0;
    for (int i = 0; f && i < 16; i++) own = own << 4 | (uint64_t)(f->key[i] <= '9' ? f->key[i] - '0' : f->key[i] - 'a' + 10);
    own &= ~(uint64_t)1;
    if (f && !own) own = 2u;
    return f && f->params ? own | 1u : own;
}

/* Places by OP_CHAN_*, one more than the largest. */
#define OPENPETE_TEXTURE_FILTER_CHANNELS 10
/* Channels that can be drawn with a filter, so the most filters in use. */
#define OPENPETE_TEXTURE_FILTERS_MAX 7
/* Room for a mod's directory. */
#define OPENPETE_TEXTURE_FILTER_DIR_MAX 1024

/* What every channel is drawn with while the choice goes through a table. Copied whole. */
typedef struct openpete_texture_filter_table {
    uint32_t serial;       /* another one for every table that differs; 0 before the first           */
    int      by_mod;       /* 0: nearest or bilinear is the choice (openpete_native_get_texture_filter),
                            * and nothing below is set. 1: a mod or another built-in is, and the table
                            * decides every channel, also where it cannot be drawn and every channel
                            * is nearest                                                             */
    const void* mod;       /* the loader's object of the mod that is drawn, else NULL, as for a built-in */
    uint32_t load;         /* counts that object's loads: a reload makes another one                 */
    char     id[64];       /* the mod's id or the built-in's (openpete_mod_filter_choice_id), for lines
                            * in the log and for the mark's note of what the player let draw        */
    char     dir[OPENPETE_TEXTURE_FILTER_DIR_MAX];   /* its directory, where the stages of the engine that
                            * draw its filters have their cache; "" while no mod is drawn            */
    int      filters;      /* how many of filter[] are in use                                        */
    const openpete_filter_t* filter[OPENPETE_TEXTURE_FILTERS_MAX];
    int8_t   channel[OPENPETE_TEXTURE_FILTER_CHANNELS];   /* by OP_CHAN_*: an index of filter[], -1 for nearest */
    int      widest;       /* the widest footprint in use, -1 for none                               */
    int      tried;        /* the player let what the mark holds of this mod draw: materials that
                            * were held from its filters are asked for again                         */
} openpete_texture_filter_table_t;

/* The most numbers one filter reads. */
#define OPENPETE_TEXTURE_FILTER_NUMBERS 8

/** @brief Return a count that rises with every change of a number that a filter reads (core/mods/mod_filter_numbers.h); any thread.
 *
 * @return The count. */
uint32_t openpete_texture_filter_numbers_changes(void);

/** @brief Copy the numbers in force of one filter; any thread.
 *
 * @param own The filter's id (openpete_filter_own).
 * @param word Receives them as the shader reads them, 0 behind the last.
 * @return 1, or 0 for a filter that has none. */
int openpete_texture_filter_numbers(uint64_t own, uint32_t word[OPENPETE_TEXTURE_FILTER_NUMBERS]);

/** @brief Copy the table in force; any thread.
 *
 * @param out Receives it. */
void openpete_texture_filter_table(openpete_texture_filter_table_t* out);

/* What the renderer tells of the tables it copied, for the mark against a
 * filter that stops the graphics card (core/mods/mod_filter_mark.h):
 *
 *   openpete_texture_filter_drawing(&t)     it asks for the pipelines of a table
 *   openpete_texture_filter_presented(n)    a picture with table n was presented
 *   openpete_texture_filter_device_lost()   the graphics device was lost
 *
 * Every table is announced, one without filters and one of a built-in too.
 * The table before goes on being drawn until all pipelines of the new one
 * stand, so between the two calls both tables count: the filters of either
 * that are new to the run have a line in the file and collect the presents of
 * the tables that hold them. With the first present of the new table the one
 * before is over, and the lines of filters that the new one does not hold go.
 * A table that is asked for while the one before it was never presented takes
 * its place: that one leaves no line, but for filters the new one or the one
 * in the picture holds. It must then be neither presented nor compiled any
 * more, since nothing would tell of it if it stopped the game; to go back to
 * it is to ask for it again.
 *
 * One exception: a filter that got its line for the third time in a run and is
 * then left keeps it until the table in the picture has had
 * OPENPETE_MOD_FILTER_MARK_PRESENTS presents and OPENPETE_MOD_FILTER_MARK_TICKS
 * ticks. A mod that goes to and fro all the time would otherwise have the disk
 * written at every turn, while a filter held for nothing costs the player one
 * press. */

/** @brief Tell that the renderer asks for the pipelines of a table; once for each table, ahead of the first pipeline that is compiled for it, on whatever thread.
 *
 * Ahead of the compile and not of the first submission, since a graphics
 * driver may stop while it compiles. When a filter of the table is new to the
 * run its line is on the disk before this returns, so the call may wait for
 * the disk. Any one thread at a time.
 * @param t The table, copied by openpete_texture_filter_table.
 * @return 1, or 0 when there is no memory for the lines of its new filters: nothing of the table may then be compiled. */
int openpete_texture_filter_drawing(const openpete_texture_filter_table_t* t);

/** @brief Tell that a picture was handed to the screen, after each present; any one thread at a time, and never waits.
 *
 * The first one of a table makes it the table in the picture. A filter whose
 * tables were presented often enough (OPENPETE_MOD_FILTER_MARK_PRESENTS) and
 * for long enough (OPENPETE_MOD_FILTER_MARK_TICKS) is harmless, and its line
 * goes at the next tick boundary.
 * @param serial The serial of the table that the picture was drawn with, which is the one before as long as the new one's pipelines are made. */
void openpete_texture_filter_presented(uint32_t serial);

/** @brief Tell that the graphics device was lost, before the shutdown is asked for: the file then stays as it is; any thread. */
void openpete_texture_filter_device_lost(void);

/** @brief Take this run's filters out of the file at an orderly end, unless the graphics device was lost.
 *
 * The held ones stay, and the run sets no mark after it. Called once the graphics device is gone: a driver that hangs in a compile
 * while the window closes then leaves the lines where they are. */
void openpete_texture_filter_end(void);

/** @brief Tell that the graphics driver refused a filter, or that the engine's stages do not compile with it: its mod's choice then draws every channel at the nearest texel and says SHADER ERROR, for this run or until the filter is another one; any thread.
 *
 * @param key The filter's key.
 * @param why What failed, for the log. */
void openpete_texture_filter_refused(const char* key, const char* why);

/** @brief Tell that memory ran out twice over the filters of a table: when it is the one in force, the choice it was made of then draws every channel at the nearest texel and says NOT ENOUGH MEMORY, until the player chooses again; any thread.
 *
 * It says nothing about the filters, nor about a choice made since.
 * @param table The table's serial. */
void openpete_texture_filter_no_memory(uint32_t table);

/** @brief Report whether the choice in force is held back, since one of its mod's filters stopped an earlier run, until the player lets it draw; any thread.
 *
 * True until the tick boundary after the player did. No choice lets it draw.
 * @param go 1 when the player does: the mod's filters then draw for this run.
 * @return 1 when it is, or was until this call, else 0. */
int openpete_texture_filter_try(int go);

/** @brief Return the serial of the table in force without copying it; any thread.
 *
 * @return The serial. */
uint32_t openpete_texture_filter_serial(void);

/** @brief Return the id in a mod's choice.
 *
 * @param choice The text.
 * @return The part after "mod:", or NULL for any other text. */
static inline const char* openpete_texture_filter_mod_of(const char* choice) {
    const size_t p = sizeof OPENPETE_TEXTURE_FILTER_MOD - 1;
    return strncmp(choice, OPENPETE_TEXTURE_FILTER_MOD, p) == 0 ? choice + p : NULL;
}

/* One value that the TEX FILTER row offers. */
typedef struct {
    char choice[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];   /* the value, as openpete_texture_filter_choose takes it */
    char label[OPENPETE_TEXTURE_FILTER_CHOICE_MAX];    /* what the menus show for it                            */
} openpete_texture_filter_offer_t;

/* The choices every game has without a mod, in the order the menus show. */
#define OPENPETE_TEXTURE_FILTER_BUILTINS 5

/** @brief Return the built-in choices, OPENPETE_TEXTURE_FILTER_BUILTINS of them.
 *
 * @return The first. */
static inline const openpete_texture_filter_offer_t* openpete_texture_filter_builtins(void) {
    static const openpete_texture_filter_offer_t k_builtin[OPENPETE_TEXTURE_FILTER_BUILTINS] = {
        { "nearest", "NEAREST" }, { "bilinear", "BILINEAR" }, { "sharp-bilinear", "SHARP BILINEAR" }, { "jinc2", "JINC2" }, { "xbr", "xBR" }
    };
    return k_builtin;
}

/** @brief Return whether a choice goes through a table: every one but the two that the renderer's own stages hold.
 *
 * @param choice A valid choice.
 * @return 1 or 0. */
static inline int openpete_texture_filter_by_table(const char* choice) {
    return strcmp(choice, "nearest") != 0 && strcmp(choice, "bilinear") != 0;
}

/** @brief Report whether a text can be the choice: a built-in's name, or "mod:" and an id that a mod can have, installed or not.
 *
 * @param choice The text; NULL is none.
 * @return 1 or 0. */
static inline int openpete_texture_filter_valid(const char* choice) {
    if (!choice) return 0;
    for (int i = 0; i < OPENPETE_TEXTURE_FILTER_BUILTINS; i++)
        if (strcmp(choice, openpete_texture_filter_builtins()[i].choice) == 0) return 1;
    const char* id = openpete_texture_filter_mod_of(choice);
    return id && strlen(choice) < OPENPETE_TEXTURE_FILTER_CHOICE_MAX && openpete_mod_id_valid(id);
}

/** @brief Choose the texture filter; any thread.
 *
 * Nearest and bilinear are handed to the renderer at once, every other choice
 * at the next tick boundary. A mod's id is kept whether or not the mod is there.
 * @param choice The text.
 * @return 0, or -1 for a text that is no choice, with nothing changed. */
int openpete_texture_filter_choose(const char* choice);

/** @brief Take the choice a run starts with from the options.
 *
 * @param opts The parsed options, or NULL for the default. */
void openpete_texture_filter_boot(const openpete_options_t* opts);

/** @brief Note that a mod was loaded, switched on or off or changed its values, so that the next tick boundary looks again; any thread. */
void openpete_texture_filter_touch(void);

/** @brief Return a count that moves with every choice and every openpete_texture_filter_touch.
 *
 * @return The count. */
unsigned openpete_texture_filter_touched(void);

/** @brief Return a count that moves with every choice, one of the same value too; any thread.
 *
 * @return The count, never 0. */
unsigned openpete_texture_filter_choices(void);

/* What the sync found out about the choice and the mods, for the menus. */
typedef struct {
    const openpete_texture_filter_offer_t* mods;   /* the mods that are on and a choice */
    int                                    n;
    openpete_texture_filter_offer_t        now;    /* the choice it looked at           */
    const char*                            words;  /* how it stands, "" when it is drawn; a constant string */
    int                                    held;   /* it is not drawn until the player lets it (openpete_texture_filter_try) */
    const char*                            with;   /* the mod of a material that a filter of the choice is held from, "" for none */
    uint32_t                               drawn;  /* the serial of the choice's table when that has filters of a mod, else 0 */
} openpete_texture_filter_offers_t;

/** @brief Replace what the menus are offered; the sync of the mods alone calls it.
 *
 * @param offers The offers, copied. */
void openpete_texture_filter_offers_put(const openpete_texture_filter_offers_t* offers);

/** @brief Report whether something of the choice in force waits for the player to let it draw, as the last sync found it: the choice, or a material with it (openpete_texture_filter_with); any thread.
 *
 * @return 1 or 0. */
int openpete_texture_filter_held(void);

/** @brief Note that a material and a filter stopped an earlier run together, so that the material is drawn without it; any thread.
 *
 * @param filter The filter's key.
 * @param owner The material's mod. */
void openpete_texture_filter_pair_held(const char* filter, const char* owner);

/** @brief Copy the id of the mod whose material a filter of the choice in force is held from, while the rest of the choice is drawn whole; any thread.
 *
 * @param id Receives the id, "" for none; the first of several.
 * @param cap Its size.
 * @return 1 when there is one. */
int openpete_texture_filter_with(char* id, size_t cap);

/** @brief Copy one of the values that the TEX FILTER row offers: the built-ins, the mods that are on and a choice, and the choice in force when it is none of these; any thread.
 *
 * @param i Which one, from 0.
 * @param out Receives it.
 * @return 1, or 0 past the last. */
int openpete_texture_filter_offer(int i, openpete_texture_filter_offer_t* out);

/** @brief Copy what the menus show for the choice in force, and how it stands; any thread.
 *
 * @param label Receives the label.
 * @param cap Its size.
 * @return "" for a choice that is drawn, else why it is not, as the menu writes it: a constant string. COMPILING stands there while
 * something is compiled for the choice (openpete_native_texture_filter_compiling), until the renderer has presented it and draws every
 * material with it that it can; a choice that is prepared without a compile says nothing. */
const char* openpete_texture_filter_standing(char* label, size_t cap);

/** @brief Write the hint of the TEX FILTER row where it has something to say of the value in force: why the chosen mod is not drawn, or which mod set the value and what the player's own is; any thread.
 *
 * @param buf Receives the text, "" for nothing.
 * @param cap Its size. */
void openpete_texture_filter_hint(char* buf, size_t cap);

/** @brief Write what the TEX FILTER row says of a mod: its hint when the mod's texture filter is the choice in force, else ""; any thread.
 *
 * @param mod_id The mod's id.
 * @param buf Receives the text.
 * @param cap Its size; KNOB_STR_MAX holds every one. */
void openpete_texture_filter_hint_of(const char* mod_id, char* buf, size_t cap);

/** @brief Copy the choice as it was made; any thread.
 *
 * @param out Receives the text.
 * @param cap Its size; OPENPETE_TEXTURE_FILTER_CHOICE_MAX holds every one. */
void openpete_texture_filter_chosen(char* out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_TEXTURE_FILTER_H */
