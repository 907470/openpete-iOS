/* mod_spv_filter.c - whether a compiled function is arithmetic and nothing
 * else, and which of its loops end by themselves (see mod_spv_filter.h).
 *
 * The run is an abstract one: a value is a known 32-bit whole number or
 * boolean, or unknown. Known are constants, what is computed from known
 * values, and what a local scalar variable holds after a known value was
 * stored to it. Arithmetic of floats is unknown, since a graphics card may
 * round it otherwise. A branch on a known value goes one way. A branch on an
 * unknown value goes both ways, each on a copy of the variables, and where
 * the ways meet again a variable stays known only when both left the same
 * value in it.
 *
 * A way out of a loop (break, return, the condition) that is taken on an
 * unknown value ends the loop for some calls only. The run goes on with the
 * others, which are the ones with the most turns, and joins the variables of
 * those that left into the state behind the loop. A loop that known values
 * end has been shown to end.
 *
 * One that repeats a state, or that uses up the budget, has not. It is then
 * open, and the run begins anew: of an open loop one turn is run from a state
 * that is joined with the turn's end until it stays as it is, which holds for
 * any number of turns. Whoever marked the loops learns which are open, and
 * what a turn of theirs costs.
 *
 * An array, a vector or a struct has no value here, only whether what was
 * stored in it may tell of a whole number that the run knew: a guard that
 * reads it may then keep an index inside its array.
 *
 * GLSL has no recursion, so a function is active once at a time and its
 * variables and values have one place each. */

#include "mod_spv_filter.h"

#include "mod_spv_walk.h"

#include <stdlib.h>
#include <string.h>

enum {
    O_UNDEF = 1, O_NAME = 5, O_LINE = 8, O_EXT_INST = 12, O_ENTRY = 15, O_CAPABILITY = 17, O_TYPE_BOOL = 20, O_TYPE_INT = 21,
    O_TYPE_FLOAT = 22, O_TYPE_VECTOR = 23, O_TYPE_MATRIX = 24, O_TYPE_ARRAY = 28, O_TYPE_STRUCT = 30, O_TYPE_POINTER = 32,
    O_TRUE = 41, O_FALSE = 42, O_CONSTANT = 43, O_CONSTANT_COMPOSITE = 44, O_FUNCTION = 54, O_PARAMETER = 55, O_FUNCTION_END = 56, O_CALL = 57,
    O_VARIABLE = 59, O_LOAD = 61, O_STORE = 62, O_ACCESS = 65, O_VECTOR_EXTRACT = 77, O_VECTOR_INSERT = 78, O_CONSTRUCT = 80, O_EXTRACT = 81, O_COPY = 83, O_OR = 166, O_AND = 167, O_SELECT = 169,
    O_PHI = 245, O_LOOP_MERGE = 246, O_SELECTION_MERGE = 247, O_LABEL = 248, O_BRANCH = 249, O_BRANCH_COND = 250,
    O_SWITCH = 251, O_RETURN = 253, O_RETURN_VALUE = 254, O_UNREACHABLE = 255
};
enum { STORAGE_PRIVATE = 6, STORAGE_FUNCTION = 7, CAPABILITY_SHADER = 1, EXT_UMIN = 38 };

#define F_IDS_MAX   (1u << 22)  /* the SPIR-V limit on an id bound        */
#define F_SLOTS_MAX (1u << 16)  /* scalar variables of a module           */
#define F_CALLS_MAX 64          /* calls in one another                   */
#define F_NEST_MAX  300         /* branches and loops in one another      */
#define F_OPEN_MAX  1000        /* loops that are not shown to end        */

/* An unknown value's bits say whether it comes from floats and booleans of the
 * pixel alone, 1, or may tell of a whole number that the run lost, 0. */
typedef struct { uint32_t bits; uint8_t known; } value_t;

typedef struct {
    uint32_t at;        /* the defining instruction's word, 0 none             */
    uint32_t slot;      /* a scalar variable's or parameter's place, 0 none    */
    uint32_t name;      /* the word of its OpName, 0 none                      */
    uint32_t root;      /* the variable a pointer points into, 0 none          */
    uint32_t numbers;   /* a type's numbers, a pointer type's pointee's        */
    value_t  v;
    int      open;      /* a loop's header: its number + 1 once it is open, 0 before */
    uint8_t  ended;     /* a loop's header: this run saw it end                */
    uint8_t  tells;     /* a variable without a place: what was stored in it may tell of a whole number */
} id_t_;

/* One loop being run. */
typedef struct loop {
    struct loop* round;     /* the loop round it in the same function */
    uint32_t header, merge, cont;
    int      unsure;        /* branches on unknown values open round this place, since the turn began */
    int      split;         /* a way of this turn has ended in an unsure continue */
    int      broken;        /* the turn ended in a break */
    int      met;           /* ways that reached the continue target */
    value_t* state;         /* their variables, joined */
    int      left;          /* ways that broke out on an unknown value */
    value_t* out;           /* their variables, joined */
    int      early;         /* a way out was taken on an unknown value */
    int      guarded;       /* a way ended here on a value that may tell of a whole number */
    int      turns;
    value_t* head;          /* the variables at its header in this turn */
    int      mark;          /* the number its condition named, -1 before that */
} loop_t;

/* One branch whose ways are being run. */
typedef struct branch {
    struct branch* round;   /* the branch round it in the same function */
    loop_t*  loop;          /* the loop it stands in                    */
    uint32_t merge;
    value_t* after;         /* the variables of the ways that reached its merge label, joined */
    int      met;           /* those ways */
    int      splits;        /* m->splits inside it */
    int      unsure, told;  /* what a `break` out of a deeper branch adds to loop->unsure and m->splits until this one ends */
} branch_t;

/* One function being run. */
typedef struct frame {
    struct frame* caller;
    uint32_t lo, hi;        /* its variables' slots                  */
    loop_t*  loop;
    branch_t* branch;
    int      guarded;       /* as a loop's, for a way that returned  */
    int      returns;       /* ways that returned                    */
    value_t  ret;           /* what they returned, joined            */
    value_t* state;         /* their variables, joined               */
} frame_t;

typedef struct {
    const uint32_t* w;
    size_t    n;
    id_t_*    id;
    uint32_t  bound;
    value_t*  mem;          /* every scalar variable's value */
    uint32_t  slots;
    uint32_t  entry;        /* the entry point's function */
    uint32_t  work;
    int       calls, nest;
    int       splits;       /* open round this place in all calls: branches on values that may tell of a whole number */
    int       opened;       /* a loop was opened, the run has to begin anew */
    int       opens;        /* loops opened so far */
    frame_t*  frame;        /* the function being run */
    const openpete_mod_spv_filter_ask_t* ask;
    openpete_mod_spv_filter_t* out;
    openpete_mod_spv_filter_t  past;   /* the first index past its array; it counts once the run has ended,
                                        * since a loop that is not known to end passes every array */
    openpete_mod_spv_filter_past_t maybe;   /* the first one that a condition may keep away */
    int       bare;         /* the line of a function's end reached without a value, 0 for none */
} mod_t_;

enum { WAY_FAIL = -1, WAY_ENDED = 0, WAY_MET = 1 };

/** @brief Return the source line of the last OpLine at or before a word, 0 when none stands in the same function. */
static int line_at(const mod_t_* m, size_t at) {
    int line = 0;
    for (size_t i = 5, wc; i <= at && (wc = ins_len(m->w, m->n, i)) != 0; i += wc) {
        const uint32_t op = m->w[i] & 0xFFFFu;
        if (op == O_FUNCTION) line = 0;
        if (op == O_LINE && wc >= 4) line = (int)m->w[i + 2];
    }
    return line;
}

/** @brief Record a finding unless one stands there.
 *
 * @param out Where to.
 * @param at The word of the instruction.
 * @param id The id whose name to report, 0 for none.
 * @return WAY_FAIL. */
static int found_in(const mod_t_* m, openpete_mod_spv_filter_t* out, int why, size_t at, uint32_t id) {
    if (out->why) return WAY_FAIL;
    out->why = why;
    out->line = line_at(m, at);
    const uint32_t nm = id < m->bound ? m->id[id].name : 0;
    if (nm) {
        const size_t len = (size_t)(ins_len(m->w, m->n, nm) - 2) * 4;
        memcpy(out->name, &m->w[nm + 2], len < sizeof out->name ? len : sizeof out->name - 1);
    }
    return WAY_FAIL;
}

/** @brief Record what is found against the module, the first finding winning; the parameters are found_in's.
 *
 * @return WAY_FAIL. */
static int found(mod_t_* m, int why, size_t at, uint32_t id) { return found_in(m, m->out, why, at, id); }

/** @brief Record a finding about a loop, in the line of its condition: the first OpLine between its header and the branch that leaves it, else the last one before the header.
 *
 * @param header The loop's header label.
 * @return WAY_FAIL. */
static int found_loop(mod_t_* m, int why, uint32_t header) {
    const size_t at = m->id[header < m->bound ? header : 0].at;
    size_t line = at;
    uint32_t op = 0;
    for (size_t i = at, wc; op != O_LINE && op != O_BRANCH_COND && op != O_FUNCTION_END && (wc = ins_len(m->w, m->n, i)) != 0; i += wc) {
        op = m->w[i] & 0xFFFFu;
        if (op == O_LINE) line = i;
    }
    return found(m, why, line, 0);
}

/** @brief Return an id's record, the empty record of id 0 when it is out of bound. */
static id_t_* id_of(const mod_t_* m, uint32_t id) { return &m->id[id < m->bound ? id : 0]; }

/** @brief Return the word of an id's definition when it has the given opcode and at least a word count, else 0. */
static size_t def(const mod_t_* m, uint32_t id, uint32_t op, uint32_t words) {
    const size_t at = id_of(m, id)->at;
    return at && (m->w[at] & 0xFFFFu) == op && ins_len(m->w, m->n, at) >= words ? at : 0;
}

/* ------------------------------------------------------------------ */
/* the list                                                            */

/** @brief Return whether an extended instruction of GLSL.std.450 is a filter's: Round to Fma and Length to FindUMsb. */
static int ext_listed(uint32_t k) { return (k >= 1 && k <= 50) || (k >= 66 && k <= 75); }

/** @brief Return whether an opcode is a filter's, whatever its operands. */
static int op_listed(uint32_t op) {
    static const struct { uint16_t lo, hi; } k_ops[] = {
        { 1, 8 },       /* the value of a function that ends without one, source, names, strings, lines */
        { 11, 12 }, { 14, 17 }, { 19, 24 }, { 28, 28 }, { 30, 30 }, { 32, 33 },   /* types    */
        { 41, 44 }, { 46, 46 },                                       /* constants            */
        { 54, 57 }, { 59, 59 }, { 61, 62 }, { 65, 65 },               /* functions, memory    */
        { 77, 84 },     /* vectors, structs, matrices taken apart and put together            */
        { 109, 112 }, { 124, 124 },                                   /* conversions          */
        { 126, 152 }, { 154, 157 }, { 164, 191 }, { 194, 205 },       /* arithmetic           */
        { 245, 251 }, { 253, 255 }, { 317, 317 }                      /* control flow, lines  */
    };
    for (size_t i = 0; i < sizeof k_ops / sizeof *k_ops; i++)
        if (op >= k_ops[i].lo && op <= k_ops[i].hi) return 1;
    return 0;
}

/** @brief Return whether an instruction is a filter's: its opcode, and the operand that makes some of them foreign. */
static int listed(const mod_t_* m, size_t i, uint32_t wc) {
    const uint32_t* w = &m->w[i];
    const uint32_t op = w[0] & 0xFFFFu;
    if (!op_listed(op)) return 0;
    switch (op) {
    case O_CAPABILITY: return wc == 2 && w[1] == CAPABILITY_SHADER;
    case O_TYPE_INT: return wc == 4 && w[2] == 32;
    case O_TYPE_FLOAT: return wc == 3 && w[2] == 32;
    case O_TYPE_POINTER: return wc == 4 && (w[2] == STORAGE_FUNCTION || w[2] == STORAGE_PRIVATE);
    case O_VARIABLE: return wc >= 4 && (w[3] == STORAGE_FUNCTION || w[3] == STORAGE_PRIVATE);
    case O_EXT_INST: return wc >= 5 && ext_listed(w[4]);
    default: return 1;
    }
}

/* ------------------------------------------------------------------ */
/* the index                                                           */

/** @brief Return the word position of an instruction's result id, 0 when it has none. */
static uint32_t result_word(uint32_t op) {
    if ((op >= 19 && op <= 33) || op == 7 || op == 11 || op == O_LABEL) return 1;
    if (op == O_STORE || op == O_FUNCTION_END || (op >= O_LOOP_MERGE && op <= O_UNREACHABLE) || op == 317) return 0;
    return op >= 41 || op == O_EXT_INST || op == O_UNDEF ? 2 : 0;
}

/** @brief Return whether a type is a 32-bit or boolean scalar. */
static int is_scalar(const mod_t_* m, uint32_t type) {
    return def(m, type, O_TYPE_INT, 4) || def(m, type, O_TYPE_FLOAT, 3) || def(m, type, O_TYPE_BOOL, 2);
}

/** @brief Return the numbers in a value of the type an instruction defines, of its pointee for a pointer type; 0 for no type, UINT32_MAX when they pass 32 bits. */
static uint32_t type_numbers(const mod_t_* m, const uint32_t* w, uint32_t wc) {
    const uint32_t op = w[0] & 0xFFFFu;
    uint64_t n = 0;
    if (op == O_TYPE_BOOL || op == O_TYPE_INT || op == O_TYPE_FLOAT) n = 1;
    else if ((op == O_TYPE_VECTOR || op == O_TYPE_MATRIX) && wc >= 4) n = (uint64_t)id_of(m, w[2])->numbers * w[3];
    else if (op == O_TYPE_ARRAY && wc >= 4) n = (uint64_t)id_of(m, w[2])->numbers * id_of(m, w[3])->v.bits;
    else if (op == O_TYPE_POINTER && wc >= 4) n = id_of(m, w[3])->numbers;
    else if (op == O_TYPE_STRUCT)
        for (uint32_t k = 2; k < wc; k++) n += id_of(m, w[k])->numbers;
    return n > UINT32_MAX ? UINT32_MAX : (uint32_t)n;
}

/** @brief Give a type its size, a variable or parameter its place when it is a scalar, and a constant its value. */
static void index_value(mod_t_* m, size_t i, uint32_t wc, id_t_* d) {
    const uint32_t* w = &m->w[i];
    const uint32_t op = w[0] & 0xFFFFu;
    d->numbers = type_numbers(m, w, wc);
    if (op == O_TRUE || op == O_FALSE) d->v = (value_t){ op == O_TRUE, 1 };
    if (op == O_CONSTANT && wc == 4) d->v = (value_t){ w[3], 1 };
    if (op != O_VARIABLE && op != O_PARAMETER) return;
    d->root = w[2];
    const size_t ptr = def(m, w[1], O_TYPE_POINTER, 4);
    if (ptr && m->w[ptr + 2] == STORAGE_FUNCTION && is_scalar(m, m->w[ptr + 3])) d->slot = ++m->slots;
}

/** @brief Read every instruction once: the list, the ids, the names, the entry point.
 *
 * @return 0, or WAY_FAIL. */
static int index_module(mod_t_* m) {
    size_t i = 5;
    for (uint32_t wc; i < m->n; i += wc) {
        wc = ins_len(m->w, m->n, i);
        const uint32_t op = m->w[i] & 0xFFFFu, rw = result_word(op);
        if (!wc || wc <= rw) return found(m, OPENPETE_MOD_SPV_FILTER_MALFORMED, 0, 0);
        if (!listed(m, i, wc)) {
            m->out->number = (int32_t)op;
            return found(m, OPENPETE_MOD_SPV_FILTER_FOREIGN, i, 0);
        }
        if (op == O_NAME && wc >= 3 && m->w[i + 1] < m->bound) m->id[m->w[i + 1]].name = (uint32_t)i;
        if (op == O_ENTRY && wc >= 3) m->entry = m->w[i + 2];
        if (!rw) continue;
        const uint32_t id = m->w[i + rw];
        if (!id || id >= m->bound || m->id[id].at || m->slots >= F_SLOTS_MAX) return found(m, OPENPETE_MOD_SPV_FILTER_MALFORMED, 0, 0);
        m->id[id].at = (uint32_t)i;
        index_value(m, i, wc, &m->id[id]);
        if (op == O_VARIABLE && id_of(m, m->w[i + 1])->numbers > OPENPETE_MOD_SPV_FILTER_NUMBERS_MAX) return found(m, OPENPETE_MOD_SPV_FILTER_LARGE, 0, id);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* global variables and texels                                         */

/** @brief Return the global variable an instruction stores into, 0 for none.
 *
 * glslang gives a call and a built-in function a variable of their own to
 * write and stores that into the global one after it.
 */
static uint32_t writes_global(const mod_t_* m, size_t i, uint32_t wc) {
    const uint32_t root = (m->w[i] & 0xFFFFu) == O_STORE && wc >= 3 ? id_of(m, m->w[i + 1])->root : 0;
    const size_t at = root ? def(m, root, O_VARIABLE, 4) : 0;
    return at && m->w[at + 3] == STORAGE_PRIVATE ? root : 0;
}

/** @brief Return the id of the struct with a debug name, 0 for none. */
static uint32_t struct_named(const mod_t_* m, const char* name) {
    const size_t len = strlen(name) + 1;
    for (uint32_t id = 1; id < m->bound; id++) {
        const uint32_t nm = m->id[id].name;
        if (nm && def(m, id, O_TYPE_STRUCT, 3) && (size_t)(ins_len(m->w, m->n, nm) - 2) * 4 >= len &&
            memcmp(&m->w[nm + 2], name, len) == 0)
            return id;
    }
    return 0;
}

/** @brief Return whether an instruction builds a texel from its members. */
static int builds(const uint32_t* w, uint32_t op, uint32_t wc, uint32_t texel) {
    return texel && wc >= 3 && w[1] == texel && (op == O_CONSTRUCT || op == O_CONSTANT_COMPOSITE);
}

/** @brief Look through every function for a written global variable, a comparison of whole texels and a texel that is built.
 *
 * The entry point is the caller's own: it holds the first values of the
 * global variables.
 * @return 0, or WAY_FAIL. */
static int scan_functions(mod_t_* m, const char* texel) {
    const uint32_t st = struct_named(m, texel);
    const uint32_t last = st ? ins_len(m->w, m->n, m->id[st].at) - 3 : 0;
    uint32_t fn = 0;
    for (size_t i = 5, wc; (wc = ins_len(m->w, m->n, i)) != 0; i += wc) {
        const uint32_t* w = &m->w[i];
        const uint32_t op = w[0] & 0xFFFFu;
        if (op == O_FUNCTION) fn = w[2];
        if (op == O_ACCESS && wc >= 4) id_of(m, w[2])->root = id_of(m, w[3])->root;
        const uint32_t global = fn && fn != m->entry ? writes_global(m, i, (uint32_t)wc) : 0;
        if (global) return found(m, OPENPETE_MOD_SPV_FILTER_GLOBAL, i, global);
        if (builds(w, op, (uint32_t)wc, st)) return found(m, OPENPETE_MOD_SPV_FILTER_BUILT, i, 0);
        if (op != O_EXTRACT || wc != 5 || w[4] != last || !st) continue;
        const size_t whole = id_of(m, w[3])->at;
        if (whole && m->w[whole + 1] == st) return found(m, OPENPETE_MOD_SPV_FILTER_WHOLE, i, 0);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* known values                                                        */

/** @brief Return a known value. */
static value_t of_bits(uint32_t bits) { return (value_t){ bits, 1 }; }

/** @brief Work out a one-operand instruction on a known value; unknown for one it does not know. */
static value_t unary(uint32_t op, uint32_t a) {
    switch (op) {
    case O_COPY: case 124: return of_bits(a);
    case 126: return of_bits(0u - a);
    case 168: return of_bits(!a);
    case 200: return of_bits(~a);
    default: return (value_t){ 0, 0 };
    }
}

/** @brief Work out integer arithmetic on two known values; unknown for a division without a result and any other instruction. */
static value_t integers(uint32_t op, uint32_t a, uint32_t b) {
    const int32_t x = (int32_t)a, y = (int32_t)b;
    const int no = b == 0 || (y == -1 && x == INT32_MIN);
    if ((op == 134 || op == 137) && b == 0) return (value_t){ 0, 0 };
    if ((op == 135 || op == 138 || op == 139) && no) return (value_t){ 0, 0 };
    switch (op) {
    case 128: return of_bits(a + b);
    case 130: return of_bits(a - b);
    case 132: return of_bits(a * b);
    case 134: return of_bits(a / b);
    case 135: return of_bits((uint32_t)(x / y));
    case 137: return of_bits(a % b);
    case 138: return of_bits((uint32_t)(x % y));
    case 139: return of_bits((uint32_t)((x % y + (x % y && (x < 0) != (y < 0) ? y : 0))));
    case 194: return of_bits(b < 32 ? a >> b : 0);
    case 195: return of_bits((uint32_t)(x >> (b & 31u)));
    case 196: return of_bits(b < 32 ? a << b : 0);
    case 197: return of_bits(a | b);
    case 198: return of_bits(a ^ b);
    case 199: return of_bits(a & b);
    default: return (value_t){ 0, 0 };
    }
}

/** @brief Compare two known integers or booleans; unknown for any other instruction. */
static value_t compared(uint32_t op, uint32_t a, uint32_t b) {
    const int32_t x = (int32_t)a, y = (int32_t)b;
    switch (op) {
    case 164: case 170: return of_bits(a == b);
    case 165: case 171: return of_bits(a != b);
    case 172: return of_bits(a > b);
    case 173: return of_bits(x > y);
    case 174: return of_bits(a >= b);
    case 175: return of_bits(x >= y);
    case 176: return of_bits(a < b);
    case 177: return of_bits(x < y);
    case 178: return of_bits(a <= b);
    case 179: return of_bits(x <= y);
    default: return (value_t){ 0, 0 };
    }
}

/** @brief Return whether two values are known and the same. */
static int agree(value_t a, value_t b) { return a.known && b.known && a.bits == b.bits; }

/** @brief Return what is known of a value that is one of two. */
static value_t either(value_t a, value_t b) { return agree(a, b) ? a : (value_t){ !a.known && !b.known && a.bits && b.bits, 0 }; }

/** @brief Work out a logical `or` or `and`: one operand that decides it is enough.
 *
 * @param decides The operand's value that decides, 1 for `or`, 0 for `and`. */
static value_t logical(uint32_t decides, value_t a, value_t b) {
    if ((a.known && a.bits == decides) || (b.known && b.bits == decides)) return of_bits(decides);
    return a.known && b.known ? of_bits(!decides) : (value_t){ 0, 0 };
}

/** @brief Work out a choice between two values; on an unknown condition it is known when both are the same. */
static value_t chosen(value_t yes, value_t a, value_t b) {
    if (yes.known) return yes.bits ? a : b;
    return either(a, b);
}

/** @brief Work out an instruction of type, result and one to three operands from what is known. */
static value_t computed(const mod_t_* m, const uint32_t* w, uint32_t wc) {
    const uint32_t op = w[0] & 0xFFFFu;
    value_t v[3] = { { 0, 0 }, { 0, 0 }, { 0, 0 } };
    if (!is_scalar(m, w[1])) return v[0];
    for (uint32_t k = 3; k < wc && k < 6; k++) v[k - 3] = id_of(m, w[k])->v;
    if (op == O_OR || op == O_AND) return logical(op == O_OR, v[0], v[1]);
    if (op == O_SELECT) return chosen(v[0], v[1], v[2]);
    if (wc == 4 && v[0].known) return unary(op, v[0].bits);
    if (wc == 5 && v[0].known && v[1].known) return op >= 164 && op <= 179 ? compared(op, v[0].bits, v[1].bits) : integers(op, v[0].bits, v[1].bits);
    return (value_t){ 0, 0 };
}

/** @brief Return whether an operand comes from floats and booleans of the pixel, or is a constant. */
static int of_pixel(const mod_t_* m, uint32_t id) {
    const id_t_* d = id_of(m, id);
    const uint32_t op = d->at ? m->w[d->at] & 0xFFFFu : 0;
    return (op >= O_TRUE && op <= 46) || (!d->v.known && d->v.bits);
}

/** @brief Say what an instruction with an unknown result tells: a comparison of whole numbers, or an operand that was one, may guard an index.
 *
 * @param w The instruction, of a type, a result and operands. */
static value_t unknown(const mod_t_* m, const uint32_t* w, uint32_t wc) {
    const uint32_t op = w[0] & 0xFFFFu;
    uint32_t from = 3, to = wc, step = 1;
    if (op >= 170 && op <= 179) return (value_t){ 0, 0 };
    if (op == O_EXT_INST) from = 5;
    if (op == O_EXTRACT) to = 4;
    if (op == 79) to = 5;           /* a shuffle of two vectors, whose rest are places */
    if (op == O_PHI) step = 2;
    for (uint32_t k = from; k < to && k < wc; k += step)
        if (!of_pixel(m, w[k])) return (value_t){ 0, 0 };
    return (value_t){ 1, 0 };
}

/* ------------------------------------------------------------------ */
/* the run                                                             */

static int run_way(mod_t_* m, frame_t* f, uint32_t label, uint32_t stop);

/** @brief Open a loop: the run begins anew and takes it as one that nothing is known to end.
 *
 * Only a loop with a number can be opened, since it needs a counter.
 * @return WAY_FAIL. */
static int open_loop(mod_t_* m, const loop_t* l) {
    if (l->mark < 0 || ++m->opens > F_OPEN_MAX) return found_loop(m, OPENPETE_MOD_SPV_FILTER_LONG, l->header);
    m->id[l->header].open = l->mark + 1;
    m->opened = 1;
    return WAY_FAIL;
}

/** @brief Return whether of two loops being run the first is the likelier one to have spent the budget: one that this run has not seen end before one that it has, then the one with more turns. */
static int spends_more(const mod_t_* m, const loop_t* a, const loop_t* b) {
    const int a_ended = id_of(m, a->header)->ended, b_ended = id_of(m, b->header)->ended;
    return a_ended != b_ended ? b_ended : a->turns > b->turns;
}

/** @brief Act on a spent budget: the loop of all calls that spent it is opened when an unknown value can leave it, else it takes too many steps.
 *
 * @param at The place, for a budget spent outside of loops.
 * @return WAY_FAIL. */
static int spent(mod_t_* m, size_t at) {
    const loop_t* most = NULL;
    for (const frame_t* f = m->frame; f; f = f->caller)
        for (const loop_t* l = f->loop; l; l = l->round)
            if (!id_of(m, l->header)->open && (!most || spends_more(m, l, most))) most = l;
    if (!most) return found(m, OPENPETE_MOD_SPV_FILTER_LONG, at, 0);
    return most->early ? open_loop(m, most) : found_loop(m, OPENPETE_MOD_SPV_FILTER_LONG, most->header);
}

/** @brief Take work off the budget.
 *
 * @return 0, or WAY_FAIL when none is left. */
static int spend(mod_t_* m, uint32_t units, size_t at) {
    m->work += units;
    return m->work <= OPENPETE_MOD_SPV_FILTER_RUN_MAX ? 0 : spent(m, at);
}

/** @brief Copy a frame's variables into a buffer.
 *
 * @return The malloc'd buffer, or NULL when out of memory or budget. */
static value_t* snapshot(mod_t_* m, const frame_t* f, size_t at) {
    const uint32_t n = f->hi - f->lo;
    value_t* s = spend(m, 1 + n / 16, at) == 0 ? (value_t*)malloc(((size_t)n + 1) * sizeof *s) : NULL;
    if (s) memcpy(s, &m->mem[f->lo], (size_t)n * sizeof *s);
    else (void)found(m, OPENPETE_MOD_SPV_FILTER_MALFORMED, at, 0);
    return s;
}

/** @brief Join a frame's variables into a buffer that ways before this one filled: what differs is unknown. */
static void join(const mod_t_* m, const frame_t* f, value_t* s) {
    for (uint32_t k = 0; k < f->hi - f->lo; k++)
        s[k] = either(s[k], m->mem[f->lo + k]);
}

/** @brief Fold a way that has reached a meeting place into its state, the first one making it.
 *
 * @param met How many ways reached it; counted up.
 * @return 0, or WAY_FAIL. */
static int meet(mod_t_* m, const frame_t* f, value_t** state, int* met, size_t at) {
    (*met)++;
    if (*state) { join(m, f, *state); return spend(m, 1 + (f->hi - f->lo) / 16, at); }
    *state = snapshot(m, f, at);
    return *state ? 0 : WAY_FAIL;
}

/** @brief Go on with a meeting place's state as the frame's variables, and free it. */
static void resume(mod_t_* m, const frame_t* f, value_t** state) {
    if (*state) memcpy(&m->mem[f->lo], *state, (size_t)(f->hi - f->lo) * sizeof **state);
    free(*state);
    *state = NULL;
}

/** @brief Return the first word of a function's OpFunctionEnd, or 0. */
static size_t function_end(const mod_t_* m, size_t at) {
    for (size_t i = at, wc; (wc = ins_len(m->w, m->n, i)) != 0; i += wc)
        if ((m->w[i] & 0xFFFFu) == O_FUNCTION_END) return i;
    return 0;
}

/** @brief Note in the loops of a function, and in the function, that a way ends here on a condition that may tell of a whole number.
 *
 * @param returns Whether the way leaves the function, or else the innermost loop or its turn. */
static void guard(const mod_t_* m, frame_t* f, int returns) {
    if (!m->splits) return;
    f->guarded |= returns;
    for (loop_t* l = f->loop; l; l = returns ? l->round : NULL) l->guarded = 1;
}

/** @brief Return a way from the function: what it returns and leaves in the variables is joined with the ways before it.
 *
 * @param v The returned value.
 * @return WAY_ENDED, or WAY_FAIL. */
static int run_return(mod_t_* m, frame_t* f, value_t v, size_t at) {
    int unsure = 0;
    for (loop_t* l = f->loop; l; l = l->round) {
        unsure |= l->unsure || l->split;
        l->early |= unsure;
    }
    f->ret = f->returns ? either(f->ret, v) : v;
    guard(m, f, 1);
    return meet(m, f, &f->state, &f->returns, at) == 0 ? WAY_ENDED : WAY_FAIL;
}

/** @brief Find where a function's variables lie: its parameters and locals have the slots of one run of numbers.
 *
 * @return The word of its first label, or 0 for a function without a body. */
static size_t frame_open(mod_t_* m, frame_t* f, size_t at, size_t end) {
    size_t body = 0;
    memset(f, 0, sizeof *f);
    for (size_t i = at; i < end; i += ins_len(m->w, m->n, i)) {
        const uint32_t op = m->w[i] & 0xFFFFu;
        if (op == O_LABEL && !body) body = i;
        if (op != O_VARIABLE && op != O_PARAMETER) continue;
        const uint32_t slot = id_of(m, m->w[i + 2])->slot;
        id_of(m, m->w[i + 2])->tells = 0;
        if (!slot) continue;
        if (!f->hi) f->lo = slot;
        f->hi = slot + 1;
        m->mem[slot] = (value_t){ 0, 0 };
    }
    return body;
}

/** @brief Return the type that a pointer points to, 0 for no pointer. */
static uint32_t pointee(const mod_t_* m, uint32_t id) {
    const size_t at = id_of(m, id)->at;
    const size_t ptr = at ? def(m, m->w[at + 1], O_TYPE_POINTER, 4) : 0;
    return ptr ? m->w[ptr + 3] : 0;
}

/** @brief Return what a pointer's variable holds: a scalar's value, and of any other whether it may tell of a whole number. */
static value_t loaded(const mod_t_* m, uint32_t pointer) {
    const id_t_* p = id_of(m, pointer);
    return p->slot ? m->mem[p->slot] : (value_t){ !id_of(m, p->root)->tells, 0 };
}

/** @brief Store a value through a pointer.
 *
 * Of a variable that is no scalar the values are not kept, but whether they
 * all come from the pixel: a constant does not, since which place holds it may
 * be chosen by a whole number. */
static void stored(mod_t_* m, uint32_t pointer, value_t v) {
    const id_t_* p = id_of(m, pointer);
    if (p->slot) m->mem[p->slot] = v;
    else if (p->root) id_of(m, p->root)->tells |= v.known || !v.bits;
}

/** @brief Carry a call's arguments into the function's parameters, or back out of them.
 *
 * @param at The function's first word.
 * @param body The word of its first label.
 * @param w The OpFunctionCall.
 * @param wc Its word count.
 * @param back Whether the function has returned: what its parameters point to goes back. */
static void carry_arguments(mod_t_* m, size_t at, size_t body, const uint32_t* w, uint32_t wc, int back) {
    uint32_t k = 4;
    for (size_t i = at; i < body && k < wc; i += ins_len(m->w, m->n, i)) {
        if ((m->w[i] & 0xFFFFu) != O_PARAMETER) continue;
        const uint32_t arg = w[k++], par = m->w[i + 2];
        if (!pointee(m, par)) id_of(m, par)->v = back ? id_of(m, par)->v : id_of(m, arg)->v;
        else if (back) stored(m, arg, loaded(m, par));
        else stored(m, par, loaded(m, arg));
    }
}

/** @brief Run a function with its arguments.
 *
 * @param w The OpFunctionCall, or NULL to run the root with unknown arguments.
 * @param wc Its word count.
 * @param ret Receives the returned value.
 * @param site The word of the call.
 * @return 0, or WAY_FAIL. */
static int run_function(mod_t_* m, uint32_t fn, const uint32_t* w, uint32_t wc, value_t* ret, size_t site) {
    frame_t f;
    const size_t at = def(m, fn, O_FUNCTION, 5), end = at ? function_end(m, at) : 0;
    const size_t body = end ? frame_open(m, &f, at, end) : 0;
    if (!body || m->calls >= F_CALLS_MAX) return found(m, body ? OPENPETE_MOD_SPV_FILTER_NESTED : OPENPETE_MOD_SPV_FILTER_MALFORMED, site, 0);
    if (w) carry_arguments(m, at, body, w, wc, 0);
    f.caller = m->frame;
    m->frame = &f;
    m->calls++;
    const int way = run_way(m, &f, m->w[body + 1], 0);
    m->calls--;
    m->frame = f.caller;
    resume(m, &f, &f.state);
    if (way == WAY_FAIL) return WAY_FAIL;
    if (w) carry_arguments(m, at, body, w, wc, 1);
    *ret = f.ret;
    return 0;
}

/** @brief Return the size of an array, vector or matrix type, 0 for any other. */
static uint32_t type_size(const mod_t_* m, uint32_t type) {
    const size_t t = id_of(m, type)->at;
    const uint32_t op = t ? m->w[t] & 0xFFFFu : 0;
    if ((op != O_TYPE_ARRAY && op != O_TYPE_VECTOR && op != O_TYPE_MATRIX) || ins_len(m->w, m->n, t) < 4) return 0;
    return op == O_TYPE_ARRAY ? id_of(m, m->w[t + 3])->v.bits : m->w[t + 3];
}

/** @brief Return the type that an index picks out of another, 0 for none.
 *
 * @param index The index's id, whose value picks a struct's member. */
static uint32_t type_picked(const mod_t_* m, uint32_t type, uint32_t index) {
    const size_t st = def(m, type, O_TYPE_STRUCT, 2);
    if (!st) return type_size(m, type) ? m->w[id_of(m, type)->at + 2] : 0;
    const value_t v = id_of(m, index)->v;
    return v.known && v.bits < ins_len(m->w, m->n, st) - 2 ? m->w[st + 2 + v.bits] : 0;
}

/** @brief Return whether no condition that the run cannot follow keeps this place from the values it has: none that may tell of a whole number is open round it or has ended a turn, a loop or a function. */
static int certain(const mod_t_* m) {
    for (const frame_t* f = m->frame; f; f = f->caller) {
        if (f->guarded) return 0;
        for (const loop_t* l = f->loop; l; l = l->round)
            if (l->guarded) return 0;
    }
    return m->splits == 0;
}

/** @brief Follow the indices of an access chain and note the first known one past its array or vector in m->past, or in m->maybe when a condition may keep the place from it. */
static void run_access(mod_t_* m, size_t at, uint32_t wc) {
    const uint32_t* w = &m->w[at];
    uint32_t type = pointee(m, w[3]);
    for (uint32_t k = 4; k < wc && type; k++) {
        const value_t v = id_of(m, w[k])->v;
        const uint32_t size = type_size(m, type);
        if (size && v.known && v.bits >= size) {
            if (!certain(m)) {
                if (!m->maybe.line) m->maybe = (openpete_mod_spv_filter_past_t){ line_at(m, at), (int32_t)v.bits, (int)size };
                return;
            }
            m->past.number = (int32_t)v.bits;
            m->past.size = (int)size;
            (void)found_in(m, &m->past, OPENPETE_MOD_SPV_FILTER_INDEX, at, id_of(m, w[3])->root);
            return;
        }
        type = type_picked(m, type, w[k]);
    }
}

/** @brief Return whether a function's debug name begins with a text. */
static int fn_named(const mod_t_* m, uint32_t fn, const char* prefix) {
    const uint32_t nm = id_of(m, fn)->name;
    const size_t len = strlen(prefix);
    return nm && (size_t)(ins_len(m->w, m->n, nm) - 2) * 4 >= len && memcmp(&m->w[nm + 2], prefix, len) == 0;
}

/** @brief Take the call that marks a loop: the loop learns its number.
 *
 * @param arg The call's argument.
 * @return What the call gives: true, which leaves the loop's own condition as it is, and unknown for an open loop, which a counter can end. */
static value_t run_mark(mod_t_* m, uint32_t arg) {
    const id_t_* a = id_of(m, arg);
    const value_t k = a->slot ? m->mem[a->slot] : a->v;
    loop_t* l = m->frame->loop;
    if (!l || !k.known || k.bits >= (uint32_t)m->ask->loops) return (value_t){ 0, 0 };
    l->mark = (int)k.bits;
    return (value_t){ 1, !id_of(m, l->header)->open };
}

/** @brief Return the value an OpPhi takes from the block the way came from; unknown when ways met there. */
static value_t phi_value(const mod_t_* m, const uint32_t* w, uint32_t wc, uint32_t from) {
    for (uint32_t k = 3; from && k + 1 < wc; k += 2)
        if (w[k + 1] == from) return id_of(m, w[k])->v;
    return (value_t){ 0, 0 };
}

/** @brief Run one instruction that is no branch.
 *
 * @param from The block the way came from, 0 when ways met.
 * @return 0, or WAY_FAIL. */
static int run_plain(mod_t_* m, size_t i, uint32_t wc, uint32_t from) {
    const uint32_t* w = &m->w[i];
    const uint32_t op = w[0] & 0xFFFFu;
    if (op == O_ACCESS) {
        if (wc > 4 && !m->past.why) run_access(m, i, wc);
        return 0;
    }
    if (op == O_STORE) {
        if (wc > 2) stored(m, w[1], id_of(m, w[2])->v);
        return 0;
    }
    if (op == O_CALL && wc >= 4) {
        value_t v = { 0, 0 };
        if (wc == 5 && fn_named(m, w[3], m->ask->mark)) v = run_mark(m, w[4]);
        else if (run_function(m, w[3], w, wc, &v, i) != 0) return WAY_FAIL;
        id_of(m, w[2])->v = v;
        return 0;
    }
    if (op == O_VARIABLE || !result_word(op) || wc < 4) return 0;
    value_t v = { 0, 0 };
    if (op == O_LOAD) {
        v = loaded(m, w[3]);
    } else if (op == O_PHI) {
        v = phi_value(m, w, wc, from);
    } else if (op != O_EXT_INST && op != O_EXTRACT) {
        v = computed(m, w, wc);
    }
    if (op != O_LOAD && !v.known && !v.bits) v = unknown(m, w, wc);
    id_of(m, w[2])->v = v;
    return 0;
}

/** @brief Run the ways of a branch up to the place where they meet.
 *
 * @param target The labels; one that is @p merge goes there at once.
 * @param n Their count, 1 for a `switch` on a known value.
 * @return WAY_MET when a way got there, whose variables are then the frame's; WAY_ENDED; or WAY_FAIL. */
static int run_split(mod_t_* m, frame_t* f, value_t v, const uint32_t* target, uint32_t n, uint32_t merge, size_t at) {
    const int unsure = n > 1, told = unsure && !v.bits;
    value_t* before = snapshot(m, f, at);
    int rc = before ? 0 : WAY_FAIL;
    if (f->loop) f->loop->unsure += unsure;
    m->splits += told;
    branch_t b = { .round = f->branch, .loop = f->loop, .merge = merge, .splits = m->splits };
    f->branch = &b;
    for (uint32_t k = 0; rc == 0 && k < n; k++) {
        rc = spend(m, 1 + (f->hi - f->lo) / 16, at);
        if (rc) break;
        memcpy(&m->mem[f->lo], before, (size_t)(f->hi - f->lo) * sizeof *before);
        const int way = target[k] == merge ? WAY_MET : run_way(m, f, target[k], merge);
        rc = way == WAY_MET ? meet(m, f, &b.after, &b.met, at) : way;
    }
    f->branch = b.round;
    if (f->loop) f->loop->unsure -= unsure + b.unsure;
    m->splits -= told + b.told;
    free(before);
    resume(m, f, &b.after);
    return rc ? WAY_FAIL : b.met ? WAY_MET : WAY_ENDED;
}

/** @brief Compare the variables at a loop's header with those of the turn before, and take them over.
 *
 * @param open Whether the loop is open: then the states are joined.
 * @return 1 when they are the same, so that every further turn runs as the last one did. */
static int same_again(const mod_t_* m, const frame_t* f, value_t* head, int open) {
    int same = 1;
    for (uint32_t k = 0; k < f->hi - f->lo; k++) {
        value_t* now = &m->mem[f->lo + k];
        if (open) *now = either(head[k], *now);
        same &= head[k].known == now->known && head[k].bits == now->bits;
        head[k] = *now;
    }
    return same;
}

/** @brief Run one turn of a loop, from its header to its header.
 *
 * @return WAY_MET when a way comes to the header again, else as run_way. */
static int run_turn(mod_t_* m, frame_t* f, loop_t* l, size_t at) {
    l->met = l->split = 0;
    int way = run_way(m, f, l->header, l->cont);
    if (way == WAY_MET && meet(m, f, &l->state, &l->met, at) != 0) way = WAY_FAIL;
    if (way == WAY_FAIL || l->broken || !l->met) return way == WAY_FAIL ? WAY_FAIL : WAY_ENDED;
    resume(m, f, &l->state);
    l->split = 0;
    way = run_way(m, f, l->cont, l->header);
    return way == WAY_MET && l->broken ? WAY_ENDED : way;
}

/** @brief Go on from the end of a loop's turn: the loop repeats itself when its header is met in the same state as before.
 *
 * @param open Whether the loop is open.
 * @return WAY_MET for another turn, WAY_ENDED when an open loop repeats itself, WAY_FAIL when another one does. */
static int turn_end(mod_t_* m, const frame_t* f, loop_t* l, int open, size_t at) {
    l->turns++;
    if (spend(m, 1 + (f->hi - f->lo) / 16, at) != 0) return WAY_FAIL;
    if (!same_again(m, f, l->head, open)) return WAY_MET;
    if (open) return WAY_ENDED;
    return l->early ? open_loop(m, l) : found_loop(m, OPENPETE_MOD_SPV_FILTER_TURNS, l->header);
}

/** @brief Return the number + 1 of the innermost open loop round a place, in the functions that call this one too; 0 for none. */
static uint32_t open_round(const mod_t_* m, const frame_t* f) {
    for (; f; f = f->caller)
        for (const loop_t* l = f->loop; l; l = l->round)
            if (id_of(m, l->header)->open) return (uint32_t)id_of(m, l->header)->open;
    return 0;
}

/** @brief Run a loop until a known value leads out of it or no way is left in it; of an open one, until a turn changes nothing.
 *
 * @param at The word of its header's label.
 * @param merge The word of its OpLoopMerge.
 * @return WAY_MET when it goes on behind the loop, WAY_ENDED when the function returned, or WAY_FAIL. */
static int run_loop(mod_t_* m, frame_t* f, size_t at, size_t merge) {
    const int open = id_of(m, m->w[at + 1])->open;
    loop_t l;
    memset(&l, 0, sizeof l);
    l.round = f->loop;
    l.header = m->w[at + 1];
    l.merge = m->w[merge + 1];
    l.cont = m->w[merge + 2];
    l.mark = -1;
    l.head = snapshot(m, f, at);
    if (open) m->ask->round[open - 1] = open_round(m, f);
    f->loop = &l;
    int way = l.head ? WAY_MET : WAY_FAIL;
    while (way == WAY_MET) {
        const uint32_t before = m->work;
        way = run_turn(m, f, &l, at);
        if (open && m->ask->cost[open - 1] < m->work - before) m->ask->cost[open - 1] = m->work - before;
        if (way == WAY_MET) way = turn_end(m, f, &l, open, at);
    }
    if (way != WAY_FAIL && l.broken && meet(m, f, &l.out, &l.left, at) != 0) way = WAY_FAIL;
    if (way != WAY_FAIL) id_of(m, l.header)->ended = 1;
    f->loop = l.round;
    free(l.state);
    free(l.head);
    if (way == WAY_FAIL) free(l.out);
    else resume(m, f, &l.out);
    return way == WAY_FAIL ? WAY_FAIL : l.left ? WAY_MET : WAY_ENDED;
}

/** @brief Join the variables of the calls that leave the innermost loop on an unknown value into the state behind it.
 *
 * @return WAY_ENDED, or WAY_FAIL. */
static int leave_early(mod_t_* m, frame_t* f, size_t at) {
    f->loop->early = 1;
    return meet(m, f, &f->loop->out, &f->loop->left, at) == 0 ? WAY_ENDED : WAY_FAIL;
}

/** @brief End a way that leaves a `switch` from inside a deeper branch: it waits at the label where the ways of the `switch` meet.
 *
 * Whoever goes on inside the `switch` is there for some calls only.
 * @return WAY_ENDED, or WAY_FAIL. */
static int leave_branch(mod_t_* m, const frame_t* f, branch_t* b, size_t at) {
    if (!b->unsure && f->loop) f->loop->unsure += b->unsure = 1;
    if (!b->told && m->splits > b->splits) m->splits += b->told = 1;
    return meet(m, f, &b->after, &b->met, at) == 0 ? WAY_ENDED : WAY_FAIL;
}

/** @brief End a way that jumps out of a branch round the one it is in, or out of its turn of the innermost loop.
 *
 * @return WAY_ENDED for a break or continue, WAY_MET when the label is neither, or WAY_FAIL. */
static int run_jump(mod_t_* m, frame_t* f, uint32_t label, size_t at) {
    loop_t* l = f->loop;
    for (branch_t* b = f->branch; b && b->loop == l; b = b->round)
        if (b->merge == label) return leave_branch(m, f, b, at);
    if (!l || (label != l->merge && label != l->cont)) return WAY_MET;
    guard(m, f, 0);
    if (label == l->cont) {
        l->split |= l->unsure > 0;
        return meet(m, f, &l->state, &l->met, at) == 0 ? WAY_ENDED : WAY_FAIL;
    }
    if (l->unsure || l->split) return leave_early(m, f, at);
    l->broken = 1;
    return WAY_ENDED;
}

/** @brief Read the targets of an OpSwitch: the one a known value leads to, else each of them once.
 *
 * @param t Receives them; it has room for all.
 * @return Their count. */
static uint32_t switch_targets(const uint32_t* w, uint32_t wc, value_t v, uint32_t* t) {
    uint32_t n = 1;
    t[0] = w[2];
    for (uint32_t k = 3; k + 1 < wc; k += 2) {
        if (v.known && w[k] == v.bits) t[0] = w[k + 1];
        if (v.known) continue;
        uint32_t j = 0;
        while (j < n && t[j] != w[k + 1]) j++;
        t[j] = w[k + 1];
        n += j == n;
    }
    return n;
}

/** @brief Read the targets of a branch and choose among them.
 *
 * @param i The word of the OpBranch, OpBranchConditional or OpSwitch.
 * @param t Receives the malloc'd targets.
 * @return Their count; 1 when the way is known, 0 for a malformed or unallocated one. */
static uint32_t targets(const mod_t_* m, size_t i, uint32_t wc, uint32_t** t) {
    const uint32_t* w = &m->w[i];
    const uint32_t op = w[0] & 0xFFFFu;
    if (wc < (op == O_BRANCH ? 2u : op == O_SWITCH ? 3u : 4u)) return 0;
    *t = (uint32_t*)malloc((size_t)wc * sizeof **t);
    if (!*t) return 0;
    if (op == O_BRANCH) { (*t)[0] = w[1]; return 1; }
    const value_t v = id_of(m, w[1])->v;
    if (op == O_SWITCH) return switch_targets(w, wc, v, *t);
    (*t)[0] = v.known && !v.bits ? w[3] : w[2];
    (*t)[1] = w[3];
    return v.known ? 1 : 2;
}

/** @brief Run a loop's condition on an unknown value: some calls leave, the run goes on with the others.
 *
 * @param out Its second target, where glslang puts the way out.
 * @return WAY_MET, or WAY_FAIL when that is not the innermost loop's way out. */
static int run_condition(mod_t_* m, frame_t* f, value_t v, uint32_t out, size_t at) {
    if (!f->loop || out != f->loop->merge) return found(m, OPENPETE_MOD_SPV_FILTER_MALFORMED, at, 0);
    f->loop->guarded |= !v.bits;
    return leave_early(m, f, at) == WAY_FAIL ? WAY_FAIL : WAY_MET;
}

/* Where a way stands. */
typedef struct { uint32_t label, from, stop; } place_t;

/** @brief Run a block's last instruction.
 *
 * @param merge The label where the ways of a branch meet, 0 when the block names none.
 * @param p The way's place; receives the next block.
 * @return WAY_MET when the way goes on at p->label, WAY_ENDED, or WAY_FAIL. */
static int run_branch(mod_t_* m, frame_t* f, size_t i, uint32_t wc, uint32_t merge, place_t* p) {
    const uint32_t* w = &m->w[i];
    const uint32_t op = w[0] & 0xFFFFu;
    if (op == O_UNREACHABLE) return WAY_ENDED;
    if (op == O_RETURN) return run_return(m, f, (value_t){ 0, 0 }, i);
    if (op == O_RETURN_VALUE && wc >= 2 && !m->bare && def(m, w[1], O_UNDEF, 3)) m->bare = line_at(m, i);
    if (op == O_RETURN_VALUE && wc >= 2) return run_return(m, f, id_of(m, w[1])->v, i);
    uint32_t* t = NULL;
    const uint32_t n = targets(m, i, wc, &t);
    int way = n ? WAY_MET : found(m, OPENPETE_MOD_SPV_FILTER_MALFORMED, i, 0);
    p->from = p->label;
    const int ways = n > 1 || (n && op == O_SWITCH && merge);
    if (n == 1) p->label = t[0];
    if (ways && merge) {
        way = run_split(m, f, id_of(m, w[1])->v, t, n, merge, i);
        p->label = merge;
        p->from = 0;
    } else if (n > 1) {
        way = run_condition(m, f, id_of(m, w[1])->v, t[1], i);
        p->label = t[0];
    }
    free(t);
    return way;
}

/** @brief Run one block.
 *
 * @param entered Whether the loop this block heads is being run already.
 * @param p The way's place; receives the next block.
 * @return As run_branch. */
static int run_block(mod_t_* m, frame_t* f, int entered, place_t* p) {
    const size_t at = def(m, p->label, O_LABEL, 2);
    uint32_t merge = 0;
    if (!at) return found(m, OPENPETE_MOD_SPV_FILTER_MALFORMED, 0, 0);
    for (size_t i = at, wc; (wc = ins_len(m->w, m->n, i)) != 0; i += wc) {
        const uint32_t op = m->w[i] & 0xFFFFu;
        if (spend(m, 1, i) != 0) return WAY_FAIL;
        if (op == O_LOOP_MERGE && !entered && wc >= 3) {
            const int way = run_loop(m, f, at, i);
            p->label = m->w[i + 1];
            p->from = 0;
            return way;
        }
        if (op == O_SELECTION_MERGE && wc >= 2) merge = m->w[i + 1];
        else if (op == O_FUNCTION_END) break;
        else if (op >= O_BRANCH && op <= O_UNREACHABLE) return run_branch(m, f, i, (uint32_t)wc, merge, p);
        else if (op != O_LABEL && op != O_LINE && op != O_LOOP_MERGE && run_plain(m, i, (uint32_t)wc, p->from) != 0) return WAY_FAIL;
    }
    return found(m, OPENPETE_MOD_SPV_FILTER_MALFORMED, at, 0);
}

/** @brief Run from a block until a label is reached or the way ends.
 *
 * @param stop The label that ends the way, 0 for none.
 * @return WAY_MET at @p stop; WAY_ENDED after a return, a break or a continue; WAY_FAIL. */
static int run_way(mod_t_* m, frame_t* f, uint32_t label, uint32_t stop) {
    place_t p = { label, 0, stop };
    int way = m->nest < F_NEST_MAX ? WAY_MET : found(m, OPENPETE_MOD_SPV_FILTER_NESTED, id_of(m, label)->at, 0);
    m->nest++;
    /* The first block may be the header or the continue target of the loop
     * being run, which are ways on and not out of it. */
    for (int first = 1; way == WAY_MET && (first || p.label != p.stop); first = 0) {
        if (!first) way = run_jump(m, f, p.label, id_of(m, p.label)->at);
        if (way == WAY_MET) way = run_block(m, f, first && f->loop && f->loop->header == p.label, &p);
    }
    m->nest--;
    return way;
}

/** @brief Open a module.
 *
 * @param m Receives it; free m->id and m->mem.
 * @return 0, or WAY_FAIL. */
static int module_open(mod_t_* m, const uint32_t* w, size_t n, openpete_mod_spv_filter_t* out) {
    memset(out, 0, sizeof *out);
    memset(m, 0, sizeof *m);
    m->w = w;
    m->n = n;
    m->out = out;
    if (w && n >= 5 && w[0] == 0x07230203u && w[3] >= 1 && w[3] <= F_IDS_MAX) {
        m->bound = w[3];
        m->id = (id_t_*)calloc(m->bound, sizeof *m->id);
    }
    if (m->id) return index_module(m);
    out->why = OPENPETE_MOD_SPV_FILTER_MALFORMED;
    return WAY_FAIL;
}

/** @brief Run the entry point, again for each loop that is opened on the way.
 *
 * @return 0, or WAY_FAIL. */
static int run_module(mod_t_* m) {
    m->mem = (value_t*)calloc((size_t)m->slots + 2, sizeof *m->mem);
    if (!m->mem) return found(m, OPENPETE_MOD_SPV_FILTER_MALFORMED, 0, 0);
    int rc;
    do {
        value_t ret;
        m->opened = 0;
        m->work = 0;
        m->splits = 0;
        m->frame = NULL;
        for (int k = 0; k < m->ask->loops; k++) m->ask->cost[k] = m->ask->round[k] = 0;
        memset(&m->past, 0, sizeof m->past);
        memset(&m->maybe, 0, sizeof m->maybe);
        m->bare = 0;
        memset(m->out, 0, sizeof *m->out);
        for (uint32_t id = 0; id < m->bound; id++) m->id[id].ended = m->id[id].tells = 0;
        rc = run_function(m, m->entry, NULL, 0, &ret, 0);
    } while (rc != 0 && m->opened);
    if (rc == 0) {
        *m->out = m->past;
        m->out->maybe = m->maybe;
        m->out->bare = m->bare;
    }
    return rc;
}

int openpete_mod_spv_filter_ok(const uint32_t* w, size_t n, const openpete_mod_spv_filter_ask_t* ask, openpete_mod_spv_filter_t* out) {
    mod_t_ m;
    int rc = module_open(&m, w, n, out);
    m.ask = ask;
    if (rc == 0) rc = scan_functions(&m, ask->texel);
    if (rc == 0) rc = run_module(&m);
    free(m.mem);
    free(m.id);
    return out->why == OPENPETE_MOD_SPV_FILTER_OK && rc == 0;
}

/* ------------------------------------------------------------------ */
/* the bounds                                                          */

/** @brief Return whether an id is a constant below a size. */
static int is_below(const mod_t_* m, uint32_t id, uint32_t size) {
    const size_t c = def(m, id, O_CONSTANT, 4);
    return c && m->w[c + 3] < size;
}

/** @brief Return whether an index cannot be past a size: a constant below it, an unsigned minimum with one, or one out of a vector of them, which is how a swizzle's index is looked up. */
static int is_bounded(const mod_t_* m, uint32_t index, uint32_t size) {
    const size_t min = def(m, index, O_EXT_INST, 7), pick = def(m, index, O_VECTOR_EXTRACT, 5);
    if (min && m->w[min + 4] == EXT_UMIN) return is_below(m, m->w[min + 5], size) || is_below(m, m->w[min + 6], size);
    const size_t of = pick ? def(m, m->w[pick + 3], O_CONSTANT_COMPOSITE, 4) : 0;
    if (!of) return is_below(m, index, size);
    for (uint32_t k = 3; k < ins_len(m->w, m->n, of); k++)
        if (!is_below(m, m->w[of + k], size)) return 0;
    return 1;
}

/** @brief Return whether every index of an instruction is bounded. */
static int bounded_at(const mod_t_* m, const uint32_t* w, uint32_t wc) {
    const uint32_t op = w[0] & 0xFFFFu;
    if ((op == O_VECTOR_EXTRACT && wc == 5) || (op == O_VECTOR_INSERT && wc == 6)) {
        const size_t v = id_of(m, w[3])->at;
        return v && is_bounded(m, w[wc - 1], type_size(m, m->w[v + 1]));
    }
    if (op != O_ACCESS || wc < 4) return 1;
    uint32_t type = pointee(m, w[3]);
    for (uint32_t k = 4; k < wc; k++) {
        const uint32_t size = type_size(m, type);
        if (size && !is_bounded(m, w[k], size)) return 0;
        type = type_picked(m, type, w[k]);
        if (!type) return 0;
    }
    return 1;
}

int openpete_mod_spv_filter_bounded(const uint32_t* w, size_t n, openpete_mod_spv_filter_t* out) {
    mod_t_ m;
    int rc = module_open(&m, w, n, out);
    for (size_t i = 5, wc; rc == 0 && (wc = ins_len(w, n, i)) != 0; i += wc)
        if (!bounded_at(&m, &w[i], (uint32_t)wc)) rc = found(&m, OPENPETE_MOD_SPV_FILTER_INDEX, i, 0);
    free(m.id);
    return rc == 0;
}

void openpete_mod_spv_filter_calls(const uint32_t* w, size_t n, uint8_t* called, size_t lines) {
    uint32_t line = 0;
    for (size_t i = 5, wc; (wc = ins_len(w, n, i)) != 0; i += wc) {
        const uint32_t op = w[i] & 0xFFFFu;
        if (op == O_LINE && wc >= 4) line = w[i + 2];
        if (op == O_CALL && line < lines) called[line] = 1;
    }
}
