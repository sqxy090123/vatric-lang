/* Batch 42 B: CPU-bound kernel (C twin of cpu.vatr). */
#include <stdlib.h>
#include <stdint.h>

static uint64_t seed_of(const char* nm){ char* s = getenv(nm); if(!s) return 0; return strtoul(s,0,0); }

int main(){
    uint64_t seed1 = seed_of("VATR_S1");
    uint64_t seed2 = seed_of("VATR_S2");
    uint64_t seed3 = seed_of("VATR_S3");
    uint64_t x = (seed1 ^ (seed2 << 1) ^ (seed3 << 2)) | 1ULL;
    uint64_t I = 50000000;
    uint64_t k = 0;
    while (k < I) {
        x = x ^ (x << 13);
        x = x ^ (x >> 7);
        x = x ^ (x << 17);
        x = x * 2685821657736338717ULL + 1ULL;
        k = k + 1;
    }
    uint64_t c = x ^ (x >> 32) ^ (x >> 16);
    return (int)(c & 255ULL);
}
