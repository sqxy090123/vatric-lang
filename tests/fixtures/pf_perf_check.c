#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

extern void parallel_fill(int64_t *arr, int64_t n);

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec * 1e-9;
}

int main(void) {
    int64_t n = 10000000; /* 10 million elements */
    int64_t *arr = malloc((size_t)n * sizeof(int64_t));
    if (!arr) return 99;

    int ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);

    /* warm up so the parallel runtime is ready before timing */
    parallel_fill(arr, 1000);

    double t0 = now();
    parallel_fill(arr, n);
    double t1 = now();

    double t2 = now();
    for (int64_t k = 0; k < n; k++) arr[k] = k; /* serial baseline */
    double t3 = now();

    int bad = 0;
    for (int64_t k = 0; k < n; k++) {
        if (arr[k] != k) { bad++; break; }
    }

    double serial = t1 - t0, par = t3 - t2;
    printf("n=%ld ncpu=%d serial=%.4fs parallel=%.4fs speedup=%.2fx bad=%d\n",
           (long)n, ncpu, serial, par, serial / par, bad);

    if (bad) return 1;               /* wrong contents */
    if (ncpu > 1 && serial <= par) return 2; /* no speedup on multicore */
    return 0;
}
