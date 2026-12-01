/* C driver: links against the object produced from layout.vatr and verifies
 * that the compiler's sizeof/offsetof intrinsics agree with the C compiler's
 * layout of the equivalent structs. Exits 0 on success. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

extern unsigned long long __vatr_llvm_sizeof_CacheLine(void);
extern unsigned long long __vatr_sizeof_CacheLine(void);
extern unsigned long long __vatr_llvm_offsetof_CacheLine_cross(void);
extern unsigned long long __vatr_offsetof_CacheLine_cross(void);
extern unsigned long long __vatr_llvm_sizeof_Padded(void);
extern unsigned long long __vatr_sizeof_Padded(void);
extern unsigned long long __vatr_llvm_offsetof_Padded_y(void);
extern unsigned long long __vatr_offsetof_Padded_y(void);
extern unsigned long long __vatr_llvm_sizeof_Natural(void);
extern unsigned long long __vatr_sizeof_Natural(void);
extern unsigned long long __vatr_llvm_offsetof_Natural_b(void);
extern unsigned long long __vatr_offsetof_Natural_b(void);

struct CacheLine { uint64_t a; uint8_t pad[56]; uint64_t cross; } __attribute__((aligned(64)));
struct Padded { uint16_t x; uint32_t y; uint8_t z; } __attribute__((packed, aligned(8)));
struct Natural { uint8_t a; uint64_t b; uint16_t c; };

int main(void) {
    int ok = 1;
    ok &= (sizeof(struct CacheLine) == 128);
    ok &= (__vatr_llvm_sizeof_CacheLine() == 128);
    ok &= (__vatr_sizeof_CacheLine() == 128);
    ok &= (offsetof(struct CacheLine, cross) == 64);
    ok &= (__vatr_llvm_offsetof_CacheLine_cross() == 64);
    ok &= (__vatr_offsetof_CacheLine_cross() == 64);

    ok &= (sizeof(struct Padded) == 8);
    ok &= (__vatr_llvm_sizeof_Padded() == 8);
    ok &= (__vatr_sizeof_Padded() == 8);
    ok &= (offsetof(struct Padded, y) == 2);
    ok &= (__vatr_llvm_offsetof_Padded_y() == 2);
    ok &= (__vatr_offsetof_Padded_y() == 2);

    ok &= (sizeof(struct Natural) == 24);
    ok &= (__vatr_llvm_sizeof_Natural() == 24);
    ok &= (__vatr_sizeof_Natural() == 24);
    ok &= (offsetof(struct Natural, b) == 8);
    ok &= (__vatr_llvm_offsetof_Natural_b() == 8);
    ok &= (__vatr_offsetof_Natural_b() == 8);

    printf(ok ? "LAYOUT OK\n" : "LAYOUT MISMATCH\n");
    return ok ? 0 : 1;
}
