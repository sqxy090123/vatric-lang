#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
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

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <vatricc> <fixtures-dir>\n", argv[0]);
        return 2;
    }
    const char *vatricc = argv[1];
    const char *fixtures = argv[2];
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
