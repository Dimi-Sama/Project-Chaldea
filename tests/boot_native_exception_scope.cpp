/* Actual Windows C++ exceptions observed through the production counter helper.
   No original image, guest dispatch, renderer or UI is involved. */
#include "native_exception_scope.h"
#include "worker_host.h"
#include <cstdio>
#include <cstring>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "native exception scope line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static NativeCppExceptionCounts counts;
static thread_local bool guest_active = false;

static LONG CALLBACK observed(EXCEPTION_POINTERS *exception) {
    if (exception->ExceptionRecord->ExceptionCode == 0xE06D7363)
        counts.record(guest_active);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void throw_owned() {
    throw std::runtime_error("owned native exception fixture");
}

static int caught_exception(bool active) {
    bool caught = false;
    guest_active = active;
    try {
        throw_owned();
    } catch (const std::runtime_error &exception) {
        caught = !std::strcmp(exception.what(), "owned native exception fixture");
    }
    guest_active = false;
    CHECK(caught);
    CHECK(counts.all.load(std::memory_order_relaxed) == 1);
    /* Even a caught exception during active guest execution remains a strict failure. */
    CHECK(counts.guest.load(std::memory_order_relaxed) == (active ? 1 : 0));
    return 0;
}

static uint32_t escaping_worker(void *, const fgo_boot_worker *) {
    /* This is an owned native callback, outside guest dispatch. The production
       worker host must still classify its escaping exception as a failure. */
    guest_active = false;
    throw_owned();
    return 0;
}

static int worker_exception() {
    fgo_boot_worker_host *host = nullptr;
    fgo_boot_worker *worker = nullptr;
    fgo_boot_worker_desc description{};
    description.version = FGO_BOOT_WORKER_HOST_VERSION;
    description.atomic_contract_ready = 1;
    description.creator_rva = 0x100;
    description.entry_rva = 0x200;
    description.guest_stack_bytes = UINT64_C(1) << 20;
    description.host_stack_reserve_bytes = UINT64_C(64) << 20;
    description.entry = escaping_worker;
    CHECK(fgo_boot_worker_host_create(&host) == FGO_OK);
    CHECK(fgo_boot_worker_create(host, &description, &worker) == FGO_OK);
    CHECK(fgo_boot_worker_wait_ready(host, worker, 3000) == FGO_OK);
    CHECK(fgo_boot_worker_start(host, worker) == FGO_OK);
    fgo_boot_worker_snapshot snapshot{};
    CHECK(fgo_boot_worker_join(host, worker, 3000, &snapshot) == FGO_DRIVER_ERROR);
    CHECK(snapshot.joined && snapshot.finished && snapshot.entry_executed && snapshot.callback_exception);
    CHECK(fgo_boot_worker_host_join_all(host, 3000) == FGO_DRIVER_ERROR);
    fgo_boot_worker_host_stats stats{};
    CHECK(fgo_boot_worker_host_snapshot(host, &stats) == FGO_OK);
    CHECK(stats.workers_created == 1 && stats.workers_finished == 1 && stats.workers_joined == 1);
    CHECK(stats.callback_exceptions == 1 && stats.workers_retained == 0);
    CHECK(counts.all.load(std::memory_order_relaxed) == 1);
    CHECK(counts.guest.load(std::memory_order_relaxed) == 0);
    CHECK(fgo_boot_worker_host_destroy(host) == FGO_OK);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2 || (std::strcmp(argv[1], "outside") && std::strcmp(argv[1], "inside") && std::strcmp(argv[1], "worker"))) {
        std::fprintf(stderr, "usage: boot_native_exception_scope_tests outside|inside|worker\n");
        return 2;
    }
    void *handler = AddVectoredExceptionHandler(1, observed);
    CHECK(handler);
    const int result = !std::strcmp(argv[1], "worker") ? worker_exception() : caught_exception(!std::strcmp(argv[1], "inside"));
    CHECK(RemoveVectoredExceptionHandler(handler));
    if (!result) std::printf("native exception scope %s: all=%ld guest=%ld; native handling preserved\n", argv[1],
                             counts.all.load(std::memory_order_relaxed), counts.guest.load(std::memory_order_relaxed));
    return result;
}
