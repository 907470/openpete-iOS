/* core/renderer/nr/nr_filter_plan.h - which texel filter each kind of surface
 * draws with, and the pipeline forms that takes. Pure: text and numbers in, a
 * plan out.
 *
 * A surface's kind is the top nibble of its provenance tag, an OP_CHAN_*
 * value. Seven of them draw texels of VRAM: terrain, player, moby, flame,
 * particle, shadow and tracer. Every other value, the untagged 0 among them,
 * takes form 0, or with one form for every channel that one. */
#ifndef OPENPETE_NR_FILTER_PLAN_H
#define OPENPETE_NR_FILTER_PLAN_H

#include <stddef.h>
#include <stdint.h>

#include "rhi.h"

/* The drawn choice: the pipeline form (rhi_tex_forms) of each kind of
 * surface. */
typedef struct {
    uint8_t  form[16];   /* by tag >> 28 */
    uint32_t serial;     /* rises whenever the drawn choice changes */
} nr_filter_choice;

/* A choice and the forms its pipelines have. */
typedef struct {
    rhi_tex_forms    tex;
    nr_filter_choice choice;
} nr_filter_plan;

/** @brief Return the form a triangle's run draws with.
 * @param c The choice, or NULL for form 0.
 * @param tag The triangle's provenance tag.
 * @return The form. */
static inline int nr_filter_form(const nr_filter_choice *c, uint32_t tag) { return c ? c->form[tag >> 28] : 0; }

/** @brief Return a choice where it divides the textured runs, else NULL: with one form for every kind of surface no triangle need be asked for its own.
 * @param c The choice.
 * @return @p c, or NULL. */
static inline const nr_filter_choice *nr_filter_split(const nr_filter_choice *c)
{
    for (int k = 1; k < 16; k++)
        if (c->form[k] != c->form[0]) return c;
    return NULL;
}

/** @brief Return the filter a harness name stands for: nearest, bilinear, or a value of OPENPETE_TEXFILTER.
 * @param name The name.
 * @param n Its length.
 * @return An RHI_TEX_FILTER_* value, or -1. */
int nr_filter_named(const char *name, size_t n);

/** @brief Return a filter's name in the log: nearest, bilinear, or "harness form".
 * @param filter An RHI_TEX_FILTER_* value.
 * @return The name. */
const char *nr_filter_name(int filter);

/** @brief Return a plan as one word, four bits a channel: its filter.
 *
 * Equal words are equal plans.
 * @param p The plan.
 * @return The word. */
uint32_t nr_filter_plan_word(const nr_filter_plan *p);

/** @brief Return the plan of a word (nr_filter_plan_word).
 * @param word The word.
 * @return The plan, serial 0. */
nr_filter_plan nr_filter_plan_of(uint32_t word);

/** @brief Return the plan of one filter for every surface.
 * @param filter An RHI_TEX_FILTER_* value.
 * @return The plan. */
nr_filter_plan nr_filter_plan_one(int filter);

/** @brief Make the plan a table names at a VBL.
 *
 * The text is one table, or several divided by semicolons, each after the
 * first led by the VBL it holds from: `terrain:bilinear,moby:nearest` or
 * `any:bilinear;2000=terrain:bilinear`. One led by `p<n>` holds from the n-th
 * present after the first at one VBL, which a paused run reaches, until the
 * VBL moves on. The last one that holds is the plan. An entry is a channel and a filter
 * (nr_filter_named); `any` is every channel the table does not name, wherever
 * it stands. A channel no entry covers draws nearest.
 * @param text The text.
 * @param vbl The VBL, as --screenshot-on-frame counts them (openpete_feed_key_now).
 * @param still The presents since the first at this VBL.
 * @param out Receives the plan.
 * @return 1, or 0 with @p out untouched when the text is not such a table. */
int nr_filter_plan_table(const char *text, unsigned vbl, unsigned still, nr_filter_plan *out);

/** @brief Write a plan for the log: the filter's name when every surface has one, else each filtered channel with its filter.
 * @param p The plan.
 * @param out Receives the text.
 * @param size Its size. */
void nr_filter_plan_text(const nr_filter_plan *p, char *out, size_t size);

/** @brief Return a channel's name in a table.
 * @param chan An OP_CHAN_* value.
 * @return The name, or NULL for a kind of surface that takes no filter. */
const char *nr_filter_channel(int chan);

#endif /* OPENPETE_NR_FILTER_PLAN_H */
