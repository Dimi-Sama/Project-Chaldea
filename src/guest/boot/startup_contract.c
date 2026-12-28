#include "startup_contract.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <objbase.h>
#include <mmsystem.h>
#endif
#include "fgo_host.h"

enum { TIMER_SLOTS=16, UNAVAILABLE_WSA=10091, UNAVAILABLE_TIMER=97 };
struct fgo_boot_startup {
    uint32_t backend,owner,argv_mode,environment_initialized,app_type;
    uint32_t wsa_refs,com_refs;
    int32_t argc,initial_argc;
    char **argv_cell;
    char *argv[FGO_BOOT_STARTUP_MAX_ARGS+1],*environment[FGO_BOOT_STARTUP_MAX_ENV+1];
    char argument_storage[FGO_BOOT_STARTUP_MAX_ARGS][FGO_BOOT_STARTUP_STRING_BYTES];
    char environment_storage[FGO_BOOT_STARTUP_MAX_ENV][FGO_BOOT_STARTUP_STRING_BYTES];
    uint64_t math_handler,invalid_handler,unhandled_filter;
    struct { uint32_t period,count; } timers[TIMER_SLOTS];
};
static int valid_owner(const fgo_boot_startup *s) { return s&&s->owner&&s->owner==fgo_host_thread_id(); }
static int copied(char *out,const char *input) {
    if(!input) return 0;
    for(uint32_t i=0;i<FGO_BOOT_STARTUP_STRING_BYTES;i++) if(!input[i]) { memcpy(out,input,i+1); return 1; }
    return 0;
}
fgo_status fgo_boot_startup_create(const fgo_boot_startup_desc *d,fgo_boot_startup **out) {
    if(!d||!out||d->interface_version!=1||d->backend>FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL||
       d->argc<0||d->argc>FGO_BOOT_STARTUP_MAX_ARGS||(d->argc&&!d->argv)||
       d->environment_count>FGO_BOOT_STARTUP_MAX_ENV||(d->environment_count&&!d->environment)) return FGO_INVALID;
    /* Argument cells and guest callback records are owned state on every host. Native service availability is
       checked by each operation; creating this context does not establish Winsock, COM or timer support. */
    const uint32_t owner=fgo_host_thread_id(); if(!owner) return FGO_UNAVAILABLE;
    fgo_boot_startup *s=calloc(1,sizeof *s); if(!s) return FGO_UNAVAILABLE;
    s->owner=owner; s->backend=d->backend; s->argc=s->initial_argc=d->argc;
    s->argv_cell=s->argv; s->argv_mode=FGO_BOOT_ARGV_NOT_CONFIGURED;
    for(int32_t i=0;i<d->argc;i++) {
        if(!copied(s->argument_storage[i],d->argv[i])) { free(s); return FGO_INVALID; }
        s->argv[i]=s->argument_storage[i];
    }
    for(uint32_t i=0;i<d->environment_count;i++) {
        if(!copied(s->environment_storage[i],d->environment[i])||
           !strchr(s->environment_storage[i],'=')||s->environment_storage[i][0]=='=') { free(s); return FGO_INVALID; }
        s->environment[i]=s->environment_storage[i];
    }
    *out=s; return FGO_OK;
}
fgo_status fgo_boot_startup_destroy(fgo_boot_startup *s) {
    if(!valid_owner(s)) return FGO_INVALID;
    fgo_status result=FGO_OK;
#ifdef _WIN32
    while(s->wsa_refs) { if(WSACleanup()) result=FGO_DRIVER_ERROR; s->wsa_refs--; }
    while(s->com_refs) { CoUninitialize(); s->com_refs--; }
    for(uint32_t i=0;i<TIMER_SLOTS;i++) while(s->timers[i].count) {
        if(timeEndPeriod(s->timers[i].period)!=TIMERR_NOERROR) result=FGO_DRIVER_ERROR;
        s->timers[i].count--;
    }
#endif
    free(s); return result;
}
fgo_status fgo_boot_startup_get_cells(fgo_boot_startup *s,fgo_boot_startup_cells *out) {
    if(!valid_owner(s)||!out) return FGO_INVALID;
    *out=(fgo_boot_startup_cells){&s->argc,&s->argv_cell,s->environment}; return FGO_OK;
}
fgo_status fgo_boot_startup_get_snapshot(const fgo_boot_startup *s,fgo_boot_startup_snapshot *out) {
    if(!valid_owner(s)||!out) return FGO_INVALID;
    fgo_boot_startup_snapshot v={0}; v.interface_version=1; v.backend=s->backend; v.argv_mode=s->argv_mode;
    v.environment_initialized=s->environment_initialized; v.app_type=s->app_type;
    v.winsock_references=s->wsa_refs; v.com_references=s->com_refs;
    for(uint32_t i=0;i<TIMER_SLOTS;i++) v.timer_requests+=s->timers[i].count;
    v.guest_math_handler=s->math_handler; v.guest_invalid_parameter_handler=s->invalid_handler; v.guest_unhandled_filter=s->unhandled_filter;
    *out=v; return FGO_OK;
}
fgo_status fgo_boot_startup_configure_argv(fgo_boot_startup *s,uint32_t mode,int32_t *native_result) {
    if(!valid_owner(s)||!native_result||mode>FGO_BOOT_ARGV_EXPANDED) return FGO_INVALID;
    if(mode==FGO_BOOT_ARGV_EXPANDED) { *native_result=22; return FGO_UNAVAILABLE; }
    s->argv_mode=mode; s->argc=mode==FGO_BOOT_ARGV_NONE?0:s->initial_argc;
    s->argv_cell=mode==FGO_BOOT_ARGV_NONE?NULL:s->argv; *native_result=0; return FGO_OK;
}
fgo_status fgo_boot_startup_initialize_environment(fgo_boot_startup *s,int32_t *native_result) {
    if(!valid_owner(s)||!native_result) return FGO_INVALID;
    s->environment_initialized=1; *native_result=0; return FGO_OK;
}
fgo_status fgo_boot_startup_set_app_type(fgo_boot_startup *s,uint32_t type) {
    if(!valid_owner(s)||type>FGO_BOOT_APP_GUI) return FGO_INVALID;
    s->app_type=type; return FGO_OK;
}
fgo_status fgo_boot_startup_set_guest_math_handler(fgo_boot_startup *s,uint64_t callback) {
    if(!valid_owner(s)) return FGO_INVALID;
    s->math_handler=callback; return FGO_OK;
}
fgo_status fgo_boot_startup_set_guest_invalid_handler(fgo_boot_startup *s,uint64_t callback,uint64_t *previous) {
    if(!valid_owner(s)||!previous) return FGO_INVALID;
    *previous=s->invalid_handler; s->invalid_handler=callback; return FGO_OK;
}
fgo_status fgo_boot_startup_set_guest_unhandled_filter(fgo_boot_startup *s,uint64_t callback,uint64_t *previous) {
    if(!valid_owner(s)||!previous) return FGO_INVALID;
    *previous=s->unhandled_filter; s->unhandled_filter=callback; return FGO_OK;
}
fgo_status fgo_boot_startup_wsa_startup(fgo_boot_startup *s,uint16_t requested,fgo_boot_wsa_result *out) {
    if(!valid_owner(s)||!out) return FGO_INVALID;
    fgo_boot_wsa_result result={0}; result.native_result=UNAVAILABLE_WSA;
    if(s->backend!=FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL) { *out=result; return FGO_UNAVAILABLE; }
#ifdef _WIN32
    if(s->wsa_refs==UINT32_MAX) { *out=result; return FGO_UNAVAILABLE; }
    WSADATA native={0}; result.native_result=WSAStartup(requested,&native);
    if(!result.native_result) {
        s->wsa_refs++; result.version=native.wVersion; result.highest_version=native.wHighVersion;
        result.max_sockets=native.iMaxSockets; result.max_udp_datagram=native.iMaxUdpDg;
        result.borrowed_vendor_information=native.lpVendorInfo;
        memcpy(result.description,native.szDescription,sizeof result.description);
        memcpy(result.system_status,native.szSystemStatus,sizeof result.system_status);
    }
    *out=result; return result.native_result?FGO_DRIVER_ERROR:FGO_OK;
#else
    (void)requested; *out=result; return FGO_UNAVAILABLE;
#endif
}
fgo_status fgo_boot_startup_wsa_last_error(fgo_boot_startup *s,int32_t *out) {
    if(!valid_owner(s)||!out) return FGO_INVALID;
    if(s->backend!=FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL) { *out=UNAVAILABLE_WSA; return FGO_UNAVAILABLE; }
#ifdef _WIN32
    *out=WSAGetLastError(); return FGO_OK;
#else
    *out=UNAVAILABLE_WSA; return FGO_UNAVAILABLE;
#endif
}
fgo_status fgo_boot_startup_wsa_cleanup(fgo_boot_startup *s,int32_t *out) {
    if(!valid_owner(s)||!out) return FGO_INVALID;
    if(s->backend!=FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL||!s->wsa_refs) { *out=-1; return FGO_UNAVAILABLE; }
#ifdef _WIN32
    int result=WSACleanup(); *out=result;
    if(!result) { s->wsa_refs--; return FGO_OK; }
    return FGO_DRIVER_ERROR;
#else
    *out=-1; return FGO_UNAVAILABLE;
#endif
}
fgo_status fgo_boot_startup_co_initialize(fgo_boot_startup *s,uint32_t flags,int32_t *out) {
    if(!valid_owner(s)||!out) return FGO_INVALID;
    if(s->backend!=FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL) { *out=(int32_t)UINT32_C(0x80004001); return FGO_UNAVAILABLE; }
#ifdef _WIN32
    if(s->com_refs==UINT32_MAX) { *out=(int32_t)E_OUTOFMEMORY; return FGO_UNAVAILABLE; }
    HRESULT result=CoInitializeEx(NULL,flags); *out=(int32_t)result;
    if(SUCCEEDED(result)) { s->com_refs++; return FGO_OK; }
    return FGO_DRIVER_ERROR;
#else
    (void)flags; *out=(int32_t)UINT32_C(0x80004001); return FGO_UNAVAILABLE;
#endif
}
fgo_status fgo_boot_startup_co_uninitialize(fgo_boot_startup *s) {
    if(!valid_owner(s)) return FGO_INVALID;
    if(!s->com_refs) return FGO_UNAVAILABLE;
#ifdef _WIN32
    CoUninitialize(); s->com_refs--; return FGO_OK;
#else
    return FGO_UNAVAILABLE;
#endif
}
fgo_status fgo_boot_startup_time_begin(fgo_boot_startup *s,uint32_t period,uint32_t *out) {
    if(!valid_owner(s)||!out) return FGO_INVALID;
    if(s->backend!=FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL) { *out=UNAVAILABLE_TIMER; return FGO_UNAVAILABLE; }
#ifdef _WIN32
    uint32_t slot=TIMER_SLOTS,empty=TIMER_SLOTS;
    for(uint32_t i=0;i<TIMER_SLOTS;i++) { if(s->timers[i].count&&s->timers[i].period==period) slot=i; if(!s->timers[i].count) empty=i; }
    if(slot==TIMER_SLOTS) slot=empty;
    if(slot==TIMER_SLOTS||s->timers[slot].count==UINT32_MAX) { *out=TIMERR_NOCANDO; return FGO_UNAVAILABLE; }
    MMRESULT result=timeBeginPeriod(period); *out=(uint32_t)result;
    if(result==TIMERR_NOERROR) { s->timers[slot].period=period; s->timers[slot].count++; return FGO_OK; }
    return FGO_DRIVER_ERROR;
#else
    (void)period; *out=UNAVAILABLE_TIMER; return FGO_UNAVAILABLE;
#endif
}
fgo_status fgo_boot_startup_time_end(fgo_boot_startup *s,uint32_t period,uint32_t *out) {
    if(!valid_owner(s)||!out) return FGO_INVALID;
    if(s->backend!=FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL) { *out=UNAVAILABLE_TIMER; return FGO_UNAVAILABLE; }
#ifdef _WIN32
    for(uint32_t i=0;i<TIMER_SLOTS;i++) if(s->timers[i].count&&s->timers[i].period==period) {
        MMRESULT result=timeEndPeriod(period); *out=(uint32_t)result;
        if(result==TIMERR_NOERROR) { s->timers[i].count--; return FGO_OK; }
        return FGO_DRIVER_ERROR;
    }
    *out=TIMERR_NOCANDO; return FGO_UNAVAILABLE;
#else
    (void)period; *out=UNAVAILABLE_TIMER; return FGO_UNAVAILABLE;
#endif
}
