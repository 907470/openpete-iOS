#ifndef RECORD_H
#define RECORD_H
#ifdef WIDE_RECORDS
typedef struct { long long v; } record_t;
#else
typedef struct { int v; } record_t;
#endif
#endif
