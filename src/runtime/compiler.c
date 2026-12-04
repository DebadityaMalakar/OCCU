#include "occu/occu.h"

/* LTO may emit calls to these entry points after its reachability analysis. */
#if defined(__GNUC__) || defined(__clang__)
#define OCC_ABI __attribute__((used))
#else
#define OCC_ABI
#endif

OCC_ABI void *memcpy(void *d, const void *s, size_t n) { return occr_copy(d, s, n); }
OCC_ABI void *memmove(void *d, const void *s, size_t n) { return occr_move(d, s, n); }
OCC_ABI void *memset(void *d, int v, size_t n) { return occr_fill(d, v, n); }
OCC_ABI int memcmp(const void *a, const void *b, size_t n) { return occr_compare(a, b, n); }
