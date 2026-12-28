/* The library's text streams in Rust (guest_streams.h), and what they need of this executor. Included by whole_boot.cpp
 * instead of guest_msvcp_streams.inc. */
extern "C" {
#include "guest_streams.h"
}
namespace gms {
/* a function that the game can call: translated code through the guest's exceptions, a host function directly */
static int call(void *thread, cpu_t *s, u64 fn, const u64 *arguments, int count, u64 *result) {
    GT *t = (GT *)thread; const u64 saved_ret = t->cur_ret; const int saved_imp = t->cur_imp;
    bool ok = true;
    if (fn >= HOSTFN_BASE && fn < HOSTFN_BASE + 16 * (u64)HF_LIMIT) {
        const auto at = [&](int i) { return i < count ? arguments[i] : 0; };
        R64(RCX) = at(0); R64(RDX) = at(1); R64(R8_) = at(2); R64(R9_) = at(3);
        hostfn(t, s, (unsigned)((fn - HOSTFN_BASE) / 16), saved_ret);
        *result = R64(RAX);
    } else ok = geh_callback_n(s, saved_ret, fn, arguments, count, result) == 0;
    t->cur_ret = saved_ret; t->cur_imp = saved_imp;
    return ok;
}
/* a slot of a derived class's table that is only the import of the base's own _Lock or _Unlock */
static int does_nothing(u64 fn) {
    if (!in_image(fn)) return 0;
    const unsigned char *b = (const unsigned char *)(uintptr_t)fn;
    if (b[0] != 0xFF || b[1] != 0x25) return 0;
    const struct imp *im = find_import((u32)(fn - GUEST_IMAGE_BASE + 6 + *(const int *)(b + 2)));
    return im && (!strcmp(im->name, "?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ") ||
                  !strcmp(im->name, "?_Unlock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ"));
}
static void unsupported(void *thread, cpu_t *s, const char *what) {
    snprintf(stop.symbol, sizeof stop.symbol, "MSVCP140.dll!%s", what); stop.ret = ((GT *)thread)->cur_ret;
    guest_abort(s, "owned C++ library: this behaviour is not provided", 0);
}
static void log(void *thread, const char *text) { blogf("portable.msvcp %s (from %llx)", text, rva_or(((GT *)thread)->cur_ret)); }
static u64 host_function(const char *name, adapter fn);
static void standard_error(const void *bytes, size_t count) { fwrite(bytes, 1, count, stderr); }
static void init() {
    static const fgo_guest_streams_host host = {call, does_nothing, unsupported, log,
        [](const char *name, fgo_guest_adapter fn) { return host_function(name, (adapter)fn); }, standard_error};
    fgo_guest_streams_init(&host);
}
static adapter lookup(const char *name) { return (adapter)fgo_guest_streams_lookup(name); }
static u64 data_object(const char *name) { return fgo_guest_streams_data(name); }
}
