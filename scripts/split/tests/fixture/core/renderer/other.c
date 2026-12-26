#include "big.h"

/* Rounds as carry_step (big.c) does, and carry_lock in core/renderer/big.c holds
 * the same lock; the depth is big.c's
 * carry_deep. big.c keeps the rest. */
int other(int n) { return big_run(n) + 1; }
