/* Compiled on the player's machine with the translated chunks: the game library's only export, and the runtime calls of the
 * translated code (lift_rt.h, portable_instr.h, memory_instr.h) handed to the host. */
#include "portable_instr.h"
#undef call_indirect
#undef callother
#include "lift_rt.h"
#include "lift_funcs.h"
#include "game_module.h"

static const fgo_game_host *host;
const unsigned char *lift_entry_lean = 0;
int lift_calls_noted = 1;
int _fltused = 0;
#ifdef _WIN32
/* Named by the compiler's 128-bit division (clang_rt.builtins), which is built with MSVC stack cookies; the caller keeps its
 * result in registers across the check, so it must touch none. */
unsigned long long __security_cookie = 0x2b992ddfa232ull;
__attribute__((naked)) void __security_check_cookie(unsigned long long cookie) { __asm__("ret"); }
#endif

int lift_enter_portable(cpu_t *s, unsigned rva, unsigned long long sp0) { return host->enter(s, rva, sp0); }
void lift_note_mt(cpu_t *s, int what) { host->note(s, what); }
void call_indirect_portable(cpu_t *s, unsigned long long target, unsigned site) { host->call_indirect(s, target, site); }
void import_call(cpu_t *s, u32 slot) { host->import_call(s, slot); }
void gl_call(cpu_t *s, u32 slot) { host->gl_call(s, slot); }
void unresolved_jump(cpu_t *s, u64 target) { host->unresolved_jump(s, target); }
void callother(cpu_t *s, const char *op, void *out, int size, int nargs, const void **args) { host->callother(s, op, out, size, nargs, args); }
void guest_fault(cpu_t *s, const char *what) { host->guest_fault(s, what); }
void lift_eh_bad_resume(cpu_t *s, unsigned rva) { host->bad_resume(s, rva); }
void fgo_lift_atomic_enter(cpu_t *s, u64 address, unsigned bytes, unsigned rva, unsigned kind) { host->atomic_enter(s, address, bytes, rva, kind); }
void fgo_lift_atomic_retry(cpu_t *s) { host->atomic_retry(s); }
void fgo_lift_atomic_violation(cpu_t *s, u64 address, unsigned bytes) { host->atomic_violation(s, address, bytes); }
void fgo_boot_repaired_switch(cpu_t *s, u64 target) { host->repaired_switch(s, target); }
/* what the compiler itself calls */
void *memcpy(void *to, const void *from, size_t n) { return host->memcpy(to, from, n); }
void *memset(void *to, int value, size_t n) { return host->memset(to, value, n); }
float sqrtf(float x) { return host->sqrtf(x); }
double rint(double x) { return host->rint(x); }

#define LIFT_FN(rva, sym)
#define LIFT_EXTERN(rva, sym) void sym(cpu_t *s) { host->outside(s, rva); }
#include "lift_table.h"
#undef LIFT_FN
#undef LIFT_EXTERN
static fgo_game_function functions[] = {
#define LIFT_FN(rva, sym) {rva, sym},
#define LIFT_EXTERN(rva, sym)
#include "lift_table.h"
};
extern const fgo_game_function fgo_promoted_table[];
extern const unsigned fgo_promoted_count;

static fgo_game_module description = {FGO_GAME_MODULE_ABI, sizeof description, sizeof(cpu_t),
    sizeof functions / sizeof functions[0], functions, 0, fgo_promoted_table, &lift_entry_lean, &lift_calls_noted, FGO_GAME_IMAGE_SHA256};

#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
const fgo_game_module *fgo_game_module_open(const fgo_game_host *h) {
    if (!h || h->abi != FGO_GAME_MODULE_ABI || h->bytes != sizeof *h) return 0;
    host = h;
    description.promoted_count = fgo_promoted_count;
    return &description;
}
