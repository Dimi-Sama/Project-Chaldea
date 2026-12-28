#include "boot.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
struct fgo_boot_profile {
    fgo_runtime *runtime;
    uint32_t owner;
    fgo_boot_profile_stats stats;
    fgo_boot_event events[FGO_BOOT_TRACE_CAPACITY];
};
static uint32_t current_owner(void) {
#ifdef _WIN32
    return GetCurrentThreadId();
#else
    return 0; /* No untested thread-identity implementation. */
#endif
}
static uint32_t owner(const fgo_boot_profile *p) { return p && p->owner && p->owner==current_owner(); }
static void copy_label(char *out,size_t size,const char *text) {
    snprintf(out,size,"%s",text ? text:"");
}
static void event(fgo_boot_profile *p,uint32_t kind,fgo_status status,uint32_t slot,
                  const char *module,const char *symbol,const char *detail) {
    uint64_t sequence=p->stats.trace_events+p->stats.trace_dropped;
    if (p->stats.trace_events==FGO_BOOT_TRACE_CAPACITY) { p->stats.trace_dropped++; return; }
    fgo_boot_event *e=&p->events[p->stats.trace_events++];
    e->sequence=sequence; e->kind=kind; e->status=status; e->slot_rva=slot;
    copy_label(e->module,sizeof e->module,module); copy_label(e->symbol,sizeof e->symbol,symbol);
    copy_label(e->detail,sizeof e->detail,detail);
}
static uint32_t evidence_valid(const fgo_boot_evidence *e) {
    return e && e->version==1 && e->source_pinned<=1 && e->blocker_ledger_present<=1 &&
        e->import_signature_tests_passed<=1 && e->atomic_semantics_proven<=1;
}
fgo_status fgo_boot_profile_create(const fgo_boot_profile_desc *desc,fgo_boot_profile **out) {
    if (out) *out=NULL;
    if (!desc || !out || desc->interface_version!=1 || !desc->runtime ||
        fgo_runtime_state(desc->runtime)!=FGO_RUNTIME_RUNNING ||
        (desc->evidence && !evidence_valid(desc->evidence))) return FGO_INVALID;
    uint32_t thread=current_owner(); if (!thread) return FGO_UNAVAILABLE;
    fgo_boot_profile *p=calloc(1,sizeof *p); if (!p) return FGO_IO_ERROR;
    p->runtime=desc->runtime; p->owner=thread;
    p->stats.interface_version=FGO_BOOT_PROFILE_VERSION;
    p->stats.gate=FGO_BOOT_GATE_EVIDENCE_PENDING; p->stats.execution_status=FGO_UNAVAILABLE;
    p->stats.evidence=(fgo_boot_evidence){1,0,0,0,0};
    if (desc->evidence) p->stats.evidence=*desc->evidence;
    event(p,FGO_BOOT_EVENT_HOST_BIND,FGO_OK,0,NULL,NULL,"owned runtime borrowed; no image or guest CPU created");
    /* No filesystem read, mapping or generated code link exists in this file.
       Descriptor strings/claims do not authorize or establish a guest ABI. */
    if (p->stats.evidence.source_pinned && p->stats.evidence.blocker_ledger_present &&
        p->stats.evidence.import_signature_tests_passed && p->stats.evidence.atomic_semantics_proven)
        p->stats.gate=FGO_BOOT_GATE_EXECUTOR_ABSENT;
    event(p,FGO_BOOT_EVENT_GATE_REJECTED,FGO_UNAVAILABLE,0,NULL,NULL,
        p->stats.gate==FGO_BOOT_GATE_EXECUTOR_ABSENT ? "reviewed BOOT executor is absent; metadata cannot enable execution":
        "BOOT source/ledger/import/atomic ABI evidence gate is incomplete; translated startup not entered");
    *out=p; return FGO_UNAVAILABLE;
}
fgo_status fgo_boot_profile_execute(fgo_boot_profile *p) {
    if (!owner(p)) return FGO_INVALID;
    if (p->stats.closed) return FGO_UNAVAILABLE;
    event(p,FGO_BOOT_EVENT_GATE_REJECTED,FGO_UNAVAILABLE,0,NULL,NULL,"no reviewed BOOT executor installed");
    return FGO_UNAVAILABLE;
}
fgo_status fgo_boot_profile_snapshot(fgo_boot_profile *p,fgo_boot_profile_stats *out) {
    if (!owner(p) || !out) return FGO_INVALID;
    *out=p->stats; return FGO_OK;
}
fgo_status fgo_boot_profile_trace(fgo_boot_profile *p,uint32_t index,fgo_boot_event *out) {
    if (!owner(p) || !out) return FGO_INVALID;
    if (index>=p->stats.trace_events) return FGO_UNAVAILABLE;
    *out=p->events[index]; return FGO_OK;
}
fgo_status fgo_boot_profile_check_import(fgo_boot_profile *p,uint32_t slot,const char *module,const char *symbol) {
    if (!owner(p) || !module || !*module || !symbol || !*symbol || strlen(module)>=48 || strlen(symbol)>=160) return FGO_INVALID;
    if (p->stats.closed) return FGO_UNAVAILABLE;
    event(p,FGO_BOOT_EVENT_IMPORT_REJECTED,FGO_UNAVAILABLE,slot,module,symbol,
        "unproven original import ABI; no adapter/pass-through/stub call made");
    return FGO_UNAVAILABLE;
}
static uint32_t host_available(fgo_boot_profile *p) {
    return owner(p) && !p->stats.closed && fgo_runtime_state(p->runtime)==FGO_RUNTIME_RUNNING;
}
fgo_status fgo_boot_host_read(fgo_boot_profile *p,uint32_t root,const char *relative,void *data,uint64_t capacity,uint64_t *bytes) {
    if (!host_available(p)) return FGO_UNAVAILABLE;
    fgo_status status=fgo_runtime_read(p->runtime,root,relative,data,capacity,bytes);
    p->stats.host_reads++; event(p,FGO_BOOT_EVENT_HOST_READ,status,0,NULL,NULL,"owned host-neutral filesystem read; no original import ABI");
    return status;
}
fgo_status fgo_boot_host_write(fgo_boot_profile *p,uint32_t root,const char *relative,const void *data,uint64_t bytes) {
    if (!host_available(p)) return FGO_UNAVAILABLE;
    fgo_status status=fgo_runtime_write(p->runtime,root,relative,data,bytes);
    p->stats.host_writes++; event(p,FGO_BOOT_EVENT_HOST_WRITE,status,0,NULL,NULL,"owned host-neutral filesystem write; no original import ABI");
    return status;
}
fgo_status fgo_boot_host_input(fgo_boot_profile *p,fgo_input_snapshot *out) {
    if (!host_available(p)) return FGO_UNAVAILABLE;
    fgo_status status=fgo_input_poll(fgo_runtime_input(p->runtime),out);
    p->stats.host_input_polls++; event(p,FGO_BOOT_EVENT_HOST_INPUT,status,0,NULL,NULL,"owned logical input poll; no original cabinet ABI");
    return status;
}
fgo_status fgo_boot_host_graphics(fgo_boot_profile *p,fgo_device **out) {
    if (out) *out=NULL;
    if (!host_available(p) || !out) return FGO_UNAVAILABLE;
    *out=fgo_runtime_graphics(p->runtime);
    fgo_status status=*out ? FGO_OK:FGO_UNAVAILABLE;
    p->stats.host_graphics_bindings++; event(p,FGO_BOOT_EVENT_HOST_GRAPHICS,status,0,NULL,NULL,
        "borrowed owned semantic renderer; no WGL/OpenGL/Vulkan guest import claimed");
    return status;
}
fgo_status fgo_boot_profile_close(fgo_boot_profile *p) {
    if (!owner(p)) return FGO_INVALID;
    if (!p->stats.closed) {
        p->stats.closed=1;
        event(p,FGO_BOOT_EVENT_HOST_CLOSE,FGO_OK,0,NULL,NULL,"host-only context closed; no guest image/stack/threads existed");
    }
    return FGO_OK;
}
typedef struct { char *data; size_t used,capacity; uint32_t failed; } json_buffer;
static void append(json_buffer *j,const char *format,...) {
    if (j->failed) return;
    va_list args; va_start(args,format);
    int n=vsnprintf(j->data+j->used,j->capacity-j->used,format,args); va_end(args);
    if (n<0 || (size_t)n>=j->capacity-j->used) j->failed=1;
    else j->used+=(size_t)n;
}
static void quoted(json_buffer *j,const char *s) {
    append(j,"\"");
    for (;*s;++s) {
        unsigned char c=(unsigned char)*s;
        if (c=='"' || c=='\\') append(j,"\\%c",c);
        else if (c<32 || c>=127) append(j,"\\u%04x",c);
        else append(j,"%c",c);
    }
    append(j,"\"");
}
fgo_status fgo_boot_profile_write_report(fgo_boot_profile *p,const char *relative) {
    if (!owner(p) || !relative) return FGO_INVALID;
    char *text=malloc(65536); if (!text) return FGO_IO_ERROR;
    json_buffer j={text,0,65536,0};
    append(&j,"{\n\"profile\":\"boot-p1-host-scaffold/v1\",\"executionGate\":%u,\"executionStatus\":%u,\"closed\":%u,\n",p->stats.gate,p->stats.execution_status,p->stats.closed);
    append(&j,"\"imageOpened\":false,\"imageMapped\":false,\"guestCpuCreated\":false,\"guestStackCreated\":false,\"originalInstructionsExecuted\":false,\"translatedEntries\":0,\"guestCalls\":0,\n");
    append(&j,"\"BOOT-A\":\"NOT_EXECUTED\",\"BOOT-B\":\"NOT_EXECUTED\",\"BOOT-C\":\"NOT_EXECUTED\",\"BOOT-D\":\"NOT_EXECUTED\",\"BOOT-E\":\"NOT_EXECUTED\",\"BOOT-F\":\"NOT_EXECUTED\",\"BOOT-G\":\"NOT_EXECUTED\",\"BOOT-H\":\"NOT_EXECUTED\",\"BOOT-I\":\"NOT_EXECUTED\",\"BOOT-J\":\"NOT_EXECUTED\",\n");
    append(&j,"\"evidenceMetadataOnly\":{\"version\":%u,\"sourcePinned\":%u,\"ledgerPresent\":%u,\"importTestsPassed\":%u,\"atomicSemanticsProven\":%u},\n",p->stats.evidence.version,p->stats.evidence.source_pinned,p->stats.evidence.blocker_ledger_present,p->stats.evidence.import_signature_tests_passed,p->stats.evidence.atomic_semantics_proven);
    append(&j,"\"hostBindingsOnly\":{\"reads\":%llu,\"writes\":%llu,\"inputPolls\":%llu,\"graphicsBindings\":%llu},\"traceDropped\":%llu,\"trace\":[\n",(unsigned long long)p->stats.host_reads,(unsigned long long)p->stats.host_writes,(unsigned long long)p->stats.host_input_polls,(unsigned long long)p->stats.host_graphics_bindings,(unsigned long long)p->stats.trace_dropped);
    for (uint32_t i=0;i<p->stats.trace_events;++i) {
        const fgo_boot_event *e=&p->events[i];
        append(&j,"%s{\"sequence\":%llu,\"kind\":%u,\"status\":%u,\"slotRva\":%u,\"actualGuestExecution\":false,\"module\":",i ? ",":"",(unsigned long long)e->sequence,e->kind,e->status,e->slot_rva);
        quoted(&j,e->module); append(&j,",\"symbol\":"); quoted(&j,e->symbol);
        append(&j,",\"detail\":"); quoted(&j,e->detail); append(&j,"}\n");
    }
    append(&j,"]}\n");
    fgo_status status=j.failed ? FGO_IO_ERROR:fgo_runtime_write(p->runtime,FGO_ROOT_LOG,relative,j.data,j.used);
    free(text); return status;
}
fgo_status fgo_boot_profile_destroy_report(fgo_boot_profile *p,fgo_boot_teardown *out) {
    if (!owner(p)) return FGO_INVALID;
    fgo_boot_profile_close(p);
    if (out) *out=(fgo_boot_teardown){1,0,0,0,0,0};
    free(p); return FGO_OK;
}
fgo_status fgo_boot_profile_destroy(fgo_boot_profile *p) { return fgo_boot_profile_destroy_report(p,NULL); }
