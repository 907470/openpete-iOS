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

#include "openpete_texture_filter.h"
#include "rhi.h"

/* The drawn choice: the pipeline form (rhi_tex_forms) of each kind of
 * surface. */
/* The filters whose modules are kept beside those in use: the ones a player
 * goes to and fro between. An author who edits a filter makes another one with
 * each edit, and the oldest go. */
enum { NR_FORMS_KEPT = 2 * RHI_PIPE_FORMS + 8 };

typedef struct {
    uint8_t  form[16];   /* by tag >> 28 */
    uint32_t serial;     /* rises whenever the drawn choice changes */
} nr_filter_choice;

/* A choice and the forms its pipelines have. */
typedef struct {
    rhi_tex_forms    tex;
    nr_filter_choice choice;
    const openpete_filter_t *of[RHI_PIPE_FORMS];   /* the mod's filter a form draws, NULL for the engine's */
    uint32_t         table;   /* the serial of the table the plan is made of (openpete_texture_filter_table), 0 for none */
    char             mod[64]; /* the id of the mod whose filters they are, "" for none */
} nr_filter_plan;

/** @brief Return whether two plans draw the same: the same forms, given to the surfaces alike; whatever tables they are made of.
 * @param a A plan.
 * @param b A plan.
 * @return true when they do. */
bool nr_filter_plan_same(const nr_filter_plan *a, const nr_filter_plan *b);

/** @brief Return whether two plans give every kind of surface the same filter, whatever the forms are numbered or shared.
 * @param a A plan.
 * @param b A plan.
 * @return true when they do. */
bool nr_filter_plan_alike(const nr_filter_plan *a, const nr_filter_plan *b);

/** @brief Return the plan to ask for on the way from the plan drawn to the one wanted.
 *
 * A material draws the object of the form its surface had until its own is
 * there (rhi_tex_forms.was), and a form follows one form. So where a mod's
 * filter is in one of the two, surfaces that get one filter but had different
 * forms are kept apart, in forms of their own that need no other object. Once
 * the picture is whole they are put together: the plan wanted is returned.
 * Asked again with what it returned drawn, or still on its way, it returns the same.
 * @param want The plan wanted, in which the surfaces with one filter share a form.
 * @param drawn The plan drawn.
 * @param whole Whether every material draws what the drawn plan says.
 * @return The plan. */
nr_filter_plan nr_filter_plan_next(const nr_filter_plan *want, const nr_filter_plan *drawn, bool whole);

/** @brief Return whether a plan draws with a mod's filter.
 * @param p The plan.
 * @return true when a form does. */
bool nr_filter_plan_by_mod(const nr_filter_plan *p);

/** @brief Return the channels that draw with a form.
 * @param p The plan.
 * @param f The form.
 * @return Bit c for each OP_CHAN_* value that takes a filter. */
unsigned nr_filter_plan_channels(const nr_filter_plan *p, int f);

/** @brief Make the plan of a table in which a mod decides every channel.
 *
 * Channels with one filter share a form (but see nr_filter_plan_next). The filter of a form is
 * RHI_TEX_FILTER_SCENE_BOUND whatever the mod's does, since what it draws is
 * its module's matter; the id of the filter and its reach stand beside it.
 * @param t The table, by_mod set.
 * @return The plan. */
nr_filter_plan nr_filter_plan_of_mod(const openpete_texture_filter_table_t *t);

/** @brief Fill the map from the forms of a plan to those of the plan drawn before it: for each form, the one its lowest channel drew with (rhi_tex_forms.was).
 * @param p The plan.
 * @param before The one before. */
void nr_filter_plan_was(nr_filter_plan *p, const nr_filter_plan *before);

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

/** @brief Return a plan of the engine's filters as one word, four bits a channel: its filter.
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
