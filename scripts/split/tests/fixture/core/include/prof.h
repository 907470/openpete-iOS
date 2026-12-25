#ifndef PROF_H
#define PROF_H
#define PROF_CAT_(a, b) a##b
#define PROF_CAT(a, b) PROF_CAT_(a, b)
#define OP_PROF_SCOPE(name) static int PROF_CAT(op_prof_id_, __LINE__) = -1; (void)PROF_CAT(op_prof_id_, __LINE__)
#if defined(__clang__)
#define OP_REQUIRES(role) __attribute__((annotate("requires " #role)))
#else
#define OP_REQUIRES(role)
#endif
#endif
