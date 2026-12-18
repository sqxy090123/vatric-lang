/* Batch 42 C: mixed kernel (C twin of mix.vatr). */
#include <stdlib.h>
#include <stdint.h>

static uint64_t seed_of(const char* nm){ char* s = getenv(nm); if(!s) return 0; return strtoul(s,0,0); }

int main(){
    uint64_t seed1 = seed_of("VATR_S1");
    uint64_t seed2 = seed_of("VATR_S2");
    uint64_t seed3 = seed_of("VATR_S3");
    uint64_t M = 131072;
    uint64_t mask = M - 1;
    uint64_t* buf = malloc(M * 8);
    uint64_t i = 0;
    while (i < M) { buf[i] = (i * 2246822519ULL + seed1) ^ seed2; i = i + 1; }
    uint64_t state = (seed1 ^ seed2 ^ seed3) | 1ULL;
    uint64_t I = 8000000;
    uint64_t k = 0;
    while (k < I) {
        state = state ^ (state << 13);
        state = state ^ (state >> 7);
        state = state ^ (state << 17);
        state = state * 2685821657736338717ULL + 1ULL;
        if ((k & 63ULL) == 0) {
            uint64_t idx = state & mask;
            buf[idx] = buf[idx] ^ state;
            state = state ^ buf[idx];
        }
        k = k + 1;
    }
    uint64_t c = state ^ buf[0] ^ buf[M - 1] ^ buf[7];
    return (int)(c & 255ULL);
}
