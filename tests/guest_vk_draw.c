/* Owned Vulkan depth-copy oracle. No game image, asset, generated guest source
   or guest process. The oracle performs its own native depth-image readback. */
#include "guest_vk_draw.h"
#include "backend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <direct.h>
#include <limits.h>
#include <errno.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define PTR(p) ((uint64_t)(uintptr_t)(p))
#define CHECK(x) do{if(!(x)){fprintf(stderr,"owned depth draw line%d: %s\n",__LINE__,#x);goto failed;}++checks;}while(0)
static int native_queue_unproven;
static PFN_vkGetDeviceProcAddr draw_native_proc;
static PFN_vkWaitForFences draw_native_wait;
static PFN_vkQueueWaitIdle draw_native_idle;
static PFN_vkCreateGraphicsPipelines draw_native_pipeline;
static unsigned native_depth_pipelines;
static unsigned report_fence_timeout, report_close_failure, reported_fence_timeouts, reported_close_failures;
/* Owned negative provider tests forward to the actual driver first, then
   report one failure without altering native state, memory or GPU results. */
static VKAPI_ATTR VkResult VKAPI_CALL draw_wait(VkDevice device, uint32_t count,
    const VkFence *fences, VkBool32 all, uint64_t timeout) {
    VkResult status = draw_native_wait(device, count, fences, all, timeout);
    if (status == VK_SUCCESS && report_fence_timeout) {
        --report_fence_timeout;
        ++reported_fence_timeouts;
        return VK_TIMEOUT;
    }
    return status;
}
static VKAPI_ATTR VkResult VKAPI_CALL draw_idle(VkQueue queue) {
    VkResult status = draw_native_idle(queue);
    if (status == VK_SUCCESS && report_close_failure) {
        --report_close_failure;
        ++reported_close_failures;
        return VK_ERROR_DEVICE_LOST;
    }
    return status;
}
/* Observe the real pipeline contract without replacing native creation. */
static VKAPI_ATTR VkResult VKAPI_CALL draw_pipeline(VkDevice device,VkPipelineCache cache,
    uint32_t count,const VkGraphicsPipelineCreateInfo *info,const VkAllocationCallbacks *allocation,VkPipeline *out){
    unsigned depth_count=0;
    for(uint32_t i=0;i<count;++i)if(info[i].pColorBlendState&&info[i].pColorBlendState->attachmentCount==0){
        if(info[i].pColorBlendState->pAttachments||!info[i].pDepthStencilState||
           !info[i].pDepthStencilState->depthTestEnable||!info[i].pDepthStencilState->depthWriteEnable)
            return VK_ERROR_INITIALIZATION_FAILED;
        ++depth_count;
    }
    VkResult status=draw_native_pipeline(device,cache,count,info,allocation,out);
    if(status==VK_SUCCESS)native_depth_pipelines+=depth_count;
    return status;
}
static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL draw_proc(VkDevice device, const char *name) {
    if (!strcmp(name, "vkWaitForFences")) return (PFN_vkVoidFunction)draw_wait;
    if (!strcmp(name, "vkQueueWaitIdle")) return (PFN_vkVoidFunction)draw_idle;
    if (!strcmp(name, "vkCreateGraphicsPipelines")) return (PFN_vkVoidFunction)draw_pipeline;
    return draw_native_proc(device, name);
}
_Static_assert(CHAR_BIT == 8 && sizeof(float) == 4, "Native D32/S8 readback widths");
static const char vertex_source[]=
    "#version 430\nlayout(location=0)uniform vec4 owned_transform[1];\n"
    "layout(location=0)out vec2 owned_uv;\n"
    "void main(){vec2 p=vec2((gl_VertexID==1)?3.0:-1.0,(gl_VertexID==2)?3.0:-1.0);"
    "owned_uv=p*0.5+0.5;gl_Position=vec4(p*owned_transform[0].xy+owned_transform[0].zw,0.0,1.0);}\n";
static const char fragment_source[]=
    "#version 430\nlayout(binding=0)uniform sampler2D owned_depth;\n"
    "layout(location=0)in vec2 owned_uv;\n"
    "void main(){gl_FragDepth=textureLod(owned_depth,owned_uv,0.0).r;}\n";
static void diagnostic(void *user,uint32_t severity,const char *message){(void)user;if(severity)fprintf(stderr,"depth draw[%u]: %s\n",severity,message);}
static int owned_output(const char *input,char *path,size_t bytes){
    if(!_fullpath(path,input,bytes))return 0;
    for(char *p=path;*p;++p)if(*p=='/')*p='\\';
    int build=0;for(char *p=path;*p;++p)if(*p=='\\'){
        if(!_strnicmp(p,"\\build\\",7))build=1;
        if(!_strnicmp(p,"\\reference\\",11)||!_strnicmp(p,"\\games\\",7))return 0;
        if(p-path>2){char saved=*p;*p=0;DWORD attributes=GetFileAttributesA(path);*p=saved;
            if(attributes==INVALID_FILE_ATTRIBUTES||(attributes&FILE_ATTRIBUTE_REPARSE_POINT))return 0;}
    }
    DWORD attributes=GetFileAttributesA(path);
    return build&&attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_DIRECTORY)&&!(attributes&FILE_ATTRIBUTE_REPARSE_POINT);
}
static fgo_status resource(fgo_vk_guest_resources *r,const char *name,fgo_stream_args args,uint64_t *out){
    uint64_t value=0;uint32_t handled=0;fgo_status status=fgo_vk_guest_resources_call(r,name,&args,&value,&handled);if(out)*out=value;return handled?status:FGO_UNAVAILABLE;
}
static fgo_status shader(fgo_vk_guest_shaders *s,const char *name,fgo_stream_args args,uint64_t *out){
    uint64_t value=0;uint32_t handled=0;fgo_status status=fgo_vk_guest_shaders_call(s,name,&args,&value,&handled);if(out)*out=value;return handled?status:FGO_UNAVAILABLE;
}
static fgo_status compile(fgo_vk_guest_shaders *s,uint32_t stage,const char *text,uint32_t *id){
    uint64_t value=0;fgo_stream_args args={{stage},{0}};fgo_status status=shader(s,"glCreateShader",args,&value);if(status)return status;*id=(uint32_t)value;
    int32_t length=(int32_t)strlen(text);args=(fgo_stream_args){{*id,1,PTR(&text),PTR(&length)},{0}};status=shader(s,"glShaderSource",args,NULL);if(status)return status;
    args=(fgo_stream_args){{*id},{0}};return shader(s,"glCompileShader",args,NULL);
}
static fgo_status depth_texture(fgo_vk_guest_resources *r,float initial,uint32_t *id){
    fgo_stream_args a={{0xde1,1,PTR(id)},{0}};fgo_status status=resource(r,"glCreateTextures",a,NULL);if(status)return status;
    a=(fgo_stream_args){{*id,1,0x8cac,8,8},{0}};status=resource(r,"glTextureStorage2D",a,NULL);if(status)return status;
    a=(fgo_stream_args){{*id,0,0x1902,0x1406,PTR(&initial)},{0}};return resource(r,"glClearTexImage",a,NULL);
}
/* Independent native plane readback. D32 depth elements are float32; stencil
   elements from D32S8 are uint8, not packed depth/stencil structs. */
static int read_plane(const fgo_vk_guest_environment *e, const fgo_vk_guest_texture *t,
                      VkImageAspectFlags aspect, size_t element_bytes,
                      void *out, size_t byte_count) {
#define FN(n) PFN_vk##n n=(PFN_vk##n)e->get_device_proc(e->device,"vk" #n)
    FN(CreateBuffer);FN(DestroyBuffer);FN(GetBufferMemoryRequirements);FN(AllocateMemory);FN(FreeMemory);FN(BindBufferMemory);
    FN(MapMemory);FN(UnmapMemory);FN(CreateCommandPool);FN(DestroyCommandPool);FN(AllocateCommandBuffers);FN(BeginCommandBuffer);
    FN(EndCommandBuffer);FN(CmdPipelineBarrier);FN(CmdCopyImageToBuffer);FN(QueueSubmit);FN(CreateFence);FN(DestroyFence);FN(WaitForFences);
#undef FN
    if(!CreateBuffer||!DestroyBuffer||!GetBufferMemoryRequirements||!AllocateMemory||!FreeMemory||!BindBufferMemory||!MapMemory||!UnmapMemory||
       !CreateCommandPool||!DestroyCommandPool||!AllocateCommandBuffers||!BeginCommandBuffer||!EndCommandBuffer||!CmdPipelineBarrier||
       !CmdCopyImageToBuffer||!QueueSubmit||!CreateFence||!DestroyFence||!WaitForFences)return 0;
    if (!out || byte_count != 64 * element_bytes || !t->image || t->width != 8 || t->height != 8 ||
        t->levels != 1 || t->layers != 1 || t->layout == VK_IMAGE_LAYOUT_UNDEFINED) return 0;
    VkImageAspectFlags transition_aspects;
    if (t->format == VK_FORMAT_D32_SFLOAT) {
        if (aspect != VK_IMAGE_ASPECT_DEPTH_BIT || element_bytes != sizeof(float) ||
            t->aspect != VK_IMAGE_ASPECT_DEPTH_BIT) return 0;
        transition_aspects = VK_IMAGE_ASPECT_DEPTH_BIT;
    } else if (t->format == VK_FORMAT_D32_SFLOAT_S8_UINT) {
        if (!((aspect == VK_IMAGE_ASPECT_DEPTH_BIT && element_bytes == sizeof(float)) ||
              (aspect == VK_IMAGE_ASPECT_STENCIL_BIT && element_bytes == sizeof(uint8_t)))) return 0;
        /* Separate depth/stencil layouts are not assumed enabled. Transition
           both aspects together, copying only the requested native plane. */
        transition_aspects = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    } else return 0;
    VkBuffer buffer=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;VkCommandPool pool=VK_NULL_HANDLE;VkCommandBuffer command=VK_NULL_HANDLE;VkFence fence=VK_NULL_HANDLE;
    int ok=0,submitted=0,completed=0;VkBufferCreateInfo b={0};b.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;b.size=byte_count;b.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;b.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
    if(CreateBuffer(e->device,&b,NULL,&buffer)!=VK_SUCCESS)goto done;
    VkMemoryRequirements requirements;GetBufferMemoryRequirements(e->device,buffer,&requirements);uint32_t type=UINT32_MAX;
    for(uint32_t i=0;i<e->memory.memoryTypeCount;++i)if((requirements.memoryTypeBits&(1u<<i))&&
        (e->memory.memoryTypes[i].propertyFlags&(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)){type=i;break;}
    if(type==UINT32_MAX)goto done;VkMemoryAllocateInfo a={0};a.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;a.allocationSize=requirements.size;a.memoryTypeIndex=type;
    if(AllocateMemory(e->device,&a,NULL,&memory)!=VK_SUCCESS||BindBufferMemory(e->device,buffer,memory,0)!=VK_SUCCESS)goto done;
    VkCommandPoolCreateInfo p={0};p.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;p.queueFamilyIndex=e->queue_family;p.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    if(CreateCommandPool(e->device,&p,NULL,&pool)!=VK_SUCCESS)goto done;
    VkCommandBufferAllocateInfo c={0};c.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;c.commandPool=pool;c.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;c.commandBufferCount=1;
    if(AllocateCommandBuffers(e->device,&c,&command)!=VK_SUCCESS)goto done;
    VkFenceCreateInfo f={0};f.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;if(CreateFence(e->device,&f,NULL,&fence)!=VK_SUCCESS)goto done;
    VkCommandBufferBeginInfo begin={0};begin.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;if(BeginCommandBuffer(command,&begin)!=VK_SUCCESS)goto done;
    VkImageMemoryBarrier image={0};image.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;image.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;image.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    image.oldLayout=t->layout;image.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;image.srcQueueFamilyIndex=image.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;image.image=t->image;image.subresourceRange=(VkImageSubresourceRange){transition_aspects,0,1,0,1};
    CmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,0,NULL,1,&image);
    VkBufferImageCopy copy={0};copy.imageSubresource=(VkImageSubresourceLayers){aspect,0,0,1};copy.imageExtent=(VkExtent3D){8,8,1};
    CmdCopyImageToBuffer(command,t->image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buffer,1,&copy);
    image.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;image.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;image.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;image.newLayout=t->layout;
    CmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,NULL,0,NULL,1,&image);
    VkBufferMemoryBarrier host={0};host.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;host.buffer=buffer;host.size=byte_count;
    CmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,NULL,1,&host,0,NULL);
    if(EndCommandBuffer(command)!=VK_SUCCESS)goto done;VkSubmitInfo submit={0};submit.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;submit.commandBufferCount=1;submit.pCommandBuffers=&command;
    if(QueueSubmit(e->queue,1,&submit,fence)!=VK_SUCCESS){native_queue_unproven=1;goto done;}submitted=1;
    if(WaitForFences(e->device,1,&fence,VK_TRUE,UINT64_C(5000000000))!=VK_SUCCESS){native_queue_unproven=1;goto done;}completed=1;
    void *mapped=NULL;if(MapMemory(e->device,memory,0,byte_count,0,&mapped)!=VK_SUCCESS)goto done;memcpy(out,mapped,byte_count);UnmapMemory(e->device,memory);ok=1;
done:
    if(!native_queue_unproven&&(!submitted||completed)){if(fence)DestroyFence(e->device,fence,NULL);if(pool)DestroyCommandPool(e->device,pool,NULL);if(buffer)DestroyBuffer(e->device,buffer,NULL);if(memory)FreeMemory(e->device,memory,NULL);}
    return ok;
}
static int read_depth(const fgo_vk_guest_environment *e, const fgo_vk_guest_texture *t, float out[64]) {
    return read_plane(e, t, VK_IMAGE_ASPECT_DEPTH_BIT, sizeof(float), out, 64 * sizeof(float));
}
/* Separate services preserve every original row/timeout/cleanup oracle. This
   owned shader writes an otherwise discarded color alongside sampled depth. */
static unsigned discarded_color_draw(const fgo_vk_guest_environment *env,fgo_device *device,const char *parent){
    unsigned checks=0;char directory[2304];fgo_vk_guest_resources *resources=NULL;
    fgo_vk_guest_shaders *shaders=NULL;fgo_vk_guest_pipelines *pipelines=NULL;fgo_vk_guest_draws *draws=NULL;
    int n=snprintf(directory,sizeof directory,"%s/discarded-color",parent);
    CHECK(n>0&&(size_t)n<sizeof directory&&(_mkdir(directory)==0||errno==EEXIST));
    DWORD attributes=GetFileAttributesA(directory);
    CHECK(attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_DIRECTORY)&&!(attributes&FILE_ATTRIBUTE_REPARSE_POINT));
    CHECK(fgo_vk_guest_resources_open(env,device,&resources)==FGO_OK);
    CHECK(fgo_vk_guest_shaders_open(env,directory,&shaders)==FGO_OK);
    CHECK(fgo_vk_guest_pipelines_open(env,&pipelines)==FGO_OK);
    CHECK(fgo_vk_guest_draws_open(env,device,directory,&draws)==FGO_OK);
    uint32_t source=0,destination=0,target=0,sampler=0,vs=0,fs=0;
    CHECK(depth_texture(resources,0.375f,&source)==FGO_OK);
    CHECK(depth_texture(resources,0.875f,&destination)==FGO_OK);
    fgo_stream_args a={{1,PTR(&sampler)},{0}};
    CHECK(resource(resources,"glCreateSamplers",a,NULL)==FGO_OK);
    const uint32_t params[][2]={{0x2800,0x2600},{0x2801,0x2600},{0x2802,0x812f},{0x2803,0x812f},{0x884c,0}};
    for(unsigned i=0;i<sizeof params/sizeof *params;++i){a=(fgo_stream_args){{sampler,params[i][0],params[i][1]},{0}};CHECK(resource(resources,"glSamplerParameteri",a,NULL)==FGO_OK);}
    a=(fgo_stream_args){{0,sampler},{0}};CHECK(resource(resources,"glBindSampler",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{0x84c0,0xde1,source},{0}};CHECK(resource(resources,"glBindMultiTextureEXT",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{1,PTR(&target)},{0}};CHECK(resource(resources,"glCreateFramebuffers",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{target,0x8d00,destination,0},{0}};CHECK(resource(resources,"glNamedFramebufferTexture",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{target,0,0},{0}};CHECK(resource(resources,"glNamedFramebufferDrawBuffers",a,NULL)==FGO_OK);
    fgo_vk_guest_target framebuffer={0};CHECK(fgo_vk_guest_resources_target(resources,target,&framebuffer)==FGO_OK&&!framebuffer.color_count);
    const char *written_color="#version 430\nlayout(binding=0)uniform sampler2D owned_depth;\nlayout(location=0)in vec2 owned_uv;\nlayout(location=0)out vec4 owned_discarded;\nvoid main(){gl_FragDepth=textureLod(owned_depth,owned_uv,0.0).r;owned_discarded=vec4(0.0,1.0,0.0,1.0);}\n";
    CHECK(compile(shaders,0x8b31,vertex_source,&vs)==FGO_OK);
    CHECK(compile(shaders,0x8b30,written_color,&fs)==FGO_OK);
    uint64_t value=0;a=(fgo_stream_args){0};CHECK(shader(shaders,"glCreateProgram",a,&value)==FGO_OK);uint32_t program=(uint32_t)value;
    a=(fgo_stream_args){{program,vs},{0}};CHECK(shader(shaders,"glAttachShader",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{program,fs},{0}};CHECK(shader(shaders,"glAttachShader",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{program},{0}};CHECK(shader(shaders,"glLinkProgram",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_shaders_prepare_link(shaders,program)==FGO_OK);
    VkPipelineShaderStageCreateInfo stages[6];const char *layouts[6];uint32_t count=0,layout_count=0;
    CHECK(fgo_vk_guest_shaders_stages(shaders,program,stages,6,&count)==FGO_OK&&count==2);
    CHECK(fgo_vk_guest_shaders_layouts(shaders,program,layouts,6,&layout_count)==FGO_OK&&layout_count==count);
    fgo_vk_guest_pipeline_state state={0};state.version=1;state.topology=4;state.capabilities=1;state.depth_write=1;state.depth_function=0x207;
    state.cull_face=0x405;state.front_face=0x901;state.polygon_mode=0x1b02;state.blend_source_rgb=state.blend_source_alpha=1;
    state.blend_equation=0x8006;state.stencil_function=0x207;state.stencil_fail=state.stencil_depth_fail=state.stencil_pass=0x1e00;
    state.line_width=1;state.clip_origin=0x8ca1;state.clip_depth=0x935f;
    fgo_vk_guest_pipeline_receipt receipt={0};unsigned before=native_depth_pipelines;
    CHECK(fgo_vk_guest_pipelines_prepare_draw(pipelines,program,stages,count,layouts,&state,&framebuffer,&receipt)==FGO_OK&&receipt.draw_ready&&native_depth_pipelines==before+1);
    CHECK(fgo_vk_guest_shaders_mark_linked(shaders,program)==FGO_OK);
    CHECK(fgo_vk_guest_shaders_use_program(shaders,program)==FGO_OK);
    float transform[4]={1,1,0,0};a=(fgo_stream_args){{0,1,PTR(transform)},{0}};uint32_t handled=0;
    CHECK(fgo_vk_guest_shaders_uniform_call(shaders,program,"glUniform4fv",&a,&value,&handled)==FGO_OK&&handled);
    fgo_vk_guest_draw_request request={0};request.program=program;request.target=target;request.mode=4;request.count=3;request.instances=1;
    request.viewport[2]=request.viewport[3]=8;request.pipeline=state;
    CHECK(fgo_vk_guest_draws_execute(draws,resources,shaders,pipelines,&request)==FGO_OK);
    fgo_vk_guest_texture image={0};float observed[64];CHECK(fgo_vk_guest_resources_texture(resources,destination,&image)==FGO_OK&&read_depth(env,&image,observed));
    for(unsigned i=0;i<64;++i)CHECK(observed[i]==0.375f);
    fgo_vk_guest_draw_stats ds={0};CHECK(fgo_vk_guest_draws_close_report(draws,&ds)==FGO_OK);draws=NULL;
    CHECK(ds.submitted==1&&ds.completed==1&&ds.uniform_buffers_created==ds.uniform_buffers_released);
    fgo_vk_guest_pipeline_stats ps={0};CHECK(fgo_vk_guest_pipelines_close_report(pipelines,&ps)==FGO_OK);pipelines=NULL;
    CHECK(ps.created==1&&!ps.live&&ps.native_pipeline_handles_created==ps.native_pipeline_handles_released&&ps.descriptor_layouts_created==ps.descriptor_layouts_released&&ps.pipeline_layouts_created==ps.pipeline_layouts_released);
    fgo_vk_guest_resource_stats rs={0};CHECK(fgo_vk_guest_resources_close_report(resources,&rs)==FGO_OK);resources=NULL;
    CHECK(!rs.textures_live&&!rs.targets_live&&!rs.samplers_live&&rs.images_allocated==rs.images_released&&rs.views_created==rs.views_released&&rs.native_samplers_created==rs.native_samplers_released&&rs.framebuffers_created==rs.framebuffers_released&&rs.device_memories_allocated==rs.device_memories_released);
    fgo_vk_guest_shader_stats ss={0};CHECK(fgo_vk_guest_shaders_close_report(shaders,&ss)==FGO_OK);shaders=NULL;
    CHECK(ss.compiled==2&&!ss.modules_live&&ss.modules_destroyed==2);return checks;
failed:
    if(native_queue_unproven)return 0;
    if(draws&&fgo_vk_guest_draws_close_report(draws,NULL)){native_queue_unproven=1;return 0;}
    if(pipelines&&fgo_vk_guest_pipelines_close(pipelines)){native_queue_unproven=1;return 0;}
    if(resources&&fgo_vk_guest_resources_close(resources)){native_queue_unproven=1;return 0;}
    if(shaders&&fgo_vk_guest_shaders_close(shaders)){native_queue_unproven=1;return 0;}
    return 0;
}
int main(int argc,char **argv){
    unsigned checks=0;int result=1;char output[2048];fgo_device *device=NULL;fgo_vk_guest_resources *resources=NULL;fgo_vk_guest_shaders *shaders=NULL;fgo_vk_guest_pipelines *pipelines=NULL;fgo_vk_guest_draws *draws=NULL;
    if(argc!=2||!owned_output(argv[1],output,sizeof output)){fprintf(stderr,"Pass an existing owned directory beneath project build, without reparse paths\n");return 1;}
    fgo_device_desc desc={8,8,4096,4096,NULL,NULL,{diagnostic,NULL}};CHECK(fgo_device_create(2,&desc,&device)==FGO_OK);
    fgo_vk_guest_environment env={0};CHECK(fgo_vk2_guest_environment(fgo_device_backend(device),&env)==FGO_OK);
    draw_native_proc = env.get_device_proc;
    draw_native_wait = (PFN_vkWaitForFences)draw_native_proc(env.device, "vkWaitForFences");
    draw_native_idle = (PFN_vkQueueWaitIdle)draw_native_proc(env.device, "vkQueueWaitIdle");
    draw_native_pipeline = (PFN_vkCreateGraphicsPipelines)draw_native_proc(env.device, "vkCreateGraphicsPipelines");
    CHECK(draw_native_wait && draw_native_idle && draw_native_pipeline);
    env.get_device_proc = draw_proc;
    CHECK(fgo_vk_guest_resources_open(&env,device,&resources)==FGO_OK);CHECK(fgo_vk_guest_shaders_open(&env,output,&shaders)==FGO_OK);
    CHECK(fgo_vk_guest_pipelines_open(&env,&pipelines)==FGO_OK);CHECK(fgo_vk_guest_draws_open(&env,device,output,&draws)==FGO_OK);
    uint32_t source=0,destination=0,target=0,sampler=0;CHECK(depth_texture(resources,0.25f,&source)==FGO_OK);CHECK(depth_texture(resources,0.75f,&destination)==FGO_OK);
    fgo_stream_args a={{1,PTR(&sampler)},{0}};CHECK(resource(resources,"glCreateSamplers",a,NULL)==FGO_OK);
    const uint32_t parameters[][2]={{0x2800,0x2600},{0x2801,0x2600},{0x2802,0x812f},{0x2803,0x812f},{0x884c,0}};
    for(unsigned i=0;i<sizeof parameters/sizeof *parameters;++i){a=(fgo_stream_args){{sampler,parameters[i][0],parameters[i][1]},{0}};CHECK(resource(resources,"glSamplerParameteri",a,NULL)==FGO_OK);}
    a=(fgo_stream_args){{0,sampler},{0}};CHECK(resource(resources,"glBindSampler",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{0x84c0,0xde1,source},{0}};CHECK(resource(resources,"glBindMultiTextureEXT",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{1,PTR(&target)},{0}};CHECK(resource(resources,"glCreateFramebuffers",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{target,0x8d00,destination,0},{0}};CHECK(resource(resources,"glNamedFramebufferTexture",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{target,0,0},{0}};CHECK(resource(resources,"glNamedFramebufferDrawBuffers",a,NULL)==FGO_OK);
    fgo_vk_guest_target framebuffer={0};CHECK(fgo_vk_guest_resources_target(resources,target,&framebuffer)==FGO_OK&&framebuffer.depth_format==VK_FORMAT_D32_SFLOAT&&framebuffer.color_count==0);
    fgo_vk_guest_texture image={0};float observed[64];CHECK(fgo_vk_guest_resources_texture(resources,destination,&image)==FGO_OK&&read_depth(&env,&image,observed));for(unsigned i=0;i<64;++i)CHECK(observed[i]==0.75f);
    float clear_values[4]={0.625f,0,0,0};CHECK(fgo_vk_guest_resources_clear_target(resources,target,0x1801,0,clear_values,0)==FGO_OK);
    CHECK(read_depth(&env,&image,observed));for(unsigned i=0;i<64;++i)CHECK(observed[i]==0.625f);
    CHECK(fgo_vk_guest_resources_clear_target(resources,target,0x1801,1,clear_values,0)==FGO_INVALID);
    CHECK(fgo_vk_guest_resources_clear_target(resources,target,0x84f9,0,clear_values,0)==FGO_UNAVAILABLE);

    /* Combined target clear must update both actual D32 and S8 planes. The
       sampling view defaults to depth, so transfer validation uses the image
       format rather than inventing stencil availability from that view. */
    uint32_t combined_texture = 0, combined_target = 0;
    a = (fgo_stream_args){{0xde1, 1, PTR(&combined_texture)}, {0}};
    CHECK(resource(resources, "glCreateTextures", a, NULL) == FGO_OK);
    a = (fgo_stream_args){{combined_texture, 1, 0x8cad, 8, 8}, {0}};
    CHECK(resource(resources, "glTextureStorage2D", a, NULL) == FGO_OK);
    a = (fgo_stream_args){{1, PTR(&combined_target)}, {0}};
    CHECK(resource(resources, "glCreateFramebuffers", a, NULL) == FGO_OK);
    a = (fgo_stream_args){{combined_target, 0x821a, combined_texture, 0}, {0}};
    CHECK(resource(resources, "glNamedFramebufferTexture", a, NULL) == FGO_OK);
    a = (fgo_stream_args){{combined_target, 0, 0}, {0}};
    CHECK(resource(resources, "glNamedFramebufferDrawBuffers", a, NULL) == FGO_OK);
    fgo_vk_guest_target combined_framebuffer = {0};
    CHECK(fgo_vk_guest_resources_target(resources, combined_target, &combined_framebuffer) == FGO_OK &&
          combined_framebuffer.framebuffer && combined_framebuffer.render_pass && !combined_framebuffer.color_count &&
          combined_framebuffer.depth_format == VK_FORMAT_D32_SFLOAT_S8_UINT &&
          combined_framebuffer.depth_aspect == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT));
    CHECK(fgo_vk_guest_resources_clear_target(resources, combined_target, 0x84f9, 0, clear_values, 0xa7) == FGO_OK);
    fgo_vk_guest_texture combined_image = {0};
    CHECK(fgo_vk_guest_resources_texture(resources, combined_texture, &combined_image) == FGO_OK);
    uint8_t observed_stencil[64];
    CHECK(read_depth(&env, &combined_image, observed));
    CHECK(read_plane(&env, &combined_image, VK_IMAGE_ASPECT_STENCIL_BIT, sizeof(uint8_t),
                     observed_stencil, sizeof observed_stencil));
    for (unsigned i = 0; i < 64; ++i) {
        CHECK(observed[i] == 0.625f);
        CHECK(observed_stencil[i] == 0xa7);
    }
    uint32_t vs=0,fs=0,program=0;CHECK(compile(shaders,0x8b31,vertex_source,&vs)==FGO_OK);CHECK(compile(shaders,0x8b30,fragment_source,&fs)==FGO_OK);
    uint64_t value=0;a=(fgo_stream_args){0};CHECK(shader(shaders,"glCreateProgram",a,&value)==FGO_OK);program=(uint32_t)value;
    a=(fgo_stream_args){{program,vs},{0}};CHECK(shader(shaders,"glAttachShader",a,NULL)==FGO_OK);a=(fgo_stream_args){{program,fs},{0}};CHECK(shader(shaders,"glAttachShader",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{program},{0}};CHECK(shader(shaders,"glLinkProgram",a,NULL)==FGO_OK);CHECK(fgo_vk_guest_shaders_prepare_link(shaders,program)==FGO_OK);
    VkPipelineShaderStageCreateInfo stages[6];const char *layouts[6];uint32_t count=0,layout_count=0;CHECK(fgo_vk_guest_shaders_stages(shaders,program,stages,6,&count)==FGO_OK&&count==2);
    CHECK(fgo_vk_guest_shaders_layouts(shaders,program,layouts,6,&layout_count)==FGO_OK&&layout_count==count);
    fgo_vk_guest_pipeline_state state={0};state.version=1;state.topology=4;state.capabilities=1;state.depth_write=1;state.depth_function=0x207;state.cull_face=0x405;state.front_face=0x901;state.polygon_mode=0x1b02;
    state.blend_source_rgb=state.blend_source_alpha=1;state.blend_equation=0x8006;state.stencil_function=0x207;state.stencil_fail=state.stencil_depth_fail=state.stencil_pass=0x1e00;state.line_width=1;state.clip_origin=0x8ca1;state.clip_depth=0x935f;
    fgo_vk_guest_pipeline_state validation=state;validation.validation_only=1;fgo_vk_guest_pipeline_receipt receipt={0};
    CHECK(fgo_vk_guest_pipelines_validate(pipelines,program,stages,count,layouts,&validation,env.default_render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,&receipt)==FGO_OK&&receipt.pipeline&&receipt.validation_only);
    CHECK(fgo_vk_guest_shaders_mark_linked(shaders,program)==FGO_OK);CHECK(fgo_vk_guest_shaders_use_program(shaders,program)==FGO_OK);
    float transform[4]={1,1,0,0};a=(fgo_stream_args){{0,1,PTR(transform)},{0}};uint32_t handled=0;
    CHECK(fgo_vk_guest_shaders_uniform_call(shaders,program,"glUniform4fv",&a,&value,&handled)==FGO_OK&&handled);
    fgo_vk_guest_uniform_storage constants={0};CHECK(fgo_vk_guest_shaders_uniforms(shaders,program,VK_SHADER_STAGE_VERTEX_BIT,&constants)==FGO_OK&&constants.initialized&&constants.byte_count==16&&!memcmp(constants.data,transform,16));
    fgo_vk_guest_draw_request request={0};request.program=program;request.target=target;request.mode=4;request.count=3;request.instances=1;request.viewport[2]=request.viewport[3]=8;request.pipeline=state;
    fgo_vk_guest_draw_request wrong=request;wrong.pipeline.clip_depth=0x935e;CHECK(fgo_vk_guest_draws_execute(draws,resources,shaders,pipelines,&wrong)==FGO_UNAVAILABLE);
    a=(fgo_stream_args){{0,UINT32_MAX},{0}};CHECK(resource(resources,"glBindSampler",a,NULL)!=FGO_OK);
    a=(fgo_stream_args){{0x84c0,0xde1,0},{0}};CHECK(resource(resources,"glBindMultiTextureEXT",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_draws_execute(draws,resources,shaders,pipelines,&request)!=FGO_OK);
    fgo_vk_guest_draw_stats draw_stats={0};CHECK(fgo_vk_guest_draws_stats(draws,&draw_stats)==FGO_OK&&!draw_stats.submitted&&!draw_stats.completed);
    a=(fgo_stream_args){{0x84c0,0xde1,source},{0}};CHECK(resource(resources,"glBindMultiTextureEXT",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_draws_execute(draws,resources,shaders,pipelines,&request)==FGO_OK);
    CHECK(read_depth(&env,&image,observed));for(unsigned i=0;i<64;++i)CHECK(observed[i]==0.25f);
    CHECK(fgo_vk_guest_draws_stats(draws, &draw_stats) == FGO_OK && draw_stats.submitted == 1 &&
          draw_stats.completed == 1 && draw_stats.uniform_buffers_created >= 1 &&
          draw_stats.uniform_buffers_created == draw_stats.uniform_buffers_released);
    /* Guest row zero must remain native image row zero through upload,
       sampling and offscreen rendering. A constant source hides a Y flip. */
    float gradient[64];
    for (unsigned row = 0; row < 8; ++row)
        for (unsigned column = 0; column < 8; ++column)
            gradient[row * 8 + column] = (float)(row * 8 + column + 1) / 128.0f;
    a = (fgo_stream_args){{source, 0, 0, 0, 8, 8, 0x1902, 0x1406, PTR(gradient)}, {0}};
    CHECK(resource(resources, "glTextureSubImage2D", a, NULL) == FGO_OK);
    fgo_vk_guest_texture source_image = {0};
    CHECK(fgo_vk_guest_resources_texture(resources, source, &source_image) == FGO_OK &&
          read_depth(&env, &source_image, observed));
    for (unsigned i = 0; i < 64; ++i) CHECK(observed[i] == gradient[i]);
    CHECK(fgo_vk_guest_draws_execute(draws, resources, shaders, pipelines, &request) == FGO_OK);
    CHECK(read_depth(&env, &image, observed));
    for (unsigned row = 0; row < 8; ++row) {
        for (unsigned column = 0; column < 8; ++column) {
            unsigned i = row * 8 + column;
            if (observed[i] != gradient[i])
                fprintf(stderr, "Depth row identity (%u,%u): expected %.9g, observed %.9g\n",
                        row, column, (double)gradient[i], (double)observed[i]);
            CHECK(observed[i] == gradient[i]);
        }
    }
    CHECK(fgo_vk_guest_draws_stats(draws, &draw_stats) == FGO_OK &&
          draw_stats.submitted == 2 && draw_stats.completed == 2 &&
          draw_stats.uniform_buffers_created == draw_stats.uniform_buffers_released);
    /* A real third submission is retained after a reported fence timeout.
       First close also reports failure; neither may destroy its uniform data.
       Only the subsequent successful real queue wait proves completion. */
    report_fence_timeout = 1;
    CHECK(fgo_vk_guest_draws_execute(draws, resources, shaders, pipelines, &request) == FGO_UNAVAILABLE &&
          reported_fence_timeouts == 1 && !report_fence_timeout);
    CHECK(fgo_vk_guest_draws_stats(draws, &draw_stats) == FGO_OK && draw_stats.submitted == 3 &&
          draw_stats.completed == 2 && draw_stats.uniform_buffers_created > draw_stats.uniform_buffers_released);
    CHECK(fgo_vk_guest_draws_execute(draws, resources, shaders, pipelines, &request) == FGO_UNAVAILABLE);
    report_close_failure = 1;
    CHECK(fgo_vk_guest_draws_close_report(draws, &draw_stats) == FGO_DRIVER_ERROR &&
          reported_close_failures == 1 && !report_close_failure && draw_stats.completed == 2 &&
          draw_stats.uniform_buffers_created > draw_stats.uniform_buffers_released);
    CHECK(fgo_vk_guest_draws_close_report(draws, &draw_stats) == FGO_OK);
    draws = NULL;
    CHECK(draw_stats.submitted == 3 && draw_stats.completed == 3 &&
          draw_stats.uniform_buffers_created == draw_stats.uniform_buffers_released);
    fgo_vk_guest_pipeline_stats pipeline_stats={0};CHECK(fgo_vk_guest_pipelines_close_report(pipelines,&pipeline_stats)==FGO_OK);pipelines=NULL;
    CHECK(pipeline_stats.graphics_created>=2&&!pipeline_stats.live&&pipeline_stats.native_pipeline_handles_created==pipeline_stats.native_pipeline_handles_released&&pipeline_stats.descriptor_layouts_created==pipeline_stats.descriptor_layouts_released&&pipeline_stats.pipeline_layouts_created==pipeline_stats.pipeline_layouts_released&&pipeline_stats.caches_created==pipeline_stats.caches_released);
    fgo_vk_guest_resource_stats resource_stats={0};CHECK(fgo_vk_guest_resources_close_report(resources,&resource_stats)==FGO_OK);resources=NULL;
    CHECK(!resource_stats.textures_live&&!resource_stats.samplers_live&&!resource_stats.targets_live&&!resource_stats.pairs_resident&&resource_stats.images_allocated==resource_stats.images_released&&resource_stats.views_created==resource_stats.views_released&&resource_stats.native_samplers_created==resource_stats.native_samplers_released&&resource_stats.framebuffers_created==resource_stats.framebuffers_released&&resource_stats.device_memories_allocated==resource_stats.device_memories_released);
    fgo_vk_guest_shader_stats shader_stats={0};CHECK(fgo_vk_guest_shaders_close_report(shaders,&shader_stats)==FGO_OK);shaders=NULL;CHECK(shader_stats.compiled==2&&!shader_stats.modules_live&&shader_stats.modules_destroyed==2);
    unsigned discarded_checks=discarded_color_draw(&env,device,output);CHECK(discarded_checks);checks+=discarded_checks;
    CHECK(fgo_device_drain(device)==FGO_OK);fgo_device_destroy(device);device=NULL;result=0;
    printf("PASS: %u checks; FIXTURE owned Vulkan D32 row-identity draw, D32S8 clear plane readback, forwarded provider timeout/close retry completion; no game workload\n",checks);
failed:
    if(native_queue_unproven){fprintf(stderr,"Depth readback native completion unproven; device and referenced ownership retained\n");return 1;}
    if(draws){fgo_vk_guest_draw_stats stats={0};if(fgo_vk_guest_draws_close_report(draws,&stats)){fprintf(stderr,"Draw native completion unproven; ownership retained\n");return 1;}}
    if(pipelines&&fgo_vk_guest_pipelines_close(pipelines)){fprintf(stderr,"Pipeline ownership retained\n");return 1;}
    if(resources&&fgo_vk_guest_resources_close(resources)){fprintf(stderr,"Resource ownership retained\n");return 1;}
    if(shaders&&fgo_vk_guest_shaders_close(shaders)){fprintf(stderr,"Shader ownership retained\n");return 1;}
    if(device)fgo_device_destroy(device);return result;
}
