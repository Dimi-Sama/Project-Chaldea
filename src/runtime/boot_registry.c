#include "boot_registry.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    fgo_boot_binding_info info;
    fgo_boot_typed_provider provider;
    fgo_runtime *runtime;
    const fgo_input *input;
} binding;
struct fgo_boot_registry {
    binding entries[FGO_BOOT_BINDING_CAPACITY];
    uint32_t count,busy,trace_start,trace_count;
    uint64_t sequence,dropped;
    fgo_boot_registry_event trace[FGO_BOOT_REGISTRY_TRACE_CAPACITY];
};
static int copy_text(char *out,size_t capacity,const char *text,int optional) {
    if(!text) { if(!optional) return 0; out[0]=0; return 1; }
    size_t i;
    for(i=0;i<capacity;i++) {
        unsigned char c=(unsigned char)text[i];
        if(!c) { if(!optional&&!i) return 0; memcpy(out,text,i+1); return 1; }
        if(c<0x20||c==0x7f) return 0;
    }
    return 0;
}
static void event_text(char *out,size_t capacity,const char *text) {
    size_t i=0;
    if(text) for(;i+1<capacity&&text[i];i++) {
        unsigned char c=(unsigned char)text[i]; out[i]=(c<0x20||c==0x7f)?'?':text[i];
    }
    out[i]=0;
}
static void record(fgo_boot_registry *r,uint32_t operation,fgo_status status,uint32_t reason,
                   const fgo_boot_import_key *key,uint32_t category,uint32_t signature,uint64_t guest_signature) {
    if(!r) return;
    uint32_t slot=(r->trace_start+r->trace_count)%FGO_BOOT_REGISTRY_TRACE_CAPACITY;
    if(r->trace_count==FGO_BOOT_REGISTRY_TRACE_CAPACITY) {
        slot=r->trace_start; r->trace_start=(r->trace_start+1)%FGO_BOOT_REGISTRY_TRACE_CAPACITY; r->dropped++;
    } else r->trace_count++;
    fgo_boot_registry_event *e=&r->trace[slot]; memset(e,0,sizeof *e);
    e->sequence=++r->sequence; e->operation=operation; e->status=status; e->reason=reason;
    e->category=category; e->owned_signature=signature; e->guest_signature_id=guest_signature;
    if(key) { e->declared_import_rva=key->declared_import_rva; event_text(e->module,sizeof e->module,key->module); event_text(e->symbol,sizeof e->symbol,key->symbol); }
}
static fgo_status reject(fgo_boot_registry *r,uint32_t operation,fgo_status s,uint32_t reason,
                         const fgo_boot_import_key *key,uint32_t category,uint32_t signature) {
    record(r,operation,s,reason,key,category,signature,0); return s;
}
static int key_valid(const fgo_boot_import_key *key) {
    char module[FGO_BOOT_MODULE_BYTES],symbol[FGO_BOOT_SYMBOL_BYTES];
    return key&&copy_text(module,sizeof module,key->module,0)&&copy_text(symbol,sizeof symbol,key->symbol,0);
}
static uint32_t category_for(uint32_t signature) {
    switch(signature) {
    case FGO_BOOT_SIG_OWNED_FS_READ_V1: case FGO_BOOT_SIG_OWNED_FS_WRITE_V1:return FGO_BOOT_CAT_FS;
    case FGO_BOOT_SIG_OWNED_LOG_V1:return FGO_BOOT_CAT_DIAGNOSTICS;
    case FGO_BOOT_SIG_OWNED_MONOTONIC_V1:return FGO_BOOT_CAT_TIME;
    case FGO_BOOT_SIG_OWNED_INPUT_POLL_V1:return FGO_BOOT_CAT_INPUT;
    case FGO_BOOT_SIG_OWNED_RENDERER_BORROW_V1:return FGO_BOOT_CAT_RENDERER;
    case FGO_BOOT_SIG_OWNED_CONFIG_BORROW_V1:return FGO_BOOT_CAT_PROCESS_ENV;
    default:return 0;
    }
}
static uint32_t failure_for(uint32_t signature) {
    if(signature==FGO_BOOT_SIG_OWNED_MONOTONIC_V1) return FGO_BOOT_FAILURE_ZERO_UNAVAILABLE;
    if(signature==FGO_BOOT_SIG_OWNED_RENDERER_BORROW_V1||signature==FGO_BOOT_SIG_OWNED_CONFIG_BORROW_V1) return FGO_BOOT_FAILURE_NULL_UNAVAILABLE;
    return FGO_BOOT_FAILURE_STATUS;
}
static int provider_valid(const fgo_boot_binding_desc *d) {
    switch(d->owned_signature) {
    case FGO_BOOT_SIG_OWNED_FS_READ_V1:return d->provider.read&&d->runtime;
    case FGO_BOOT_SIG_OWNED_FS_WRITE_V1:return d->provider.write&&d->runtime;
    case FGO_BOOT_SIG_OWNED_LOG_V1:return d->provider.log&&d->runtime;
    case FGO_BOOT_SIG_OWNED_MONOTONIC_V1:return d->provider.monotonic!=NULL;
    case FGO_BOOT_SIG_OWNED_INPUT_POLL_V1:return d->provider.input_poll&&d->input;
    case FGO_BOOT_SIG_OWNED_RENDERER_BORROW_V1:return d->provider.renderer_borrow&&d->runtime;
    case FGO_BOOT_SIG_OWNED_CONFIG_BORROW_V1:return d->provider.config_borrow&&d->runtime;
    default:return 0;
    }
}
static binding *find(fgo_boot_registry *r,const fgo_boot_import_key *key) {
    for(uint32_t i=0;i<r->count;i++) {
        fgo_boot_binding_info *v=&r->entries[i].info;
        if(v->declared_import_rva==key->declared_import_rva&&!strcmp(v->module,key->module)&&!strcmp(v->symbol,key->symbol)) return &r->entries[i];
    }
    return NULL;
}
static fgo_status select_binding(fgo_boot_registry *r,const fgo_boot_import_key *key,
                                uint32_t category,uint32_t signature,uint32_t operation,binding **out) {
    if(!r||!key_valid(key)||category<FGO_BOOT_CAT_CRT||category>FGO_BOOT_CAT_DIAGNOSTICS)
        return reject(r,operation,FGO_INVALID,FGO_BOOT_REASON_DESCRIPTOR,key,category,signature);
    if(r->busy) return reject(r,operation,FGO_INVALID,FGO_BOOT_REASON_REENTRY,key,category,signature);
    if(!category_for(signature)) return reject(r,operation,FGO_UNAVAILABLE,FGO_BOOT_REASON_UNSUPPORTED,key,category,signature);
    if(category_for(signature)!=category) return reject(r,operation,FGO_INVALID,FGO_BOOT_REASON_SIGNATURE,key,category,signature);
    binding *entry=find(r,key);
    if(!entry) return reject(r,operation,FGO_UNAVAILABLE,FGO_BOOT_REASON_MISSING,key,category,signature);
    if(entry->info.category!=category||entry->info.owned_signature!=signature)
        return reject(r,operation,FGO_INVALID,FGO_BOOT_REASON_SIGNATURE,key,category,signature);
    *out=entry; return FGO_OK;
}
fgo_status fgo_boot_registry_create(fgo_boot_registry **out) {
    if(!out) return FGO_INVALID;
    fgo_boot_registry *r=calloc(1,sizeof *r);
    if(!r) return FGO_UNAVAILABLE;
    *out=r; return FGO_OK;
}
fgo_status fgo_boot_registry_destroy(fgo_boot_registry *r) {
    if(!r) return FGO_INVALID;
    if(r->busy) return reject(r,FGO_BOOT_EVENT_REJECT,FGO_INVALID,FGO_BOOT_REASON_REENTRY,NULL,0,0);
    free(r); return FGO_OK;
}
fgo_status fgo_boot_registry_bind(fgo_boot_registry *r,const fgo_boot_binding_desc *d) {
    const fgo_boot_import_key *key=d?&d->import:NULL;
    uint32_t category=d?d->category:0,signature=d?d->owned_signature:0;
    if(!r||!d||!key_valid(key)) return reject(r,FGO_BOOT_EVENT_BIND,FGO_INVALID,FGO_BOOT_REASON_DESCRIPTOR,key,category,signature);
    if(r->busy) return reject(r,FGO_BOOT_EVENT_BIND,FGO_INVALID,FGO_BOOT_REASON_REENTRY,key,category,signature);
    if(d->version!=FGO_BOOT_REGISTRY_VERSION) return reject(r,FGO_BOOT_EVENT_BIND,FGO_INVALID,FGO_BOOT_REASON_VERSION,key,category,signature);
    if(category<FGO_BOOT_CAT_CRT||category>FGO_BOOT_CAT_DIAGNOSTICS) return reject(r,FGO_BOOT_EVENT_BIND,FGO_INVALID,FGO_BOOT_REASON_DESCRIPTOR,key,category,signature);
    if(!category_for(signature)) return reject(r,FGO_BOOT_EVENT_BIND,FGO_UNAVAILABLE,FGO_BOOT_REASON_UNSUPPORTED,key,category,signature);
    if(category_for(signature)!=category||d->ownership!=FGO_BOOT_OWNERSHIP_BORROWED_CONTEXT||d->failure_policy!=failure_for(signature))
        return reject(r,FGO_BOOT_EVENT_BIND,FGO_INVALID,FGO_BOOT_REASON_SIGNATURE,key,category,signature);
    if(!provider_valid(d)) return reject(r,FGO_BOOT_EVENT_BIND,FGO_UNAVAILABLE,FGO_BOOT_REASON_PROVIDER,key,category,signature);
    binding value={0}; value.provider=d->provider; value.runtime=d->runtime; value.input=d->input;
    fgo_boot_binding_info *info=&value.info;
    if(!copy_text(info->module,sizeof info->module,key->module,0)||!copy_text(info->symbol,sizeof info->symbol,key->symbol,0)||
       !copy_text(info->source_evidence_id,sizeof info->source_evidence_id,d->source_evidence_id,0)||
       !copy_text(info->owned_test_id,sizeof info->owned_test_id,d->owned_test_id,0)||
       !copy_text(info->ownership_id,sizeof info->ownership_id,d->ownership_id,0)||
       !copy_text(info->failure_id,sizeof info->failure_id,d->failure_id,0))
        return reject(r,FGO_BOOT_EVENT_BIND,FGO_INVALID,FGO_BOOT_REASON_DESCRIPTOR,key,category,signature);
    if(d->guest_confirmation>FGO_BOOT_GUEST_CONFIRMED||
       (d->guest_confirmation==FGO_BOOT_GUEST_CONFIRMED&&(!d->guest_signature_id||!copy_text(info->guest_evidence_id,sizeof info->guest_evidence_id,d->guest_evidence_id,0)))||
       (d->guest_confirmation==FGO_BOOT_GUEST_UNCONFIRMED&&(d->guest_signature_id|| (d->guest_evidence_id&&d->guest_evidence_id[0]))))
        return reject(r,FGO_BOOT_EVENT_BIND,FGO_INVALID,FGO_BOOT_REASON_GUEST_UNCONFIRMED,key,category,signature);
    if(find(r,key)) return reject(r,FGO_BOOT_EVENT_BIND,FGO_INVALID,FGO_BOOT_REASON_DUPLICATE,key,category,signature);
    if(r->count==FGO_BOOT_BINDING_CAPACITY) return reject(r,FGO_BOOT_EVENT_BIND,FGO_UNAVAILABLE,FGO_BOOT_REASON_CAPACITY,key,category,signature);
    info->version=d->version; info->category=category; info->owned_signature=signature;
    info->ownership=d->ownership; info->failure_policy=d->failure_policy; info->declared_import_rva=key->declared_import_rva;
    info->guest_confirmation=d->guest_confirmation; info->guest_signature_id=d->guest_signature_id;
    r->entries[r->count++]=value;
    record(r,FGO_BOOT_EVENT_BIND,FGO_OK,FGO_BOOT_REASON_NONE,key,category,signature,d->guest_signature_id); return FGO_OK;
}
fgo_status fgo_boot_registry_lookup(fgo_boot_registry *r,const fgo_boot_import_key *key,uint32_t category,uint32_t signature,fgo_boot_binding_info *out) {
    if(!out) return reject(r,FGO_BOOT_EVENT_LOOKUP,FGO_INVALID,FGO_BOOT_REASON_DESCRIPTOR,key,category,signature);
    binding *entry=NULL; fgo_status s=select_binding(r,key,category,signature,FGO_BOOT_EVENT_LOOKUP,&entry);
    if(s) return s;
    *out=entry->info; record(r,FGO_BOOT_EVENT_LOOKUP,FGO_OK,FGO_BOOT_REASON_NONE,key,category,signature,entry->info.guest_signature_id); return FGO_OK;
}
fgo_status fgo_boot_registry_require_guest(fgo_boot_registry *r,const fgo_boot_import_key *key,uint32_t category,uint32_t signature,uint64_t guest_signature,fgo_boot_binding_info *out) {
    if(!out||!guest_signature) return reject(r,FGO_BOOT_EVENT_GUEST_REQUIRE,FGO_UNAVAILABLE,FGO_BOOT_REASON_GUEST_UNCONFIRMED,key,category,signature);
    binding *entry=NULL; fgo_status s=select_binding(r,key,category,signature,FGO_BOOT_EVENT_GUEST_REQUIRE,&entry);
    if(s) return s;
    if(entry->info.guest_confirmation!=FGO_BOOT_GUEST_CONFIRMED)
        return reject(r,FGO_BOOT_EVENT_GUEST_REQUIRE,FGO_UNAVAILABLE,FGO_BOOT_REASON_GUEST_UNCONFIRMED,key,category,signature);
    if(entry->info.guest_signature_id!=guest_signature)
        return reject(r,FGO_BOOT_EVENT_GUEST_REQUIRE,FGO_INVALID,FGO_BOOT_REASON_GUEST_SIGNATURE,key,category,signature);
    *out=entry->info; record(r,FGO_BOOT_EVENT_GUEST_REQUIRE,FGO_OK,FGO_BOOT_REASON_NONE,key,category,signature,guest_signature); return FGO_OK;
}
fgo_status fgo_boot_registry_trace(const fgo_boot_registry *r,fgo_boot_registry_event *out,uint32_t capacity,uint32_t *count,uint64_t *dropped) {
    if(!r||!count||!dropped||capacity<r->trace_count||(!out&&r->trace_count)) return FGO_INVALID;
    for(uint32_t i=0;i<r->trace_count;i++) out[i]=r->trace[(r->trace_start+i)%FGO_BOOT_REGISTRY_TRACE_CAPACITY];
    *count=r->trace_count; *dropped=r->dropped; return FGO_OK;
}
static fgo_status complete(fgo_boot_registry *r,const fgo_boot_import_key *key,uint32_t signature,fgo_status status) {
    r->busy=0; uint32_t reason=FGO_BOOT_REASON_NONE;
    if(status>FGO_IO_ERROR) { status=FGO_DRIVER_ERROR; reason=FGO_BOOT_REASON_PROVIDER_RESULT; }
    record(r,FGO_BOOT_EVENT_OWNED_CALL,status,reason,key,category_for(signature),signature,0); return status;
}
fgo_status fgo_boot_registry_read(fgo_boot_registry *r,const fgo_boot_import_key *key,uint32_t root,const char *path,void *bytes,uint64_t capacity,uint64_t *read_bytes) {
    binding *v=NULL; fgo_status s=select_binding(r,key,FGO_BOOT_CAT_FS,FGO_BOOT_SIG_OWNED_FS_READ_V1,FGO_BOOT_EVENT_OWNED_CALL,&v);
    if(s) return s;
    r->busy=1; return complete(r,key,v->info.owned_signature,v->provider.read(v->runtime,root,path,bytes,capacity,read_bytes));
}
fgo_status fgo_boot_registry_write(fgo_boot_registry *r,const fgo_boot_import_key *key,uint32_t root,const char *path,const void *bytes,uint64_t count) {
    binding *v=NULL; fgo_status s=select_binding(r,key,FGO_BOOT_CAT_FS,FGO_BOOT_SIG_OWNED_FS_WRITE_V1,FGO_BOOT_EVENT_OWNED_CALL,&v);
    if(s) return s;
    r->busy=1; return complete(r,key,v->info.owned_signature,v->provider.write(v->runtime,root,path,bytes,count));
}
fgo_status fgo_boot_registry_log(fgo_boot_registry *r,const fgo_boot_import_key *key,uint32_t severity,const char *subsystem,const char *message) {
    binding *v=NULL; fgo_status s=select_binding(r,key,FGO_BOOT_CAT_DIAGNOSTICS,FGO_BOOT_SIG_OWNED_LOG_V1,FGO_BOOT_EVENT_OWNED_CALL,&v);
    if(s) return s;
    r->busy=1; return complete(r,key,v->info.owned_signature,v->provider.log(v->runtime,severity,subsystem,message));
}
fgo_status fgo_boot_registry_monotonic(fgo_boot_registry *r,const fgo_boot_import_key *key,uint64_t *ns) {
    if(!ns) return reject(r,FGO_BOOT_EVENT_OWNED_CALL,FGO_INVALID,FGO_BOOT_REASON_DESCRIPTOR,key,FGO_BOOT_CAT_TIME,FGO_BOOT_SIG_OWNED_MONOTONIC_V1);
    binding *v=NULL; fgo_status s=select_binding(r,key,FGO_BOOT_CAT_TIME,FGO_BOOT_SIG_OWNED_MONOTONIC_V1,FGO_BOOT_EVENT_OWNED_CALL,&v);
    if(s) return s;
    r->busy=1; uint64_t value=v->provider.monotonic(); if(value) *ns=value;
    return complete(r,key,v->info.owned_signature,value?FGO_OK:FGO_UNAVAILABLE);
}
fgo_status fgo_boot_registry_input(fgo_boot_registry *r,const fgo_boot_import_key *key,fgo_input_snapshot *out) {
    binding *v=NULL; fgo_status s=select_binding(r,key,FGO_BOOT_CAT_INPUT,FGO_BOOT_SIG_OWNED_INPUT_POLL_V1,FGO_BOOT_EVENT_OWNED_CALL,&v);
    if(s) return s;
    r->busy=1; return complete(r,key,v->info.owned_signature,v->provider.input_poll(v->input,out));
}
fgo_status fgo_boot_registry_renderer(fgo_boot_registry *r,const fgo_boot_import_key *key,fgo_device **out) {
    if(!out) return reject(r,FGO_BOOT_EVENT_OWNED_CALL,FGO_INVALID,FGO_BOOT_REASON_DESCRIPTOR,key,FGO_BOOT_CAT_RENDERER,FGO_BOOT_SIG_OWNED_RENDERER_BORROW_V1);
    binding *v=NULL; fgo_status s=select_binding(r,key,FGO_BOOT_CAT_RENDERER,FGO_BOOT_SIG_OWNED_RENDERER_BORROW_V1,FGO_BOOT_EVENT_OWNED_CALL,&v);
    if(s) return s;
    r->busy=1; fgo_device *value=v->provider.renderer_borrow(v->runtime); if(value) *out=value;
    return complete(r,key,v->info.owned_signature,value?FGO_OK:FGO_UNAVAILABLE);
}
fgo_status fgo_boot_registry_config(fgo_boot_registry *r,const fgo_boot_import_key *key,const fgo_runtime_config **out) {
    if(!out) return reject(r,FGO_BOOT_EVENT_OWNED_CALL,FGO_INVALID,FGO_BOOT_REASON_DESCRIPTOR,key,FGO_BOOT_CAT_PROCESS_ENV,FGO_BOOT_SIG_OWNED_CONFIG_BORROW_V1);
    binding *v=NULL; fgo_status s=select_binding(r,key,FGO_BOOT_CAT_PROCESS_ENV,FGO_BOOT_SIG_OWNED_CONFIG_BORROW_V1,FGO_BOOT_EVENT_OWNED_CALL,&v);
    if(s) return s;
    r->busy=1; const fgo_runtime_config *value=v->provider.config_borrow(v->runtime); if(value) *out=value;
    return complete(r,key,v->info.owned_signature,value?FGO_OK:FGO_UNAVAILABLE);
}
fgo_status fgo_boot_registry_bind_owned_runtime(fgo_boot_registry *r,fgo_runtime *runtime) {
    if(!r||!runtime||r->busy||r->count) return reject(r,FGO_BOOT_EVENT_BIND,FGO_INVALID,FGO_BOOT_REASON_DESCRIPTOR,NULL,0,0);
    const fgo_input *input=fgo_runtime_input(runtime);
    if(!input) return reject(r,FGO_BOOT_EVENT_BIND,FGO_UNAVAILABLE,FGO_BOOT_REASON_PROVIDER,NULL,FGO_BOOT_CAT_INPUT,FGO_BOOT_SIG_OWNED_INPUT_POLL_V1);
    const char *symbols[]={"fgo_runtime_read","fgo_runtime_write","fgo_runtime_log","fgo_runtime_monotonic_ns","fgo_input_poll","fgo_runtime_graphics","fgo_runtime_configuration"};
    for(uint32_t i=0;i<7;i++) {
        fgo_boot_binding_desc d={0};
        d.version=FGO_BOOT_REGISTRY_VERSION; d.owned_signature=i+1; d.category=category_for(i+1);
        d.ownership=FGO_BOOT_OWNERSHIP_BORROWED_CONTEXT; d.failure_policy=failure_for(i+1);
        d.import=(fgo_boot_import_key){"fgo.owned.runtime",symbols[i],0}; d.runtime=runtime; d.input=input;
        d.source_evidence_id=i==4?"src/runtime/devices.h:owned-input":"src/runtime/runtime.h:owned-contract-v1";
        d.owned_test_id="tests/boot_registry.c:owned-runtime-bindings";
        d.ownership_id="borrowed-runtime-or-input; caller-destroys-registry-first";
        d.failure_id=d.failure_policy==FGO_BOOT_FAILURE_STATUS?"preserve-owned-fgo_status":d.failure_policy==FGO_BOOT_FAILURE_ZERO_UNAVAILABLE?"zero-clock-fails-unavailable":"null-borrow-fails-unavailable";
        switch(i+1) {
        case FGO_BOOT_SIG_OWNED_FS_READ_V1:d.provider.read=fgo_runtime_read;break;
        case FGO_BOOT_SIG_OWNED_FS_WRITE_V1:d.provider.write=fgo_runtime_write;break;
        case FGO_BOOT_SIG_OWNED_LOG_V1:d.provider.log=fgo_runtime_log;break;
        case FGO_BOOT_SIG_OWNED_MONOTONIC_V1:d.provider.monotonic=fgo_runtime_monotonic_ns;break;
        case FGO_BOOT_SIG_OWNED_INPUT_POLL_V1:d.provider.input_poll=fgo_input_poll;break;
        case FGO_BOOT_SIG_OWNED_RENDERER_BORROW_V1:d.provider.renderer_borrow=fgo_runtime_graphics;break;
        case FGO_BOOT_SIG_OWNED_CONFIG_BORROW_V1:d.provider.config_borrow=fgo_runtime_configuration;break;
        default:r->count=0;return FGO_INVALID;
        }
        fgo_status s=fgo_boot_registry_bind(r,&d); if(s) { r->count=0; return s; }
    }
    return FGO_OK;
}
