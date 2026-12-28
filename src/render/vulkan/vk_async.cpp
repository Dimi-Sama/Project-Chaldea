/* The guest stream's thread (vk_async.h) for the backend; vk_present_rust.cpp has the same functions over the Rust one. */
#include "vk_internal.h"
#include "vk_async.h"
namespace fgovk {
void vk_stream_start(Device *d, GLExec *e, StreamCall call, size_t bytes) { AsyncStream *q = new AsyncStream(); q->start(d, e, call, bytes); d->async = q; }
int vk_stream_defer(Device *d, const char *name, const fgo_stream_args *a) { return d->async ? async_defer(*d->async, name, a) : 0; }
void vk_stream_drain(Device *d) { if (d->async) d->async->drain(); }
void *vk_stream_lane_queue() { return nullptr; } /* only the Rust version has it (stream.rs, lane) */
void vk_stream_presented(Device *, GLExec *) {} /* the Rust version answers queries from what it notes here (answers.rs) */
bool vk_stream_on_thread(Device *d) { return d->async && fgo_host_thread_id() == d->async->worker_tid.load(std::memory_order_relaxed); }
fgo_status vk_stream_failure(Device *d, const char **name) {
    AsyncStream *q = d->async; if (!q || !q->failure) return FGO_OK;
    *name = q->failure_reported ? nullptr : q->failed_name; q->failure_reported = true; return q->failure;
}
void vk_stream_stop(Device *d, StreamCounts *c) {
    AsyncStream *q = d->async; q->shutdown();
    *c = {q->deferred, q->payload_bytes, q->drains, q->drain_waits, (uint64_t)((double)q->drain_ticks * 1e9 / (double)fgo_host_tick_hz()), q->full_waits};
    d->async = nullptr; delete q;
}
}
