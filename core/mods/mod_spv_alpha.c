/* mod_spv_alpha.c - the alpha trace over a material's SPIR-V (see
 * mod_spv_alpha.h).
 *
 * A forward dataflow over one function at a time. Every float or float
 * vector of up to four components carries a mask: bit c is set while
 * component c is known to equal the parameter's alpha. A value's mask belongs
 * to its id; a Function variable's belongs to the place in the code, so each
 * block has a copy of all variables' masks at its entry. Where paths join the
 * masks are intersected. Values and blocks not reached yet count as holding
 * everything, and masks only ever lose bits, so the walk repeats until
 * nothing changes and what is left holds on every path, loops included. A
 * variable starts at 0, so a path that never stored to it proves nothing.
 *
 * A call that passes alpha on is walked as a frame of its own with the
 * arguments' masks at its entry; any other call yields nothing.
 *
 * A pointer the trace knows names a whole tracked variable, one component of
 * one, or something untracked. An instruction that would make another name
 * for a tracked variable ends the trace. */

#include "mod_spv_alpha.h"

#include <stdlib.h>
#include <string.h>

enum {
    A_NAME = 5, A_LINE = 8, A_EXT_INST_IMPORT = 11, A_STRING = 7, A_TYPE_FIRST = 19, A_TYPE_INT = 21,
    A_TYPE_FLOAT = 22, A_TYPE_VECTOR = 23, A_EXT_INST = 12, A_TYPE_POINTER = 32, A_TYPE_LAST = 38, A_CONSTANT = 43,
    A_FUNCTION = 54, A_FUNCTION_PARAMETER = 55, A_FUNCTION_END = 56, A_FUNCTION_CALL = 57,
    A_VARIABLE = 59, A_LOAD = 61, A_STORE = 62, A_ACCESS_CHAIN = 65, A_IN_BOUNDS_ACCESS_CHAIN = 66,
    A_DECORATE = 71, A_GROUP_DECORATE = 74, A_VECTOR_SHUFFLE = 79, A_COMPOSITE_CONSTRUCT = 80,
    A_COMPOSITE_EXTRACT = 81, A_COMPOSITE_INSERT = 82, A_COPY_OBJECT = 83, A_IMAGE_FIRST = 86, A_IMAGE_LAST = 107, A_SELECT = 169,
    A_PHI = 245, A_LOOP_MERGE = 246, A_SELECTION_MERGE = 247, A_LABEL = 248, A_BRANCH = 249,
    A_BRANCH_CONDITIONAL = 250, A_SWITCH = 251, A_KILL = 252, A_RETURN = 253, A_RETURN_VALUE = 254,
    A_UNREACHABLE = 255, A_NO_LINE = 317, A_TERMINATE_INVOCATION = 4416, A_DEMOTE_TO_HELPER = 5380
};
enum { STORAGE_OUTPUT = 3, STORAGE_FUNCTION = 7, DEC_RELAXED_PRECISION = 0 };

#define ALPHA_IDS_MAX    (1u << 22)   /* the SPIR-V limit on an id bound */
#define ALPHA_FNS_MAX    1024         /* functions op_material may reach */
#define ALPHA_DEPTH_MAX  16           /* calls nested in one another */
#define ALPHA_PARAMS_MAX 32           /* parameters of a function a trace enters */
#define ALPHA_BLOCKS_MAX 8192         /* blocks of one function */
#define ALPHA_VARS_MAX   2048         /* tracked variables of one function */
#define ALPHA_STATE_MAX  (1u << 22)   /* bytes of one function's block states */
#define ALPHA_WORK_MAX   (1u << 20)   /* the work of one answer: an instruction visited or 16 variables copied is 1 */
#define ALPHA_WORK_CALL  512u         /* the work of entering a function */

/* The filter's mark for a run whose material discarded (psx_tap_run.glsl). */
static const char k_drop_mark[] = "op_tap_dead_";

/* What an id is to the walk. */
enum { ID_NONE = 0, ID_VALUE, ID_TRACKED, ID_UNTRACKED };
/* The component a tracked pointer names, past the four of a vector. */
enum { COMP_ALL = 4, COMP_ANY = 5 };
enum { F_TYPED = 1, F_RELAXED = 2, F_DENY = 4, F_SEEN = 8, F_QUEUED = 16, F_ACTIVE = 32, F_CALLED = 64 };

typedef struct {
    uint32_t at;      /* the defining instruction's word, 0 for none */
    uint16_t fn;      /* the 1-based function holding it, 0 at module scope */
    uint16_t slot;    /* a label's block, a tracked pointer's variable */
    uint8_t  kind;    /* ID_* */
    uint8_t  comp;    /* a tracked pointer's component */
    uint8_t  mask;    /* a value's mask */
    uint8_t  flags;   /* F_* */
} alpha_id_t;

typedef struct {
    const uint32_t* w;
    size_t      n;
    alpha_id_t* id;
    uint32_t    bound;
    uint32_t    work;     /* what is left of ALPHA_WORK_MAX */
    int         depth;
    int         why;      /* the first failure, OPENPETE_MOD_ALPHA_KEPT while none */
} alpha_mod_t;

/* One function being walked. */
typedef struct {
    alpha_mod_t* m;
    size_t    at;                          /* its OpFunction */
    uint16_t  fn;
    uint32_t  block[ALPHA_BLOCKS_MAX];     /* each block's OpLabel */
    int       nblocks;
    uint8_t   comps[ALPHA_VARS_MAX];       /* each tracked variable's component count */
    int       nvars;
    uint32_t  param[ALPHA_PARAMS_MAX];     /* parameter ids */
    int       nparams;
    uint8_t*  in;                          /* nblocks rows of nvars masks at block entry, then the current row and the exit row */
    uint8_t*  cur;
    uint8_t*  out;                         /* the variables' masks at every return, intersected */
    uint8_t   reached[ALPHA_BLOCKS_MAX];
    uint8_t   ret;                         /* the returned value's mask at every return, intersected */
    int       returns;
    int       changed;
} alpha_frame_t;

/* What a call hands a frame: per parameter, its mask and whether it is a
 * pointer the frame may track. */
typedef struct { uint8_t mask[ALPHA_PARAMS_MAX], track[ALPHA_PARAMS_MAX]; int n; } alpha_args_t;

/** @brief Record a failure, the first one winning; returns 0. */
static int fail(alpha_mod_t* m, int why) {
    if (m->why == OPENPETE_MOD_ALPHA_KEPT) m->why = why;
    return 0;
}

/** @brief Take work off the budget; returns 0 and fails the trace when none is left. */
static int spend(alpha_mod_t* m, uint32_t units) {
    if (m->work < units) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
    m->work -= units;
    return 1;
}

/** @brief Return the word count of the instruction at a word index, or 0 when it is malformed or past the module. */
static uint32_t len_at(const alpha_mod_t* m, size_t i) {
    if (i >= m->n) return 0;
    const uint32_t wc = m->w[i] >> 16;
    return wc > m->n - i ? 0 : wc;
}

/** @brief Return the opcode of the instruction at a word index. */
static uint32_t op_at(const alpha_mod_t* m, size_t i) { return m->w[i] & 0xFFFFu; }

/** @brief Return an id's record, or the empty record of id 0 when the id is out of bound. */
static alpha_id_t* id_of(const alpha_mod_t* m, uint32_t id) { return &m->id[id < m->bound ? id : 0]; }

/** @brief Return the word index of an id's definition when it has the given opcode and at least a word count, else 0. */
static size_t def_op(const alpha_mod_t* m, uint32_t id, uint32_t op, uint32_t words) {
    const size_t at = id_of(m, id)->at;
    return at && op_at(m, at) == op && len_at(m, at) >= words ? at : 0;
}

/** @brief Return the components of a type the trace carries: 1 for a 32-bit float, 2 to 4 for a vector of them, 0 for any other type. */
static int comps_of_type(const alpha_mod_t* m, uint32_t type) {
    size_t at = def_op(m, type, A_TYPE_VECTOR, 4);
    const uint32_t count = at ? m->w[at + 3] : 1;
    if (at) type = m->w[at + 2];
    at = def_op(m, type, A_TYPE_FLOAT, 3);
    return at && len_at(m, at) == 3 && m->w[at + 2] == 32u && count >= 1 && count <= 4 ? (int)count : 0;
}

/** @brief Return the type id of a value or variable id, 0 when it has none. */
static uint32_t type_of(const alpha_mod_t* m, uint32_t id) {
    const alpha_id_t* d = id_of(m, id);
    return (d->flags & F_TYPED) ? m->w[d->at + 1] : 0;
}

/** @brief Return the pointee type of a pointer type in Function storage, 0 for any other type. */
static uint32_t function_pointee(const alpha_mod_t* m, uint32_t type) {
    const size_t at = def_op(m, type, A_TYPE_POINTER, 4);
    return at && m->w[at + 2] == STORAGE_FUNCTION ? m->w[at + 3] : 0;
}

/* ------------------------------------------------------------------ */
/* the index                                                           */

/** @brief Return whether an OpName instruction holds exactly a name. */
static int name_is(const alpha_mod_t* m, size_t i, uint32_t wc, const char* name) {
    const size_t len = strlen(name) + 1;
    return wc >= 3 && (size_t)(wc - 2) * 4u >= len && memcmp(&m->w[i + 2], name, len) == 0;
}

/** @brief Return the word position of an instruction's result id, 0 when it defines none the trace needs.
 *
 * Types and labels hold it in word 1. Any instruction whose word 1 is a type
 * declared above it is of the form (type, result). */
static uint32_t result_word(const alpha_mod_t* m, size_t i, uint32_t wc) {
    const uint32_t op = op_at(m, i);
    if (wc < 2) return 0;
    if ((op >= A_TYPE_FIRST && op <= A_TYPE_LAST) || op == A_LABEL || op == A_STRING || op == A_EXT_INST_IMPORT)
        return 1;
    const size_t ty = id_of(m, m->w[i + 1])->at;
    return wc >= 3 && ty && op_at(m, ty) >= A_TYPE_FIRST && op_at(m, ty) <= A_TYPE_LAST ? 2 : 0;
}

/** @brief Enter an instruction's result id into the index; an id out of bound or defined twice fails. */
static int index_result(alpha_mod_t* m, size_t i, uint32_t wc, uint16_t fn) {
    const uint32_t rw = result_word(m, i, wc);
    if (!rw) return 1;
    const uint32_t id = m->w[i + rw];
    if (id == 0 || id >= m->bound || m->id[id].at) return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
    alpha_id_t* d = &m->id[id];
    d->at = (uint32_t)i;
    d->fn = fn;
    if (rw == 2) d->flags |= F_TYPED;
    if (fn == 0 && op_at(m, i) == A_VARIABLE) {
        d->kind = ID_UNTRACKED;
        if (wc >= 4 && m->w[i + 3] == STORAGE_OUTPUT) d->flags |= F_DENY;
    }
    return 1;
}

/** @brief Read an instruction ahead of the functions: the root's name, the drop mark's name, a relaxed-precision decoration.
 *
 * @param root Receives the id the name belongs to; a second one fails.
 * @return 1, or 0 when the trace failed. */
static int index_annotation(alpha_mod_t* m, size_t i, uint32_t wc, const char* fn_name, uint32_t* root) {
    const uint32_t op = op_at(m, i);
    if (op == A_GROUP_DECORATE) return fail(m, OPENPETE_MOD_ALPHA_OPAQUE);
    if (op == A_DECORATE && wc >= 3 && m->w[i + 2] == DEC_RELAXED_PRECISION)
        id_of(m, m->w[i + 1])->flags |= F_RELAXED;
    if (op != A_NAME) return 1;
    if (name_is(m, i, wc, k_drop_mark)) id_of(m, m->w[i + 1])->flags |= F_DENY;
    if (!name_is(m, i, wc, fn_name)) return 1;
    if (*root) return fail(m, OPENPETE_MOD_ALPHA_NO_FN);
    *root = m->w[i + 1];
    return 1;
}

/** @brief Index every id of the module and find the named function.
 *
 * @param root Receives the function's id, 0 when the name is missing.
 * @return 1, or 0 when the trace failed. */
static int index_module(alpha_mod_t* m, const char* fn_name, uint32_t* root) {
    uint32_t fns = 0;
    int inside = 0;
    size_t i = 5;
    for (uint32_t wc; i < m->n; i += wc) {
        const uint32_t op = op_at(m, i);
        wc = len_at(m, i);
        if (!wc || (op == A_FUNCTION && (inside || wc < 5)) || (op == A_FUNCTION_END && !inside))
            return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
        if (op == A_FUNCTION) {
            inside = 1;
            if (++fns > UINT16_MAX) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
        }
        if (!index_result(m, i, wc, (uint16_t)(inside ? fns : 0))) return 0;
        if (!fns && !index_annotation(m, i, wc, fn_name, root)) return 0;
        if (op == A_FUNCTION_CALL && wc >= 4) id_of(m, m->w[i + 3])->flags |= F_CALLED;
        if (op == A_FUNCTION_END) inside = 0;
    }
    return inside ? fail(m, OPENPETE_MOD_ALPHA_MALFORMED) : 1;
}

/* ------------------------------------------------------------------ */
/* what the function can reach                                         */

typedef struct { uint32_t id[ALPHA_FNS_MAX]; int n; } alpha_fns_t;

/** @brief Queue a function once; an id that is no function, or a full queue, fails. */
static int fn_queue(alpha_mod_t* m, alpha_fns_t* q, uint32_t id) {
    if (!def_op(m, id, A_FUNCTION, 5)) return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
    if (m->id[id].flags & F_QUEUED) return 1;
    if (q->n == ALPHA_FNS_MAX) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
    m->id[id].flags |= F_QUEUED;
    q->id[q->n++] = id;
    return 1;
}

/** @brief Return the first word of an instruction that can be a pointer operand, its word count when none can.
 *
 * The composite and image instructions take no pointer, and an extended
 * instruction's number sits before its operands; their literals are small
 * numbers that ids can equal. Every word of any other instruction counts. */
static uint32_t pointer_words(uint32_t op, uint32_t wc) {
    if (op == A_EXT_INST) return wc < 5 ? wc : 5;
    if ((op >= A_VECTOR_SHUFFLE && op <= A_COMPOSITE_INSERT) || (op >= A_IMAGE_FIRST && op <= A_IMAGE_LAST) ||
        op == A_LABEL || op == A_LINE || op == A_SWITCH)
        return wc;
    return 1;
}

/** @brief Return whether an instruction may write through an id marked F_DENY.
 *
 * A load reads only; a store writes through its first operand; an access
 * chain counts when its base is marked, whatever is done with it; any other
 * instruction when a word that can be a pointer is. */
static int writes_denied(const alpha_mod_t* m, size_t i, uint32_t wc) {
    const uint32_t op = op_at(m, i);
    uint32_t from = pointer_words(op, wc), to = wc;
    if (op == A_LOAD) return 0;
    if (op == A_STORE) to = wc < 2 ? wc : 2;
    if (op == A_ACCESS_CHAIN || op == A_IN_BOUNDS_ACCESS_CHAIN) {
        from = 3;
        to = wc < 4 ? wc : 4;
    }
    for (uint32_t k = from; k < to; k++)
        if (id_of(m, m->w[i + k])->flags & F_DENY) return 1;
    return 0;
}

/** @brief Return whether an opcode ends a block without ending the invocation. */
static int ends_block(uint32_t op) {
    return op == A_BRANCH || op == A_BRANCH_CONDITIONAL || op == A_SWITCH || op == A_RETURN ||
           op == A_RETURN_VALUE || op == A_UNREACHABLE;
}

/** @brief Scan one function for an instruction that drops the pixel, and queue its callees.
 *
 * A block that ends in any instruction but the known terminators fails, so
 * one that ends the invocation in a way unknown here does not pass.
 * @param at Its OpFunction.
 * @return 1, or 0 when the trace failed. */
static int scan_function(alpha_mod_t* m, size_t at, alpha_fns_t* q) {
    int open = 0;
    for (size_t i = at + len_at(m, at); op_at(m, i) != A_FUNCTION_END; i += len_at(m, i)) {
        const uint32_t op = op_at(m, i), wc = len_at(m, i);
        if (op == A_KILL || op == A_TERMINATE_INVOCATION || op == A_DEMOTE_TO_HELPER)
            return fail(m, OPENPETE_MOD_ALPHA_DROPS);
        if (writes_denied(m, i, wc)) return fail(m, OPENPETE_MOD_ALPHA_WRITES);
        if (op == A_FUNCTION_CALL && (wc < 4 || !fn_queue(m, q, m->w[i + 3])))
            return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
        if (op == A_LABEL && open) return fail(m, OPENPETE_MOD_ALPHA_OPAQUE);
        if (op == A_LABEL) open = 1;
        else if (ends_block(op)) open = 0;
    }
    return open ? fail(m, OPENPETE_MOD_ALPHA_OPAQUE) : 1;
}

/** @brief Scan a function and every function it reaches for a drop.
 *
 * @return 1 when none drops the pixel, 0 when the trace failed. */
static int scan_reachable(alpha_mod_t* m, uint32_t root) {
    alpha_fns_t* q = (alpha_fns_t*)calloc(1, sizeof *q);
    if (!q) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
    int ok = fn_queue(m, q, root);
    for (int k = 0; ok && k < q->n; k++) ok = scan_function(m, m->id[q->id[k]].at, q);
    free(q);
    return ok;
}

/* ------------------------------------------------------------------ */
/* a frame's blocks, variables and pointers                            */

/** @brief Give a variable or pointer parameter a slot when its pointee is a type the trace carries; otherwise mark it untracked. */
static int slot_new(alpha_frame_t* f, alpha_id_t* d, uint32_t ptr_type) {
    alpha_mod_t* m = f->m;
    const int comps = (d->flags & F_RELAXED) ? 0 : comps_of_type(m, function_pointee(m, ptr_type));
    d->kind = ID_UNTRACKED;
    if (!comps) return 1;
    if (f->nvars == ALPHA_VARS_MAX) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
    d->kind = ID_TRACKED;
    d->comp = COMP_ALL;
    d->slot = (uint16_t)f->nvars;
    f->comps[f->nvars++] = (uint8_t)comps;
    return 1;
}

/** @brief Resolve an access chain: into a tracked vector one component, or any when the index is no constant within it.
 *
 * @return 1, or 0 when its base is no pointer the trace knows. */
static int chain_new(alpha_frame_t* f, size_t i, uint32_t wc, alpha_id_t* d) {
    alpha_mod_t* m = f->m;
    const alpha_id_t* b = wc >= 4 ? id_of(m, m->w[i + 3]) : m->id;
    if ((b->fn && b->fn != f->fn) || (b->kind != ID_TRACKED && b->kind != ID_UNTRACKED))
        return fail(m, OPENPETE_MOD_ALPHA_OPAQUE);
    d->kind = b->kind;
    if (b->kind == ID_UNTRACKED) return 1;
    d->slot = b->slot;
    d->comp = wc == 4 ? b->comp : COMP_ANY;
    const size_t c = wc == 5 && b->comp == COMP_ALL ? def_op(m, m->w[i + 4], A_CONSTANT, 4) : 0;
    if (c && len_at(m, c) == 4 && def_op(m, m->w[c + 1], A_TYPE_INT, 4) && m->w[c + 3] < f->comps[b->slot])
        d->comp = (uint8_t)m->w[c + 3];
    return 1;
}

/** @brief Prepare a frame for one parameter: a value takes its argument's mask, a pointer a slot when the caller's is tracked. */
static int param_new(alpha_frame_t* f, size_t i, alpha_id_t* d, const alpha_args_t* args) {
    alpha_mod_t* m = f->m;
    if (f->nparams >= args->n) return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
    const int k = f->nparams++;
    const uint32_t type = m->w[i + 1];
    f->param[k] = m->w[i + 2];
    if (def_op(m, type, A_TYPE_POINTER, 4)) {
        if (args->track[k]) return slot_new(f, d, type);
        d->kind = ID_UNTRACKED;
        return 1;
    }
    d->kind = ID_VALUE;
    d->mask = (d->flags & F_RELAXED) ? 0 : (uint8_t)(args->mask[k] & ((1u << comps_of_type(m, type)) - 1u));
    d->flags |= F_SEEN;
    return 1;
}

/** @brief Prepare a frame for one result id: a variable, a parameter, a pointer into one, a value, or a block's label.
 *
 * Any other instruction that yields a pointer fails: it could name a tracked variable. */
static int id_new(alpha_frame_t* f, size_t i, uint32_t wc, const alpha_args_t* args) {
    alpha_mod_t* m = f->m;
    const uint32_t op = op_at(m, i), rw = result_word(m, i, wc);
    if (!rw) return 1;
    alpha_id_t* d = id_of(m, m->w[i + rw]);
    d->kind = ID_NONE;
    d->mask = 0;
    d->flags &= (uint8_t)~F_SEEN;
    if (op == A_LABEL) {
        if (f->nblocks == ALPHA_BLOCKS_MAX) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
        d->slot = (uint16_t)f->nblocks;
        f->block[f->nblocks++] = (uint32_t)i;
        return 1;
    }
    if (op == A_FUNCTION_PARAMETER) return param_new(f, i, d, args);
    if (op == A_VARIABLE) return slot_new(f, d, m->w[i + 1]);
    if (op == A_ACCESS_CHAIN || op == A_IN_BOUNDS_ACCESS_CHAIN) return chain_new(f, i, wc, d);
    if (def_op(m, m->w[i + 1], A_TYPE_POINTER, 2)) return fail(m, OPENPETE_MOD_ALPHA_OPAQUE);
    d->kind = ID_VALUE;
    return 1;
}

/** @brief Set a frame up: its ids, its block states, and the entry block's variables, 0 but for tracked parameters.
 *
 * @return 1, or 0 when the trace failed. */
static int frame_build(alpha_frame_t* f, const alpha_args_t* args) {
    alpha_mod_t* m = f->m;
    size_t i = f->at + len_at(m, f->at);
    for (; op_at(m, i) != A_FUNCTION_END; i += len_at(m, i))
        if (!spend(m, 1) || !id_new(f, i, len_at(m, i), args)) return 0;
    if (!f->nblocks || f->nparams != args->n) return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
    const size_t rows = (size_t)f->nblocks + 2, row = (size_t)f->nvars + 1;
    if (rows * row > ALPHA_STATE_MAX) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
    f->in = (uint8_t*)calloc(rows, row);
    if (!f->in) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
    f->cur = f->in + (size_t)f->nblocks * row;
    f->out = f->cur + row;
    memset(f->out, 0xF, row);
    for (int k = 0; k < f->nparams; k++) {
        const alpha_id_t* d = id_of(m, f->param[k]);
        if (d->kind == ID_TRACKED) f->in[d->slot] = args->mask[k];
    }
    f->reached[0] = 1;
    f->ret = 0xF;
    return 1;
}

/* ------------------------------------------------------------------ */
/* values                                                              */

/** @brief Return the mask of an operand: 0 for anything but a value of this function already met. */
static uint8_t val(const alpha_frame_t* f, uint32_t id) {
    const alpha_id_t* d = id_of(f->m, id);
    return d->fn == f->fn && d->kind == ID_VALUE && (d->flags & F_SEEN) ? d->mask : 0;
}

/** @brief Give a result id a mask, keeping only bits it already had once met; a type the trace does not carry, or relaxed precision, gives 0. */
static void set_val(alpha_frame_t* f, uint32_t id, uint32_t mask) {
    alpha_id_t* d = id_of(f->m, id);
    const int comps = (d->flags & F_RELAXED) ? 0 : comps_of_type(f->m, type_of(f->m, id));
    mask &= (1u << comps) - 1u;
    if (d->flags & F_SEEN) mask &= d->mask;
    if (!(d->flags & F_SEEN) || d->mask != mask) f->changed = 1;
    d->mask = (uint8_t)mask;
    d->flags |= F_SEEN;
}

/** @brief Return the record of a tracked pointer of this function, or NULL. */
static const alpha_id_t* tracked(const alpha_frame_t* f, uint32_t id) {
    const alpha_id_t* d = id_of(f->m, id);
    return d->kind == ID_TRACKED && d->fn == f->fn ? d : NULL;
}

/** @brief Return the mask a load through a pointer yields. */
static uint32_t load_mask(const alpha_frame_t* f, uint32_t ptr, uint32_t type) {
    const alpha_id_t* p = tracked(f, ptr);
    if (!p || p->comp == COMP_ANY) return 0;
    const uint8_t v = f->cur[p->slot];
    if (p->comp == COMP_ALL) return comps_of_type(f->m, type) == f->comps[p->slot] ? v : 0;
    return comps_of_type(f->m, type) == 1 ? (v >> p->comp) & 1u : 0;
}

/** @brief Store a value through a pointer: the whole variable, one component, or any component, which leaves the variable nothing. */
static void store(alpha_frame_t* f, uint32_t ptr, uint32_t value) {
    const alpha_id_t* p = tracked(f, ptr);
    if (!p) return;
    uint8_t* v = &f->cur[p->slot];
    const uint8_t from = val(f, value);
    const int comps = comps_of_type(f->m, type_of(f->m, value));
    if (p->comp == COMP_ALL) *v = comps == f->comps[p->slot] ? from : 0;
    else if (p->comp == COMP_ANY) *v = 0;
    else *v = (uint8_t)((*v & ~(1u << p->comp)) | (comps == 1 ? (from & 1u) << p->comp : 0u));
}

/** @brief Return the mask of a constructed vector: its constituents' components in order. */
static uint32_t construct_mask(const alpha_frame_t* f, size_t i, uint32_t wc) {
    uint32_t mask = 0, at = 0;
    for (uint32_t k = 3; k < wc && at < 4; k++) {
        const uint32_t id = f->m->w[i + k];
        const int comps = comps_of_type(f->m, type_of(f->m, id));
        if (!comps) return 0;
        mask |= (uint32_t)val(f, id) << at;
        at += (uint32_t)comps;
    }
    return mask;
}

/** @brief Return the mask of a swizzle: each component of the two vectors laid end to end, none for an undefined one. */
static uint32_t shuffle_mask(const alpha_frame_t* f, size_t i, uint32_t wc) {
    const uint32_t* w = f->m->w;
    const uint32_t na = (uint32_t)comps_of_type(f->m, type_of(f->m, w[i + 3]));
    const uint32_t both = val(f, w[i + 3]) | ((uint32_t)val(f, w[i + 4]) << na);
    uint32_t mask = 0;
    for (uint32_t k = 5; na && k < wc && k < 9; k++)
        if (w[i + k] < 8) mask |= ((both >> w[i + k]) & 1u) << (k - 5);
    return mask;
}

/** @brief Return the mask of a value instruction that copies components; 0 for every other instruction. */
static uint32_t copy_mask(const alpha_frame_t* f, size_t i, uint32_t wc) {
    const uint32_t* w = f->m->w;
    switch (op_at(f->m, i)) {
    case A_LOAD: return wc >= 4 ? load_mask(f, w[i + 3], w[i + 1]) : 0;
    case A_COPY_OBJECT: return wc == 4 ? val(f, w[i + 3]) : 0;
    case A_SELECT: return wc == 6 ? val(f, w[i + 4]) & val(f, w[i + 5]) : 0;
    case A_COMPOSITE_CONSTRUCT: return construct_mask(f, i, wc);
    case A_VECTOR_SHUFFLE: return wc >= 6 ? shuffle_mask(f, i, wc) : 0;
    case A_COMPOSITE_EXTRACT: return wc == 5 && w[i + 4] < 4 ? (val(f, w[i + 3]) >> w[i + 4]) & 1u : 0;
    case A_COMPOSITE_INSERT:
        if (wc != 6 || w[i + 5] >= 4) return 0;
        return (val(f, w[i + 4]) & ~(1u << w[i + 5])) | ((val(f, w[i + 3]) & 1u) << w[i + 5]);
    default: return 0;
    }
}

/** @brief Take everything from the tracked variables an instruction outside the trace names: it may write through them. */
static void clobber(alpha_frame_t* f, size_t i, uint32_t wc) {
    for (uint32_t k = pointer_words(op_at(f->m, i), wc); k < wc; k++) {
        const alpha_id_t* p = tracked(f, f->m->w[i + k]);
        if (p) f->cur[p->slot] = 0;
    }
}

/* ------------------------------------------------------------------ */
/* calls                                                               */

static int trace_function(alpha_mod_t* m, uint32_t id, alpha_args_t* args, uint8_t* ret);

/** @brief Read a call's arguments: each one's mask, and whether the callee may track it.
 *
 * Only a pointer to a whole tracked variable is handed on. One to a part of
 * a variable leaves that variable nothing; two into the same variable fail,
 * since the callee would see two names of it.
 * @param any Receives whether an argument carries alpha.
 * @return 1, or 0 when the trace failed. */
static int call_args(alpha_frame_t* f, size_t i, uint32_t wc, alpha_args_t* a, int* any) {
    alpha_mod_t* m = f->m;
    memset(a, 0, sizeof *a);
    if (wc - 4 > ALPHA_PARAMS_MAX) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
    a->n = (int)wc - 4;
    *any = 0;
    for (int k = 0; k < a->n; k++) {
        const alpha_id_t* p = tracked(f, m->w[i + 4 + (uint32_t)k]);
        for (int j = 0; p && j < k; j++) {
            const alpha_id_t* q = tracked(f, m->w[i + 4 + (uint32_t)j]);
            if (q && q->slot == p->slot) return fail(m, OPENPETE_MOD_ALPHA_OPAQUE);
        }
        if (p && p->comp != COMP_ALL) f->cur[p->slot] = 0;
        a->track[k] = p && p->comp == COMP_ALL;
        a->mask[k] = a->track[k] ? f->cur[p->slot] : val(f, m->w[i + 4 + (uint32_t)k]);
        *any |= a->mask[k];
    }
    return 1;
}

/** @brief Walk a call: its result and the variables it was handed take what the callee leaves in them on every return.
 *
 * A call no alpha goes into is not entered; nothing can come out of it.
 * @return 1, or 0 when the trace failed. */
static int call(alpha_frame_t* f, size_t i, uint32_t wc) {
    alpha_mod_t* m = f->m;
    alpha_args_t a;
    int any = 0;
    uint8_t ret = 0;
    if (wc < 4) return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
    if (!call_args(f, i, wc, &a, &any)) return 0;
    if (any && !trace_function(m, m->w[i + 3], &a, &ret)) return 0;
    for (int k = 0; k < a.n; k++)
        if (a.track[k]) f->cur[tracked(f, m->w[i + 4 + (uint32_t)k])->slot] = any ? a.mask[k] : 0;
    set_val(f, m->w[i + 2], ret);
    return 1;
}

/* ------------------------------------------------------------------ */
/* the walk                                                            */

/** @brief Follow a jump: intersect the current variables into the target block's entry, and into each of its phis the value it takes from this block.
 *
 * @param from The jumping block's label id.
 * @param to The target's label id.
 * @return 1, or 0 when the trace failed. */
static int jump(alpha_frame_t* f, uint32_t from, uint32_t to) {
    alpha_mod_t* m = f->m;
    const alpha_id_t* d = id_of(m, to);
    if (!def_op(m, to, A_LABEL, 2) || d->fn != f->fn) return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
    if (!spend(m, 1u + (uint32_t)f->nvars / 16u)) return 0;
    uint8_t* in = f->in + (size_t)d->slot * ((size_t)f->nvars + 1);
    const int first = !f->reached[d->slot];
    f->changed |= first;
    f->reached[d->slot] = 1;
    for (int v = 0; v < f->nvars; v++) {
        const uint8_t met = first ? f->cur[v] : (uint8_t)(in[v] & f->cur[v]);
        f->changed |= met != in[v];
        in[v] = met;
    }
    for (size_t i = d->at + len_at(m, d->at);; i += len_at(m, i)) {
        const uint32_t op = op_at(m, i), wc = len_at(m, i);
        if (op == A_LINE || op == A_NO_LINE) continue;
        if (op != A_PHI) return 1;
        uint32_t mask = 0;
        for (uint32_t k = 3; k + 1 < wc; k += 2)
            if (m->w[i + k + 1] == from) mask = val(f, m->w[i + k]);
        if (wc < 3 || !spend(m, wc)) return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
        set_val(f, m->w[i + 2], mask);
    }
}

/** @brief Follow every case of a switch on an integer of at most 32 bits, whose case literals take one word each. */
static int jump_switch(alpha_frame_t* f, size_t i, uint32_t wc, uint32_t from) {
    alpha_mod_t* m = f->m;
    const size_t ty = wc >= 3 ? def_op(m, type_of(m, m->w[i + 1]), A_TYPE_INT, 4) : 0;
    if (!ty || m->w[ty + 2] > 32u || (wc & 1u) == 0) return fail(m, OPENPETE_MOD_ALPHA_OPAQUE);
    int ok = jump(f, from, m->w[i + 2]);
    for (uint32_t k = 4; ok && k < wc; k += 2) ok = jump(f, from, m->w[i + k]);
    return ok;
}

/** @brief Walk a block's last instruction: follow its jumps, or fold a return into the frame's exit.
 *
 * @param from The block's label id.
 * @return 1, or 0 when the trace failed. */
static int terminator(alpha_frame_t* f, size_t i, uint32_t wc, uint32_t from) {
    alpha_mod_t* m = f->m;
    const uint32_t* w = m->w;
    switch (op_at(m, i)) {
    case A_BRANCH: return wc >= 2 ? jump(f, from, w[i + 1]) : fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
    case A_BRANCH_CONDITIONAL:
        if (wc < 4) return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
        return jump(f, from, w[i + 2]) && jump(f, from, w[i + 3]);
    case A_SWITCH: return jump_switch(f, i, wc, from);
    case A_RETURN: case A_RETURN_VALUE:
        f->ret &= op_at(m, i) == A_RETURN_VALUE && wc >= 2 ? val(f, w[i + 1]) : 0;
        for (int v = 0; v < f->nvars; v++) f->out[v] &= f->cur[v];
        f->returns++;
        return 1;
    default: return fail(m, OPENPETE_MOD_ALPHA_OPAQUE);
    }
}

/** @brief Walk one block from its entry state to its last instruction.
 *
 * @return 1, or 0 when the trace failed. */
static int walk_block(alpha_frame_t* f, int b) {
    alpha_mod_t* m = f->m;
    if (!spend(m, 1u + (uint32_t)f->nvars / 16u)) return 0;
    memcpy(f->cur, f->in + (size_t)b * ((size_t)f->nvars + 1), (size_t)f->nvars);
    const uint32_t label = m->w[f->block[b] + 1];
    for (size_t i = f->block[b] + len_at(m, f->block[b]); op_at(m, i) != A_FUNCTION_END; i += len_at(m, i)) {
        const uint32_t op = op_at(m, i), wc = len_at(m, i);
        if (!spend(m, 1)) return 0;
        if (ends_block(op)) return terminator(f, i, wc, label);
        switch (op) {
        case A_VARIABLE: case A_ACCESS_CHAIN: case A_IN_BOUNDS_ACCESS_CHAIN: case A_PHI: case A_LINE:
        case A_NO_LINE: case A_LOOP_MERGE: case A_SELECTION_MERGE: continue;
        case A_STORE: if (wc >= 3) store(f, m->w[i + 1], m->w[i + 2]); continue;
        case A_FUNCTION_CALL: if (!call(f, i, wc)) return 0; continue;
        case A_LOAD: break;
        default: clobber(f, i, wc); break;
        }
        const uint32_t rw = result_word(m, i, wc);
        if (rw == 2) set_val(f, m->w[i + 2], copy_mask(f, i, wc));
    }
    return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
}

/** @brief Walk a frame's reached blocks until no mask changes.
 *
 * @return 1, or 0 when the trace failed. */
static int frame_run(alpha_frame_t* f) {
    do {
        f->changed = 0;
        for (int b = 0; b < f->nblocks; b++)
            if (f->reached[b] && !walk_block(f, b)) return 0;
    } while (f->changed);
    return 1;
}

/** @brief Walk a function with its arguments' masks.
 *
 * A function being walked already (recursion) fails. One that never returns
 * leaves nothing.
 * @param id The function.
 * @param args The arguments; a tracked pointer's mask is replaced by what every return leaves in it.
 * @param ret Receives the returned value's mask.
 * @return 1, or 0 when the trace failed. */
static int trace_function(alpha_mod_t* m, uint32_t id, alpha_args_t* args, uint8_t* ret) {
    const size_t at = def_op(m, id, A_FUNCTION, 5);
    if (!at) return fail(m, OPENPETE_MOD_ALPHA_MALFORMED);
    if (m->depth == ALPHA_DEPTH_MAX || (m->id[id].flags & F_ACTIVE)) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
    if (!spend(m, ALPHA_WORK_CALL)) return 0;
    alpha_frame_t* f = (alpha_frame_t*)calloc(1, sizeof *f);
    if (!f) return fail(m, OPENPETE_MOD_ALPHA_LIMIT);
    f->m = m;
    f->at = at;
    f->fn = m->id[id].fn;
    m->id[id].flags |= F_ACTIVE;
    m->depth++;
    const int ok = frame_build(f, args) && frame_run(f);
    *ret = ok && f->returns ? f->ret : 0;
    for (int k = 0; ok && k < f->nparams; k++) {
        const alpha_id_t* d = id_of(m, f->param[k]);
        args->mask[k] = d->kind == ID_TRACKED && f->returns ? f->out[d->slot] : 0;
    }
    m->depth--;
    m->id[id].flags &= (uint8_t)~F_ACTIVE;
    free(f->in);
    free(f);
    return ok;
}

/* ------------------------------------------------------------------ */
/* the answer                                                          */

/** @brief Return whether a function takes one vec4, by value or by pointer to Function storage, returns a vec4 and is called.
 *
 * @param by_pointer Receives whether the parameter is a pointer. */
static int is_material_fn(const alpha_mod_t* m, uint32_t id, int* by_pointer) {
    const size_t at = def_op(m, id, A_FUNCTION, 5);
    if (!at || comps_of_type(m, m->w[at + 1]) != 4 || !(m->id[id].flags & F_CALLED)) return 0;
    const size_t p = at + len_at(m, at);
    if (op_at(m, p) != A_FUNCTION_PARAMETER || len_at(m, p) < 3) return 0;
    const uint32_t pointee = function_pointee(m, m->w[p + 1]);
    *by_pointer = pointee != 0;
    return comps_of_type(m, pointee ? pointee : m->w[p + 1]) == 4;
}

/** @brief Run the trace on an indexed module: the reachable scan, then the walk from the function's one parameter. */
static void trace_module(alpha_mod_t* m, const char* fn_name) {
    uint32_t root = 0;
    int by_pointer = 0;
    if (!index_module(m, fn_name, &root)) return;
    if (!root || !is_material_fn(m, root, &by_pointer)) { fail(m, OPENPETE_MOD_ALPHA_NO_FN); return; }
    if (!scan_reachable(m, root)) return;
    alpha_args_t args;
    memset(&args, 0, sizeof args);
    args.n = 1;
    args.mask[0] = 1u << 3;
    args.track[0] = (uint8_t)by_pointer;
    uint8_t ret = 0;
    if (trace_function(m, root, &args, &ret) && !(ret & (1u << 3))) fail(m, OPENPETE_MOD_ALPHA_CHANGED);
}

int openpete_mod_spv_alpha_kept(const uint32_t* w, size_t n, const char* fn_name, int* why) {
    alpha_mod_t m;
    memset(&m, 0, sizeof m);
    m.w = w;
    m.n = n;
    m.work = ALPHA_WORK_MAX;
    if (!w || n < 6 || n > UINT32_MAX || w[0] != 0x07230203u || w[3] < 2) {
        fail(&m, OPENPETE_MOD_ALPHA_MALFORMED);
    } else if (w[3] > ALPHA_IDS_MAX || !(m.id = (alpha_id_t*)calloc(w[3], sizeof *m.id))) {
        fail(&m, OPENPETE_MOD_ALPHA_LIMIT);
    } else {
        m.bound = w[3];
        trace_module(&m, fn_name);
        free(m.id);
    }
    if (why) *why = m.why;
    return m.why == OPENPETE_MOD_ALPHA_KEPT;
}

const char* openpete_mod_spv_alpha_reason(int why) {
    static const char* const k_name[OPENPETE_MOD_ALPHA_REASONS] = {
        "kept", "changed", "drops", "writes", "no-function", "opaque", "limit", "malformed" };
    return why >= 0 && why < OPENPETE_MOD_ALPHA_REASONS ? k_name[why] : "?";
}
