/* The translated game as a library of its own, made on the player's machine from the player's own ago.exe
 * (apps/recomp-rs). The runtime that is distributed contains none of it (FGO_GAME_MODULE, docs/RECOMPILE.md).
 *
 * Both sides are compiled from this header. The library calls the runtime through fgo_game_host and nothing else; it has
 * no C runtime and no other import. */
#ifndef FGO_GAME_MODULE_H
#define FGO_GAME_MODULE_H
#ifdef __cplusplus
extern "C" {
#endif
struct cpu;
/* Change it with any change of this file, of the processor state (lift_rt.h, eh_instr.h) or of the calls below. */
#define FGO_GAME_MODULE_ABI 1u

typedef struct fgo_game_host {
    unsigned abi, bytes;
    /* a function the translation does not contain was called; never returns */
    void (*outside)(struct cpu *, unsigned rva);
    int (*enter)(struct cpu *, unsigned rva, unsigned long long sp0);
    void (*note)(struct cpu *, int what);
    void (*call_indirect)(struct cpu *, unsigned long long target, unsigned site);
    void (*import_call)(struct cpu *, unsigned slot);
    void (*gl_call)(struct cpu *, unsigned slot);
    void (*unresolved_jump)(struct cpu *, unsigned long long target);
    void (*callother)(struct cpu *, const char *op, void *out, int out_size, int nargs, const void **args);
    void (*guest_fault)(struct cpu *, const char *what);
    void (*bad_resume)(struct cpu *, unsigned rva);
    void (*atomic_enter)(struct cpu *, unsigned long long address, unsigned bytes, unsigned rva, unsigned kind);
    void (*atomic_retry)(struct cpu *);
    void (*atomic_violation)(struct cpu *, unsigned long long address, unsigned bytes);
    void (*repaired_switch)(struct cpu *, unsigned long long target);
    void *(*memcpy)(void *, const void *, unsigned long long);
    void *(*memset)(void *, int, unsigned long long);
    float (*sqrtf)(float);
    double (*rint)(double);
} fgo_game_host;

typedef struct fgo_game_function { unsigned rva; void (*f)(struct cpu *); } fgo_game_function;

typedef struct fgo_game_module {
    unsigned abi, bytes, cpu_bytes;
    /* every translated function by address; the runtime may replace entries */
    unsigned function_count;
    fgo_game_function *functions;
    unsigned promoted_count;
    const fgo_game_function *promoted;
    /* switches of the inline entry path (portable_instr.h), written by the runtime */
    const unsigned char **entry_lean;
    int *calls_noted;
    /* SHA-256 of the ago.exe it was made from */
    const char *image_sha256;
} fgo_game_module;

typedef const fgo_game_module *(*fgo_game_module_open_fn)(const fgo_game_host *);
#define FGO_GAME_MODULE_OPEN "fgo_game_module_open"

/* Runtime side (src/runtime-rs/src/guest/game_module.rs, game_module.cpp without cargo): loads the library named by FGO_GAME_CODE, else the one beside the program. Null, with a
 * line on stderr, when there is none or it was made for another runtime. Loaded once, never unloaded. */
const fgo_game_module *fgo_game_module_load(const fgo_game_host *host);
const fgo_game_module *fgo_game_module_loaded(void);
#ifdef __cplusplus
}
#endif
#endif
