/* A program of our own, compiled for the test in recompile.rs, then recompiled by fgo-recomp: both must give the same results.
 * Every function is exported, takes two numbers and gives one back. */
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned u32; typedef unsigned long long u64;
typedef signed char i8; typedef short i16; typedef int i32; typedef long long i64;
#define F __declspec(dllexport) __attribute__((noinline)) u64

static const u32 numbers[16] = {3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9, 7, 9, 0x80000001u};
static u64 cell;
static u8 bytes[64];
static u32 words[64];
int _fltused = 0;

F arithmetic(u64 a, u64 b) { u64 x = a * 0x9e3779b97f4a7c15ull + b; x ^= x >> 29; x -= (u32)b * 7u; return x + ((x << 13) | (x >> 51)); }
F shifts(u64 a, u64 b) { return (a << (b & 63)) ^ (a >> (b & 31)) ^ (u64)((i64)a >> (b & 63)) ^ (u32)((u32)a << (b & 31)) ^ (u64)(i64)((i32)a >> (b & 31)); }
F narrow(u64 a, u64 b) { return (u64)(i64)(i8)a + (u64)(i64)(i16)b * 3 + (u8)(a + b) + (u16)(a - b) + (u64)(i64)(i32)(a ^ b); }
F divide(u64 a, u64 b) { return a / (b | 1) + a % (b | 1) + (u64)((i64)(a >> 1) / (i64)((b >> 2) | 1)) + (u32)a / ((u32)b | 1) + (u64)(i64)((i32)(a >> 1) % (i32)((b & 0xffff) | 1)); }
F wide(u64 a, u64 b) { unsigned __int128 p = (unsigned __int128)a * b; p += ((unsigned __int128)b << 64) | a; p -= a; return (u64)(p >> 64) ^ (u64)p; }
F compare(u64 a, u64 b) { u64 r = 0; if (a < b) r |= 1; if ((i64)a < (i64)b) r |= 2; if ((u32)a <= (u32)b) r |= 4; if ((i8)a > (i8)b) r |= 8; if (a == b) r |= 16; if ((i32)(a - b) < 0) r |= 32; return r; }
F bits(u64 a, u64 b) { u64 v = a | 1; return (u64)__builtin_ctzll(v) + (u64)__builtin_clzll(v) * 64 + (u64)__builtin_bswap64(b) + ((a >> (b & 63)) & 1); }
F table(u64 a, u64 b) { u64 sum = b; for (u32 i = 0; i < 16; ++i) sum = sum * 31 + numbers[(i + a) & 15]; return sum; }
F fibonacci(u64 a, u64 b) { a &= 15; return a < 2 ? a + (b & 1) : fibonacci(a - 1, b) + fibonacci(a - 2, b); }
F store(u64 a, u64 b) { for (u32 i = 0; i < 64; ++i) { bytes[i] = (u8)(a >> (i & 31)); words[i] = (u32)b * i; } u64 sum = 0; for (u32 i = 0; i < 64; ++i) sum += (u64)bytes[i] * words[63 - i]; return sum; }
F copy(u64 a, u64 b) { u8 to[40]; for (u32 i = 0; i < 40; ++i) bytes[i] = (u8)(a + i * b); void *d = to; const void *s = bytes; u64 n = 40; __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory"); u64 sum = 0; for (u32 i = 0; i < 40; ++i) sum = sum * 131 + to[i]; return sum; }
F locked(u64 a, u64 b) {
    __atomic_store_n(&cell, a, __ATOMIC_SEQ_CST);
    u64 r = __atomic_fetch_add(&cell, b, __ATOMIC_SEQ_CST);
    r ^= __atomic_exchange_n(&cell, r * 3, __ATOMIC_SEQ_CST);
    u64 expected = a * 3; r += __atomic_compare_exchange_n(&cell, &expected, b, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    expected = 1; r += __atomic_compare_exchange_n(&cell, &expected, 7, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST) * 2 + expected;
    __atomic_fetch_sub((u32 *)&cell, 5u, __ATOMIC_SEQ_CST);
    return r + cell;
}
F reals(u64 a, u64 b) {
    double x = (double)(i64)a / 1024.0, y = (double)(i32)b + 0.5, z = x * y - x / y; float f = (float)(i32)a * 0.25f + (float)y;
    u64 r = 0; double w = x < y ? z : -z; float g = f > 100.0f ? f - 1.0f : f; __builtin_memcpy(&r, &w, 8); u32 q; __builtin_memcpy(&q, &g, 4);
    return r ^ q ^ (u64)(i64)(i32)(y * 0.001) ^ ((u64)(x == y) << 40);
}
F roots(u64 a, u64 b) { double x; __asm__("sqrtsd %1, %0" : "=x"(x) : "x"((double)(a >> 12))); u64 r; __builtin_memcpy(&r, &x, 8); return r + (u64)(i64)(x + (double)(b >> 40)); }

static u64 (*const pointers[4])(u64, u64) = {arithmetic, shifts, compare, table};
F pointer(u64 a, u64 b) { return pointers[a & 3](b, a) + 1; }

/* a jump table as the compiler of the game makes them: offsets from its own start */
__declspec(dllexport) __attribute__((naked)) u64 jumps(u64 a, u64 b) {
    __asm__("leaq cases(%rip), %rax\n andl $3, %ecx\n movslq (%rax,%rcx,4), %rcx\n addq %rcx, %rax\n jmpq *%rax\n"
            "case0: leaq 1(%rdx), %rax\n retq\n case1: leaq (%rdx,%rdx,4), %rax\n retq\n case2: movq %rdx, %rax\n notq %rax\n jmp case0+4\n case3: xorl %eax, %eax\n retq\n"
            ".section .rdata,\"dr\"\n .globl cases\n .p2align 2\n cases: .long case0-cases, case1-cases, case2-cases, case3-cases\n .text\n");
}
