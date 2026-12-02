#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        g_checks++;                                                       \
        if (!(cond)) {                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                 \
        }                                                                 \
    } while (0)

#define CHECK_EQ(a, b)                                                          \
    do {                                                                        \
        long _a = (long)(a), _b = (long)(b);                                    \
        g_checks++;                                                             \
        if (_a != _b) {                                                         \
            fprintf(stderr, "FAIL %s:%d: %s==%ld but %s==%ld\n",                \
                    __FILE__, __LINE__, #a, _a, #b, _b);                        \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

/* Run a command, return its exit status (via waitpid) or -1 on spawn error. */
static int run_cmd(const char *const argv[], int silent) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (silent) {
            freopen("/dev/null", "w", stdout);
            freopen("/dev/null", "w", stderr);
        }
        execv(argv[0], (char *const *)argv);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

/* Compile a fixture to an executable in tmp_dir; returns the exe path into
 * `out` (caller frees) or NULL on failure. */
static char *compile_exe(const char *vatricc, const char *fixtures,
                         const char *name, const char *tmp_dir) {
    char src[1024], exe[1024];
    snprintf(src, sizeof(src), "%s/%s.vatr", fixtures, name);
    snprintf(exe, sizeof(exe), "%s/%s_exe", tmp_dir, name);
    const char *argv[] = {vatricc, src, "-o", exe, NULL};
    int rc = run_cmd(argv, 1);
    if (rc != 0) return NULL;
    return strdup(exe);
}

/* Compile + run a fixture; expect the given exit status. */
static void expect_run(const char *vatricc, const char *fixtures,
                       const char *name, const char *tmp_dir, int expected) {
    char *exe = compile_exe(vatricc, fixtures, name, tmp_dir);
    if (!exe) {
        CHECK(0); /* compile failed */
        return;
    }
    const char *argv[] = {exe, NULL};
    int rc = run_cmd(argv, 1);
    CHECK_EQ(rc, expected);
    free(exe);
}

/* Compile the layout fixture to an object, link the C driver, run it. */
static void layout_check(const char *vatricc, const char *fixtures,
                         const char *tmp_dir) {
    char src[1024], obj[1024], csrc[1024], driver[1024];
    snprintf(src, sizeof(src), "%s/layout.vatr", fixtures);
    snprintf(obj, sizeof(obj), "%s/layout.o", tmp_dir);
    snprintf(csrc, sizeof(csrc), "%s/layout_check.c", fixtures);
    snprintf(driver, sizeof(driver), "%s/layout_check", tmp_dir);

    const char *cargs[] = {vatricc, src, "-emit-obj", "-o", obj, NULL};
    CHECK_EQ(run_cmd(cargs, 1), 0);

    const char *cc[] = {"/usr/bin/cc", csrc, obj, "-o", driver, NULL};
    CHECK_EQ(run_cmd(cc, 1), 0);

    const char *run[] = {driver, NULL};
    CHECK_EQ(run_cmd(run, 0), 0); /* print LAYOUT OK on success */
}

/* Negative test: a fixture with a type error must fail to compile. */
static void expect_compile_fail(const char *vatricc, const char *fixtures,
                                const char *name, const char *tmp_dir) {
    char src[1024], exe[1024];
    snprintf(src, sizeof(src), "%s/%s.vatr", fixtures, name);
    snprintf(exe, sizeof(exe), "%s/%s_bad_exe", tmp_dir, name);
    const char *argv[] = {vatricc, src, "-o", exe, NULL};
    int rc = run_cmd(argv, 1);
    CHECK(rc != 0);
}

/* --relax-types fixture: compiles+passes under the flag, fails without it. */
static void relax_widen_check(const char *vatricc, const char *fixtures,
                              const char *tmp_dir) {
    char src[1024], exe[1024];
    snprintf(src, sizeof(src), "%s/relax_widen.vatr", fixtures);
    snprintf(exe, sizeof(exe), "%s/relax_widen_exe", tmp_dir);

    /* must fail to compile in strict mode (implicit widening rejected) */
    const char *strict[] = {vatricc, src, "-o", exe, NULL};
    CHECK(run_cmd(strict, 1) != 0);

    /* must compile and run under --relax-types */
    const char *relax[] = {vatricc, src, "--relax-types", "-o", exe, NULL};
    CHECK_EQ(run_cmd(relax, 1), 0);
    const char *run[] = {exe, NULL};
    CHECK_EQ(run_cmd(run, 1), 0);
}

/* Capture a command's stdout into `buf` (caller frees). Returns exit status. */
static int run_cmd_out(const char *const argv[], char **buf) {
    int fds[2];
    if (pipe(fds) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return -1; }
    if (pid == 0) {
        dup2(fds[1], 1);
        close(fds[0]);
        close(fds[1]);
        execv(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(fds[1]);
    size_t cap = 4096, len = 0;
    char *acc = malloc(cap);
    if (!acc) { close(fds[0]); return -1; }
    for (;;) {
        if (len + 1 >= cap) { cap *= 2; acc = realloc(acc, cap); }
        ssize_t r = read(fds[0], acc + len, cap - len - 1);
        if (r <= 0) break;
        len += (size_t)r;
    }
    close(fds[0]);
    acc[len] = '\0';
    *buf = acc;
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

/* Capture a command's stderr into `buf` (caller frees). Returns exit status. */
static int run_cmd_err(const char *const argv[], char **buf) {
    int fds[2];
    if (pipe(fds) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return -1; }
    if (pid == 0) {
        dup2(fds[1], 2);
        close(fds[0]);
        close(fds[1]);
        execv(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(fds[1]);
    size_t cap = 4096, len = 0;
    char *acc = malloc(cap);
    if (!acc) { close(fds[0]); return -1; }
    for (;;) {
        if (len + 1 >= cap) { cap *= 2; acc = realloc(acc, cap); }
        ssize_t r = read(fds[0], acc + len, cap - len - 1);
        if (r <= 0) break;
        len += (size_t)r;
    }
    close(fds[0]);
    acc[len] = '\0';
    *buf = acc;
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

/* Task B IR marker check: the emitted LLVM IR must retain the parallel
 * semantics -- pthread_create/pthread_join calls and generated workers. */
static void ir_parallel_marker_check(const char *vatricc, const char *fixtures) {
    char src[1024];
    snprintf(src, sizeof(src), "%s/pf_sum.vatr", fixtures);
    const char *args[] = {vatricc, src, "-emit-llvm", NULL};
    char *ir = NULL;
    CHECK_EQ(run_cmd_out(args, &ir), 0);
    CHECK(ir && strstr(ir, "pthread_create"));
    CHECK(ir && strstr(ir, "pthread_join"));
    CHECK(ir && strstr(ir, "__vatr_pf_"));
    free(ir);
}

/* Read a whole file into a malloc'd NUL-terminated string (NULL on error). */
static char *read_whole(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    char *b = malloc((size_t)sz + 1);
    if (!b) { fclose(f); return NULL; }
    size_t n = fread(b, 1, (size_t)sz, f);
    fclose(f);
    b[n] = '\0';
    return b;
}

/* Task 6: --emit-cuda must generate a .cu file (__global__ + thread-index
 * mapping + boundary check) and a host skeleton (cudaMalloc/cudaMemcpy/
 * <<<>>>/cudaDeviceSynchronize/cudaFree). No GPU is needed; we only verify
 * the generated source. */
static void cuda_emit_check(const char *vatricc, const char *fixtures,
                            const char *tmp_dir) {
    /* vector add */
    {
        char src[2048], prefix[2048], cu[4096], host[4096];
        snprintf(src, sizeof(src), "%s/cuda_vec_add.vatr", fixtures);
        snprintf(prefix, sizeof(prefix), "%s/cu_va", tmp_dir);
        snprintf(cu, sizeof(cu), "%s.cu", prefix);
        snprintf(host, sizeof(host), "%s_host.c", prefix);
        const char *args[] = {vatricc, src, "--emit-cuda", "-o", prefix, NULL};
        CHECK_EQ(run_cmd(args, 1), 0);
        char *c = read_whole(cu), *h = read_whole(host);
        CHECK(c && strstr(c, "__global__ void vec_add"));
        CHECK(c && strstr(c, "blockIdx.x"));
        CHECK(c && strstr(c, "threadIdx.x"));
        CHECK(c && strstr(c, "if (i < (n))"));
        CHECK(c && strstr(c, "b[i] = (a[i] * 2.0)"));
        CHECK(h && strstr(h, "cudaMalloc"));
        CHECK(h && strstr(h, "cudaMemcpy"));
        CHECK(h && strstr(h, "cudaMemcpyHostToDevice"));
        CHECK(h && strstr(h, "vec_add<<<grid, block>>>"));
        CHECK(h && strstr(h, "cudaDeviceSynchronize"));
        CHECK(h && strstr(h, "cudaMemcpyDeviceToHost"));
        CHECK(h && strstr(h, "cudaFree"));
        free(c);
        free(h);
    }
    /* vector scale */
    {
        char src[2048], prefix[2048], cu[4096], host[4096];
        snprintf(src, sizeof(src), "%s/cuda_vec_scale.vatr", fixtures);
        snprintf(prefix, sizeof(prefix), "%s/cu_vs", tmp_dir);
        snprintf(cu, sizeof(cu), "%s.cu", prefix);
        snprintf(host, sizeof(host), "%s_host.c", prefix);
        const char *args[] = {vatricc, src, "--emit-cuda", "-o", prefix, NULL};
        CHECK_EQ(run_cmd(args, 1), 0);
        char *c = read_whole(cu), *h = read_whole(host);
        CHECK(c && strstr(c, "__global__ void vec_scale"));
        CHECK(c && strstr(c, "dst[i] = (src[i] * s)"));
        CHECK(h && strstr(h, "vec_scale<<<grid, block>>>"));
        CHECK(h && strstr(h, "cudaMalloc((void**)&d_src"));
        CHECK(h && strstr(h, "cudaMalloc((void**)&d_dst"));
        CHECK(h && strstr(h, "cudaMemcpy(dst, d_dst"));
        free(c);
        free(h);
    }
}

/* Syntax-check generated CUDA/host source with a host C++ compiler and a
 * minimal cuda_runtime shim (no GPU/nvcc needed). The kernel launch
 * `<<<grid, block>>>` is the only CUDA-only construct in the host file; it is
 * elided so a plain g++ can validate the surrounding C syntax. */
/* Elide the CUDA launch `<<<grid, block>>>` so a plain C++ compiler can
 * syntax-check the host skeleton. Returns a malloc'd transformed copy. */
static char *elide_cuda_launch(const char *src) {
    static const char *needle = "<<<grid, block>>>";
    size_t nl = strlen(needle);
    size_t len = strlen(src);
    char *out = malloc(len + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < len;) {
        if (i + nl <= len && memcmp(src + i, needle, nl) == 0) {
            i += nl; /* skip */
            continue;
        }
        out[o++] = src[i++];
    }
    out[o] = '\0';
    return out;
}

static void cuda_syntax_check(const char *vatricc, const char *fixtures,
                              const char *tmp_dir) {
    char shimdir[2048], shim[4096];
    snprintf(shimdir, sizeof(shimdir), "%s/cuda_shim", tmp_dir);
    snprintf(shim, sizeof(shim), "%s/cuda_runtime.h", shimdir);
    mkdir(shimdir, 0755);
    FILE *f = fopen(shim, "wb");
    CHECK(f != NULL);
    if (f) {
        fputs("#ifndef SHIM_CUDA_RUNTIME_H\n"
              "#define SHIM_CUDA_RUNTIME_H\n"
              "#include <stddef.h>\n"
              "#define __global__\n"
              "#define __host__\n"
              "#define __device__\n"
              "typedef struct { unsigned int x, y, z; } dim3;\n"
              "static dim3 blockIdx, blockDim, threadIdx;\n"
              "typedef int cudaError_t;\n"
              "typedef enum { cudaMemcpyHostToDevice = 0,\n"
              "               cudaMemcpyDeviceToHost = 1 } cudaMemcpyKind;\n"
              "static inline cudaError_t cudaMalloc(void **p, size_t s) "
              "{ (void)s; *p = 0; return 0; }\n"
              "static inline cudaError_t cudaFree(void *p) { (void)p; return 0; }\n"
              "static inline cudaError_t cudaMemcpy(void *d, const void *s,\n"
              "    size_t n, cudaMemcpyKind k) "
              "{ (void)d; (void)s; (void)n; (void)k; return 0; }\n"
              "static inline cudaError_t cudaDeviceSynchronize(void) "
              "{ return 0; }\n"
              "#endif\n", f);
        fclose(f);
    }

    /* vector add: syntax-check both generated files */
    {
        char src[2048], prefix[2048], cu[4096], host[4096];
        snprintf(src, sizeof(src), "%s/cuda_vec_add.vatr", fixtures);
        snprintf(prefix, sizeof(prefix), "%s/cu_va2", tmp_dir);
        snprintf(cu, sizeof(cu), "%s.cu", prefix);
        snprintf(host, sizeof(host), "%s_host.c", prefix);
        const char *args[] = {vatricc, src, "--emit-cuda", "-o", prefix, NULL};
        CHECK_EQ(run_cmd(args, 1), 0);

        /* kernel: g++ -fsyntax-only with the shim (absolute path for execv) */
        const char *cc[] = {"/usr/bin/g++", "-fsyntax-only", "-I", shimdir,
                            cu, NULL};
        CHECK_EQ(run_cmd(cc, 1), 0);

        /* host: elide launch, then syntax-check */
        char *hc = read_whole(host);
        CHECK(hc != NULL);
        if (hc) {
            char *tr = elide_cuda_launch(hc);
            CHECK(tr != NULL);
            char host_cpp[4096];
            snprintf(host_cpp, sizeof(host_cpp), "%s_host.cpp", prefix);
            FILE *w = fopen(host_cpp, "wb");
            CHECK(w != NULL);
            if (w) {
                fputs(tr ? tr : hc, w);
                fclose(w);
            }
            const char *cc2[] = {"/usr/bin/g++", "-fsyntax-only", "-I",
                                 shimdir, host_cpp, NULL};
            CHECK_EQ(run_cmd(cc2, 1), 0);
            free(tr);
            free(hc);
        }
    }
}

/* Task B perf smoke test: compile pf_perf.vatr to an object, link the C
 * driver that allocates 10M elements and compares parallel_fill against a
 * serial baseline (correctness + multicore speedup). */
static void parallel_perf_check(const char *vatricc, const char *fixtures,
                                const char *tmp_dir) {
    char src[1024], obj[1024], csrc[1024], driver[1024];
    snprintf(src, sizeof(src), "%s/pf_perf.vatr", fixtures);
    snprintf(obj, sizeof(obj), "%s/pf_perf.o", tmp_dir);
    snprintf(csrc, sizeof(csrc), "%s/pf_perf_check.c", fixtures);
    snprintf(driver, sizeof(driver), "%s/pf_perf_check", tmp_dir);

    const char *cargs[] = {vatricc, src, "-emit-obj", "-o", obj, NULL};
    CHECK_EQ(run_cmd(cargs, 1), 0);

    const char *cc[] = {"/usr/bin/cc", csrc, obj, "-lpthread", "-o", driver,
                        NULL};
    CHECK_EQ(run_cmd(cc, 1), 0);

    const char *run[] = {driver, NULL};
    CHECK_EQ(run_cmd(run, 0), 0); /* prints timings, 0 = correct + speedup */
}

/* Task 7: VM backend. Compile fixtures to .vatbc with --backend=vm, run them
 * with vatrvm, and compare exit codes against the native (LLVM) backend. */
/* Task 8: FFI + string + heap consistency. Compile a fixture with both the
 * AOT and VM backends, run each, and assert they print the same stdout and
 * agree on the exit status. */
static void ffi_run_pair(const char *vatricc, const char *vatrvm,
                         const char *fixtures, const char *tmp_dir,
                         const char *name, const char *want_out,
                         int want_exit) {
    char src[1024], bc[1024], exe[1024];
    snprintf(src, sizeof(src), "%s/%s.vatr", fixtures, name);
    snprintf(bc, sizeof(bc), "%s/%s.vatbc", tmp_dir, name);
    snprintf(exe, sizeof(exe), "%s/%s_exe", tmp_dir, name);

    const char *cbc[] = {vatricc, src, "--backend=vm", "-o", bc, NULL};
    CHECK_EQ(run_cmd(cbc, 1), 0);
    char *vout = NULL;
    const char *runvm[] = {vatrvm, bc, NULL};
    int vexit = run_cmd_out(runvm, &vout);
    CHECK_EQ(vexit, want_exit);
    CHECK(vout && strcmp(vout, want_out) == 0);

    const char *cbin[] = {vatricc, src, "-o", exe, NULL};
    CHECK_EQ(run_cmd(cbin, 1), 0);
    char *aout = NULL;
    const char *runbin[] = {exe, NULL};
    int aexit = run_cmd_out(runbin, &aout);
    CHECK_EQ(aexit, want_exit);
    CHECK(aout && strcmp(aout, want_out) == 0);

    free(vout);
    free(aout);
}

static void vm_backend_check(const char *vatricc, const char *vatrvm,
                             const char *fixtures, const char *tmp_dir) {
    char src[1024], bc[1024], exe[1024];

    /* 1) fact(7)=5040: native exit == VM exit == 176 (5040 & 0xFF) */
    snprintf(src, sizeof(src), "%s/vm_fact.vatr", fixtures);
    snprintf(bc, sizeof(bc), "%s/vm_fact.vatbc", tmp_dir);
    const char *cbc[] = {vatricc, src, "--backend=vm", "-o", bc, NULL};
    CHECK_EQ(run_cmd(cbc, 1), 0);
    const char *runvm[] = {vatrvm, bc, NULL};
    CHECK_EQ(run_cmd(runvm, 1), 176);
    snprintf(exe, sizeof(exe), "%s/vm_fact_exe", tmp_dir);
    const char *cbin[] = {vatricc, src, "-o", exe, NULL};
    CHECK_EQ(run_cmd(cbin, 1), 0);
    const char *runbin[] = {exe, NULL};
    CHECK_EQ(run_cmd(runbin, 1), 176);

    /* 2) while + for loops: VM exit == 45 */
    snprintf(src, sizeof(src), "%s/vm_loop.vatr", fixtures);
    snprintf(bc, sizeof(bc), "%s/vm_loop.vatbc", tmp_dir);
    const char *cbc2[] = {vatricc, src, "--backend=vm", "-o", bc, NULL};
    CHECK_EQ(run_cmd(cbc2, 1), 0);
    const char *runvm2[] = {vatrvm, bc, NULL};
    CHECK_EQ(run_cmd(runvm2, 1), 45);

    /* 3) --trace prints a per-instruction line to stderr */
    {
        char *trace = NULL;
        const char *t[] = {vatrvm, "--trace", bc, NULL};
        CHECK_EQ(run_cmd_err(t, &trace), 45);
        CHECK(trace && strstr(trace, "[PC: 0x") != NULL);
        CHECK(trace && strstr(trace, "Opcode:") != NULL);
        free(trace);
    }

    /* 4) unsupported constructs must fail at compile time */
    snprintf(src, sizeof(src), "%s/pf_sum.vatr", fixtures);  /* parallel_for */
    const char *rej[] = {vatricc, src, "--backend=vm", "-o", bc, NULL};
    CHECK(run_cmd(rej, 1) != 0);
    snprintf(src, sizeof(src), "%s/layout.vatr", fixtures);  /* struct */
    const char *rej2[] = {vatricc, src, "--backend=vm", "-o", bc, NULL};
    CHECK(run_cmd(rej2, 1) != 0);

    /* 5) runtime error: integer division by zero => exit 2 + message */
    snprintf(src, sizeof(src), "%s/vm_divzero.vatr", fixtures);
    snprintf(bc, sizeof(bc), "%s/vm_divzero.vatbc", tmp_dir);
    const char *cdz[] = {vatricc, src, "--backend=vm", "-o", bc, NULL};
    CHECK_EQ(run_cmd(cdz, 1), 0);
    {
        char *err = NULL;
        const char *rdz[] = {vatrvm, bc, NULL};
        CHECK_EQ(run_cmd_err(rdz, &err), 2);
        CHECK(err && strstr(err, "VM Runtime Error") != NULL);
        free(err);
    }

    /* 6) malformed bytecode => load error, exit 3 (no SEGV) */
    {
        char mb[1024];
        snprintf(mb, sizeof(mb), "%s/malformed.vatbc", tmp_dir);
        FILE *f = fopen(mb, "wb");
        if (f) {
            fwrite("VBC\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
                   "\x00\x00\x00\x00\x00\x00\xff", 1, 20, f);
            fclose(f);
        }
        char *err = NULL;
        const char *rm[] = {vatrvm, mb, NULL};
        CHECK_EQ(run_cmd_err(rm, &err), 3);
        CHECK(err && strstr(err, "VM") != NULL);
        free(err);
    }

    /* 7) FFI string literal: AOT and VM both print the string, exit 0 */
    ffi_run_pair(vatricc, vatrvm, fixtures, tmp_dir, "ffi_string",
                 "Hello from Vatric!\n", 0);

    /* 8) FFI heap: malloc + index store/load + free, AOT and VM agree */
    ffi_run_pair(vatricc, vatrvm, fixtures, tmp_dir, "ffi_heap",
                 "ABC\n", 0);

    /* 8b) address-of + deref + __vatr_print builtin, AOT and VM agree */
    ffi_run_pair(vatricc, vatrvm, fixtures, tmp_dir, "ffi_addr",
                 "via __vatr_print\n", 0);

    /* 9) out-of-bounds deref: VM reports a Runtime Error (exit 2) and never
     * segfaults (run_cmd_out would return 128+SIGSEGV on a host crash). */
    {
        char src[1024], bc[1024];
        snprintf(src, sizeof(src), "%s/ffi_oob.vatr", fixtures);
        snprintf(bc, sizeof(bc), "%s/ffi_oob.vatbc", tmp_dir);
        const char *coob[] = {vatricc, src, "--backend=vm", "-o", bc, NULL};
        CHECK_EQ(run_cmd(coob, 1), 0);
        char *err = NULL;
        const char *roob[] = {vatrvm, bc, NULL};
        CHECK_EQ(run_cmd_err(roob, &err), 2);
        CHECK(err && strstr(err, "VM Runtime Error") != NULL);
        CHECK(err && strstr(err, "out of bounds") != NULL);
        free(err);
    }

    /* 10) Enums with payloads + pattern matching (multi-payload variants):
     * both AOT and VM compute 159 and print the same line. */
    ffi_run_pair(vatricc, vatrvm, fixtures, tmp_dir, "enum_match",
                 "enum_match done\n", 159);
}

/* Task 10: multi-file modules. Four anti-cheat assertions:
 *  1) --dump-ast indentation grows with nesting (match < while < if).
 *  2) vec_dyn.vatr builds a VecInt dynamically; an independent C verifier
 *     checks the true sum (no hardcoded answer in Vatric).
 *  3) vatrvm --trace on an enum fixture shows NEW_ENUM/GET_PAYLOAD/STORE/
 *     LOAD and a fluctuating stack pointer (real push/pop).
 *  4) module/main.vatr imports types.vatr + math.vatr; both AOT and VM
 *     compute 40 and print "module cross done". */
static void module_check(const char *vatricc, const char *vatrvm,
                         const char *fixtures, const char *tmp_dir) {
    char src[1024];

    /* 1) AST nesting depth: match < while < if indentation */
    snprintf(src, sizeof(src), "%s/ast_depth.vatr", fixtures);
    {
        const char *d[] = {vatricc, "--dump-ast", src, NULL};
        char *out = NULL;
        CHECK_EQ(run_cmd_out(d, &out), 0);
        CHECK(out != NULL);
        if (out) {
            int m_ind = -1, w_ind = -1, i_ind = -1;
            char *line = out;
            while (line && *line) {
                char *nl = strchr(line, '\n');
                if (nl) *nl = '\0';
                size_t l = strlen(line);
                if (l > 0) {
                    const char *p = line;
                    while (*p == ' ') p++;
                    int ind = (int)(p - line);
                    if (m_ind < 0 && strcmp(p, "match") == 0) m_ind = ind;
                    else if (w_ind < 0 && strcmp(p, "while") == 0) w_ind = ind;
                    else if (i_ind < 0 && strcmp(p, "if") == 0) i_ind = ind;
                }
                line = nl ? nl + 1 : NULL;
            }
            CHECK(m_ind >= 0 && w_ind >= 0 && i_ind >= 0);
            CHECK(m_ind < w_ind && w_ind < i_ind);
            free(out);
        }
    }

    /* 2) VecInt dynamic build + independent C verifier */
    snprintf(src, sizeof(src), "%s/vec_dyn.vatr", fixtures);
    {
        char obj[1024], csrc[1024], driver[1024];
        snprintf(obj, sizeof(obj), "%s/vec_dyn.o", tmp_dir);
        snprintf(csrc, sizeof(csrc), "%s/vec_dyn_check.c", fixtures);
        snprintf(driver, sizeof(driver), "%s/vec_dyn_check", tmp_dir);
        const char *co[] = {vatricc, src, "-emit-obj", "-o", obj, NULL};
        CHECK_EQ(run_cmd(co, 1), 0);
        const char *cc[] = {"/usr/bin/cc", csrc, obj, "-o", driver, NULL};
        CHECK_EQ(run_cmd(cc, 1), 0);
        char *vout = NULL;
        const char *run[] = {driver, NULL};
        CHECK_EQ(run_cmd_out(run, &vout), 0);
        CHECK(vout && strstr(vout, "VEC_OK") != NULL);
        free(vout);
    }

    /* 3) VM trace: enum ops present + SP fluctuates */
    snprintf(src, sizeof(src), "%s/enum_match.vatr", fixtures);
    {
        char bc[1024];
        snprintf(bc, sizeof(bc), "%s/em_trace.vatbc", tmp_dir);
        const char *co[] = {vatricc, src, "--backend=vm", "-o", bc, NULL};
        CHECK_EQ(run_cmd(co, 1), 0);
        char *tr = NULL;
        const char *rt[] = {vatrvm, "--trace", bc, NULL};
        CHECK_EQ(run_cmd_err(rt, &tr), 159);
        CHECK(tr != NULL);
        if (tr) {
            CHECK(strstr(tr, "Opcode: NEW_ENUM") != NULL);
            CHECK(strstr(tr, "Opcode: GET_PAYLOAD") != NULL);
            CHECK(strstr(tr, "Opcode: STORE") != NULL);
            CHECK(strstr(tr, "Opcode: LOAD") != NULL);
            int sp_seen[4096];
            memset(sp_seen, 0, sizeof(sp_seen));
            int distinct = 0, found = 0;
            char *q = tr;
            while ((q = strstr(q, "SP: ")) != NULL) {
                int v = atoi(q + 4);
                if (v >= 0 && v < 4096) {
                    if (!sp_seen[v]) { sp_seen[v] = 1; distinct++; }
                    found = 1;
                }
                q += 4;
            }
            CHECK(found && distinct >= 2);
            free(tr);
        }
    }

    /* 4) cross-module: types.vatr + math.vatr + main.vatr, AOT and VM agree */
    snprintf(src, sizeof(src), "%s/module/main.vatr", fixtures);
    {
        char bc[1024], exe[1024];
        snprintf(bc, sizeof(bc), "%s/mod_cross.vatbc", tmp_dir);
        snprintf(exe, sizeof(exe), "%s/mod_cross_exe", tmp_dir);
        const char *cvm[] = {vatricc, src, "--backend=vm", "-o", bc, NULL};
        CHECK_EQ(run_cmd(cvm, 1), 0);
        char *vout = NULL;
        const char *rv[] = {vatrvm, bc, NULL};
        CHECK_EQ(run_cmd_out(rv, &vout), 40);
        CHECK(vout && strcmp(vout, "module cross done\n") == 0);
        const char *cb[] = {vatricc, src, "-o", exe, NULL};
        CHECK_EQ(run_cmd(cb, 1), 0);
        char *aout = NULL;
        const char *rb[] = {exe, NULL};
        CHECK_EQ(run_cmd_out(rb, &aout), 40);
        CHECK(aout && strcmp(aout, "module cross done\n") == 0);
        free(vout);
        free(aout);
    }
}

/* Task 11: dogfooding lexer. Compile lexer.vatr, run it on sample.vatr
 * (via VATR_SAMPLE env), and assert it tokenises the source correctly. */
static void lexer_check(const char *vatricc, const char *fixtures,
                        const char *tmp_dir) {
    char src[1024], sample[1024], exe[1024];
    snprintf(src, sizeof(src), "%s/lexer.vatr", fixtures);
    snprintf(sample, sizeof(sample), "%s/sample.vatr", fixtures);
    snprintf(exe, sizeof(exe), "%s/lexer_exe", tmp_dir);

    const char *co[] = {vatricc, src, "-o", exe, NULL};
    CHECK_EQ(run_cmd(co, 1), 0);

    setenv("VATR_SAMPLE", sample, 1);
    char *out = NULL;
    const char *run[] = {exe, NULL};
    CHECK_EQ(run_cmd_out(run, &out), 0);
    CHECK(out != NULL);
    if (out) {
        CHECK(strstr(out, "IDENT(main)") != NULL);
        CHECK(strstr(out, "NUMBER(42)") != NULL);
        CHECK(strstr(out, "KEYWORD(var)") != NULL);
        CHECK(strstr(out, "KEYWORD(public)") != NULL);
        CHECK(strstr(out, "EOF()") != NULL);
        free(out);
    }
    unsetenv("VATR_SAMPLE");
}

/* Task 12: language self-improvement features.
 * - char_break: character literals (' ', '\n', '\0') + break/continue.
 * - enum_firstclass: enum as struct field / array element, enum == comparison,
 *   and a self-referential struct (Node { Node* next; }).
 * - relax_binary: --relax-types widens a u8 array element in i64 arithmetic
 *   (strict mode rejects it). */
static void task12_check(const char *vatricc, const char *fixtures,
                         const char *tmp_dir) {
    /* character literals + break/continue */
    expect_run(vatricc, fixtures, "char_break", tmp_dir, 19);

    /* enum first-class + self-referential struct */
    expect_run(vatricc, fixtures, "enum_firstclass", tmp_dir, 23);

    /* mixed-width binary widening under --relax-types */
    char src[1024], exe[1024];
    snprintf(src, sizeof(src), "%s/relax_binary.vatr", fixtures);
    snprintf(exe, sizeof(exe), "%s/relax_binary_exe", tmp_dir);
    const char *strict[] = {vatricc, src, "-o", exe, NULL};
    CHECK(run_cmd(strict, 1) != 0); /* strict mode must reject */
    const char *relax[] = {vatricc, src, "--relax-types", "-o", exe, NULL};
    CHECK_EQ(run_cmd(relax, 1), 0);
    const char *run[] = {exe, NULL};
    CHECK_EQ(run_cmd(run, 1), 0);
}

/* Task 13: dogfooding parser (std/parser). Compiles std/parser/main.vatr,
 * runs it, and asserts the AST nesting proves real precedence climbing:
 *   - 1 + 2 * 3  ->  Binary(1 + Binary(2 * 3))   (* binds tighter than +)
 *   - (1 + 2) * 3 -> Binary(Binary(1 + 2) * 3)   (parens override precedence)
 * plus function-declaration parsing and syntax-error recovery. */
static void parser_check(const char *vatricc, const char *src_root,
                         const char *tmp_dir) {
    char src[1024], exe[1024];
    snprintf(src, sizeof(src), "%s/std/parser/main.vatr", src_root);
    snprintf(exe, sizeof(exe), "%s/parser_exe", tmp_dir);

    const char *co[] = {vatricc, src, "-o", exe, NULL};
    CHECK_EQ(run_cmd(co, 1), 0);

    char *out = NULL;
    const char *run[] = {exe, NULL};
    CHECK_EQ(run_cmd_out(run, &out), 0);
    CHECK(out != NULL);
    if (!out) return;

    /* T1 precedence: 1 + 2 * 3 must nest the multiplication on the right. */
    CHECK(strstr(out, "VarDecl(x, Binary( IntLit(1) + "
                       "Binary( IntLit(2) * IntLit(3) ) ))") != NULL);
    /* T2 left-associativity: 1 + 2 + 3 groups left. */
    CHECK(strstr(out, "Binary( Binary( IntLit(1) + IntLit(2) ) + IntLit(3) )")
        != NULL);
    /* T4 parentheses override precedence: (1 + 2) * 3 nests the addition. */
    CHECK(strstr(out, "VarDecl(b, Binary( Binary( IntLit(1) + IntLit(2) ) * "
                       "IntLit(3) ))") != NULL);
    /* T5 function declaration with params + body. */
    CHECK(strstr(out, "FuncDecl(add params[int a, int b] body[Return("
                       "Binary( Var(a) + Var(b) ))])") != NULL);
    /* T6 error recovery: `var z = ;` reports a line-1 error, no crash. */
    CHECK(strstr(out, "PARSE ERROR line 1") != NULL);
    CHECK(strstr(out, "expected expression (found ';')") != NULL);
    free(out);
}

/* Task 14: dogfooding codegen (std/codegen). Compiles std/codegen/main.vatr
 * (the Vatric-written compiler), runs it to emit a .vatbc for
 * `var a = 1 + 2 * 3; return a;`, then executes that bytecode on the C
 * `vatrvm`. Exit code 7 proves the whole loop is real:
 *   Vatric source -> Lexer -> Parser (AST) -> Codegen (VBC) -> vatrvm -> 7. */
static void codegen_check(const char *vatricc, const char *vatrvm,
                          const char *src_root, const char *tmp_dir) {
    char src[1024], compiler[1024], vatbc[1024];
    snprintf(src, sizeof(src), "%s/std/codegen/main.vatr", src_root);
    snprintf(compiler, sizeof(compiler), "%s/vcodegen", tmp_dir);
    snprintf(vatbc, sizeof(vatbc), "%s/test.vatbc", tmp_dir);

    /* compile the Vatric-written compiler */
    const char *co[] = {vatricc, src, "-o", compiler, NULL};
    CHECK_EQ(run_cmd(co, 1), 0);

    /* run it to emit bytecode (VATR_OUT supplies the filename without argv;
     * VATR_SRC_ROOT lets the driver chdir so its relative module imports
     * resolve regardless of the harness CWD) */
    setenv("VATR_SRC_ROOT", src_root, 1);
    setenv("VATR_OUT", vatbc, 1);
    const char *gen[] = {compiler, NULL};
    CHECK_EQ(run_cmd(gen, 1), 0);
    unsetenv("VATR_OUT");

    /* the .vatbc must exist and be non-trivial */
    struct stat st;
    CHECK(stat(vatbc, &st) == 0);
    CHECK(st.st_size > 40); /* header + 44 bytes of code + func record */

    /* execute the emitted bytecode on the C interpreter: exit 7 = 1 + 2 * 3 */
    const char *run[] = {vatrvm, vatbc, NULL};
    CHECK_EQ(run_cmd(run, 1), 7);

    /* backpatching: a while loop summing 0+1+2+3+4 must exit 10. This proves
     * the JZ (exit) and JMP (loop-back) operands are patched correctly. */
    setenv("VATR_SRC",
           "func main() { var s = 0; var i = 0; "
           "while (i < 5) { s = s + i; i = i + 1; } return s; }", 1);
    snprintf(vatbc, sizeof(vatbc), "%s/while.vatbc", tmp_dir);
    setenv("VATR_OUT", vatbc, 1);
    CHECK_EQ(run_cmd(gen, 1), 0);
    const char *runw[] = {vatrvm, vatbc, NULL};
    CHECK_EQ(run_cmd(runw, 1), 10);

    /* backpatching: if/else selecting the max of 3 and 7 must exit 7. */
    setenv("VATR_SRC",
           "func main() { var a = 3; var b = 7; var m = 0; "
           "if (a < b) { m = b; } else { m = a; } return m; }", 1);
    snprintf(vatbc, sizeof(vatbc), "%s/ifelse.vatbc", tmp_dir);
    setenv("VATR_OUT", vatbc, 1);
    CHECK_EQ(run_cmd(gen, 1), 0);
    const char *rune[] = {vatrvm, vatbc, NULL};
    CHECK_EQ(run_cmd(rune, 1), 7);

    /* multi-function + break: add/mul/main call each other; a while loop with
     * an early `break` sums mul(i,2) for i=0..4 -> 0+2+4+6+8 = 20. Exercises
     * CALL func_idx resolution, cross-function calls, and break backpatching
     * all at once. */
    setenv("VATR_SRC",
           "func add(i64 a, i64 b) { return a + b; } "
           "func mul(i64 a, i64 b) { return a * b; } "
           "func main() { var sum = 0; var i = 0; "
           "while (i < 10) { if (i == 5) { break; } "
           "sum = add(sum, mul(i, 2)); i = i + 1; } return sum; }", 1);
    snprintf(vatbc, sizeof(vatbc), "%s/three.vatbc", tmp_dir);
    setenv("VATR_OUT", vatbc, 1);
    CHECK_EQ(run_cmd(gen, 1), 0);
    const char *run3[] = {vatrvm, vatbc, NULL};
    CHECK_EQ(run_cmd(run3, 1), 20);
    unsetenv("VATR_SRC");
    unsetenv("VATR_OUT");
}

/* Anti-cheat (randomized multi-feature fixtures): compile each rand_*.vatr on
 * BOTH the LLVM (AOT) backend and the VM backend and assert they produce the
 * SAME exit code -- and that the code is the hand-computed correct value. This
 * cross-checks the two independent backends on programs whose values/nesting
 * differ from the hand-written fixtures. */
static void rand_check(const char *vatricc, const char *vatrvm,
                       const char *fixtures, const char *tmp_dir) {
    char src[1024], aot[1024], vatbc[1024];
    int aot_rc, vm_rc;

    /* rand_arith: division + manual modulo + nested if -> 11 */
    snprintf(src, sizeof(src), "%s/rand_arith.vatr", fixtures);
    snprintf(aot, sizeof(aot), "%s/rand_arith_a", tmp_dir);
    snprintf(vatbc, sizeof(vatbc), "%s/rand_arith.vatbc", tmp_dir);
    const char *ca[] = {vatricc, src, "-o", aot, NULL};
    CHECK_EQ(run_cmd(ca, 1), 0);
    const char *ra[] = {aot, NULL};
    aot_rc = run_cmd(ra, 1);
    const char *cv[] = {vatricc, src, "--backend=vm", "-o", vatbc, NULL};
    CHECK_EQ(run_cmd(cv, 1), 0);
    const char *rv[] = {vatrvm, vatbc, NULL};
    vm_rc = run_cmd(rv, 1);
    CHECK_EQ(aot_rc, 11);
    CHECK_EQ(vm_rc, 11);

    /* rand_nest_loop: 2-level nested while + continue + nested if -> 206 */
    snprintf(src, sizeof(src), "%s/rand_nest_loop.vatr", fixtures);
    snprintf(aot, sizeof(aot), "%s/rand_nest_a", tmp_dir);
    snprintf(vatbc, sizeof(vatbc), "%s/rand_nest.vatbc", tmp_dir);
    const char *cb[] = {vatricc, src, "-o", aot, NULL};
    CHECK_EQ(run_cmd(cb, 1), 0);
    const char *rb[] = {aot, NULL};
    aot_rc = run_cmd(rb, 1);
    const char *cv2[] = {vatricc, src, "--backend=vm", "-o", vatbc, NULL};
    CHECK_EQ(run_cmd(cv2, 1), 0);
    const char *rv2[] = {vatrvm, vatbc, NULL};
    vm_rc = run_cmd(rv2, 1);
    CHECK_EQ(aot_rc, 206);
    CHECK_EQ(vm_rc, 206);

    /* rand_fn_ctrl: multi-function + while + break + continue -> 39 */
    snprintf(src, sizeof(src), "%s/rand_fn_ctrl.vatr", fixtures);
    snprintf(aot, sizeof(aot), "%s/rand_fn_a", tmp_dir);
    snprintf(vatbc, sizeof(vatbc), "%s/rand_fn.vatbc", tmp_dir);
    const char *cc[] = {vatricc, src, "-o", aot, NULL};
    CHECK_EQ(run_cmd(cc, 1), 0);
    const char *rc[] = {aot, NULL};
    aot_rc = run_cmd(rc, 1);
    const char *cv3[] = {vatricc, src, "--backend=vm", "-o", vatbc, NULL};
    CHECK_EQ(run_cmd(cv3, 1), 0);
    const char *rv3[] = {vatrvm, vatbc, NULL};
    vm_rc = run_cmd(rv3, 1);
    CHECK_EQ(aot_rc, 39);
    CHECK_EQ(vm_rc, 39);

    /* rand_struct_enum: struct + payload enum + match + field -> 32
     * (LLVM-only: enums/structs are not on the VM backend). */
    snprintf(src, sizeof(src), "%s/rand_struct_enum.vatr", fixtures);
    snprintf(aot, sizeof(aot), "%s/rand_se_a", tmp_dir);
    const char *cd[] = {vatricc, src, "-o", aot, NULL};
    CHECK_EQ(run_cmd(cd, 1), 0);
    const char *rd[] = {aot, NULL};
    CHECK_EQ(run_cmd(rd, 1), 32);

    /* rand_bitwise: bitwise ops + shifts + nested arith -> 179 (LLVM-only). */
    snprintf(src, sizeof(src), "%s/rand_bitwise.vatr", fixtures);
    snprintf(aot, sizeof(aot), "%s/rand_bw_a", tmp_dir);
    const char *ce[] = {vatricc, src, "-o", aot, NULL};
    CHECK_EQ(run_cmd(ce, 1), 0);
    const char *re[] = {aot, NULL};
    CHECK_EQ(run_cmd(re, 1), 179);
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: %s <vatricc> <vatrvm> <fixtures-dir> "
                        "<source-root>\n", argv[0]);
        return 2;
    }
    const char *vatricc = argv[1];
    const char *vatrvm = argv[2];
    const char *fixtures = argv[3];
    const char *src_root = argv[4];
    char tmp_dir[] = "/tmp/vatr_e2e_XXXXXX";
    if (!mkdtemp(tmp_dir)) {
        fprintf(stderr, "cannot create temp dir\n");
        return 2;
    }

    /* positive fixtures: compile + run, expect a specific exit code */
    expect_run(vatricc, fixtures, "flow", tmp_dir, 7);
    expect_run(vatricc, fixtures, "arith", tmp_dir, 5);
    expect_run(vatricc, fixtures, "bitwise", tmp_dir, 3);
    expect_run(vatricc, fixtures, "fields", tmp_dir, 11);
    expect_run(vatricc, fixtures, "index", tmp_dir, 13);
    expect_run(vatricc, fixtures, "void_ret", tmp_dir, 17);

    /* layout: compile struct-only object, link C driver, verify equality */
    layout_check(vatricc, fixtures, tmp_dir);

    /* --relax-types: strict rejects widening, relaxed accepts + runs */
    relax_widen_check(vatricc, fixtures, tmp_dir);

    /* task B: parallel primitives -- spawn/sync and parallel_for */
    ir_parallel_marker_check(vatricc, fixtures);
    expect_run(vatricc, fixtures, "pf_sum", tmp_dir, 0);
    expect_run(vatricc, fixtures, "pf_fill", tmp_dir, 0);
    expect_run(vatricc, fixtures, "pf_start", tmp_dir, 0);
    expect_run(vatricc, fixtures, "spawn_sync", tmp_dir, 0);
    parallel_perf_check(vatricc, fixtures, tmp_dir);

    /* task 6: --emit-cuda generates CUDA + host skeleton (no GPU needed) */
    cuda_emit_check(vatricc, fixtures, tmp_dir);
    cuda_syntax_check(vatricc, fixtures, tmp_dir);

    /* task 7: VM backend (.vatbc + vatrvm) consistency and safety */
    vm_backend_check(vatricc, vatrvm, fixtures, tmp_dir);

    /* task 10: multi-file modules (use/as/::), stdlib, anti-cheat assertions */
    module_check(vatricc, vatrvm, fixtures, tmp_dir);

    /* task 11: dogfooding lexer */
    lexer_check(vatricc, fixtures, tmp_dir);

    /* task 12: language self-improvement (char literals, break/continue,
     * enum first-class, self-ref struct, mixed-width relax widening) */
    task12_check(vatricc, fixtures, tmp_dir);

    /* task 13: dogfooding parser (std/parser) -- precedence climbing,
     * parens, func decls, error recovery */
    parser_check(vatricc, src_root, tmp_dir);

    /* task 14: dogfooding codegen (std/codegen) -- full loop to VBC + vatrvm */
    codegen_check(vatricc, vatrvm, src_root, tmp_dir);

    /* anti-cheat: randomized multi-feature fixtures, AOT vs VM consistency */
    rand_check(vatricc, vatrvm, fixtures, tmp_dir);

    /* negative: non-integer parallel_for range must not compile */
    expect_compile_fail(vatricc, fixtures, "pf_neg_float", tmp_dir);

    /* negative: type-error fixture must not compile */
    expect_compile_fail(vatricc, fixtures, "bad_type", tmp_dir);

    if (g_failures == 0) {
        printf("OK: %d e2e checks passed\n", g_checks);
        rmdir(tmp_dir);
        return 0;
    }
    printf("FAILED: %d failures out of %d checks\n", g_failures, g_checks);
    rmdir(tmp_dir);
    return 1;
}
