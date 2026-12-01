/* Independent C verifier for tests/fixtures/vec_dyn.vatr. Computes the true
 * value of sum((i*i)%100 for i in [0,1000)) and checks it against the
 * Vatric vec_sum(). Prints VEC_OK only when they match. */
#include <stdio.h>
#include <stdint.h>

extern int64_t vec_sum(void);

int main(void) {
    int64_t expect = 0;
    for (int i = 0; i < 1000; i++) {
        int64_t v = (int64_t)i * (int64_t)i;
        expect += v % 100;
    }
    int64_t got = vec_sum();
    if (got != expect) {
        fprintf(stderr, "VEC MISMATCH: vec_sum()=%lld want=%lld\n",
                (long long)got, (long long)expect);
        return 1;
    }
    printf("VEC_OK %lld\n", (long long)got);
    return 0;
}
