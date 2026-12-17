/* rsa_ref.c -- standalone naive 2048-bit modpow reference for rsa_bench.vatr.
 * Same algorithm as the Vatric version (schoolbook 64x64->128 via 32-bit split,
 * restoring binary long-division mod, square-and-multiply). No GMP, no __int128,
 * so the C-O2 baseline is a fair apples-to-apples comparison. Checksum == 31. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define NL 32

static uint64_t N[NL + 1], M[NL], AA[NL], BB[NL], RES[NL], PG[2 * NL];

static int ult(uint64_t a, uint64_t b) { return a < b; }
static uint64_t mullo(uint64_t a, uint64_t b) { return a * b; }
static uint64_t mulhi(uint64_t a, uint64_t b) {
    uint64_t al = a & 0xFFFFFFFFu, ah = a >> 32, bl = b & 0xFFFFFFFFu, bh = b >> 32;
    uint64_t ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
    uint64_t mid = (ll >> 32) + (lh & 0xFFFFFFFFu) + (hl & 0xFFFFFFFFu);
    return hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
}
static void cpy32(uint64_t *d, const uint64_t *s) { for (int i = 0; i < NL; i++) d[i] = s[i]; }

static void mul_full(void) {
    memset(PG, 0, sizeof(PG));
    for (int i = 0; i < NL; i++) {
        uint64_t clo = 0, chi = 0;
        for (int j = 0; j < NL; j++) {
            uint64_t lo = mullo(AA[i], BB[j]), hi = mulhi(AA[i], BB[j]);
            uint64_t s = PG[i + j] + lo, c1 = ult(s, PG[i + j]);
            uint64_t s2 = s + clo, c2 = ult(s2, s);
            PG[i + j] = s2;
            uint64_t kk = chi + c1 + c2, tl = hi + kk;
            chi = ult(tl, hi); clo = tl;
        }
        uint64_t s = PG[i + NL] + clo, c = ult(s, PG[i + NL]);
        PG[i + NL] = s; c += chi;
        for (int k = i + NL + 1; c && k < 2 * NL; k++) {
            uint64_t s2 = PG[k] + c; c = ult(s2, PG[k]); PG[k] = s2;
        }
    }
}

static void mod_full(void) {
    uint64_t R[NL + 1];
    memset(R, 0, sizeof(R));
    for (int bit = 64 * 2 * NL - 1; bit >= 0; bit--) {
        uint64_t bitv = (PG[bit >> 6] >> (bit & 63)) & 1;
        uint64_t carry = bitv;
        for (int k = 0; k < NL + 1; k++) {
            uint64_t nb2 = (R[k] << 1) | carry; carry = R[k] >> 63; R[k] = nb2;
        }
        int ge = 0, done = 0;
        for (int k = NL; k >= 0; k--) {
            if (!done && R[k] != N[k]) { if (ult(N[k], R[k])) ge = 1; done = 1; }
        }
        if (!done) ge = 1;
        if (ge) {
            uint64_t borrow = 0;
            for (int k = 0; k < NL + 1; k++) {
                uint64_t d1 = R[k] - N[k], b1 = ult(R[k], N[k]);
                uint64_t d2 = d1 - borrow, b2 = ult(d1, borrow);
                R[k] = d2; borrow = b1 + b2;
            }
        }
    }
    for (int i = 0; i < NL; i++) RES[i] = R[i];
}

static void modpow(void) {
    for (int bit = 16; bit >= 0; bit--) {
        cpy32(AA, RES); cpy32(BB, RES); mul_full(); mod_full();
        if ((65537 >> bit) & 1) { cpy32(AA, RES); cpy32(BB, M); mul_full(); mod_full(); }
    }
}

static const uint64_t nlit[NL] = { 0xEBD6DF58BC254559ULL,0xA9A200190D9EBC49ULL,0x29539EBAFC48D351ULL,0x05E4B77EF1BDE827ULL,0x9678F1D09601C236ULL,0xE3B25AC2B2C2C2C3ULL,0xA0C34A2EFCFF0963ULL,0xBB5606FE289F91C5ULL,0xCDEC078E9F198F4CULL,0x131077FF86C1863FULL,0xF8A41471DD616392ULL,0x0A34FC745A8562CDULL,0x6A9D5A8622FA8AAEULL,0x2887DDFC0010222DULL,0x334FCD9E2459EF51ULL,0xF8806D0CCD9D702BULL,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0x8000000000000000ULL };
static const uint64_t mlit[NL] = { 0x5F426DE3009A1859ULL,0x574083C408A27214ULL,0x2E54E5B23B8565D4ULL,0xC6E1C438F07BE58EULL,0x4962AC5A5F7EC936ULL,0xB55E4D2AADF297A5ULL,0xA5A021B09A2C9DB3ULL,0x9985FB1ECAF6C844ULL,0xF870A6D99E41D013ULL,0xA535F27811128BD4ULL,0x9FB08487F3C11FAFULL,0x4B1E18FD8C571FC0ULL,0x283537F4329B0B25ULL,0xB95A8CC0A392D3D2ULL,0x6565E3BB4AAF01CCULL,0x99F89FDD0E58C142ULL,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 };

int main(void) {
    for (int i = 0; i < NL; i++) { N[i] = nlit[i]; M[i] = mlit[i]; }
    N[NL] = 0;
    uint64_t ck = 0;
    for (int rep = 0; rep < 10; rep++) {
        memset(RES, 0, sizeof(RES)); RES[0] = 1;
        modpow();
        ck = RES[0] & 0xFF;
    }
    return (int)ck;
}
