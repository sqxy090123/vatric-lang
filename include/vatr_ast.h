#ifndef VATR_AST_H
#define VATR_AST_H

#include "vatr_arena.h"
#include "vatr_token.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/*
 * VatrNode -- single tagged-union AST node (confirmed design).
 *
 * Every node is allocated from the arena owned by the caller. Nodes reference
 * each other by pointer; a node list is a growable array of pointers allocated
 * from the same arena. The whole AST lives until the arena is destroyed.
 *
 * Lifetime & ownership:
 *   - VatrNode / VatrNodeList storage is owned by the arena passed to the
 *     parser. The caller must keep that arena alive as long as it uses the AST.
 *   - VatrToken fields point into the token stream / source, which must
 *     outlive the AST.
 */

/* Access control modifier for functions and struct fields. */
typedef enum VatrAccess {
    VATR_ACCESS_PUBLIC = 0,
    VATR_ACCESS_PRIVATE = 1,
} VatrAccess;

typedef enum VatrNodeKind {
    VATR_NODE_PROGRAM,

    /* top-level items */
    VATR_NODE_FUNC,
    VATR_NODE_KERNEL,
    VATR_NODE_STRUCT,
    VATR_NODE_ENUM_DECL,
    VATR_NODE_USE,

    /* statements */
    VATR_NODE_LET,
    VATR_NODE_IF,
    VATR_NODE_WHILE,
    VATR_NODE_FOR,
    VATR_NODE_RETURN,
    VATR_NODE_PARALLEL_FOR,
    VATR_NODE_BLOCK,
    VATR_NODE_EXPR_STMT,
    VATR_NODE_MATCH,
    VATR_NODE_BREAK,
    VATR_NODE_CONTINUE,

    /* struct body elements */
    VATR_NODE_STRUCT_FIELD,
    VATR_NODE_CACHE_PAD,
    VATR_NODE_ENUM_VARIANT,
    VATR_NODE_MATCH_ARM,

    /* parameters */
    VATR_NODE_PARAM,

    /* types */
    VATR_NODE_TYPE_IDENT,
    VATR_NODE_TYPE_PTR,
    VATR_NODE_TYPE_ARRAY,

    /* expressions */
    VATR_NODE_INT_LIT,
    VATR_NODE_CHAR_LIT,
    VATR_NODE_FLOAT_LIT,
    VATR_NODE_STRING_LIT,
    VATR_NODE_BOOL_LIT,
    VATR_NODE_IDENT,
    VATR_NODE_BINARY,
    VATR_NODE_UNARY,
    VATR_NODE_CALL,
    VATR_NODE_ENUM_CTOR,
    VATR_NODE_SCOPED_REF,
    VATR_NODE_FIELD,
    VATR_NODE_INDEX,
    VATR_NODE_SPAWN,
    VATR_NODE_SYNC,

    VATR_NODE_KIND_COUNT
} VatrNodeKind;

/*
 * VatrLayout -- first-class layout annotation for a struct definition.
 * align/pack are 0 when absent; has_align/has_pack record presence so an
 * explicit "align=0" can be distinguished from "not specified".
 */
typedef struct VatrLayout {
    int has_align;
    uint64_t align;
    int has_pack;
    uint64_t pack;
} VatrLayout;

typedef struct VatrNode VatrNode;

typedef struct VatrNodeList {
    VatrNode **items;
    size_t count;
    size_t cap;
} VatrNodeList;

/* --- payload structs (one per node kind) ------------------------------ */

typedef struct {
    VatrNodeList items;
} VatrProgramNode;

typedef struct {
    VatrToken name;
    VatrNodeList params;
    VatrNode *ret_type; /* return type; `void` produces a TYPE_IDENT "void" */
    VatrNode *body;     /* VATR_NODE_BLOCK */
    VatrAccess access;  /* public/private */
    int is_extern;      /* 1 for `extern` declarations (no body) */
} VatrFuncNode;

typedef struct {
    VatrToken name;
    VatrNodeList params;
    VatrNode *body; /* VATR_NODE_BLOCK */
    VatrAccess access; /* public/private */
} VatrKernelNode;

typedef struct {
    VatrToken name;
    VatrLayout layout;  /* valid when has_layout != 0 */
    int has_layout;
    VatrNodeList fields;
} VatrStructNode;

/* One enum variant: `NAME(T0, T1, ...)` or bare `NAME`. */
typedef struct {
    VatrToken name;
    VatrNodeList payloads; /* type nodes; 0 or more */
} VatrEnumVariantNode;

/* `use "path.vatr" [as alias];` top-level import. `path` is the STRING token
 * for a file, or an IDENT token for a system/builtin module (`<stdio>`).
 * `alias` is empty when no `as` is given. `is_builtin` is set for the
 * `<name>` system form. */
typedef struct {
    VatrToken path;   /* STRING token (file) or IDENT token (system) */
    VatrToken alias;  /* empty when no alias */
    int is_builtin;   /* 1 for `use <stdio>;` system modules */
} VatrUseNode;

/* A scoped reference `a::b[::c...][(args)]` produced by the parser. The
 * prefix is the chain of identifiers before the final name. The type checker
 * resolves it into either an enum constructor (VATR_NODE_ENUM_CTOR) or a
 * module-qualified call (VATR_NODE_CALL with a mangled identifier). */
typedef struct {
    VatrNodeList prefix;  /* IDENT nodes, e.g. [mem] or [types, Color] */
    VatrToken name;       /* final identifier */
    VatrNodeList args;    /* call args when has_args, else empty */
    int has_args;         /* 1 when `(args)` follows the name */
} VatrScopedRefNode;

typedef struct {
    VatrToken name;
    VatrNodeList variants; /* VatrEnumVariantNode */
} VatrEnumDeclNode;

/* One match arm: `Enum::Variant(a, b) => { ... }`, `Enum::Variant => { ... }`,
 * or the wildcard `_ => { ... }`. When the enum lives in an imported module the
 * pattern is written `module::Enum::Variant` and `module` holds the alias. */
typedef struct {
    int is_wildcard;        /* 1 for the `_` arm */
    VatrToken module;       /* module alias (empty for a local enum) */
    VatrToken enum_name;    /* enum type name (valid when !is_wildcard) */
    VatrToken variant_name; /* variant name (valid when !is_wildcard) */
    VatrNodeList bindings;  /* IDENT nodes, one per payload field */
    VatrNode *body;         /* VATR_NODE_BLOCK */
} VatrMatchArmNode;

typedef struct {
    VatrNode *subject; /* the value being matched */
    VatrNodeList arms; /* VatrMatchArmNode */
} VatrMatchNode;

/* `EnumName::Variant(args...)` constructor expression. */
typedef struct {
    VatrToken enum_name;
    VatrToken variant_name;
    VatrNodeList args; /* payload argument expressions */
} VatrEnumCtorNode;

typedef struct {
    VatrToken name;
    int is_const;   /* `const` => immutable binding */
    VatrNode *type; /* NULL when inferred with `var` */
    VatrNode *init; /* NULL for declarations without initialiser */
} VatrLetNode;

typedef struct {
    VatrNode *cond;
    VatrNode *then_body;
    VatrNode *else_body; /* NULL if no else */
} VatrIfNode;

typedef struct {
    VatrNode *cond;
    VatrNode *body;
} VatrWhileNode;

typedef struct {
    VatrNode *init; /* NULL if empty */
    VatrNode *cond; /* NULL if empty */
    VatrNode *step; /* NULL if empty */
    VatrNode *body;
} VatrForNode;

typedef struct {
    VatrNode *value; /* NULL for bare `return;` */
} VatrReturnNode;

typedef struct {
    VatrToken var;    /* loop variable name */
    VatrNode *start;  /* range start expression */
    VatrNode *end;    /* range end expression */
    VatrNode *body;
} VatrParallelForNode;

typedef struct {
    VatrNodeList stmts;
} VatrBlockNode;

typedef struct {
    VatrNode *expr;
} VatrExprStmtNode;

typedef struct {
    int unused; /* break/continue carry no payload */
} VatrLoopCtrlNode;

typedef struct {
    VatrToken name;
    VatrNode *type;
    VatrAccess access; /* public/private */
} VatrStructFieldNode;

typedef struct {
    uint64_t bytes;
} VatrCachePadNode;

typedef struct {
    VatrToken name;
    VatrNode *type; /* always present (`type name`) */
} VatrParamNode;

typedef struct {
    VatrToken name;
} VatrTypeIdentNode;

typedef struct {
    VatrNode *pointee;
    int is_mut;
} VatrTypePtrNode;

typedef struct {
    VatrNode *elem;
    VatrNode *size; /* integer literal node, or NULL for unsized */
} VatrTypeArrayNode;

typedef struct {
    VatrToken tok;
} VatrIntLitNode;

typedef struct {
    VatrToken tok; /* CHAR: decoded byte in str_value[0] */
} VatrCharLitNode;

typedef struct {
    VatrToken tok;
} VatrFloatLitNode;

typedef struct {
    VatrToken tok;
} VatrStringLitNode;

typedef struct {
    int value; /* 0 or 1 */
} VatrBoolLitNode;

typedef struct {
    VatrToken name;
} VatrIdentNode;

typedef struct {
    VatrTokenKind op; /* one of the binary operator tokens */
    VatrNode *lhs;
    VatrNode *rhs;
} VatrBinaryNode;

typedef struct {
    VatrTokenKind op; /* one of ! ~ - + * &   (* deref, & address-of) */
    VatrNode *operand;
} VatrUnaryNode;

typedef struct {
    VatrNode *callee;
    VatrNodeList args;
} VatrCallNode;

typedef struct {
    VatrNode *base;
    VatrToken field;
    int via_arrow; /* 1 for `->`, 0 for `.` */
} VatrFieldNode;

typedef struct {
    VatrNode *base;
    VatrNode *index;
} VatrIndexNode;

typedef struct {
    VatrNode *call; /* the spawned call expression */
} VatrSpawnNode;

typedef struct {
    VatrNode *handle; /* the spawn handle to join */
} VatrSyncNode;

struct VatrNode {
    VatrNodeKind kind;
    uint32_t line;
    uint32_t col;
    /* Resolved type annotation. Set by the type checker for expression nodes
     * and `let` declarations; points to a VatrType owned by the checker's
     * arena. NULL when the checker has not annotated this node (e.g. type
     * nodes, statements other than let). Stored as void* so vatr_ast.h does
     * not need to include vatr_type.h (which itself includes vatr_ast.h). */
    void *resolved;
    union {
        VatrProgramNode program;
        VatrFuncNode func;
        VatrKernelNode kernel;
        VatrStructNode strukt;
        VatrEnumDeclNode enum_decl;
        VatrUseNode use;
        VatrLetNode let;
        VatrIfNode if_stmt;
        VatrWhileNode while_stmt;
        VatrForNode for_stmt;
        VatrReturnNode ret;
        VatrParallelForNode parallel_for;
        VatrBlockNode block;
        VatrExprStmtNode expr_stmt;
        VatrLoopCtrlNode loop_ctrl;
        VatrMatchNode match;
        VatrStructFieldNode struct_field;
        VatrCachePadNode cache_pad;
        VatrEnumVariantNode enum_variant;
        VatrMatchArmNode match_arm;
        VatrParamNode param;
        VatrTypeIdentNode type_ident;
        VatrTypePtrNode type_ptr;
        VatrTypeArrayNode type_array;
        VatrIntLitNode int_lit;
        VatrCharLitNode char_lit;
        VatrFloatLitNode float_lit;
        VatrStringLitNode string_lit;
        VatrBoolLitNode bool_lit;
        VatrIdentNode ident;
        VatrBinaryNode binary;
        VatrUnaryNode unary;
        VatrCallNode call;
        VatrEnumCtorNode enum_ctor;
        VatrScopedRefNode scoped_ref;
        VatrFieldNode field;
        VatrIndexNode index;
        VatrSpawnNode spawn;
        VatrSyncNode sync;
    } u;
};

/* Human-readable name of a node kind, e.g. "func", "binary". */
const char *vatr_node_kind_name(VatrNodeKind kind);

/* Allocate a zeroed node of the given kind from the arena. NULL on OOM. */
VatrNode *vatr_node_new(VatrArena *arena, VatrNodeKind kind,
                        uint32_t line, uint32_t col);

/* Append node to a list, growing the backing array from the arena. */
void vatr_node_list_push(VatrArena *arena, VatrNodeList *list, VatrNode *node);

/* Print the AST as an indented tree to out. */
void vatr_ast_dump(FILE *out, const VatrNode *root);

#endif /* VATR_AST_H */
