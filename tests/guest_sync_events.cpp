// Owned kernel events (guest_sync.cpp, the owned runtime's SetEvent / WaitForMultipleObjects): reset kinds, wait any /
// all, timeouts, wakes from another thread, CloseHandle while waiting, and that a SetEvent wakes the threads waiting for
// that event without disturbing the others (per-wait registration).
#include "executor/guest_sync.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

using namespace gsync;
static int failures;
#define CHECK(c) do { if (!(c)) { ++failures; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
static void pause_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

int main() {
    // reset kinds
    uint64_t a = event_create(false, true), m = event_create(true, false);
    CHECK(wait_one(a, 0) == GS_WAIT_OBJECT_0); CHECK(wait_one(a, 0) == GS_WAIT_TIMEOUT);      // auto reset consumed
    CHECK(event_set(m)); CHECK(wait_one(m, 0) == GS_WAIT_OBJECT_0); CHECK(wait_one(m, 0) == GS_WAIT_OBJECT_0); // manual stays
    CHECK(event_reset(m)); CHECK(wait_one(m, 10) == GS_WAIT_TIMEOUT);
    // wait any / all
    uint64_t h[2] = {event_create(false, false), event_create(false, false)};
    CHECK(event_set(h[1])); CHECK(wait_many(2, h, false, 0) == GS_WAIT_OBJECT_0 + 1);
    CHECK(event_set(h[0])); CHECK(wait_many(2, h, true, 10) == GS_WAIT_TIMEOUT);              // only one set
    CHECK(event_set(h[1])); CHECK(wait_many(2, h, true, 0) == GS_WAIT_OBJECT_0);
    CHECK(wait_many(2, h, false, 0) == GS_WAIT_TIMEOUT);                                       // both consumed
    // a wake from another thread, an infinite wait
    { std::thread t([&] { pause_ms(30); event_set(h[0]); });
      CHECK(wait_one(h[0], GS_INFINITE) == GS_WAIT_OBJECT_0); t.join(); }
    // close while waiting
    { uint64_t c = event_create(false, false); std::atomic<uint32_t> r{1};
      std::thread t([&] { r = wait_one(c, GS_INFINITE); });
      pause_ms(30); CHECK(handle_close(c)); t.join(); CHECK(r == GS_WAIT_FAILED); }
    // many waiters on separate events: each SetEvent releases exactly its own waiter, events created meanwhile
    {
        const int n = 16; std::vector<uint64_t> ev(n); for (auto &e : ev) e = event_create(false, false);
        std::atomic<int> woken{0}; std::vector<std::thread> ts;
        for (int i = 0; i < n; ++i) ts.emplace_back([&, i] { if (wait_one(ev[i], 5000) == GS_WAIT_OBJECT_0) ++woken; });
        pause_ms(30);
        for (int i = 0; i < 64; ++i) handle_close(event_create(true, false));                   // the event table grows
        for (int i = 0; i < n; ++i) { event_set(ev[i]); pause_ms(2); }
        for (auto &t : ts) t.join();
        CHECK(woken == n);
    }
    // a producer / consumer storm: no lost wake-up
    {
        uint64_t e = event_create(false, false); std::atomic<int> got{0};
        std::thread c([&] { for (int i = 0; i < 20000; ++i) if (wait_one(e, 2000) == GS_WAIT_OBJECT_0) ++got; else break; });
        for (int i = 0; i < 20000; ++i) { event_set(e); while (got.load() <= i && got.load() < 20000) std::this_thread::yield(); }
        c.join(); CHECK(got == 20000);
    }
    std::printf("%s (%d failures)\n", failures ? "FAILED" : "passed", failures);
    return failures ? 1 : 0;
}
