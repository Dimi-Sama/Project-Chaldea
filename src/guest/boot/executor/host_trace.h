/* Event trace and allocation tracker shared by the runners and the native oracles (Tracks R4, R5).
 *
 * One context per thread. Allocations made by translated code are recorded at its malloc / free imports;
 * allocations of the NATIVE library are recorded by the replacement operator new / delete below, so both kinds
 * appear in one sequence and a block allocated on one side may be released on the other.
 *
 * Include it in exactly one translation unit per program.
 */
#ifndef HOST_TRACE_H
#define HOST_TRACE_H

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

/* ---- trace and allocation tracker (one context per thread) ---- */
namespace tr {

enum { MAX_ALLOC = 65536 };

struct Ctx {
    FILE *out = nullptr;
    bool tracing = false;       /* allocations are recorded and printed */
    void *ptr[MAX_ALLOC];
    int n = 0;                  /* allocations recorded in this scenario */
    long live = 0;
    int attempts = 0;           /* allocation attempts since arm() */
    int fail_at = -1;           /* attempt index that fails, -1 = none */
    size_t limit = (size_t)1 << 30; /* owned policy: a single request above 1 GiB always fails */
    bool leak_frees = false;    /* sensitivity runs only */
    bool quiet = false;         /* track every block, but print no allocation events */
    bool fast = false;          /* count only: no block table (large documents) */
    bool keep_untracked = false; /* a release of an address that is not a tracked block is counted, not passed to free */
    unsigned long long total_allocs = 0, total_frees = 0, total_bytes = 0, untracked_frees = 0, failed_allocs = 0;
    long peak_live = 0;
};

static thread_local Ctx *ctx;

static void line(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(ctx->out, fmt, ap);
    va_end(ap);
    fputc('\n', ctx->out);
}

/* One traced allocation attempt. Returns null when the policy says this attempt fails. */
static void *alloc(size_t n) {
    Ctx *c = ctx;
    int attempt = c->attempts++;
    if (n > c->limit || attempt == c->fail_at) {
        if (!c->quiet) line("new %llu fail", (unsigned long long)n);
        c->failed_allocs++;
        return nullptr;
    }
    void *p = malloc(n ? n : 1);
    if (!p) abort();
    if (!c->fast) {
        if (c->n < MAX_ALLOC) c->ptr[c->n] = p;
        c->n++;
    }
    c->live++;
    c->total_allocs++;
    c->total_bytes += n;
    if (c->live > c->peak_live) c->peak_live = c->live;
    if (!c->quiet) line("new %llu", (unsigned long long)n);
    return p;
}

static void release(void *p) {
    Ctx *c = ctx;
    if (!p) return;
    if (c->leak_frees) return;
    c->total_frees++;
    if (c->fast) { /* large documents: balance only */
        c->live--;
        free(p);
        return;
    }
    int idx = -1;
    for (int i = (c->n < MAX_ALLOC ? c->n : MAX_ALLOC) - 1; i >= 0; --i)
        if (c->ptr[i] == p) { idx = i; c->ptr[i] = nullptr; break; }
    if (idx >= 0) {
        if (!c->quiet) line("delete %d", idx);
        c->live--;
    } else {
        if (!c->quiet) line("delete untracked");
        c->untracked_frees++;
        if (c->keep_untracked) return;
    }
    free(p);
}

static void begin_scenario() {
    Ctx *c = ctx;
    c->n = 0;
    c->live = 0;
    c->attempts = 0;
    c->fail_at = -1;
    c->peak_live = 0;
    c->tracing = true;
}
static void end_scenario() { ctx->tracing = false; }

/* Bookkeeping that must not show up as events (building a dump string, for example). */
struct Quiet {
    bool was;
    Quiet() : was(ctx->tracing) { ctx->tracing = false; }
    ~Quiet() { ctx->tracing = was; }
};

} // namespace tr

/* Native allocations. A failing attempt goes through the installed C++ new-handler, as the standard says. */
void *operator new(size_t n) {
    tr::Ctx *c = tr::ctx;
    if (!c || !c->tracing) {
        void *p = malloc(n ? n : 1);
        if (!p) abort();
        return p;
    }
    for (;;) {
        void *p = tr::alloc(n);
        if (p) return p;
        std::new_handler h = std::get_new_handler();
        if (!h) throw std::bad_alloc();
        tr::line("newh");
        h();
    }
}
void *operator new[](size_t n) { return operator new(n); }
void operator delete(void *p) noexcept {
    tr::Ctx *c = tr::ctx;
    if (c && c->tracing) tr::release(p);
    else free(p);
}
void operator delete[](void *p) noexcept { operator delete(p); }
void operator delete(void *p, size_t) noexcept { operator delete(p); }
void operator delete[](void *p, size_t) noexcept { operator delete(p); }

/* What an operation did when it did not return normally: the exception that reached the caller. */
struct Outcome {
    bool threw = false;
    bool aborted = false;
    char type[160] = "";
    char what[512] = "";
};

#endif
