/* Owned Vulkan resource fixture. No game image, shader, asset or guest process.
   The readback oracle submits its own image-to-buffer copy and restores the
   queried layout, independently of the resource module's upload/copy paths. */
#include "guest_vk_resources.h"
#include "backend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"Vulkan resources line %d: %s\n",__LINE__,#x); goto failed; } ++checks; } while (0)
#define PTR(x) ((uint64_t)(uintptr_t)(x))
enum { GL_2D=0x0de1,GL_CUBE=0x8513,GL_RGBA8=0x8058,GL_RGBA=0x1908,
       GL_U8=0x1401,GL_D32S8=0x8cad,GL_D32=0x8cac,
       GL_MODE=0x90ea,GL_DEPTH=0x1902,GL_STENCIL=0x1901,
       GL_COLOR0=0x8ce0,GL_DEPTH_ATTACHMENT=0x8d00,GL_FRAMEBUFFER=0x8d40,
       GL_COMPLETE=0x8cd5,GL_NEAREST=0x2600,GL_CLAMP=0x812f };
static int native_queue_unproven;
static unsigned release_attempts,fail_buffer_release;
/* Owned provider failure, not a native hook: rejection consumes no reference. */
static fgo_status checked_release(void *user,fgo_device *device,fgo_id id) {
    (void)user;++release_attempts;
    if(fail_buffer_release){--fail_buffer_release;return FGO_IO_ERROR;}
    return fgo_resource_release(device,id);
}

static void diagnostic(void *user,uint32_t severity,const char *text) {
    (void)user; if (severity) fprintf(stderr,"Vulkan resource backend[%u]: %s\n",severity,text);
}
/* Successful resource dispatch must claim ownership of its command. */
static fgo_status command(fgo_vk_guest_resources *r,const char *name,
                          fgo_stream_args a,uint64_t *value) {
    uint32_t handled=0; uint64_t local=UINT64_C(0xfedcba9876543210);
    fgo_status status=fgo_vk_guest_resources_call(r,name,&a,&local,&handled);
    if (!handled) { fprintf(stderr,"resource command not handled: %s\n",name); return FGO_UNAVAILABLE; }
    if (value) *value=local;
    return status;
}

/* RGBA8 only: this is an independent pixel oracle, not a generic guest ABI. */
static int read_rgba(const fgo_vk_guest_environment *e,const fgo_vk_guest_texture *t,
                     uint32_t mip,uint32_t layer,uint8_t *out,size_t bytes) {
#define FN(name) PFN_vk##name name=(PFN_vk##name)e->get_device_proc(e->device,"vk" #name)
    FN(CreateBuffer);FN(DestroyBuffer);FN(GetBufferMemoryRequirements);
    FN(AllocateMemory);FN(FreeMemory);FN(BindBufferMemory);FN(MapMemory);FN(UnmapMemory);
    FN(CreateCommandPool);FN(DestroyCommandPool);FN(AllocateCommandBuffers);
    FN(BeginCommandBuffer);FN(EndCommandBuffer);FN(CmdPipelineBarrier);
    FN(CmdCopyImageToBuffer);FN(QueueSubmit);FN(QueueWaitIdle);
#undef FN
    if (!CreateBuffer||!DestroyBuffer||!GetBufferMemoryRequirements||!AllocateMemory||!FreeMemory||
        !BindBufferMemory||!MapMemory||!UnmapMemory||!CreateCommandPool||!DestroyCommandPool||
        !AllocateCommandBuffers||!BeginCommandBuffer||!EndCommandBuffer||!CmdPipelineBarrier||
        !CmdCopyImageToBuffer||!QueueSubmit||!QueueWaitIdle) return 0;
    if(mip>=t->levels||mip>=32||layer>=t->layers)return 0;
    uint32_t w=t->width>>mip,h=t->height>>mip; if(!w)w=1;if(!h)h=1;
    if (!t->image||t->format!=VK_FORMAT_R8G8B8A8_UNORM||
        t->aspect!=VK_IMAGE_ASPECT_COLOR_BIT||bytes!=(size_t)w*h*4||
        t->layout==VK_IMAGE_LAYOUT_UNDEFINED) return 0;
    VkBuffer buffer=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;
    VkCommandPool pool=VK_NULL_HANDLE;VkCommandBuffer cb=VK_NULL_HANDLE;
    int ok=0,submitted=0,completed=0;
    VkBufferCreateInfo bi={VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size=bytes;bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
    if(CreateBuffer(e->device,&bi,NULL,&buffer)!=VK_SUCCESS)goto done;
    VkMemoryRequirements req;GetBufferMemoryRequirements(e->device,buffer,&req);
    uint32_t type=UINT32_MAX;
    for(uint32_t i=0;i<e->memory.memoryTypeCount;i++)
        if((req.memoryTypeBits&(1u<<i))&&
           (e->memory.memoryTypes[i].propertyFlags&(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==
           (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)){type=i;break;}
    if(type==UINT32_MAX)goto done;
    VkMemoryAllocateInfo ma={VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ma.allocationSize=req.size;ma.memoryTypeIndex=type;
    if(AllocateMemory(e->device,&ma,NULL,&memory)!=VK_SUCCESS||BindBufferMemory(e->device,buffer,memory,0)!=VK_SUCCESS)goto done;
    VkCommandPoolCreateInfo pi={VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.queueFamilyIndex=e->queue_family;pi.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    if(CreateCommandPool(e->device,&pi,NULL,&pool)!=VK_SUCCESS)goto done;
    VkCommandBufferAllocateInfo ca={VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool=pool;ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ca.commandBufferCount=1;
    if(AllocateCommandBuffers(e->device,&ca,&cb)!=VK_SUCCESS)goto done;
    VkCommandBufferBeginInfo begin={VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(BeginCommandBuffer(cb,&begin)!=VK_SUCCESS)goto done;
    VkImageMemoryBarrier b={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;b.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    b.oldLayout=t->layout;b.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=t->image;
    b.subresourceRange=(VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT,mip,1,layer,1};
    CmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,NULL,0,NULL,1,&b);
    VkBufferImageCopy region={0};region.imageSubresource=(VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT,mip,layer,1};
    region.imageExtent=(VkExtent3D){w,h,1};
    CmdCopyImageToBuffer(cb,t->image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buffer,1,&region);
    b.srcAccessMask=VK_ACCESS_TRANSFER_READ_BIT;b.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;b.newLayout=t->layout;
    CmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,NULL,0,NULL,1,&b);
    VkBufferMemoryBarrier host={VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    host.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    host.buffer=buffer;host.size=bytes;
    CmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,NULL,1,&host,0,NULL);
    if(EndCommandBuffer(cb)!=VK_SUCCESS)goto done;
    VkSubmitInfo submit={VK_STRUCTURE_TYPE_SUBMIT_INFO};submit.commandBufferCount=1;submit.pCommandBuffers=&cb;
    if(QueueSubmit(e->queue,1,&submit,VK_NULL_HANDLE)!=VK_SUCCESS)goto done;
    submitted=1;if(QueueWaitIdle(e->queue)!=VK_SUCCESS){native_queue_unproven=1;goto done;}completed=1;
    void *mapped=NULL;if(MapMemory(e->device,memory,0,bytes,0,&mapped)!=VK_SUCCESS)goto done;
    memcpy(out,mapped,bytes);UnmapMemory(e->device,memory);ok=1;
done:
    /* A failed completion cannot prove these native resources are safe to free. */
    if(!submitted||completed){if(pool)DestroyCommandPool(e->device,pool,NULL);if(buffer)DestroyBuffer(e->device,buffer,NULL);if(memory)FreeMemory(e->device,memory,NULL);}
    return ok;
}

static fgo_status texture_name(fgo_vk_guest_resources *r,uint32_t target,uint32_t *id) {
    fgo_stream_args a={{target,1,PTR(id)},{0}};return command(r,"glCreateTextures",a,NULL);
}
static fgo_status storage(fgo_vk_guest_resources *r,uint32_t id,uint32_t levels,uint32_t format,uint32_t w,uint32_t h) {
    fgo_stream_args a={{id,levels,format,w,h},{0}};return command(r,"glTextureStorage2D",a,NULL);
}
static fgo_status parameter(fgo_vk_guest_resources *r,uint32_t id,uint32_t pname,uint32_t value) {
    fgo_stream_args a={{id,pname,value},{0}};return command(r,"glTextureParameteri",a,NULL);
}
static fgo_status upload(fgo_vk_guest_resources *r,uint32_t id,uint32_t mip,uint32_t w,uint32_t h,const void *bytes) {
    fgo_stream_args a={{id,mip,0,0,w,h,GL_RGBA,GL_U8,PTR(bytes)},{0}};
    return command(r,"glTextureSubImage2D",a,NULL);
}

int main(void) {
    unsigned checks=0;int result=1;fgo_device *device=NULL;fgo_vk_guest_resources *resources=NULL,*other=NULL;
    fgo_vk_guest_environment env={0};fgo_vk_guest_texture tex={0},view={0},base={0};
    fgo_vk_guest_resource_stats stats={0};
    fgo_id retained_buffer=0;
    uint32_t texture=0,copy=0,cube=0,depth_stencil=0,depth=0,aspect_view=0,sampler=0,target=0,depth_target=0,depth_array=0;
    uint8_t pixels[64],observed[64],mip1[16],last[4]={17,83,191,255};
    for(unsigned i=0;i<sizeof pixels;i++)pixels[i]=(uint8_t)(i*37u+11u);
    for(unsigned i=0;i<sizeof mip1;i++)mip1[i]=(uint8_t)(i*19u+7u);
    fgo_device_desc desc={64,64,4096,4096,NULL,NULL,{diagnostic,NULL}};
    CHECK(fgo_device_create(2,&desc,&device)==FGO_OK && device);
    CHECK(fgo_vk2_guest_environment(fgo_device_backend(device),&env)==FGO_OK);
    CHECK(env.version==1 && env.device && env.queue && env.physical && env.owner_thread(env.user));
    env.release_buffer=checked_release;
    CHECK(fgo_vk_guest_resources_open(&env,device,&resources)==FGO_OK && resources);
    {
        fgo_stream_args empty={0};uint32_t handled=99;uint64_t untouched=UINT64_C(0xfedcba9876543210);
        (void)fgo_vk_guest_resources_call(resources,"owned_unrecognized_command",&empty,&untouched,&handled);
        CHECK(!handled && untouched==UINT64_C(0xfedcba9876543210));
    }
    /* Invalid sizes/mip counts are tested before immutable storage exists,
       so failure cannot merely be a second-allocation rejection. */
    uint32_t rejected_texture=0;
    CHECK(texture_name(resources,GL_2D,&rejected_texture)==FGO_OK);
    CHECK(storage(resources,rejected_texture,1,GL_RGBA8,0,4)==FGO_INVALID);
    CHECK(storage(resources,rejected_texture,4,GL_RGBA8,4,4)==FGO_INVALID);
    CHECK(storage(resources,rejected_texture,1,GL_RGBA8,UINT32_MAX,4)!=FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,rejected_texture,&tex)!=FGO_OK);
    CHECK(storage(resources,rejected_texture,1,GL_RGBA8,4,4)==FGO_OK);
    fgo_stream_args deleted={{1,PTR(&rejected_texture)},{0}};
    CHECK(command(resources,"glDeleteTextures",deleted,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,rejected_texture,&tex)!=FGO_OK);

    /* A fresh 2D object owns one real image with three independently uploaded mips. */
    CHECK(texture_name(resources,GL_2D,&texture)==FGO_OK && texture);
    /* The stack DWORD's unrelated upper half is not part of GLsizei. */
    fgo_stream_args a={{texture,3,GL_RGBA8,4,UINT64_C(0x100000004)},{0}};
    CHECK(command(resources,"glTextureStorage2D",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,texture,&tex)==FGO_OK && tex.image && tex.view &&
          tex.format==VK_FORMAT_R8G8B8A8_UNORM && tex.width==4 && tex.height==4 && tex.depth==1 && tex.levels==3 && tex.layers==1);
    CHECK(upload(resources,texture,0,4,4,pixels)==FGO_OK);
    CHECK(upload(resources,texture,1,2,2,mip1)==FGO_OK);
    CHECK(upload(resources,texture,2,1,1,last)==FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,texture,&tex)==FGO_OK);
    CHECK(read_rgba(&env,&tex,0,0,observed,sizeof pixels) && !memcmp(pixels,observed,sizeof pixels));
    CHECK(read_rgba(&env,&tex,1,0,observed,sizeof mip1) && !memcmp(mip1,observed,sizeof mip1));
    CHECK(read_rgba(&env,&tex,2,0,observed,sizeof last) && !memcmp(last,observed,sizeof last));

    /* An actual image copy must reproduce every owned texel, not just counters. */
    CHECK(texture_name(resources,GL_2D,&copy)==FGO_OK && copy!=texture);
    CHECK(storage(resources,copy,1,GL_RGBA8,4,4)==FGO_OK);
    a=(fgo_stream_args){{texture,GL_2D,0,0,0,0,copy,GL_2D,0,0,0,0,4,4,1},{0}};
    CHECK(command(resources,"glCopyImageSubData",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,copy,&tex)==FGO_OK);
    CHECK(read_rgba(&env,&tex,0,0,observed,sizeof pixels) && !memcmp(pixels,observed,sizeof pixels));
    const uint8_t clear[4]={29,71,113,255};
    a=(fgo_stream_args){{copy,0,GL_RGBA,GL_U8,PTR(clear)},{0}};
    CHECK(command(resources,"glClearTexImage",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,copy,&tex)==FGO_OK);
    CHECK(read_rgba(&env,&tex,0,0,observed,sizeof pixels));
    for(unsigned i=0;i<16;i++)CHECK(!memcmp(observed+i*4,clear,4));

    /* Cube face uploads use six distinct patterns; mips retain actual native extent. */
    CHECK(texture_name(resources,GL_CUBE,&cube)==FGO_OK);
    CHECK(storage(resources,cube,2,GL_RGBA8,4,4)==FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,cube,&tex)==FGO_OK && tex.image && tex.view && tex.layers==6 && tex.levels==2 && tex.target==GL_CUBE);
    for(uint32_t face=0;face<6;face++) {
        for(unsigned i=0;i<64;i++)pixels[i]=(uint8_t)(face*29u+i*13u+3u);
        a=(fgo_stream_args){{cube,0,0,0,face,4,4,1,GL_RGBA,GL_U8,PTR(pixels)},{0}};
        CHECK(command(resources,"glTextureSubImage3D",a,NULL)==FGO_OK);
        CHECK(fgo_vk_guest_resources_texture(resources,cube,&tex)==FGO_OK);
        CHECK(read_rgba(&env,&tex,0,face,observed,sizeof pixels) && !memcmp(pixels,observed,sizeof pixels));
    }

    /* View aspect is independent state; changing either object must not change the other. */
    CHECK(texture_name(resources,GL_2D,&depth_stencil)==FGO_OK);
    CHECK(storage(resources,depth_stencil,1,GL_D32S8,4,4)==FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,depth_stencil,&base)==FGO_OK && base.aspect==VK_IMAGE_ASPECT_DEPTH_BIT);
    a=(fgo_stream_args){{1,PTR(&aspect_view)},{0}};
    CHECK(command(resources,"glGenTextures",a,NULL)==FGO_OK && aspect_view);
    a=(fgo_stream_args){{aspect_view,GL_2D,depth_stencil,GL_D32S8,0,1,0,1},{0}};
    CHECK(command(resources,"glTextureView",a,NULL)==FGO_OK);
    CHECK(parameter(resources,aspect_view,GL_MODE,GL_STENCIL)==FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,aspect_view,&view)==FGO_OK && view.image==base.image && view.view!=base.view && view.aspect==VK_IMAGE_ASPECT_STENCIL_BIT);
    CHECK(fgo_vk_guest_resources_texture(resources,depth_stencil,&base)==FGO_OK && base.aspect==VK_IMAGE_ASPECT_DEPTH_BIT);
    CHECK(parameter(resources,depth_stencil,GL_MODE,GL_STENCIL)==FGO_OK);
    CHECK(parameter(resources,aspect_view,GL_MODE,GL_DEPTH)==FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,depth_stencil,&base)==FGO_OK && base.aspect==VK_IMAGE_ASPECT_STENCIL_BIT);
    CHECK(fgo_vk_guest_resources_texture(resources,aspect_view,&view)==FGO_OK && view.aspect==VK_IMAGE_ASPECT_DEPTH_BIT && view.image==base.image);

    a=(fgo_stream_args){{1,PTR(&sampler)},{0}};
    CHECK(command(resources,"glCreateSamplers",a,NULL)==FGO_OK && sampler);
    const uint32_t sampler_params[][2]={{0x2801,GL_NEAREST},{0x2800,GL_NEAREST},{0x2802,GL_CLAMP},{0x2803,GL_CLAMP},{0x8072,GL_CLAMP},{0x884c,0}};
    for(unsigned i=0;i<sizeof sampler_params/sizeof *sampler_params;i++) {
        a=(fgo_stream_args){{sampler,sampler_params[i][0],sampler_params[i][1]},{0}};
        CHECK(command(resources,"glSamplerParameteri",a,NULL)==FGO_OK);
    }
    VkSampler native_sampler=VK_NULL_HANDLE;
    CHECK(fgo_vk_guest_resources_sampler(resources,sampler,&native_sampler)==FGO_OK && native_sampler);
    VkSampler expected_sampler=native_sampler;
    CHECK(fgo_vk_guest_resources_texture(resources,copy,&tex)==FGO_OK);
    VkImage expected_image=tex.image;

    /* Combined texture/sampler tokens are opaque full64 tuples, not GPU addresses.
       Lookup is gated by residency and cannot accept another service's generation. */
    uint64_t token=0,again=0,cube_token=0;uint32_t descriptor_slot=UINT32_MAX;
    a=(fgo_stream_args){{copy,sampler},{0}};
    CHECK(command(resources,"glGetTextureSamplerHandleNV",a,&token)==FGO_OK && token);
    CHECK(command(resources,"glGetTextureSamplerHandleNV",a,&again)==FGO_OK && again==token);
    CHECK(fgo_vk_guest_resources_handle(resources,token,&tex,&native_sampler,&descriptor_slot)!=FGO_OK);
    a=(fgo_stream_args){{token},{0}};
    CHECK(command(resources,"glMakeTextureHandleResidentNV",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_resources_handle(resources,token,&tex,&native_sampler,&descriptor_slot)==FGO_OK &&
          tex.image==expected_image && tex.view && native_sampler==expected_sampler && descriptor_slot!=UINT32_MAX);
    CHECK(command(resources,"glMakeTextureHandleResidentNV",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_resources_stats(resources,&stats)==FGO_OK && stats.pairs_resident==1);
    CHECK(command(resources,"glMakeTextureHandleNonResidentNV",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_resources_handle(resources,token,&tex,&native_sampler,&descriptor_slot)!=FGO_OK);
    a=(fgo_stream_args){{cube,sampler},{0}};
    CHECK(command(resources,"glGetTextureSamplerHandleNV",a,&cube_token)==FGO_OK && cube_token && cube_token!=token);
    a=(fgo_stream_args){{cube_token},{0}};
    CHECK(command(resources,"glMakeTextureHandleResidentNV",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_resources_handle(resources,cube_token,&tex,&native_sampler,&descriptor_slot)==FGO_OK && tex.target==GL_CUBE);
    CHECK(fgo_vk_guest_resources_open(&env,device,&other)==FGO_OK);
    uint32_t other_texture=0,other_sampler=0;uint64_t other_token=0;
    CHECK(texture_name(other,GL_2D,&other_texture)==FGO_OK);
    CHECK(storage(other,other_texture,1,GL_RGBA8,1,1)==FGO_OK);
    a=(fgo_stream_args){{1,PTR(&other_sampler)},{0}};
    CHECK(command(other,"glCreateSamplers",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{other_texture,other_sampler},{0}};
    CHECK(command(other,"glGetTextureSamplerHandleNV",a,&other_token)==FGO_OK && other_token!=token && other_token!=cube_token);
    CHECK(fgo_vk_guest_resources_handle(other,cube_token,&tex,&native_sampler,&descriptor_slot)!=FGO_OK);
    a=(fgo_stream_args){{cube_token},{0}};
    CHECK(command(other,"glMakeTextureHandleResidentNV",a,NULL)!=FGO_OK);
    fgo_vk_guest_resource_stats other_closed={0};
    CHECK(fgo_vk_guest_resources_close_report(other,&other_closed)==FGO_OK);other=NULL;
    CHECK(!other_closed.textures_live && !other_closed.samplers_live && !other_closed.pairs_resident &&
          other_closed.images_allocated==other_closed.images_released && other_closed.views_created==other_closed.views_released &&
          other_closed.native_samplers_created==other_closed.native_samplers_released &&
          other_closed.device_memories_allocated==other_closed.device_memories_released);

    CHECK(texture_name(resources,GL_2D,&depth)==FGO_OK);
    CHECK(storage(resources,depth,1,GL_D32,4,4)==FGO_OK);
    /* Actual c0b5f0 ordering: depth-only completeness is checked while the
       default logical draw location still selects absent COLOR_ATTACHMENT0.
       The Vulkan pass preserves that location as ATTACHMENT_UNUSED. */
    CHECK(texture_name(resources,0x8c1a,&depth_array)==FGO_OK);
    a=(fgo_stream_args){{depth_array,1,GL_D32,4,4,32},{0}};
    CHECK(command(resources,"glTextureStorage3D",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{1,PTR(&depth_target)},{0}};
    CHECK(command(resources,"glCreateFramebuffers",a,NULL)==FGO_OK && depth_target);
    a=(fgo_stream_args){{depth_target,GL_DEPTH_ATTACHMENT,depth_array,0},{0}};
    CHECK(command(resources,"glNamedFramebufferTexture",a,NULL)==FGO_OK);
    uint64_t depth_complete=0;a=(fgo_stream_args){{depth_target,GL_FRAMEBUFFER},{0}};
    CHECK(command(resources,"glCheckNamedFramebufferStatus",a,&depth_complete)==FGO_OK && depth_complete==GL_COMPLETE);
    fgo_vk_guest_target depth_fb={0};
    CHECK(fgo_vk_guest_resources_target(resources,depth_target,&depth_fb)==FGO_OK && depth_fb.render_pass &&
          depth_fb.framebuffer && depth_fb.width==4 && depth_fb.height==4 && depth_fb.layers==32 &&
          depth_fb.color_count==1 && depth_fb.has_depth);
    a=(fgo_stream_args){{1,PTR(&target)},{0}};
    CHECK(command(resources,"glCreateFramebuffers",a,NULL)==FGO_OK && target);
    a=(fgo_stream_args){{target,GL_COLOR0,copy,0},{0}};
    CHECK(command(resources,"glNamedFramebufferTexture",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{target,GL_DEPTH_ATTACHMENT,depth,0},{0}};
    CHECK(command(resources,"glNamedFramebufferTexture",a,NULL)==FGO_OK);
    uint32_t draw_buffer=GL_COLOR0;a=(fgo_stream_args){{target,1,PTR(&draw_buffer)},{0}};
    CHECK(command(resources,"glNamedFramebufferDrawBuffers",a,NULL)==FGO_OK);
    uint64_t complete=0;a=(fgo_stream_args){{target,GL_FRAMEBUFFER},{0}};
    CHECK(command(resources,"glCheckNamedFramebufferStatus",a,&complete)==FGO_OK && complete==GL_COMPLETE);
    fgo_vk_guest_target fb={0};
    CHECK(fgo_vk_guest_resources_target(resources,target,&fb)==FGO_OK && fb.render_pass && fb.framebuffer && fb.width==4 && fb.height==4 && fb.layers==1 && fb.color_count==1 && fb.has_depth);

    /* Invalid metadata must leave an existing image and its pixels intact. */
    CHECK(storage(resources,copy,1,GL_RGBA8,0,4)!=FGO_OK);
    a=(fgo_stream_args){{copy,0,3,0,2,4,GL_RGBA,GL_U8,PTR(pixels)},{0}};
    CHECK(command(resources,"glTextureSubImage2D",a,NULL)!=FGO_OK);
    CHECK(upload(resources,copy,1,1,1,last)!=FGO_OK);
    CHECK(parameter(resources,aspect_view,GL_MODE,UINT32_MAX)!=FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,UINT32_MAX,&tex)!=FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,copy,&tex)==FGO_OK && tex.width==4 && tex.height==4);
    /* Same four bytes per pixel is insufficient for RED/FLOAT -> RGBA8.
       Unsupported conversion must not write a bit pattern into the image. */
    float unrelated_pixels[16];for(unsigned i=0;i<16;++i)unrelated_pixels[i]=0.25f;
    a=(fgo_stream_args){{copy,0,0,0,4,4,0x1903,0x1406,PTR(unrelated_pixels)},{0}};
    CHECK(command(resources,"glTextureSubImage2D",a,NULL)==FGO_UNAVAILABLE);
    CHECK(read_rgba(&env,&tex,0,0,observed,sizeof observed));
    for(unsigned i=0;i<16;i++)CHECK(!memcmp(observed+i*4,clear,4));
    float framebuffer_color[4]={0.25f,0.5f,0.75f,1.0f};const uint8_t low_color[4]={63,127,191,255},high_color[4]={64,128,192,255};
    CHECK(fgo_vk_guest_resources_clear_target(resources,target,0x1800,0,framebuffer_color,0)==FGO_OK);
    /* Vulkan fixed-point conversion permits either adjacent integer; nearest is recommended, not required. https://docs.vulkan.org/spec/latest/chapters/fundamentals.html#fundamentals-fpfixedconv */
    CHECK(read_rgba(&env,&tex,0,0,observed,sizeof observed));for(unsigned i=0;i<16;i++)for(unsigned c=0;c<4;c++)CHECK(observed[i*4+c]>=low_color[c]&&observed[i*4+c]<=high_color[c]);
    CHECK(fgo_vk_guest_resources_clear_target(resources,target,0x1800,1,framebuffer_color,0)==FGO_INVALID);
    CHECK(fgo_vk_guest_resources_clear_target(resources,depth_target,0x1800,0,framebuffer_color,0)==FGO_OK); /* Actual selected UNUSED slot discards the clear. */
    CHECK(fgo_vk_guest_resources_stats(resources,&stats)==FGO_OK && stats.images_allocated>=5 && stats.textures_live>=6 &&
          stats.samplers_live==1 && stats.targets_live==2 && stats.depth_targets==2 && stats.uploads>=9 && stats.copies>=1 && stats.clears>=1);

    /* Default color storage has real native ownership but no texture name,
       invented default depth/stencil buffer, draw, or presentation contract. */
    CHECK(env.surface_width==64 && env.surface_height==64 &&
          env.surface_color_format==VK_FORMAT_R8G8B8A8_UNORM);
    fgo_vk_guest_texture default_image={0};
    CHECK(fgo_vk_guest_resources_default_color(resources,&default_image)==FGO_UNAVAILABLE);
    CHECK(fgo_vk_guest_resources_clear_default(resources,0x4100,15,0,framebuffer_color)==FGO_UNAVAILABLE);
    CHECK(fgo_vk_guest_resources_clear_default(resources,0x4000,7,0,framebuffer_color)==FGO_UNAVAILABLE);
    CHECK(fgo_vk_guest_resources_clear_default(resources,0x4000,15,1,framebuffer_color)==FGO_UNAVAILABLE);
    float invalid_color[4]={NAN,0,0,1};
    CHECK(fgo_vk_guest_resources_clear_default(resources,0x4000,15,0,invalid_color)==FGO_UNAVAILABLE);
    CHECK(fgo_vk_guest_resources_stats(resources,&stats)==FGO_OK && !stats.default_color_created);
    float zero_color[4]={0,0,0,0};uint8_t default_pixels[64*64*4];
    CHECK(fgo_vk_guest_resources_clear_default(resources,0x4000,15,0,zero_color)==FGO_OK);
    CHECK(fgo_vk_guest_resources_default_color(resources,&default_image)==FGO_OK &&
          default_image.image && default_image.view && default_image.width==64 && default_image.height==64 &&
          default_image.format==VK_FORMAT_R8G8B8A8_UNORM && default_image.aspect==VK_IMAGE_ASPECT_COLOR_BIT &&
          !default_image.target && !default_image.default_sampler);
    CHECK(read_rgba(&env,&default_image,0,0,default_pixels,sizeof default_pixels));
    CHECK(!memcmp(default_pixels,(uint8_t[64*64*4]){0},sizeof default_pixels));
    VkImage default_identity=default_image.image;
    CHECK(fgo_vk_guest_resources_clear_default(resources,0x4000,15,0,framebuffer_color)==FGO_OK);
    CHECK(fgo_vk_guest_resources_default_color(resources,&default_image)==FGO_OK && default_image.image==default_identity);
    CHECK(read_rgba(&env,&default_image,0,0,default_pixels,sizeof default_pixels));
    int default_color_matches=1;
    for(unsigned i=0;i<64*64;i++)for(unsigned c=0;c<4;c++)
        if(default_pixels[i*4+c]<low_color[c]||default_pixels[i*4+c]>high_color[c])default_color_matches=0;
    CHECK(default_color_matches);
    CHECK(fgo_vk_guest_resources_clear_default(resources,0x100,15,0,zero_color)==FGO_UNAVAILABLE);
    CHECK(fgo_vk_guest_resources_clear_default(resources,0,15,0,zero_color)==FGO_UNAVAILABLE);
    CHECK(read_rgba(&env,&default_image,0,0,default_pixels,sizeof default_pixels));
    default_color_matches=1;
    for(unsigned i=0;i<64*64;i++)for(unsigned c=0;c<4;c++)
        if(default_pixels[i*4+c]<low_color[c]||default_pixels[i*4+c]>high_color[c])default_color_matches=0;
    CHECK(default_color_matches);
    CHECK(fgo_vk_guest_resources_stats(resources,&stats)==FGO_OK && stats.default_color_created==1 &&
          !stats.default_color_released && stats.default_color_clears==2);

    /* Real texel-buffer view retains its core buffer after the caller releases
       its reference. Failure of the owned last-release provider leaves that
       native view and retained buffer intact until a checked close retry. */
    fgo_buffer_desc buffer_desc={64,FGO_BUFFER_USAGE_STORAGE,1};
    CHECK(fgo_buffer_create(device,&buffer_desc,&retained_buffer)==FGO_OK && retained_buffer);
    CHECK(fgo_buffer_write(device,retained_buffer,0,pixels,sizeof pixels)==FGO_OK);
    uint32_t texel_texture=0;
    CHECK(texture_name(resources,0x8c2a,&texel_texture)==FGO_OK);
    a=(fgo_stream_args){{texel_texture,0x8235,retained_buffer},{0}};
    CHECK(command(resources,"glTextureBuffer",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_resources_texture(resources,texel_texture,&tex)==FGO_OK && tex.buffer_view && !tex.image && tex.format==VK_FORMAT_R32_SINT);
    CHECK(fgo_resource_release(device,retained_buffer)==FGO_OK);

    /* Close deliberately owns live base/view/target relationships and idle native objects. */
    fgo_vk_guest_resource_stats closed={0};
    fail_buffer_release=1;
    CHECK(fgo_vk_guest_resources_close_report(resources,&closed)==FGO_IO_ERROR);
    CHECK(release_attempts==1 && closed.buffer_views_created==1 && !closed.buffer_views_released &&
          closed.textures_live==1 && !closed.targets_live && !closed.pairs_resident);
    CHECK(closed.default_color_created==1 && closed.default_color_released==1 && closed.default_color_clears==2);
    fgo_buffer_info retained_info={0};
    CHECK(fgo_buffer_get_info(device,retained_buffer,&retained_info)==FGO_OK && retained_info.bytes==64);
    CHECK(fgo_buffer_read(device,retained_buffer,0,observed,sizeof observed)==FGO_OK && !memcmp(pixels,observed,sizeof pixels));
    a=(fgo_stream_args){{texel_texture,0x2801,GL_NEAREST},{0}};
    CHECK(command(resources,"glTextureParameteri",a,NULL)==FGO_UNAVAILABLE);
    CHECK(fgo_vk_guest_resources_texture(resources,texel_texture,&tex)==FGO_UNAVAILABLE);
    CHECK(fgo_vk_guest_resources_handle(resources,token,&tex,&native_sampler,&descriptor_slot)==FGO_UNAVAILABLE);
    CHECK(fgo_vk_guest_resources_close_report(resources,&closed)==FGO_OK);resources=NULL;
    CHECK(release_attempts==2 && closed.buffer_views_created==closed.buffer_views_released && closed.buffer_views_released==1);
    CHECK(closed.default_color_created==1 && closed.default_color_released==1);
    CHECK(!closed.textures_live && !closed.samplers_live && !closed.targets_live && !closed.pairs_resident &&
          closed.images_allocated==closed.images_released && closed.views_created==closed.views_released &&
          closed.native_samplers_created==closed.native_samplers_released && closed.framebuffers_created==closed.framebuffers_released &&
          closed.device_memories_allocated==closed.device_memories_released);
    CHECK(fgo_device_drain(device)==FGO_OK);fgo_device_destroy(device);device=NULL;
    result=0;printf("PASS: %u checks; actual Vulkan owned mips/cube faces/upload/copy/clear readback, independent depth/stencil views, native sampler/FBO; no guest shader or game execution\n",checks);
failed:
    if(native_queue_unproven){fprintf(stderr,"Vulkan test queue completion unproven; device/resource ownership retained\n");return 1;}
    if(other && fgo_vk_guest_resources_close(other)!=FGO_OK) {
        fprintf(stderr,"Second Vulkan resource ownership retained after failed close\n");return 1;
    }
    if(resources && fgo_vk_guest_resources_close(resources)!=FGO_OK) {
        fprintf(stderr,"Vulkan resource ownership retained after failed close\n");return 1;
    }
    if(device)fgo_device_destroy(device);
    return result;
}
