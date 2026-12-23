/* mixed_c.c -- Batch 118 mixed "mining" benchmark reference (gcc -O3).
 *
 * Spec (identical to tests/mixed_vatric.vatr; both must agree byte-for-byte):
 *   seed = parse(argv[1]) ("0xdead" hex or decimal); K = argv[2] ? atoi : 256.
 *   st = seed (SplitMix64 state).
 *   sp[524288] (4 MiB) u64: sp[i] = sm_next(st) for i in [0,524288).
 *   ck = seed; FNV-1a over a byte stream (prime 0x100000001b3, 64-bit wrap).
 *   for round in [0,K):
 *     R[0..7] = sm_next() x8
 *     randomx-like: 256 instrs from sm_next() (12 opcodes, see below)
 *     fnv(R[0..7] little-endian, 64 bytes)
 *     sha256( R[0..7] twice little-endian = 128 bytes ) -> 32 bytes -> fnv
 *     blake2b-256( R[0..7] little-endian = 64 bytes ) -> 32 bytes -> fnv
 *     aes128( key=R0|R1 LE (16B), block=R2|R3 LE (16B) ) -> 16 bytes -> fnv
 *     scratchpad: 1024 ops from sm_next(); idx = y % 524288;
 *        if ((y>>63)&1) sp[idx] += R[idx&7]; else R[idx&7] ^= sp[idx];
 *     fnv(R[0..7] little-endian, 64 bytes)
 *   print ck as 16 hex digits; return ck & 0xFF.
 * randomx opcode = x % 12; dst=(x>>8)&7; a=(x>>11)&7; b=(x>>14)&7; imm=(x>>17)&0xFFFFFFFF.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static uint64_t st;
static uint64_t sm_next(void) {
    st += 0x9E3779B97F4A7C15ULL;
    uint64_t z = st;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
static uint64_t rol64(uint64_t x, uint64_t n){ n&=63; return n?(x<<n)|(x>>(64-n)):x; }
static uint64_t ror64(uint64_t x, uint64_t n){ n&=63; return n?(x>>n)|(x<<(64-n)):x; }

static uint64_t ck;
static void fnv_u64(uint64_t v){ ck = (ck ^ v) * 0x100000001b3ULL; }
static uint64_t rd64(const uint8_t*p){ uint64_t v=0; for(int i=0;i<8;i++) v|=(uint64_t)p[i]<<(8*i); return v; }

/* ---------------- SHA-256 ---------------- */
static const uint32_t SK[64] = {
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
static uint32_t ror32(uint32_t x,uint32_t n){ return (x>>n)|(x<<(32-n)); }
static void sha256(const uint8_t *msg, size_t len, uint8_t out[32]) {
    uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    size_t nb=(len+9+63)/64; size_t total=nb*64;
    uint8_t *m=calloc(total,1); memcpy(m,msg,len); m[len]=0x80;
    uint64_t bits=(uint64_t)len*8;
    for(int i=0;i<8;i++) m[total-8+i]=(bits>>(8*(7-i)))&0xFF;
    for(size_t blk=0;blk<nb;blk++){
        uint32_t w[64];
        for(int i=0;i<16;i++){ const uint8_t*p=m+blk*64+i*4; w[i]=((uint32_t)p[0]<<24)|(p[1]<<16)|(p[2]<<8)|p[3]; }
        for(int i=16;i<64;i++){ uint32_t s0=ror32(w[i-15],7)^ror32(w[i-15],18)^(w[i-15]>>3);
            uint32_t s1=ror32(w[i-2],17)^ror32(w[i-2],19)^(w[i-2]>>10); w[i]=w[i-16]+s0+w[i-7]+s1; }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for(int i=0;i<64;i++){ uint32_t S1=ror32(e,6)^ror32(e,11)^ror32(e,25);
            uint32_t ch=(e&f)^((~e)&g); uint32_t t1=hh+S1+ch+SK[i]+w[i];
            uint32_t S0=ror32(a,2)^ror32(a,13)^ror32(a,22); uint32_t maj=(a&b)^(a&c)^(b&c);
            uint32_t t2=S0+maj; hh=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2; }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=hh;
    }
    for(int i=0;i<8;i++){ out[i*4]=(h[i]>>24)&0xFF; out[i*4+1]=(h[i]>>16)&0xFF; out[i*4+2]=(h[i]>>8)&0xFF; out[i*4+3]=h[i]&0xFF; }
    free(m);
}

/* ---------------- BLAKE2b-256 (single block, msg <= 128 bytes) ---------------- */
static uint64_t BV[16],BH[8],BM[16];
static const int SIG[160]={
0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15, 14,10,4,8,9,15,13,6,1,12,0,2,11,7,5,3,
11,8,12,0,5,2,15,13,10,14,3,6,7,1,9,4, 7,9,3,1,13,12,11,14,2,6,5,10,4,0,15,8,
9,0,5,7,2,4,10,15,14,1,11,12,6,8,3,13, 2,12,6,10,0,11,8,3,4,13,7,5,15,14,1,9,
12,5,1,15,14,13,4,10,0,7,6,3,9,2,8,11, 13,11,7,14,12,1,3,9,5,0,15,4,8,6,2,10,
6,15,14,9,11,3,0,8,12,2,13,7,1,4,10,5, 10,2,8,4,7,6,1,5,15,11,9,14,3,12,13,0};
static uint64_t brot(uint64_t x,uint64_t n){ return ((x>>n)&((1ULL<<(64-n))-1))|(x<<(64-n)); }
static void bg(int a,int b,int c,int d,uint64_t x,uint64_t y){
    BV[a]=BV[a]+BV[b]+x; BV[d]=brot(BV[d]^BV[a],32); BV[c]=BV[c]+BV[d]; BV[b]=brot(BV[b]^BV[c],24);
    BV[a]=BV[a]+BV[b]+y; BV[d]=brot(BV[d]^BV[a],16); BV[c]=BV[c]+BV[d]; BV[b]=brot(BV[b]^BV[c],63);
}
static void blake2b256(const uint8_t *msg, uint64_t len, uint8_t out[32]) {
    BH[0]=0x6a09e667f3bcc908ULL^0x01010020; BH[1]=0xbb67ae8584caa73bULL; BH[2]=0x3c6ef372fe94f82bULL; BH[3]=0xa54ff53a5f1d36f1ULL;
    BH[4]=0x510e527fade682d1ULL; BH[5]=0x9b05688c2b3e6c1fULL; BH[6]=0x1f83d9abfb41bd6bULL; BH[7]=0x5be0cd19137e2179ULL;
    for(int i=0;i<16;i++) BM[i]=0;
    for(uint64_t i=0;i<len;i++) BM[i/8] |= (uint64_t)msg[i]<<(8*(i%8));
    for(int i=0;i<8;i++) BV[i]=BH[i];
    BV[8]=0x6a09e667f3bcc908ULL;BV[9]=0xbb67ae8584caa73bULL;BV[10]=0x3c6ef372fe94f82bULL;BV[11]=0xa54ff53a5f1d36f1ULL;
    BV[12]=0x510e527fade682d1ULL^len; BV[13]=0x9b05688c2b3e6c1fULL; BV[14]=0x1f83d9abfb41bd6bULL^0xFFFFFFFFFFFFFFFFULL; BV[15]=0x5be0cd19137e2179ULL;
    for(int r=0;r<12;r++){ int bb=(r%10)*16;
        bg(0,4,8,12,BM[SIG[bb+0]],BM[SIG[bb+1]]); bg(1,5,9,13,BM[SIG[bb+2]],BM[SIG[bb+3]]);
        bg(2,6,10,14,BM[SIG[bb+4]],BM[SIG[bb+5]]); bg(3,7,11,15,BM[SIG[bb+6]],BM[SIG[bb+7]]);
        bg(0,5,10,15,BM[SIG[bb+8]],BM[SIG[bb+9]]); bg(1,6,11,12,BM[SIG[bb+10]],BM[SIG[bb+11]]);
        bg(2,7,8,13,BM[SIG[bb+12]],BM[SIG[bb+13]]); bg(3,4,9,14,BM[SIG[bb+14]],BM[SIG[bb+15]]); }
    for(int i=0;i<8;i++) BH[i]=BH[i]^BV[i]^BV[i+8];
    for(int i=0;i<32;i++) out[i]=(BH[i/8]>>(8*(i%8)))&0xFF;
}

/* ---------------- AES-128 (FIPS-197, single block) ---------------- */
static const uint8_t SBOX[256]={
0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16};
static uint32_t AW[44]; static uint8_t AST[16];
static uint8_t xtime(uint8_t a){ return (a&0x80)?((a<<1)^0x1b):(a<<1); }
static void aes_expand(const uint8_t key[16]){
    static const uint8_t rcon[11]={0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};
    for(int i=0;i<4;i++) AW[i]=((uint32_t)key[i*4]<<24)|(key[i*4+1]<<16)|(key[i*4+2]<<8)|key[i*4+3];
    for(int i=4;i<44;i++){ uint32_t t=AW[i-1];
        if(i%4==0){ t=(t<<8)|(t>>24); t=((uint32_t)SBOX[(t>>24)&0xFF]<<24)|((uint32_t)SBOX[(t>>16)&0xFF]<<16)|((uint32_t)SBOX[(t>>8)&0xFF]<<8)|SBOX[t&0xFF]; t^=(uint32_t)rcon[i/4]<<24; }
        AW[i]=AW[i-4]^t; }
}
static void aes_encrypt(const uint8_t key[16], const uint8_t blk[16], uint8_t out[16]){
    aes_expand(key);
    for(int i=0;i<16;i++) AST[i]=blk[i];
    #define ARK(r) for(int i=0;i<16;i++){ int c=i/4,rr=i-c*4; uint32_t wv=AW[(r)*4+c]; AST[i]^=(wv>>(24-8*rr))&0xFF; }
    ARK(0);
    for(int rnd=1;rnd<10;rnd++){
        for(int i=0;i<16;i++) AST[i]=SBOX[AST[i]];
        uint8_t t[16]; for(int c=0;c<4;c++) for(int r=0;r<4;r++) t[c*4+r]=AST[((c+r)%4)*4+r];
        memcpy(AST,t,16);
        for(int c=0;c<4;c++){ uint8_t a0=AST[c*4],a1=AST[c*4+1],a2=AST[c*4+2],a3=AST[c*4+3];
            AST[c*4]  =xtime(a0)^(xtime(a1)^a1)^a2^a3;
            AST[c*4+1]=a0^xtime(a1)^(xtime(a2)^a2)^a3;
            AST[c*4+2]=a0^a1^xtime(a2)^(xtime(a3)^a3);
            AST[c*4+3]=(xtime(a0)^a0)^a1^a2^xtime(a3); }
        ARK(rnd);
    }
    for(int i=0;i<16;i++) AST[i]=SBOX[AST[i]];
    uint8_t t[16]; for(int c=0;c<4;c++) for(int r=0;r<4;r++) t[c*4+r]=AST[((c+r)%4)*4+r];
    memcpy(AST,t,16); ARK(10);
    for(int i=0;i<16;i++) out[i]=AST[i];
    #undef ARK
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: seed [K]\n"); return 2; }
    uint64_t seed = strtoull(argv[1], NULL, 0); /* "0xdead" or decimal */
    uint64_t K = (argc >= 3) ? strtoull(argv[2], NULL, 0) : 256;
    st = seed;
    uint64_t SPN = 524288; /* 4 MiB / 8 */
    uint64_t *sp = malloc(SPN * sizeof(uint64_t));
    for (uint64_t i = 0; i < SPN; i++) sp[i] = sm_next();
    ck = seed;
    uint64_t R[8];
    uint8_t sb[128], bbuf[64], key[16], blk[16], sdig[32], bdig[32], ct[16];
    for (uint64_t round = 0; round < K; round++) {
        for (int k = 0; k < 8; k++) R[k] = sm_next();
        for (int j = 0; j < 256; j++) {
            uint64_t x = sm_next(); uint64_t op = (x & 0x7FFFFFFFFFFFFFFFULL) % 12;
            uint64_t dst=(x>>8)&7, a=(x>>11)&7, b=(x>>14)&7, imm=(x>>17)&0xFFFFFFFFULL;
            switch(op){
                case 0:R[dst]+=R[a];break; case 1:R[dst]-=R[a];break; case 2:R[dst]^=R[a];break;
                case 3:R[dst]&=R[a];break; case 4:R[dst]|=R[a];break; case 5:R[dst]=rol64(R[dst],R[a]);break;
                case 6:R[dst]=ror64(R[dst],R[a]);break; case 7:R[dst]*=R[a];break; case 8:R[dst]+=imm;break;
                case 9:R[dst]^=(R[b]+imm);break; case 10:R[dst]=ror64(R[dst],(R[a]&63)+1);break;
                default:R[dst]=R[dst]^R[a]^R[b];break; }
        }
        for(int i=0;i<8;i++) fnv_u64(R[i]);
        for(int i=0;i<16;i++){ uint64_t v=R[i&7]; for(int q=0;q<8;q++) sb[i*8+q]=(v>>(8*q))&0xFF; }
        sha256(sb,128,sdig); for(int i=0;i<4;i++) fnv_u64(rd64(sdig+8*i));
        for(int i=0;i<8;i++){ uint64_t v=R[i]; for(int q=0;q<8;q++) bbuf[i*8+q]=(v>>(8*q))&0xFF; }
        blake2b256(bbuf,64,bdig); for(int i=0;i<4;i++) fnv_u64(rd64(bdig+8*i));
        for(int q=0;q<8;q++){ key[q]=(R[0]>>(8*q))&0xFF; key[8+q]=(R[1]>>(8*q))&0xFF;
                              blk[q]=(R[2]>>(8*q))&0xFF; blk[8+q]=(R[3]>>(8*q))&0xFF; }
        aes_encrypt(key,blk,ct); for(int i=0;i<2;i++) fnv_u64(rd64(ct+8*i));
        for (int j = 0; j < 1024; j++) {
            uint64_t y = sm_next(); uint64_t idx = y % SPN; int r = idx & 7;
            if ((y>>63)&1) sp[idx] += R[r]; else R[r] ^= sp[idx];
        }
        for(int i=0;i<8;i++) fnv_u64(R[i]);
    }
    char hex[17]; const char*dig="0123456789abcdef";
    for(int i=0;i<16;i++) hex[i]=dig[(ck>>(4*(15-i)))&0xF]; hex[16]=0;
    printf("%s\n", hex);
    return (int)(ck & 0xFF);
}
