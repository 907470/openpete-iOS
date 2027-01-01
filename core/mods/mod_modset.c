/* core/mods/mod_modset.c - the save modset tags: the order-free set form
 * that cards carry and the ordered form that savestates carry, the order
 * hash, and the savestate judgement of a stored tag against the running
 * modset (contract in openpete_mods.h). Pure code: no loader state. */
#include "openpete_mods.h"

#include "openpete_fnv1a64.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* "#" and 16 hex digits: the order hash that ends an ordered tag. */
#define MS_HASH_CHARS 17

/* Appender over a caller buffer: writes what fits, counts everything. */
typedef struct {
    char*  out;
    size_t cap;
    size_t len;
} ms_buf_t;

/** @brief Append a string, counting every byte whether or not it fits. */
static void ms_puts(ms_buf_t* b, const char* s) {
    for (; s && *s; s++) {
        if (b->out && b->len + 1 < b->cap) b->out[b->len] = *s;
        b->len++;
    }
}

/** @brief NUL-terminate the buffer at the written length or its last byte, and return the full length. */
static size_t ms_finish(ms_buf_t* b) {
    if (b->out && b->cap) b->out[b->len < b->cap ? b->len : b->cap - 1] = '\0';
    return b->len;
}

/** @brief Return the indices of @p n members in the order a tag lists them, sorted by id, for free(); NULL when memory runs out. */
static int* ms_sorted(const openpete_modset_member_t* m, int n) {
    int* ix = (int*)malloc(((size_t)n + 1) * sizeof *ix);
    for (int i = 0; ix && i < n; i++) {
        int j = i - 1;
        while (j >= 0 && strcmp(m[ix[j]].id, m[i].id) > 0) {
            ix[j + 1] = ix[j];
            j--;
        }
        ix[j + 1] = i;
    }
    return ix;
}

/** @brief Append the set form of @p n members, ids sorted. */
static void ms_set(ms_buf_t* b, const openpete_modset_member_t* m, int n) {
    if (n <= 0) return;
    int* ix = ms_sorted(m, n);
    if (!ix) {
        ms_puts(b, "(modset tag allocation failed)");
        return;
    }
    for (int i = 0; i < n; i++) {
        if (i) ms_puts(b, "+");
        ms_puts(b, m[ix[i]].id);
        ms_puts(b, "@");
        ms_puts(b, m[ix[i]].version);
    }
    free(ix);
}

size_t openpete_modset_format_set(char* out, size_t cap,
                                  const openpete_modset_member_t* m, int n) {
    ms_buf_t b = {out, cap, 0};
    ms_set(&b, m, n);
    return ms_finish(&b);
}

size_t openpete_modset_format_order(char* out, size_t cap,
                                    const openpete_modset_member_t* m, int n,
                                    uint64_t order_hash) {
    ms_buf_t b = {out, cap, 0};
    char hash[MS_HASH_CHARS + 1];
    if (n <= 0) return ms_finish(&b);
    snprintf(hash, sizeof hash, "#%016" PRIx64, order_hash);
    ms_puts(&b, OPENPETE_MODSET_ORDER_PREFIX);
    ms_set(&b, m, n);
    ms_puts(&b, hash);
    return ms_finish(&b);
}

uint64_t openpete_modset_order_hash(const openpete_modset_event_t* ev,
                                    int n) {
    uint64_t h = openpete_fnv1a64_init();
    for (int i = 0; i < n; i++) {
        /* Each field at a fixed width, the id length first: the byte
         * stream names one event sequence only. */
        const uint32_t idn = (uint32_t)strlen(ev[i].id);
        const uint32_t w[4] = {(uint32_t)ev[i].kind, idn, ev[i].addr,
                               ev[i].overlay};
        for (int k = 0; k < 4; k++) {
            const uint8_t le[4] = {(uint8_t)w[k], (uint8_t)(w[k] >> 8),
                                   (uint8_t)(w[k] >> 16),
                                   (uint8_t)(w[k] >> 24)};
            h = openpete_fnv1a64_update(h, le, 4);
        }
        h = openpete_fnv1a64_update(h, ev[i].id, idn);
    }
    return h;
}

void openpete_modset_format_files(char out[OPENPETE_MODSET_FILES_CAP], const openpete_modset_member_t* m, int n) {
    uint64_t h = openpete_fnv1a64_init();
    int any = 0;
    for (int i = 0; i < n; i++) {
        if (!m[i].files || !m[i].files[0]) continue;
        /* The NULs keep an id and a digest apart from their neighbours. */
        h = openpete_fnv1a64_update(h, m[i].id, strlen(m[i].id) + 1);
        h = openpete_fnv1a64_update(h, m[i].files, strlen(m[i].files) + 1);
        any = 1;
    }
    out[0] = '\0';
    if (any) snprintf(out, OPENPETE_MODSET_FILES_CAP, "~%016" PRIx64, h);
}

/** @brief Return the length of an ordered tag without the ending for made files. */
static size_t ms_order_len(const char* tag) {
    const size_t n = strlen(tag), end = OPENPETE_MODSET_FILES_CAP - 1;
    return n > end && tag[n - end] == '~' ? n - end : n;
}

openpete_modset_verdict_t openpete_modset_compare(const char* saved,
                                                  const char* now_order,
                                                  const char* now_set) {
    const size_t pl = strlen(OPENPETE_MODSET_ORDER_PREFIX);
    saved     = saved ? saved : "";
    now_order = now_order ? now_order : "";
    now_set   = now_set ? now_set : "";
    if (strncmp(saved, OPENPETE_MODSET_ORDER_PREFIX, pl) != 0)
        return strcmp(saved, now_set) == 0 ? OPENPETE_MODSET_SET_MATCH
                                           : OPENPETE_MODSET_SET_DIFFERS;
    if (strcmp(saved, now_order) == 0) return OPENPETE_MODSET_MATCH;
    /* The set part sits between the prefix and the fixed-width hash. */
    const size_t n = ms_order_len(saved);
    if (n <= pl + MS_HASH_CHARS || saved[n - MS_HASH_CHARS] != '#')
        return OPENPETE_MODSET_SET_DIFFERS;
    const size_t set_n = n - pl - MS_HASH_CHARS;
    if (strlen(now_set) != set_n || strncmp(saved + pl, now_set, set_n) != 0)
        return OPENPETE_MODSET_SET_DIFFERS;
    return ms_order_len(now_order) == n && strncmp(saved, now_order, n) == 0
               ? OPENPETE_MODSET_FILES_DIFFER
               : OPENPETE_MODSET_ORDER_DIFFERS;
}

/** @brief Return what stands behind a member that a set part lists at a place, or NULL when another text stands there.
 * @param at The place.
 * @param end The set part's end.
 * @param m The member. */
static const char* ms_behind(const char* at, const char* end, const openpete_modset_member_t* m) {
    const size_t i = strlen(m->id), v = strlen(m->version);
    if ((size_t)(end - at) < i + 1 + v || memcmp(at, m->id, i) != 0 || at[i] != '@' ||
        memcmp(at + i + 1, m->version, v) != 0)
        return NULL;
    at += i + 1 + v;
    return at == end ? at : *at == '+' ? at + 1 : NULL;
}

/** @brief Mark the running members a stored tag of either form may not be compared without: each that it names, and each that counts for more than its level data.
 *
 * An id and a version may hold `+` and `@`, so the tag is not searched: it is
 * walked along the members, which it lists in the same order.
 * @param saved The tag.
 * @param m The members.
 * @param n Their count.
 * @param may_lack 0 keeps every member.
 * @param keep Receives 1 or 0 per member.
 * @return 0, or -1 when memory runs out. */
static int ms_mark_named(const char* saved, const openpete_modset_member_t* m, int n, int may_lack,
                         int* keep) {
    const size_t pl = strlen(OPENPETE_MODSET_ORDER_PREFIX);
    const char *at = saved, *end = saved + strlen(saved);
    if (strncmp(saved, OPENPETE_MODSET_ORDER_PREFIX, pl) == 0) {
        at += pl;
        end = saved + ms_order_len(saved);
        if (end - at >= MS_HASH_CHARS) end -= MS_HASH_CHARS;
    }
    int* ix = ms_sorted(m, n);
    if (!ix) return -1;
    for (int i = 0; i < n; i++) {
        const char* const next = ms_behind(at, end, &m[ix[i]]);
        keep[ix[i]] = next || !may_lack || !m[ix[i]].level_data_only;
        if (next) at = next;
    }
    free(ix);
    return 0;
}

/** @brief Compare a stored tag with both tags of a member list. */
static openpete_modset_verdict_t ms_compare_members(const char* saved, const openpete_modset_member_t* km, int kn,
                                                    uint64_t order_hash) {
    const size_t set_len = openpete_modset_format_set(NULL, 0, km, kn);
    const size_t ord_len = openpete_modset_format_order(NULL, 0, km, kn, order_hash);
    char* set = (char*)malloc(set_len + 1);
    char* order = (char*)malloc(ord_len + OPENPETE_MODSET_FILES_CAP);
    openpete_modset_verdict_t v = OPENPETE_MODSET_SET_DIFFERS;
    if (set && order) {
        openpete_modset_format_set(set, set_len + 1, km, kn);
        openpete_modset_format_order(order, ord_len + 1, km, kn, order_hash);
        char end[OPENPETE_MODSET_FILES_CAP];
        openpete_modset_format_files(end, km, kn);
        memcpy(order + ord_len, end, strlen(end) + 1);
        v = openpete_modset_compare(saved, order, set);
    }
    free(set);
    free(order);
    return v;
}

openpete_modset_verdict_t openpete_modset_judge(const char* saved, const openpete_modset_member_t* m, int n,
                                                const openpete_modset_event_t* ev, int ne, int may_lack,
                                                char* left_out, size_t cap) {
    ms_buf_t names = {left_out, cap, 0};
    openpete_modset_member_t* km = (openpete_modset_member_t*)calloc((size_t)n + 1, sizeof *km);
    openpete_modset_event_t* ke = (openpete_modset_event_t*)calloc((size_t)ne + 1, sizeof *ke);
    openpete_modset_verdict_t v = OPENPETE_MODSET_SET_DIFFERS;
    int* keep = (int*)calloc((size_t)n + 1, sizeof *keep);
    int kn = 0, kne = 0;
    saved = saved ? saved : "";
    if (km && ke && keep && ms_mark_named(saved, m, n, may_lack, keep) == 0) {
        for (int i = 0; i < n; i++) {
            if (keep[i]) {
                km[kn++] = m[i];
                continue;
            }
            if (names.len) ms_puts(&names, ", ");
            ms_puts(&names, m[i].id);
        }
        for (int i = 0; i < ne; i++) {
            int k = 0;
            while (k < kn && strcmp(km[k].id, ev[i].id) != 0) k++;
            if (k < kn) ke[kne++] = ev[i];
        }
        v = ms_compare_members(saved, km, kn, openpete_modset_order_hash(ke, kne));
    }
    ms_finish(&names);
    free(keep);
    free(km);
    free(ke);
    return v;
}
