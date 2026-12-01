#ifndef VATR_MODULE_H
#define VATR_MODULE_H

#include "vatr_arena.h"
#include "vatr_ast.h"
#include "vatr_error.h"
#include "vatr_type.h"

#include <stddef.h>

/*
 * Multi-file module loading.
 *
 * `vatr_module_load` parses the entry file, recursively loads every file it
 * imports with `use`, detects circular imports, mangles each imported module's
 * public symbols with its `alias$` prefix, and merges every module's items
 * into a single program the type checker / backends can consume. The returned
 * graph also carries the module registry the checker needs to resolve
 * `alias::name` scoped references.
 *
 * Lifecycle: everything is allocated from the arena passed in; the graph is
 * valid until that arena is destroyed. Load-time errors (missing file, parse
 * error, circular import) are recorded in `errors` and the caller should stop
 * if `error_count > 0`.
 */

typedef struct VatrModule {
    char *canon_path;    /* canonical absolute path */
    char *prefix;        /* mangling prefix: "alias$" or "" for root */
    VatrToken alias;     /* import alias; empty for root / no-alias imports */
    VatrNode *program;   /* this module's parsed program */
    int is_root;
} VatrModule;

typedef struct VatrModuleGraph {
    VatrArena *arena;
    VatrModule **modules;
    size_t module_count;
    VatrNode *merged_program;   /* all items concatenated, names mangled */
    VatrModuleRegistry registry; /* alias -> exported names (aliased imports) */
    VatrError *errors;
    size_t error_count;
    size_t error_cap;
} VatrModuleGraph;

/* Load the entry file and all its transitive `use` imports. */
VatrModuleGraph vatr_module_load(const char *entry_path, VatrArena *arena);

#endif /* VATR_MODULE_H */
