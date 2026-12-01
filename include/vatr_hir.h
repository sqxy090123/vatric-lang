#ifndef VATR_HIR_H
#define VATR_HIR_H

#include "vatr_arena.h"
#include "vatr_ast.h"
#include "vatr_type.h"

#include <stddef.h>

/*
 * VatrHir -- high-level intermediate representation for a Vatr program.
 *
 * The HIR is the type-annotated AST: the same VatrNode tree the parser built,
 * with every expression node annotated with its resolved VatrType (stored in
 * VatrNode.resolved) and the type checker's resolved struct layouts / function
 * signatures attached. It preserves all source semantics -- including struct
 * layout annotations (align / pack / cache_line_pad) and the parallel
 * primitives (parallel_for / spawn / sync) -- so downstream passes (the LLVM
 * backend) can lower it without re-deriving types.
 *
 * Lifetime & ownership:
 *   - The VatrHir borrows the program node and owns its results in arena. The
 *     caller must keep arena alive as long as it uses the HIR.
 */

typedef struct VatrHir {
    const VatrNode *program;
    VatrTypeResult types;
    VatrArena *arena;
} VatrHir;

/*
 * Build the HIR for a parsed program: run the type checker, annotate the AST
 * with resolved types, and package the results. Returns a zeroed VatrHir on
 * failure (caller checks types.error_count / program == NULL).
 */
VatrHir vatr_hir_build(const VatrNode *program, VatrArena *arena,
                       const VatrTypeOptions *opts);

/* Resolved type of an expression / let node, or NULL if unannotated. */
const VatrType *vatr_hir_type(const VatrHir *hir, const VatrNode *node);

/* Look up a function/kernel signature by name, or NULL. */
const VatrFuncSig *vatr_hir_func_sig(const VatrHir *hir, const VatrToken *name);

/* Look up a struct definition by name, or NULL. */
const VatrStructDef *vatr_hir_struct_def(const VatrHir *hir,
                                         const VatrToken *name);

#endif /* VATR_HIR_H */
