/* worker_host.h is in Rust (src/runtime-rs/src/guest/workers.rs). Here is only what catches a C++ exception that comes out of
   a thread's entry or out of its observer: Rust cannot. */
#include "worker_host.h"

namespace {
bool call_entry(fgo_boot_worker_entry_fn entry, void *user, const fgo_boot_worker *worker, uint32_t *code) {
    try { *code = entry(user, worker); return false; } catch (...) { return true; }
}
bool call_observer(fgo_boot_worker_observer_fn observe, void *user, const fgo_boot_worker_event *event) {
    try { observe(user, event); return false; } catch (...) { return true; }
}
struct Calls { decltype(&call_entry) entry; decltype(&call_observer) observe; };
const Calls CALLS = {call_entry, call_observer};
}
extern "C" fgo_status fgo_boot_worker_host_create_with(const Calls *calls, fgo_boot_worker_host **out);
extern "C" fgo_status fgo_boot_worker_host_create(fgo_boot_worker_host **out) { return fgo_boot_worker_host_create_with(&CALLS, out); }
