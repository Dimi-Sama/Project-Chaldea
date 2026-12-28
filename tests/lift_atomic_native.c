/* Owned test of the LOCK/XCHG bracket execution of memory_instr.h. No game or image dependency.
 *
 * The "translated" functions below are written in the exact form scripts/boot-thread-prepare.py emits (the bracket text of
 * LOCK XADD, LOCK CMPXCHG and XCHG is transcribed from the translated pool, with its repeated loads of the operand and
 * its register updates before the store), compiled with the same forced macros as the pool. Each guest thread has its
 * own CPU structure; the memory is plain owned bytes.
 */
#include <stdint.h>
#define LIFT_HAVE_STDINT 1
#define FGO_LIFT_GENERATED_CODE 1
#include "memory_instr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
/* POSIX hosts: the same contention workers on pthreads */
#include <pthread.h>
#include <immintrin.h>
typedef int LONG;
#define YieldProcessor() _mm_pause()
#define _aligned_malloc(bytes, alignment) aligned_alloc((alignment), (bytes))
#define _aligned_free free
typedef long long LONG64;
static inline LONG64 InterlockedIncrement64(volatile LONG64 *p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
#endif

#define CHECK(x) do { if(!(x)){fprintf(stderr,"lift atomic check line %d failed: %s\n",__LINE__,#x);return 1;}++checks; } while(0)
#define RAX 0x0
#define RCX 0x8
#define ZF 0x206

static volatile LONG64 retries,entered,violations;
void fgo_lift_atomic_enter(cpu_t *s,u64 address,unsigned bytes,unsigned rva,unsigned kind){(void)s;(void)address;(void)bytes;(void)rva;(void)kind;InterlockedIncrement64(&entered);}
void fgo_lift_atomic_retry(cpu_t *s){(void)s;InterlockedIncrement64(&retries);}
void fgo_lift_atomic_violation(cpu_t *s,u64 address,unsigned bytes){(void)s;(void)address;(void)bytes;InterlockedIncrement64(&violations);fprintf(stderr,"bracket access violation\n");abort();}
void guest_fault(cpu_t *s,const char *what){(void)s;(void)what;abort();}

/* LOCK XADD dword [RAX], ECX (pool: 0xbe1d23). Four loads of the operand; ECX is overwritten before the store. */
static void f_xadd32(cpu_t *s) {
    u8 u[1024]; LIFT_ATOMIC_LOCALS
    u64 lift_atomic_addr_be1d23=0; int lift_atomic_live_be1d23=0;
    lift_atomic_addr_be1d23=(u64)(R64(0x0));
    fgo_lift_atomic_begin(s,lift_atomic_addr_be1d23,4,0xbe1d23,1); lift_atomic_live_be1d23=1;
    U32(112) = LD32(lift_atomic_addr_be1d23);
    FW(0x200) = (u8)((u32)(U32(112) + R32(0x8)) < U32(112));
    U32(112) = LD32(lift_atomic_addr_be1d23);
    FW(0x20b) = (u8)__builtin_add_overflow((i32)U32(112), (i32)R32(0x8), &(i32){0});
    U32(112) = LD32(lift_atomic_addr_be1d23);
    U32(704) = (u32)(U32(112) + R32(0x8));
    U32(112) = LD32(lift_atomic_addr_be1d23);
    R32(0x8) = U32(112);
    R64(0x8) = (u64)R32(0x8);
    U32(112) = U32(704);
    ST32(lift_atomic_addr_be1d23, U32(112));
    FW(0x207) = (u8)((i32)U32(704) < (i32)((u32)0x0ULL));
    FW(0x206) = (u8)(U32(704) == ((u32)0x0ULL));
    if (lift_atomic_live_be1d23) { fgo_lift_atomic_end(s); lift_atomic_live_be1d23=0; }
    if (lift_atomic_live_be1d23) { fgo_lift_atomic_end(s); lift_atomic_live_be1d23=0; }
}
/* The same instruction with one simulated ordinary store of another thread between its read and its store (first
   attempt only). Deterministic: the commit must fail, the registers must be put back, the instruction must run again. */
static int interfere_once;
static void f_xadd32_interfered(cpu_t *s) {
    u8 u[1024]; LIFT_ATOMIC_LOCALS
    u64 lift_atomic_addr_1000=0; int lift_atomic_live_1000=0;
    lift_atomic_addr_1000=(u64)(R64(0x0));
    fgo_lift_atomic_begin(s,lift_atomic_addr_1000,4,0x1000,1); lift_atomic_live_1000=1;
    U32(112) = LD32(lift_atomic_addr_1000);
    U32(704) = (u32)(U32(112) + R32(0x8));
    if(interfere_once){interfere_once=0;M32(lift_atomic_addr_1000)=1000;}
    U32(112) = LD32(lift_atomic_addr_1000);
    R32(0x8) = U32(112);
    R64(0x8) = (u64)R32(0x8);
    U32(112) = U32(704);
    ST32(lift_atomic_addr_1000, U32(112));
    FW(0x206) = (u8)(U32(704) == ((u32)0x0ULL));
    if (lift_atomic_live_1000) { fgo_lift_atomic_end(s); lift_atomic_live_1000=0; }
    if (lift_atomic_live_1000) { fgo_lift_atomic_end(s); lift_atomic_live_1000=0; }
}
/* LOCK CMPXCHG dword [RDX(0x10)], ECX with EAX (pool: 0x144193): the store is on the equal branch only. */
static void f_cmpxchg32(cpu_t *s) {
    u8 u[1024]; LIFT_ATOMIC_LOCALS
    u64 lift_atomic_addr_144193=0; int lift_atomic_live_144193=0;
    U64(0) = R64(0x10);
    lift_atomic_addr_144193=(u64)(U64(0));
    fgo_lift_atomic_begin(s,lift_atomic_addr_144193,4,0x144193,1); lift_atomic_live_144193=1;
    U32(32) = LD32(lift_atomic_addr_144193);
    U32(224) = U32(32);
    FW(0x200) = (u8)(R32(0x0) < U32(224));
    U32(240) = (u32)(R32(0x0) - U32(224));
    FW(0x206) = (u8)(U32(240) == ((u32)0x0ULL));
    if (LIFT_COND(FR(0x206))) goto L_140144193_17;
    R32(0x0) = U32(224);
    R64(0x0) = (u64)R32(0x0);
    goto L_140144193_19;
 L_140144193_17: ;
    U32(32) = R32(0x8);
    ST32(lift_atomic_addr_144193, U32(32));
 L_140144193_19: ;
    if (lift_atomic_live_144193) { fgo_lift_atomic_end(s); lift_atomic_live_144193=0; }
    if (lift_atomic_live_144193) { fgo_lift_atomic_end(s); lift_atomic_live_144193=0; }
}
/* XCHG byte [RDX], AL (pool: 0xc010e3). */
static void f_xchg8(cpu_t *s) {
    u8 u[1024]; LIFT_ATOMIC_LOCALS
    u64 lift_atomic_addr_c010e3=0; int lift_atomic_live_c010e3=0;
    lift_atomic_addr_c010e3=(u64)(R64(0x10));
    fgo_lift_atomic_begin(s,lift_atomic_addr_c010e3,1,0xc010e3,2); lift_atomic_live_c010e3=1;
    U8(32) = LD8(lift_atomic_addr_c010e3);
    U8(608) = U8(32);
    U8(32) = R8(0x0);
    ST8(lift_atomic_addr_c010e3, U8(32));
    R8(0x0) = U8(608);
    if (lift_atomic_live_c010e3) { fgo_lift_atomic_end(s); lift_atomic_live_c010e3=0; }
    if (lift_atomic_live_c010e3) { fgo_lift_atomic_end(s); lift_atomic_live_c010e3=0; }
}
/* XCHG qword [RDX], RAX. */
static void f_xchg64(cpu_t *s) {
    u8 u[1024]; LIFT_ATOMIC_LOCALS
    u64 lift_atomic_addr_2000=0; int lift_atomic_live_2000=0;
    lift_atomic_addr_2000=(u64)(R64(0x10));
    fgo_lift_atomic_begin(s,lift_atomic_addr_2000,8,0x2000,2); lift_atomic_live_2000=1;
    U64(32) = LD64(lift_atomic_addr_2000);
    U64(608) = U64(32);
    U64(32) = R64(0x0);
    ST64(lift_atomic_addr_2000, U64(32));
    R64(0x0) = U64(608);
    if (lift_atomic_live_2000) { fgo_lift_atomic_end(s); lift_atomic_live_2000=0; }
    if (lift_atomic_live_2000) { fgo_lift_atomic_end(s); lift_atomic_live_2000=0; }
}
/* A bracket that only stores (no load of the operand): an unconditional atomic exchange. */
static void f_store_only32(cpu_t *s) {
    u8 u[64]; LIFT_ATOMIC_LOCALS
    u64 lift_atomic_addr_3000=0; int lift_atomic_live_3000=0;
    (void)u;
    lift_atomic_addr_3000=(u64)(R64(0x10));
    fgo_lift_atomic_begin(s,lift_atomic_addr_3000,4,0x3000,2); lift_atomic_live_3000=1;
    ST32(lift_atomic_addr_3000, R32(0x0));
    if (lift_atomic_live_3000) { fgo_lift_atomic_end(s); lift_atomic_live_3000=0; }
}
/* Ordinary accesses of translated code: single host loads and stores. */
static void f_store8(cpu_t *s) { LIFT_ATOMIC_LOCALS (void)lift_atomic_tx; ST8(R64(0x10), R8(0x0)); }
static void f_store32(cpu_t *s) { LIFT_ATOMIC_LOCALS (void)lift_atomic_tx; ST32(R64(0x10), R32(0x0)); }
static void f_load64(cpu_t *s) { LIFT_ATOMIC_LOCALS (void)lift_atomic_tx; R64(0x0) = LD64(R64(0x10)); }
/* 16-byte accesses (MOVUPS [RDX], XMM0 / MOVUPS XMM0, [RDX]): one instruction each, never two halves. */
static void f_store128(cpu_t *s) { LIFT_ATOMIC_LOCALS (void)lift_atomic_tx; ST128(R64(0x10), R128(0x1200)); }
static void f_load128(cpu_t *s) { LIFT_ATOMIC_LOCALS (void)lift_atomic_tx; R128(0x1200) = LD128(R64(0x10)); }

/* ---- workers ---- */
enum { THREADS=4 };
typedef struct { int kind; u8 *memory; u64 *plain_counter; unsigned rounds; int failed; u64 sum; } job;
static volatile LONG go;
#ifdef _WIN32
static DWORD WINAPI worker(LPVOID p) {
#else
static void *worker(void *p) {
#endif
    job *j=p; cpu_t *s=calloc(1,sizeof *s); if(!s){j->failed=1;return 0;}
    while(!go)YieldProcessor();
    for(unsigned i=0;i<j->rounds && !j->failed;++i) {
        switch(j->kind) {
        case 0: /* exact shared counter: LOCK XADD [mem], 1 */
            R64(RAX)=(u64)j->memory; R64(RCX)=1; f_xadd32(s); j->sum+=R32(RCX); break;
        case 1: /* spin lock: LOCK CMPXCHG acquire (0 -> 1), ordinary store release; protects a plain counter */
            for(;;){ R64(0x10)=(u64)j->memory; R64(RAX)=0; R64(RCX)=1; f_cmpxchg32(s); if(R8(ZF))break; if(R32(RAX)!=1){j->failed=1;break;} YieldProcessor(); }
            ++*j->plain_counter;
            R64(0x10)=(u64)j->memory; R64(RAX)=0; f_store32(s); break;
        case 2: /* spin lock: XCHG byte acquire, ordinary byte store release */
            for(;;){ R64(0x10)=(u64)j->memory; R64(RAX)=1; f_xchg8(s); if(!R8(RAX))break; YieldProcessor(); }
            ++*j->plain_counter;
            R64(0x10)=(u64)j->memory; R64(RAX)=0; f_store8(s); break;
        case 3: /* 64-bit XCHG alternating two patterns */
            R64(0x10)=(u64)j->memory; R64(RAX)=(i&1)?0xaaaaaaaaaaaaaaaaULL:0x5555555555555555ULL; f_xchg64(s);
            { u64 seen=R64(RAX)&~0xff000000ULL; if(seen!=(0xaaaaaaaaaaaaaaaaULL&~0xff000000ULL) && seen!=(0x5555555555555555ULL&~0xff000000ULL))j->failed=1; } break;
        case 4: /* ordinary byte store inside the word the others exchange */
            R64(0x10)=(u64)(j->memory+3); R64(RAX)=0xff; f_store8(s); break;
        case 6: /* 16-byte writer: both halves always carry the same pattern */
            R64(0x10)=(u64)j->memory; R64(0x1200)=R64(0x1208)=(i&1)?0x1111111111111111ULL:0x2222222222222222ULL; f_store128(s); break;
        case 7: /* 16-byte reader: a value whose halves differ would be a torn access */
            R64(0x10)=(u64)j->memory; f_load128(s);
            if(R64(0x1200)!=R64(0x1208) || (R64(0x1200)!=0x1111111111111111ULL && R64(0x1200)!=0x2222222222222222ULL))j->failed=1; break;
        default: /* ordinary 64-bit reader: never a torn word */
            R64(0x10)=(u64)j->memory; f_load64(s);
            { u64 seen=R64(RAX),low=seen&~0xff000000ULL,byte=seen&0xff000000ULL;
              if((low!=(0xaaaaaaaaaaaaaaaaULL&~0xff000000ULL) && low!=(0x5555555555555555ULL&~0xff000000ULL)) || (byte!=0xff000000ULL && byte!=0xaa000000ULL && byte!=0x55000000ULL))j->failed=1; } break;
        }
    }
    free(s); return 0;
}
static int run(job *jobs,unsigned count) {
#ifdef _WIN32
    HANDLE handles[8]; go=0;
    for(unsigned i=0;i<count;++i){handles[i]=CreateThread(NULL,0,worker,&jobs[i],0,NULL);if(!handles[i])return 0;}
    go=1;
    if(WaitForMultipleObjects(count,handles,TRUE,60000)!=WAIT_OBJECT_0)return 0;
    for(unsigned i=0;i<count;++i)CloseHandle(handles[i]);
#else
    pthread_t threads[8]; go=0;
    for(unsigned i=0;i<count;++i)if(pthread_create(&threads[i],NULL,worker,&jobs[i]))return 0;
    go=1;
    for(unsigned i=0;i<count;++i)pthread_join(threads[i],NULL);
#endif
    for(unsigned i=0;i<count;++i)if(jobs[i].failed)return 0;
    return 1;
}

int main(void) {
    unsigned checks=0;
    cpu_t *s=calloc(1,sizeof *s); u8 *block=_aligned_malloc(256,64);
    CHECK(s && block); memset(block,0,256);
    u8 *word=block+64,*unaligned=block+129,*split=block+62; /* split: a dword operand across a cache line */

    /* Single thread: values, flags and registers of each form. */
    M32(word)=5; R64(RAX)=(u64)word; R64(RCX)=7; f_xadd32(s);
    CHECK(M32(word)==12 && R64(RCX)==5 && !R8(ZF));
    M32(word)=0xffffffffu; R64(RAX)=(u64)word; R64(RCX)=1; f_xadd32(s);
    CHECK(M32(word)==0 && R64(RCX)==0xffffffffu && R8(ZF) && R8(0x200));
    M32(word)=3; R64(0x10)=(u64)word; R64(RAX)=3; R64(RCX)=9; f_cmpxchg32(s);
    CHECK(M32(word)==9 && R8(ZF) && R64(RAX)==3);
    R64(0x10)=(u64)word; R64(RAX)=3; R64(RCX)=77; f_cmpxchg32(s);
    CHECK(M32(word)==9 && !R8(ZF) && R64(RAX)==9);
    M8(word)=0x31; R64(0x10)=(u64)word; R64(RAX)=0x1152; f_xchg8(s);
    CHECK(M8(word)==0x52 && R64(RAX)==0x1131 && M8(word+1)==0);
    M64(unaligned)=0x1122334455667788ULL; R64(0x10)=(u64)unaligned; R64(RAX)=0x8877665544332211ULL; f_xchg64(s);
    CHECK(M64(unaligned)==0x8877665544332211ULL && R64(RAX)==0x1122334455667788ULL);
    M32(word)=1; R64(0x10)=(u64)word; R64(RAX)=0xabcdef01u; f_store_only32(s);
    CHECK(M32(word)==0xabcdef01u);
    M32(split)=41; R64(RAX)=(u64)split; R64(RCX)=1; f_xadd32(s);
    CHECK(M32(split)==42 && R64(RCX)==41);
    CHECK(retries==0 && violations==0);

    /* Deterministic interference: an ordinary store lands between the instruction's read and its store. */
    M32(word)=5; interfere_once=1; R64(RAX)=(u64)word; R64(RCX)=1; R8(ZF)=1; f_xadd32_interfered(s);
    CHECK(retries==1);                         /* the first attempt was void */
    CHECK(M32(word)==1001 && R64(RCX)==1000);  /* executed again on the value the other store left, with ECX put back to 1 */
    CHECK(!R8(ZF) && !interfere_once);

    /* Contention. */
    job jobs[8]; u64 plain=0;
    memset(jobs,0,sizeof jobs); M32(word)=0;
    for(unsigned i=0;i<THREADS;++i){jobs[i].kind=0;jobs[i].memory=word;jobs[i].rounds=200000;}
    CHECK(run(jobs,THREADS) && M32(word)==THREADS*200000u);
    { u64 sum=0; for(unsigned i=0;i<THREADS;++i)sum+=jobs[i].sum; /* the values read are a permutation of 0..n-1 */
      const u64 n=(u64)THREADS*200000u; CHECK(sum==n*(n-1)/2); }
    memset(jobs,0,sizeof jobs); M32(word)=0; plain=0;
    for(unsigned i=0;i<THREADS;++i){jobs[i].kind=1;jobs[i].memory=word;jobs[i].plain_counter=&plain;jobs[i].rounds=50000;}
    CHECK(run(jobs,THREADS) && plain==THREADS*50000u && M32(word)==0);
    memset(jobs,0,sizeof jobs); M8(word)=0; plain=0;
    for(unsigned i=0;i<THREADS;++i){jobs[i].kind=2;jobs[i].memory=word;jobs[i].plain_counter=&plain;jobs[i].rounds=50000;}
    CHECK(run(jobs,THREADS) && plain==THREADS*50000u && M8(word)==0);
    /* Mixed widths: two 64-bit XCHG writers, an ordinary byte writer inside the word, an ordinary 64-bit reader. */
    memset(jobs,0,sizeof jobs); M64(word)=0xaaaaaaaaaaaaaaaaULL;
    jobs[0].kind=3;jobs[1].kind=3;jobs[2].kind=4;jobs[3].kind=5;
    for(unsigned i=0;i<4;++i){jobs[i].memory=word;jobs[i].rounds=200000;}
    CHECK(run(jobs,4));
    /* 16-byte values shared between threads: two writers, two readers, unaligned inside one cache line. */
    { u8 *pair=block+192+4; M64(pair)=M64(pair+8)=0x1111111111111111ULL;
      R64(0x10)=(u64)pair; R64(0x1200)=0x0123456789abcdefULL; R64(0x1208)=0xfedcba9876543210ULL; f_store128(s);
      CHECK(M64(pair)==0x0123456789abcdefULL && M64(pair+8)==0xfedcba9876543210ULL);
      R64(0x1200)=R64(0x1208)=0; f_load128(s);
      CHECK(R64(0x1200)==0x0123456789abcdefULL && R64(0x1208)==0xfedcba9876543210ULL);
      M64(pair)=M64(pair+8)=0x1111111111111111ULL;
      memset(jobs,0,sizeof jobs); jobs[0].kind=6;jobs[1].kind=6;jobs[2].kind=7;jobs[3].kind=7;
      for(unsigned i=0;i<4;++i){jobs[i].memory=pair;jobs[i].rounds=2000000;}
      CHECK(run(jobs,4)); }
    CHECK(violations==0);
    printf("PASS: lifted LOCK/XCHG brackets on host atomics (%u checks): XADD/CMPXCHG/XCHG widths 1/4/8, unaligned and cache-line-crossing operands, "
           "deterministic interference re-execution, %u-thread exact counter, spin locks released by ordinary stores, mixed-width aliasing; "
           "%lld brackets, %lld re-executed after interference\n",checks,(unsigned)THREADS,(long long)entered,(long long)retries);
    _aligned_free(block); free(s); return 0;
}
