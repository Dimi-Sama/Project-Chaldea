#include "graphics.h"
#include "backend.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <limits.h>
#define MAX_RESOURCES 8192
#define MAX_FRAME_REFS (FGO_MAX_PASSES+FGO_MAX_DRAWS)
#define ARENA_ID(a) (UINT32_C(0xf0000000)+(a))
enum { LIVE=1,RETIRING=2,DEAD=3 };
typedef struct {
    atomic_uint refs,state; uint32_t kind;
    void *payload; fgo_id texture,sampler;
    fgo_texture_desc image; fgo_sampler_desc sampling;
    uint64_t last_use;
    fgo_buffer_desc buffer;void *mapping;uint64_t map_offset,map_bytes;
    uint64_t address,generation;uint32_t resident,external_gpu_reads,map_persistent;
    uint64_t stream_retired; /* stream present after which nothing can still use a retiring record (0: not yet stamped) */
} resource;
typedef struct { uint64_t frame; uint32_t submitted,ref_count; fgo_id refs[MAX_FRAME_REFS]; } frame_slot;
struct fgo_device {
    fgo_device_desc desc; fgo_semantic_ops ops; void *backend;
    resource *resources; atomic_uint resource_count;
    /* Slots of DEAD records, reused by the next creation (the table holds what exists, not what was ever created). */
    uint32_t *free_slots,free_count,resolve_hint; atomic_uint retiring;
    /* Address index for fgo_address_resolve: resident addressed buffers sorted by address, rebuilt when an address or a
       residency changed. Entries are re-validated on every hit, so a stale one is never answered. */
    struct { uint64_t address; uint32_t id; } *address_index; uint32_t address_index_count,address_index_capacity,address_index_dirty;
    uint64_t created,reclaimed,table_full_refusals,buffer_bytes,buffer_bytes_high_water;uint32_t live_high_water;
    double stream_present_seconds,reclaim_seconds;uint64_t reclaim_passes,reclaim_deleted;
    uint64_t stream_presents,stream_completed; uint32_t stream_reclaims;
    frame_slot slots[3]; uint32_t slot,active,flushed,faulted,stream_open;
    uint8_t *shadow[2],*capture; uint64_t capacity[2],used[2],completed_serial,arena_generation,buffer_generation;
    fgo_frame_packet packet; fgo_frame_stats stats;
};
_Static_assert(sizeof(fgo_semantic_vertex)==24 && sizeof(fgo_draw_uniform)==16,"explicit fixture layouts");
static int owner(fgo_device *d) { return d && d->ops.owner_thread(d->backend); }
fgo_status fgo_surface_set_pointer_sink(fgo_device *d,fgo_pointer_sink sink,void *user) {
    if(!owner(d))return FGO_INVALID;
    if(!d->ops.pointer_sink)return FGO_UNAVAILABLE;
    return d->ops.pointer_sink(d->backend,sink,sink?user:NULL);
}
fgo_status fgo_surface_set_input_sink(fgo_device *d,fgo_host_input_sink sink,void *user) {
    if(!owner(d))return FGO_INVALID;
    if(!d->ops.input_sink)return FGO_UNAVAILABLE;
    return d->ops.input_sink(d->backend,sink,sink?user:NULL);
}
fgo_status fgo_surface_post_key(fgo_device *d,uint32_t code,uint32_t down) {
    if(!owner(d) || down>1)return FGO_INVALID;
    if(!d->ops.post_key)return FGO_UNAVAILABLE;
    return d->ops.post_key(d->backend,code,down);
}
fgo_status fgo_surface_overlay(fgo_device *d,const fgo_overlay_frame *frame,fgo_overlay_target *target) {
    if(!d || (frame && frame->count>FGO_OVERLAY_LAYERS))return FGO_INVALID;
    if(!d->ops.overlay)return FGO_UNAVAILABLE;
    return d->ops.overlay(d->backend,frame,target);
}
fgo_status fgo_surface_window_mode(fgo_device *d,uint32_t mode) {
    if(!owner(d) || mode>2)return FGO_INVALID;
    if(!d->ops.window_mode)return FGO_UNAVAILABLE;
    return d->ops.window_mode(d->backend,mode);
}
fgo_status fgo_surface_activate(fgo_device *d) {
    if(!owner(d))return FGO_INVALID;
    if(!d->ops.surface_activate)return FGO_UNAVAILABLE;
    return d->ops.surface_activate(d->backend);
}
static fgo_status surface(fgo_device *d,fgo_surface_info *out,uint32_t pump) {
    if(!owner(d) || !out)return FGO_INVALID;
    fgo_status (*call)(void *,fgo_surface_info *)=pump ? d->ops.surface_pump:d->ops.surface_info;
    if(!call)return FGO_UNAVAILABLE;
    fgo_surface_info measured={0};fgo_status status=call(d->backend,&measured);if(status)return status;
    if(measured.version!=1 || measured.windowed>1 || measured.presentable>1 || measured.close_requested>1 || measured.scaled_presentation>1 ||
       measured.messages_pumped>128 || (measured.presentable && (!measured.client_width || !measured.client_height ||
       measured.client_width>4096 || measured.client_height>4096)))return FGO_DRIVER_ERROR;
    measured.render_width=d->desc.width;measured.render_height=d->desc.height;*out=measured;return FGO_OK;
}
struct fgo_stream { fgo_device *device; fgo_stream_ops ops; void *self; uint32_t failed; };
fgo_status fgo_device_stream_open(fgo_device *d,const char *vocabulary,const char *capture_dir,fgo_stream **out) {
    if(out)*out=NULL;
    if(!owner(d) || !vocabulary || !out || d->stream_open)return FGO_INVALID;
    if(!d->ops.stream_open)return FGO_UNAVAILABLE;
    fgo_stream *s=calloc(1,sizeof *s);if(!s)return FGO_UNAVAILABLE;
    fgo_status status=d->ops.stream_open(d->backend,d,vocabulary,capture_dir,&s->ops,&s->self);
    if(!s->self || !s->ops.call || !s->ops.present || !s->ops.stats || !s->ops.close){free(s);return status?status:FGO_DRIVER_ERROR;}
    /* A backend that cannot roll back a partial creation returns a cleanup
       owner with valid ops. Keep it reachable even though commands are barred. */
    s->device=d;s->failed=status!=FGO_OK;d->stream_open=1;d->stream_reclaims=s->ops.completed!=NULL;*out=s;return status;
}
static void collect(fgo_device *d);
static double now(void);
fgo_status fgo_stream_call(fgo_stream *s,const char *name,const fgo_stream_args *args,uint64_t *result) {
    if(s && !s->failed && name && args && result && s->ops.defer && s->ops.defer(s->self,name,args)){*result=0;return FGO_OK;}
    if(!s || !owner(s->device) || !name || !args || !result)return FGO_INVALID;
    if(s->failed)return FGO_UNAVAILABLE;
    return s->ops.call(s->self,name,args,result);
}
fgo_status fgo_stream_present(fgo_stream *s){
    if(!s || !owner(s->device))return FGO_INVALID;if(s->failed)return FGO_UNAVAILABLE;
    const double p0=now();fgo_status status=s->ops.present(s->self);s->device->stream_present_seconds+=now()-p0;if(status)return status;
    /* A present is the stream's frame boundary: what the guest deleted becomes native deletion once the executor says the
       device is finished with the presents that could still use it. */
    fgo_device *d=s->device;const int retiring=atomic_load_explicit(&d->retiring,memory_order_acquire)!=0;
    /* Released before this present was issued: its last possible use is in this present. */
    if(retiring && d->stream_reclaims)for(uint32_t i=0;i<d->resource_count;i++){resource *r=&d->resources[i];
        if(!r->stream_retired && atomic_load_explicit(&r->state,memory_order_acquire)==RETIRING)r->stream_retired=d->stream_presents+1;}
    d->stream_presents++;
    if(s->ops.completed){uint64_t done=0;if(!s->ops.completed(s->self,&done) && done<=d->stream_presents && done>d->stream_completed)d->stream_completed=done;}
    if(retiring && d->stream_reclaims){const double t0=now();const uint64_t before=d->reclaimed;collect(d);
        d->reclaim_seconds+=now()-t0;d->reclaim_passes++;d->reclaim_deleted+=d->reclaimed-before;}
    return FGO_OK;
}
fgo_status fgo_stream_snapshot(fgo_stream *s,fgo_stream_stats *out){if(!s || !owner(s->device) || !out)return FGO_INVALID;if(s->failed)return FGO_UNAVAILABLE;return s->ops.stats(s->self,out);}
fgo_status fgo_stream_close(fgo_stream *s) {
    if(!s || !owner(s->device))return FGO_INVALID;
    fgo_status status=s->ops.close(s->self);if(status)return status;
    s->device->stream_open=0;s->device->stream_reclaims=0;free(s);return FGO_OK;
}
void *fgo_device_backend(fgo_device *d){return owner(d)?d->backend:NULL;}
void *fgo_device_payload(fgo_device *d,fgo_id id,uint32_t kind) {
    if(!owner(d))return NULL;
    resource *r=NULL;
    if(id && id<=d->resource_count){r=&d->resources[id-1];if(atomic_load_explicit(&r->state,memory_order_acquire)==DEAD || (kind && r->kind!=kind))r=NULL;}
    return r?r->payload:NULL;
}
fgo_status fgo_device_surface_info(fgo_device *d,fgo_surface_info *out){return surface(d,out,0);}
fgo_status fgo_device_surface_pump(fgo_device *d,fgo_surface_info *out){return surface(d,out,1);}
static resource *get(fgo_device *d,fgo_id id,uint32_t kind) {
    if(!d || !id || id>d->resource_count) return NULL;
    resource *r=&d->resources[id-1];
    if(atomic_load_explicit(&r->state,memory_order_acquire)!=LIVE || !atomic_load(&r->refs) || (kind && r->kind!=kind)) return NULL;
    return r;
}
fgo_status fgo_resource_retain(fgo_device *d,fgo_id id) {
    resource *r=get(d,id,0); if(!r) return FGO_INVALID;
    unsigned refs=atomic_load(&r->refs);
    while(refs && refs<UINT_MAX) if(atomic_compare_exchange_weak(&r->refs,&refs,refs+1)) return FGO_OK;
    return FGO_INVALID;
}
fgo_status fgo_resource_release(fgo_device *d,fgo_id id) {
    if(!d || !id || id>d->resource_count) return FGO_INVALID;
    resource *r=&d->resources[id-1]; unsigned refs=atomic_load(&r->refs);
    while(refs) if(atomic_compare_exchange_weak(&r->refs,&refs,refs-1)) {
        if(refs==1){atomic_store_explicit(&r->state,RETIRING,memory_order_release);atomic_fetch_add_explicit(&d->retiring,1,memory_order_release);}
        return FGO_OK;
    }
    return FGO_INVALID;
}
static void collect(fgo_device *d) {
    /* Worker release changes only atomic counters. Owner scans retirement states;
       dependency releases can make another record eligible during this scan. */
    int progress;
    do { progress=0;
        for(uint32_t i=0;i<d->resource_count;i++) {
            resource *r=&d->resources[i];
            if(atomic_load_explicit(&r->state,memory_order_acquire)!=RETIRING || r->last_use>d->completed_serial) continue;
            /* With a stream executor that reports completion, the record also waits for the presents that may still use
               it. The stamp is taken no earlier than the final release, so it is conservative. */
            if(d->stream_open && d->stream_reclaims){
                if(!r->stream_retired)r->stream_retired=d->stream_presents+1;
                if(r->stream_retired>d->stream_completed)continue;
            }
            if(r->kind==FGO_KIND_BINDING) {
                fgo_resource_release(d,r->texture); fgo_resource_release(d,r->sampler);
            } else d->ops.delete_resource(d->backend,r->kind,r->payload);
            if(r->kind==FGO_KIND_BUFFER)d->buffer_bytes-=r->buffer.bytes;
            r->payload=NULL; atomic_store(&r->state,DEAD); d->stats.deferred_deletions++; progress=1;
            atomic_fetch_sub_explicit(&d->retiring,1,memory_order_acq_rel);d->free_slots[d->free_count++]=i;d->reclaimed++;
        }
    } while(progress);
}
static int table_full(fgo_device *d) {
    if(d->resource_count<MAX_RESOURCES || d->free_count)return 0;
    d->table_full_refusals++;return 1;
}
static resource *new_resource(fgo_device *d,uint32_t kind,fgo_id *out) {
    uint32_t index;
    if(d->free_count)index=d->free_slots[--d->free_count];
    else { if(d->resource_count==MAX_RESOURCES) return NULL; index=atomic_load(&d->resource_count); }
    /* A reused slot was DEAD: no reference, mapping, residency or frame use is left in it. */
    resource *r=&d->resources[index]; memset(r,0,sizeof *r); r->kind=kind;
    atomic_init(&r->refs,1); atomic_init(&r->state,LIVE);
    if(index==d->resource_count)atomic_store(&d->resource_count,index+1);
    d->created++;uint32_t existing=d->resource_count-d->free_count;if(existing>d->live_high_water)d->live_high_water=existing;
    *out=index+1; return r;
}
static int buffer_range(resource *r,uint64_t offset,uint64_t bytes) {
    return r && bytes && offset<=r->buffer.bytes && bytes<=r->buffer.bytes-offset;
}
static int buffer_idle(fgo_device *d,resource *r){return !r->external_gpu_reads&&r->last_use<=d->completed_serial;}
fgo_status fgo_buffer_create(fgo_device *d,const fgo_buffer_desc *desc,fgo_id *out) {
    if(!owner(d) || !desc || !out || !desc->bytes || desc->bytes>SIZE_MAX || !desc->usage || (desc->usage&~63u) || desc->cpu_visible>1)return FGO_INVALID;
    *out=0;
    if(!d->ops.buffer || !d->ops.buffer_map || !d->ops.buffer_read || !d->ops.buffer_write || !d->ops.buffer_flush || table_full(d))return FGO_UNAVAILABLE;
    void *payload=NULL;fgo_status status=d->ops.buffer(d->backend,desc,&payload);if(status)return status;
    if(!payload)return FGO_DRIVER_ERROR;
    resource *r=new_resource(d,FGO_KIND_BUFFER,out);r->payload=payload;r->buffer=*desc;
    d->buffer_bytes+=desc->bytes;if(d->buffer_bytes>d->buffer_bytes_high_water)d->buffer_bytes_high_water=d->buffer_bytes;
    r->generation=++d->buffer_generation;return FGO_OK;
}
fgo_status fgo_buffer_address(fgo_device *d,fgo_id id,fgo_buffer_address_info *out) {
    if(!owner(d) || !out)return FGO_INVALID;
    resource *r=get(d,id,FGO_KIND_BUFFER);if(!r || !(r->buffer.usage&FGO_BUFFER_USAGE_ADDRESSABLE))return FGO_INVALID;
    if(!r->address){
        if(!d->ops.buffer_address)return FGO_UNAVAILABLE;
        uint64_t address=0;fgo_status status=d->ops.buffer_address(d->backend,r->payload,&address);if(status)return status;
        /* The native device must issue a usable, exclusive range. */
        if(!address || address>UINT64_MAX-r->buffer.bytes)return FGO_DRIVER_ERROR;
        for(uint32_t i=0;i<d->resource_count;i++){resource *o=&d->resources[i];
            if(o==r || o->kind!=FGO_KIND_BUFFER || !o->address || atomic_load_explicit(&o->state,memory_order_acquire)==DEAD)continue;
            if(address<o->address+o->buffer.bytes && o->address<address+r->buffer.bytes)return FGO_DRIVER_ERROR;}
        r->address=address;d->address_index_dirty=1;
    }
    *out=(fgo_buffer_address_info){r->address,r->buffer.bytes,r->generation,r->resident};return FGO_OK;
}
fgo_status fgo_buffer_set_resident(fgo_device *d,fgo_id id,uint32_t access) {
    if(!owner(d) || access>FGO_RESIDENT_READ_WRITE)return FGO_INVALID;
    resource *r=get(d,id,FGO_KIND_BUFFER);if(!r || !(r->buffer.usage&FGO_BUFFER_USAGE_ADDRESSABLE))return FGO_INVALID;
    if(r->external_gpu_reads)return FGO_UNAVAILABLE;
    if(!d->ops.buffer_resident)return FGO_UNAVAILABLE;
    fgo_status status=d->ops.buffer_resident(d->backend,r->payload,access);if(status)return status;
    if(r->resident!=access)d->address_index_dirty=1;
    r->resident=access;return FGO_OK;
}
static resource *containing(fgo_device *d,fgo_id id,uint64_t address) {
    resource *r=get(d,id,FGO_KIND_BUFFER);
    return r && r->address && r->resident && address>=r->address && address-r->address<r->buffer.bytes ? r:NULL;
}
static int address_entry_order(const void *a,const void *b){
    const uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b;return x<y?-1:x>y?1:0;
}
static void address_index_rebuild(fgo_device *d){
    d->address_index_dirty=0;d->address_index_count=0;
    const uint32_t n=d->resource_count;
    if(n>d->address_index_capacity){void *grown=realloc(d->address_index,(size_t)n*sizeof *d->address_index);if(!grown)return;d->address_index=grown;d->address_index_capacity=n;}
    for(uint32_t i=0;i<n;i++){resource *r=&d->resources[i];
        if(r->kind!=FGO_KIND_BUFFER || !r->address || !r->resident || atomic_load_explicit(&r->state,memory_order_acquire)==DEAD)continue;
        d->address_index[d->address_index_count].address=r->address;d->address_index[d->address_index_count].id=i+1;d->address_index_count++;}
    qsort(d->address_index,d->address_index_count,sizeof *d->address_index,address_entry_order);
}
fgo_status fgo_address_resolve(fgo_device *d,uint64_t address,uint64_t bytes,fgo_buffer_view *out) {
    if(!owner(d) || !out || !address || !bytes)return FGO_INVALID;
    /* Live resident ranges are disjoint, so at most one buffer contains the address: the previous answer first
       (consecutive ranges mostly fall in one buffer), then the sorted index, then the full scan, which also covers
       anything the index has not seen yet. Every candidate is checked by containing(). */
    resource *r=d->resolve_hint?containing(d,d->resolve_hint,address):NULL;fgo_id id=d->resolve_hint;
    if(!r){
        if(d->address_index_dirty || !d->address_index)address_index_rebuild(d);
        uint32_t lo=0,hi=d->address_index_count;
        while(lo<hi){uint32_t mid=(lo+hi)/2;if(d->address_index[mid].address<=address)lo=mid+1;else hi=mid;}
        if(lo>0 && (r=containing(d,d->address_index[lo-1].id,address)))id=d->address_index[lo-1].id;
    }
    if(!r){for(uint32_t i=0;!r && i<d->resource_count;i++)if((r=containing(d,i+1,address)))id=i+1;
        if(r)d->address_index_dirty=1;}
    if(!r)return FGO_INVALID;
    uint64_t offset=address-r->address;if(bytes>r->buffer.bytes-offset)return FGO_INVALID;
    d->resolve_hint=id;*out=(fgo_buffer_view){id,0,offset,bytes,r->generation};return FGO_OK;
}
fgo_status fgo_buffer_get_info(fgo_device *d,fgo_id id,fgo_buffer_info *out) {
    if(!owner(d) || !out)return FGO_INVALID;
    resource *r=get(d,id,FGO_KIND_BUFFER);if(!r)return FGO_INVALID;
    *out=(fgo_buffer_info){r->buffer.bytes,r->buffer.usage,r->buffer.cpu_visible,r->mapping!=NULL,!buffer_idle(d,r)};return FGO_OK;
}
fgo_status fgo_buffer_gpu_read_begin(fgo_device *d,fgo_id id) {
    if(!owner(d))return FGO_INVALID;resource *r=get(d,id,FGO_KIND_BUFFER);
    if(!r)return FGO_INVALID;
    if(!buffer_idle(d,r)||(r->mapping&&!r->map_persistent))return FGO_UNAVAILABLE;
    fgo_status status=fgo_resource_retain(d,id);if(status)return status;
    r->external_gpu_reads=1;return FGO_OK;
}
fgo_status fgo_buffer_gpu_read_end(fgo_device *d,fgo_id id) {
    if(!owner(d))return FGO_INVALID;resource *r=get(d,id,FGO_KIND_BUFFER);
    if(!r||r->external_gpu_reads!=1)return FGO_INVALID;
    r->external_gpu_reads=0;return fgo_resource_release(d,id);
}
fgo_status fgo_buffer_map(fgo_device *d,fgo_id id,uint64_t offset,uint64_t bytes,void **out) {
    if(!owner(d) || !out)return FGO_INVALID;*out=NULL;
    resource *r=get(d,id,FGO_KIND_BUFFER);if(!buffer_range(r,offset,bytes) || r->mapping)return FGO_INVALID;
    if(!r->buffer.cpu_visible)return FGO_UNAVAILABLE;   /* GPU-local storage is never mapped */
    if(!buffer_idle(d,r))return FGO_UNAVAILABLE;
    if(fgo_resource_retain(d,id))return FGO_INVALID;
    void *mapping=NULL;fgo_status status=d->ops.buffer_map(d->backend,r->payload,offset,bytes,&mapping);
    if(status || !mapping){fgo_resource_release(d,id);return status?status:FGO_DRIVER_ERROR;}
    r->mapping=mapping;r->map_offset=offset;r->map_bytes=bytes;*out=mapping;return FGO_OK;
}
fgo_status fgo_buffer_map_persistent_write(fgo_device *d,fgo_id id,uint64_t offset,uint64_t bytes,void **out) {
    fgo_status status=fgo_buffer_map(d,id,offset,bytes,out);
    if(!status)get(d,id,FGO_KIND_BUFFER)->map_persistent=1;
    return status;
}
fgo_status fgo_buffer_unmap(fgo_device *d,fgo_id id) {
    if(!owner(d))return FGO_INVALID;resource *r=get(d,id,FGO_KIND_BUFFER);if(!r || !r->mapping)return FGO_INVALID;
    if(r->external_gpu_reads)return FGO_UNAVAILABLE;
    fgo_status status=d->ops.buffer_flush(d->backend,r->payload,r->map_offset,r->map_bytes);if(status)return status;
    r->mapping=NULL;r->map_offset=r->map_bytes=0;r->map_persistent=0;return fgo_resource_release(d,id);
}
fgo_status fgo_buffer_flush(fgo_device *d,fgo_id id,uint64_t offset,uint64_t bytes) {
    if(!owner(d))return FGO_INVALID;resource *r=get(d,id,FGO_KIND_BUFFER);if(!buffer_range(r,offset,bytes))return FGO_INVALID;
    if(!buffer_idle(d,r))return FGO_UNAVAILABLE;
    if(r->mapping && (offset<r->map_offset || offset-r->map_offset>r->map_bytes || bytes>r->map_bytes-(offset-r->map_offset)))return FGO_INVALID;
    return d->ops.buffer_flush(d->backend,r->payload,offset,bytes);
}
fgo_status fgo_buffer_read(fgo_device *d,fgo_id id,uint64_t offset,void *out,uint64_t bytes) {
    if(!owner(d) || !out)return FGO_INVALID;resource *r=get(d,id,FGO_KIND_BUFFER);if(!buffer_range(r,offset,bytes))return FGO_INVALID;
    if(!buffer_idle(d,r))return FGO_UNAVAILABLE;
    return d->ops.buffer_read(d->backend,r->payload,offset,out,bytes);
}
fgo_status fgo_buffer_write(fgo_device *d,fgo_id id,uint64_t offset,const void *in,uint64_t bytes) {
    if(!owner(d) || !in)return FGO_INVALID;resource *r=get(d,id,FGO_KIND_BUFFER);if(!buffer_range(r,offset,bytes) || r->mapping)return FGO_INVALID;
    if(!buffer_idle(d,r))return FGO_UNAVAILABLE;
    return d->ops.buffer_write(d->backend,r->payload,offset,in,bytes);
}
fgo_status fgo_buffer_copy(fgo_device *d,fgo_id source,uint64_t source_offset,fgo_id target,uint64_t target_offset,uint64_t bytes) {
    if(!owner(d))return FGO_INVALID;
    resource *a=get(d,source,FGO_KIND_BUFFER),*b=get(d,target,FGO_KIND_BUFFER);
    if(!buffer_range(a,source_offset,bytes) || !buffer_range(b,target_offset,bytes) || bytes>SIZE_MAX)return FGO_INVALID;
    if(a==b && source_offset<target_offset+bytes && target_offset<source_offset+bytes)return FGO_INVALID;
    if(!buffer_idle(d,a) || !buffer_idle(d,b))return FGO_UNAVAILABLE;
    if(d->ops.buffer_copy){fgo_status native=d->ops.buffer_copy(d->backend,a->payload,source_offset,b->payload,target_offset,bytes);if(native!=FGO_UNAVAILABLE)return native;}
    uint8_t *staging=malloc((size_t)bytes);if(!staging)return FGO_UNAVAILABLE;
    fgo_status status=d->ops.buffer_read(d->backend,a->payload,source_offset,staging,bytes);
    if(!status)status=d->ops.buffer_write(d->backend,b->payload,target_offset,staging,bytes);
    free(staging);return status;
}
fgo_status fgo_texture_create(fgo_device *d,const fgo_texture_desc *desc,fgo_id *out) {
    if(!owner(d) || !desc || !out || !desc->width || !desc->height || desc->width>4096 || desc->height>4096) return FGO_INVALID;
    *out=0; if(desc->format!=FGO_FORMAT_RGBA8_UNORM) return FGO_UNAVAILABLE;
    if(desc->render_target) {
        if(desc->rgba || desc->byte_count || desc->width!=d->desc.width || desc->height!=d->desc.height) return FGO_INVALID;
    } else { fgo_image image={desc->width,desc->height,desc->rgba,desc->byte_count}; if(fgo_validate_image(&image)) return FGO_INVALID; }
    if(table_full(d)) return FGO_UNAVAILABLE;
    void *payload=NULL; fgo_status s=d->ops.texture(d->backend,desc,&payload); if(s) return s;
    resource *r=new_resource(d,FGO_KIND_TEXTURE,out); r->payload=payload; r->image=*desc; r->image.rgba=NULL;
    return FGO_OK;
}
fgo_status fgo_sampler_create(fgo_device *d,const fgo_sampler_desc *desc,fgo_id *out) {
    if(!owner(d) || !desc || !out || desc->wrap!=FGO_WRAP_CLAMP || (desc->filter!=FGO_FILTER_NEAREST && desc->filter!=FGO_FILTER_LINEAR)) return FGO_INVALID;
    *out=0;
    for(uint32_t i=0;i<d->resource_count;i++) {
        resource *r=get(d,i+1,FGO_KIND_SAMPLER);
        if(r && r->sampling.filter==desc->filter && r->sampling.wrap==desc->wrap) { fgo_status s=fgo_resource_retain(d,i+1); if(!s)*out=i+1; return s; }
    }
    if(table_full(d)) return FGO_UNAVAILABLE;
    void *payload=NULL; fgo_status s=d->ops.sampler(d->backend,desc,&payload); if(s)return s;
    resource *r=new_resource(d,FGO_KIND_SAMPLER,out);r->sampling=*desc;r->payload=payload; return FGO_OK;
}
fgo_status fgo_texture_sampler_create(fgo_device *d,fgo_id texture,fgo_id sampler,fgo_id *out) {
    if(!owner(d) || !out || !get(d,texture,FGO_KIND_TEXTURE) || !get(d,sampler,FGO_KIND_SAMPLER)) return FGO_INVALID;
    *out=0;
    for(uint32_t i=0;i<d->resource_count;i++) { resource *r=get(d,i+1,FGO_KIND_BINDING);
        if(r && r->texture==texture && r->sampler==sampler) { fgo_status s=fgo_resource_retain(d,i+1);if(!s)*out=i+1;return s; }
    }
    if(table_full(d)) return FGO_UNAVAILABLE;
    if(fgo_resource_retain(d,texture))return FGO_INVALID;
    if(fgo_resource_retain(d,sampler)) { fgo_resource_release(d,texture);return FGO_INVALID; }
    resource *r=new_resource(d,FGO_KIND_BINDING,out);r->texture=texture;r->sampler=sampler;return FGO_OK;
}
static double now(void) { struct timespec t; timespec_get(&t,TIME_UTC);return (double)t.tv_sec+(double)t.tv_nsec/1e9; }
static fgo_status retire_slot(fgo_device *d,uint32_t slot) {
    frame_slot *f=&d->slots[slot]; if(!f->submitted)return FGO_OK;
    double deadline=now()+10.;
    for(;;) {
        uint32_t result=FGO_POLL_PENDING;d->stats.polls++;
        fgo_status s=d->ops.poll(d->backend,slot,&result);
        if(s || (result!=FGO_POLL_PENDING && result!=FGO_POLL_READY)) {d->faulted=1;return s ? s:FGO_DRIVER_ERROR;}
        if(result==FGO_POLL_READY)break;
        d->stats.pending_polls++;
        if(now()>deadline) {d->faulted=1;return FGO_DRIVER_ERROR;}
        d->ops.yield_thread(d->backend);
    }
    uint64_t bytes=(uint64_t)d->desc.width*d->desc.height*4;
    fgo_status s=d->ops.capture(d->backend,slot,d->capture,bytes);if(s){d->faulted=1;return s;}
    if(d->desc.capture)d->desc.capture(d->desc.capture_user,f->frame,d->capture,bytes);
    d->completed_serial=f->frame; d->stats.completed++; f->submitted=0;
    for(uint32_t i=0;i<f->ref_count;i++)fgo_resource_release(d,f->refs[i]); f->ref_count=0;
    collect(d);return FGO_OK;
}
fgo_status fgo_frame_begin(fgo_device *d) {
    if(!owner(d) || d->active || d->faulted || d->slots[d->slot].submitted || d->arena_generation==UINT64_MAX)return FGO_INVALID;
    collect(d);d->active=1;d->flushed=0;d->used[0]=d->used[1]=0;
    d->arena_generation++; /* Cancellation must not revive views on retry. */
    memset(&d->packet,0,sizeof(d->packet));d->packet.slot=d->slot;d->packet.frame=d->stats.submitted+1;
    return FGO_OK;
}
fgo_status fgo_frame_allocate(fgo_device *d,uint32_t arena,uint64_t bytes,uint64_t alignment,fgo_buffer_view *out) {
    if(!owner(d) || !d->active || d->flushed || arena>1 || !out || !bytes || !alignment || (alignment&(alignment-1)))return FGO_INVALID;
    uint64_t used=d->used[arena];if(used>UINT64_MAX-(alignment-1))return FGO_INVALID;
    uint64_t aligned=(used+alignment-1)&~(alignment-1);
    if(aligned>d->capacity[arena] || bytes>d->capacity[arena]-aligned)return FGO_UNAVAILABLE;
    *out=(fgo_buffer_view){ARENA_ID(arena),0,(uint64_t)d->slot*d->capacity[arena]+aligned,bytes,d->arena_generation};
    d->used[arena]=aligned+bytes;return FGO_OK;
}
static int view_valid(fgo_device *d,const fgo_buffer_view *v,uint32_t arena) {
    uint64_t start=(uint64_t)d->slot*d->capacity[arena];
    return v && v->resource==ARENA_ID(arena) && v->generation==d->arena_generation && v->offset>=start && v->offset-start<=d->used[arena] && v->length<=d->used[arena]-(v->offset-start);
}
fgo_status fgo_frame_write(fgo_device *d,const fgo_buffer_view *v,const void *bytes,uint64_t count) {
    if(!owner(d) || !d->active || d->flushed || !bytes || !v || count!=v->length)return FGO_INVALID;
    uint32_t a=v->resource==ARENA_ID(0)?0:1;if(!view_valid(d,v,a))return FGO_INVALID;
    memcpy(d->shadow[a]+v->offset-(uint64_t)d->slot*d->capacity[a],bytes,(size_t)count);return FGO_OK;
}
fgo_status fgo_frame_flush(fgo_device *d) {
    if(!owner(d) || !d->active || d->flushed)return FGO_INVALID;
    fgo_status s=d->ops.upload(d->backend,d->slot,d->shadow[0],d->used[0],d->shadow[1],d->used[1]);
    if(!s)d->flushed=1;return s;
}
static fgo_status frame_reference(fgo_device *d,fgo_id id) {
    frame_slot *f=&d->slots[d->slot];if(f->ref_count==MAX_FRAME_REFS)return FGO_UNAVAILABLE;
    fgo_status status=fgo_resource_retain(d,id);if(status)return status;f->refs[f->ref_count++]=id;
    d->resources[id-1].last_use=d->packet.frame;
    return FGO_OK;
}
fgo_status fgo_buffer_frame_reference(fgo_device *d,fgo_id id) {
    if(!owner(d) || !d->active)return FGO_INVALID;
    resource *r=get(d,id,FGO_KIND_BUFFER);if(!r || r->mapping)return FGO_INVALID;
    return frame_reference(d,id);
}
fgo_status fgo_pass_begin(fgo_device *d,const fgo_pass *pass) {
    if(!owner(d) || !d->active || !pass || d->packet.pass_count==FGO_MAX_PASSES)return FGO_INVALID;
    resource *r=get(d,pass->target,FGO_KIND_TEXTURE);if(!r || !r->image.render_target)return FGO_INVALID;
    fgo_status status=frame_reference(d,pass->target);if(status)return status;
    fgo_backend_pass *p=&d->packet.passes[d->packet.pass_count++];p->pass=*pass;p->target=r->payload;p->first_draw=d->packet.draw_count;
    return FGO_OK;
}
fgo_status fgo_draw_record(fgo_device *d,const fgo_draw *draw) {
    if(!owner(d) || !d->active || !draw || !d->packet.pass_count || d->packet.draw_count==FGO_MAX_DRAWS)return FGO_INVALID;
    if(draw->primitive!=FGO_PRIMITIVE_TRIANGLES || draw->instance_count!=1 || draw->index_format!=FGO_FORMAT_INDEX_U16 || draw->stream_count!=3 || !draw->index_count || draw->index_count>INT_MAX)return FGO_INVALID;
    if(!view_valid(d,&draw->indices,0) || !view_valid(d,&draw->uniform,1) || draw->uniform.length<sizeof(fgo_draw_uniform) || draw->uniform.offset%256 || draw->indices.offset%2 || (uint64_t)draw->first_index*2>draw->indices.length || (uint64_t)draw->index_count*2>draw->indices.length-(uint64_t)draw->first_index*2)return FGO_INVALID;
    uint32_t max_index=0;uint64_t local=draw->indices.offset-(uint64_t)d->slot*d->capacity[0];
    for(uint32_t i=0;i<draw->index_count;i++){uint16_t index;memcpy(&index,d->shadow[0]+local+((uint64_t)draw->first_index+i)*2,2);if(index>max_index)max_index=index;}
    const uint32_t widths[3]={12,8,4};
    for(uint32_t i=0;i<3;i++)if(!view_valid(d,&draw->vertices[i],0) || draw->vertices[i].stride!=sizeof(fgo_semantic_vertex) || (uint64_t)max_index*draw->vertices[i].stride+widths[i]>draw->vertices[i].length)return FGO_INVALID;
    if(draw->vertices[0].offset%4 || draw->vertices[1].offset%4)return FGO_INVALID;
    if(draw->blend>1 || draw->depth_test>1 || draw->depth_write>1 || draw->cull_back>1)return FGO_INVALID;
    resource *binding=get(d,draw->texture_sampler,FGO_KIND_BINDING);if(!binding)return FGO_INVALID;
    resource *texture=get(d,binding->texture,FGO_KIND_TEXTURE),*sampler=get(d,binding->sampler,FGO_KIND_SAMPLER);
    fgo_backend_pass *pass=&d->packet.passes[d->packet.pass_count-1];
    if(!texture || !sampler || binding->texture==pass->pass.target)return FGO_INVALID; /* separate-image feedback */
    fgo_status status=frame_reference(d,draw->texture_sampler);if(status)return status;
    fgo_backend_draw *packet=&d->packet.draws[d->packet.draw_count++];packet->draw=*draw;packet->texture=texture->payload;packet->sampler=sampler->payload;pass->draw_count++;
    texture->last_use=sampler->last_use=d->packet.frame;
    return FGO_OK;
}
fgo_status fgo_frame_end(fgo_device *d) {
    if(!owner(d) || !d->active || !d->flushed || !d->packet.pass_count)return FGO_INVALID;
    fgo_status s=d->ops.submit(d->backend,&d->packet);if(s){d->faulted=1;return s;}
    frame_slot *f=&d->slots[d->slot];f->submitted=1;f->frame=d->packet.frame;d->stats.submitted++;
    if(d->used[0]>d->stats.vertex_peak)d->stats.vertex_peak=d->used[0];if(d->used[1]>d->stats.uniform_peak)d->stats.uniform_peak=d->used[1];
    d->active=0;d->slot=(d->slot+1)%3;
    if(d->slots[d->slot].submitted){d->stats.slot_reuses++;return retire_slot(d,d->slot);}return FGO_OK;
}
fgo_status fgo_frame_cancel(fgo_device *d) {
    if(!owner(d) || !d->active || d->faulted || d->slots[d->slot].submitted)return FGO_INVALID;
    frame_slot *f=&d->slots[d->slot];
    /* Recorded references marked this unsubmitted serial as their last use.
       The preceding submitted serial is a conservative real GPU lifetime. */
    for(uint32_t i=0;i<d->resource_count;i++)if(d->resources[i].last_use==d->packet.frame)
        d->resources[i].last_use=d->stats.submitted;
    for(uint32_t i=0;i<f->ref_count;i++)fgo_resource_release(d,f->refs[i]);
    f->ref_count=0;d->used[0]=d->used[1]=0;d->flushed=0;d->active=0;
    memset(&d->packet,0,sizeof d->packet);collect(d);return FGO_OK;
}
fgo_status fgo_device_drain(fgo_device *d) {
    if(d&&owner(d))for(uint32_t i=0;i<d->resource_count;++i)if(d->resources[i].external_gpu_reads)return FGO_UNAVAILABLE;
    if(!owner(d) || d->active)return FGO_INVALID;
    for(;;){uint32_t oldest=3;uint64_t frame=UINT64_MAX;for(uint32_t i=0;i<3;i++)if(d->slots[i].submitted && d->slots[i].frame<frame){oldest=i;frame=d->slots[i].frame;}
        if(oldest==3)break;fgo_status s=retire_slot(d,oldest);if(s)return s;
    } collect(d);return FGO_OK;
}
void fgo_device_stats(fgo_device *d,fgo_frame_stats *out){if(owner(d)&&out)*out=d->stats;}
void fgo_device_resource_stats(fgo_device *d,fgo_resource_stats *out) {
    if(!owner(d) || !out)return;
    fgo_resource_stats s={MAX_RESOURCES,d->resource_count,d->free_count,0,0,d->live_high_water};
    for(uint32_t i=0;i<d->resource_count;i++){resource *r=&d->resources[i];uint32_t state=atomic_load_explicit(&r->state,memory_order_acquire);
        if(state==RETIRING){s.retiring++;continue;}
        if(state!=LIVE)continue;
        s.live++;
        if(r->kind==FGO_KIND_BUFFER)s.live_buffers++;else if(r->kind==FGO_KIND_TEXTURE)s.live_textures++;
        else if(r->kind==FGO_KIND_SAMPLER)s.live_samplers++;else if(r->kind==FGO_KIND_BINDING)s.live_bindings++;}
    s.live_buffer_bytes=d->buffer_bytes;s.live_buffer_bytes_high_water=d->buffer_bytes_high_water; /* native storage: includes retiring buffers */
    s.created=d->created;s.reclaimed=d->reclaimed;s.table_full_refusals=d->table_full_refusals;
    s.stream_presents=d->stream_presents;s.stream_completed=d->stream_completed;
    s.stream_present_seconds=d->stream_present_seconds;s.reclaim_seconds=d->reclaim_seconds;s.reclaim_passes=d->reclaim_passes;s.reclaim_deleted=d->reclaim_deleted;*out=s;
}
fgo_status fgo_device_from_backend(const fgo_device_desc *desc,void *backend,fgo_semantic_ops ops,fgo_device **out) {
    if(!out)return FGO_INVALID;*out=NULL;
    if(!desc || !desc->width || !desc->height || desc->width>4096 || desc->height>4096 || !desc->vertex_segment_bytes || !desc->uniform_segment_bytes || desc->uniform_segment_bytes%256 || desc->vertex_segment_bytes>SIZE_MAX/3 || desc->uniform_segment_bytes>SIZE_MAX/3 || !ops.owner_thread || !ops.yield_thread || !ops.texture || !ops.sampler || !ops.delete_resource || !ops.upload || !ops.submit || !ops.poll || !ops.capture || !ops.wait_idle || !ops.destroy)return FGO_INVALID;
    fgo_device *d=calloc(1,sizeof(*d));if(!d)return FGO_UNAVAILABLE;
    d->resources=calloc(MAX_RESOURCES,sizeof *d->resources);d->free_slots=calloc(MAX_RESOURCES,sizeof *d->free_slots);
    if(!d->resources || !d->free_slots){free(d->resources);free(d->free_slots);free(d);return FGO_UNAVAILABLE;}
    atomic_init(&d->resource_count,0);atomic_init(&d->retiring,0);
    d->desc=*desc;d->ops=ops;d->backend=backend;d->capacity[0]=desc->vertex_segment_bytes;d->capacity[1]=desc->uniform_segment_bytes;
    d->shadow[0]=calloc(1,(size_t)d->capacity[0]);d->shadow[1]=calloc(1,(size_t)d->capacity[1]);d->capture=malloc((size_t)desc->width*desc->height*4);
    if(!d->shadow[0] || !d->shadow[1] || !d->capture){free(d->shadow[0]);free(d->shadow[1]);free(d->capture);free(d->resources);free(d->free_slots);free(d);return FGO_UNAVAILABLE;}
    *out=d;return FGO_OK;
}
fgo_status fgo_device_create(uint32_t kind,const fgo_device_desc *desc,fgo_device **out) {
    if(!out || !desc)return FGO_INVALID;*out=NULL;
    if(!desc->width || !desc->height || desc->width>4096 || desc->height>4096 || !desc->vertex_segment_bytes || !desc->uniform_segment_bytes || desc->uniform_segment_bytes%256 || desc->vertex_segment_bytes>SIZE_MAX/3 || desc->uniform_segment_bytes>SIZE_MAX/3)return FGO_INVALID;
    void *backend=NULL;fgo_semantic_ops ops={0};fgo_status s=fgo_backend_create(kind,desc,&backend,&ops);
    if(s)return s;s=fgo_device_from_backend(desc,backend,ops,out);if(s)ops.destroy(backend);return s;
}
void fgo_device_destroy(fgo_device *d) {
    if(!d || !owner(d))return;
    if(d->stream_open){fgo_log(d->desc.diagnostics,2,"device retained until guest stream ownership closes");return;}
    for(uint32_t i=0;i<d->resource_count;++i)if(d->resources[i].external_gpu_reads){fgo_log(d->desc.diagnostics,2,"device retained until private native buffer reads complete");return;}
    /* Shutdown joins/completes GPU work before force-closing any remaining owned
       handles. Callers must join workers before destroying the device itself. */
    fgo_device_drain(d);d->ops.wait_idle(d->backend);
    for(uint32_t i=0;i<d->resource_count;i++){resource *r=&d->resources[i];if(atomic_load(&r->state)!=DEAD && r->kind!=FGO_KIND_BINDING && r->payload)d->ops.delete_resource(d->backend,r->kind,r->payload);}
    d->ops.destroy(d->backend);free(d->address_index);free(d->shadow[0]);free(d->shadow[1]);free(d->capture);free(d->resources);free(d->free_slots);free(d);
}

/* The renderer's newest completed frame (graphics.h). One 64-bit word holds both times (microseconds), so a reader never sees the busy time of one frame with the span of
   another; the sequence number only tells that a new frame arrived */
static uint64_t gpu_frame_seq, gpu_frame_packed;
void fgo_gpu_frame_publish(float busy_ms, float span_ms) {
    const uint64_t b = busy_ms > 0 ? (uint64_t)(busy_ms * 1000.0f + 0.5f) : 0, s = span_ms > 0 ? (uint64_t)(span_ms * 1000.0f + 0.5f) : 0;
    __atomic_store_n(&gpu_frame_packed, (b & 0xffffffffu) << 32 | (s & 0xffffffffu), __ATOMIC_RELAXED);
    __atomic_add_fetch(&gpu_frame_seq, 1, __ATOMIC_RELEASE);
}
uint64_t fgo_gpu_frame_latest(float *busy_ms, float *span_ms) {
    const uint64_t seq = __atomic_load_n(&gpu_frame_seq, __ATOMIC_ACQUIRE), v = __atomic_load_n(&gpu_frame_packed, __ATOMIC_RELAXED);
    if (busy_ms) *busy_ms = (float)(v >> 32) / 1000.0f;
    if (span_ms) *span_ms = (float)(v & 0xffffffffu) / 1000.0f;
    return seq;
}

/* The temporal upscaler's status (graphics.h): written by the renderer, read by the menu and the scale seam; a torn read
   shows a mixed status for one menu frame at most, so a lock is not needed for its use */
static fgo_temporal_status temporal_status;
void fgo_temporal_publish(const fgo_temporal_status *s) { if (s) { temporal_status = *s; __atomic_thread_fence(__ATOMIC_RELEASE); } }
void fgo_temporal_latest(fgo_temporal_status *out) { if (out) { __atomic_thread_fence(__ATOMIC_ACQUIRE); *out = temporal_status; } }
/* one writer (the guest thread's menu), any reader (the renderer): the choice is packed into one 64-bit word, so a reader
   never sees half of a request */
static uint64_t temporal_request_word;
void fgo_temporal_request_set(uint32_t upscaler, uint32_t quality, uint32_t sharpness) {
    const uint64_t old = __atomic_load_n(&temporal_request_word, __ATOMIC_ACQUIRE);
    const uint32_t choice = (upscaler & 0xff) | (quality & 0xff) << 8 | (sharpness & 0xff) << 16;
    if ((old >> 32) && (uint32_t)old == choice) return;
    __atomic_store_n(&temporal_request_word, (((old >> 32) + 1) << 32) | choice, __ATOMIC_RELEASE);
}
void fgo_temporal_request_latest(fgo_temporal_request *out) {
    if (!out) return;
    const uint64_t w = __atomic_load_n(&temporal_request_word, __ATOMIC_ACQUIRE);
    out->generation = (uint32_t)(w >> 32); out->upscaler = (uint32_t)w & 0xff; out->quality = (uint32_t)(w >> 8) & 0xff; out->sharpness = (uint32_t)(w >> 16) & 0xff;
}
