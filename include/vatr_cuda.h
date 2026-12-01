#ifndef VATR_CUDA_H
#define VATR_CUDA_H

#include "vatr_ast.h"
#include "vatr_error.h"

#include <stddef.h>

/*
 * VatrCudaResult -- output of CUDA code generation (task 6 skeleton).
 *
 * When a program contains at least one top-level `kernel` definition and the
 * driver is invoked with `--emit-cuda`, the compiler does NOT emit LLVM IR or
 * an executable. Instead it produces two source files:
 *
 *   cu_source    -- a `.cu` file containing one `__global__` function per
 *                   kernel; each `parallel_for i in 0..n` inside a kernel body
 *                   is lowered to the canonical CUDA thread-index mapping:
 *                       int i = blockIdx.x * blockDim.x + threadIdx.x;
 *                       if (i < n) { ... }
 *
 *   host_source  -- a host-side C file with a launch skeleton per kernel:
 *                   cudaMalloc / cudaMemcpy(H2D) / <<<grid,block>>> /
 *                   cudaDeviceSynchronize / cudaMemcpy(D2H) / cudaFree.
 *
 * Both strings are malloc'd; the caller must free() them.
 *
 * The skeleton is purely a code-generation stub: it does not perform any
 * GPU scheduling optimization, and it does not require a GPU to be present
 * at build time (only the generated source is validated by tests).
 */

typedef struct {
    char *cu_source;     /* malloc'd, NULL on failure */
    char *host_source;   /* malloc'd, NULL on failure */
    size_t kernel_count;
} VatrCudaResult;

/*
 * Generate CUDA + host skeleton source from a parsed program.
 * `program` must be a VATR_NODE_PROGRAM node that has already been type
 * checked (errors must be zero by the caller). Returns 0 on success; on
 * failure fills err and returns non-zero. `out` must be zero-initialised.
 */
int vatr_cuda_emit(const VatrNode *program, VatrArena *arena,
                   VatrCudaResult *out, VatrError *err);

#endif /* VATR_CUDA_H */
