#include "vatr_hir.h"

#include <string.h>

VatrHir vatr_hir_build(const VatrNode *program, VatrArena *arena,
                       const VatrTypeOptions *opts) {
    VatrHir hir;
    memset(&hir, 0, sizeof(hir));
    hir.program = program;
    hir.arena = arena;
    if (program) {
        hir.types = vatr_typecheck(program, arena, opts);
    }
    return hir;
}

const VatrType *vatr_hir_type(const VatrHir *hir, const VatrNode *node) {
    (void)hir;
    if (!node) return NULL;
    return (const VatrType *)node->resolved;
}

const VatrFuncSig *vatr_hir_func_sig(const VatrHir *hir, const VatrToken *name) {
    for (size_t i = 0; i < hir->types.function_count; i++) {
        const VatrFuncSig *s = &hir->types.functions[i];
        if (s->name.length == name->length &&
            memcmp(s->name.start, name->start, name->length) == 0) {
            return s;
        }
    }
    return NULL;
}

const VatrStructDef *vatr_hir_struct_def(const VatrHir *hir,
                                         const VatrToken *name) {
    for (size_t i = 0; i < hir->types.struct_count; i++) {
        const VatrStructDef *d = hir->types.structs[i];
        if (d->name.length == name->length &&
            memcmp(d->name.start, name->start, name->length) == 0) {
            return d;
        }
    }
    return NULL;
}
