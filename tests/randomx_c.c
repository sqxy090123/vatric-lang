/* randomx_c.c -- RandomX-like random-instruction-set benchmark (C reference).
 *
 * seed (argv[1]) -> SHA256 -> 32 bytes. First 8 bytes seed a SplitMix64 PRNG that
 * generates 512 fixed-format instructions (8 bytes each) acting on 8 registers
 * r0..r7. Run K rounds (argv[2], default 1024); each round folds r0..r7 into acc.
 * checksum = acc, printed as 16 hex digits. argv[3]=="dump" prints the first 10
 * instruction words. Bit-identical with tests/randomx_vatric.vatr.
 *
 * Build: gcc -O3 -o randomx_c tests/randomx_c.c
 */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- SHA-256 (compact) ---- */
static const uint32_t K[64] = {
 0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
 0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
 0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
 0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
 0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
 0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
 0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
 0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define ROR(x,n) (((x)>>(n))|((x)<<(32-(n))))
static void sha256(const uint8_t *msg, int len, uint8_t out[32]) {
  uint32_t h0=0x6a09e667,h1=0xbb67ae85,h2=0x3c6ef372,h3=0xa54ff53a,
           h4=0x510e527f,h5=0x9b05688c,h6=0x1f83d9ab,h7=0x5be0cd19;
  int nblk=(len+9+63)/64; int total=nblk*64;
  uint8_t *m=calloc(total,1);
  memcpy(m,msg,len); m[len]=0x80;
  uint64_t bits=(uint64_t)len*8;
  for(int i=0;i<8;i++) m[total-8+i]=(bits>>(8*(7-i)))&0xFF;
  for(int b=0;b<nblk;b++){
    uint32_t W[64];
    for(int i=0;i<16;i++){ const uint8_t*p=m+b*64+i*4; W[i]=((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]; }
    for(int i=16;i<64;i++){ uint32_t s0=ROR(W[i-15],7)^ROR(W[i-15],18)^(W[i-15]>>3);
      uint32_t s1=ROR(W[i-2],17)^ROR(W[i-2],19)^(W[i-2]>>10); W[i]=W[i-16]+s0+W[i-7]+s1; }
    uint32_t a=h0,bb=h1,c=h2,d=h3,e=h4,f=h5,g=h6,hh=h7;
    for(int i=0;i<64;i++){ uint32_t S1=ROR(e,6)^ROR(e,11)^ROR(e,25),ch=(e&f)^(~e&g),t1=hh+S1+ch+K[i]+W[i];
      uint32_t S0=ROR(a,2)^ROR(a,13)^ROR(a,22),maj=(a&bb)^(a&c)^(bb&c),t2=S0+maj;
      hh=g;g=f;f=e;e=d+t1;d=c;c=bb;bb=a;a=t1+t2; }
    h0+=a;h1+=bb;h2+=c;h3+=d;h4+=e;h5+=f;h6+=g;h7+=hh;
  }
  free(m);
  uint32_t H[8]={h0,h1,h2,h3,h4,h5,h6,h7};
  for(int i=0;i<8;i++){ out[i*4]=(H[i]>>24)&0xFF; out[i*4+1]=(H[i]>>16)&0xFF; out[i*4+2]=(H[i]>>8)&0xFF; out[i*4+3]=H[i]&0xFF; }
}

static uint64_t SM_state;
static uint64_t sm_next(void){
  SM_state += 0x9E3779B97F4A7C15ULL;
  uint64_t z = SM_state;
  z = (z ^ (z>>30)) * 0xBF58476D1CE4E5B9ULL;
  z = (z ^ (z>>27)) * 0x94D049BB133111EBULL;
  return z ^ (z>>31);
}
static uint64_t rotl64(uint64_t x, uint64_t n){ return (x<<n)|(x>>((64-n)&63)); }
static uint64_t rotr64(uint64_t x, uint64_t n){ return (x>>n)|(x<<((64-n)&63)); }

#define NINS 512
#define NOPS 12
static uint64_t iw[NINS];    /* instruction words */
static int iop[NINS], idst[NINS], is1[NINS], is2[NINS];
static uint64_t iimm[NINS];

static uint64_t le64(const uint8_t *p){ uint64_t v=0; for(int i=0;i<8;i++) v|=((uint64_t)p[i])<<(8*i); return v; }

int main(int argc, char **argv){
  if(argc<2){ fprintf(stderr,"usage: %s <seed> [K] [dump]\n",argv[0]); return 2; }
  const char *seed = argv[1];
  long K = 1024; if(argc>=3) K = atol(argv[2]);
  int dump = (argc>=4 && strcmp(argv[3],"dump")==0);

  uint8_t h[32]; sha256((const uint8_t*)seed, (int)strlen(seed), h);
  uint64_t w0=le64(h),w1=le64(h+8),w2=le64(h+16),w3=le64(h+24);
  uint64_t r[8]; r[0]=w0;r[1]=w1;r[2]=w2;r[3]=w3;r[4]=w0^w1;r[5]=w1^w2;r[6]=w2^w3;r[7]=w3^w0;
  uint64_t acc = w0^w1^w2^w3;
  SM_state = w0;
  for(int i=0;i<NINS;i++){
    uint64_t x=sm_next(); iw[i]=x;
    iop[i]=(int)((x&0xFF)%NOPS);
    idst[i]=(int)((x>>8)&7);
    is1[i]=(int)((x>>11)&7);
    is2[i]=(int)((x>>14)&7);
    iimm[i]=(x>>17)&0xFFFFFFFFULL;
  }
  if(dump){ for(int i=0;i<10;i++) printf("%016llx\n",(unsigned long long)iw[i]); }

  for(long round=0; round<K; round++){
    for(int i=0;i<NINS;i++){
      int d=idst[i], a=is1[i], b=is2[i]; uint64_t im=iimm[i];
      switch(iop[i]){
        case 0: r[d]+=r[a]; break;
        case 1: r[d]-=r[a]; break;
        case 2: r[d]^=r[a]; break;
        case 3: r[d]&=r[a]; break;
        case 4: r[d]|=r[a]; break;
        case 5: r[d]<<=(r[a]&63); break;
        case 6: r[d] = r[d] >> (r[a]&63); break;
        case 7: r[d]=rotl64(r[d], r[a]&63); break;
        case 8: r[d]=rotr64(r[d], r[a]&63); break;
        case 9: r[d]*=r[a]; break;
        case 10: r[d]+=im; break;
        default: r[d]^=(r[b]+im); break;  /* 11 XORIM */
      }
    }
    acc ^= r[0]^r[1]^r[2]^r[3]^r[4]^r[5]^r[6]^r[7];
  }
  printf("%016llx\n",(unsigned long long)acc);
  return (int)(acc & 0xFF);
}
