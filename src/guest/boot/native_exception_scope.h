#ifndef FGO_BOOT_NATIVE_EXCEPTION_SCOPE_H
#define FGO_BOOT_NATIVE_EXCEPTION_SCOPE_H

#include <atomic>

/* Passive first-chance accounting: record provenance, never handle an exception.
   The VEH caller supplies whether this native thread is actively executing guest code. */
struct NativeCppExceptionCounts {
    std::atomic<long> all{0}, guest{0};

    void record(bool guest_active) noexcept {
        all.fetch_add(1, std::memory_order_relaxed);
        if (guest_active) guest.fetch_add(1, std::memory_order_relaxed);
    }
};
static_assert(std::atomic<long>::is_always_lock_free,
              "Native exception observation requires lock-free, nonallocating counters");

#endif
