/* Batch 42 A: memory-bound kernel (C twin of mem.vatr). */
#include <stdlib.h>
#include <stdint.h>

static uint64_t seed_of(const char* nm){ char* s = getenv(nm); if(!s) return 0; return strtoul(s,0,0); }

int main(){
    uint64_t seed1 = seed_of("VATR_S1");
    uint64_t seed2 = seed_of("VATR_S2");
    uint64_t seed3 = seed_of("VATR_S3");
    uint64_t N = 524288;
    uint64_t mask = N - 1;
    uint64_t* buf = malloc(N * 8);
    uint64_t i = 0;
    while (i < N) { buf[i] = (i * 2654435761ULL + seed1) ^ seed2; i = i + 1; }
    uint64_t state = (seed3 ^ 0x9e3779b97f4a7c15ULL) | 1ULL;
    uint64_t I = 3000000;
    uint64_t k = 0;
    while (k < I) {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        uint64_t idx = state & mask;
        uint64_t v = buf[idx];
        v = (v ^ (v >> 17)) * 2685821657736338717ULL + state;
        buf[idx] = v;
        state = state ^ v;
        k = k + 1;
    }
    uint64_t c = state ^ buf[0] ^ buf[N - 1] ^ buf[N >> 1] ^ buf[12345];
    return (int)(c & 255ULL);
}
