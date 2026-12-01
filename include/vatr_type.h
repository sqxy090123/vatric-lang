#ifndef VATR_TYPE_H
#define VATR_TYPE_H

#include "vatr_arena.h"
#include "vatr_ast.h"
#include "vatr_error.h"
#include "vatr_token.h"

#include <stddef.h>
#include <stdint.h>

/*
 * VatrType -- arena-allocated representation of a resolved type.
 *
 * Every VatrType is interned from the arena owned by the checker. size and
 * align are computed byte sizes / alignments (1, 2, 4, 8 bytes). For arrays,
 * elem + array_len give the element type and element count; size ==
 * elem->size * array_len. For pointers, elem is the pointee. For structs,
 * struct_def points to the definition record that carries the computed layout.
 *
 * Lifetime & ownership:
 *   - All VatrType / VatrStructDef storage is owned by the arena passed to
 *     vatr_typecheck; it stays valid until the arena is destroyed.
 */

typedef enum VatrTypeKind {
    VATR_TYPE_INVALID = 0, /* error / unknown type */
    VATR_TYPE_VOID,        /* no value (bare return, empty expr) */
    VATR_TYPE_BOOL,
    VATR_TYPE_I8,
    VATR_TYPE_I16,
    VATR_TYPE_I32,
    VATR_TYPE_I64,
    VATR_TYPE_U8,
    VATR_TYPE_U16,
    VATR_TYPE_U32,
    VATR_TYPE_U64,
    VATR_TYPE_ISIZE,
    VATR_TYPE_USIZE,
    VATR_TYPE_F32,
    VATR_TYPE_F64,
    VATR_TYPE_PTR,
    VATR_TYPE_ARRAY,
    VATR_TYPE_STRUCT,
    VATR_TYPE_ENUM,

    VATR_TYPE_KIND_COUNT
} VatrTypeKind;

typedef struct VatrType VatrType;
typedef struct VatrStructDef VatrStructDef;
typedef struct VatrEnumDef VatrEnumDef;

struct VatrType {
    VatrTypeKind kind;
    size_t size;  /* byte size */
    size_t align; /* byte alignment */
    VatrType *elem;        /* pointee for PTR, element for ARRAY */
    size_t array_len;      /* element count for ARRAY */
    VatrStructDef *struct_def; /* definition for STRUCT */
    VatrEnumDef *enum_def;     /* definition for ENUM */
};

/* One resolved struct field with its computed offset and size. */
typedef struct VatrFieldInfo {
    VatrToken name;
    VatrType *type;
    size_t offset; /* byte offset within the struct */
    size_t size;   /* byte size of the field */
} VatrFieldInfo;

/* A resolved struct definition with its computed layout. */
struct VatrStructDef {
    VatrToken name;
    VatrType *self_type;   /* the struct's own VatrType */
    VatrFieldInfo *fields; /* one per non-padding struct body element */
    size_t field_count;
    size_t size;   /* total struct size */
    size_t align;  /* final alignment */
    /* layout annotation as declared (0 when absent) */
    int has_align;
    uint64_t align_decl;
    int has_pack;
    uint64_t pack_decl;
};

/* One resolved enum variant: name + payload field types + the sequential
 * (struct-style) layout of its payload tuple. */
typedef struct VatrEnumVariantInfo {
    VatrToken name;
    VatrType **payloads;
    size_t payload_count;
    size_t payload_size;   /* sequential struct size of the payload tuple */
    size_t payload_align;  /* sequential struct alignment */
    size_t *payload_offsets; /* byte offset of each field within the tuple */
} VatrEnumVariantInfo;

/* A resolved enum definition with its computed layout. The enum is stored as a
 * tagged union: an `i32 tag` followed by a payload union sized/aligned to the
 * largest variant's payload tuple. */
struct VatrEnumDef {
    VatrToken name;
    VatrType *self_type;   /* the enum's own VatrType */
    VatrEnumVariantInfo *variants;
    size_t variant_count;
    size_t tag_size;     /* 4 (i32 tag) */
    size_t union_offset; /* byte offset of the payload union */
    size_t union_size;   /* max payload tuple size over variants (0 if none) */
    size_t union_align;  /* max payload tuple alignment */
    size_t size;         /* total enum size */
    size_t align;        /* final alignment */
};

/* A resolved function / kernel signature. */
typedef struct VatrFuncSig {
    VatrToken name;
    VatrType **params;
    size_t param_count;
    VatrType *ret_type; /* VOID if no return annotation */
    int is_kernel;
    int is_extern;      /* 1 for `extern` foreign declarations */
    int is_builtin;     /* 1 for compiler-provided intrinsics (__vatr_print) */
} VatrFuncSig;

typedef struct VatrTypeResult {
    VatrArena *arena;
    VatrError *errors;  /* type errors */
    size_t error_count;
    VatrError *warnings; /* warnings */
    size_t warning_count;
    VatrStructDef **structs; /* all struct defs, in declaration order */
    size_t struct_count;
    VatrEnumDef **enums; /* all enum defs, in declaration order */
    size_t enum_count;
    VatrFuncSig *functions; /* all function/kernel sigs */
    size_t function_count;
} VatrTypeResult;

/*
 * Module registry -- describes the modules imported into the entry file via
 * `use "path" as alias;`. Each entry maps an alias to the exported (public)
 * names of that module and the mangling prefix used for its symbols.
 *
 * Symbols are registered in the checker under their mangled names
 * (`prefix + name`); the registry lets the checker resolve a scoped reference
 * `alias::name` back to the mangled symbol while validating that `name` is
 * exported by that module. A NULL registry (or NULL modules pointer) means a
 * single-file compilation with no imports.
 */
typedef struct VatrModuleSymbols {
    VatrToken *funcs;
    size_t n_funcs;
    VatrToken *enums;
    size_t n_enums;
    VatrToken *structs;
    size_t n_structs;
} VatrModuleSymbols;

typedef struct VatrModuleEntry {
    VatrToken alias;      /* the `as` alias; empty when unused */
    const char *prefix;   /* mangling prefix, e.g. "mem$"; "" for root */
    VatrModuleSymbols exports; /* clean (unmangled) exported names */
} VatrModuleEntry;

typedef struct VatrModuleRegistry {
    VatrModuleEntry *entries;
    size_t count;
} VatrModuleRegistry;

/*
 * Type-checking options. Zero-initialised (or NULL) selects the strict
 * default behaviour; see vatr_typecheck.
 */
typedef struct {
    /*
     * When nonzero, the checker additionally accepts implicit *widening*
     * conversions of non-literal values in assignment / parameter-passing /
     * return positions (e.g. an i32 value used where u64 is expected). Only
     * same-category widening is allowed (int->int and float->float, to a
     * strictly wider type). Implicit *narrowing* is rejected in both modes.
     * Literal context derivation is always enabled, independent of this flag.
     */
    int relax_types;
    /*
     * Module registry for `use` imports (see above). NULL for a single file.
     * Owned by the caller; must outlive the type-check call.
     */
    const VatrModuleRegistry *modules;
} VatrTypeOptions;

/*
 * Type-check a parsed program, resolving struct layouts and validating the
 * body of every function/kernel. Returns a result whose storage lives in
 * arena (which must outlive the result). The result includes a diagnostic
 * list (errors) and a separate warning list.
 *
 * opts may be NULL, in which case the strict default behaviour is used.
 *
 * All results are collected, not fail-fast: the checker continues past errors
 * so that several problems can be reported in one pass.
 */
VatrTypeResult vatr_typecheck(const VatrNode *program, VatrArena *arena,
                              const VatrTypeOptions *opts);

/* Print the computed struct layouts to out (one struct per block). */
void vatr_type_dump_layout(FILE *out, const VatrTypeResult *res);

/* Human-readable name of a type kind (e.g. "u64", "*mut u64"). */
const char *vatr_type_kind_name(VatrTypeKind kind);

#endif /* VATR_TYPE_H */
