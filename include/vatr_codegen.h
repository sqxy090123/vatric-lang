#ifndef VATR_CODEGEN_H
#define VATR_CODEGEN_H

#include "vatr_error.h"
#include "vatr_hir.h"

#include <stddef.h>

/*
 * VatrCodegen -- lower a VatrHir to LLVM IR (via the LLVM-C API) and emit it
 * as a native object file, which the driver links with the system C runtime to
 * produce an executable.
 *
 * Memory layout: struct definitions are lowered to LLVM struct types whose
 * byte offsets and total size match the layout computed by the type checker
 * (task 3), including align / pack annotations and cache_line_pad. This is
 * achieved by inserting explicit `[N x i8]` padding elements so fields land on
 * their exact computed offsets, and by packing the struct (Packed = 1) so LLVM
 * adds no padding of its own. cache_line_pad becomes an `[N x i8]` padding
 * element.
 *
 * Layout observability: for every struct the codegen exports an intrinsic
 * `__vatr_sizeof_<name>()` (returns i64) and, per field,
 * `__vatr_offsetof_<name>_<field>()` (returns i64), so C tests can check that
 * the LLVM-generated layout agrees with the C ABI (offsetof / sizeof).
 */

/* Emit the HIR as a native object file at out_path. Returns 0 on success;
 * on failure returns non-zero and fills err. */
int vatr_codegen_to_object(const VatrHir *hir, const char *out_path,
                           VatrError *err);

/* Render the HIR as LLVM IR text; caller frees the returned string.
 * Returns NULL on failure and fills err. */
char *vatr_codegen_to_ir_string(const VatrHir *hir, VatrError *err);

#endif /* VATR_CODEGEN_H */
