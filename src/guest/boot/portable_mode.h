#ifndef FGO_PORTABLE_MODE_H
#define FGO_PORTABLE_MODE_H
#include <stdint.h>
#include "runtime.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Borrowed coherent reads of the existing guest domain. No guest writes. */
typedef fgo_status (*fgo_portable_read)(void *,uint64_t,void *,uint32_t);
typedef struct {uint64_t image_base;void *executor;fgo_portable_read read;} fgo_portable_memory;
typedef struct {
    uint32_t main,sub,sub_phase,sub_exit_done,main_exit_done;
    uint32_t main_request_pending,sub_request_pending,data_task_present,data_task_state;
} fgo_portable_mode_view;
fgo_status fgo_portable_mode_read(const fgo_portable_memory *,fgo_portable_mode_view *);
int fgo_portable_mode_tail_due(const fgo_portable_mode_view *);
#ifdef __cplusplus
}
#endif
#endif
