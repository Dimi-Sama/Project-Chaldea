/* Backend-3 lifetime regression, entirely owned inputs. No game image/assets.
 *
 * --allocator runs the actual suballocator against allocation callbacks that
 * record Vulkan allocation flags. --uniform runs an owned compute shader on
 * the actual backend. A host-signalled timeline gate prevents the GPU from
 * reading its cached uniform until after the CPU attempts ring reuse, making
 * the lifetime oracle independent of GPU speed. The white-box ring cursor
 * changes only shorten the allocator's traversal; backing buffers stay intact.
 * --uniform-retire exercises unchanged-uniform migration across repeated safe
 * ring rollovers with actual compute readback and bounded logical chunk sizes.
 */
#include "vk_gl.h"
#include <algorithm>
#include <array>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <thread>
#include <chrono>

using namespace fgovk;

static void require(bool condition,const char *message) {
    if(!condition)throw std::runtime_error(message);
}
static void diagnostic(void *,uint32_t severity,const char *message) {
    fprintf(stderr,"vk3 lifetime [%u] %s\n",severity,message);
}
static void process_metadata() {
#ifdef _WIN32
    HANDLE token=nullptr;TOKEN_ELEVATION elevation{};DWORD bytes=0;const char *integrity="unknown";
    if(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)){
        GetTokenInformation(token,TokenElevation,&elevation,sizeof elevation,&bytes);
        unsigned char storage[128];
        if(GetTokenInformation(token,TokenIntegrityLevel,storage,sizeof storage,&bytes)){
            PSID sid=((TOKEN_MANDATORY_LABEL*)storage)->Label.Sid;
            DWORD level=*GetSidSubAuthority(sid,*GetSidSubAuthorityCount(sid)-1);
            integrity=level>=0x4000?"system":level>=0x3000?"high":level>=0x2000?"medium":"low";
        }
        CloseHandle(token);
    }
    fprintf(stderr,"owned process: pid=%lu elevated=%u integrity=%s\n",GetCurrentProcessId(),elevation.TokenIsElevated?1u:0u,integrity);
#endif
}

struct MockMemory {
    struct Block { VkMemoryAllocateFlags flags=0;std::array<uint8_t,512> bytes{}; };
    std::map<VkDeviceMemory,Block> blocks;
    uintptr_t next=1;
    unsigned allocated=0,freed=0;
};
static MockMemory *mock_memory;
static VKAPI_ATTR VkResult VKAPI_CALL allocate_memory(VkDevice,const VkMemoryAllocateInfo *info,
                                                     const VkAllocationCallbacks *,VkDeviceMemory *out) {
    VkMemoryAllocateFlags flags=0;
    for(auto *p=(const VkBaseInStructure*)info->pNext;p;p=p->pNext)
        if(p->sType==VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO)
            flags=((const VkMemoryAllocateFlagsInfo*)p)->flags;
    *out=(VkDeviceMemory)mock_memory->next++;
    mock_memory->blocks[*out].flags=flags;++mock_memory->allocated;return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL map_memory(VkDevice,VkDeviceMemory memory,VkDeviceSize,
                                                VkDeviceSize,VkMemoryMapFlags,void **out) {
    *out=mock_memory->blocks.at(memory).bytes.data();return VK_SUCCESS;
}
static VKAPI_ATTR void VKAPI_CALL unmap_memory(VkDevice,VkDeviceMemory) {}
static VKAPI_ATTR void VKAPI_CALL free_memory(VkDevice,VkDeviceMemory memory,const VkAllocationCallbacks *) {
    mock_memory->blocks.erase(memory);++mock_memory->freed;
}
static int allocator_contract() {
    MockMemory memory;mock_memory=&memory;
    Device d;
    d.memory.memoryTypeCount=1;
    d.memory.memoryTypes[0].propertyFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    d.fn.AllocateMemory=allocate_memory;d.fn.MapMemory=map_memory;
    d.fn.UnmapMemory=unmap_memory;d.fn.FreeMemory=free_memory;
    Allocation plain,addressed,reused;
    bool allocated=false,capable=false,reused_capable=false;
    const VkMemoryRequirements requirements{64,16,1};
    allocated=vk_allocate(&d,POOL_BUFFER,requirements,0,&plain,false)&&
              vk_allocate(&d,POOL_BUFFER,requirements,0,&addressed,true)&&
              vk_allocate(&d,POOL_BUFFER,requirements,0,&reused,true);
    if(allocated){
        capable=(memory.blocks.at(addressed.memory).flags&VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT)!=0;
        reused_capable=(memory.blocks.at(reused.memory).flags&VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT)!=0&&
                       addressed.memory==reused.memory;
        fprintf(stderr,"allocator actual flags: plain=0x%x addressed=0x%x; capable reuse=%u; allocations=%u\n",
                memory.blocks.at(plain.memory).flags,memory.blocks.at(addressed.memory).flags,
                reused_capable?1u:0u,memory.allocated);
    }
    vk_free(&d,reused);vk_free(&d,addressed);vk_free(&d,plain);
    vk_memory_release(&d);mock_memory=nullptr;
    require(allocated,"actual vk_allocate refused owned small allocations");
    require(memory.allocated==memory.freed&&memory.blocks.empty(),"allocator fixture leaked mock memory");
    require(capable,"address-capable buffer allocation reused memory without DEVICE_ADDRESS_BIT (VUID 03339)");
    require(reused_capable,"address-capable memory stopped reusing a compatible free range");
    puts("backend-3 allocator device-address contract passed");return 0;
}

static uint64_t call(fgo_stream *stream,const char *name,std::initializer_list<uint64_t> integers={}) {
    fgo_stream_args args{};size_t index=0;
    for(uint64_t value:integers){require(index<16,"fixture command argument overflow");args.i[index++]=value;}
    uint64_t result=0;
    require(fgo_stream_call(stream,name,&args,&result)==FGO_OK,name);return result;
}
static uint64_t pointer(const void *p){return (uint64_t)(uintptr_t)p;}

struct GPUFixture {
    fgo_device *device=nullptr;fgo_stream *stream=nullptr;Device *d=nullptr;
    VkSemaphore gate=VK_NULL_HANDLE;PFN_vkSignalSemaphore signal=nullptr;
    bool gate_queued=false,gate_released=false;
    bool release_gate() {
        if(!gate_queued||gate_released)return true;
        VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};info.semaphore=gate;info.value=1;
        VkResult result=signal(d->device,&info);gate_released=result==VK_SUCCESS;
        if(result!=VK_SUCCESS)fprintf(stderr,"owned gate signal failed: %d\n",(int)result);
        return gate_released;
    }
    ~GPUFixture(){
        /* In particular, release the gate during assertion unwinding before
           gl_close/device destruction can wait for any queued GPU work. */
        if(!release_gate())return;
        if(d){vk_recorder_flush(d);d->fn.DeviceWaitIdle(d->device);
            if(gate)d->fn.DestroySemaphore(d->device,gate,nullptr);}
        if(stream)fgo_stream_close(stream);
        if(device)fgo_device_destroy(device);
    }
    void queue_gate() {
        signal=(PFN_vkSignalSemaphore)d->fn.GetDeviceProcAddr(d->device,"vkSignalSemaphore");
        require(signal!=nullptr,"vkSignalSemaphore missing for owned timeline gate");
        VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        type.semaphoreType=VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo create{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};create.pNext=&type;
        require(d->fn.CreateSemaphore(d->device,&create,nullptr,&gate)==VK_SUCCESS,"create owned timeline gate");
        vk_recorder_flush(d);
        VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
        wait.semaphore=gate;wait.value=1;wait.stageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};submit.waitSemaphoreInfoCount=1;submit.pWaitSemaphoreInfos=&wait;
        require(d->fn.QueueSubmit2(d->queue,1,&submit,VK_NULL_HANDLE)==VK_SUCCESS,"queue owned timeline gate");
        gate_queued=true;
    }
};
static void wait_serial(Device *d,uint64_t serial) {
    bool timeout=false;
    require(vk_wait(d,serial,UINT64_C(5000000000),&timeout)==FGO_OK&&!timeout,"owned submission did not complete in 5 seconds");
}
static uint32_t shader(GPUFixture &fixture,uint32_t stage,const char *source) {
    uint32_t id=(uint32_t)call(fixture.stream,"glCreateShader",{stage});
    call(fixture.stream,"glShaderSource",{id,1,pointer(&source),0});
    call(fixture.stream,"glCompileShader",{id});
    const Shader *shader=shader_get(fixture.d->stream,id);
    if(!shader->compiled)fprintf(stderr,"owned shader compile: %.*s\n",(int)shader->log.size(),shader->log.data);
    require(shader->compiled,"owned GLSL shader did not compile");return id;
}
static void host_read_barrier(Device *d) {
    vk_barrier(d,VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_WRITE_BIT,
               VK_PIPELINE_STAGE_2_HOST_BIT,VK_ACCESS_2_HOST_READ_BIT);
}
static int uniform_gpu() {
    GPUFixture fixture;
    fgo_device_desc description{32,32,4096,4096,nullptr,nullptr,{diagnostic,nullptr}};
    fgo_status created=fgo_device_create(3,&description,&fixture.device);
    if(created==FGO_UNAVAILABLE){fprintf(stderr,"FGO_TEST_HARDWARE_UNAVAILABLE: backend-3 device\n");return 3;}
    require(created==FGO_OK&&fixture.device,"create actual owned backend-3 device");
    fixture.d=(Device*)fgo_device_backend(fixture.device);Device *d=fixture.d;
    require(fgo_device_stream_open(fixture.device,"guest-gl45",nullptr,&fixture.stream)==FGO_OK,"open backend-3 stream");
    const char *source="#version 450\nlayout(local_size_x=1) in;\n"
        "layout(location=0) uniform uint marker;\n"
        "layout(std430,binding=0) buffer Result { uint value; };\n"
        "void main(){ value=marker; }\n";
    uint32_t stage=shader(fixture,GL_COMPUTE_SHADER,source);
    uint32_t program=(uint32_t)call(fixture.stream,"glCreateProgram");
    call(fixture.stream,"glAttachShader",{program,stage});call(fixture.stream,"glLinkProgram",{program});
    Program *p=program_get(d->stream,program);
    if(!p->linked)fprintf(stderr,"owned shader link: %.*s\n",(int)p->log.size(),p->log.data);
    require(p->linked&&p->default_stages.size()==1&&p->default_stages[0]==ST_COMPUTE,"owned default uniform reflection");
    call(fixture.stream,"glUseProgram",{program});
    constexpr uint32_t expected=0x12345678,overwritten=0xefefefef;
    call(fixture.stream,"glUniform1ui",{0,expected});
    fgo_id output=0;fgo_buffer_desc buffer{16,FGO_BUFFER_USAGE_STORAGE|FGO_BUFFER_USAGE_ADDRESSABLE,1};
    require(fgo_buffer_create(fixture.device,&buffer,&output)==FGO_OK,"create owned compute output");
    call(fixture.stream,"glBindBufferRange",{GL_SHADER_STORAGE_BUFFER,0,output,0,16});
    call(fixture.stream,"glDispatchCompute",{1,1,1});host_read_barrier(d);
    require(vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE)==FGO_OK,"submit first owned dispatch");
    wait_serial(d,d->serial);
    uint32_t observed=0;
    require(fgo_buffer_read(fixture.device,output,0,&observed,sizeof observed)==FGO_OK&&observed==expected,"first independent compute readback");
    uint32_t cached_index=p->draws->default_chunk[ST_COMPUTE];
    const VkBuffer cached_buffer=p->draws->default_buffer[ST_COMPUTE];
    const uint64_t cached_offset=p->draws->default_offset[ST_COMPUTE],old_serial=d->ring[cached_index].serial;
    require(cached_offset==0&&cached_index==0&&d->ring.size()>=4,"owned fixture expected initial ring region");
    const uint64_t uploads=d->stream->uniform_uploads;
    fixture.queue_gate();
    /* Keep current chunk different from the cached block, so submit cannot
       incidentally pin it through the current-allocation bookkeeping. */
    d->ring_current=(cached_index+(uint32_t)d->ring.size()-1)%(uint32_t)d->ring.size();
    call(fixture.stream,"glDispatchCompute",{1,1,1});host_read_barrier(d);
    const uint64_t reading_serial=vk_recording_serial(d);
    const bool pinned=d->ring[cached_index].serial>=reading_serial;
    require(d->stream->uniform_uploads==uploads,"unchanged default uniform was uploaded instead of reused");
    require(vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE)==FGO_OK,"submit gated owned dispatch");
    vk_recorder_flush(d);
    d->ring[d->ring_current].used=d->ring[d->ring_current].size;
    VkBuffer replacement=VK_NULL_HANDLE;uint64_t replacement_offset=0;void *mapped=nullptr;
    require(vk_ring_alloc(d,p->block_size[ST_COMPUTE],256,&replacement,&replacement_offset,&mapped),"force actual ring rollover");
    const bool reused_live=replacement==cached_buffer&&replacement_offset==cached_offset;
    memset(mapped,0xef,p->block_size[ST_COMPUTE]);
    require(fixture.release_gate(),"release owned timeline gate");
    wait_serial(d,reading_serial);
    require(fgo_buffer_read(fixture.device,output,0,&observed,sizeof observed)==FGO_OK,"gated independent compute readback");
    fprintf(stderr,"uniform reuse: old serial=%llu reading serial=%llu pinned=%u overwritten-live-region=%u output=0x%08x expected=0x%08x sentinel=0x%08x\n",
            (unsigned long long)old_serial,(unsigned long long)reading_serial,pinned?1u:0u,reused_live?1u:0u,observed,expected,overwritten);
    require(pinned,"cached default uniform did not pin its ring chunk to the reading submission");
    require(!reused_live,"ring allocator overwrote a cached uniform while its GPU read was pending");
    require(observed==expected,"actual GPU observed overwritten cached uniform data");
    require(fgo_resource_release(fixture.device,output)==FGO_OK,"release owned compute output");
    puts("backend-3 cached uniform GPU lifetime passed");return 0;
}
static int uniform_retire_gpu() {
    GPUFixture fixture;
    fgo_device_desc description{32,32,4096,4096,nullptr,nullptr,{diagnostic,nullptr}};
    const fgo_status created=fgo_device_create(3,&description,&fixture.device);
    if(created==FGO_UNAVAILABLE){fprintf(stderr,"FGO_TEST_HARDWARE_UNAVAILABLE: backend-3 retirement\n");return 3;}
    require(created==FGO_OK&&fixture.device,"create owned retirement device");
    fixture.d=(Device*)fgo_device_backend(fixture.device);Device *d=fixture.d;
    require(fgo_device_stream_open(fixture.device,"guest-gl45",nullptr,&fixture.stream)==FGO_OK,"open retirement stream");
    const char *source="#version 450\nlayout(local_size_x=1) in;\n"
        "layout(location=0) uniform uint marker;\n"
        "layout(std430,binding=0) buffer Result { uint value; };\n"
        "void main(){ value=marker; }\n";
    const uint32_t stage=shader(fixture,GL_COMPUTE_SHADER,source);
    const uint32_t program=(uint32_t)call(fixture.stream,"glCreateProgram");
    call(fixture.stream,"glAttachShader",{program,stage});call(fixture.stream,"glLinkProgram",{program});
    Program *p=program_get(d->stream,program);
    if(!p->linked)fprintf(stderr,"owned retirement shader link: %.*s\n",(int)p->log.size(),p->log.data);
    require(p->linked&&p->default_stages.size()==1&&p->default_stages[0]==ST_COMPUTE,"retirement uniform reflection");
    call(fixture.stream,"glUseProgram",{program});
    constexpr uint32_t expected=0x12345678;
    call(fixture.stream,"glUniform1ui",{0,expected});
    const uint64_t align=std::max<uint64_t>(256,d->props.limits.minUniformBufferOffsetAlignment);
    const uint64_t logical_size=std::max<uint64_t>(4096,align*4);
    require(p->block_size[ST_COMPUTE]&&p->block_size[ST_COMPUTE]<=logical_size/4,"owned block exceeds logical chunk");
    const size_t initial_chunks=d->ring.size();
    require(initial_chunks==4,"retirement fixture expected four initial chunks");
    for(auto &c:d->ring){require(c.used==0&&c.size>=logical_size,"retirement fixture expected unused backing chunks");c.size=logical_size;}
    const uint64_t stride=std::max<uint64_t>(256,d->props.limits.minStorageBufferOffsetAlignment);
    std::vector<uint8_t> initial((size_t)stride+16,0xcd),wanted=initial,observed(initial.size());
    memcpy(wanted.data(),&expected,sizeof expected);memcpy(wanted.data()+stride,&expected,sizeof expected);
    fgo_id output=0;const fgo_buffer_desc buffer{initial.size(),FGO_BUFFER_USAGE_STORAGE,1};
    require(fgo_buffer_create(fixture.device,&buffer,&output)==FGO_OK,"create retirement output with canaries");
    require(fgo_buffer_write(fixture.device,output,0,initial.data(),initial.size())==FGO_OK,"initialize retirement output canaries");
    constexpr unsigned rounds=128;
    uint64_t migrated=0;
    for(unsigned round=0;round<rounds;++round){
        /* Each recording must actually write both results. Previous round's
           values cannot satisfy a missing dispatch or lost binding. */
        require(fgo_buffer_write(fixture.device,output,0,initial.data(),initial.size())==FGO_OK,
                "reset retirement output canaries before this recording");
        vk_barrier(d,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_WRITE_BIT);
        VkBuffer replacement=VK_NULL_HANDLE;uint64_t replacement_offset=0;void *scratch=nullptr;
        VkBuffer previous=VK_NULL_HANDLE;
        if(round){
            previous=p->draws->default_buffer[ST_COMPUTE];
            require(d->completed>=d->serial,"retirement pressure began before prior submission completed");
            /* Logical capacity changes shorten rollover only. The allocator
               still owns retirement, safe recycle, cycle and serial changes. */
            d->ring[d->ring_current].used=d->ring[d->ring_current].size;
            require(vk_ring_alloc(d,16,align,&replacement,&replacement_offset,&scratch),"force completed ring rollover");
            memset(scratch,0xa5,16);
            require(replacement!=previous,"retirement rollover recycled the current cached chunk immediately");
        }
        const uint64_t uploads=d->stream->uniform_uploads;
        call(fixture.stream,"glBindBufferRange",{GL_SHADER_STORAGE_BUFFER,0,output,0,16});
        call(fixture.stream,"glDispatchCompute",{1,1,1});
        require(d->stream->uniform_uploads==uploads+1,"unchanged uniform was not migrated once from its retired chunk");
        if(round){require(p->draws->default_buffer[ST_COMPUTE]==replacement,"retired uniform did not migrate to the active chunk");++migrated;}
        const uint64_t after_migration=d->stream->uniform_uploads;
        /* Disjoint output ranges let both dispatches read one cached uniform
           without a compute write-after-write hazard. */
        call(fixture.stream,"glBindBufferRange",{GL_SHADER_STORAGE_BUFFER,0,output,stride,16});
        call(fixture.stream,"glDispatchCompute",{1,1,1});
        require(d->stream->uniform_uploads==after_migration,"active unchanged uniform was reuploaded on a cache hit");
        const uint32_t index=p->draws->default_chunk[ST_COMPUTE];
        require(index<d->ring.size()&&d->ring[index].serial>=vk_recording_serial(d),"migrated cache hit lost its GPU read pin");
        host_read_barrier(d);
        require(vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE)==FGO_OK,"submit retirement compute reads");
        wait_serial(d,d->serial);
        require(fgo_buffer_read(fixture.device,output,0,observed.data(),observed.size())==FGO_OK,"retirement canary readback");
        require(observed==wanted,"retirement compute result or output canary changed");
        require(d->ring.size()==initial_chunks,"completed retirement workload grew the upload ring");
    }
    fprintf(stderr,"owned uniform retirement: submissions=%u migrations=%llu chunks=%zu uploads=%llu bytes=%llu\n",rounds,
            (unsigned long long)migrated,d->ring.size(),(unsigned long long)d->stream->uniform_uploads,
            (unsigned long long)d->stream->uniform_bytes);
    require(migrated==rounds-1,"retirement migration coverage incomplete");
    require(!d->validation_errors,"retirement workload reported Vulkan validation errors");
    require(fgo_resource_release(fixture.device,output)==FGO_OK,"release retirement output");
    require(fgo_stream_close(fixture.stream)==FGO_OK,"close retirement stream");fixture.stream=nullptr;
    fgo_device_destroy(fixture.device);fixture.device=nullptr;fixture.d=nullptr;
    puts("backend-3 owned uniform retirement and native destruction passed");return 0;
}
static PFN_vkCreateFence actual_create_fence;
static unsigned fence_create_attempts;
static VKAPI_ATTR VkResult VKAPI_CALL fail_second_fence(VkDevice device,const VkFenceCreateInfo *info,
                                                       const VkAllocationCallbacks *allocator,VkFence *out) {
    if(++fence_create_attempts==2){*out=VK_NULL_HANDLE;return VK_ERROR_OUT_OF_HOST_MEMORY;}
    return actual_create_fence(device,info,allocator,out);
}
static int present_gpu(bool inject_creation_failure=false) {
    GPUFixture fixture;
    fgo_device_desc description{320,180,4096,4096,nullptr,nullptr,{diagnostic,nullptr}};
    fgo_status created=fgo_device_create(3,&description,&fixture.device);
    if(created==FGO_UNAVAILABLE){fprintf(stderr,"FGO_TEST_HARDWARE_UNAVAILABLE: backend-3 presentation\n");return 3;}
    require(created==FGO_OK&&fixture.device,"create owned presentation device");
    fixture.d=(Device*)fgo_device_backend(fixture.device);Device *d=fixture.d;
    require(fgo_device_stream_open(fixture.device,"guest-gl45",nullptr,&fixture.stream)==FGO_OK,"open owned presentation stream");
    require(fgo_surface_activate(fixture.device)==FGO_OK,"activate owned presentation surface");
    if(inject_creation_failure&&!d->has_present_fences){fprintf(stderr,"FGO_TEST_HARDWARE_UNAVAILABLE: present fence feature\n");return 3;}
    bool creation_failed=false;
    for(unsigned frame=0;frame<24;++frame){
        fgo_surface_info surface{};
        require(fgo_device_surface_pump(fixture.device,&surface)==FGO_OK&&!surface.close_requested,"pump owned presentation surface");
        if(frame==12)d->swap_dirty=true; /* Exercise retirement with queued presents. */
        call(fixture.stream,"glClear",{GL_COLOR_BUFFER_BIT});
        if(inject_creation_failure&&frame==12){
            actual_create_fence=d->fn.CreateFence;fence_create_attempts=0;d->fn.CreateFence=fail_second_fence;
            fgo_status status=fgo_stream_present(fixture.stream);d->fn.CreateFence=actual_create_fence;
            require(status==FGO_UNAVAILABLE&&fence_create_attempts==2,"owned second-fence allocation failure was not propagated");
            require(d->swap.count>1&&d->swap.pictures[0].shown&&!d->swap.pictures[1].shown,"owned partial fence creation state");
            require(d->present_fence_submissions==d->present_fence_completions,"retired presents were not completed before partial creation");
            creation_failed=true;break;
        }
        require(fgo_stream_present(fixture.stream)==FGO_OK,"present owned frame");
    }
    const unsigned expected_frames=inject_creation_failure?12u:24u;
    require(d->present_count==expected_frames,"owned presents did not reach the actual swapchain");
    require(inject_creation_failure?creation_failed:d->swap_recreations>=2,"owned pending-present swapchain retirement was not exercised");
    if(d->has_present_fences){
        require(d->present_fence_submissions==expected_frames,"owned presentations missing explicit completion fences");
        require(d->present_fence_completions>0,"owned per-image present fences were never reused/waited");
    }
    fprintf(stderr,"owned presentation: frames=%llu presentFences=%u submitted=%llu completedBeforeClose=%llu waitErrors=%llu\n",
            (unsigned long long)d->present_count,d->has_present_fences?1u:0u,
            (unsigned long long)d->present_fence_submissions,(unsigned long long)d->present_fence_completions,
            (unsigned long long)d->present_fence_errors);
    /* Destruction itself is part of this fixture: an access violation remains
       a failed process, and no shutdown exception is consumed by the test. */
    require(fgo_stream_close(fixture.stream)==FGO_OK,"close owned presentation stream");fixture.stream=nullptr;
    fgo_device_destroy(fixture.device);fixture.device=nullptr;fixture.d=nullptr;
    puts("backend-3 owned presentation and native destruction passed");return 0;
}
static int present_draw_gpu(bool full_hd=false) {
    GPUFixture fixture;
    /* The full-HD control also exercises the native window's borderless
       monitor-sized presentation path, unlike the small framed fixture. */
    fgo_device_desc description{full_hd?1920u:640u,full_hd?1080u:360u,4096,4096,nullptr,nullptr,{diagnostic,nullptr}};
    fgo_status created=fgo_device_create(3,&description,&fixture.device);
    if(created==FGO_UNAVAILABLE){fprintf(stderr,"FGO_TEST_HARDWARE_UNAVAILABLE: backend-3 graphics presentation\n");return 3;}
    require(created==FGO_OK&&fixture.device,"create owned graphics presentation device");
    fixture.d=(Device*)fgo_device_backend(fixture.device);Device *d=fixture.d;
    require(fgo_device_stream_open(fixture.device,"guest-gl45",nullptr,&fixture.stream)==FGO_OK,"open owned graphics stream");
    const char *vertex="#version 450\nvoid main(){\n"
        "vec2 positions[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));\n"
        "gl_Position=vec4(positions[gl_VertexID],0,1); }\n";
    const char *fragment="#version 450\nlayout(location=0) out vec4 color;\n"
        "void main(){ color=vec4(0.2,0.5,0.8,1.0); }\n";
    uint32_t vs=shader(fixture,GL_VERTEX_SHADER,vertex),fs=shader(fixture,GL_FRAGMENT_SHADER,fragment);
    uint32_t program=(uint32_t)call(fixture.stream,"glCreateProgram");
    call(fixture.stream,"glAttachShader",{program,vs});call(fixture.stream,"glAttachShader",{program,fs});
    call(fixture.stream,"glLinkProgram",{program});
    Program *p=program_get(d->stream,program);
    if(!p->linked)fprintf(stderr,"owned graphics shader link: %.*s\n",(int)p->log.size(),p->log.data);
    require(p->linked,"link owned graphics shaders");
    call(fixture.stream,"glUseProgram",{program});
    call(fixture.stream,"glViewport",{0,0,description.width,description.height});
    require(fgo_surface_activate(fixture.device)==FGO_OK,"activate owned graphics surface");
    unsigned frame_limit=120;const char *limit=getenv("FGO_VK_OWNED_FRAMES");
    if(limit&&*limit){char *end=nullptr;unsigned long value=strtoul(limit,&end,10);
        require(end&&!*end&&value>=1&&value<=1800,"FGO_VK_OWNED_FRAMES must be 1..1800");frame_limit=(unsigned)value;}
    bool close_requested=false;
    fprintf(stderr,"owned graphics presentation: window=%s frameLimit=%u; ordinary window close accepted\n",d->win->name(),frame_limit);
    for(unsigned frame=0;frame<frame_limit;++frame){
        fgo_surface_info surface{};
        require(fgo_device_surface_pump(fixture.device,&surface)==FGO_OK,"pump owned graphics surface");
        if(surface.close_requested){close_requested=true;break;}
        call(fixture.stream,"glDrawArrays",{GL_TRIANGLES,0,3});
        require(fgo_stream_present(fixture.stream)==FGO_OK,"present owned graphics frame");
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    require(d->present_count>0&&d->stream->stats.draws==d->present_count&&d->stream->pipelines_created>0,
            "owned graphics draw/pipeline/presentation was not exercised");
    fprintf(stderr,"owned graphics result: frames=%llu draws=%llu pipelines=%llu closeRequested=%u presentFences=%u waitErrors=%llu\n",
            (unsigned long long)d->present_count,(unsigned long long)d->stream->stats.draws,
            (unsigned long long)d->stream->pipelines_created,close_requested?1u:0u,d->has_present_fences?1u:0u,
            (unsigned long long)d->present_fence_errors);
    require(fgo_stream_close(fixture.stream)==FGO_OK,"close owned graphics stream");fixture.stream=nullptr;
    fgo_device_destroy(fixture.device);fixture.device=nullptr;fixture.d=nullptr;
    puts("backend-3 owned graphics presentation and native destruction passed");return 0;
}
int main(int argc,char **argv) {
    try {
        require(argc==2,"usage: vk3_lifetime_tests --allocator|--uniform|--uniform-retire|--present|--present-create-failure|--present-draw|--present-draw-full-hd");
        process_metadata();
        if(!strcmp(argv[1],"--allocator"))return allocator_contract();
        if(!strcmp(argv[1],"--uniform"))return uniform_gpu();
        if(!strcmp(argv[1],"--uniform-retire"))return uniform_retire_gpu();
        if(!strcmp(argv[1],"--present"))return present_gpu();
        if(!strcmp(argv[1],"--present-create-failure"))return present_gpu(true);
        if(!strcmp(argv[1],"--present-draw"))return present_draw_gpu();
        if(!strcmp(argv[1],"--present-draw-full-hd"))return present_draw_gpu(true);
        throw std::runtime_error("unknown fixture mode");
    }catch(const std::exception &error){fprintf(stderr,"backend-3 lifetime failure: %s\n",error.what());return 1;}
}
