#include "vatr_ast.h"

#include <stdio.h>
#include <string.h>

const char *vatr_node_kind_name(VatrNodeKind kind) {
    switch (kind) {
    case VATR_NODE_PROGRAM: return "program";
    case VATR_NODE_FUNC: return "func";
    case VATR_NODE_KERNEL: return "kernel";
    case VATR_NODE_STRUCT: return "struct";
    case VATR_NODE_ENUM_DECL: return "enum";
    case VATR_NODE_USE: return "use";
    case VATR_NODE_LET: return "let";
    case VATR_NODE_IF: return "if";
    case VATR_NODE_WHILE: return "while";
    case VATR_NODE_FOR: return "for";
    case VATR_NODE_RETURN: return "return";
    case VATR_NODE_PARALLEL_FOR: return "parallel_for";
    case VATR_NODE_BLOCK: return "block";
    case VATR_NODE_EXPR_STMT: return "expr_stmt";
    case VATR_NODE_MATCH: return "match";
    case VATR_NODE_STRUCT_FIELD: return "field";
    case VATR_NODE_CACHE_PAD: return "cache_line_pad";
    case VATR_NODE_ENUM_VARIANT: return "enum_variant";
    case VATR_NODE_MATCH_ARM: return "match_arm";
    case VATR_NODE_PARAM: return "param";
    case VATR_NODE_TYPE_IDENT: return "type_ident";
    case VATR_NODE_TYPE_PTR: return "type_ptr";
    case VATR_NODE_TYPE_ARRAY: return "type_array";
    case VATR_NODE_INT_LIT: return "int_lit";
    case VATR_NODE_FLOAT_LIT: return "float_lit";
    case VATR_NODE_STRING_LIT: return "string_lit";
    case VATR_NODE_BOOL_LIT: return "bool_lit";
    case VATR_NODE_IDENT: return "ident";
    case VATR_NODE_BINARY: return "binary";
    case VATR_NODE_UNARY: return "unary";
    case VATR_NODE_CALL: return "call";
    case VATR_NODE_ENUM_CTOR: return "enum_ctor";
    case VATR_NODE_SCOPED_REF: return "scoped_ref";
    case VATR_NODE_FIELD: return "field_access";
    case VATR_NODE_INDEX: return "index";
    case VATR_NODE_SPAWN: return "spawn";
    case VATR_NODE_SYNC: return "sync";
    default: return "unknown";
    }
}

VatrNode *vatr_node_new(VatrArena *arena, VatrNodeKind kind,
                        uint32_t line, uint32_t col) {
    VatrNode *n = (VatrNode *)vatr_arena_calloc(arena, 1, sizeof(VatrNode));
    if (!n) {
        return NULL;
    }
    n->kind = kind;
    n->line = line;
    n->col = col;
    return n;
}

void vatr_node_list_push(VatrArena *arena, VatrNodeList *list, VatrNode *node) {
    if (list->count == list->cap) {
        size_t newcap = list->cap ? list->cap * 2 : 8;
        VatrNode **na = (VatrNode **)vatr_arena_alloc(
            arena, newcap * sizeof(VatrNode *));
        if (!na) {
            return;
        }
        if (list->count) {
            memcpy(na, list->items, list->count * sizeof(VatrNode *));
        }
        list->items = na;
        list->cap = newcap;
    }
    list->items[list->count++] = node;
}

/* --- dump ------------------------------------------------------------ */

static void dump_indent(FILE *out, int depth) {
    for (int i = 0; i < depth; ++i) {
        fputs("  ", out);
    }
}

static void dump_lexeme(FILE *out, const VatrToken *t) {
    fputc('"', out);
    fwrite(t->start, 1, t->length, out);
    fputc('"', out);
}

static void dump_node(FILE *out, const VatrNode *n, int depth);

static void dump_list(FILE *out, const VatrNodeList *list, int depth) {
    for (size_t i = 0; i < list->count; ++i) {
        dump_node(out, list->items[i], depth);
    }
}

static void dump_type(FILE *out, const VatrNode *n, int depth) {
    if (!n) {
        return;
    }
    switch (n->kind) {
    case VATR_NODE_TYPE_IDENT:
        dump_indent(out, depth);
        fputs("type ", out);
        dump_lexeme(out, &n->u.type_ident.name);
        fputc('\n', out);
        break;
    case VATR_NODE_TYPE_PTR:
        dump_indent(out, depth);
        fputs("type_ptr\n", out);
        dump_type(out, n->u.type_ptr.pointee, depth + 1);
        break;
    case VATR_NODE_TYPE_ARRAY:
        dump_indent(out, depth);
        fputs("type_array\n", out);
        dump_type(out, n->u.type_array.elem, depth + 1);
        if (n->u.type_array.size) {
            dump_node(out, n->u.type_array.size, depth + 1);
        }
        break;
    default:
        dump_node(out, n, depth);
        break;
    }
}

static void dump_node(FILE *out, const VatrNode *n, int depth) {
    if (!n) {
        return;
    }
    dump_indent(out, depth);
    switch (n->kind) {
    case VATR_NODE_PROGRAM:
        fputs("program\n", out);
        dump_list(out, &n->u.program.items, depth + 1);
        break;
    case VATR_NODE_FUNC:
        fputs(n->u.func.access == VATR_ACCESS_PRIVATE ? "func private " : "func ",
              out);
        dump_lexeme(out, &n->u.func.name);
        fputc('\n', out);
        dump_list(out, &n->u.func.params, depth + 1);
        if (n->u.func.ret_type) {
            dump_indent(out, depth + 1);
            fputs("ret\n", out);
            dump_type(out, n->u.func.ret_type, depth + 2);
        }
        dump_node(out, n->u.func.body, depth + 1);
        break;
    case VATR_NODE_KERNEL:
        fputs("kernel ", out);
        dump_lexeme(out, &n->u.kernel.name);
        fputc('\n', out);
        dump_list(out, &n->u.kernel.params, depth + 1);
        dump_node(out, n->u.kernel.body, depth + 1);
        break;
    case VATR_NODE_STRUCT:
        fputs("struct ", out);
        dump_lexeme(out, &n->u.strukt.name);
        fputc('\n', out);
        if (n->u.strukt.has_layout) {
            dump_indent(out, depth + 1);
            fputs("layout", out);
            if (n->u.strukt.layout.has_align) {
                fprintf(out, " align=%llu", (unsigned long long)n->u.strukt.layout.align);
            }
            if (n->u.strukt.layout.has_pack) {
                fprintf(out, " pack=%llu", (unsigned long long)n->u.strukt.layout.pack);
            }
            fputc('\n', out);
        }
        dump_list(out, &n->u.strukt.fields, depth + 1);
        break;
    case VATR_NODE_ENUM_DECL:
        fputs("enum ", out);
        dump_lexeme(out, &n->u.enum_decl.name);
        fputc('\n', out);
        for (size_t vi = 0; vi < n->u.enum_decl.variants.count; vi++) {
            VatrNode *v = n->u.enum_decl.variants.items[vi];
            dump_indent(out, depth + 1);
            fputs("variant ", out);
            dump_lexeme(out, &v->u.enum_variant.name);
            fputc('\n', out);
            dump_list(out, &v->u.enum_variant.payloads, depth + 2);
        }
        break;
    case VATR_NODE_USE:
        fputs(n->u.use.is_builtin ? "use_builtin " : "use ", out);
        dump_lexeme(out, &n->u.use.path);
        if (n->u.use.alias.length > 0) {
            fputs(" as ", out);
            dump_lexeme(out, &n->u.use.alias);
        }
        fputc('\n', out);
        break;
    case VATR_NODE_LET:
        fputs(n->u.let.is_const ? "const " : "var ", out);
        dump_lexeme(out, &n->u.let.name);
        fputc('\n', out);
        if (n->u.let.type) {
            dump_indent(out, depth + 1);
            fputs("type\n", out);
            dump_type(out, n->u.let.type, depth + 2);
        }
        if (n->u.let.init) {
            dump_node(out, n->u.let.init, depth + 1);
        }
        break;
    case VATR_NODE_IF:
        fputs("if\n", out);
        dump_node(out, n->u.if_stmt.cond, depth + 1);
        dump_node(out, n->u.if_stmt.then_body, depth + 1);
        if (n->u.if_stmt.else_body) {
            dump_indent(out, depth + 1);
            fputs("else\n", out);
            dump_node(out, n->u.if_stmt.else_body, depth + 2);
        }
        break;
    case VATR_NODE_WHILE:
        fputs("while\n", out);
        dump_node(out, n->u.while_stmt.cond, depth + 1);
        dump_node(out, n->u.while_stmt.body, depth + 1);
        break;
    case VATR_NODE_FOR:
        fputs("for\n", out);
        if (n->u.for_stmt.init) dump_node(out, n->u.for_stmt.init, depth + 1);
        if (n->u.for_stmt.cond) dump_node(out, n->u.for_stmt.cond, depth + 1);
        if (n->u.for_stmt.step) dump_node(out, n->u.for_stmt.step, depth + 1);
        dump_node(out, n->u.for_stmt.body, depth + 1);
        break;
    case VATR_NODE_RETURN:
        fputs("return\n", out);
        if (n->u.ret.value) dump_node(out, n->u.ret.value, depth + 1);
        break;
    case VATR_NODE_PARALLEL_FOR:
        fputs("parallel_for ", out);
        dump_lexeme(out, &n->u.parallel_for.var);
        fputc('\n', out);
        dump_node(out, n->u.parallel_for.start, depth + 1);
        dump_node(out, n->u.parallel_for.end, depth + 1);
        dump_node(out, n->u.parallel_for.body, depth + 1);
        break;
    case VATR_NODE_BLOCK:
        fputs("block\n", out);
        dump_list(out, &n->u.block.stmts, depth + 1);
        break;
    case VATR_NODE_EXPR_STMT:
        fputs("expr_stmt\n", out);
        dump_node(out, n->u.expr_stmt.expr, depth + 1);
        break;
    case VATR_NODE_MATCH:
        fputs("match\n", out);
        dump_node(out, n->u.match.subject, depth + 1);
        for (size_t ai = 0; ai < n->u.match.arms.count; ai++) {
            VatrNode *arm = n->u.match.arms.items[ai];
            dump_indent(out, depth + 1);
            if (arm->u.match_arm.is_wildcard) {
                fputs("arm _\n", out);
            } else {
                fputs("arm ", out);
                dump_lexeme(out, &arm->u.match_arm.enum_name);
                fputs("::", out);
                dump_lexeme(out, &arm->u.match_arm.variant_name);
                fputc('\n', out);
                dump_list(out, &arm->u.match_arm.bindings, depth + 2);
            }
            dump_node(out, arm->u.match_arm.body, depth + 2);
        }
        break;
    case VATR_NODE_STRUCT_FIELD:
        fputs(n->u.struct_field.access == VATR_ACCESS_PRIVATE
                  ? "field private " : "field ", out);
        dump_lexeme(out, &n->u.struct_field.name);
        fputc('\n', out);
        dump_type(out, n->u.struct_field.type, depth + 1);
        break;
    case VATR_NODE_CACHE_PAD:
        fprintf(out, "cache_line_pad %llu\n", (unsigned long long)n->u.cache_pad.bytes);
        break;
    case VATR_NODE_PARAM:
        fputs("param ", out);
        dump_lexeme(out, &n->u.param.name);
        fputc('\n', out);
        dump_type(out, n->u.param.type, depth + 1);
        break;
    case VATR_NODE_INT_LIT:
        fputs("int_lit ", out);
        dump_lexeme(out, &n->u.int_lit.tok);
        fputc('\n', out);
        break;
    case VATR_NODE_FLOAT_LIT:
        fputs("float_lit ", out);
        dump_lexeme(out, &n->u.float_lit.tok);
        fputc('\n', out);
        break;
    case VATR_NODE_STRING_LIT:
        fputs("string_lit ", out);
        dump_lexeme(out, &n->u.string_lit.tok);
        fputc('\n', out);
        break;
    case VATR_NODE_BOOL_LIT:
        fprintf(out, "bool_lit %s\n", n->u.bool_lit.value ? "true" : "false");
        break;
    case VATR_NODE_IDENT:
        fputs("ident ", out);
        dump_lexeme(out, &n->u.ident.name);
        fputc('\n', out);
        break;
    case VATR_NODE_BINARY:
        fprintf(out, "binary %s\n", vatr_token_kind_name(n->u.binary.op));
        dump_node(out, n->u.binary.lhs, depth + 1);
        dump_node(out, n->u.binary.rhs, depth + 1);
        break;
    case VATR_NODE_UNARY:
        fprintf(out, "unary %s\n", vatr_token_kind_name(n->u.unary.op));
        dump_node(out, n->u.unary.operand, depth + 1);
        break;
    case VATR_NODE_CALL:
        fputs("call\n", out);
        dump_node(out, n->u.call.callee, depth + 1);
        dump_list(out, &n->u.call.args, depth + 1);
        break;
    case VATR_NODE_ENUM_CTOR:
        fputs("enum_ctor ", out);
        dump_lexeme(out, &n->u.enum_ctor.enum_name);
        fputs("::", out);
        dump_lexeme(out, &n->u.enum_ctor.variant_name);
        fputc('\n', out);
        dump_list(out, &n->u.enum_ctor.args, depth + 1);
        break;
    case VATR_NODE_SCOPED_REF:
        fputs("scoped_ref ", out);
        for (size_t i = 0; i < n->u.scoped_ref.prefix.count; i++) {
            dump_lexeme(out, &n->u.scoped_ref.prefix.items[i]->u.ident.name);
            fputs("::", out);
        }
        dump_lexeme(out, &n->u.scoped_ref.name);
        if (n->u.scoped_ref.has_args) fputs("(...)", out);
        fputc('\n', out);
        dump_list(out, &n->u.scoped_ref.args, depth + 1);
        break;
    case VATR_NODE_FIELD:
        fprintf(out, "field_access %s\n", n->u.field.via_arrow ? "->" : ".");
        dump_node(out, n->u.field.base, depth + 1);
        dump_indent(out, depth + 1);
        fputs("field ", out);
        dump_lexeme(out, &n->u.field.field);
        fputc('\n', out);
        break;
    case VATR_NODE_INDEX:
        fputs("index\n", out);
        dump_node(out, n->u.index.base, depth + 1);
        dump_node(out, n->u.index.index, depth + 1);
        break;
    case VATR_NODE_SPAWN:
        fputs("spawn\n", out);
        dump_node(out, n->u.spawn.call, depth + 1);
        break;
    case VATR_NODE_SYNC:
        fputs("sync\n", out);
        break;
    default:
        fputs("?\n", out);
        break;
    }
}

void vatr_ast_dump(FILE *out, const VatrNode *root) {
    if (root) {
        dump_node(out, root, 0);
    }
}
