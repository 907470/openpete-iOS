// tests/unit/mod_modset_test.c - the modset tags (core/mods/mod_modset.c):
// the set form byte-identical to the order-free legacy tag, the ordered
// form and its order hash (entry order, deferred entry, hot reload, late
// links, id boundaries), measuring and truncation, and the savestate
// verdict matrix of a stored tag against the running modset, with the mods
// a tag may lack.

#include "openpete_mods.h"

#include <stdio.h>
#include <string.h>

static int s_fail;

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        s_fail++; \
    } \
} while (0)

static char s_set[256], s_ord[256];

#define EV(k, id) {OPENPETE_MODSET_EV_##k, id, 0, 0}
#define MEM(i, v) {.id = (i), .version = (v)}
#define LEVELS(i, v) {.id = (i), .version = (v), .level_data_only = 1}

/** @brief Format both tags of @p n members, the ordered one over the hash of @p ne events. */
static void tags(const openpete_modset_member_t* m, int n,
                 const openpete_modset_event_t* ev, int ne) {
    openpete_modset_format_set(s_set, sizeof s_set, m, n);
    openpete_modset_format_order(s_ord, sizeof s_ord, m, n,
                                 openpete_modset_order_hash(ev, ne));
}

/** @brief Format the ordered tag of members a@1 and b@2 over @p ev into @p out. */
static void ab_tag(char* out, size_t cap, const openpete_modset_event_t* ev,
                   int ne) {
    const openpete_modset_member_t m[] = {MEM("a", "1"), MEM("b", "2")};
    openpete_modset_format_order(out, cap, m, 2,
                                 openpete_modset_order_hash(ev, ne));
}

/** @brief Vanilla is the empty string in both forms and matches only vanilla. */
static void test_vanilla(void) {
    tags(NULL, 0, NULL, 0);
    CHECK(strcmp(s_set, "") == 0);
    CHECK(strcmp(s_ord, "") == 0);
    CHECK(openpete_modset_compare("", "", "") == OPENPETE_MODSET_SET_MATCH);
    CHECK(openpete_modset_compare(NULL, NULL, NULL) == OPENPETE_MODSET_SET_MATCH);
    CHECK(openpete_modset_compare("", "v2:a@1#0000000000000001", "a@1") ==
          OPENPETE_MODSET_SET_DIFFERS);
    CHECK(openpete_modset_compare("v2:a@1#0000000000000001", "", "") ==
          OPENPETE_MODSET_SET_DIFFERS);
}

/** @brief The set form sorts by id ("a" before "a-b"), as the legacy tag did, and the ordered form wraps it with the prefix and the hash. */
static void test_forms(void) {
    const openpete_modset_member_t m[] = {
        MEM("b", "2.0"), MEM("a-b", "1"), MEM("a", "1.0")};
    tags(m, 3, NULL, 0);
    CHECK(strcmp(s_set, "a@1.0+a-b@1+b@2.0") == 0);
    /* FNV-1a 64 offset basis: the hash of no events. */
    CHECK(strcmp(s_ord, "v2:a@1.0+a-b@1+b@2.0#cbf29ce484222325") == 0);
}

/** @brief The same set entered in another order, or with a deferred entry, a hot reload or a late link, gives the same set tag and another ordered tag. */
static void test_order(void) {
    const openpete_modset_event_t ab[] = {EV(ENTRY, "a"), EV(ENTRY, "b")};
    const openpete_modset_event_t ba[] = {EV(ENTRY, "b"), EV(ENTRY, "a")};
    /* b deferred: a at boot, b entered later, after a's late link. */
    const openpete_modset_event_t late[] = {
        EV(ENTRY, "a"), {OPENPETE_MODSET_EV_LINK, "a", 0x80012340u, 0},
        EV(ENTRY, "b")};
    const openpete_modset_event_t late2[] = {
        EV(ENTRY, "a"), {OPENPETE_MODSET_EV_LINK, "a", 0x80012344u, 0},
        EV(ENTRY, "b")};
    const openpete_modset_event_t late3[] = {
        EV(ENTRY, "a"), {OPENPETE_MODSET_EV_LINK, "a", 0x80012340u, 3},
        EV(ENTRY, "b")};
    /* a hot-reloaded after b's boot entry. */
    const openpete_modset_event_t reload[] = {
        EV(ENTRY, "a"), EV(ENTRY, "b"), EV(STRIP, "a"), EV(ENTRY, "a")};
    /* Id boundaries: "ab"+"c" and "a"+"bc" differ. */
    const openpete_modset_event_t idb1[] = {EV(ENTRY, "ab"), EV(ENTRY, "c")};
    const openpete_modset_event_t idb2[] = {EV(ENTRY, "a"), EV(ENTRY, "bc")};
    const openpete_modset_event_t* all[] = {ab, ba, late, late2, late3, reload};
    const int alln[] = {2, 2, 3, 3, 3, 4};
    char t[6][256];
    for (int i = 0; i < 6; i++) ab_tag(t[i], sizeof t[i], all[i], alln[i]);
    for (int i = 0; i < 6; i++)
        for (int k = i + 1; k < 6; k++) CHECK(strcmp(t[i], t[k]) != 0);
    for (int i = 0; i < 6; i++) {
        CHECK(strncmp(t[i], "v2:a@1+b@2#", 11) == 0);
        CHECK(strlen(t[i]) == 11 + 16);
    }
    /* Deterministic: the same events give the same tag. */
    char again[256];
    ab_tag(again, sizeof again, late, 3);
    CHECK(strcmp(again, t[2]) == 0);
    CHECK(openpete_modset_order_hash(idb1, 2) !=
          openpete_modset_order_hash(idb2, 2));
    /* Every pair is the same set in another order. */
    CHECK(openpete_modset_compare(t[1], t[0], "a@1+b@2") ==
          OPENPETE_MODSET_ORDER_DIFFERS);
    CHECK(openpete_modset_compare(t[5], t[2], "a@1+b@2") ==
          OPENPETE_MODSET_ORDER_DIFFERS);
}

/** @brief A short buffer is truncated and NUL-terminated, and the full length is returned. */
static void test_measure(void) {
    const openpete_modset_member_t m[] = {MEM("abc", "1.0")};
    char small[6];
    CHECK(openpete_modset_format_order(NULL, 0, m, 1, 0) ==
          strlen("v2:abc@1.0#0000000000000000"));
    CHECK(openpete_modset_format_set(NULL, 0, m, 1) == strlen("abc@1.0"));
    CHECK(openpete_modset_format_order(small, sizeof small, m, 1, 0) == 27);
    CHECK(strcmp(small, "v2:ab") == 0);
}

/** @brief The savestate matrix: an ordered tag loads only when equal and names set or order; a set-form tag compares as a set. */
static void test_compare(void) {
    const char* now_ord = "v2:a@1+b@2#00000000000000aa";
    const char* now_set = "a@1+b@2";
    CHECK(openpete_modset_compare("v2:a@1+b@2#00000000000000aa", now_ord,
                                  now_set) == OPENPETE_MODSET_MATCH);
    CHECK(openpete_modset_compare("v2:a@1+b@2#00000000000000bb", now_ord,
                                  now_set) == OPENPETE_MODSET_ORDER_DIFFERS);
    CHECK(openpete_modset_compare("v2:a@1+b@3#00000000000000aa", now_ord,
                                  now_set) == OPENPETE_MODSET_SET_DIFFERS);
    CHECK(openpete_modset_compare("v2:a@1#00000000000000aa", now_ord,
                                  now_set) == OPENPETE_MODSET_SET_DIFFERS);
    CHECK(openpete_modset_compare("v2:a@1+b@2+c@3#00000000000000aa", now_ord,
                                  now_set) == OPENPETE_MODSET_SET_DIFFERS);
    /* Set-form (pre-order) files: the set decides, under any order. */
    CHECK(openpete_modset_compare("a@1+b@2", now_ord, now_set) ==
          OPENPETE_MODSET_SET_MATCH);
    CHECK(openpete_modset_compare("a@1+b@2", "v2:a@1+b@2#00000000000000bb",
                                  now_set) == OPENPETE_MODSET_SET_MATCH);
    CHECK(openpete_modset_compare("a@1", now_ord, now_set) ==
          OPENPETE_MODSET_SET_DIFFERS);
    /* Malformed ordered tags never match. */
    CHECK(openpete_modset_compare("v2:a@1+b@2", now_ord, now_set) ==
          OPENPETE_MODSET_SET_DIFFERS);
    CHECK(openpete_modset_compare("v2:#00000000000000aa", now_ord, now_set) ==
          OPENPETE_MODSET_SET_DIFFERS);
    CHECK(openpete_modset_compare("v2:", now_ord, now_set) ==
          OPENPETE_MODSET_SET_DIFFERS);
}

/** @brief Other made files are told apart from another order and another set, and a tag without them stays as it was. */
static void test_made_files(void) {
    const openpete_modset_member_t was[] = {{.id = "a", .version = "1", .files = "d1"}, MEM("b", "2")}, now[] = {{.id = "a", .version = "1", .files = "d2"}, {.id = "b", .version = "2", .files = ""}};
    const openpete_modset_event_t ab[] = {EV(ENTRY, "a"), EV(ENTRY, "b")}, ba[] = {EV(ENTRY, "b"), EV(ENTRY, "a")};
    char end[OPENPETE_MODSET_FILES_CAP], saved[256], none[256], order[256], running[256];
    tags(now, 2, ab, 2);
    openpete_modset_format_files(end, was, 2);
    CHECK(strlen(end) == 17 && end[0] == '~');
    snprintf(saved, sizeof saved, "%s%s", s_ord, end);
    snprintf(none, sizeof none, "%s", s_ord);
    openpete_modset_format_files(end, now, 2);
    snprintf(running, sizeof running, "%s%s", s_ord, end);
    ab_tag(order, sizeof order, ba, 2);
    snprintf(order + strlen(order), sizeof order - strlen(order), "%s", end);
    CHECK(openpete_modset_compare(running, running, s_set) == OPENPETE_MODSET_MATCH);
    CHECK(openpete_modset_compare(saved, running, s_set) == OPENPETE_MODSET_FILES_DIFFER);
    CHECK(openpete_modset_compare(none, running, s_set) == OPENPETE_MODSET_FILES_DIFFER);
    CHECK(openpete_modset_compare(saved, none, s_set) == OPENPETE_MODSET_FILES_DIFFER);
    CHECK(openpete_modset_compare(order, running, s_set) == OPENPETE_MODSET_ORDER_DIFFERS);
    CHECK(openpete_modset_compare(saved, running, "a@1") == OPENPETE_MODSET_SET_DIFFERS);
    openpete_modset_format_files(end, was + 1, 1);
    CHECK(end[0] == '\0');
}

/** @brief Judge a tag that may lack level data mods against the first @p n of the running members and check the verdict and the mods left aside. */
static int judged(const char* saved, const openpete_modset_member_t* m, int n, const openpete_modset_event_t* ev,
                  int ne, openpete_modset_verdict_t want, const char* want_left) {
    char left[32];
    const openpete_modset_verdict_t v = openpete_modset_judge(saved, m, n, ev, ne, 1, left, sizeof left);
    return v == want && strcmp(left, want_left) == 0;
}

/** @brief A tag may lack a mod that counts for its level data alone, and no other; one that names it is judged with it, and the order of the rest counts. */
static void test_level_data_only(void) {
    const openpete_modset_member_t run[] = {MEM("a", "1"), LEVELS("wad", "1"), MEM("b", "2"), LEVELS("x-wad", "3")};
    const openpete_modset_event_t ev[] = {EV(ENTRY, "a"), EV(ENTRY, "wad"), EV(ENTRY, "b"), EV(ENTRY, "x-wad")};
    const openpete_modset_event_t ab[] = {EV(ENTRY, "a"), EV(ENTRY, "b")}, ba[] = {EV(ENTRY, "b"), EV(ENTRY, "a")};
    const openpete_modset_member_t wad2[] = {LEVELS("wad", "2")}, both[] = {MEM("a", "1"), LEVELS("wad", "1")};
    const openpete_modset_event_t w[] = {EV(ENTRY, "wad")}, aw[] = {EV(ENTRY, "a"), EV(ENTRY, "wad")},
                                  wa[] = {EV(ENTRY, "wad"), EV(ENTRY, "a")};
    char old[256];
    /* Tags without the two level mods: ordered, in another order, set form. */
    ab_tag(old, sizeof old, ab, 2);
    CHECK(judged(old, run, 4, ev, 4, OPENPETE_MODSET_MATCH, "wad, x-wad"));
    ab_tag(old, sizeof old, ba, 2);
    CHECK(judged(old, run, 4, ev, 4, OPENPETE_MODSET_ORDER_DIFFERS, "wad, x-wad"));
    CHECK(judged("a@1+b@2", run, 4, ev, 4, OPENPETE_MODSET_SET_MATCH, "wad, x-wad"));
    /* The empty tag: only level mods may run beside it. */
    CHECK(judged("", run + 1, 1, w, 1, OPENPETE_MODSET_SET_MATCH, "wad"));
    CHECK(judged(NULL, run + 1, 1, w, 1, OPENPETE_MODSET_SET_MATCH, "wad"));
    CHECK(judged("", run, 2, aw, 2, OPENPETE_MODSET_SET_DIFFERS, "wad"));
    /* A mod that counts for its code may not be lacking. */
    tags(run, 1, ab, 1);
    CHECK(judged(s_ord, run, 4, ev, 4, OPENPETE_MODSET_SET_DIFFERS, "wad, x-wad"));
    /* A tag that names a level mod: equal, without the mod, at another
     * version, in another order, and beside one that is lacking. */
    tags(both, 2, aw, 2);
    CHECK(judged(s_ord, both, 2, aw, 2, OPENPETE_MODSET_MATCH, ""));
    CHECK(judged(s_ord, both, 1, aw, 1, OPENPETE_MODSET_SET_DIFFERS, ""));
    CHECK(judged(s_ord, both, 2, wa, 2, OPENPETE_MODSET_ORDER_DIFFERS, ""));
    tags(run + 1, 1, w, 1);
    CHECK(judged(s_ord, NULL, 0, NULL, 0, OPENPETE_MODSET_SET_DIFFERS, ""));
    CHECK(judged(s_ord, wad2, 1, w, 1, OPENPETE_MODSET_SET_DIFFERS, "wad"));
    CHECK(judged(s_ord, run, 2, aw, 2, OPENPETE_MODSET_SET_DIFFERS, ""));
    /* "wad" is not named by "x-wad". */
    CHECK(judged("x-wad@3", run + 1, 3, ev + 1, 3, OPENPETE_MODSET_SET_DIFFERS, "wad"));
}

/** @brief A tag whose writer names every level data mod is refused when one runs that it does not name. */
static void test_level_data_named_by_all(void) {
    const openpete_modset_member_t run[] = {MEM("a", "1"), LEVELS("wad", "1")};
    const openpete_modset_event_t ev[] = {EV(ENTRY, "a"), EV(ENTRY, "wad")};
    char left[32];
    CHECK(openpete_modset_judge("", run + 1, 1, ev + 1, 1, 0, left, sizeof left) == OPENPETE_MODSET_SET_DIFFERS);
    CHECK(left[0] == '\0');
    tags(run, 1, ev, 1);
    CHECK(openpete_modset_judge(s_ord, run, 2, ev, 2, 0, left, sizeof left) == OPENPETE_MODSET_SET_DIFFERS);
    tags(run, 2, ev, 2);
    CHECK(openpete_modset_judge(s_ord, run, 2, ev, 2, 0, left, sizeof left) == OPENPETE_MODSET_MATCH);
    CHECK(openpete_modset_judge("", NULL, 0, NULL, 0, 0, left, sizeof left) == OPENPETE_MODSET_SET_MATCH);
}

/** @brief A level data mod whose id stands inside another mod's id or version is not named by it. */
static void test_name_inside(void) {
    const openpete_modset_member_t id[] = {MEM("castle+keep", "1.0"), LEVELS("keep", "home")},
                                   version[] = {MEM("castle", "1.0+keep@home"), LEVELS("keep", "home")},
                                   last[] = {LEVELS("keep", "home"), MEM("castle", "1.0+keep@home")};
    const openpete_modset_event_t ev[] = {EV(ENTRY, "castle+keep"), EV(ENTRY, "castle"), EV(ENTRY, "keep")};
    tags(id, 1, ev, 1);
    CHECK(judged(s_ord, id, 2, ev, 1, OPENPETE_MODSET_MATCH, "keep"));
    CHECK(judged(s_set, id, 2, ev, 1, OPENPETE_MODSET_SET_MATCH, "keep"));
    tags(id, 2, ev, 1);
    CHECK(judged(s_ord, id, 2, ev, 1, OPENPETE_MODSET_MATCH, ""));
    CHECK(judged(s_ord, id, 1, ev, 1, OPENPETE_MODSET_SET_DIFFERS, ""));
    tags(version, 1, ev + 1, 1);
    CHECK(judged(s_ord, version, 2, ev + 1, 2, OPENPETE_MODSET_MATCH, "keep"));
    CHECK(judged(s_ord, last, 2, ev + 1, 2, OPENPETE_MODSET_MATCH, "keep"));
    tags(version, 2, ev + 1, 2);
    CHECK(judged(s_ord, version, 2, ev + 1, 2, OPENPETE_MODSET_MATCH, ""));
}

/** @brief A tag that ends with the digest of made files names a level data mod as one without that ending does. */
static void test_level_data_beside_made_files(void) {
    const openpete_modset_member_t run[] = {{.id = "a", .version = "1", .files = "made"}, LEVELS("wad", "1")};
    const openpete_modset_event_t ev[] = {EV(ENTRY, "a"), EV(ENTRY, "wad")};
    char tag[256], end[OPENPETE_MODSET_FILES_CAP];
    const size_t n = openpete_modset_format_order(tag, sizeof tag, run, 2, openpete_modset_order_hash(ev, 2));
    openpete_modset_format_files(end, run, 2);
    CHECK(end[0] == '~' && n + strlen(end) < sizeof tag);
    memcpy(tag + n, end, strlen(end) + 1);
    CHECK(judged(tag, run, 2, ev, 2, OPENPETE_MODSET_MATCH, ""));
    CHECK(judged(tag, run, 1, ev, 1, OPENPETE_MODSET_SET_DIFFERS, ""));
}

int main(void) {
    test_level_data_only();
    test_level_data_beside_made_files();
    test_level_data_named_by_all();
    test_name_inside();
    test_made_files();
    test_vanilla();
    test_forms();
    test_order();
    test_measure();
    test_compare();
    if (s_fail) {
        printf("mod_modset_test: %d failure(s)\n", s_fail);
        return 1;
    }
    printf("mod_modset_test: PASS\n");
    return 0;
}
