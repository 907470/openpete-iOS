/* tests/unit/knob_registry_stubs.c - the registry's host and renderer setters
 * of knob_registry_test.c as a file of their own, without its checks, for a
 * test whose own headers declare some of them otherwise. */
#define KNOB_REGISTRY_TEST_NO_MAIN
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"   // warning-ratchet: the included test file's checks run only in its own main
#include "knob_registry_test.c"
#pragma GCC diagnostic pop
