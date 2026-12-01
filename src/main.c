#define _POSIX_C_SOURCE 200809L
#include "vatr_arena.h"
#include "vatr_ast.h"
#include "vatr_bc.h"
#include "vatr_codegen.h"
#include "vatr_cuda.h"
#include "vatr_error.h"
#include "vatr_hir.h"
#include "vatr_lexer.h"
#include "vatr_parser.h"
#include "vatr_token.h"
#include "vatr_type.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static void print_usage(const char *prog) {
    fprintf(stderr, "usage: %s --dump-tokens <file.vatr>\n", prog);
    fprintf(stderr, "       %s --dump-ast <file.vatr>\n", prog);
    fprintf(stderr, "       %s --dump-layout <file.vatr>\n", prog);
    fprintf(stderr, "       %s <file.vatr> -o <output>           "
                    "compile to executable\n", prog);
    fprintf(stderr, "       %s <file.vatr> -emit-obj -o <output> "
                    "compile to object file\n", prog);
    fprintf(stderr, "       %s <file.vatr> -emit-llvm             "
                    "print LLVM IR\n", prog);
    fprintf(stderr, "       %s <file.vatr> --emit-cuda [-o <prefix>] "
                    "generate CUDA + host skeleton\n", prog);
    fprintf(stderr, "       %s <file.vatr> [-emit-obj|-o <output>] "
                    "[--relax-types]  (enable implicit widening)\n", prog);
    fprintf(stderr, "       %s <file.vatr> --backend=vm [-o <output.vatbc>] "
                    "compile to VM bytecode\n", prog);
}

static char *read_whole_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long size = ftell(f);
    if (size < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)size + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t nread = fread(buf, 1, (size_t)size, f);
    fclose(f);
    buf[nread] = '\0';
    *out_len = nread;
    return buf;
}

static void print_token(const VatrToken *t) {
    printf("%u:%u %-16s \"", t->line, t->col, vatr_token_kind_name(t->kind));
    fwrite(t->start, 1, t->length, stdout);
    printf("\"");
    if (t->kind == VATR_TOK_STRING) {
        printf("  value=\"");
        fwrite(t->str_value, 1, t->str_length, stdout);
        printf("\"");
    }
    printf("\n");
}

static void print_error(const VatrError *e) {
    fprintf(stderr, "%u:%u %s[%s]: %s\n",
            e->line, e->col,
            vatr_error_is_warning(e->kind) ? "warning" : "error",
            vatr_error_kind_name(e->kind), e->message);
}

/* Run the system C compiler to link an object file into an executable.
 * Uses execv (no shell) so the user-supplied output path is never interpreted
 * by a shell. Returns the child exit status. */
static int link_with_cc(const char *obj_path, const char *out_path) {
    pid_t pid = fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        execlp("cc", "cc", obj_path, "-o", out_path, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return 1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 1;
}

/* Compile a parsed program to an object or executable. */
static int compile(const char *path, const char *src, size_t len,
                   const char *out_path, int emit_object, int relax_types) {
    (void)path;
    VatrArena *arena = vatr_arena_create(0);
    int rc = 1;

    VatrLexResult lex = vatr_lex(src, len, arena);
    for (size_t i = 0; i < lex.error_count; ++i) print_error(&lex.errors[i]);
    if (lex.error_count > 0) goto done;

    VatrParseResult par = vatr_parse(lex.tokens, lex.token_count, arena);
    for (size_t i = 0; i < par.error_count; ++i) print_error(&par.errors[i]);
    if (par.error_count > 0 || !par.program) goto done;

    VatrTypeOptions topts;
    memset(&topts, 0, sizeof(topts));
    topts.relax_types = relax_types;
    VatrHir hir = vatr_hir_build(par.program, arena, &topts);
    for (size_t i = 0; i < hir.types.error_count; ++i)
        print_error(&hir.types.errors[i]);
    for (size_t i = 0; i < hir.types.warning_count; ++i)
        print_error(&hir.types.warnings[i]);
    if (hir.types.error_count > 0) goto done;

    if (emit_object) {
        VatrError cerr;
        if (vatr_codegen_to_object(&hir, out_path, &cerr) != 0) {
            print_error(&cerr);
            goto done;
        }
        rc = 0;
        goto done;
    }

    /* executable: emit object to a temp file, link with cc */
    char tmpl[] = "/tmp/vatricXXXXXX";
    int fd = mkstemp(tmpl);
    if (fd < 0) {
        VatrError e;
        vatr_error_set(&e, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                       "cannot create temp object file");
        print_error(&e);
        goto done;
    }
    close(fd);
    unlink(tmpl);
    char obj_path[512];
    snprintf(obj_path, sizeof(obj_path), "%s.o", tmpl);

    VatrError cerr;
    if (vatr_codegen_to_object(&hir, obj_path, &cerr) != 0) {
        print_error(&cerr);
        goto done;
    }
    if (link_with_cc(obj_path, out_path) != 0) {
        VatrError e;
        vatr_error_set(&e, VATR_ERR_CODEGEN, 0, 0,
                       "linking with the system C compiler failed");
        print_error(&e);
        goto done;
    }
    rc = 0;
done:
    vatr_arena_destroy(arena);
    return rc;
}

/* Write `buf` of `len` bytes to `path`. Returns 0 on success. */
static int write_whole_file(const char *path, const char *buf, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return 1;
    size_t n = fwrite(buf, 1, len, f);
    int ok = (n == len) && (fclose(f) == 0);
    return ok ? 0 : 1;
}

/* Derive a file prefix from an input path by stripping the extension. */
static void derive_prefix(const char *in_path, char *out, size_t cap) {
    const char *dot = strrchr(in_path, '.');
    size_t n = dot ? (size_t)(dot - in_path) : strlen(in_path);
    if (n >= cap) n = cap - 1;
    memcpy(out, in_path, n);
    out[n] = '\0';
}

/* Emit CUDA + host skeleton source files from a parsed program. */
static int emit_cuda_files(const char *src, size_t len, const char *prefix,
                           int relax_types) {
    VatrArena *arena = vatr_arena_create(0);
    int rc = 1;

    VatrLexResult lex = vatr_lex(src, len, arena);
    for (size_t i = 0; i < lex.error_count; ++i) print_error(&lex.errors[i]);
    if (lex.error_count > 0) goto done;

    VatrParseResult par = vatr_parse(lex.tokens, lex.token_count, arena);
    for (size_t i = 0; i < par.error_count; ++i) print_error(&par.errors[i]);
    if (par.error_count > 0 || !par.program) goto done;

    VatrTypeOptions topts;
    memset(&topts, 0, sizeof(topts));
    topts.relax_types = relax_types;
    VatrTypeResult tr = vatr_typecheck(par.program, arena, &topts);
    for (size_t i = 0; i < tr.error_count; ++i) print_error(&tr.errors[i]);
    for (size_t i = 0; i < tr.warning_count; ++i) print_error(&tr.warnings[i]);
    if (tr.error_count > 0) goto done;

    VatrCudaResult res;
    VatrError cerr;
    if (vatr_cuda_emit(par.program, arena, &res, &cerr) != 0) {
        print_error(&cerr);
        goto done;
    }

    char cu_path[2048], host_path[2048];
    snprintf(cu_path, sizeof(cu_path), "%s.cu", prefix);
    snprintf(host_path, sizeof(host_path), "%s_host.c", prefix);
    if (write_whole_file(cu_path, res.cu_source, strlen(res.cu_source)) != 0) {
        VatrError e;
        vatr_error_set(&e, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                       "cannot write '%s'", cu_path);
        print_error(&e);
        free(res.cu_source);
        free(res.host_source);
        goto done;
    }
    if (write_whole_file(host_path, res.host_source,
                         strlen(res.host_source)) != 0) {
        VatrError e;
        vatr_error_set(&e, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                       "cannot write '%s'", host_path);
        print_error(&e);
        free(res.cu_source);
        free(res.host_source);
        goto done;
    }
    fprintf(stderr, "wrote %s (%zu kernel%s)\n", cu_path, res.kernel_count,
            res.kernel_count == 1 ? "" : "s");
    fprintf(stderr, "wrote %s\n", host_path);
    free(res.cu_source);
    free(res.host_source);
    rc = 0;
done:
    vatr_arena_destroy(arena);
    return rc;
}

/* Compile a parsed program to VBC bytecode (.vatbc) for the VM backend. */
static int compile_to_bc(const char *path, const char *src, size_t len,
                         const char *out_path, int relax_types) {
    (void)path;
    VatrArena *arena = vatr_arena_create(0);
    int rc = 1;

    VatrLexResult lex = vatr_lex(src, len, arena);
    for (size_t i = 0; i < lex.error_count; ++i) print_error(&lex.errors[i]);
    if (lex.error_count > 0) goto done;

    VatrParseResult par = vatr_parse(lex.tokens, lex.token_count, arena);
    for (size_t i = 0; i < par.error_count; ++i) print_error(&par.errors[i]);
    if (par.error_count > 0 || !par.program) goto done;

    VatrTypeOptions topts;
    memset(&topts, 0, sizeof(topts));
    topts.relax_types = relax_types;
    VatrHir hir = vatr_hir_build(par.program, arena, &topts);
    for (size_t i = 0; i < hir.types.error_count; ++i)
        print_error(&hir.types.errors[i]);
    for (size_t i = 0; i < hir.types.warning_count; ++i)
        print_error(&hir.types.warnings[i]);
    if (hir.types.error_count > 0) goto done;

    VatrError cerr;
    VatrBcModule *m = vatr_bc_compile(&hir, arena, &cerr);
    if (!m) {
        print_error(&cerr);
        goto done;
    }
    if (vatr_bc_write(m, out_path, &cerr) != 0) {
        print_error(&cerr);
        goto done;
    }
    fprintf(stderr, "wrote %s (VM backend, %zu function%s, %zu const%s)\n",
            out_path, m->n_funcs, m->n_funcs == 1 ? "" : "s",
            m->n_consts, m->n_consts == 1 ? "" : "s");
    rc = 0;
done:
    vatr_arena_destroy(arena);
    return rc;
}

static int dump_layout(const char *path, const char *src, size_t len) {
    (void)path;
    VatrArena *arena = vatr_arena_create(0);
    int had_errors = 0;
    VatrLexResult lex = vatr_lex(src, len, arena);
    for (size_t i = 0; i < lex.error_count; ++i) {
        print_error(&lex.errors[i]);
        had_errors = 1;
    }
    VatrParseResult par = vatr_parse(lex.tokens, lex.token_count, arena);
    for (size_t i = 0; i < par.error_count; ++i) print_error(&par.errors[i]);
    had_errors = had_errors || par.error_count > 0;
    if (par.program && par.error_count == 0) {
        VatrTypeResult tr = vatr_typecheck(par.program, arena, NULL);
        for (size_t i = 0; i < tr.error_count; ++i) {
            print_error(&tr.errors[i]);
            had_errors = 1;
        }
        for (size_t i = 0; i < tr.warning_count; ++i)
            print_error(&tr.warnings[i]);
        vatr_type_dump_layout(stdout, &tr);
    }
    vatr_arena_destroy(arena);
    return had_errors ? 1 : 0;
}

static int dump_ast(const char *src, size_t len) {
    VatrArena *arena = vatr_arena_create(0);
    int had_errors = 0;
    VatrLexResult lex = vatr_lex(src, len, arena);
    VatrParseResult par = vatr_parse(lex.tokens, lex.token_count, arena);
    vatr_ast_dump(stdout, par.program);
    for (size_t i = 0; i < par.error_count; ++i) print_error(&par.errors[i]);
    had_errors = par.error_count > 0;
    vatr_arena_destroy(arena);
    return had_errors ? 1 : 0;
}

static int dump_tokens(const char *src, size_t len) {
    VatrArena *arena = vatr_arena_create(0);
    int had_errors = 0;
    VatrLexResult lex = vatr_lex(src, len, arena);
    for (size_t i = 0; i < lex.token_count; ++i) print_token(&lex.tokens[i]);
    for (size_t i = 0; i < lex.error_count; ++i) {
        print_error(&lex.errors[i]);
        had_errors = 1;
    }
    vatr_arena_destroy(arena);
    return had_errors ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 2;
    }

    const char *mode = argv[1];
    if (strcmp(mode, "--dump-tokens") == 0 || strcmp(mode, "--dump-ast") == 0 ||
        strcmp(mode, "--dump-layout") == 0) {
        if (argc < 3) {
            print_usage(argv[0]);
            return 2;
        }
        const char *path = argv[2];
        size_t len = 0;
        char *src = read_whole_file(path, &len);
        if (!src) {
            VatrError e;
            vatr_error_set(&e, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                           "cannot open file '%s'", path);
            print_error(&e);
            return 1;
        }
        int rc;
        if (strcmp(mode, "--dump-layout") == 0) rc = dump_layout(path, src, len);
        else if (strcmp(mode, "--dump-ast") == 0) rc = dump_ast(src, len);
        else rc = dump_tokens(src, len);
        free(src);
        return rc;
    }

    /* compile mode: <input> [-emit-obj|-emit-llvm|--emit-cuda|--backend=vm] */
    const char *path = mode;
    const char *out_path = NULL;
    int emit_object = 0, emit_ir = 0, emit_cuda = 0, backend_vm = 0,
        relax_types = 0;
    for (int i = 2; i < argc; ++i) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "-emit-obj") == 0) {
            emit_object = 1;
        } else if (strcmp(argv[i], "-emit-llvm") == 0) {
            emit_ir = 1;
        } else if (strcmp(argv[i], "--emit-cuda") == 0) {
            emit_cuda = 1;
        } else if (strcmp(argv[i], "--backend=vm") == 0 ||
                   strcmp(argv[i], "-backend=vm") == 0) {
            backend_vm = 1;
        } else if (strcmp(argv[i], "--relax-types") == 0) {
            relax_types = 1;
        } else {
            fprintf(stderr, "unknown argument '%s'\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        }
    }
    if (emit_ir) {
        if (out_path) {
            fprintf(stderr, "-emit-llvm does not take -o\n");
            return 2;
        }
        size_t len = 0;
        char *src = read_whole_file(path, &len);
        if (!src) {
            VatrError e;
            vatr_error_set(&e, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                           "cannot open file '%s'", path);
            print_error(&e);
            return 1;
        }
        VatrArena *arena = vatr_arena_create(0);
        int rc = 1;
        VatrLexResult lex = vatr_lex(src, len, arena);
        VatrParseResult par = vatr_parse(lex.tokens, lex.token_count, arena);
        if (!par.error_count && par.program) {
            VatrTypeOptions topts;
            memset(&topts, 0, sizeof(topts));
            topts.relax_types = relax_types;
            VatrHir hir = vatr_hir_build(par.program, arena, &topts);
            for (size_t i = 0; i < hir.types.error_count; ++i)
                print_error(&hir.types.errors[i]);
            if (hir.types.error_count == 0) {
                VatrError cerr;
                char *ir = vatr_codegen_to_ir_string(&hir, &cerr);
                if (ir) {
                    fputs(ir, stdout);
                    free(ir);
                    rc = 0;
                } else {
                    print_error(&cerr);
                }
            }
        }
        vatr_arena_destroy(arena);
        free(src);
        return rc;
    }

    if (emit_cuda) {
        size_t len = 0;
        char *src = read_whole_file(path, &len);
        if (!src) {
            VatrError e;
            vatr_error_set(&e, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                           "cannot open file '%s'", path);
            print_error(&e);
            return 1;
        }
        char prefix[1024];
        if (out_path) {
            snprintf(prefix, sizeof(prefix), "%s", out_path);
        } else {
            derive_prefix(path, prefix, sizeof(prefix));
        }
        int rc = emit_cuda_files(src, len, prefix, relax_types);
        free(src);
        return rc;
    }

    if (backend_vm) {
        size_t len = 0;
        char *src = read_whole_file(path, &len);
        if (!src) {
            VatrError e;
            vatr_error_set(&e, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                           "cannot open file '%s'", path);
            print_error(&e);
            return 1;
        }
        char bc_path[2048];
        if (out_path) {
            snprintf(bc_path, sizeof(bc_path), "%s", out_path);
        } else {
            char prefix[1024];
            derive_prefix(path, prefix, sizeof(prefix));
            snprintf(bc_path, sizeof(bc_path), "%s.vatbc", prefix);
        }
        int rc = compile_to_bc(path, src, len, bc_path, relax_types);
        free(src);
        return rc;
    }

    if (!out_path) {
        fprintf(stderr, "compile mode requires -o <output>\n");
        print_usage(argv[0]);
        return 2;
    }
    size_t len = 0;
    char *src = read_whole_file(path, &len);
    if (!src) {
        VatrError e;
        vatr_error_set(&e, VATR_ERR_IO_OPEN_FAILED, 0, 0,
                       "cannot open file '%s'", path);
        print_error(&e);
        return 1;
    }
    int rc = compile(path, src, len, out_path, emit_object, relax_types);
    free(src);
    return rc;
}
