/* guest_buffers.h in C++: without the Rust library, and what the Rust one is compared with (tests/buffers_compare.cpp).
   Needs lift_rt.h, GUEST_IMAGE_BASE/SIZE and the names of the registers. */
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>
#include "guest_buffers.h"
#include "../../../core/graphics.h"
struct GuestBuffer{fgo_id resource;void *map;uint64_t bytes;uint32_t resident;bool nameOnly;
    uint64_t mapOffset,mapBytes; /* the range the image mapped; its flush offsets are relative to its start */
};
/* A buffer object the image created without storage: a name of its own range, no device object. */
#define BUFFER_NAME_ONLY_BASE 0x40000000u
struct fgo_buffers{fgo_buffers_host host;std::vector<GuestBuffer> list;std::unordered_map<fgo_id,size_t> index; /* name -> position */
    u32 target,binding,name_only;unsigned noted;bool placement_noted;fgo_buffers_counts counts;u64 flag_count[16][2],flag_bytes[16][2];};
static fgo_buffers *BUF;static fgo_buffers_stop *BUF_stop; /* those of the call that runs */
static void buffers_log(const char *format,...){char text[1024];va_list l;va_start(l,format);vsnprintf(text,sizeof text,format,l);va_end(l);BUF->host.log(text);}
static unsigned long long buffers_rva(u64 a){return a>=GUEST_IMAGE_BASE&&a<GUEST_IMAGE_BASE+GUEST_IMAGE_SIZE?a-GUEST_IMAGE_BASE:a;}
static uint32_t buffers_stop(const char *symbol,const char *reason,u64 detail){snprintf(BUF_stop->symbol,sizeof BUF_stop->symbol,"%s",symbol);snprintf(BUF_stop->reason,sizeof BUF_stop->reason,"%s",reason);BUF_stop->detail=detail;return FGO_BUFFERS_STOP;}
/* The image deleted this buffer object: its entry goes (order is irrelevant, names are unique), so every per-command
   lookup scans the buffers that exist, not every buffer the session ever created. */
static void buffers_forget(size_t i){
    BUF->index.erase(BUF->list[i].resource);
    if(i+1<BUF->list.size()){BUF->list[i]=BUF->list.back();BUF->index[BUF->list[i].resource]=i;}
    BUF->list.pop_back();
}
static void buffers_add(const GuestBuffer &entry){BUF->index[entry.resource]=BUF->list.size();BUF->list.push_back(entry);}
static size_t buffers_position(fgo_id id){if(!id)return SIZE_MAX;auto found=BUF->index.find(id);return found==BUF->index.end()?SIZE_MAX:found->second;}
static GuestBuffer *buffers_find(fgo_id id){size_t i=buffers_position(id);return i==SIZE_MAX?nullptr:&BUF->list[i];}
extern "C" fgo_buffers *fgo_buffers_create(const fgo_buffers_host *host){auto b=new fgo_buffers{};b->host=*host;return b;}
extern "C" void fgo_buffers_destroy(fgo_buffers *b){delete b;}
extern "C" void fgo_buffers_counts_get(const fgo_buffers *b,fgo_buffers_counts *out){*out=b->counts;out->entries=(uint32_t)b->list.size();}
extern "C" uint32_t fgo_buffers_call(fgo_buffers *b,void *cpu,uint32_t command,uint32_t slot,fgo_buffers_stop *stop){
    BUF=b;BUF_stop=stop;cpu_t *s=(cpu_t*)cpu;const auto &host=b->host;
    if(command==FGO_BUFFERS_BIND){
        u32 target=R32(RCX),id=R32(RDX);
        /* An empty binding of any target only clears that binding point. */
        if(!id){if(b->target==target)b->binding=0;return FGO_BUFFERS_TOO;}
        if(target!=0x8892&&target!=0x8893&&target!=0x8a11&&target!=0x90d2)return buffers_stop("RR04.buffer-bind-target","unproved buffer binding target",target);
        if(!buffers_find(id))return buffers_stop("RR04.buffer-bind-object","unknown buffer binding",id);
        if(b->binding&&b->target!=target)return buffers_stop("RR04.buffer-bind-multiple","multiple buffer targets not implemented",target);
        b->target=target;b->binding=id;return FGO_BUFFERS_TOO;
    }
    if(command==FGO_BUFFERS_DELETE){
        if(R32(RCX)!=1||!R64(RDX))return buffers_stop("RR04.buffer-delete-contract","buffer deletion count/pointer unsupported",slot);
        u32 id=M32(R64(RDX));
        if(!id){R64(RSP)+=8;return FGO_BUFFERS_DONE;}
        if(size_t i=buffers_position(id);i!=SIZE_MAX){auto &entry=b->list[i];
            if(!entry.nameOnly){
                if(entry.map){if(host.unmap(id))return buffers_stop("","buffer deletion unmap failed",slot);entry.map=nullptr;}
                if(entry.resident){if(host.resident(id,FGO_RESIDENT_NONE))return buffers_stop("","buffer deletion residency end failed",slot);entry.resident=0;}
                if(host.release(id))return buffers_stop("","buffer deletion release failed",slot);
            }
            buffers_forget(i);R64(RSP)+=8;return FGO_BUFFERS_DONE;
        }
    }
    if(command==FGO_BUFFERS_UNMAP){
        if(auto *found=buffers_find(R32(RCX));found&&found->map){
            if(host.unmap(found->resource))return buffers_stop("","buffer unmap failed",slot);
            found->map=nullptr;R64(RAX)=1;R64(RSP)+=8;return FGO_BUFFERS_DONE;
        }
    }
    if(command==FGO_BUFFERS_MAP_NAMED||command==FGO_BUFFERS_MAP){
        u32 id=R32(RCX);
        if(command==FGO_BUFFERS_MAP){if(id!=b->target)return buffers_stop("","unbound buffer mapping target",slot);id=b->binding;}
        if(auto *found=buffers_find(id)){auto &entry=*found;
            uint64_t offset=R64(RDX),bytes=R64(R8_);void *mapping=nullptr;
            if(R32(R9_)!=0x52||offset>entry.bytes||bytes>entry.bytes-offset||entry.map)return buffers_stop("RR04.buffer-map-contract","buffer mapping flags/span unsupported",slot);
            if(host.map(entry.resource,offset,bytes,&mapping))return buffers_stop("RR04.buffer-map-backend","actual buffer mapping failed",slot);
            entry.map=mapping;entry.mapOffset=offset;entry.mapBytes=bytes;
            if(offset&&b->noted++<4)buffers_log("GUEST BUFFER mapped at a non-zero offset: resource=%u offset=%llu bytes=%llu (flushes are relative to it)",id,(unsigned long long)offset,(unsigned long long)bytes);
            R64(RAX)=(u64)mapping;R64(RSP)+=8;return FGO_BUFFERS_DONE;
        }
    }
    if(command==FGO_BUFFERS_SUBDATA){
        u32 id=R32(RCX);u64 offset=R64(RDX),bytes=R64(R8_),data=R64(R9_);
        if(auto *found=buffers_find(id)){auto &entry=*found;
            if(!bytes){R64(RSP)+=8;return FGO_BUFFERS_DONE;}
            /* The Vulkan renderer's stream takes it as one of its commands: in their order, and without waiting for them. */
            uint32_t result=~0u;
            if(host.in_order&&data&&!entry.map&&offset<=entry.bytes&&bytes<=entry.bytes-offset){const uint64_t args[5]={id,offset,bytes,data,0};result=host.command("glNamedBufferSubData",args);}
            if(result==~0u)result=!data||host.write(id,offset,(const void*)data,bytes);
            if(result)return buffers_stop("RR05.buffer-subdata","buffer sub-data update failed",slot);
            R64(RSP)+=8;return FGO_BUFFERS_BRIDGED;
        }
    }
    if(command==FGO_BUFFERS_FLUSH){
        u32 id=R32(RCX);u64 offset=R64(RDX),bytes=R64(R8_);
        if(auto *found=buffers_find(id);found&&found->map){auto &entry=*found;
            /* glFlushMappedNamedBufferRange: the offset is relative to the start of the mapped range. The Vulkan renderer's
               mapped memory is coherent, so nothing is left to do there; asking it would make this thread wait, hundreds of
               times a frame, until every queued command is executed. What those still read is the image's to respect, as
               always (vk_async.h). */
            if(host.in_order&&offset<=entry.mapBytes&&bytes<=entry.mapBytes-offset){R64(RSP)+=8;return FGO_BUFFERS_DONE;}
            if(bytes&&host.flush(id,entry.mapOffset+offset,bytes))return buffers_stop("RR04.buffer-flush","mapped range announcement failed",slot);
            R64(RSP)+=8;return FGO_BUFFERS_DONE;
        }
    }
    if(command==FGO_BUFFERS_COPY){
        u32 from=R32(RCX),to=R32(RDX);u64 read=R64(R8_),write=R64(R9_),bytes=M64(R64(RSP)+0x28);uint32_t result=~0u;
        if(host.in_order&&bytes&&from!=to){ /* as the update of a buffer, above */
            const auto *x=buffers_find(from),*y=buffers_find(to);
            if(x&&y&&read<=x->bytes&&bytes<=x->bytes-read&&write<=y->bytes&&bytes<=y->bytes-write){const uint64_t args[5]={from,to,read,write,bytes};result=host.command("glCopyNamedBufferSubData",args);}
        }
        if(result==~0u)result=bytes&&host.copy(from,read,to,write,bytes);
        if(result)return buffers_stop("RR05.buffer-copy","buffer to buffer copy failed",slot);
        R64(RSP)+=8;return FGO_BUFFERS_BRIDGED;
    }
    /* Resource address of a buffer (guest pname 0x8f1d): the native device's own
       address for the buffer, never a CPU pointer or the logical ID. */
    if(command==FGO_BUFFERS_PARAMETER){
        u32 id=R32(RCX),pname=R32(RDX);u64 out=R64(R8_);const u64 ret=M64(R64(RSP));
        if(pname!=0x8f1d||!out)return buffers_stop("RR11.buffer-parameter","unproved 64-bit buffer parameter",pname);
        if(!buffers_find(id))return buffers_stop("RR11.resource-address-object","address query for unknown buffer",id);
        uint64_t info[3]={};const uint32_t result=host.address(id,info);
        if(result)return buffers_stop("RR11.resource-address-backend",result==FGO_UNAVAILABLE?"native resource address mechanism unavailable on this device":"native resource address query failed",slot);
        M64(out)=info[0];
        if(!b->counts.address_queries++)b->counts.first_address_query=(u32)buffers_rva(ret);
        buffers_log("GUEST RESOURCE ADDRESS query ret=%llx buffer=%u bytes=%llu generation=%llu: native device address issued (value private)",buffers_rva(ret),id,(unsigned long long)info[1],(unsigned long long)info[2]);
        R64(RSP)+=8;return FGO_BUFFERS_BRIDGED;
    }
    /* Residency: the buffer's range becomes bindable. Guest access codes 0x88b8/9/a. */
    if(command==FGO_BUFFERS_RESIDENT){
        u32 id=R32(RCX),access=R32(RDX);
        u32 portable=access==0x88b8?FGO_RESIDENT_READ:access==0x88b9?FGO_RESIDENT_WRITE:access==0x88ba?FGO_RESIDENT_READ_WRITE:0;
        if(!portable)return buffers_stop("RR11.resident-access","unproved residency access",access);
        auto *found=buffers_find(id);if(!found)return buffers_stop("RR11.resident-object","residency for unknown buffer",id);
        if(host.resident(id,portable))return buffers_stop("RR11.resident-backend","native buffer residency failed",slot);
        if(!found->resident)++b->counts.resident;
        found->resident=portable;R64(RSP)+=8;return FGO_BUFFERS_BRIDGED;
    }
    return FGO_BUFFERS_PASS;
}
extern "C" uint32_t fgo_buffers_make(fgo_buffers *b,void *cpu,fgo_buffers_stop *stop){
    BUF=b;BUF_stop=stop;cpu_t *s=(cpu_t*)cpu;const auto &host=b->host;const unsigned rva=0xc09df0;
    u64 impl=R64(RCX),data=R64(RDX),bytes=R64(R8_);u32 flags=R32(R9_);const u64 ret=M64(R64(RSP));fgo_id resource=0;
    /* Only flag bits 0x10..0x80 select storage properties in the original; the rest is the engine's own. */
    if(!impl||bytes>INT32_MAX){buffers_log("GUEST BUFFER creator contract: impl=%llx data=%llx bytes=%llu flags=%x ret=%llx",(unsigned long long)impl,(unsigned long long)data,(unsigned long long)bytes,flags,buffers_rva(ret));
        return buffers_stop("RR04.buffer-create-contract","buffer creator size/flags unsupported",rva);}
    if(u32 old=M32(impl+0x1c)){
        /* The original deletes the previous object first: same pairing as glDeleteBuffers. */
        const size_t i=buffers_position(old);if(i==SIZE_MAX)return buffers_stop("RR04.buffer-recreate-object","buffer recreation of unknown object",old);
        auto &entry=b->list[i];
        if(!entry.nameOnly){
            if(entry.map){if(host.unmap(old))return buffers_stop("","buffer recreation unmap failed",rva);entry.map=nullptr;}
            if(entry.resident){if(host.resident(old,FGO_RESIDENT_NONE))return buffers_stop("","buffer recreation residency end failed",rva);entry.resident=0;}
            if(host.release(old))return buffers_stop("","buffer recreation release failed",rva);
        }
        buffers_forget(i);M32(impl+0x1c)=0;
    }
    if(!bytes){
        /* Original: object created, no storage call, size field 0. */
        GuestBuffer entry={};entry.resource=BUFFER_NAME_ONLY_BASE+ ++b->name_only;entry.nameOnly=true;buffers_add(entry);
        M32(impl+0x1c)=entry.resource;M32(impl+0x30)=flags;M64(impl+0x38)=0;R64(RSP)+=8;return FGO_BUFFERS_BRIDGED;
    }
    /* The original's storage flags (0xc09df0): 0x10 dynamic storage, 0x20 map write, 0x40 map read, 0x80 persistent. An
       object created without any map bit is never mapped by the image (only sub-data updates, copies and GPU addresses),
       so it gets GPU-local storage where the device has it (any vendor's driver may then keep it in video memory); a
       device without it keeps the CPU-visible persistent storage. device_memory (FGO_GPU_LOCAL_BUFFERS): 0 every buffer
       CPU-visible; 1 only the immutable ones (no flag at all: the image never writes them after creation, the GPU may); 2
       every unmappable one, including dynamic-storage objects updated with sub-data. */
    if(!b->placement_noted){b->placement_noted=true;buffers_log("portable.gfx.buffer_placement GPU-local storage for %s",host.device_memory==0?"no guest buffer":host.device_memory==1?"immutable guest buffers (flags 0)":"every unmappable guest buffer");}
    const bool local=host.device_memory==2?!(flags&0xe0):host.device_memory==1?!(flags&0xf0):false;
    uint32_t status=host.create(bytes,!local,&resource);
    if(status==FGO_UNAVAILABLE&&local)status=host.create(bytes,1,&resource);
    if(status){
        buffers_log("GUEST BUFFER creation refused by the device: status %u, bytes=%llu flags=%x caller ret=%llx pass=%u",status,(unsigned long long)bytes,flags,buffers_rva(ret),host.pass());
        host.refused();return buffers_stop("RR04.buffer-create-backend","actual persistent GPU buffer creation failed",rva);}
    buffers_add({resource,nullptr,bytes,0,false,0,0});
    /* which storage flags the image asks for, how many objects and bytes, with or without initial data */
    const unsigned k=(flags>>4)&0xf;++b->flag_count[k][data?1:0];b->flag_bytes[k][data?1:0]+=bytes;
    if(data)for(u64 n=0;n<bytes;){const u64 count=bytes-n>65536?65536:bytes-n;if(host.write(resource,n,(const void*)(data+n),count))return buffers_stop("","initial GPU buffer upload failed",rva);n+=count;}
    M32(impl+0x1c)=resource;M32(impl+0x30)=flags;M64(impl+0x38)=bytes;
    if(++b->counts.created<=8)buffers_log("GUEST BUFFER actual backend object fromc09df0: bytes=%llu flags=%x resource=%u",(unsigned long long)bytes,flags,resource);
    R64(RSP)+=8;return FGO_BUFFERS_BRIDGED; /* original creator is void; no success scalar. */
}
extern "C" uint32_t fgo_buffers_asked(const fgo_buffers *b,char *text,uint32_t capacity){
    uint32_t o=0;if(capacity)text[0]=0;
    for(unsigned k=0;k<16;++k)for(unsigned d=0;d<2;++d)if(b->flag_count[k][d]&&o+80<capacity)
        o+=(uint32_t)snprintf(text+o,capacity-o," flags %#x%s: %llu (%.1f MiB);",k<<4,d?" +data":"",(unsigned long long)b->flag_count[k][d],b->flag_bytes[k][d]/1048576.0);
    return o;
}
extern "C" uint32_t fgo_buffers_end(fgo_buffers *b){
    const auto &host=b->host;
    for(auto &buffer:b->list){if(buffer.nameOnly)continue;if(buffer.map){if(host.unmap(buffer.resource))return FGO_IO_ERROR;buffer.map=nullptr;}
        if(buffer.resource&&buffer.resident){if(host.resident(buffer.resource,FGO_RESIDENT_NONE))return FGO_IO_ERROR;buffer.resident=0;}
        if(buffer.resource){if(host.release(buffer.resource))return FGO_IO_ERROR;buffer.resource=0;}}
    return FGO_OK;
}
