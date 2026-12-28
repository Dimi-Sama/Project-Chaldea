#ifndef FGO_PORTABLE_BOOTSTRAP_H
#define FGO_PORTABLE_BOOTSTRAP_H
#include "portable_mode.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {uint32_t start_closing_task,title_service_enabled;} fgo_portable_options;
/* Uses the existing nested translated callback path; never a root-call reset. */
typedef fgo_status (*fgo_portable_guest_call)(void *,uint64_t,const uint64_t *,uint32_t,uint64_t *);
typedef void (*fgo_portable_tail_note)(void *,uint32_t,uint32_t);
typedef struct {fgo_portable_memory memory;fgo_portable_guest_call call;fgo_portable_tail_note note;} fgo_portable_guest;
typedef struct {
    uint32_t started,completed,failed,executions,step,steps_done;
    uint32_t calls[10],order[10],order_count;
} fgo_portable_tail;
fgo_status fgo_portable_options_validate(const fgo_portable_options *);
fgo_status fgo_portable_tail_due(const fgo_portable_guest *,const fgo_portable_tail *,uint32_t *);
fgo_status fgo_portable_run_tail(const fgo_portable_guest *,const fgo_portable_options *,fgo_portable_tail *);
#ifdef __cplusplus
}
#endif
#endif
