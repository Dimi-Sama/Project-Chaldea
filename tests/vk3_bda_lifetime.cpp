/* Owned backend-3 vertex-stage device-address workload and shutdown control.
 * No game image, shader or asset. Three vertices own disjoint records: the
 * writer stores payloads and nested pointers; a second draw follows those
 * pointers and copies the observed address, tag and payload to another buffer.
 * All three allocations have guard regions checked by independent CPU readback.
 * At most 120 full-HD frames are presented, followed by actual device release.
 * Passing this control does not establish that the full game's exit is fixed.
 */
#include "vk_gl.h"
#include <array>
#include <chrono>
#include <initializer_list>
#include <stdexcept>
#include <thread>

using namespace fgovk;

static void require(bool condition,const char *message) {
    if(!condition)throw std::runtime_error(message);
}
static void diagnostic(void *,uint32_t severity,const char *message) {
    fprintf(stderr,"vk3 BDA [%u] %s\n",severity,message);
}
static uint64_t pointer(const void *p){return (uint64_t)(uintptr_t)p;}
static uint64_t call(fgo_stream *stream,const char *name,std::initializer_list<uint64_t> integers={}) {
    fgo_stream_args args{};size_t index=0;
    for(uint64_t value:integers){require(index<16,"owned BDA command argument overflow");args.i[index++]=value;}
    uint64_t result=0;
    require(fgo_stream_call(stream,name,&args,&result)==FGO_OK,name);return result;
}
struct Fixture {
    fgo_device *device=nullptr;fgo_stream *stream=nullptr;Device *d=nullptr;
    ~Fixture(){if(stream)fgo_stream_close(stream);if(device)fgo_device_destroy(device);}
};
static uint32_t shader(Fixture &fixture,uint32_t type,const char *source) {
    uint32_t id=(uint32_t)call(fixture.stream,"glCreateShader",{type});
    call(fixture.stream,"glShaderSource",{id,1,pointer(&source),0});
    call(fixture.stream,"glCompileShader",{id});
    const Shader *s=shader_get(fixture.d->stream,id);
    if(!s->compiled)fprintf(stderr,"owned BDA shader compile: %.*s\n",(int)s->log.size(),s->log.data);
    require(s->compiled,"owned BDA shader did not compile");return id;
}
static uint32_t program(Fixture &fixture,const char *vertex,uint32_t fragment) {
    uint32_t stage=shader(fixture,GL_VERTEX_SHADER,vertex);
    uint32_t id=(uint32_t)call(fixture.stream,"glCreateProgram");
    call(fixture.stream,"glAttachShader",{id,stage});
    call(fixture.stream,"glAttachShader",{id,fragment});
    call(fixture.stream,"glLinkProgram",{id});
    const Program *p=program_get(fixture.d->stream,id);
    if(!p->linked)fprintf(stderr,"owned BDA program link: %.*s\n",(int)p->log.size(),p->log.data);
    StageModule translated;
    require(p->linked&&glsl_compile(ST_VERTEX,vertex,translated)&&translated.uses_pointers,
            "owned BDA program did not link with physical-pointer translation");
    return id;
}

constexpr uint32_t VERTICES=3,GUARD=256,FRAME_LIMIT=120;
constexpr uint8_t CANARY=0xcd;
struct Payload { std::array<uint32_t,4> a,b,c; };
struct Node { uint64_t address,tag; };
struct Observation { uint64_t address,tag;Payload payload; };
static_assert(sizeof(Payload)==48&&sizeof(Node)==16&&sizeof(Observation)==64,"owned BDA std430 layouts");

struct GuardedBuffer {
    fgo_id id=0;uint64_t base=0,data=0;
    std::vector<uint8_t> initial;
};
static GuardedBuffer buffer(Fixture &fixture,size_t record_size) {
    GuardedBuffer out;out.initial.assign(GUARD+VERTICES*record_size+GUARD,CANARY);
    fgo_buffer_desc description{out.initial.size(),FGO_BUFFER_USAGE_STORAGE|FGO_BUFFER_USAGE_ADDRESSABLE,1};
    require(fgo_buffer_create(fixture.device,&description,&out.id)==FGO_OK,"create owned guarded BDA buffer");
    require(fgo_buffer_write(fixture.device,out.id,0,out.initial.data(),out.initial.size())==FGO_OK,"initialize owned BDA canaries");
    fgo_buffer_address_info info{};
    require(fgo_buffer_address(fixture.device,out.id,&info)==FGO_OK&&info.address&&info.bytes==out.initial.size(),
            "obtain owned native BDA range");
    Buffer *native=vk_buffer_of(fixture.d,fixture.device,out.id);
    require(native&&vk_memory_has_address(fixture.d,native->mem),
            "owned BDA backing lacks DEVICE_ADDRESS allocation capability");
    VkBufferDeviceAddressInfo query{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};query.buffer=native->handle;
    require(fixture.d->fn.GetBufferDeviceAddress(fixture.d->device,&query)==info.address,
            "portable address differs from actual vkGetBufferDeviceAddress");
    require(fgo_buffer_set_resident(fixture.device,out.id,FGO_RESIDENT_READ_WRITE)==FGO_OK,"make owned BDA buffer resident");
    out.base=info.address;out.data=info.address+GUARD;
    require(out.data%16==0,"owned BDA record address is not 16-byte aligned");
    fprintf(stderr,"owned BDA buffer: id=%u bytes=%zu DEVICE_ADDRESS=1 offset=%llu\n",out.id,out.initial.size(),
            (unsigned long long)native->mem.offset);
    return out;
}
static void address_uniform(fgo_stream *stream,uint32_t location,uint64_t address) {
    call(stream,"glUniform2ui",{location,(uint32_t)address,(uint32_t)(address>>32)});
}
static Payload payload(uint32_t marker,uint32_t vertex) {
    return {{{marker,vertex,marker^vertex,0x31415926u}},
            {{marker+vertex,vertex+7u,0x27182818u,marker+1u}},
            {{vertex*3u,marker-1u,0x5a5aa5a5u,0x87654321u}}};
}
template<class T> static void expected_record(std::vector<uint8_t> &bytes,uint32_t index,const T &record) {
    memcpy(bytes.data()+GUARD+index*sizeof(T),&record,sizeof record);
}
static void verify(Fixture &fixture,const GuardedBuffer &buffer,const std::vector<uint8_t> &expected,const char *name) {
    std::vector<uint8_t> observed(expected.size());
    require(fgo_buffer_read(fixture.device,buffer.id,0,observed.data(),observed.size())==FGO_OK,"read owned guarded BDA buffer");
    for(size_t at=0;at<observed.size();++at)if(observed[at]!=expected[at]){
        fprintf(stderr,"owned BDA mismatch: %s byte=%zu observed=%02x expected=%02x\n",name,at,observed[at],expected[at]);
        throw std::runtime_error("owned BDA readback or boundary canary mismatch");
    }
}
static int run() {
    Fixture fixture;
    fgo_device_desc description{1920,1080,4096,4096,nullptr,nullptr,{diagnostic,nullptr}};
    fgo_status created=fgo_device_create(3,&description,&fixture.device);
    if(created==FGO_UNAVAILABLE){fprintf(stderr,"FGO_TEST_HARDWARE_UNAVAILABLE: owned backend-3 BDA presentation\n");return 3;}
    require(created==FGO_OK&&fixture.device,"create owned backend-3 BDA presentation device");
    fixture.d=(Device*)fgo_device_backend(fixture.device);Device *d=fixture.d;
    require(fgo_device_stream_open(fixture.device,"guest-gl45",nullptr,&fixture.stream)==FGO_OK,"open owned BDA stream");
    GuardedBuffer nodes=buffer(fixture,sizeof(Node)),values=buffer(fixture,sizeof(Payload)),observed=buffer(fixture,sizeof(Observation));
    const std::array<const GuardedBuffer*,3> buffers{{&nodes,&values,&observed}};
    for(size_t i=0;i<buffers.size();++i)for(size_t j=i+1;j<buffers.size();++j){
        const auto &a=*buffers[i],&b=*buffers[j];
        require(a.base+a.initial.size()<=b.base||b.base+b.initial.size()<=a.base,"owned BDA ranges overlap");
    }
    /* OpenGL/NV pointer syntax is the executor's real input vocabulary. The
       translator must lower the nested pointer member and both accesses to
       Vulkan physical buffer references; CPU addresses are never substituted. */
    const char *writer=R"GLSL(#version 450
#extension GL_NV_gpu_shader5 : enable
#extension GL_NV_shader_buffer_load : enable
struct Payload { uvec4 a; uvec4 b; uvec4 c; };
struct Node { Payload* next; uint64_t tag; };
layout(location=0) uniform uvec2 node_address;
layout(location=1) uniform uvec2 value_address;
layout(location=2) uniform uint marker;
void main(){
    uint i=uint(gl_VertexID);
    Node* nodes=(Node*)packPtr(node_address);
    Payload* values=(Payload*)packPtr(value_address);
    Payload p;
    p.a=uvec4(marker,i,marker^i,0x31415926u);
    p.b=uvec4(marker+i,i+7u,0x27182818u,marker+1u);
    p.c=uvec4(i*3u,marker-1u,0x5a5aa5a5u,0x87654321u);
    values[i]=p;
    nodes[i].next=values+i;
    nodes[i].tag=uint64_t(marker)*uint64_t(16u)+uint64_t(i);
    vec2 positions[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));
    gl_Position=vec4(positions[gl_VertexID],0,1);
}
)GLSL";
    const char *reader=R"GLSL(#version 450
#extension GL_NV_gpu_shader5 : enable
#extension GL_NV_shader_buffer_load : enable
struct Payload { uvec4 a; uvec4 b; uvec4 c; };
struct Node { Payload* next; uint64_t tag; };
struct Observation { uint64_t address; uint64_t tag; uvec4 a; uvec4 b; uvec4 c; };
layout(location=0) uniform uvec2 node_address;
layout(location=1) uniform uvec2 observation_address;
void main(){
    uint i=uint(gl_VertexID);
    Node* nodes=(Node*)packPtr(node_address);
    Payload* source=nodes[i].next;
    Observation* observations=(Observation*)packPtr(observation_address);
    Observation result;
    result.address=uint64_t(source);
    result.tag=nodes[i].tag;
    result.a=source[0].a;
    result.b=source[0].b;
    result.c=source[0].c;
    observations[i]=result;
    vec2 positions[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));
    gl_Position=vec4(positions[gl_VertexID],0,1);
}
)GLSL";
    const char *fragment="#version 450\nlayout(location=0) out vec4 color;\n"
                         "void main(){color=vec4(0.1,0.65,0.35,1.0);}\n";
    uint32_t fs=shader(fixture,GL_FRAGMENT_SHADER,fragment);
    uint32_t write_program=program(fixture,writer,fs),read_program=program(fixture,reader,fs);
    call(fixture.stream,"glViewport",{0,0,description.width,description.height});
    require(fgo_surface_activate(fixture.device)==FGO_OK,"activate owned BDA presentation surface");
    uint32_t frames=0,last_marker=0;bool close_requested=false;
    fprintf(stderr,"owned BDA presentation: window=%s vertices=%u frameLimit=%u\n",d->win->name(),VERTICES,FRAME_LIMIT);
    for(uint32_t frame=0;frame<FRAME_LIMIT;++frame){
        fgo_surface_info surface{};
        require(fgo_device_surface_pump(fixture.device,&surface)==FGO_OK,"pump owned BDA presentation surface");
        if(surface.close_requested){close_requested=true;break;}
        last_marker=0x1a000000u+frame;
        /* Order preceding readers before reusing their per-vertex records. */
        vk_barrier(d,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_READ_BIT|VK_ACCESS_2_MEMORY_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT);
        call(fixture.stream,"glUseProgram",{write_program});
        address_uniform(fixture.stream,0,nodes.data);address_uniform(fixture.stream,1,values.data);
        call(fixture.stream,"glUniform1ui",{2,last_marker});
        call(fixture.stream,"glDrawArrays",{GL_TRIANGLES,0,VERTICES});
        vk_barrier(d,VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,VK_ACCESS_2_SHADER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT);
        call(fixture.stream,"glUseProgram",{read_program});
        address_uniform(fixture.stream,0,nodes.data);address_uniform(fixture.stream,1,observed.data);
        call(fixture.stream,"glDrawArrays",{GL_TRIANGLES,0,VERTICES});
        vk_barrier(d,VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,VK_ACCESS_2_SHADER_WRITE_BIT,
                   VK_PIPELINE_STAGE_2_HOST_BIT,VK_ACCESS_2_HOST_READ_BIT);
        require(fgo_stream_present(fixture.stream)==FGO_OK,"present owned BDA frame");
        ++frames;std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    require(frames&&d->present_count==frames&&d->stream->stats.draws==2u*frames,
            "owned BDA writer/reader/presentation workload was not exercised");
    std::vector<uint8_t> expected_nodes=nodes.initial,expected_values=values.initial,expected_observed=observed.initial;
    for(uint32_t i=0;i<VERTICES;++i){
        Payload p=payload(last_marker,i);Node n{values.data+i*sizeof(Payload),(uint64_t)last_marker*16+i};
        Observation o{n.address,n.tag,p};
        expected_record(expected_nodes,i,n);expected_record(expected_values,i,p);expected_record(expected_observed,i,o);
    }
    verify(fixture,nodes,expected_nodes,"nodes");verify(fixture,values,expected_values,"payloads");
    verify(fixture,observed,expected_observed,"nested-pointer observations");
    require(!d->validation_errors,"owned BDA workload reported Vulkan validation errors");
    fprintf(stderr,"owned BDA result: frames=%u draws=%llu vertexRecords=%u guards=6 nestedPointers=verified closeRequested=%u presentFences=%u waitErrors=%llu\n",
            frames,(unsigned long long)d->stream->stats.draws,VERTICES,close_requested?1u:0u,d->has_present_fences?1u:0u,
            (unsigned long long)d->present_fence_errors);
    for(const GuardedBuffer *b:buffers){
        require(fgo_buffer_set_resident(fixture.device,b->id,FGO_RESIDENT_NONE)==FGO_OK,"end owned BDA residency");
        require(fgo_resource_release(fixture.device,b->id)==FGO_OK,"release owned BDA buffer");
    }
    /* AVs propagate as failures; no skipped destructor or exception handler. */
    require(fgo_stream_close(fixture.stream)==FGO_OK,"close owned BDA stream");fixture.stream=nullptr;
    fgo_device_destroy(fixture.device);fixture.device=nullptr;fixture.d=nullptr;
    puts("backend-3 owned vertex BDA read/write, canaries and native destruction passed");return 0;
}
int main(){
    try{return run();}
    catch(const std::exception &error){fprintf(stderr,"backend-3 owned BDA failure: %s\n",error.what());return 1;}
}
