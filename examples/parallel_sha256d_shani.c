/* Batch 82 Task 1: C SHA-NI SHA-256d reference (for comparison with
 * examples/parallel_sha256d_shani.vatr). Same nonce scheme; pthreads.
 * Build: gcc -O3 -march=native -pthread. exit = (sum + 7*wins) & 255.
 */
#include <stdint.h>
#include <stdlib.h>
#include <pthread.h>
#include <immintrin.h>

static const uint32_t K[64] = {
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};

#define ROR(x,n) (((x)>>(n))|((x)<<(32-(n))))

static void compress(uint32_t* h, const uint32_t* W16){
    uint32_t W[64]; int i,t;
    for(i=0;i<16;i++) W[i]=W16[i];
    for(t=16;t<64;t++){
        uint32_t w15=W[t-15], w2=W[t-2];
        uint32_t s0=ROR(w15,7)^ROR(w15,18)^(w15>>3);
        uint32_t s1=ROR(w2,17)^ROR(w2,19)^(w2>>10);
        W[t]=W[t-16]+s0+W[t-7]+s1;
    }
    /* SHA-NI: S0=[F,E,B,A], S1=[H,G,D,C] */
    __m128i S0=_mm_set_epi32(h[0],h[1],h[4],h[5]);
    __m128i S1=_mm_set_epi32(h[2],h[3],h[6],h[7]);
    __m128i A0=S0, C0=S1;
    for(int g=0; g<16; g++){
        __m128i wk=_mm_set_epi32(W[4*g+3]+K[4*g+3], W[4*g+2]+K[4*g+2], W[4*g+1]+K[4*g+1], W[4*g]+K[4*g]);
        S1=_mm_sha256rnds2_epu32(S1, S0, wk);
        wk=_mm_shuffle_epi32(wk, 0x0E);
        S0=_mm_sha256rnds2_epu32(S0, S1, wk);
    }
    S0=_mm_add_epi32(S0,A0); S1=_mm_add_epi32(S1,C0);
    /* unpack [F,E,B,A]->h5,h4,h1,h0 ; [H,G,D,C]->h7,h6,h3,h2 */
    uint32_t o0,o1,o2,o3,o4,o5,o6,o7;
    o0=_mm_extract_epi32(S0,3); o1=_mm_extract_epi32(S0,2); o4=_mm_extract_epi32(S0,1); o5=_mm_extract_epi32(S0,0);
    o2=_mm_extract_epi32(S1,3); o3=_mm_extract_epi32(S1,2); o6=_mm_extract_epi32(S1,1); o7=_mm_extract_epi32(S1,0);
    h[0]=o0;h[1]=o1;h[2]=o2;h[3]=o3;h[4]=o4;h[5]=o5;h[6]=o6;h[7]=o7;
}
static void iv(uint32_t* h){
    h[0]=0x6a09e667;h[1]=0xbb67ae85;h[2]=0x3c6ef372;h[3]=0xa54ff53a;
    h[4]=0x510e527f;h[5]=0x9b05688c;h[6]=0x1f83d9ab;h[7]=0x5be0cd19;
}
static int64_t mine_one(int64_t nonce){
    uint32_t msg[16]; int i;
    for(i=0;i<14;i++) msg[i]=0x41414141u + (uint32_t)i*0x01010101u;
    msg[14]=(uint32_t)(nonce>>32); msg[15]=(uint32_t)nonce;
    uint32_t h1[8]; iv(h1); compress(h1,msg);
    uint32_t pad[16]; for(i=0;i<8;i++) pad[i]=h1[i];
    pad[8]=0x80000000u; pad[9]=pad[10]=pad[11]=pad[12]=pad[13]=pad[14]=0; pad[15]=256;
    uint32_t h2[8]; iv(h2); compress(h2,pad);
    return (int64_t)h2[0];
}
typedef struct { int64_t* a; int64_t lo, hi; } Job;
static void* worker(void* p){ Job* j=(Job*)p; for(int64_t k=j->lo;k<j->hi;k++) j->a[k]=mine_one(k); return 0; }
int main(int argc, char** argv){
    int par=(argc>=2 && argv[1][0]!='s');
    long th=(argc>=3)?atol(argv[2]):1;
    int64_t n=(argc>=4)?atol(argv[3]):20000;
    int64_t* a=malloc(n*8); for(int64_t i=0;i<n;i++) a[i]=i;
    if(!par){ for(int64_t k=0;k<n;k++) a[k]=mine_one(k); }
    else { if(th<1)th=1; if(th>8)th=8; if(n<th)th=n;
        pthread_t tid[8]; Job jobs[8]; int64_t per=n/th;
        for(long t=0;t<th;t++){ jobs[t].a=a; jobs[t].lo=t*per; jobs[t].hi=(t+1==th)?n:(t+1)*per; pthread_create(&tid[t],0,worker,&jobs[t]); }
        for(long t=0;t<th;t++) pthread_join(tid[t],0); }
    int64_t sum=0,wins=0;
    for(int64_t i=0;i<n;i++){ sum+=a[i]; if(a[i]<16777216) wins++; }
    return (int)((sum+wins*7)&255);
}
