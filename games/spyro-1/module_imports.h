// games/spyro-1/module_imports.h - the recompiled functions Spyro 1's host
// code calls by name: none, and none is to be added. Host code runs a guest
// body through openpete_recomp_module_get()->dispatch, where a replay of a
// recording learns that the guest's own code runs and counts its loads and
// stores; a call by name goes past that.
//
// Under shared linkage each listed name is a forwarder in the game's
// generated build record (games/common/game_build.c.in), bound from the
// loaded module at attach; every entry is `void f(CPUState*)`. A host
// reference to a func_* missing here fails the shared build's exe link.
#ifndef SPYRO1_MODULE_IMPORTS_H
#define SPYRO1_MODULE_IMPORTS_H

#define OPENPETE_GAME_MODULE_FUNCS(X)

#endif /* SPYRO1_MODULE_IMPORTS_H */
