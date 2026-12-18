/* Batch 43 regression twin of tests/fixtures/u64_arith.vatr. */
#include <stdint.h>
#include <unistd.h>
int main(void) {
    uint64_t ones = 0, i = 0;
    while (i < 64) { ones = (ones << 1) | 1; i++; }
    uint64_t sh = ones >> 13;
    uint64_t m1 = ones * ones;
    uint64_t m2 = ones * 2685821657736338717ULL;
    uint64_t m3 = (ones >> 32) * 4294967296ULL;
    uint64_t c = sh ^ m1 ^ m2 ^ m3 ^ (ones << 3);
    write(1, &c, 8);
    return 0;
}
