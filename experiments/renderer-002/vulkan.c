/* Owned semantic experiment: logical IDs become descriptors, never guest GPU addresses. */
#include "backend.h"
#include "window_win32.h"
#define VK_USE_PLATFORM_WIN32_KHR 1
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "guest_vk_resources.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef FGO_SHADER_DIR
#define FGO_SHADER_DIR "shaders"
#endif
#define INSTANCE_FUNCTIONS(X) \
 X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceQueueFamilyProperties) \
 X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceFormatProperties) X(GetPhysicalDeviceProperties) \
 X(GetPhysicalDeviceSurfaceSupportKHR) X(GetPhysicalDeviceSurfaceCapabilitiesKHR) \
 X(GetPhysicalDeviceSurfaceFormatsKHR) X(CreateWin32SurfaceKHR) X(DestroySurfaceKHR) \
 X(CreateDevice) X(GetDeviceProcAddr)
#define DEVICE_FUNCTIONS(X) \
 X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle) \
 X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR) \
 X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) \
 X(BeginCommandBuffer) X(EndCommandBuffer) X(QueueSubmit) \
 X(CreateFence) X(DestroyFence) X(WaitForFences) X(GetFenceStatus) X(ResetFences) \
 X(CreateSemaphore) X(DestroySemaphore) \
 X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) \
 X(AllocateMemory) X(FreeMemory) X(MapMemory) X(UnmapMemory) X(FlushMappedMemoryRanges) X(InvalidateMappedMemoryRanges) \
 X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) \
 X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler) \
 X(CreateRenderPass) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) \
 X(CreateShaderModule) X(DestroyShaderModule) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
 X(CreateGraphicsPipelines) X(DestroyPipeline) \
 X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreateDescriptorPool) \
 X(DestroyDescriptorPool) X(ResetDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdBlitImage) \
 X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdBindVertexBuffers) \
 X(CmdBindIndexBuffer) X(CmdBindDescriptorSets) X(CmdSetViewport) X(CmdSetScissor) X(CmdDrawIndexed)
typedef struct {
 PFN_vkGetInstanceProcAddr GetInstanceProcAddr; PFN_vkCreateInstance CreateInstance;
 /* Optional: Vulkan 1.2 buffer device addresses back the portable resource address capability. */
 PFN_vkGetPhysicalDeviceFeatures2 GetPhysicalDeviceFeatures2; PFN_vkGetBufferDeviceAddress GetBufferDeviceAddress;
#define DECLARE(name) PFN_vk##name name;
 INSTANCE_FUNCTIONS(DECLARE) DEVICE_FUNCTIONS(DECLARE)
#undef DECLARE
} vk_functions;
typedef struct { VkBuffer handle; VkDeviceMemory memory; void *mapped; uint64_t bytes; uint32_t addressable; } vk_buffer;
typedef struct { VkImage handle; VkDeviceMemory memory; VkImageView view; VkImageLayout layout; VkImageAspectFlags aspect; } vk_image;
typedef struct { vk_image color,depth; VkFramebuffer framebuffer; uint32_t width,height,target; } vk_texture;
typedef struct { VkSampler handle; } vk_sampler;
typedef struct {
 VkCommandPool pool; VkCommandBuffer command; VkFence fence; VkSemaphore acquired;
 VkDescriptorPool descriptors; vk_buffer readback; uint32_t submitted;
} vk_slot;
typedef struct {
 fgo_diagnostics log; fgo_window window; DWORD owner; uint32_t surface_close_requested; HMODULE library; vk_functions fn;
 VkInstance instance; VkPhysicalDevice physical; VkPhysicalDeviceMemoryProperties memory;
 VkSurfaceKHR surface; VkDevice device; VkQueue queue; uint32_t queue_family,timestamp_valid_bits,width,height;
 VkSwapchainKHR swapchain; VkExtent2D swap_extent; VkImage *swap_images; uint32_t swap_count;
 VkPresentModeKHR selected_present_mode;
 VkSurfaceTransformFlagBitsKHR swap_transform;uint32_t guest_present_failed;
 VkSemaphore *present_ready; VkImageLayout *swap_layouts;
 vk_slot slots[FGO_FRAME_SLOTS]; vk_buffer vertices,uniforms; uint64_t vertex_segment,uniform_segment;
 VkRenderPass render_pass; VkDescriptorSetLayout descriptor_layout; VkPipelineLayout pipeline_layout;
 VkShaderModule vertex_shader,fragment_shader; VkPipeline pipelines[16];
 uint32_t device_address;
 VkPhysicalDeviceFeatures enabled_features;
 VkPhysicalDeviceVulkan11Features enabled_features11;
 VkPhysicalDeviceVulkan12Features enabled_features12;
} vk_context;
#define FN(c,name) ((c)->fn.name)
static fgo_status result(vk_context *c,VkResult r,const char *operation) {
 if(r==VK_SUCCESS) return FGO_OK;
 char message[256]; snprintf(message,sizeof(message),"Vulkan %s failed: VkResult=%d",operation,(int)r);
 fgo_log(c->log,2,message); return FGO_DRIVER_ERROR;
}
static fgo_status unsupported(vk_context *c,const char *message) { fgo_log(c->log,2,message); return FGO_UNAVAILABLE; }
#define TRY(c,name,...) do { fgo_status status_=result(c,FN(c,name)(__VA_ARGS__),"vk" #name); if(status_) return status_; } while(0)
static fgo_status allocate_flags(vk_context *c,VkMemoryRequirements req,VkMemoryPropertyFlags flags,VkMemoryAllocateFlags allocation,VkDeviceMemory *out) {
 uint32_t type;
 for(type=0;type<c->memory.memoryTypeCount;++type)
  if((req.memoryTypeBits&(1u<<type)) && (c->memory.memoryTypes[type].propertyFlags&flags)==flags) break;
 if(type==c->memory.memoryTypeCount) return unsupported(c,"Required Vulkan memory type unavailable");
 VkMemoryAllocateInfo info={0}; info.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO; info.allocationSize=req.size; info.memoryTypeIndex=type;
 VkMemoryAllocateFlagsInfo extra={0}; extra.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO; extra.flags=allocation;
 if(allocation) info.pNext=&extra;
 TRY(c,AllocateMemory,c->device,&info,NULL,out); return FGO_OK;
}
static fgo_status allocate(vk_context *c,VkMemoryRequirements req,VkMemoryPropertyFlags flags,VkDeviceMemory *out) { return allocate_flags(c,req,flags,0,out); }
static void free_buffer(vk_context *c,vk_buffer *b) {
 if(b->mapped) FN(c,UnmapMemory)(c->device,b->memory);
 if(b->handle) FN(c,DestroyBuffer)(c->device,b->handle,NULL);
 if(b->memory) FN(c,FreeMemory)(c->device,b->memory,NULL);
 memset(b,0,sizeof(*b));
}
static fgo_status make_buffer(vk_context *c,uint64_t bytes,VkBufferUsageFlags usage,vk_buffer *b) {
 VkBufferCreateInfo info={0}; info.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; info.size=bytes; info.usage=usage; info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
 TRY(c,CreateBuffer,c->device,&info,NULL,&b->handle);
 VkMemoryRequirements req; FN(c,GetBufferMemoryRequirements)(c->device,b->handle,&req);
 b->addressable=(usage&VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)!=0;
 fgo_status status=allocate_flags(c,req,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,b->addressable?VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT:0,&b->memory); if(status) return status;
 TRY(c,BindBufferMemory,c->device,b->handle,b->memory,0);
 TRY(c,MapMemory,c->device,b->memory,0,VK_WHOLE_SIZE,0,&b->mapped); b->bytes=bytes; return FGO_OK;
}
static fgo_status persistent_buffer(void *p,const fgo_buffer_desc *desc,void **out) {
 vk_context *c=p;if(GetCurrentThreadId()!=c->owner || !desc || !out || !desc->bytes)return FGO_INVALID;*out=NULL;
 if(!desc->cpu_visible)return FGO_UNAVAILABLE;
 VkBufferUsageFlags usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
 if(desc->usage&FGO_BUFFER_USAGE_VERTEX)usage|=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
 if(desc->usage&FGO_BUFFER_USAGE_INDEX)usage|=VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
 if(desc->usage&FGO_BUFFER_USAGE_UNIFORM)usage|=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
 if(desc->usage&FGO_BUFFER_USAGE_STORAGE)usage|=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT;
 if(desc->usage&FGO_BUFFER_USAGE_ADDRESSABLE){if(!c->device_address)return unsupported(c,"Vulkan bufferDeviceAddress unavailable: no native resource address");usage|=VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;}
 vk_buffer *buffer=calloc(1,sizeof *buffer);if(!buffer)return FGO_UNAVAILABLE;
 fgo_status status=make_buffer(c,desc->bytes,usage,buffer);
 if(status){free_buffer(c,buffer);free(buffer);return status;}*out=buffer;return FGO_OK;
}
static fgo_status persistent_map(void *p,void *payload,uint64_t offset,uint64_t bytes,void **out) {
 vk_context *c=p;vk_buffer *b=payload;if(GetCurrentThreadId()!=c->owner || !b || !out || !bytes || offset>b->bytes || bytes>b->bytes-offset)return FGO_INVALID;
 *out=(uint8_t*)b->mapped+offset;return FGO_OK;
}
static fgo_status persistent_flush(void *p,void *payload,uint64_t offset,uint64_t bytes) {
 vk_context *c=p;vk_buffer *b=payload;if(GetCurrentThreadId()!=c->owner || !b || !bytes || offset>b->bytes || bytes>b->bytes-offset)return FGO_INVALID;
 VkMappedMemoryRange range={0};range.sType=VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;range.memory=b->memory;range.size=VK_WHOLE_SIZE;
 return result(c,FN(c,FlushMappedMemoryRanges)(c->device,1,&range),"coherent persistent buffer flush");
}
static fgo_status persistent_read(void *p,void *payload,uint64_t offset,void *out,uint64_t bytes) {
 vk_context *c=p;vk_buffer *b=payload;if(GetCurrentThreadId()!=c->owner || !b || !out || !bytes || offset>b->bytes || bytes>b->bytes-offset)return FGO_INVALID;
 VkMappedMemoryRange range={0};range.sType=VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;range.memory=b->memory;range.size=VK_WHOLE_SIZE;
 fgo_status status=result(c,FN(c,InvalidateMappedMemoryRanges)(c->device,1,&range),"persistent buffer readback invalidate");if(status)return status;
 memcpy(out,(uint8_t*)b->mapped+offset,(size_t)bytes);return FGO_OK;
}
static fgo_status persistent_write(void *p,void *payload,uint64_t offset,const void *in,uint64_t bytes) {
 void *mapped=NULL;fgo_status status=persistent_map(p,payload,offset,bytes,&mapped);if(status)return status;
 memcpy(mapped,in,(size_t)bytes);return persistent_flush(p,payload,offset,bytes);
}
static fgo_status persistent_address(void *p,void *payload,uint64_t *out) {
 vk_context *c=p;vk_buffer *b=payload;if(GetCurrentThreadId()!=c->owner || !b || !out)return FGO_INVALID;
 if(!c->device_address || !b->addressable)return FGO_UNAVAILABLE;
 VkBufferDeviceAddressInfo info={0};info.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;info.buffer=b->handle;
 *out=FN(c,GetBufferDeviceAddress)(c->device,&info);return *out?FGO_OK:FGO_DRIVER_ERROR;
}
static fgo_status persistent_resident(void *p,void *payload,uint32_t access) {
 /* Bound device memory is permanently GPU-visible; residency is bookkeeping in the core. */
 vk_context *c=p;vk_buffer *b=payload;(void)access;if(GetCurrentThreadId()!=c->owner || !b)return FGO_INVALID;
 return c->device_address && b->addressable?FGO_OK:FGO_UNAVAILABLE;
}
static void free_image(vk_context *c,vk_image *i) {
 if(i->view) FN(c,DestroyImageView)(c->device,i->view,NULL);
 if(i->handle) FN(c,DestroyImage)(c->device,i->handle,NULL);
 if(i->memory) FN(c,FreeMemory)(c->device,i->memory,NULL);
 memset(i,0,sizeof(*i));
}
static fgo_status make_image(vk_context *c,uint32_t width,uint32_t height,VkFormat format,VkImageUsageFlags usage,VkImageAspectFlags aspect,vk_image *out) {
 VkImageCreateInfo info={0}; info.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO; info.imageType=VK_IMAGE_TYPE_2D; info.format=format;
 info.extent=(VkExtent3D){width,height,1}; info.mipLevels=1; info.arrayLayers=1; info.samples=VK_SAMPLE_COUNT_1_BIT;
 info.tiling=VK_IMAGE_TILING_OPTIMAL; info.usage=usage; info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
 TRY(c,CreateImage,c->device,&info,NULL,&out->handle);
 VkMemoryRequirements req; FN(c,GetImageMemoryRequirements)(c->device,out->handle,&req);
 fgo_status status=allocate(c,req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,&out->memory); if(status) return status;
 TRY(c,BindImageMemory,c->device,out->handle,out->memory,0);
 VkImageViewCreateInfo view={0}; view.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO; view.image=out->handle; view.viewType=VK_IMAGE_VIEW_TYPE_2D; view.format=format;
 view.subresourceRange=(VkImageSubresourceRange){aspect,0,1,0,1};
 TRY(c,CreateImageView,c->device,&view,NULL,&out->view); out->aspect=aspect; return FGO_OK;
}
/* Queue submission order plus these image dependencies covers cross-pass and cross-frame reuse.
   Layout state records the tail of the queued work, not instantaneous device state. */
static void transition(vk_context *c,VkCommandBuffer command,VkImage image,VkImageAspectFlags aspect,VkImageLayout before,VkImageLayout after) {
 VkImageMemoryBarrier b={0}; b.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
 b.oldLayout=before; b.newLayout=after; b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
 b.image=image; b.subresourceRange=(VkImageSubresourceRange){aspect,0,1,0,1};
 b.srcAccessMask=before==VK_IMAGE_LAYOUT_UNDEFINED?0:VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
 b.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
 FN(c,CmdPipelineBarrier)(command,before==VK_IMAGE_LAYOUT_UNDEFINED?VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT:VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,NULL,0,NULL,1,&b);
}
static void image_transition(vk_context *c,VkCommandBuffer command,vk_image *image,VkImageLayout layout) {
 transition(c,command,image->handle,image->aspect,image->layout,layout); image->layout=layout;
}
static fgo_status load_shader(vk_context *c,const char *name,VkShaderModule *out) {
 char path[1024]; int n=snprintf(path,sizeof(path),"%s/%s",FGO_SHADER_DIR,name);
 if(n<0 || (size_t)n>=sizeof(path)) return FGO_IO_ERROR;
 FILE *file=fopen(path,"rb"); if(!file) { fgo_log(c->log,2,path); return FGO_IO_ERROR; }
 if(fseek(file,0,SEEK_END)) { fclose(file); return FGO_IO_ERROR; }
 long size=ftell(file); if(size<20 || size%4 || size>1024*1024 || fseek(file,0,SEEK_SET)) { fclose(file); return FGO_IO_ERROR; }
 uint32_t *words=malloc((size_t)size); if(!words) { fclose(file); return FGO_UNAVAILABLE; }
 int complete=fread(words,1,(size_t)size,file)==(size_t)size; fclose(file);
 if(!complete || words[0]!=0x07230203u) { free(words); return FGO_IO_ERROR; }
 VkShaderModuleCreateInfo info={0}; info.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO; info.codeSize=(size_t)size; info.pCode=words;
 fgo_status status=result(c,FN(c,CreateShaderModule)(c->device,&info,NULL,out),"vkCreateShaderModule"); free(words); return status;
}
static void delete_texture(vk_context *c,vk_texture *t) {
 if(t->framebuffer) FN(c,DestroyFramebuffer)(c->device,t->framebuffer,NULL);
 free_image(c,&t->depth); free_image(c,&t->color); free(t);
}
static fgo_status texture_create(void *opaque,const fgo_texture_desc *desc,void **out) {
 vk_context *c=opaque; *out=NULL;
 if(desc->format!=FGO_FORMAT_RGBA8_UNORM) return FGO_UNAVAILABLE;
 vk_texture *t=calloc(1,sizeof(*t)); if(!t) return FGO_UNAVAILABLE;
 t->width=desc->width; t->height=desc->height; t->target=desc->render_target;
 VkImageUsageFlags usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
 if(t->target) usage|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
 fgo_status status=make_image(c,t->width,t->height,VK_FORMAT_R8G8B8A8_UNORM,usage,VK_IMAGE_ASPECT_COLOR_BIT,&t->color);
 if(!status && t->target) status=make_image(c,t->width,t->height,VK_FORMAT_D32_SFLOAT,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,VK_IMAGE_ASPECT_DEPTH_BIT,&t->depth);
 if(!status && t->target) {
  VkImageView views[2]={t->color.view,t->depth.view}; VkFramebufferCreateInfo framebuffer={0}; framebuffer.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  framebuffer.renderPass=c->render_pass; framebuffer.attachmentCount=2; framebuffer.pAttachments=views; framebuffer.width=t->width; framebuffer.height=t->height; framebuffer.layers=1;
  status=result(c,FN(c,CreateFramebuffer)(c->device,&framebuffer,NULL,&t->framebuffer),"vkCreateFramebuffer");
 }
 if(!status && desc->rgba) {
  vk_buffer staging={0}; VkCommandPool pool=VK_NULL_HANDLE; VkFence fence=VK_NULL_HANDLE; VkCommandBuffer command=VK_NULL_HANDLE;
  status=make_buffer(c,desc->byte_count,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,&staging);
  if(!status) memcpy(staging.mapped,desc->rgba,(size_t)desc->byte_count);
  VkCommandPoolCreateInfo pi={0}; pi.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO; pi.queueFamilyIndex=c->queue_family;
  if(!status) status=result(c,FN(c,CreateCommandPool)(c->device,&pi,NULL,&pool),"upload pool");
  VkCommandBufferAllocateInfo ai={0}; ai.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO; ai.commandPool=pool; ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount=1;
  if(!status) status=result(c,FN(c,AllocateCommandBuffers)(c->device,&ai,&command),"upload command");
  VkFenceCreateInfo fi={0}; fi.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  if(!status) status=result(c,FN(c,CreateFence)(c->device,&fi,NULL,&fence),"upload fence");
  VkCommandBufferBeginInfo bi={0}; bi.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO; bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if(!status) status=result(c,FN(c,BeginCommandBuffer)(command,&bi),"upload begin");
  if(!status) {
   image_transition(c,command,&t->color,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
   VkBufferImageCopy copy={0}; copy.imageSubresource=(VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.imageExtent=(VkExtent3D){t->width,t->height,1};
   FN(c,CmdCopyBufferToImage)(command,staging.handle,t->color.handle,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
   image_transition(c,command,&t->color,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
   status=result(c,FN(c,EndCommandBuffer)(command),"upload end");
  }
  uint32_t queued=0;
  if(!status) { VkSubmitInfo si={0}; si.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO; si.commandBufferCount=1; si.pCommandBuffers=&command;
   status=result(c,FN(c,QueueSubmit)(c->queue,1,&si,fence),"upload submit"); queued=!status; }
  if(queued) status=result(c,FN(c,WaitForFences)(c->device,1,&fence,VK_TRUE,UINT64_MAX),"upload completion");
  if(fence) FN(c,DestroyFence)(c->device,fence,NULL);
  if(pool) FN(c,DestroyCommandPool)(c->device,pool,NULL);
  free_buffer(c,&staging);
 }
 if(status) { delete_texture(c,t); return status; } *out=t; return FGO_OK;
}
static fgo_status sampler_create(void *opaque,const fgo_sampler_desc *desc,void **out) {
 vk_context *c=opaque; *out=NULL; vk_sampler *s=calloc(1,sizeof(*s)); if(!s) return FGO_UNAVAILABLE;
 VkSamplerCreateInfo info={0}; info.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
 info.magFilter=info.minFilter=desc->filter==FGO_FILTER_LINEAR?VK_FILTER_LINEAR:VK_FILTER_NEAREST; info.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
 info.addressModeU=info.addressModeV=info.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
 fgo_status status=result(c,FN(c,CreateSampler)(c->device,&info,NULL,&s->handle),"vkCreateSampler");
 if(status) { free(s); return status; } *out=s; return FGO_OK;
}
static void delete_resource(void *opaque,uint32_t kind,void *resource) {
 vk_context *c=opaque; if(!resource) return;
 if(kind==FGO_KIND_TEXTURE) delete_texture(c,resource);
 else if(kind==FGO_KIND_SAMPLER) { vk_sampler *s=resource; FN(c,DestroySampler)(c->device,s->handle,NULL); free(s); }
 else if(kind==FGO_KIND_BUFFER){free_buffer(c,resource);free(resource);}
}
static fgo_status make_pipeline(vk_context *c,const fgo_draw *draw,VkPipeline *out) {
 VkPipelineShaderStageCreateInfo stages[2]={{0},{0}};
 stages[0].sType=stages[1].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
 stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT; stages[0].module=c->vertex_shader; stages[0].pName="main";
 stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module=c->fragment_shader; stages[1].pName="main";
 VkVertexInputBindingDescription bindings[3]={{0,24,VK_VERTEX_INPUT_RATE_VERTEX},{1,24,VK_VERTEX_INPUT_RATE_VERTEX},{2,24,VK_VERTEX_INPUT_RATE_VERTEX}};
 VkVertexInputAttributeDescription attrs[3]={{0,0,VK_FORMAT_R32G32B32_SFLOAT,0},{1,1,VK_FORMAT_R32G32_SFLOAT,0},{2,2,VK_FORMAT_R8G8B8A8_UNORM,0}};
 VkPipelineVertexInputStateCreateInfo vertex={0}; vertex.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
 vertex.vertexBindingDescriptionCount=3; vertex.pVertexBindingDescriptions=bindings; vertex.vertexAttributeDescriptionCount=3; vertex.pVertexAttributeDescriptions=attrs;
 VkPipelineInputAssemblyStateCreateInfo assembly={0}; assembly.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO; assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
 VkPipelineViewportStateCreateInfo view={0}; view.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO; view.viewportCount=1; view.scissorCount=1;
 VkDynamicState states[2]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
 VkPipelineDynamicStateCreateInfo dynamic={0}; dynamic.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO; dynamic.dynamicStateCount=2; dynamic.pDynamicStates=states;
 VkPipelineRasterizationStateCreateInfo raster={0}; raster.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO; raster.polygonMode=VK_POLYGON_MODE_FILL;
 raster.cullMode=draw->cull_back?VK_CULL_MODE_BACK_BIT:VK_CULL_MODE_NONE; raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE; raster.lineWidth=1;
 VkPipelineMultisampleStateCreateInfo samples={0}; samples.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO; samples.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
 VkPipelineDepthStencilStateCreateInfo depth={0}; depth.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
 depth.depthTestEnable=draw->depth_test; depth.depthWriteEnable=draw->depth_write; depth.depthCompareOp=VK_COMPARE_OP_LESS_OR_EQUAL;
 VkPipelineColorBlendAttachmentState blend={0}; blend.colorWriteMask=15; blend.blendEnable=draw->blend;
 blend.srcColorBlendFactor=VK_BLEND_FACTOR_SRC_ALPHA; blend.dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; blend.colorBlendOp=VK_BLEND_OP_ADD;
 blend.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE; blend.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; blend.alphaBlendOp=VK_BLEND_OP_ADD;
 VkPipelineColorBlendStateCreateInfo colors={0}; colors.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO; colors.attachmentCount=1; colors.pAttachments=&blend;
 VkGraphicsPipelineCreateInfo info={0}; info.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO; info.stageCount=2; info.pStages=stages;
 info.pVertexInputState=&vertex; info.pInputAssemblyState=&assembly; info.pViewportState=&view; info.pRasterizationState=&raster;
 info.pMultisampleState=&samples; info.pDepthStencilState=&depth; info.pColorBlendState=&colors; info.pDynamicState=&dynamic;
 info.layout=c->pipeline_layout; info.renderPass=c->render_pass;
 TRY(c,CreateGraphicsPipelines,c->device,VK_NULL_HANDLE,1,&info,NULL,out); return FGO_OK;
}
static fgo_status upload(void *opaque,uint32_t slot,const uint8_t *vertex,uint64_t vertex_bytes,const uint8_t *uniform,uint64_t uniform_bytes) {
 vk_context *c=opaque; if(slot>=3 || vertex_bytes>c->vertex_segment || uniform_bytes>c->uniform_segment) return FGO_INVALID;
 /* Core promises this generation's fence completed before exposing writable views. */
 if(vertex_bytes) memcpy((uint8_t *)c->vertices.mapped+slot*c->vertex_segment,vertex,(size_t)vertex_bytes);
 if(uniform_bytes) memcpy((uint8_t *)c->uniforms.mapped+slot*c->uniform_segment,uniform,(size_t)uniform_bytes);
 return FGO_OK;
}
static fgo_status submit_frame(void *opaque,const fgo_frame_packet *packet) {
 vk_context *c=opaque;if(c->guest_present_failed)return FGO_UNAVAILABLE; if(packet->slot>=3 || !packet->pass_count) return FGO_INVALID;
 vk_slot *s=&c->slots[packet->slot]; VkCommandBuffer command=s->command;
 TRY(c,ResetCommandPool,c->device,s->pool,0); TRY(c,ResetDescriptorPool,c->device,s->descriptors,0);
 VkCommandBufferBeginInfo begin={0}; begin.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO; begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
 TRY(c,BeginCommandBuffer,command,&begin);
 for(uint32_t p=0;p<packet->pass_count;++p) {
  const fgo_backend_pass *pass=&packet->passes[p]; vk_texture *target=pass->target;
  if(!target || !target->target) return FGO_INVALID;
  /* Make every sampled target readable before entering the render pass. */
  for(uint32_t n=0;n<pass->draw_count;++n) {
   vk_texture *texture=packet->draws[pass->first_draw+n].texture;
   if(!texture || texture==target) return FGO_INVALID;
   image_transition(c,command,&texture->color,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  image_transition(c,command,&target->color,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  image_transition(c,command,&target->depth,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
  VkClearValue clears[2]; memset(clears,0,sizeof(clears)); memcpy(clears[0].color.float32,pass->pass.clear_rgba,sizeof(pass->pass.clear_rgba)); clears[1].depthStencil.depth=pass->pass.clear_depth;
  VkRenderPassBeginInfo render={0}; render.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO; render.renderPass=c->render_pass; render.framebuffer=target->framebuffer;
  render.renderArea.extent=(VkExtent2D){target->width,target->height}; render.clearValueCount=2; render.pClearValues=clears;
  FN(c,CmdBeginRenderPass)(command,&render,VK_SUBPASS_CONTENTS_INLINE);
  VkViewport viewport={0,0,(float)target->width,(float)target->height,0,1}; VkRect2D scissor={{0,0},{target->width,target->height}};
  FN(c,CmdSetViewport)(command,0,1,&viewport); FN(c,CmdSetScissor)(command,0,1,&scissor);
  for(uint32_t n=0;n<pass->draw_count;++n) {
   const fgo_backend_draw *backend=&packet->draws[pass->first_draw+n]; const fgo_draw *draw=&backend->draw;
   vk_texture *texture=backend->texture; vk_sampler *sampler=backend->sampler;
   uint32_t variant=!!draw->blend|(!!draw->depth_test<<1)|(!!draw->depth_write<<2)|(!!draw->cull_back<<3);
   for(uint32_t i=0;i<3;++i) if(draw->vertices[i].stride!=24) return FGO_INVALID;
   if(!c->pipelines[variant]) { fgo_status status=make_pipeline(c,draw,&c->pipelines[variant]); if(status) return status; }
   VkDescriptorSet descriptor=VK_NULL_HANDLE;
   VkDescriptorSetAllocateInfo alloc={0}; alloc.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO; alloc.descriptorPool=s->descriptors; alloc.descriptorSetCount=1; alloc.pSetLayouts=&c->descriptor_layout;
   TRY(c,AllocateDescriptorSets,c->device,&alloc,&descriptor);
   VkDescriptorBufferInfo buffer={c->uniforms.handle,draw->uniform.offset,sizeof(fgo_draw_uniform)};
   VkDescriptorImageInfo image={sampler->handle,texture->color.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
   VkWriteDescriptorSet writes[2]={{0},{0}}; writes[0].sType=writes[1].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
   writes[0].dstSet=writes[1].dstSet=descriptor; writes[0].dstBinding=0; writes[0].descriptorCount=1; writes[0].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; writes[0].pBufferInfo=&buffer;
   writes[1].dstBinding=1; writes[1].descriptorCount=1; writes[1].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; writes[1].pImageInfo=&image;
   FN(c,UpdateDescriptorSets)(c->device,2,writes,0,NULL);
   FN(c,CmdBindPipeline)(command,VK_PIPELINE_BIND_POINT_GRAPHICS,c->pipelines[variant]);
   VkBuffer buffers[3]={c->vertices.handle,c->vertices.handle,c->vertices.handle}; VkDeviceSize offsets[3];
   for(uint32_t i=0;i<3;++i) offsets[i]=draw->vertices[i].offset;
   FN(c,CmdBindVertexBuffers)(command,0,3,buffers,offsets);
   FN(c,CmdBindIndexBuffer)(command,c->vertices.handle,draw->indices.offset,VK_INDEX_TYPE_UINT16);
   FN(c,CmdBindDescriptorSets)(command,VK_PIPELINE_BIND_POINT_GRAPHICS,c->pipeline_layout,0,1,&descriptor,0,NULL);
   FN(c,CmdDrawIndexed)(command,draw->index_count,draw->instance_count,draw->first_index,0,0);
  }
  FN(c,CmdEndRenderPass)(command);
 }
 vk_texture *last=packet->passes[packet->pass_count-1].target;
 if(last->width!=c->width || last->height!=c->height) return FGO_INVALID;
 image_transition(c,command,&last->color,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
 VkBufferImageCopy copy={0}; copy.imageSubresource=(VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.imageExtent=(VkExtent3D){c->width,c->height,1};
 FN(c,CmdCopyImageToBuffer)(command,last->color.handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,s->readback.handle,1,&copy);
 VkBufferMemoryBarrier host={0}; host.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER; host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
 host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; host.buffer=s->readback.handle; host.size=VK_WHOLE_SIZE;
 FN(c,CmdPipelineBarrier)(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,NULL,1,&host,0,NULL);
 uint32_t index=0; VkResult acquired=FN(c,AcquireNextImageKHR)(c->device,c->swapchain,UINT64_MAX,s->acquired,VK_NULL_HANDLE,&index);
 if(acquired!=VK_SUCCESS && acquired!=VK_SUBOPTIMAL_KHR) return result(c,acquired,"vkAcquireNextImageKHR");
 transition(c,command,c->swap_images[index],VK_IMAGE_ASPECT_COLOR_BIT,c->swap_layouts[index],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
 VkImageBlit blit={0}; blit.srcSubresource=blit.dstSubresource=(VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
 blit.srcOffsets[1]=(VkOffset3D){(int32_t)c->width,(int32_t)c->height,1}; blit.dstOffsets[1]=(VkOffset3D){(int32_t)c->swap_extent.width,(int32_t)c->swap_extent.height,1};
 FN(c,CmdBlitImage)(command,last->color.handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,c->swap_images[index],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_NEAREST);
 transition(c,command,c->swap_images[index],VK_IMAGE_ASPECT_COLOR_BIT,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR); c->swap_layouts[index]=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
 TRY(c,EndCommandBuffer,command); TRY(c,ResetFences,c->device,1,&s->fence);
 VkPipelineStageFlags wait_stage=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
 VkSubmitInfo submit={0}; submit.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO; submit.waitSemaphoreCount=1; submit.pWaitSemaphores=&s->acquired; submit.pWaitDstStageMask=&wait_stage;
 submit.commandBufferCount=1; submit.pCommandBuffers=&command; submit.signalSemaphoreCount=1; submit.pSignalSemaphores=&c->present_ready[index];
 TRY(c,QueueSubmit,c->queue,1,&submit,s->fence); s->submitted=1;
 /* Present-wait semaphores are indexed by acquired image, not frame slot. Reacquisition
    of that same image establishes that its previous presentation has consumed its wait. */
 VkPresentInfoKHR present={0}; present.sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR; present.waitSemaphoreCount=1; present.pWaitSemaphores=&c->present_ready[index];
 present.swapchainCount=1; present.pSwapchains=&c->swapchain; present.pImageIndices=&index;
 VkResult presented=FN(c,QueuePresentKHR)(c->queue,&present);
 if(presented!=VK_SUCCESS && presented!=VK_SUBOPTIMAL_KHR) return result(c,presented,"vkQueuePresentKHR");
 fgo_window_pump(); return FGO_OK;
}
static fgo_status poll(void *opaque,uint32_t slot,uint32_t *out) {
 vk_context *c=opaque; if(slot>=3 || !out) return FGO_INVALID; vk_slot *s=&c->slots[slot];
 if(!s->submitted) { *out=FGO_POLL_READY; return FGO_OK; }
 VkResult r=FN(c,GetFenceStatus)(c->device,s->fence);
 if(r==VK_NOT_READY) { *out=FGO_POLL_PENDING; return FGO_OK; }
 if(r!=VK_SUCCESS) return result(c,r,"vkGetFenceStatus");
 *out=FGO_POLL_READY; s->submitted=0; return FGO_OK;
}
static fgo_status capture(void *opaque,uint32_t slot,uint8_t *rgba,uint64_t bytes) {
 vk_context *c=opaque; if(slot>=3 || !rgba || bytes!=(uint64_t)c->width*c->height*4 || c->slots[slot].submitted) return FGO_INVALID;
 memcpy(rgba,c->slots[slot].readback.mapped,(size_t)bytes); return FGO_OK;
}
static int owner_thread(void *opaque) { return GetCurrentThreadId()==((vk_context *)opaque)->owner; }
#define GUEST_PRESENT_FUNCTIONS(X) X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateFence) X(DestroyFence) X(ResetFences) X(WaitForFences) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(FreeMemory) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) X(CmdPipelineBarrier) X(CmdCopyImageToBuffer) X(CmdBlitImage) X(AcquireNextImageKHR) X(QueueSubmit) X(QueuePresentKHR) X(QueueWaitIdle)
typedef struct {
 vk_context *context;fgo_vk_guest_present_stats stats;
 VkCommandPool pool;VkCommandBuffer command;VkFence render_fence,acquire_fence;
 vk_buffer readback;uint32_t closing,failed,acquire_attempted,pending,uncertain_submission,present_accepted,capture_ready;
#define DECLARE(n) PFN_vk##n n;
 GUEST_PRESENT_FUNCTIONS(DECLARE)
#undef DECLARE
} guest_present;
static int guest_present_owner(guest_present *s){return s&&owner_thread(s->context);}
static fgo_status guest_present_result(guest_present *s,VkResult code,const char *operation){
 if(code==VK_SUCCESS)return FGO_OK;
 char message[192];snprintf(message,sizeof message,"Vulkan guest presentation %s: VkResult%d",operation,code);fgo_log(s->context->log,2,message);
 return code==VK_TIMEOUT||code==VK_NOT_READY?FGO_UNAVAILABLE:FGO_DRIVER_ERROR;
}
static void guest_present_release(guest_present *s){
 VkDevice device=s->context->device;
 if(s->readback.mapped)s->UnmapMemory(device,s->readback.memory);
 if(s->readback.handle){s->DestroyBuffer(device,s->readback.handle,NULL);++s->stats.readback_buffers_released;}
 if(s->readback.memory){s->FreeMemory(device,s->readback.memory,NULL);++s->stats.readback_memories_released;}
 if(s->render_fence){s->DestroyFence(device,s->render_fence,NULL);++s->stats.render_fences_released;}
 if(s->acquire_fence){s->DestroyFence(device,s->acquire_fence,NULL);++s->stats.acquire_fences_released;}
 if(s->pool){s->DestroyCommandPool(device,s->pool,NULL);++s->stats.command_pools_released;}
 memset(&s->readback,0,sizeof s->readback);s->render_fence=s->acquire_fence=VK_NULL_HANDLE;s->pool=VK_NULL_HANDLE;
}
static fgo_status guest_present_open(void *opaque,PFN_vkGetDeviceProcAddr provider,void **out){
 if(!opaque||!out||!owner_thread(opaque))return FGO_INVALID;*out=NULL;vk_context *c=opaque;
 if(!c->swapchain||!c->swap_count||c->guest_present_failed||c->swap_transform!=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)return FGO_UNAVAILABLE;
 guest_present *s=calloc(1,sizeof *s);if(!s)return FGO_UNAVAILABLE;s->context=c;
 if(!provider)provider=FN(c,GetDeviceProcAddr);
#define LOAD(n) s->n=(PFN_vk##n)provider(c->device,"vk"#n);if(!s->n){free(s);return FGO_UNAVAILABLE;}
 GUEST_PRESENT_FUNCTIONS(LOAD)
#undef LOAD
 s->stats.source_width=c->width;s->stats.source_height=c->height;s->stats.destination_width=c->swap_extent.width;s->stats.destination_height=c->swap_extent.height;s->stats.source_y_flipped=1;
 VkCommandPoolCreateInfo pool={0};pool.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;pool.queueFamilyIndex=c->queue_family;
 fgo_status status=guest_present_result(s,s->CreateCommandPool(c->device,&pool,NULL,&s->pool),"create pool");if(!status)++s->stats.command_pools_created;
 VkCommandBufferAllocateInfo command={0};command.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;command.commandPool=s->pool;command.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;command.commandBufferCount=1;
 if(!status)status=guest_present_result(s,s->AllocateCommandBuffers(c->device,&command,&s->command),"allocate command");
 VkFenceCreateInfo fence={0};fence.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
 if(!status){status=guest_present_result(s,s->CreateFence(c->device,&fence,NULL,&s->render_fence),"create render fence");if(!status)++s->stats.render_fences_created;}
 if(!status){status=guest_present_result(s,s->CreateFence(c->device,&fence,NULL,&s->acquire_fence),"create acquisition fence");if(!status)++s->stats.acquire_fences_created;}
 uint64_t bytes=(uint64_t)c->width*c->height*4;
 VkBufferCreateInfo buffer={0};buffer.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;buffer.size=bytes;buffer.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;buffer.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
 if(!status){status=guest_present_result(s,s->CreateBuffer(c->device,&buffer,NULL,&s->readback.handle),"create source readback");if(!status)++s->stats.readback_buffers_created;}
 if(!status){VkMemoryRequirements req;s->GetBufferMemoryRequirements(c->device,s->readback.handle,&req);uint32_t type;
  for(type=0;type<c->memory.memoryTypeCount;++type)if((req.memoryTypeBits&(1u<<type))&&(c->memory.memoryTypes[type].propertyFlags&(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))==(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))break;
  if(type==c->memory.memoryTypeCount)status=FGO_UNAVAILABLE;else{VkMemoryAllocateInfo memory={0};memory.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;memory.allocationSize=req.size;memory.memoryTypeIndex=type;
   status=guest_present_result(s,s->AllocateMemory(c->device,&memory,NULL,&s->readback.memory),"allocate source readback");if(!status)++s->stats.readback_memories_created;}}
 if(!status)status=guest_present_result(s,s->BindBufferMemory(c->device,s->readback.handle,s->readback.memory,0),"bind source readback");
 if(!status)status=guest_present_result(s,s->MapMemory(c->device,s->readback.memory,0,bytes,0,&s->readback.mapped),"map source readback");
 if(status){guest_present_release(s);free(s);return status;}
 s->readback.bytes=bytes;*out=s;return FGO_OK;
}
static void guest_present_image_barrier(guest_present *s,VkImage image,VkImageLayout old,VkImageLayout next,VkAccessFlags from,VkAccessFlags to){
 if(old==VK_IMAGE_LAYOUT_UNDEFINED)from=0; /* TOP_OF_PIPE has no prior memory accesses. */
 VkImageMemoryBarrier b={0};b.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;b.srcAccessMask=from;b.dstAccessMask=to;b.oldLayout=old;b.newLayout=next;
 b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=image;b.subresourceRange=(VkImageSubresourceRange){VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
 s->CmdPipelineBarrier(s->command,old==VK_IMAGE_LAYOUT_UNDEFINED?VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT:VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,NULL,0,NULL,1,&b);
}
static void guest_present_completed(guest_present *s){
 if(s->pending){s->pending=0;++s->stats.completed;if(s->present_accepted)++s->stats.presented;}
}
static fgo_status guest_present_source(void *opaque,const fgo_vk_guest_texture *source){
 guest_present *s=opaque;if(!guest_present_owner(s)||!source)return FGO_INVALID;vk_context *c=s->context;++s->stats.requests;
 if(s->closing||s->failed||c->guest_present_failed)return FGO_UNAVAILABLE;
 if(!source->image||source->format!=VK_FORMAT_R8G8B8A8_UNORM||source->aspect!=VK_IMAGE_ASPECT_COLOR_BIT||source->layout!=VK_IMAGE_LAYOUT_GENERAL||
    source->width!=c->width||source->height!=c->height||source->depth!=1||source->levels!=1||source->layers!=1||!(source->usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT))return FGO_UNAVAILABLE;
 s->capture_ready=0;s->present_accepted=0;
 fgo_status status=guest_present_result(s,s->ResetCommandPool(c->device,s->pool,0),"reset pool");if(status)goto failed;
 VkCommandBufferBeginInfo begin={0};begin.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
 status=guest_present_result(s,s->BeginCommandBuffer(s->command,&begin),"begin");if(status)goto failed;
 status=guest_present_result(s,s->ResetFences(c->device,1,&s->acquire_fence),"reset acquisition fence");if(status)goto failed;
 uint32_t index=UINT32_MAX;s->acquire_attempted=1;
 VkResult acquired=s->AcquireNextImageKHR(c->device,c->swapchain,UINT64_C(5000000000),VK_NULL_HANDLE,s->acquire_fence,&index);
 if(acquired!=VK_SUCCESS&&acquired!=VK_SUBOPTIMAL_KHR){status=guest_present_result(s,acquired,"acquire");goto failed;}
 ++s->stats.acquisitions;
 /* Fence-only acquisition: actual host fence completion proves the image is
    available before queueing work. No acquisition semaphore is allocated,
    signaled, waited or reused. Shared per-image presentation semaphores remain.
    docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html#_acquiring_an_image */
 status=guest_present_result(s,s->WaitForFences(c->device,1,&s->acquire_fence,VK_TRUE,UINT64_C(5000000000)),"acquisition completion");if(status)goto failed;
 s->acquire_attempted=0;++s->stats.acquire_completed;if(index>=c->swap_count){status=FGO_DRIVER_ERROR;goto failed;}
 guest_present_image_barrier(s,source->image,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
 VkBufferImageCopy copy={0};copy.imageSubresource=(VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent=(VkExtent3D){c->width,c->height,1};
 s->CmdCopyImageToBuffer(s->command,source->image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,s->readback.handle,1,&copy);
 guest_present_image_barrier(s,c->swap_images[index],c->swap_layouts[index],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_ACCESS_MEMORY_READ_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
 VkImageBlit blit={0};blit.srcSubresource=blit.dstSubresource=(VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
 blit.srcOffsets[0]=(VkOffset3D){0,(int32_t)c->height,0};blit.srcOffsets[1]=(VkOffset3D){(int32_t)c->width,0,1};
 blit.dstOffsets[1]=(VkOffset3D){(int32_t)c->swap_extent.width,(int32_t)c->swap_extent.height,1};
 s->CmdBlitImage(s->command,source->image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,c->swap_images[index],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_NEAREST);
 guest_present_image_barrier(s,source->image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
 guest_present_image_barrier(s,c->swap_images[index],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_MEMORY_READ_BIT);
 VkBufferMemoryBarrier host={0};host.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
 host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;host.buffer=s->readback.handle;host.size=s->readback.bytes;
 s->CmdPipelineBarrier(s->command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,NULL,1,&host,0,NULL);
 status=guest_present_result(s,s->EndCommandBuffer(s->command),"end");if(status)goto failed;
 status=guest_present_result(s,s->ResetFences(c->device,1,&s->render_fence),"reset render fence");if(status)goto failed;
 VkSubmitInfo submit={0};submit.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;
 submit.commandBufferCount=1;submit.pCommandBuffers=&s->command;
 submit.signalSemaphoreCount=1;submit.pSignalSemaphores=&c->present_ready[index];
 VkResult queued=s->QueueSubmit(c->queue,1,&submit,s->render_fence);
 if(queued!=VK_SUCCESS){s->uncertain_submission=1;status=guest_present_result(s,queued,"submit");goto failed;}
 s->pending=1;++s->stats.submissions;c->swap_layouts[index]=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
 VkPresentInfoKHR present={0};present.sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;present.waitSemaphoreCount=1;present.pWaitSemaphores=&c->present_ready[index];
 present.swapchainCount=1;present.pSwapchains=&c->swapchain;present.pImageIndices=&index;
 VkResult presented=s->QueuePresentKHR(c->queue,&present);
 if(presented!=VK_SUCCESS&&presented!=VK_SUBOPTIMAL_KHR){status=guest_present_result(s,presented,"present");goto failed;}
 s->present_accepted=1;++s->stats.present_calls_accepted;
 status=guest_present_result(s,s->WaitForFences(c->device,1,&s->render_fence,VK_TRUE,UINT64_C(5000000000)),"render completion");if(status)goto failed;
 guest_present_completed(s);s->capture_ready=1;fgo_window_pump();return FGO_OK;
failed:
 ++s->stats.failures;s->failed=1;c->guest_present_failed=1;return status;
}
static fgo_status guest_present_capture(void *opaque,uint8_t *rgba,uint64_t bytes){
 guest_present *s=opaque;if(!guest_present_owner(s)||!rgba)return FGO_INVALID;
 if(s->closing||s->failed||!s->capture_ready||bytes!=s->readback.bytes)return FGO_UNAVAILABLE;
 uint64_t row=(uint64_t)s->context->width*4;
 for(uint32_t y=0;y<s->context->height;++y)memcpy(rgba+(uint64_t)y*row,(uint8_t*)s->readback.mapped+(uint64_t)(s->context->height-1-y)*row,(size_t)row);
 return FGO_OK;
}
static fgo_status guest_present_stats(void *opaque,fgo_vk_guest_present_stats *out){
 guest_present *s=opaque;if(!guest_present_owner(s)||!out)return FGO_INVALID;*out=s->stats;
 out->pending_acquisition=s->acquire_attempted;out->pending_submission=s->pending;out->uncertain_submission=s->uncertain_submission;out->failed=s->failed;return FGO_OK;
}
static fgo_status guest_present_close(void *opaque,fgo_vk_guest_present_stats *out){
 guest_present *s=opaque;if(!guest_present_owner(s))return FGO_INVALID;s->closing=1;vk_context *c=s->context;
 if(s->acquire_attempted){fgo_status status=guest_present_result(s,s->WaitForFences(c->device,1,&s->acquire_fence,VK_TRUE,UINT64_C(5000000000)),"retained acquisition completion");
  if(status){if(out)guest_present_stats(s,out);return status;}s->acquire_attempted=0;++s->stats.acquire_completed;}
 if(s->pending){fgo_status status=guest_present_result(s,s->WaitForFences(c->device,1,&s->render_fence,VK_TRUE,UINT64_C(5000000000)),"retained render completion");
  if(status){if(out)guest_present_stats(s,out);return status;}guest_present_completed(s);}
 fgo_status status=guest_present_result(s,s->QueueWaitIdle(c->queue),"close queue completion");
 if(status){if(out)guest_present_stats(s,out);return status;}s->uncertain_submission=0;
 /* Queue-idle does not alone prove external acquisition completion. The
    separate acquisition-fence proof above is required before its destruction. */
 guest_present_release(s);if(out)guest_present_stats(s,out);free(s);return FGO_OK;
}
static void yield_thread(void *opaque) { (void)opaque; SwitchToThread(); }
static void destroy(void *opaque) {
 vk_context *c=opaque; if(!c) return;
 if(c->device && FN(c,DeviceWaitIdle)) FN(c,DeviceWaitIdle)(c->device);
 if(c->device) {
#define DESTROY(field,name) if(c->field && FN(c,name)) FN(c,name)(c->device,c->field,NULL)
  for(uint32_t i=0;i<16;++i) if(c->pipelines[i] && FN(c,DestroyPipeline)) FN(c,DestroyPipeline)(c->device,c->pipelines[i],NULL);
  DESTROY(vertex_shader,DestroyShaderModule); DESTROY(fragment_shader,DestroyShaderModule); DESTROY(pipeline_layout,DestroyPipelineLayout); DESTROY(descriptor_layout,DestroyDescriptorSetLayout); DESTROY(render_pass,DestroyRenderPass);
  for(uint32_t i=0;i<3;++i) {
   vk_slot *s=&c->slots[i];
   if(s->descriptors && FN(c,DestroyDescriptorPool)) FN(c,DestroyDescriptorPool)(c->device,s->descriptors,NULL);
   if(s->fence && FN(c,DestroyFence)) FN(c,DestroyFence)(c->device,s->fence,NULL);
   if(s->acquired && FN(c,DestroySemaphore)) FN(c,DestroySemaphore)(c->device,s->acquired,NULL);
   if(s->pool && FN(c,DestroyCommandPool)) FN(c,DestroyCommandPool)(c->device,s->pool,NULL);
   if(FN(c,DestroyBuffer)) free_buffer(c,&s->readback);
  }
  if(FN(c,DestroyBuffer)) { free_buffer(c,&c->vertices); free_buffer(c,&c->uniforms); }
  for(uint32_t i=0;i<c->swap_count;++i) if(c->present_ready && c->present_ready[i] && FN(c,DestroySemaphore)) FN(c,DestroySemaphore)(c->device,c->present_ready[i],NULL);
  DESTROY(swapchain,DestroySwapchainKHR);
#undef DESTROY
  if(FN(c,DestroyDevice)) FN(c,DestroyDevice)(c->device,NULL);
 }
 free(c->swap_images); free(c->present_ready); free(c->swap_layouts);
 if(c->surface && FN(c,DestroySurfaceKHR)) FN(c,DestroySurfaceKHR)(c->instance,c->surface,NULL);
 if(c->instance && FN(c,DestroyInstance)) FN(c,DestroyInstance)(c->instance,NULL);
 if(c->library) FreeLibrary(c->library);
 fgo_window_destroy(&c->window); free(c);
}
static fgo_status initialize(vk_context *c) {
 if (!fgo_window_create(&c->window,c->width,c->height,"Renderer-002 Vulkan")) return unsupported(c,"Vulkan Win32 window creation failed");
 c->library=LoadLibraryExW(L"vulkan-1.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
 if (!c->library) return unsupported(c,"System32 vulkan-1.dll unavailable");
 char loader_path[MAX_PATH];
 if (GetModuleFileNameA(c->library,loader_path,sizeof(loader_path))) fgo_log(c->log,0,loader_path);
 FN(c,GetInstanceProcAddr)=(PFN_vkGetInstanceProcAddr)GetProcAddress(c->library,"vkGetInstanceProcAddr");
 if (!FN(c,GetInstanceProcAddr)) return unsupported(c,"vkGetInstanceProcAddr unavailable");
 FN(c,CreateInstance)=(PFN_vkCreateInstance)FN(c,GetInstanceProcAddr)(VK_NULL_HANDLE,"vkCreateInstance");
 if (!FN(c,CreateInstance)) return unsupported(c,"vkCreateInstance unavailable");
 VkApplicationInfo app={0}; app.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO; app.pApplicationName="Owned Renderer-002"; app.apiVersion=VK_API_VERSION_1_0;
 /* A 1.2 instance is requested only to reach the optional device-address feature; everything else stays 1.0. */
 PFN_vkEnumerateInstanceVersion instance_version=(PFN_vkEnumerateInstanceVersion)FN(c,GetInstanceProcAddr)(VK_NULL_HANDLE,"vkEnumerateInstanceVersion");
 uint32_t loader_version=VK_API_VERSION_1_0; if(instance_version && instance_version(&loader_version)==VK_SUCCESS && loader_version>=VK_API_VERSION_1_2) app.apiVersion=VK_API_VERSION_1_2;
 const char *extensions[]={VK_KHR_SURFACE_EXTENSION_NAME,VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
 VkInstanceCreateInfo instance={0}; instance.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO; instance.pApplicationInfo=&app; instance.enabledExtensionCount=2; instance.ppEnabledExtensionNames=extensions;
 TRY(c,CreateInstance,&instance,NULL,&c->instance);
#define LOAD_INSTANCE(name) FN(c,name)=(PFN_vk##name)FN(c,GetInstanceProcAddr)(c->instance,"vk" #name); if (!FN(c,name)) return unsupported(c,"Vulkan instance entry point missing: vk" #name);
 INSTANCE_FUNCTIONS(LOAD_INSTANCE)
#undef LOAD_INSTANCE
 VkWin32SurfaceCreateInfoKHR surface={0}; surface.sType=VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR; surface.hinstance=GetModuleHandleW(NULL); surface.hwnd=c->window.window;
 TRY(c,CreateWin32SurfaceKHR,c->instance,&surface,NULL,&c->surface);
 uint32_t device_count=0; TRY(c,EnumeratePhysicalDevices,c->instance,&device_count,NULL);
 if (!device_count) return unsupported(c,"Vulkan physical device unavailable");
 VkPhysicalDevice *devices=calloc(device_count,sizeof(*devices)); if (!devices) return FGO_UNAVAILABLE;
 VkResult enumeration=FN(c,EnumeratePhysicalDevices)(c->instance,&device_count,devices);
 if (enumeration!=VK_SUCCESS) { free(devices); return result(c,enumeration,"vkEnumeratePhysicalDevices"); }
 for (uint32_t d=0;d<device_count && !c->physical;++d) {
  uint32_t count=0; FN(c,GetPhysicalDeviceQueueFamilyProperties)(devices[d],&count,NULL);
  VkQueueFamilyProperties *queues=calloc(count,sizeof(*queues)); if (!queues) { free(devices); return FGO_UNAVAILABLE; }
  FN(c,GetPhysicalDeviceQueueFamilyProperties)(devices[d],&count,queues);
  for (uint32_t q=0;q<count;++q) {
   VkBool32 present=0; VkResult r=FN(c,GetPhysicalDeviceSurfaceSupportKHR)(devices[d],q,c->surface,&present);
   if (r!=VK_SUCCESS) { free(queues); free(devices); return result(c,r,"vkGetPhysicalDeviceSurfaceSupportKHR"); }
   if ((queues[q].queueFlags&VK_QUEUE_GRAPHICS_BIT) && present) { c->physical=devices[d]; c->queue_family=q;c->timestamp_valid_bits=queues[q].timestampValidBits; break; }
  }
  free(queues);
 }
 free(devices); if (!c->physical) return unsupported(c,"Vulkan no combined graphics/present queue");
 VkPhysicalDeviceProperties properties; FN(c,GetPhysicalDeviceProperties)(c->physical,&properties);
 char device_message[512];
 snprintf(device_message,sizeof(device_message),"Vulkan device=%s vendor=0x%04x device=0x%04x api=%u.%u.%u driver=%u queue=%u",
          properties.deviceName,properties.vendorID,properties.deviceID,
          VK_VERSION_MAJOR(properties.apiVersion),VK_VERSION_MINOR(properties.apiVersion),VK_VERSION_PATCH(properties.apiVersion),
          properties.driverVersion,c->queue_family);
 fgo_log(c->log,0,device_message);
 FN(c,GetPhysicalDeviceMemoryProperties)(c->physical,&c->memory);
 float priority=1; VkDeviceQueueCreateInfo queue={0}; queue.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO; queue.queueFamilyIndex=c->queue_family; queue.queueCount=1; queue.pQueuePriorities=&priority;
 const char *device_extensions[]={VK_KHR_SWAPCHAIN_EXTENSION_NAME};
 VkDeviceCreateInfo device={0}; device.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO; device.queueCreateInfoCount=1; device.pQueueCreateInfos=&queue; device.enabledExtensionCount=1; device.ppEnabledExtensionNames=device_extensions;
 VkPhysicalDeviceVulkan12Features enable12={0}; enable12.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
 if(app.apiVersion>=VK_API_VERSION_1_2 && properties.apiVersion>=VK_API_VERSION_1_2) {
  FN(c,GetPhysicalDeviceFeatures2)=(PFN_vkGetPhysicalDeviceFeatures2)FN(c,GetInstanceProcAddr)(c->instance,"vkGetPhysicalDeviceFeatures2");
  VkPhysicalDeviceVulkan11Features have11={0};have11.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  VkPhysicalDeviceVulkan11Features enable11={0};enable11.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
  VkPhysicalDeviceVulkan12Features have12={0}; have12.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;have12.pNext=&have11;
  VkPhysicalDeviceFeatures2 have={0}; have.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2; have.pNext=&have12;
  if(FN(c,GetPhysicalDeviceFeatures2)) {
   FN(c,GetPhysicalDeviceFeatures2)(c->physical,&have);
   c->enabled_features.shaderInt64=have.features.shaderInt64;
   c->enabled_features.samplerAnisotropy=have.features.samplerAnisotropy;
   c->enabled_features.textureCompressionBC=have.features.textureCompressionBC;
   c->enabled_features.vertexPipelineStoresAndAtomics=have.features.vertexPipelineStoresAndAtomics;
   /* Reached FFT combine shader writes unformatted image2D resources. */
   c->enabled_features.shaderStorageImageWriteWithoutFormat=have.features.shaderStorageImageWriteWithoutFormat;
   c->enabled_features.shaderStorageImageExtendedFormats=have.features.shaderStorageImageExtendedFormats;
   c->enabled_features.shaderImageGatherExtended=have.features.shaderImageGatherExtended;
   /* Guest stages reached before the first draw: clip distances, tessellation
      stages and dynamically indexed descriptor arrays (full64 handle table). */
   c->enabled_features.shaderClipDistance=have.features.shaderClipDistance;
   c->enabled_features.tessellationShader=have.features.tessellationShader;
   c->enabled_features.shaderSampledImageArrayDynamicIndexing=have.features.shaderSampledImageArrayDynamicIndexing;
   c->enabled_features.shaderStorageBufferArrayDynamicIndexing=have.features.shaderStorageBufferArrayDynamicIndexing;
   if(have12.descriptorIndexing) {
    enable12.descriptorIndexing=VK_TRUE;
    enable12.shaderUniformTexelBufferArrayDynamicIndexing=have12.shaderUniformTexelBufferArrayDynamicIndexing;
    enable12.shaderStorageTexelBufferArrayDynamicIndexing=have12.shaderStorageTexelBufferArrayDynamicIndexing;
    enable12.shaderSampledImageArrayNonUniformIndexing=have12.shaderSampledImageArrayNonUniformIndexing;
    enable12.shaderStorageBufferArrayNonUniformIndexing=have12.shaderStorageBufferArrayNonUniformIndexing;
    enable12.shaderUniformTexelBufferArrayNonUniformIndexing=have12.shaderUniformTexelBufferArrayNonUniformIndexing;
    enable12.descriptorBindingSampledImageUpdateAfterBind=have12.descriptorBindingSampledImageUpdateAfterBind;
    enable12.descriptorBindingStorageImageUpdateAfterBind=have12.descriptorBindingStorageImageUpdateAfterBind;
    enable12.descriptorBindingStorageBufferUpdateAfterBind=have12.descriptorBindingStorageBufferUpdateAfterBind;
    enable12.descriptorBindingUniformTexelBufferUpdateAfterBind=have12.descriptorBindingUniformTexelBufferUpdateAfterBind;
    enable12.descriptorBindingStorageTexelBufferUpdateAfterBind=have12.descriptorBindingStorageTexelBufferUpdateAfterBind;
    enable12.descriptorBindingUpdateUnusedWhilePending=have12.descriptorBindingUpdateUnusedWhilePending;
    enable12.descriptorBindingPartiallyBound=have12.descriptorBindingPartiallyBound;
    enable12.runtimeDescriptorArray=have12.runtimeDescriptorArray;
   }
   device.pEnabledFeatures=&c->enabled_features;
   if(have12.bufferDeviceAddress) { enable12.bufferDeviceAddress=VK_TRUE; c->device_address=1; }
   enable11.shaderDrawParameters=have11.shaderDrawParameters;
   enable11.pNext=&enable12;device.pNext=&enable11;
   c->enabled_features11=enable11;c->enabled_features11.pNext=NULL;
   c->enabled_features12=enable12;
  }
 }
 TRY(c,CreateDevice,c->physical,&device,NULL,&c->device);
#define LOAD_DEVICE(name) FN(c,name)=(PFN_vk##name)FN(c,GetDeviceProcAddr)(c->device,"vk" #name); if (!FN(c,name)) return unsupported(c,"Vulkan device entry point missing: vk" #name);
 DEVICE_FUNCTIONS(LOAD_DEVICE)
#undef LOAD_DEVICE
 if(c->device_address) { FN(c,GetBufferDeviceAddress)=(PFN_vkGetBufferDeviceAddress)FN(c,GetDeviceProcAddr)(c->device,"vkGetBufferDeviceAddress"); if(!FN(c,GetBufferDeviceAddress)) c->device_address=0; }
 fgo_log(c->log,0,c->device_address?"Vulkan bufferDeviceAddress enabled: native resource addresses available":"Vulkan bufferDeviceAddress unavailable: resource addresses unavailable");
 FN(c,GetDeviceQueue)(c->device,c->queue_family,0,&c->queue);
 VkSurfaceCapabilitiesKHR caps; TRY(c,GetPhysicalDeviceSurfaceCapabilitiesKHR,c->physical,c->surface,&caps);
 if (!(caps.supportedUsageFlags&VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return unsupported(c,"Vulkan surface cannot receive transfer image");
 uint32_t format_count=0; TRY(c,GetPhysicalDeviceSurfaceFormatsKHR,c->physical,c->surface,&format_count,NULL);
 if (!format_count) return unsupported(c,"Vulkan no surface formats");
 VkSurfaceFormatKHR *formats=calloc(format_count,sizeof(*formats)); if (!formats) return FGO_UNAVAILABLE;
 VkResult formats_result=FN(c,GetPhysicalDeviceSurfaceFormatsKHR)(c->physical,c->surface,&format_count,formats);
 if (formats_result!=VK_SUCCESS) { free(formats); return result(c,formats_result,"vkGetPhysicalDeviceSurfaceFormatsKHR"); }
 VkSurfaceFormatKHR chosen={VK_FORMAT_UNDEFINED,VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
 for (uint32_t i=0;i<format_count;++i) if (formats[i].format==VK_FORMAT_B8G8R8A8_UNORM || formats[i].format==VK_FORMAT_R8G8B8A8_UNORM) { chosen=formats[i]; break; }
 if (format_count==1 && formats[0].format==VK_FORMAT_UNDEFINED) { chosen=formats[0]; chosen.format=VK_FORMAT_B8G8R8A8_UNORM; }
 free(formats); if (chosen.format==VK_FORMAT_UNDEFINED) return unsupported(c,"Vulkan no supported UNORM RGBA/BGRA surface format");
 VkFormatProperties src_format,dst_format; FN(c,GetPhysicalDeviceFormatProperties)(c->physical,VK_FORMAT_R8G8B8A8_UNORM,&src_format); FN(c,GetPhysicalDeviceFormatProperties)(c->physical,chosen.format,&dst_format);
 VkFormatFeatureFlags needed=VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT|VK_FORMAT_FEATURE_BLIT_SRC_BIT;
 if ((src_format.optimalTilingFeatures&needed)!=needed || !(dst_format.optimalTilingFeatures&VK_FORMAT_FEATURE_BLIT_DST_BIT)) return unsupported(c,"Vulkan RGBA render/sample/blit or surface blit format support missing");
 c->swap_extent=caps.currentExtent;
 if (c->swap_extent.width==UINT32_MAX) {
  c->swap_extent.width=c->width<caps.minImageExtent.width?caps.minImageExtent.width:c->width;
  c->swap_extent.height=c->height<caps.minImageExtent.height?caps.minImageExtent.height:c->height;
  if (c->swap_extent.width>caps.maxImageExtent.width) c->swap_extent.width=caps.maxImageExtent.width;
  if (c->swap_extent.height>caps.maxImageExtent.height) c->swap_extent.height=caps.maxImageExtent.height;
 }
 if (!c->swap_extent.width || !c->swap_extent.height) return unsupported(c,"Vulkan surface extent is zero");
 VkCompositeAlphaFlagBitsKHR alpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
 if (!(caps.supportedCompositeAlpha&alpha)) { alpha=(VkCompositeAlphaFlagBitsKHR)(caps.supportedCompositeAlpha&(~caps.supportedCompositeAlpha+1u)); }
 uint32_t images=caps.minImageCount+1; if (caps.maxImageCount && images>caps.maxImageCount) images=caps.maxImageCount;
 VkSwapchainCreateInfoKHR swap={0}; swap.sType=VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR; swap.surface=c->surface; swap.minImageCount=images;
 swap.imageFormat=chosen.format; swap.imageColorSpace=chosen.colorSpace; swap.imageExtent=c->swap_extent; swap.imageArrayLayers=1;
 swap.imageUsage=VK_IMAGE_USAGE_TRANSFER_DST_BIT; swap.imageSharingMode=VK_SHARING_MODE_EXCLUSIVE; swap.preTransform=caps.currentTransform;
 swap.compositeAlpha=alpha; swap.presentMode=VK_PRESENT_MODE_FIFO_KHR; swap.clipped=VK_TRUE;
 TRY(c,CreateSwapchainKHR,c->device,&swap,NULL,&c->swapchain);
 c->selected_present_mode=swap.presentMode;
 c->swap_transform=swap.preTransform;
 TRY(c,GetSwapchainImagesKHR,c->device,c->swapchain,&c->swap_count,NULL);
 c->swap_images=calloc(c->swap_count,sizeof(*c->swap_images)); if (!c->swap_images) return FGO_UNAVAILABLE;
 TRY(c,GetSwapchainImagesKHR,c->device,c->swapchain,&c->swap_count,c->swap_images);

 VkFormatProperties depth_format; FN(c,GetPhysicalDeviceFormatProperties)(c->physical,VK_FORMAT_D32_SFLOAT,&depth_format);
 if(!(depth_format.optimalTilingFeatures&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) return unsupported(c,"D32_FLOAT depth attachment unavailable");
 if(properties.limits.minUniformBufferOffsetAlignment>256 || c->vertex_segment>UINT64_MAX/3 || c->uniform_segment>UINT64_MAX/3)
  return unsupported(c,"Device uniform alignment exceeds the owned 256-byte contract, or arena size overflow");
 VkSemaphoreCreateInfo semaphore={0}; semaphore.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
 c->present_ready=calloc(c->swap_count,sizeof(*c->present_ready)); c->swap_layouts=calloc(c->swap_count,sizeof(*c->swap_layouts));
 if(!c->present_ready || !c->swap_layouts) return FGO_UNAVAILABLE;
 for(uint32_t i=0;i<c->swap_count;++i) TRY(c,CreateSemaphore,c->device,&semaphore,NULL,&c->present_ready[i]);
 for(uint32_t i=0;i<3;++i) {
  vk_slot *s=&c->slots[i];
  VkCommandPoolCreateInfo pool={0}; pool.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO; pool.queueFamilyIndex=c->queue_family;
  TRY(c,CreateCommandPool,c->device,&pool,NULL,&s->pool);
  VkCommandBufferAllocateInfo command={0}; command.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO; command.commandPool=s->pool; command.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; command.commandBufferCount=1;
  TRY(c,AllocateCommandBuffers,c->device,&command,&s->command);
  VkFenceCreateInfo fence={0}; fence.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO; fence.flags=VK_FENCE_CREATE_SIGNALED_BIT;
  TRY(c,CreateFence,c->device,&fence,NULL,&s->fence); TRY(c,CreateSemaphore,c->device,&semaphore,NULL,&s->acquired);
  VkDescriptorPoolSize sizes[2]={{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,FGO_MAX_DRAWS},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,FGO_MAX_DRAWS}};
  VkDescriptorPoolCreateInfo descriptors={0}; descriptors.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO; descriptors.maxSets=FGO_MAX_DRAWS; descriptors.poolSizeCount=2; descriptors.pPoolSizes=sizes;
  TRY(c,CreateDescriptorPool,c->device,&descriptors,NULL,&s->descriptors);
  fgo_status status=make_buffer(c,(uint64_t)c->width*c->height*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT,&s->readback); if(status) return status;
 }
 fgo_status status=make_buffer(c,3*c->vertex_segment,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT,&c->vertices); if(status) return status;
 status=make_buffer(c,3*c->uniform_segment,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,&c->uniforms); if(status) return status;
 VkAttachmentDescription attachments[2]={{0},{0}};
 attachments[0].format=VK_FORMAT_R8G8B8A8_UNORM; attachments[1].format=VK_FORMAT_D32_SFLOAT;
 for(uint32_t i=0;i<2;++i) {
  attachments[i].samples=VK_SAMPLE_COUNT_1_BIT; attachments[i].loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR; attachments[i].storeOp=VK_ATTACHMENT_STORE_OP_STORE;
  attachments[i].stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachments[i].stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
 }
 attachments[0].initialLayout=attachments[0].finalLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
 attachments[1].initialLayout=attachments[1].finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
 VkAttachmentReference color={0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},depth={1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
 VkSubpassDescription subpass={0}; subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS; subpass.colorAttachmentCount=1; subpass.pColorAttachments=&color; subpass.pDepthStencilAttachment=&depth;
 VkSubpassDependency dependencies[2]={{0},{0}};
 dependencies[0].srcSubpass=VK_SUBPASS_EXTERNAL; dependencies[0].dstSubpass=0;
 dependencies[1].srcSubpass=0; dependencies[1].dstSubpass=VK_SUBPASS_EXTERNAL;
 for(uint32_t i=0;i<2;++i) {
  dependencies[i].srcStageMask=dependencies[i].dstStageMask=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  dependencies[i].srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT; dependencies[i].dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
 }
 VkRenderPassCreateInfo render={0}; render.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO; render.attachmentCount=2; render.pAttachments=attachments;
 render.subpassCount=1; render.pSubpasses=&subpass; render.dependencyCount=2; render.pDependencies=dependencies;
 TRY(c,CreateRenderPass,c->device,&render,NULL,&c->render_pass);
 VkDescriptorSetLayoutBinding bindings[2]={{0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,NULL},{1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,NULL}};
 VkDescriptorSetLayoutCreateInfo descriptor={0}; descriptor.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO; descriptor.bindingCount=2; descriptor.pBindings=bindings;
 TRY(c,CreateDescriptorSetLayout,c->device,&descriptor,NULL,&c->descriptor_layout);
 VkPipelineLayoutCreateInfo layout={0}; layout.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO; layout.setLayoutCount=1; layout.pSetLayouts=&c->descriptor_layout;
 TRY(c,CreatePipelineLayout,c->device,&layout,NULL,&c->pipeline_layout);
 status=load_shader(c,"semantic.vert.spv",&c->vertex_shader); if(status) return status;
 status=load_shader(c,"semantic.frag.spv",&c->fragment_shader); if(status) return status;
 fgo_log(c->log,0,"Vulkan semantic backend: three mapped arena generations, fences, descriptors, target ping-pong"); return FGO_OK;
}
static fgo_status wait_idle(void *opaque) { vk_context *c=opaque; return result(c,FN(c,DeviceWaitIdle)(c->device),"shutdown vkDeviceWaitIdle"); }
static fgo_status surface_info(void *opaque,fgo_surface_info *out) {
 vk_context *c=opaque;if(!owner_thread(opaque) || !out)return FGO_INVALID;
 fgo_surface_info measured={0};measured.version=1;measured.backend=2;measured.windowed=1;
 if(c->surface_close_requested || c->window.close_requested || !IsWindow(c->window.window)){measured.close_requested=1;*out=measured;return FGO_OK;}
 RECT client;if(!GetClientRect(c->window.window,&client))return FGO_DRIVER_ERROR;
 if(client.right<=client.left || client.bottom<=client.top)return FGO_UNAVAILABLE;
 measured.client_width=(uint32_t)(client.right-client.left);measured.client_height=(uint32_t)(client.bottom-client.top);
 measured.presentable=1;*out=measured;return FGO_OK;
}
static fgo_status surface_pump(void *opaque,fgo_surface_info *out) {
 vk_context *c=opaque;if(!owner_thread(opaque) || !out)return FGO_INVALID;
 uint32_t count=0;MSG message;
 while(count<128 && IsWindow(c->window.window) && PeekMessageA(&message,c->window.window,0,0,PM_REMOVE)) {
  count++;if(message.message==WM_QUIT){c->surface_close_requested=1;break;}
  TranslateMessage(&message);DispatchMessageA(&message);
 }
 fgo_status status=surface_info(opaque,out);if(!status)out->messages_pumped=count;return status;
}
/* Host input is a property of the owned window, not of the renderer: same feeds as the GL surface. */
static fgo_status pointer_sink(void *opaque,fgo_pointer_sink sink,void *user) {
 vk_context *c=opaque;if(!owner_thread(opaque))return FGO_INVALID;
 return fgo_window_set_pointer_sink(&c->window,sink,user);
}
static fgo_status input_sink(void *opaque,fgo_host_input_sink sink,void *user) {
 vk_context *c=opaque;if(!owner_thread(opaque))return FGO_INVALID;
 return fgo_window_set_input_sink(&c->window,sink,user);
}
static fgo_status surface_activate(void *opaque) {
 vk_context *c=opaque;if(!owner_thread(opaque))return FGO_INVALID;
 return fgo_window_activate(&c->window);
}
static fgo_status post_key(void *opaque,uint32_t code,uint32_t down) {
 vk_context *c=opaque;if(!owner_thread(opaque))return FGO_INVALID;
 return fgo_window_post_key(&c->window,code,(int)down);
}
fgo_diagnostics fgo_vk2_diagnostics(void *backend) { return ((vk_context *)backend)->log; }
static fgo_status guest_buffer_native(void *backend,fgo_device *device,fgo_id id,VkBuffer *handle,uint64_t *bytes,VkBufferUsageFlags *usage){
 if(!owner_thread(backend)||!handle||!bytes||!usage)return FGO_INVALID;
 vk_buffer *buffer=fgo_device_payload(device,id,FGO_KIND_BUFFER);if(!buffer)return FGO_INVALID;
 fgo_buffer_info info={0};if(fgo_buffer_get_info(device,id,&info))return FGO_INVALID;
 *handle=buffer->handle;*bytes=buffer->bytes;*usage=0;
 if(info.usage&FGO_BUFFER_USAGE_VERTEX)*usage|=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
 if(info.usage&FGO_BUFFER_USAGE_INDEX)*usage|=VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
 if(info.usage&FGO_BUFFER_USAGE_UNIFORM)*usage|=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
 if(info.usage&FGO_BUFFER_USAGE_STORAGE)*usage|=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT;
 if(info.usage&FGO_BUFFER_USAGE_TRANSFER)*usage|=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
 return FGO_OK;
}
fgo_status fgo_vk2_guest_environment(void *backend,fgo_vk_guest_environment *out){
 if(!backend||!out||!owner_thread(backend))return FGO_INVALID;vk_context *c=backend;
 memset(out,0,sizeof *out);out->version=1;out->api_version=VK_API_VERSION_1_2;
 out->physical=c->physical;out->device=c->device;out->queue=c->queue;out->queue_family=c->queue_family;out->timestamp_valid_bits=c->timestamp_valid_bits;
 out->memory=c->memory;FN(c,GetPhysicalDeviceProperties)(c->physical,&out->properties);
 out->default_render_pass=c->render_pass;
 out->surface_width=c->width;out->surface_height=c->height;
 /* This owned renderer's ordinary color targets use RGBA8_UNORM; the
    private default clear backing is separate from swapchain presentation. */
 out->surface_color_format=VK_FORMAT_R8G8B8A8_UNORM;
 out->selected_present_mode=c->selected_present_mode;
 out->live_swapchain=c->swapchain!=VK_NULL_HANDLE && c->surface!=VK_NULL_HANDLE && c->swap_count>0;
 out->swapchain_width=c->swap_extent.width;out->swapchain_height=c->swap_extent.height;out->swapchain_transform=c->swap_transform;
 out->enabled_features=c->enabled_features;out->enabled_features11=c->enabled_features11;out->enabled_features12=c->enabled_features12;
 out->get_device_proc=FN(c,GetDeviceProcAddr);out->get_format_properties=FN(c,GetPhysicalDeviceFormatProperties);
 out->user=backend;out->owner_thread=owner_thread;out->diagnostics=c->log;out->buffer_native=guest_buffer_native;
 out->present_open=guest_present_open;out->present_source=guest_present_source;out->present_capture=guest_present_capture;
 out->present_stats=guest_present_stats;out->present_close=guest_present_close;
 return FGO_OK;
}
fgo_status fgo_vk2_create(const fgo_device_desc *desc,void **out,fgo_semantic_ops *ops) {
 if(!desc || !out || !ops || !desc->width || !desc->height || desc->width>8192 || desc->height>8192 || !desc->vertex_segment_bytes || !desc->uniform_segment_bytes) return FGO_INVALID;
 *out=NULL; vk_context *c=calloc(1,sizeof(*c)); if(!c) return FGO_UNAVAILABLE;
 c->width=desc->width; c->height=desc->height; c->log=desc->diagnostics; c->owner=GetCurrentThreadId();
 c->vertex_segment=desc->vertex_segment_bytes; c->uniform_segment=desc->uniform_segment_bytes;
 fgo_status status=initialize(c); if(status) { destroy(c); return status; }
 *ops=(fgo_semantic_ops){owner_thread,yield_thread,texture_create,sampler_create,delete_resource,upload,submit_frame,poll,capture,wait_idle,destroy,surface_info,surface_pump,persistent_buffer,persistent_map,persistent_read,persistent_write,persistent_flush,persistent_address,persistent_resident,fgo_vk2_stream_open};
 ops->pointer_sink=pointer_sink; ops->input_sink=input_sink; ops->surface_activate=surface_activate; ops->post_key=post_key; *out=c; return FGO_OK;
}
