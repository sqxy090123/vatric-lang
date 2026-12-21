#ifndef VATR_VM_H
#define VATR_VM_H

#include "vatr_bc.h"
#include "vatr_error.h"

#include <stddef.h>
#include <stdint.h>

/*
 * vatrvm -- a stack-based interpreter for Vatric bytecode (.vatbc), produced
 * by the VBC compiler (task 7, `--backend=vm`). See vatr_bc.h for the code
 * format.
 *
 * Safety: the interpreter validates every opcode, every jump target, every
 * call index and every stack operation against the module bounds. It never
 * segfaults on malformed or hostile bytecode; instead it reports a
 * "VM Runtime Error" through VatrError and returns non-zero.
 *
 * Limits (fixed, see also the .vatbc writer):
 *   - value stack capacity: VM_STACK_CAP slots (64-bit words)
 *   - call depth:           VM_DEPTH_CAP frames
 */

#define VM_STACK_CAP 65536u
#define VM_DEPTH_CAP 1024u
#define VM_GLOBAL_CAP 256u

/* A loaded, validated module ready to execute. */
typedef struct {
    uint8_t *data;        /* whole file bytes (owned) */
    size_t len;
    uint8_t *str_blob;    /* points into data */
    uint32_t str_len;
    uint8_t *code;        /* points into data */
    uint32_t code_len;
    VatrBcConst *consts;  /* unpacked constant pool (owned) */
    uint32_t n_consts;
    VatrBcFunc *funcs;    /* parsed function table (owned) */
    uint32_t n_funcs;
    uint32_t entry;       /* index of main */
} VatrVm;

/*
 * Load a .vatbc file, validating magic/version/layout and every offset.
 * Returns 0 on success, non-zero on error (err filled).
 */
int vatr_vm_load(const char *path, VatrVm *vm, VatrError *err);

/*
 * Execute the entry function. `trace` enables per-instruction tracing to
 * stderr ([PC: 0xXXXX] Opcode: NAME, SP: N). On success returns 0 and stores
 * main's return value in *ret (0 if main is void). On a runtime error returns
 * non-zero and fills err.
 */
int vatr_vm_run(const VatrVm *vm, int trace, int pargc, char **pargv,
                int64_t *ret, VatrError *err);

/* Release everything owned by a loaded module. */
void vatr_vm_free(VatrVm *vm);

#endif /* VATR_VM_H */
