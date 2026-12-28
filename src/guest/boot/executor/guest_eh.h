/* Guest-level C++ exception runtime for lifted MSVC x64 code (Track R3). Generic part: nothing in this
 * interface or in guest_eh.c knows a fixture, a function address or a type of the image.
 *
 * The runtime works on guest state only: the guest stack and frames in guest memory, the image's own
 * .pdata / UNWIND_INFO / FuncInfo / ThrowInfo records, and guest registers in cpu_t. Cleanup funclets,
 * catch funclets, exception destructors and copy constructors are guest code run through host->call.
 */
#ifndef GUEST_EH_H
#define GUEST_EH_H

#include "lift_rt.h"

enum geh_handler_kind {
    GEH_H_NONE = 0,     /* no language handler */
    GEH_H_CXX3,         /* __CxxFrameHandler3: language data = FuncInfo RVA */
    GEH_H_GS,           /* __GSHandlerCheck: language data = GS data */
    GEH_H_GS_CXX3,      /* __GSHandlerCheck_EH: language data = FuncInfo RVA, GS data */
    GEH_H_SEH,          /* __C_specific_handler: scope table (not supported) */
    GEH_H_UNKNOWN
};

enum geh_event_kind {
    GEH_EV_THROW,       /* a: object, b: ThrowInfo, c: control pc, n: 1 = rethrow, text: first catchable type name */
    GEH_EV_FRAME,       /* search visited a frame. a: function begin RVA, b: control pc RVA, c: state from the IP map, n: state used (-2 = no FuncInfo), m: handler kind */
    GEH_EV_GS_CHECK,    /* a: function begin RVA, n: 1 = cookie intact */
    GEH_EV_TYPE_TEST,   /* a: handler type descriptor, b: catchable type descriptor, n: 1 = match, text: handler type name */
    GEH_EV_CATCH,       /* handler selected. a: parent function RVA, b: handler RVA, c: address of the catch object slot (0 = none), n: try index, m: handler index, text: handler type name ("" = catch-all) */
    GEH_EV_CATCH_OBJECT,/* a: address of the catch object slot, b: value stored (reference) or bytes copied, n: 0 reference 1 bitwise 2 copy constructor */
    GEH_EV_CLEANUP,     /* a: parent function RVA, b: action RVA, n: state left, m: state entered */
    GEH_EV_BOUNDARY,    /* unwinding left an active catch block. n: 1 = its exception was destroyed */
    GEH_EV_DESTROY,     /* exception object destroyed. a: object, b: destructor RVA (0 = none), text: type name */
    GEH_EV_CATCH_ENTER, /* catch funclet about to run (cleanup phase done). a: parent function RVA, b: handler RVA, n: try index, m: handler index */
    GEH_EV_CATCH_RETURN,/* catch funclet returned. a: continuation address, b: handler RVA */
    GEH_EV_RESUME,      /* a: target function RVA, b: continuation address, c: guest RSP restored */
    GEH_EV_TERMINATE,   /* text: reason */
    GEH_EV_ROOT_CATCH,  /* no guest handler; the host caller of the outermost guest frame takes it. a: object, b: ThrowInfo, n: frames to unwind */
    GEH_EV_HOST_FRAME   /* cleanup phase crossed (abandoned) a host adapter frame. a: function below it, b: boundary index */
};

typedef struct geh_event {
    int kind;
    u64 a, b, c;
    int n, m;
    const char *text;
} geh_event;

typedef struct geh_host {
    u64 image_base;                                   /* guest image, headers mapped at image_base */
    u64 root_sentinel;                                /* return address the host pushed under the outermost guest frame */
    void (*call)(cpu_t *s, u64 guest_addr);           /* run a lifted function to its return */
    int (*handler_kind)(u32 handler_rva);             /* classify a language-specific handler of this image */
    void (*event)(cpu_t *s, const geh_event *e);      /* trace sink, may be 0 */
    void (*terminate)(cpu_t *s, const char *why);     /* std::terminate condition; must not return */
    void (*fatal)(cpu_t *s, const char *what, u64 detail); /* unsupported pattern or broken metadata; must not return */
} geh_host;

typedef struct geh_stats {
    u64 throws, rethrows, frames_searched, frames_unwound, type_tests, type_matches, catches, catch_all, typed_catches,
        cleanups, states_unwound, exceptions_destroyed, gs_checks, catch_objects, funclet_frames_searched,
        boundaries_crossed, resumes, terminates, unwind_codes_applied, slot_writes, chained_frames,
        base_class_matches, catch_by_reference, catch_by_value_bitwise, catch_by_value_copy_ctor, root_catches,
        host_callbacks, host_frames_crossed;
} geh_stats;

void geh_init(const geh_host *host);                  /* once per process: image description and host hooks */
unsigned long long geh_thread_bytes(void);            /* size of the per-thread dispatch state */
void geh_thread_init(cpu_t *s, void *storage);        /* once per guest thread, storage of geh_thread_bytes() */
void geh_reset(cpu_t *s);                             /* before each outermost guest call */
const geh_stats *geh_get_stats(cpu_t *s);             /* counters of this guest thread */

/* Host boundary (Track R4).
 * Root catch: with it enabled, an exception no guest frame handles unwinds every guest frame (all cleanup
 * funclets run) and geh_throw returns with eh.pending set and no resume target, so the outermost host caller
 * regains control. It then inspects the exception (geh_escaped) and must end it with geh_escaped_destroy,
 * which runs the ThrowInfo destructor. Disabled, the same situation is std::terminate as in R3. */
void geh_set_root_catch(cpu_t *s, int on);
int geh_escaped(cpu_t *s, u64 *object, u64 *throw_info);
const char *geh_exception_type(u64 throw_info, int index); /* decorated name of catchable type #index, 0 past the end */
void geh_escaped_destroy(cpu_t *s);
/* Guest callback made by a typed host adapter; see guest_eh.c. 1 = an exception is propagating past the adapter. */
int geh_callback(cpu_t *s, u64 control_pc, u64 addr, u64 a1, u64 a2, u64 a3, u64 a4, u64 *ret);
int geh_callback_n(cpu_t *s, u64 control_pc, u64 addr, const u64 *args, int nargs, u64 *ret); /* fifth and later arguments on the stack */

/* _CxxThrowException(object, throw_info). object == 0 && throw_info == 0 rethrows the exception being handled.
 * On entry the guest state must be the caller's state after the call returned: RSP above the return address,
 * control_pc = that return address. stack_floor (0 = RSP) is the lowest guest stack address still in use.
 * Returns with cpu->eh.pending set once a handler ran; does not return if no handler exists. */
void geh_throw(cpu_t *s, u64 object, u64 throw_info, u64 control_pc, u64 stack_floor);

/* One frame of a walk: the function, its unwind record, and the state the unwinder computes for its caller. */
typedef struct geh_walk_frame {
    u32 function, record;
    int chained;
    u64 control_pc, establisher, caller_rip, caller_rsp;
    u64 caller_gpr[16];
} geh_walk_frame;

/* Walks the guest frames from the current guest state (control_pc = where the innermost frame continues) until
 * cb returns 0 or a frame was entered from the host. Returns the number of frames visited. Nothing is modified. */
int geh_walk(cpu_t *s, u64 control_pc, int (*cb)(const geh_walk_frame *, void *), void *user);

#ifdef GEH_MUTATIONS
/* Failure injection for sensitivity runs only; 0 = faithful. */
extern int geh_mutation;
enum {
    GEH_MUT_NONE = 0,
    GEH_MUT_HANDLER_FIRST,      /* handler selection: take the first handler of the try block without a type test */
    GEH_MUT_STATE_OFF_BY_ONE,   /* unwind state: IP-to-state lookup uses the entry before the right one */
    GEH_MUT_SKIP_CLEANUP,       /* destructor execution: unwind actions are not run */
    GEH_MUT_SKIP_EXC_DESTROY,   /* destructor execution: the exception object is never destroyed */
    GEH_MUT_BAD_CONTINUATION,   /* continuation target: resume 2 bytes past the address the catch funclet returned */
    GEH_MUT_WRONG_FRAME,        /* continuation target: resume in the caller of the frame that owns the handler */
    GEH_MUT_NO_REG_RESTORE,     /* nonvolatile registers are not restored from the unwound frames */
    GEH_MUT_NO_TRY_HIGHWATER,   /* the per-frame "unwind try block" high-water mark is ignored */
    GEH_MUT_DESTROY_ON_RETHROW, /* an exception that is being rethrown is destroyed when its catch block is left */
    GEH_MUT_RSP_OFF,            /* guest RSP restored 16 bytes too low */
    GEH_MUT_SKIP_CATCH_OBJECT,  /* the catch object (reference) is not stored */
    GEH_MUT_COUNT,
    /* Track R4 */
    GEH_MUT_NO_BASE_MATCH = 20, /* type matching: only the thrown type itself is tested, base-class entries are skipped */
    GEH_MUT_STOP_AT_HOST = 21,  /* host boundary: a host adapter frame is taken for the outermost guest frame */
    GEH_MUT_ROOT_NO_CLEANUP = 22 /* root catch: guest frames are left without running their unwind actions */
};
#endif

#endif
