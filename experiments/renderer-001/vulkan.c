/* Owned synthetic renderer. No guest executable, symbols, assets or ABI are used. */
#include "backend.h"
#include "window_win32.h"
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR 1
#endif
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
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
 X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle) X(QueueWaitIdle) \
 X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR) \
 X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers) \
 X(BeginCommandBuffer) X(EndCommandBuffer) X(QueueSubmit) \
 X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) \
 X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) \
 X(AllocateMemory) X(FreeMemory) X(MapMemory) X(UnmapMemory) \
 X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) \
 X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(DestroySampler) \
 X(CreateRenderPass) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) \
 X(CreateShaderModule) X(DestroyShaderModule) X(CreatePipelineLayout) X(DestroyPipelineLayout) \
 X(CreateGraphicsPipelines) X(DestroyPipeline) \
 X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreateDescriptorPool) \
 X(DestroyDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
 X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdBlitImage) \
 X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdBindVertexBuffers) \
 X(CmdBindIndexBuffer) X(CmdBindDescriptorSets) X(CmdDrawIndexed)
typedef struct {
 PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
 PFN_vkCreateInstance CreateInstance;
#define DECLARE(name) PFN_vk##name name;
 INSTANCE_FUNCTIONS(DECLARE)
 DEVICE_FUNCTIONS(DECLARE)
#undef DECLARE
} vk_functions;
typedef struct { VkBuffer handle; VkDeviceMemory memory; uint64_t bytes; uint32_t kind, max_index; } vk_buffer;
typedef struct { VkImage handle; VkDeviceMemory memory; VkImageView view; } vk_image;
typedef struct {
 fgo_diagnostics log;
 fgo_window window;
 HMODULE library;
 vk_functions fn;
 VkInstance instance;
 VkPhysicalDevice physical;
 VkPhysicalDeviceMemoryProperties memory;
 VkSurfaceKHR surface;
 VkDevice device;
 VkQueue queue;
 uint32_t queue_family, width, height;
 VkSwapchainKHR swapchain;
 VkExtent2D swap_extent;
 VkImage *swap_images;
 uint32_t swap_count;
 VkCommandPool pool;
 VkCommandBuffer command;
 VkFence fence;
 int submitted, drawn;
 vk_image target, texture;
 vk_buffer readback, buffers[16];
 uint32_t buffer_count;
 VkSampler sampler;
 VkRenderPass render_pass;
 VkFramebuffer framebuffer;
 VkDescriptorSetLayout descriptor_layout;
 VkDescriptorPool descriptor_pool;
 VkDescriptorSet descriptor;
 VkPipelineLayout pipeline_layout;
 VkPipeline pipeline;
 VkShaderModule vertex_shader, fragment_shader;
 fgo_resource texture_id, shader_id;
} vk_context;
#define FN(c, name) ((c)->fn.name)

static fgo_status result(vk_context *c, VkResult r, const char *operation) {
 if (r == VK_SUCCESS) return FGO_OK;
 char message[256]; snprintf(message,sizeof(message),"Vulkan %s failed: VkResult=%d",operation,(int)r);
 fgo_log(c->log,2,message); return FGO_DRIVER_ERROR;
}
static fgo_status unsupported(vk_context *c, const char *message) {
 fgo_log(c->log,2,message); return FGO_UNAVAILABLE;
}
#define TRY(c, name, ...) do { fgo_status status_ = result(c,FN(c,name)(__VA_ARGS__),"vk" #name); if (status_) return status_; } while (0)
static int memory_type(vk_context *c, uint32_t mask, VkMemoryPropertyFlags flags, uint32_t *out) {
 for (uint32_t i=0;i<c->memory.memoryTypeCount;++i)
  if ((mask&(1u<<i)) && (c->memory.memoryTypes[i].propertyFlags&flags)==flags) { *out=i; return 1; }
 return 0;
}
static fgo_status allocate(vk_context *c, VkMemoryRequirements req, VkMemoryPropertyFlags flags, VkDeviceMemory *out) {
 uint32_t type;
 if (!memory_type(c,req.memoryTypeBits,flags,&type)) return unsupported(c,"Vulkan required memory type unavailable");
 VkMemoryAllocateInfo info={0}; info.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO; info.allocationSize=req.size; info.memoryTypeIndex=type;
 TRY(c,AllocateMemory,c->device,&info,NULL,out); return FGO_OK;
}
static void free_buffer(vk_context *c, vk_buffer *b) {
 if (b->handle) FN(c,DestroyBuffer)(c->device,b->handle,NULL);
 if (b->memory) FN(c,FreeMemory)(c->device,b->memory,NULL);
 memset(b,0,sizeof(*b));
}
static fgo_status make_buffer(vk_context *c, uint64_t bytes, VkBufferUsageFlags usage, const void *data, vk_buffer *out) {
 VkBufferCreateInfo info={0}; info.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO; info.size=bytes; info.usage=usage; info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
 TRY(c,CreateBuffer,c->device,&info,NULL,&out->handle);
 VkMemoryRequirements req; FN(c,GetBufferMemoryRequirements)(c->device,out->handle,&req);
 fgo_status status=allocate(c,req,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,&out->memory);
 if (status) return status;
 TRY(c,BindBufferMemory,c->device,out->handle,out->memory,0); out->bytes=bytes;
 if (data) {
  void *mapped=NULL; TRY(c,MapMemory,c->device,out->memory,0,bytes,0,&mapped);
  memcpy(mapped,data,(size_t)bytes); FN(c,UnmapMemory)(c->device,out->memory);
 }
 return FGO_OK;
}
static void free_image(vk_context *c, vk_image *i) {
 if (i->view) FN(c,DestroyImageView)(c->device,i->view,NULL);
 if (i->handle) FN(c,DestroyImage)(c->device,i->handle,NULL);
 if (i->memory) FN(c,FreeMemory)(c->device,i->memory,NULL);
 memset(i,0,sizeof(*i));
}
static fgo_status make_image(vk_context *c, uint32_t width, uint32_t height, VkImageUsageFlags usage, vk_image *out) {
 VkImageCreateInfo info={0}; info.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO; info.imageType=VK_IMAGE_TYPE_2D;
 info.format=VK_FORMAT_R8G8B8A8_UNORM; info.extent.width=width; info.extent.height=height; info.extent.depth=1;
 info.mipLevels=1; info.arrayLayers=1; info.samples=VK_SAMPLE_COUNT_1_BIT; info.tiling=VK_IMAGE_TILING_OPTIMAL;
 info.usage=usage; info.sharingMode=VK_SHARING_MODE_EXCLUSIVE; info.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
 TRY(c,CreateImage,c->device,&info,NULL,&out->handle);
 VkMemoryRequirements req; FN(c,GetImageMemoryRequirements)(c->device,out->handle,&req);
 fgo_status status=allocate(c,req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,&out->memory); if (status) return status;
 TRY(c,BindImageMemory,c->device,out->handle,out->memory,0);
 VkImageViewCreateInfo view={0}; view.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO; view.image=out->handle;
 view.viewType=VK_IMAGE_VIEW_TYPE_2D; view.format=VK_FORMAT_R8G8B8A8_UNORM;
 view.subresourceRange.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT; view.subresourceRange.levelCount=1; view.subresourceRange.layerCount=1;
 TRY(c,CreateImageView,c->device,&view,NULL,&out->view); return FGO_OK;
}
static fgo_status finish(vk_context *c) {
 if (!c->submitted) return FGO_OK;
 TRY(c,WaitForFences,c->device,1,&c->fence,VK_TRUE,UINT64_C(10000000000)); c->submitted=0; return FGO_OK;
}
static fgo_status begin(vk_context *c) {
 fgo_status status=finish(c); if (status) return status;
 TRY(c,ResetCommandPool,c->device,c->pool,0);
 VkCommandBufferBeginInfo info={0}; info.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO; info.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
 TRY(c,BeginCommandBuffer,c->command,&info); return FGO_OK;
}
static fgo_status submit(vk_context *c) {
 TRY(c,EndCommandBuffer,c->command); TRY(c,ResetFences,c->device,1,&c->fence);
 VkSubmitInfo info={0}; info.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO; info.commandBufferCount=1; info.pCommandBuffers=&c->command;
 TRY(c,QueueSubmit,c->queue,1,&info,c->fence); c->submitted=1; return FGO_OK;
}
static void image_barrier(vk_context *c, VkImage image, VkImageLayout before, VkImageLayout after,
                         VkAccessFlags src, VkAccessFlags dst, VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
 VkImageMemoryBarrier b={0}; b.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER; b.srcAccessMask=src; b.dstAccessMask=dst;
 b.oldLayout=before; b.newLayout=after; b.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
 b.image=image; b.subresourceRange.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT; b.subresourceRange.levelCount=1; b.subresourceRange.layerCount=1;
 FN(c,CmdPipelineBarrier)(c->command,src_stage,dst_stage,0,0,NULL,0,NULL,1,&b);
}
static fgo_status vk_buffer_create(void *opaque, uint32_t kind, const void *data, uint64_t bytes, fgo_resource *out) {
 vk_context *c=opaque;
 if (!out || !data || !bytes || bytes>SIZE_MAX || c->buffer_count==16 || (kind!=FGO_BUFFER_VERTEX && kind!=FGO_BUFFER_INDEX_U16)) return FGO_INVALID;
 vk_buffer *b=&c->buffers[c->buffer_count];
 if (bytes % (kind==FGO_BUFFER_VERTEX ? sizeof(fgo_vertex) : sizeof(uint16_t))) return FGO_INVALID;
 if (kind==FGO_BUFFER_INDEX_U16) for(uint64_t i=0;i<bytes/2;i++) {
  uint16_t index; memcpy(&index,(const uint8_t *)data+i*2,2);
  if (index>b->max_index) b->max_index=index;
 }
 fgo_status status=make_buffer(c,bytes,kind==FGO_BUFFER_VERTEX?VK_BUFFER_USAGE_VERTEX_BUFFER_BIT:VK_BUFFER_USAGE_INDEX_BUFFER_BIT,data,b);
 if (status) { free_buffer(c,b); return status; }
 b->kind=kind; *out=++c->buffer_count; return FGO_OK;
}
static fgo_status vk_texture_create(void *opaque, const fgo_image *image, fgo_resource *out) {
 vk_context *c=opaque; if (!out || fgo_validate_image(image) || c->texture_id) return FGO_INVALID;
 fgo_status status=make_image(c,image->width,image->height,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,&c->texture);
 vk_buffer staging={0};
 if (!status) status=make_buffer(c,image->byte_count,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,image->rgba,&staging);
 if (!status) status=begin(c);
 if (!status) {
  image_barrier(c,c->texture.handle,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,0,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
  VkBufferImageCopy copy={0}; copy.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT; copy.imageSubresource.layerCount=1;
  copy.imageExtent.width=image->width; copy.imageExtent.height=image->height; copy.imageExtent.depth=1;
  FN(c,CmdCopyBufferToImage)(c->command,staging.handle,c->texture.handle,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
  image_barrier(c,c->texture.handle,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
  status=submit(c); if (!status) status=finish(c);
 }
 if (c->submitted) finish(c);
 free_buffer(c,&staging);
 if (status) return status;
 VkSamplerCreateInfo sampler={0}; sampler.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO; sampler.magFilter=VK_FILTER_NEAREST;
 sampler.minFilter=VK_FILTER_NEAREST; sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
 sampler.addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; sampler.addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
 sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
 TRY(c,CreateSampler,c->device,&sampler,NULL,&c->sampler);
 VkDescriptorImageInfo image_info={c->sampler,c->texture.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
 VkWriteDescriptorSet write={0}; write.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; write.dstSet=c->descriptor;
 write.dstBinding=0; write.descriptorCount=1; write.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo=&image_info;
 FN(c,UpdateDescriptorSets)(c->device,1,&write,0,NULL);
 *out=c->texture_id=100; return FGO_OK;
}
static fgo_status load_shader(vk_context *c, const char *name, VkShaderModule *out) {
 char path[1024]; int n=snprintf(path,sizeof(path),"%s/%s",FGO_SHADER_DIR,name);
 if (n<0 || (size_t)n>=sizeof(path)) return FGO_IO_ERROR;
 FILE *file=fopen(path,"rb"); if (!file) { fgo_log(c->log,2,path); return FGO_IO_ERROR; }
 if (fseek(file,0,SEEK_END)) { fclose(file); return FGO_IO_ERROR; }
 long size=ftell(file);
 if (size<20 || size%4 || size>1024*1024 || fseek(file,0,SEEK_SET)) { fclose(file); return FGO_IO_ERROR; }
 uint32_t *words=malloc((size_t)size); if (!words) { fclose(file); return FGO_UNAVAILABLE; }
 int complete=fread(words,1,(size_t)size,file)==(size_t)size; fclose(file);
 if (!complete || words[0]!=0x07230203u) { free(words); return FGO_IO_ERROR; }
 VkShaderModuleCreateInfo info={0}; info.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO; info.codeSize=(size_t)size; info.pCode=words;
 fgo_status status=result(c,FN(c,CreateShaderModule)(c->device,&info,NULL,out),"vkCreateShaderModule"); free(words); return status;
}
static fgo_status vk_shader_create(void *opaque, uint32_t kind, fgo_resource *out) {
 vk_context *c=opaque; if (!out || kind!=FGO_SHADER_TEXTURED_RGBA || c->shader_id) return FGO_INVALID;
 fgo_status status=load_shader(c,"quad.vert.spv",&c->vertex_shader); if (status) return status;
 status=load_shader(c,"quad.frag.spv",&c->fragment_shader); if (status) return status;
 VkPipelineShaderStageCreateInfo stages[2]={{0},{0}};
 stages[0].sType=stages[1].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
 stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT; stages[0].module=c->vertex_shader; stages[0].pName="main";
 stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module=c->fragment_shader; stages[1].pName="main";
 VkVertexInputBindingDescription binding={0,sizeof(fgo_vertex),VK_VERTEX_INPUT_RATE_VERTEX};
 VkVertexInputAttributeDescription attributes[2]={{0,0,VK_FORMAT_R32G32_SFLOAT,0},{1,0,VK_FORMAT_R32G32_SFLOAT,8}};
 VkPipelineVertexInputStateCreateInfo vertex={0}; vertex.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
 vertex.vertexBindingDescriptionCount=1; vertex.pVertexBindingDescriptions=&binding; vertex.vertexAttributeDescriptionCount=2; vertex.pVertexAttributeDescriptions=attributes;
 VkPipelineInputAssemblyStateCreateInfo assembly={0}; assembly.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO; assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
 VkViewport viewport={0,0,(float)c->width,(float)c->height,0,1}; VkRect2D scissor={{0,0},{c->width,c->height}};
 VkPipelineViewportStateCreateInfo view={0}; view.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO; view.viewportCount=1; view.pViewports=&viewport; view.scissorCount=1; view.pScissors=&scissor;
 VkPipelineRasterizationStateCreateInfo raster={0}; raster.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO; raster.polygonMode=VK_POLYGON_MODE_FILL; raster.cullMode=VK_CULL_MODE_NONE; raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE; raster.lineWidth=1;
 VkPipelineMultisampleStateCreateInfo samples={0}; samples.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO; samples.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
 VkPipelineColorBlendAttachmentState blend={0}; blend.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
 VkPipelineColorBlendStateCreateInfo colors={0}; colors.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO; colors.attachmentCount=1; colors.pAttachments=&blend;
 VkGraphicsPipelineCreateInfo pipeline={0}; pipeline.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO; pipeline.stageCount=2; pipeline.pStages=stages;
 pipeline.pVertexInputState=&vertex; pipeline.pInputAssemblyState=&assembly; pipeline.pViewportState=&view; pipeline.pRasterizationState=&raster;
 pipeline.pMultisampleState=&samples; pipeline.pColorBlendState=&colors; pipeline.layout=c->pipeline_layout; pipeline.renderPass=c->render_pass;
 TRY(c,CreateGraphicsPipelines,c->device,VK_NULL_HANDLE,1,&pipeline,NULL,&c->pipeline);
 *out=c->shader_id=101; return FGO_OK;
}
static fgo_status vk_draw(void *opaque, fgo_resource vertices, fgo_resource indices, fgo_resource texture, fgo_resource shader, uint32_t count) {
 vk_context *c=opaque;
 if (!vertices || vertices>c->buffer_count || !indices || indices>c->buffer_count || texture!=c->texture_id || !texture || shader!=c->shader_id || !shader || !count) return FGO_INVALID;
 vk_buffer *v=&c->buffers[vertices-1], *i=&c->buffers[indices-1];
 if (v->kind!=FGO_BUFFER_VERTEX || i->kind!=FGO_BUFFER_INDEX_U16 || (uint64_t)count*2>i->bytes || i->max_index>=v->bytes/sizeof(fgo_vertex) || c->drawn) return FGO_INVALID;
 fgo_status status=begin(c); if (status) return status;
 VkClearValue clear; memset(&clear,0,sizeof(clear)); clear.color.float32[3]=1;
 VkRenderPassBeginInfo render={0}; render.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO; render.renderPass=c->render_pass;
 render.framebuffer=c->framebuffer; render.renderArea.extent.width=c->width; render.renderArea.extent.height=c->height;
 render.clearValueCount=1; render.pClearValues=&clear;
 FN(c,CmdBeginRenderPass)(c->command,&render,VK_SUBPASS_CONTENTS_INLINE); FN(c,CmdBindPipeline)(c->command,VK_PIPELINE_BIND_POINT_GRAPHICS,c->pipeline);
 VkDeviceSize offset=0; FN(c,CmdBindVertexBuffers)(c->command,0,1,&v->handle,&offset);
 FN(c,CmdBindIndexBuffer)(c->command,i->handle,0,VK_INDEX_TYPE_UINT16);
 FN(c,CmdBindDescriptorSets)(c->command,VK_PIPELINE_BIND_POINT_GRAPHICS,c->pipeline_layout,0,1,&c->descriptor,0,NULL);
 FN(c,CmdDrawIndexed)(c->command,count,1,0,0,0); FN(c,CmdEndRenderPass)(c->command);
 VkBufferImageCopy copy={0}; copy.imageSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT; copy.imageSubresource.layerCount=1;
 copy.imageExtent.width=c->width; copy.imageExtent.height=c->height; copy.imageExtent.depth=1;
 FN(c,CmdCopyImageToBuffer)(c->command,c->target.handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,c->readback.handle,1,&copy);
 /* The fence establishes completion; this barrier makes transfer writes visible to host reads. */
 VkBufferMemoryBarrier barrier={0}; barrier.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER; barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
 barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; barrier.buffer=c->readback.handle; barrier.size=VK_WHOLE_SIZE;
 FN(c,CmdPipelineBarrier)(c->command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,NULL,1,&barrier,0,NULL);
 status=submit(c); if (!status) c->drawn=1; return status;
}
static fgo_status vk_sync(void *opaque) { vk_context *c=opaque; return c->drawn ? finish(c) : FGO_INVALID; }
static fgo_status vk_present(void *opaque, uint8_t *rgba, uint64_t bytes) {
 vk_context *c=opaque; if (!rgba || bytes!=(uint64_t)c->width*c->height*4 || !c->drawn) return FGO_INVALID;
 fgo_status status=finish(c); if (status) return status;
 void *mapped=NULL; TRY(c,MapMemory,c->device,c->readback.memory,0,bytes,0,&mapped);
 memcpy(rgba,mapped,(size_t)bytes); FN(c,UnmapMemory)(c->device,c->readback.memory);
 TRY(c,ResetFences,c->device,1,&c->fence);
 uint32_t index=0;
 VkResult acquire=FN(c,AcquireNextImageKHR)(c->device,c->swapchain,UINT64_C(10000000000),VK_NULL_HANDLE,c->fence,&index);
 if (acquire!=VK_SUCCESS && acquire!=VK_SUBOPTIMAL_KHR) return result(c,acquire,"vkAcquireNextImageKHR");
 TRY(c,WaitForFences,c->device,1,&c->fence,VK_TRUE,UINT64_C(10000000000));
 status=begin(c); if (status) return status;
 image_barrier(c,c->swap_images[index],VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,0,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
 VkImageBlit blit={0}; blit.srcSubresource.aspectMask=blit.dstSubresource.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
 blit.srcSubresource.layerCount=blit.dstSubresource.layerCount=1;
 blit.srcOffsets[1].x=(int32_t)c->width; blit.srcOffsets[1].y=(int32_t)c->height; blit.srcOffsets[1].z=1;
 blit.dstOffsets[1].x=(int32_t)c->swap_extent.width; blit.dstOffsets[1].y=(int32_t)c->swap_extent.height; blit.dstOffsets[1].z=1;
 FN(c,CmdBlitImage)(c->command,c->target.handle,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,c->swap_images[index],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_NEAREST);
 image_barrier(c,c->swap_images[index],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_ACCESS_TRANSFER_WRITE_BIT,0,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
 status=submit(c); if (status) return status; status=finish(c); if (status) return status;
 VkPresentInfoKHR present={0}; present.sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR; present.swapchainCount=1; present.pSwapchains=&c->swapchain; present.pImageIndices=&index;
 VkResult r=FN(c,QueuePresentKHR)(c->queue,&present);
 if (r!=VK_SUCCESS && r!=VK_SUBOPTIMAL_KHR) return result(c,r,"vkQueuePresentKHR");
 TRY(c,QueueWaitIdle,c->queue); fgo_window_pump(); return FGO_OK;
}
static void vk_destroy(void *opaque) {
 vk_context *c=opaque; if (!c) return;
 if (c->device && FN(c,DeviceWaitIdle)) FN(c,DeviceWaitIdle)(c->device);
 if (c->device) {
#define DESTROY(field, name) if (c->field && FN(c,name)) FN(c,name)(c->device,c->field,NULL)
  DESTROY(pipeline,DestroyPipeline); DESTROY(vertex_shader,DestroyShaderModule); DESTROY(fragment_shader,DestroyShaderModule);
  DESTROY(pipeline_layout,DestroyPipelineLayout); DESTROY(descriptor_pool,DestroyDescriptorPool); DESTROY(descriptor_layout,DestroyDescriptorSetLayout);
  DESTROY(sampler,DestroySampler); DESTROY(framebuffer,DestroyFramebuffer); DESTROY(render_pass,DestroyRenderPass);
  for (uint32_t i=0;i<16;++i) if (FN(c,DestroyBuffer)) free_buffer(c,&c->buffers[i]);
  if (FN(c,DestroyBuffer)) free_buffer(c,&c->readback);
  if (FN(c,DestroyImage)) { free_image(c,&c->texture); free_image(c,&c->target); }
  DESTROY(fence,DestroyFence); DESTROY(pool,DestroyCommandPool); DESTROY(swapchain,DestroySwapchainKHR);
#undef DESTROY
  if (FN(c,DestroyDevice)) FN(c,DestroyDevice)(c->device,NULL);
 }
 free(c->swap_images);
 if (c->surface && FN(c,DestroySurfaceKHR)) FN(c,DestroySurfaceKHR)(c->instance,c->surface,NULL);
 if (c->instance && FN(c,DestroyInstance)) FN(c,DestroyInstance)(c->instance,NULL);
 if (c->library) FreeLibrary(c->library);
 fgo_window_destroy(&c->window); free(c);
}
static fgo_status initialize(vk_context *c) {
 if (!fgo_window_create(&c->window,c->width,c->height,"Renderer-001 Vulkan")) return unsupported(c,"Vulkan Win32 window creation failed");
 c->library=LoadLibraryExW(L"vulkan-1.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
 if (!c->library) return unsupported(c,"System32 vulkan-1.dll unavailable");
 char loader_path[MAX_PATH];
 if (GetModuleFileNameA(c->library,loader_path,sizeof(loader_path))) fgo_log(c->log,0,loader_path);
 FN(c,GetInstanceProcAddr)=(PFN_vkGetInstanceProcAddr)GetProcAddress(c->library,"vkGetInstanceProcAddr");
 if (!FN(c,GetInstanceProcAddr)) return unsupported(c,"vkGetInstanceProcAddr unavailable");
 FN(c,CreateInstance)=(PFN_vkCreateInstance)FN(c,GetInstanceProcAddr)(VK_NULL_HANDLE,"vkCreateInstance");
 if (!FN(c,CreateInstance)) return unsupported(c,"vkCreateInstance unavailable");
 VkApplicationInfo app={0}; app.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO; app.pApplicationName="Owned Renderer-001"; app.apiVersion=VK_API_VERSION_1_0;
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
   if ((queues[q].queueFlags&VK_QUEUE_GRAPHICS_BIT) && present) { c->physical=devices[d]; c->queue_family=q; break; }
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
 TRY(c,CreateDevice,c->physical,&device,NULL,&c->device);
#define LOAD_DEVICE(name) FN(c,name)=(PFN_vk##name)FN(c,GetDeviceProcAddr)(c->device,"vk" #name); if (!FN(c,name)) return unsupported(c,"Vulkan device entry point missing: vk" #name);
 DEVICE_FUNCTIONS(LOAD_DEVICE)
#undef LOAD_DEVICE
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
 VkFormatFeatureFlags needed=VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_BLIT_SRC_BIT;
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
 TRY(c,GetSwapchainImagesKHR,c->device,c->swapchain,&c->swap_count,NULL);
 c->swap_images=calloc(c->swap_count,sizeof(*c->swap_images)); if (!c->swap_images) return FGO_UNAVAILABLE;
 TRY(c,GetSwapchainImagesKHR,c->device,c->swapchain,&c->swap_count,c->swap_images);
 VkCommandPoolCreateInfo pool={0}; pool.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO; pool.queueFamilyIndex=c->queue_family;
 TRY(c,CreateCommandPool,c->device,&pool,NULL,&c->pool);
 VkCommandBufferAllocateInfo command={0}; command.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO; command.commandPool=c->pool; command.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; command.commandBufferCount=1;
 TRY(c,AllocateCommandBuffers,c->device,&command,&c->command);
 VkFenceCreateInfo fence={0}; fence.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO; TRY(c,CreateFence,c->device,&fence,NULL,&c->fence);
 fgo_status status=make_image(c,c->width,c->height,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,&c->target); if (status) return status;
 status=make_buffer(c,(uint64_t)c->width*c->height*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT,NULL,&c->readback); if (status) return status;
 VkAttachmentDescription attachment={0}; attachment.format=VK_FORMAT_R8G8B8A8_UNORM; attachment.samples=VK_SAMPLE_COUNT_1_BIT;
 attachment.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR; attachment.storeOp=VK_ATTACHMENT_STORE_OP_STORE; attachment.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE; attachment.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
 attachment.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED; attachment.finalLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
 VkAttachmentReference reference={0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
 VkSubpassDescription subpass={0}; subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS; subpass.colorAttachmentCount=1; subpass.pColorAttachments=&reference;
 VkSubpassDependency dependency={0}; dependency.srcSubpass=0; dependency.dstSubpass=VK_SUBPASS_EXTERNAL;
 dependency.srcStageMask=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT; dependency.dstStageMask=VK_PIPELINE_STAGE_TRANSFER_BIT;
 dependency.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT; dependency.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
 VkRenderPassCreateInfo render={0}; render.sType=VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO; render.attachmentCount=1; render.pAttachments=&attachment;
 render.subpassCount=1; render.pSubpasses=&subpass; render.dependencyCount=1; render.pDependencies=&dependency;
 TRY(c,CreateRenderPass,c->device,&render,NULL,&c->render_pass);
 VkFramebufferCreateInfo framebuffer={0}; framebuffer.sType=VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO; framebuffer.renderPass=c->render_pass;
 framebuffer.attachmentCount=1; framebuffer.pAttachments=&c->target.view; framebuffer.width=c->width; framebuffer.height=c->height; framebuffer.layers=1;
 TRY(c,CreateFramebuffer,c->device,&framebuffer,NULL,&c->framebuffer);
 VkDescriptorSetLayoutBinding binding={0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,NULL};
 VkDescriptorSetLayoutCreateInfo descriptor={0}; descriptor.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO; descriptor.bindingCount=1; descriptor.pBindings=&binding;
 TRY(c,CreateDescriptorSetLayout,c->device,&descriptor,NULL,&c->descriptor_layout);
 VkDescriptorPoolSize size={VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1};
 VkDescriptorPoolCreateInfo descriptor_pool={0}; descriptor_pool.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO; descriptor_pool.maxSets=1; descriptor_pool.poolSizeCount=1; descriptor_pool.pPoolSizes=&size;
 TRY(c,CreateDescriptorPool,c->device,&descriptor_pool,NULL,&c->descriptor_pool);
 VkDescriptorSetAllocateInfo set={0}; set.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO; set.descriptorPool=c->descriptor_pool; set.descriptorSetCount=1; set.pSetLayouts=&c->descriptor_layout;
 TRY(c,AllocateDescriptorSets,c->device,&set,&c->descriptor);
 VkPipelineLayoutCreateInfo layout={0}; layout.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO; layout.setLayoutCount=1; layout.pSetLayouts=&c->descriptor_layout;
 TRY(c,CreatePipelineLayout,c->device,&layout,NULL,&c->pipeline_layout);
 fgo_log(c->log,0,"Vulkan RGBA8 offscreen render, coherent readback and Win32 swapchain initialized"); return FGO_OK;
}
fgo_status fgo_vk_create(uint32_t width, uint32_t height, fgo_diagnostics log, void **out, fgo_backend_ops *ops) {
 if (!out || !ops || !width || !height || width>8192 || height>8192) return FGO_INVALID;
 *out=NULL; vk_context *c=calloc(1,sizeof(*c)); if (!c) return FGO_UNAVAILABLE;
 c->width=width; c->height=height; c->log=log;
 fgo_status status=initialize(c); if (status) { vk_destroy(c); return status; }
 *ops=(fgo_backend_ops){vk_buffer_create,vk_texture_create,vk_shader_create,vk_draw,vk_sync,vk_present,vk_destroy};
 *out=c; return FGO_OK;
}
