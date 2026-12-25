/* mix_chain_c.c -- Batch 134 chained "RandomX-like" mixed benchmark (C ref).
 *
 * Spec (mirrored EXACTLY by tests/mix_chain.vatr; both must agree):
 *   seed = strtoull(argv[1],0,0); STEPS = argv[2] ? strtoull : 32768 (2^15).
 *   st = seed (SplitMix64 state).
 *   state S[0..3] (256 bits) = sm_next() x4.
 *   for step in [0,STEPS):
 *     op = sm_next() % 3
 *     op 0: h = SHA-256(state 32 bytes LE)         -> state
 *     op 1: h = BLAKE2b-256(state 32 bytes LE)     -> state
 *     op 2: state = state^65537 mod n (256-bit RSA modexp) -> state
 *     state = SHA-256(state 32 bytes LE)            (re-hash -> next input)
 *   ck = fnv-fold(state); print 16-hex; return ck & 0xFF.
 * SHA-256 is the SOFTWARE path (matches Vatric sha256_soft; no SHA-NI).
 * RSA: 256-bit odd modulus, e=65537, 64-bit limbs via __uint128_t mul.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef uint64_t u64;
static u64 st;
static u64 sm_next(void) {
    st += 0x9E3779B97F4A7C15ULL;
    u64 z = st;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
static u64 rd64(const uint8_t*p){ u64 v=0; for(int i=0;i<8;i++) v|=(u64)p[i]<<(8*i); return v; }
static void wr64(uint8_t*p,u64 v){ for(int i=0;i<8;i++) p[i]=(v>>(8*i))&0xFF; }

/* ---------------- SHA-256 (software, static buffer) ---------------- */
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
static uint8_t MB[128];
static void sha256(const uint8_t *msg, size_t len, uint8_t out[32]) {
    uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    size_t nb=(len+9+63)/64; size_t total=nb*64;
    memset(MB,0,total); memcpy(MB,msg,len); MB[len]=0x80;
    uint64_t bits=(uint64_t)len*8;
    for(int i=0;i<8;i++) MB[total-8+i]=(bits>>(8*(7-i)))&0xFF;
    for(size_t blk=0;blk<nb;blk++){
        uint32_t w[64];
        for(int i=0;i<16;i++){ const uint8_t*p=MB+blk*64+i*4; w[i]=((uint32_t)p[0]<<24)|(p[1]<<16)|(p[2]<<8)|p[3]; }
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

/* ---------------- RSA-256 modular exponentiation (4 x u64 limbs) ---------------- */
static u64 AA[4],BB[4],RES[4],PG[8],RN[4],RM[4];
static inline u64 ult(u64 a,u64 b){ u64 ah=a>>63,bh=b>>63,d=ah^bh,l=(a<b); return ((ah^1)&d)|(l&(d^1)); }
static void mul_full(void){
    for(int i=0;i<8;i++) PG[i]=0;
    for(int i=0;i<4;i++){
        u64 clo=0,chi=0;
        for(int j=0;j<4;j++){
            __uint128_t pr=(__uint128_t)AA[i]*BB[j];
            u64 lo=(u64)pr,hi=(u64)(pr>>64);
            u64 s=PG[i+j]+lo; u64 c1=ult(s,PG[i+j]); u64 s2=s+clo; u64 c2=ult(s2,s);
            PG[i+j]=s2; u64 kk=chi+c1+c2; u64 tl=hi+kk; chi=ult(tl,hi); clo=tl;
        }
        u64 s=PG[i+4]+clo; u64 c=ult(s,PG[i+4]); PG[i+4]=s; c=c+chi;
        int k=i+5; while(c!=0 && k<8){ u64 s2=PG[k]+c; c=ult(s2,PG[k]); PG[k]=s2; k=k+1; }
    }
}
static void mod_full(void){
    u64 R[5]={0,0,0,0,0}; u64 N5[5]={RN[0],RN[1],RN[2],RN[3],0};
    for(long bit=64*2*4-1; bit>=0; bit--){
        u64 bitv=(PG[bit>>6]>>(bit&63))&1, carry=bitv;
        for(int k=0;k<5;k++){ u64 nb=(R[k]<<1)|carry; carry=R[k]>>63; R[k]=nb; }
        int ge=0, done=0;
        for(int kk=4;kk>=0;kk--){ if(!done){ if(R[kk]!=N5[kk]){ if(ult(N5[kk],R[kk])) ge=1; done=1; } } }
        if(!done) ge=1;
        if(ge){ u64 borrow=0; for(int k=0;k<5;k++){ u64 d1=R[k]-N5[k],b1=ult(R[k],N5[k]),d2=d1-borrow,b2=ult(d1,borrow); R[k]=d2; borrow=b1+b2; } }
    }
    for(int z=0;z<4;z++) RES[z]=R[z];
}
static void modpow(void){
    RES[0]=1;RES[1]=0;RES[2]=0;RES[3]=0;
    for(int bit=16;bit>=0;bit--){
        for(int k=0;k<4;k++){AA[k]=RES[k];BB[k]=RES[k];} mul_full(); mod_full();
        if((65537u>>bit)&1){ for(int k=0;k<4;k++){AA[k]=RES[k];BB[k]=RM[k];} mul_full(); mod_full(); }
    }
}

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: seed [steps]\n"); return 2; }
    u64 seed = strtoull(argv[1], NULL, 0);
    long STEPS = (argc >= 3) ? strtol(argv[2], NULL, 0) : 32768;
    st = seed;
    u64 S[4]; for(int k=0;k<4;k++) S[k]=sm_next();
    RN[0]=0x9E3779B97F4A7C15ULL; RN[1]=0xBF58476D1CE4E5B9ULL; RN[2]=0x94D049BB133111EBULL; RN[3]=0x8000000000000001ULL;
    uint8_t sb[32], dg[32];
    const char* mode = (argc >= 4) ? argv[3] : "r"; char md = mode[0];
    for (long step=0; step<STEPS; step++) {
        u64 rr = sm_next(); u64 op;
        if (md=='s') op=0; else if (md=='b') op=1; else if (md=='x') op=2;
        else if (md=='m'){ u64 m10=rr%10; op = (m10<5)?0:((m10<9)?1:2); }
        else if (md=='h'){ u64 m10=rr%10; op = (m10<5)?0:1; }
        else op = rr%3;
        for(int k=0;k<4;k++) wr64(sb+8*k, S[k]);
        if (op == 0) { sha256(sb,32,dg); }
        else if (op == 1) { blake2b256(sb,32,dg); }
        else { for(int k=0;k<4;k++) RM[k]=S[k]; modpow(); for(int k=0;k<4;k++) wr64(dg+8*k, RES[k]); }
        for(int k=0;k<4;k++) S[k]=rd64(dg+8*k);
        for(int k=0;k<4;k++) wr64(sb+8*k, S[k]);
        sha256(sb,32,dg);
        for(int k=0;k<4;k++) S[k]=rd64(dg+8*k);
    }
    u64 ck=seed;
    for(int k=0;k<4;k++) ck=(ck^S[k])*0x100000001b3ULL;
    char hex[17]; const char*dig="0123456789abcdef";
    for(int i=0;i<16;i++) hex[i]=dig[(ck>>(4*(15-i)))&0xF]; hex[16]=0;
    printf("%s\n", hex);
    return (int)(ck & 0xFF);
}
