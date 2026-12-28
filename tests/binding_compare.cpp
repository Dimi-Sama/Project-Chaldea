/* Which functions of the system the game may reach, its modules' handles and its environment: guest_binding.inc against the
 * Rust version (src/runtime-rs/src/guest/binding.rs). Every name of the lists, names of the C++ library made of their
 * parts, and damaged ones.
 *
 * binding_compare <rounds> */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#define fgo_binding_kind old_kind
#define fgo_modules_create old_create
#define fgo_modules_destroy old_destroy
#define fgo_modules_handle old_handle
#define fgo_modules_name old_name
#define fgo_binding_variable old_variable
#include "guest_binding.inc"
#undef fgo_binding_kind
#undef fgo_modules_create
#undef fgo_modules_destroy
#undef fgo_modules_handle
#undef fgo_modules_name
#undef fgo_binding_variable
extern "C" {
uint32_t fgo_binding_kind(const char *, uint32_t);
fgo_modules *fgo_modules_create(void);
void fgo_modules_destroy(fgo_modules *);
uint64_t fgo_modules_handle(fgo_modules *, const char *);
const char *fgo_modules_name(const fgo_modules *, uint64_t);
const char *fgo_binding_variable(const char *const *, const char *);
}
typedef unsigned long long u64;
static uint64_t state = 88172645463325252ull, calls, differences, kinds[9], found, missing;
static uint32_t below(uint32_t n) { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return (uint32_t)((state * 0x2545f4914f6cdd1dull >> 7) % n); }
static bool one_in(uint32_t n) { return !below(n); }
static void differ(const char *what, const std::string &name, u64 a, u64 b) { if (++differences <= 10) printf("%s \"%s\": C++ %llx, Rust %llx\n", what, name.c_str(), a, b); }
static void kind(const std::string &name) { for (uint32_t cpp = 0; cpp < 2; ++cpp) { const uint32_t a = old_kind(name.c_str(), cpp), b = fgo_binding_kind(name.c_str(), cpp); ++calls; if (a < 9) ++kinds[a]; if (a != b) differ("kind", name, a, b); } }
static std::string damaged(std::string s) { if (s.empty()) return "x"; const size_t at = below((uint32_t)s.size()); switch (below(4)) { case 0: s.erase(at, 1); break; case 1: s.insert(at, 1, "aZ_@?0"[below(6)]); break; case 2: s[at] ^= 0x20; if (!s[at]) s[at] = 'q'; break; default: s.resize(at); } return s; }
template <class T> static const char *pick(const T &list) { return list[below((uint32_t)(sizeof list / sizeof *list))]; }
int main(int argc, char **argv) {
    u64 rounds = argc > 1 ? strtoull(argv[1], nullptr, 0) : 0; if (!rounds) rounds = 300000;
    std::vector<std::string> names;
    for (auto *n : PASS_I) names.push_back(n); for (auto *n : PASS_F1) names.push_back(n); for (auto *n : PASS_F2) names.push_back(n);
    for (auto *n : PASS_D1) names.push_back(n); for (auto *n : PASS_D2) names.push_back(n); for (auto *n : PASS_RD) names.push_back(n);
    for (auto &n : names) { kind(n); if (!old_kind(n.c_str(), 0)) { printf("not allowed: %s\n", n.c_str()); ++differences; } }
    /* names that the game imports, and the way of each */
    static const struct { const char *name; uint32_t kind; } GAME[] = {
        {"??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@M@Z", FGO_BINDING_THIS_F}, {"??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@N@Z", FGO_BINDING_THIS_D},
        {"??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@_N@Z", FGO_BINDING_INTEGERS}, {"??6?$basic_ostream@_WU?$char_traits@_W@std@@@std@@QEAAAEAV01@_K@Z", FGO_BINDING_INTEGERS},
        {"??6?$basic_ostream@DU?$char_traits@D@std@@@std@@QEAAAEAV01@P6AAEAV01@AEAV01@@Z@Z", FGO_BINDING_INTEGERS}, {"?_Xlength_error@std@@YAXPEBD@Z", FGO_BINDING_NONE}};
    for (auto &g : GAME) { kind(g.name); if (fgo_binding_kind(g.name, 1) != g.kind || fgo_binding_kind(g.name, 0)) { printf("wrong way: %s\n", g.name); ++differences; } }
    static const char *const CLASSES[] = {"basic_ios@", "basic_ostream@", "basic_istream@", "basic_iostream@", "basic_streambuf@", "ios_base@", "locale@", "codecvt@", "codecvt_base@", "ctype@", "_Lockit@", "?setw@std@@", "?_BADOFF@std@@", "_Locinfo@", "ctype_base@", "?_Getctype@", "?_Getcvt@", "exception@", "thread@"};
    static const char *const NEVER[] = {"?_X", "?_Throw", "_Thrd_start", "Concurrency", "ExceptionPtr", "?_Fiopen", "_Random_device", "?uncaught_exception", "?_Rethrow"};
    static const char *const FIRST[] = {"??6?$", "??5?$", "??0?$", "?sync@?$", "??6", ""}, *const LAST[] = {"QEAAAEAV01@N@Z", "QEAAAEAV01@O@Z", "QEAAAEAV01@M@Z", "QEAAAEAV01@H@Z", "V01@N@Z", "@Z", ""};
    static const char *const MODULES[] = {"kernel32", "KERNEL32.dll", "Kernel32.DLL", "user32.dll", "a", "abcd", "abcde", "x.dll", ".dll", "", "opengl32", "ntdll.dll.dll", "d\xe9j\xc0.dll"};
    for (u64 n = 0; n < rounds; ++n) {
        kind(one_in(3) ? damaged(names[below((uint32_t)names.size())]) : std::string(pick(FIRST)) + pick(CLASSES) + (one_in(4) ? pick(NEVER) : "DU?$char_traits@D@std@@@std@@") + pick(LAST));
        if (n % 16 == 0) kind(damaged(GAME[below(6)].name));
        if (n % 64) continue;
        fgo_modules *m[2] = {old_create(), fgo_modules_create()}; std::vector<u64> handles;
        for (uint32_t k = below(20); k; --k) { const std::string name = one_in(6) ? damaged(pick(MODULES)) : pick(MODULES); const u64 a = old_handle(m[0], name.c_str()), b = fgo_modules_handle(m[1], name.c_str()); ++calls; if (a != b) differ("handle", name, a, b); handles.push_back(a); }
        for (uint32_t k = 0; k < 12; ++k) { const u64 h = handles.empty() || one_in(4) ? 0x7e5600000000ull + (u64)below(30) * 0x8000 - (one_in(5) ? 0x20000 : 0) : handles[below((uint32_t)handles.size())] + (one_in(5) ? below(0x10000) : 0); const char *a = old_name(m[0], h), *b = fgo_modules_name(m[1], h); ++calls; if (strcmp(a, b)) differ(a, b, h, h); }
        old_destroy(m[0]); fgo_modules_destroy(m[1]);
        static const char *const VARIABLES[] = {"PATH=C:\\x", "path=second", "A=", "=C:=C:\\", "TEMP", "FGO=1=2", "Temp=t", "", "LONGNAME=v"}, *const ASKED[] = {"PATH", "Path", "a", "", "=C:", "TEMP", "fgo", "FGO=1", "LONG", "longname", "none"};
        const char *block[8] = {}; for (uint32_t k = below(8), i = 0; i < k; ++i) block[i] = pick(VARIABLES); const char *asked = pick(ASKED), *a = old_variable(block, asked), *b = fgo_binding_variable(block, asked); ++calls; ++(a ? found : missing); if (a != b) differ("variable", asked, (u64)a, (u64)b);
    }
    if (old_kind(nullptr, 1) || fgo_binding_kind(nullptr, 1) || fgo_modules_handle(nullptr, "x") || *fgo_modules_name(nullptr, 1) || fgo_binding_variable(nullptr, "x") || old_variable(nullptr, "x")) { puts("a null"); ++differences; }
    fgo_modules_destroy(nullptr);
    printf("%llu calls; kinds", (u64)calls); for (uint64_t k : kinds) printf(" %llu", (u64)k); printf("; %llu variables found, %llu not\n", (u64)found, (u64)missing);
    for (uint64_t k : kinds) if (rounds >= 100000 && !k) { puts("not tried enough"); ++differences; } if (rounds >= 100000 && (found < 300 || missing < 300)) { puts("not tried enough"); ++differences; }
    printf("%s: %llu differences\n", differences ? "FAIL" : "PASS", (u64)differences); return differences != 0;
}
