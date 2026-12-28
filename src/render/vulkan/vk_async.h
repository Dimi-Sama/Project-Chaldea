/* Vulkan renderer: the guest command stream executed on its own thread (FGO_VK_ASYNC_STREAM=1). Included by vk_async.cpp only.
 *
 * The guest's main thread spends most of a battle frame translating its GL stream (state tracking, descriptor sets,
 * uploads, vkCmd* recording) while the game's own work waits behind it. Here a command whose result the guest does not
 * use is copied into a ring together with every byte of guest memory it reads, and a stream thread executes the copies
 * in order through the ordinary executor (gl_call). Everything else stays synchronous.
 *
 * One rule keeps the executor single-threaded in effect: the device is used by one thread at a time. The guest thread
 * enters the device only through the core API, whose ownership check (owner_thread) first waits until the stream thread
 * has executed every queued command and is idle; the stream thread executes only while commands are queued. The ring's
 * release/acquire positions order the two threads' memory, so the executor never sees the device from two threads at
 * once and never sees a stale state.
 *
 * Which commands are deferred is a closed list (async_spec): commands with no result and whose arguments are values,
 * plus the few whose pointer arguments have a known extent (uniform arrays, the multi-draw control arrays, draw-buffer and
 * texture/sampler name lists); those bytes are copied when the command is queued, so the guest may reuse its memory at
 * once, as GL allows. Guest memory a command does not take by pointer (mapped buffers) follows GL's own rule: the guest
 * does not rewrite what queued work may still read before it synchronizes, and every synchronization (fences, queries,
 * reads, presents) is synchronous here and drains the queue first.
 *
 * A failure of a queued command is kept and reported by the next synchronous command, which then fails with it; the
 * failing command's name is logged. */
#ifndef FGO_VK_ASYNC_H
#define FGO_VK_ASYNC_H
#include <atomic>
#include <condition_variable>
#include <thread>
#include "host_cpu.h"
#define FGO_CPU_RELAX() fgo_cpu_relax()

namespace fgovk {

/* How a deferred command's pointer arguments are copied. */
enum AsyncKind : uint8_t {
    AK_SYNC=0,        /* not deferred */
    AK_VALUES,        /* arguments are values only */
    AK_UNIFORMV,      /* glUniformN{f,i,ui}v(location, count, pointer): count * n 4-byte values at i[2]; n = param */
    AK_NAMES_AT1,     /* (n, const uint32_t *names) at i[1], n at i[0] (glDrawBuffers) */
    AK_NAMES_AT2,     /* (first, count, const uint32_t *names or null) at i[2], count at i[1] (glBindTextures, glBindSamplers) */
    AK_MULTIDRAW,     /* glMultiDrawElements[BaseVertex](mode, count[], type, indices[], drawcount[, basevertex[]]); param 1: basevertex[] */
    AK_CLEARV,        /* glClearBufferfv/iv/uiv(buffer, drawbuffer, value): 4 values for GL_COLOR, 1 otherwise */
    AK_BUFFER_BYTES,  /* glNamedBufferSubData(buffer, offset, bytes, data); large ones are not queued */
    AK_BINDLESS_MDI,  /* glMultiDrawElementsIndirectBindlessNV(mode, type, commands, drawcount, stride, vertexBufferCount) */
};
struct AsyncSpec { uint8_t kind=AK_SYNC, param=0; };
/* The closed list. Every entry was checked against its handler (vk_gl_frame.cpp): no result, and no guest memory read
   other than the pointer arguments named by its kind. */
static AsyncSpec async_spec(const char *name){
    static const char *const values[]={
        "glUseProgram","glBindVertexArray","glVertexArrayAttribFormat","glVertexAttribFormat","glVertexArrayAttribBinding","glVertexAttribBinding",
        "glVertexArrayVertexBuffer","glBindVertexBuffer","glEnableVertexArrayAttrib","glDisableVertexArrayAttrib","glVertexAttribPointer",
        "glVertexAttribIPointer","glVertexAttribFormatNV","glEnableVertexArrayEXT","glDisableVertexArrayEXT","glEnableClientState","glDisableClientState",
        "glBufferAddressRangeNV","glBindBufferRange","glBindBufferBase","glBindBuffer",
        "glEnable","glDisable","glEnablei","glDisablei","glViewport","glScissor","glDepthFunc","glDepthMask","glColorMask","glColorMaski",
        "glBlendFuncSeparate","glBlendEquation","glBlendEquationSeparate","glStencilFunc","glStencilFuncSeparate","glStencilOp","glStencilOpSeparate",
        "glStencilMaskSeparate","glCullFace","glFrontFace","glPolygonMode","glLineWidth","glClipControl","glDepthBoundsEXT","glMemoryBarrier","glTextureBarrierNV",
        "glDrawArrays","glDrawArraysInstanced","glDrawElements","glDrawElementsInstanced","glDrawElementsBaseVertex","glDrawElementsInstancedBaseVertex",
        "glDrawRangeElements","glDispatchCompute",
        "glUniform1f","glUniform2f","glUniform3f","glUniform4f","glUniform1i","glUniform2i","glUniform3i","glUniform4i",
        "glUniform1ui","glUniform2ui","glUniform3ui","glUniform4ui",
        "glActiveTexture","glBindSampler","glBindMultiTextureEXT","glBindImageTexture","glBindFramebuffer","glReadBuffer",
        "glClear","glClearColor","glClearDepthf","glClearStencil","glClearBufferfi","glBlitFramebuffer","glCopyImageSubData","glCopyNamedBufferSubData",
        "glBeginQuery","glEndQuery","glQueryCounter","glDeleteSync","glPushDebugGroup","glPopDebugGroup"};
    for(const char *v:values)if(!strcmp(name,v))return {AK_VALUES,0};
    static const struct {const char *name;uint8_t n;} uniforms[]={{"glUniform1fv",1},{"glUniform2fv",2},{"glUniform3fv",3},{"glUniform4fv",4},
        {"glUniform1iv",1},{"glUniform2iv",2},{"glUniform3iv",3},{"glUniform4iv",4},{"glUniform1uiv",1},{"glUniform2uiv",2},{"glUniform3uiv",3},{"glUniform4uiv",4}};
    for(const auto &u:uniforms)if(!strcmp(name,u.name))return {AK_UNIFORMV,u.n};
    if(!strcmp(name,"glDrawBuffers"))return {AK_NAMES_AT1,0};
    if(!strcmp(name,"glBindTextures")||!strcmp(name,"glBindSamplers"))return {AK_NAMES_AT2,0};
    if(!strcmp(name,"glMultiDrawElementsBaseVertex"))return {AK_MULTIDRAW,1};
    if(!strcmp(name,"glMultiDrawElements"))return {AK_MULTIDRAW,0};
    if(!strcmp(name,"glClearBufferfv")||!strcmp(name,"glClearBufferiv")||!strcmp(name,"glClearBufferuiv"))return {AK_CLEARV,0};
    if(!strcmp(name,"glNamedBufferSubData"))return {AK_BUFFER_BYTES,0};
    if(!strcmp(name,"glMultiDrawElementsIndirectBindlessNV"))return {AK_BINDLESS_MDI,0};
    return {};
}

struct AsyncRecord { uint32_t bytes; uint32_t pad; const char *name; fgo_stream_args args; }; /* followed by the payload */
static_assert(sizeof(AsyncRecord)%16==0,"records keep 16-byte alignment");

struct AsyncStream {
    Device *d=nullptr; GLExec *e=nullptr; StreamCall call=nullptr; /* gl_call */
    std::vector<uint8_t> ring; uint64_t mask=0,cap=0; /* cap: a power of two; the vector has room for one record header past it (a wrap pad) */
    alignas(64) std::atomic<uint64_t> head{0};   /* bytes published by the guest thread */
    alignas(64) std::atomic<uint64_t> tail{0};   /* bytes executed by the stream thread */
    alignas(64) std::atomic<int> worker_sleeping{0},drainer_waiting{0},stop{0};
    std::mutex m; std::condition_variable work,idle;
    std::thread thread; std::atomic<uint32_t> worker_tid{0}; int spin_limit=2000;
    /* first failure of a queued command (stream thread writes, guest thread reads after a drain) */
    fgo_status failure=FGO_OK; const char *failed_name=nullptr; bool failure_reported=false; std::atomic<bool> failed{false};
    /* guest thread only: decision per command, cached by the slot table's name pointer (direct mapped, refilled on a miss) */
    struct SpecSlot { const char *name; AsyncSpec spec; } spec_cache[512]={};
    /* telemetry (guest thread) */
    uint64_t deferred=0,payload_bytes=0,drains=0,drain_waits=0,full_waits=0; uint64_t drain_ticks=0;
    uint64_t declined_by_kind=0;

    bool start(Device *dev,GLExec *exec,StreamCall execute,size_t bytes){
        /* FGO_VK_STREAM_SPIN: idle polls before the stream thread sleeps (default 2000, about 40 us; 0 sleeps at once) */
        if(const char *sp=getenv("FGO_VK_STREAM_SPIN"))spin_limit=(int)strtol(sp,nullptr,10);
        d=dev;e=exec;call=execute;cap=bytes;mask=bytes-1;ring.assign(bytes+sizeof(AsyncRecord)+64,0);
        thread=std::thread([this]{run();});
        while(!worker_tid.load(std::memory_order_acquire))std::this_thread::yield();
        return true;
    }
    void run(){
        fgo_host_name_thread("fgo-vk-stream");
        worker_tid.store(fgo_host_thread_id(),std::memory_order_release);
        for(;;){
            uint64_t t=tail.load(std::memory_order_relaxed),h=head.load(std::memory_order_acquire);
            if(t==h){
                /* the guest thread usually sends the next command within microseconds: spin briefly before sleeping */
                for(int spin=0;spin<spin_limit&&t==h;++spin){FGO_CPU_RELAX();h=head.load(std::memory_order_acquire);}
                if(t==h){
                    if(drainer_waiting.load(std::memory_order_seq_cst)){std::lock_guard<std::mutex> l(m);idle.notify_all();}
                    std::unique_lock<std::mutex> l(m);worker_sleeping.store(1,std::memory_order_seq_cst);
                    while(head.load(std::memory_order_seq_cst)==t&&!stop.load(std::memory_order_seq_cst))work.wait_for(l,std::chrono::milliseconds(1));
                    worker_sleeping.store(0,std::memory_order_relaxed);
                    if(head.load(std::memory_order_acquire)==t&&stop.load())return;
                    continue;
                }
            }
            while(t!=h){
                AsyncRecord *r=(AsyncRecord*)(ring.data()+(t&mask));
                if(r->name){
                    uint64_t result=0;fgo_status s=failure?FGO_OK:call(e,r->name,&r->args,&result);
                    if(s&&!failure){failure=s;failed_name=r->name;failed.store(true,std::memory_order_release);}
                }
                t+=r->bytes;
                tail.store(t,std::memory_order_release);
            }
            if(drainer_waiting.load(std::memory_order_seq_cst)&&tail.load(std::memory_order_relaxed)==head.load(std::memory_order_acquire)){
                std::lock_guard<std::mutex> l(m);idle.notify_all();}
        }
    }
    bool busy()const{return tail.load(std::memory_order_acquire)!=head.load(std::memory_order_acquire);}
    /* guest thread: wait until every queued command was executed */
    void drain(){
        ++drains;if(!busy())return;
        const uint64_t t0=fgo_host_ticks();++drain_waits;
        if(worker_sleeping.load(std::memory_order_seq_cst))wake();
        for(int spin=0;spin<20000&&busy();++spin)FGO_CPU_RELAX();
        if(busy()){
            std::unique_lock<std::mutex> l(m);drainer_waiting.store(1,std::memory_order_seq_cst);
            while(busy())idle.wait_for(l,std::chrono::milliseconds(2));
            drainer_waiting.store(0,std::memory_order_relaxed);
        }
        drain_ticks+=fgo_host_ticks()-t0;
    }
    /* guest thread: room for `bytes` contiguous bytes; returns the write position (a wrap pad record is written first) */
    uint8_t *reserve(uint64_t bytes,uint64_t *at){
        for(;;){
            uint64_t h=head.load(std::memory_order_relaxed);const uint64_t off=h&mask,room_to_end=cap-off;
            const uint64_t need=bytes<=room_to_end?bytes:room_to_end+bytes;
            if(cap-(h-tail.load(std::memory_order_acquire))>=need){
                if(bytes>room_to_end){AsyncRecord *pad=(AsyncRecord*)(ring.data()+off);pad->bytes=(uint32_t)room_to_end;pad->name=nullptr;
                    head.store(h+room_to_end,std::memory_order_release);h+=room_to_end;wake();}
                *at=h;return ring.data()+(h&mask);
            }
            ++full_waits;wake();
            while(cap-(head.load(std::memory_order_relaxed)-tail.load(std::memory_order_acquire))<need)FGO_CPU_RELAX();
        }
    }
    /* A release store; the sleeping flag is read without a full fence. A wake missed in the instant the stream thread goes to
       sleep is caught by the next publish, by any drain (which wakes it), or by the stream thread's own 1 ms timed wait. */
    void publish(uint64_t at,uint64_t bytes){head.store(at+bytes,std::memory_order_release);if(worker_sleeping.load(std::memory_order_relaxed))wake();}
    void wake(){std::lock_guard<std::mutex> l(m);work.notify_one();}
    void shutdown(){
        if(!thread.joinable())return;
        drain();stop.store(1,std::memory_order_seq_cst);wake();thread.join();
    }
};

/* Copy guest bytes into the record; returns the copy's address (null source stays null). */
static inline uint64_t async_copy(uint8_t *&p,uint64_t source,uint64_t bytes){
    if(!source||!bytes)return source;
    uint8_t *at=p;memcpy(at,(const void*)(uintptr_t)source,(size_t)bytes);p+=(bytes+15)&~(uint64_t)15;return (uint64_t)(uintptr_t)at;
}

/* guest thread: queue the command if its kind allows. 0 = not deferred. */
static int async_defer(AsyncStream &q,const char *name,const fgo_stream_args *a){
    if(fgo_host_thread_id()!=q.d->owner)return 0;
    if(q.failed.load(std::memory_order_relaxed))return 0; /* the synchronous path (after its drain) reports it */
    auto &slot=q.spec_cache[(((uintptr_t)name>>3)^((uintptr_t)name>>12))&511];
    if(slot.name!=name){slot.name=name;slot.spec=async_spec(name);}
    const AsyncSpec sp=slot.spec;
    uint64_t payload=0;
    switch(sp.kind){
    case AK_SYNC:return 0;
    case AK_VALUES:break;
    case AK_UNIFORMV:{const int64_t n=(int32_t)(uint32_t)a->i[1];if(n<0||n>4096)return 0;payload=(uint64_t)n*sp.param*4;break;}
    case AK_NAMES_AT1:{const int64_t n=(int32_t)(uint32_t)a->i[0];if(n<0||n>64)return 0;payload=(uint64_t)n*4;break;}
    case AK_NAMES_AT2:{const int64_t n=(int32_t)(uint32_t)a->i[1];if(n<0||n>256)return 0;payload=a->i[2]?(uint64_t)n*4:0;break;}
    case AK_MULTIDRAW:{const int64_t n=(int32_t)(uint32_t)a->i[4];if(n<0||n>65536)return 0;
        payload=((uint64_t)n*4+15&~15ull)+((uint64_t)n*8+15&~15ull)+(sp.param&&a->i[5]?((uint64_t)n*4+15&~15ull):0);break;}
    case AK_BUFFER_BYTES:if(!a->i[3]||a->i[2]>65536)return 0;payload=a->i[2];break;
    case AK_CLEARV:payload=(uint32_t)a->i[0]==0x1800u?16:4;break;
    case AK_BINDLESS_MDI:{const int64_t n=(int32_t)(uint32_t)a->i[3],vb=(int32_t)(uint32_t)a->i[5];int64_t stride=(int32_t)(uint32_t)a->i[4];
        if(n<0||n>65536||vb<0||vb>16)return 0;if(!stride)stride=24+24*(1+vb);if(stride<0||stride>4096)return 0;payload=(uint64_t)(n*stride);break;}
    default:return 0;
    }
    const uint64_t bytes=sizeof(AsyncRecord)+((payload+15)&~15ull)+16;
    if(bytes>q.cap/4)return 0;
    uint64_t at;uint8_t *w=q.reserve(bytes,&at);
    AsyncRecord *r=(AsyncRecord*)w;r->bytes=(uint32_t)bytes;r->name=name;r->args=*a;
    uint8_t *p=w+sizeof(AsyncRecord);
    switch(sp.kind){
    case AK_UNIFORMV:r->args.i[2]=async_copy(p,a->i[2],payload);break;
    case AK_NAMES_AT1:r->args.i[1]=async_copy(p,a->i[1],payload);break;
    case AK_NAMES_AT2:r->args.i[2]=async_copy(p,a->i[2],payload);break;
    case AK_MULTIDRAW:{const uint64_t n=(uint32_t)a->i[4];
        r->args.i[1]=async_copy(p,a->i[1],n*4);r->args.i[3]=async_copy(p,a->i[3],n*8);if(sp.param)r->args.i[5]=async_copy(p,a->i[5],n*4);break;}
    case AK_BUFFER_BYTES:r->args.i[3]=async_copy(p,a->i[3],payload);break;
    case AK_CLEARV:r->args.i[2]=async_copy(p,a->i[2],payload);break;
    case AK_BINDLESS_MDI:r->args.i[2]=async_copy(p,a->i[2],payload);break;
    default:break;
    }
    ++q.deferred;q.payload_bytes+=payload;
    q.publish(at,bytes);return 1;
}

}
#endif
